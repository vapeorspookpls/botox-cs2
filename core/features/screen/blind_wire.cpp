#include "blind_wire.h"
#include "blind_wire_draw.h"

#include "../features.h"
#include "../hud/hud.h"
#include "../view/view.h"
#include "../../config/variables.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>

/* smoke: m_flLastSmokeOverlayAlpha 0..1, the game's own "how deep in smoke is this pawn" ( client 0x180c63fb0 builds it each frame from the
   real smoke volumes, gsi sends it * 255 as "smoked" ). flash: m_flFlashOverlayAlpha 0..1 ( client 0x1808cf3d0 divides by 255 at its end ) */
namespace
{
	using map_t = std::shared_ptr< const n_vp_mapgeo::PreparedGeometry >;

	std::mutex g_map_lock{ };
	map_t g_map{ };
	std::atomic< float > g_smoke{ 0.f }, g_flash{ 0.f };
	std::atomic< bool > g_ready{ false };
	n_blind_wire::smoke_fade_t g_fade{ }; /* game thread */

	/* render thread */
	n_blind_wire::pass_t g_pass{ };
	map_t g_uploaded{ };
	/* hud point -> Present, same frame. depth copy taken along: scene depth forgets it at Present */
	struct late_t {
		bool m_on = false;
		float m_view_proj[ 4 ][ 4 ]{ };
		n_scene_depth::view_t m_depth{ };
	} g_late{ };
	bool g_logged_smoke = false, g_logged_flash = false, g_logged_fail = false;

	void color_of( const std::uint32_t var, const bool on, float ( &out )[ 4 ] )
	{
		const c_color c = GET_VARIABLE( var, c_color );
		for ( int i = 0; i < 4; ++i )
			out[ i ] = c[ i ] / 255.f;
		if ( !on )
			out[ 3 ] = 0.f;
	}

	/* DrawFlashEffect has two callers ( client 1.42.0.1 ): AddLayersToView when spectating / in a demo = before the hud point,
	   CRenderingPipelineCsgoPostHud when playing = after the hud. unknown caller = after, lines stay visible either way */
	std::atomic< bool > g_post_hud{ true };
	constexpr std::uint8_t k_view_caller[]{ 0x44, 0x0F, 0x2F, 0x25 }; /* comiss xmm12, [ rip ] right behind the call */

	void drop_late( )
	{
		if ( g_late.m_depth.m_srv )
			g_late.m_depth.m_srv->Release( );
		g_late = { };
	}

	n_blind_wire::look_t look_now( )
	{
		float smoke[ 4 ], flash[ 4 ];
		color_of( g_variables.m_blind_wire_smoke_color, GET_VARIABLE( g_variables.m_blind_wire_smoke, bool ), smoke );
		color_of( g_variables.m_blind_wire_flash_color, GET_VARIABLE( g_variables.m_blind_wire_flash, bool ), flash );
		return n_blind_wire::look( g_smoke.load( ), g_flash.load( ), smoke, flash );
	}

	bool paint( n_fx::frame_t& frame, const float ( *view_proj )[ 4 ], const n_scene_depth::view_t& depth, const bool late )
	{
		const n_blind_wire::look_t now = look_now( );
		if ( now.m_alpha <= 0.f )
			return false;
		const float gun = depth.m_srv ? n_scene_depth::gun_slice( ) : 0.f;

		float rows[ 6 ][ 4 ]{ };
		std::memcpy( rows, view_proj, sizeof( float ) * 16 );
		std::memcpy( rows[ 4 ], now.m_rgb, sizeof( now.m_rgb ) );
		rows[ 4 ][ 3 ] = now.m_alpha;
		rows[ 5 ][ 0 ] = static_cast< float >( depth.m_width ) / static_cast< float >( frame.m_width );
		rows[ 5 ][ 1 ] = static_cast< float >( depth.m_height ) / static_cast< float >( frame.m_height );
		rows[ 5 ][ 2 ] = gun;

		/* blend on the raw bytes, the game's view can be srgb ( ambient_occlusion.cpp ) */
		D3D11_TEXTURE2D_DESC desc{ };
		frame.m_back->GetDesc( &desc );
		ID3D11RenderTargetView* raw = nullptr;
		if ( desc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS || desc.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS ) {
			D3D11_RENDER_TARGET_VIEW_DESC view{ };
			view.Format        = desc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
			view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
			frame.m_device->CreateRenderTargetView( frame.m_back, &view, &raw );
		}

		ID3D11PixelShader* const pixel = n_fx::pixel_shader( depth.m_samples > 1 ? n_blind_wire::k_pixel_ms : n_blind_wire::k_pixel );
		const bool drawn               = g_pass.draw( frame.m_device, frame.m_context, pixel, raw ? raw : frame.m_rtv, frame.m_width, frame.m_height, depth.m_srv, rows );
		if ( raw )
			raw->Release( );

		const float smoke = g_smoke.load( ), flash = g_flash.load( );
		if ( bool& logged = flash > 0.f ? g_logged_flash : g_logged_smoke; drawn && !logged ) {
			logged = true;
			MESSAGE_INFO( "[f_screen] blind wire: first %s draw %ux%u, smoke %.2f flash %.2f, %s, gun slice %.4f depth x%u", flash > 0.f ? "flash" : "smoke", frame.m_width,
			              frame.m_height, smoke, flash, late ? "over the white at present" : "at the hud point", gun, depth.m_samples );
		}
		if ( !drawn && pixel && !g_logged_fail ) {
			g_logged_fail = true;
			MESSAGE_ERROR( "[f_screen] blind wire: draw FAILED" );
		}
		return drawn;
	}
}

bool n_blind_wire::enabled( ) { return GET_VARIABLE( g_variables.m_blind_wire_smoke, bool ) || GET_VARIABLE( g_variables.m_blind_wire_flash, bool ); }

bool n_blind_wire::wanted( ) { return enabled( ) && g_ready.load( ) && look_now( ).m_alpha > 0.01f; }

void n_blind_wire::preload( )
{
	n_fx::prefetch( k_pixel );
	n_fx::prefetch( k_pixel_ms );
}

void n_blind_wire::update( map_t map )
{
	float smoke = 0.f, flash = 0.f;
	if ( map && enabled( ) && !g_ctx.m_unloading && EntitySystem::pEntitySystem ) {
		C_CSPlayerPawn* const pawn  = C_CSPlayerPawn::GetLocalPlayer( );
		void** const services       = n_view::field< void* >( pawn, "C_BasePlayerPawn", "m_pObserverServices" );
		const std::uint32_t* handle = services && *services ? n_view::field< std::uint32_t >( *services, "CPlayer_ObserverServices", "m_hObserverTarget" ) : nullptr;
		C_BaseEntity* const target  = handle ? n_hud::from_handle( *handle ) : nullptr;
		void* const view            = target ? static_cast< void* >( target ) : static_cast< void* >( pawn );
		if ( const float* const alpha = n_view::field< float >( view, "C_CSPlayerPawnBase", "m_flLastSmokeOverlayAlpha" ) )
			smoke = *alpha;
		if ( const float* const alpha = n_view::field< float >( view, "C_CSPlayerPawnBase", "m_flFlashOverlayAlpha" ) )
			flash = *alpha;
		/* effect taken off the screen = nothing to see through */
		if ( GET_VARIABLE( g_variables.m_remove_smoke, bool ) )
			smoke = 0.f;
		if ( GET_VARIABLE( g_variables.m_remove_flash, bool ) )
			flash *= GET_VARIABLE( g_variables.m_remove_flash_opacity, float ) * 0.01f;
	}
	using clock_t_     = std::chrono::steady_clock;
	static auto s_last = clock_t_::now( );
	const auto now     = clock_t_::now( );
	g_smoke            = g_fade.step( smoke, std::min( std::chrono::duration< float >( now - s_last ).count( ), 0.1f ) );
	s_last             = now;
	g_flash = flash;

	std::lock_guard lock( g_map_lock );
	g_map = std::move( map );
}

void n_blind_wire::on_present( )
{
	map_t map;
	if ( enabled( ) ) {
		std::lock_guard lock( g_map_lock );
		map = g_map;
	}
	if ( map == g_uploaded )
		return;

	g_ready    = false;
	g_uploaded = map;
	if ( !map ) {
		g_pass.drop_map( );
		return;
	}
	const bool ok = g_pass.create( n_fx::device( ) ) && g_pass.upload( n_fx::device( ), *map );
	g_ready       = ok;
	if ( ok ) {
		MESSAGE_INFO( "[f_screen] blind wire: map on the gpu, %u tris %u lines", g_pass.m_triangle_vertices / 3, g_pass.m_line_vertices / 2 );
	} else {
		MESSAGE_ERROR( "[f_screen] blind wire: map upload FAILED" );
	}
}

void n_blind_wire::on_draw_flash( const void* caller ) { g_post_hud = std::memcmp( caller, k_view_caller, sizeof( k_view_caller ) ) != 0; }

bool n_blind_wire::run( n_fx::frame_t& frame, const float ( *view_proj )[ 4 ] )
{
	drop_late( );
	if ( !view_proj || !g_ready )
		return false;

	n_scene_depth::view_t depth{ };
	n_scene_depth::get( depth );
	if ( wait_for_white( g_post_hud, g_flash.load( ) ) ) {
		g_late.m_on = true;
		std::memcpy( g_late.m_view_proj, view_proj, sizeof( g_late.m_view_proj ) );
		g_late.m_depth = depth;
		return false;
	}
	const bool drawn = paint( frame, view_proj, depth, false );
	if ( depth.m_srv )
		depth.m_srv->Release( );
	return drawn;
}

bool n_blind_wire::run_late( n_fx::frame_t& frame )
{
	if ( !g_late.m_on )
		return false;
	n_scene_depth::own( true );
	const bool drawn = g_ready && paint( frame, g_late.m_view_proj, g_late.m_depth, true );
	n_scene_depth::own( false );
	drop_late( );
	return drawn;
}

void n_blind_wire::release( )
{
	g_ready = false;
	drop_late( );
	g_pass.release( );
	g_uploaded.reset( );
}
