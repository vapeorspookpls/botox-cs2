#include "scene_cover.h"
#include "fx.h"
#include "../world/vp_grenadefx.h"
#include "../world/vp_sky.h"
#include "../world/vp_sky_shader.h"
#include "../../utils/utils.h"

#include <algorithm>
#include <cmath>
#include <cstring>

/* client 1.42.0.1, order: scene -> MboitFinalPass ( ONE, INV_SRC_ALPHA ) -> OverlaySmoke ( SRC_ALPHA, INV_SRC_ALPHA ) -> tonemap -> Legacy Sniper Scope
   ( opaque, n_vp_sky_shader::k_scope ) -> FlashbangOverlay ( ONE, ONE, linear light ) -> hud point. while playing the white comes after the hud instead,
   over everything already. blend states are from the vcs files, the draws are read as they come anyway */
namespace
{
	const std::string k_depth_body = std::string( n_vp_sky_shader::k_scope ) + R"(
#ifdef MS
Texture2DMS<float> scene_depth:register(t8);
#else
Texture2D<float> scene_depth:register(t8);
#endif
float main(float2 uv:TEXCOORD0,float4 pos:SV_Position):SV_Target{
	float2 r,g,b;
	scope_lens(pos.xy*c0.zw,c0.xy,r,g,b);
	int2 p=int2(min(g*c1.xy,c1.xy-1.0));
#ifdef MS
	return scene_depth.Load(p,0);
#else
	return scene_depth.Load(int3(p,0));
#endif
})";
	const std::string k_depth[ 2 ] = { k_depth_body, "#define MS 1\n" + k_depth_body };

	/* s0 = picture, s1 = cleaned one, s2 = after the passes, s3 = left under smoke ( r ) and inside smoke ( g ), s4 = white, s5 = left under the white.
	   c0.xy size, c1 = undo lens, smoke opacity, has smoke, has white */
	const std::string k_common = std::string( n_vp_sky_shader::k_scope ) + R"(
float3 to_lin(float3 c){return c<=0.04045?c/12.92:pow((abs(c)+0.055)/1.055,2.4);}
float3 to_srgb(float3 c){c=saturate(c);return c<=0.0031308?c*12.92:1.055*pow(c,1.0/2.4)-0.055;}
void cover(float2 uv,out float top,out float smoke,out float3 white){
	float2 r=uv,g=uv,b=uv;
	top=1.0;smoke=1.0;white=0.0;
	if(scope_row.x>0.5){float light=scope_lens(uv*c0.xy,c0.xy,r,g,b);if(c1.x>0.5)top=light;}
	if(c1.z>0.5){float2 left=tex2D(s3,g).rg;smoke=(1.0-c1.y*(1.0-left.r))*left.g;}
	if(c1.w>0.5){white=tex2Dpt(s4,uv).rgb;top*=tex2Dpt(s5,uv).r;}
}
)";
	const std::string k_clean = k_common + R"(
float4 main(float2 uv:TEXCOORD0):SV_Target{
	float4 p=tex2Dpt(s0,uv);float top,smoke;float3 white;
	cover(uv,top,smoke,white);
	return float4(to_srgb(max(to_lin(p.rgb)-white,0.0)/max(top,0.001)),p.a);
})";
	const std::string k_close = k_common + R"(
float4 main(float2 uv:TEXCOORD0):SV_Target{
	float4 p=tex2Dpt(s0,uv);float3 clean=tex2Dpt(s1,uv).rgb,done=tex2Dpt(s2,uv).rgb;
	[branch]if(all(clean==done))return p;
	float top,smoke;float3 white;
	cover(uv,top,smoke,white);
	return float4(to_srgb(to_lin(p.rgb)+top*smoke*(to_lin(done)-to_lin(clean))),p.a);
})";

	constexpr int k_max_draws = 64; /* per layer, a missed layer end never replays a whole frame */

	struct blend_t {
		ID3D11BlendState* m_state = nullptr;
		D3D11_BLEND m_dest        = D3D11_BLEND_ZERO;
	};

	/* render thread */
	n_scene_cover::e_layer g_layer = n_scene_cover::e_layer::none;
	int g_draws                    = 0;
	n_fx::target_t g_smoke{ }, g_white{ }, g_under_white{ };
	bool g_has_smoke = false, g_has_white = false; /* this frame's */
	blend_t g_left[ 2 ]{ };                       /* write r, write g */

	n_fx::target_t g_before{ }, g_clean{ }, g_after{ }, g_out{ }, g_depth{ };
	bool g_open = false, g_cleaned = false;
	float g_rows[ 26 ][ 4 ]{ };

	bool g_logged[ 4 ]{ }, g_logged_skip = false, g_logged_open = false, g_logged_lens = false, g_logged_fail = false;

	template< class T >
	void safe_release( T*& p )
	{
		if ( p )
			p->Release( );
		p = nullptr;
	}

	struct targets_t {
		explicit targets_t( ID3D11DeviceContext* context ) : m_context( context )
		{
			context->OMGetRenderTargets( D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, m_rtvs, &m_dsv );
			context->OMGetBlendState( &m_blend, m_factor, &m_mask );
			n_scene_depth::own( true );
		}
		~targets_t( )
		{
			m_context->OMSetRenderTargets( D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, m_rtvs, m_dsv );
			m_context->OMSetBlendState( m_blend, m_factor, m_mask );
			n_scene_depth::own( false );
			for ( ID3D11RenderTargetView*& rtv : m_rtvs )
				safe_release( rtv );
			safe_release( m_dsv );
			safe_release( m_blend );
		}
		targets_t( const targets_t& )            = delete;
		targets_t& operator=( const targets_t& ) = delete;

		ID3D11DeviceContext* m_context;
		ID3D11RenderTargetView* m_rtvs[ D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT ]{ };
		ID3D11DepthStencilView* m_dsv = nullptr;
		ID3D11BlendState* m_blend     = nullptr;
		float m_factor[ 4 ]{ };
		UINT m_mask = 0;
	};

	bool size_of( ID3D11RenderTargetView* rtv, D3D11_TEXTURE2D_DESC& out )
	{
		ID3D11Resource* resource = nullptr;
		ID3D11Texture2D* texture = nullptr;
		rtv->GetResource( &resource );
		if ( resource )
			resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &texture ) );
		if ( texture )
			texture->GetDesc( &out );
		const bool ok = texture != nullptr;
		safe_release( texture );
		safe_release( resource );
		return ok;
	}

	/* the game's own "what is left of the picture" factor, its colour thrown away: left *= factor */
	ID3D11BlendState* left_blend( const int channel, const D3D11_BLEND dest )
	{
		blend_t& blend = g_left[ channel ];
		if ( blend.m_state && blend.m_dest == dest )
			return blend.m_state;
		safe_release( blend.m_state );
		D3D11_BLEND_DESC desc{ };
		auto& target                 = desc.RenderTarget[ 0 ];
		target.BlendEnable           = TRUE;
		target.SrcBlend              = D3D11_BLEND_ZERO;
		target.DestBlend             = dest;
		target.SrcBlendAlpha         = D3D11_BLEND_ZERO;
		target.DestBlendAlpha        = D3D11_BLEND_ONE;
		target.BlendOp               = D3D11_BLEND_OP_ADD;
		target.BlendOpAlpha          = D3D11_BLEND_OP_ADD;
		target.RenderTargetWriteMask = static_cast< UINT8 >( channel ? D3D11_COLOR_WRITE_ENABLE_GREEN : D3D11_COLOR_WRITE_ENABLE_RED );
		blend.m_dest                 = dest;
		return SUCCEEDED( n_fx::device( )->CreateBlendState( &desc, &blend.m_state ) ) ? blend.m_state : nullptr;
	}

	/* first draw of the frame clears, later ones have to fit it */
	bool ready( n_fx::target_t& target, const D3D11_TEXTURE2D_DESC& size, const DXGI_FORMAT format, const bool first, const float fill )
	{
		if ( !first )
			return target.m_width == size.Width && target.m_height == size.Height;
		if ( !target.ensure( n_fx::device( ), size.Width, size.Height, format ) )
			return false;
		const float color[ 4 ]{ fill, fill, fill, fill };
		n_fx::context( )->ClearRenderTargetView( target.m_rtv, color );
		return true;
	}

	void fill_rows( const n_fx::frame_t& frame, const n_vp_sky::scope_t& scope )
	{
		std::memset( g_rows, 0, sizeof( g_rows ) );
		g_rows[ 0 ][ 0 ] = static_cast< float >( frame.m_width );
		g_rows[ 0 ][ 1 ] = static_cast< float >( frame.m_height );
		n_vp_sky::scope_rows( scope, &g_rows[ 24 ] );
	}

	void run( ID3D11PixelShader* shader, n_fx::frame_t& frame )
	{
		n_fx::draw( shader, g_out.m_rtv, frame.m_width, frame.m_height,
		            { g_before.m_srv, g_cleaned ? g_clean.m_srv : g_before.m_srv, g_after.m_srv, g_has_smoke ? g_smoke.m_srv : nullptr, g_has_white ? g_white.m_srv : nullptr,
		              g_has_white ? g_under_white.m_srv : nullptr },
		            g_rows[ 0 ], 26 );
		frame.m_context->CopyResource( frame.m_back, g_out.m_texture );
	}
}

void n_scene_cover::preload( )
{
	for ( const std::string& shader : { k_depth[ 0 ], k_depth[ 1 ], k_clean, k_close } )
		n_fx::prefetch( shader );
}

bool n_scene_cover::wants( ) { return n_vp_sky::wanted( ) || n_reflections::wanted( ) || n_ambient_occlusion::wanted( ) || n_depth_fx::wanted( ); }

bool n_scene_cover::is_inside_layer( const char* name ) { return !std::memcmp( name, "OverlaySmoke", sizeof( "OverlaySmoke" ) ); }

void n_scene_cover::on_layer( const e_layer layer )
{
	g_layer = layer;
	g_draws = layer == e_layer::none ? 0 : layer == e_layer::white ? 1 : k_max_draws;
}

void n_scene_cover::on_present( )
{
	on_layer( e_layer::none );
	g_has_smoke = g_has_white = false;
}

void n_scene_cover::after_draw( ID3D11DeviceContext* context, const n_draw_hook::redraw_t& redraw )
{
	if ( g_layer == e_layer::none || !g_draws || n_fx::g_dead || context != n_fx::context( ) )
		return;
	--g_draws;

	const targets_t game( context );
	D3D11_TEXTURE2D_DESC size{ };
	D3D11_BLEND_DESC desc{ };
	if ( game.m_blend )
		game.m_blend->GetDesc( &desc );
	const D3D11_RENDER_TARGET_BLEND_DESC& blend = desc.RenderTarget[ 0 ];
	const bool scales = blend.DestBlend == D3D11_BLEND_INV_SRC_ALPHA || blend.DestBlend == D3D11_BLEND_SRC_ALPHA || blend.DestBlend == D3D11_BLEND_INV_SRC_COLOR ||
	                    blend.DestBlend == D3D11_BLEND_SRC_COLOR;
	if ( !game.m_rtvs[ 0 ] || !size_of( game.m_rtvs[ 0 ], size ) || !blend.BlendEnable || blend.BlendOp != D3D11_BLEND_OP_ADD || ( !scales && blend.DestBlend != D3D11_BLEND_ONE ) ) {
		if ( !g_logged_skip ) {
			g_logged_skip = true;
			MESSAGE_ERROR( "[f_screen] cover: layer %d draw not readable ( target %p blend %d dest %d op %d )", static_cast< int >( g_layer ), static_cast< void* >( game.m_rtvs[ 0 ] ),
			               blend.BlendEnable, static_cast< int >( blend.DestBlend ), static_cast< int >( blend.BlendOp ) );
		}
		return;
	}

	const auto again = [ & ]( const n_fx::target_t& target, ID3D11BlendState* state ) {
		context->OMSetRenderTargets( 1, &target.m_rtv, nullptr );
		context->OMSetBlendState( state, game.m_factor, game.m_mask );
		redraw( );
	};
	if ( g_layer == e_layer::white ) {
		ID3D11BlendState* const left = scales ? left_blend( 0, blend.DestBlend ) : nullptr;
		if ( ( scales && !left ) || !ready( g_white, size, DXGI_FORMAT_R16G16B16A16_FLOAT, true, 0.f ) || !ready( g_under_white, size, DXGI_FORMAT_R16_FLOAT, true, 1.f ) )
			return;
		again( g_white, game.m_blend );
		if ( left )
			again( g_under_white, left );
		g_has_white = true;
	} else {
		const int channel            = g_layer == e_layer::inside_smoke ? 1 : 0;
		ID3D11BlendState* const left = scales ? left_blend( channel, blend.DestBlend ) : nullptr;
		if ( !left || !ready( g_smoke, size, DXGI_FORMAT_R16G16_FLOAT, !g_has_smoke, 1.f ) )
			return;
		again( g_smoke, left );
		g_has_smoke = true;
	}

	if ( bool& logged = g_logged[ static_cast< int >( g_layer ) ]; !logged ) {
		logged = true;
		static constexpr const char* k_names[]{ "", "smoke", "inside smoke", "flash" };
		D3D11_RENDER_TARGET_VIEW_DESC view{ };
		game.m_rtvs[ 0 ]->GetDesc( &view );
		MESSAGE_INFO( "[f_screen] cover: first %s mask %ux%u x%u, game view fmt %d blend %d -> %d", k_names[ static_cast< int >( g_layer ) ], size.Width, size.Height,
		              size.SampleDesc.Count, static_cast< int >( view.Format ), static_cast< int >( blend.SrcBlend ), static_cast< int >( blend.DestBlend ) );
	}
}

void n_scene_cover::open( n_fx::frame_t& frame, const n_vp_sky::scope_t& scope, const bool undo_lens )
{
	on_layer( e_layer::none );
	g_open          = false;
	const bool lens = scope.m_on && undo_lens;
	if ( !g_has_smoke && !g_has_white && !lens )
		return;

	ID3D11PixelShader* const clean = n_fx::pixel_shader( k_clean );
	if ( !clean || !n_fx::pixel_shader( k_close ) )
		return;

	/* everything close needs is made here: a cleaned picture always gets closed */
	const bool ok = n_fx::grab( frame.m_context, frame.m_back, g_before ) && n_fx::grab( frame.m_context, frame.m_back, g_after ) &&
	                g_out.ensure( frame.m_device, frame.m_width, frame.m_height, g_before.m_format ) &&
	                g_clean.ensure( frame.m_device, frame.m_width, frame.m_height, g_before.m_format );
	if ( !ok ) {
		if ( !g_logged_fail ) {
			g_logged_fail = true;
			MESSAGE_ERROR( "[f_screen] cover: targets %ux%u FAILED, depth passes draw over smoke / flash / scope", frame.m_width, frame.m_height );
		}
		return;
	}

	fill_rows( frame, scope );
	g_rows[ 1 ][ 0 ] = lens ? 1.f : 0.f;
	g_rows[ 1 ][ 1 ] = n_vp_grenadefx::smoke_alpha::opacity( );
	g_rows[ 1 ][ 2 ] = g_has_smoke ? 1.f : 0.f;
	g_rows[ 1 ][ 3 ] = g_has_white ? 1.f : 0.f;
	g_cleaned        = false;
	if ( lens || g_has_white ) {
		run( clean, frame );
		frame.m_context->CopyResource( g_clean.m_texture, g_out.m_texture );
		g_cleaned = true;
	}
	g_open = true;

	if ( bool& logged = lens ? g_logged_lens : g_logged_open; !logged ) {
		logged = true;
		MESSAGE_INFO( "[f_screen] cover: first frame %ux%u, smoke %d flash %d scope %d", frame.m_width, frame.m_height, g_has_smoke, g_has_white, scope.m_on );
	}
}

void n_scene_cover::close( n_fx::frame_t& frame )
{
	if ( !g_open )
		return;
	g_open = false;
	frame.m_context->CopyResource( g_after.m_texture, frame.m_back );
	run( n_fx::pixel_shader( k_close ), frame );
}

void n_scene_cover::bend_depth( n_fx::frame_t& frame, const n_vp_sky::scope_t& scope )
{
	n_scene_depth::view_t flat{ };
	if ( !scope.m_on || !n_scene_depth::get( flat ) )
		return;
	ID3D11PixelShader* const shader = n_fx::pixel_shader( k_depth[ flat.m_samples > 1 ? 1 : 0 ] );
	if ( shader && g_depth.ensure( frame.m_device, flat.m_width, flat.m_height, DXGI_FORMAT_R32_FLOAT ) ) {
		fill_rows( frame, scope );
		g_rows[ 1 ][ 0 ] = static_cast< float >( flat.m_width );
		g_rows[ 1 ][ 1 ] = static_cast< float >( flat.m_height );
		g_rows[ 0 ][ 2 ] = g_rows[ 0 ][ 0 ] / g_rows[ 1 ][ 0 ];
		g_rows[ 0 ][ 3 ] = g_rows[ 0 ][ 1 ] / g_rows[ 1 ][ 1 ];
		n_fx::draw( shader, g_depth.m_rtv, g_depth.m_width, g_depth.m_height, { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, flat.m_srv }, g_rows[ 0 ], 26 );
		n_scene_depth::replace( g_depth.m_srv, g_depth.m_width, g_depth.m_height );
	}
	flat.m_srv->Release( );
}

void n_scene_cover::unbend_depth( ) { n_scene_depth::replace( nullptr, 0, 0 ); }

/* unload thread, lock held, g_dead set: no draw or hud point can make them again */
void n_scene_cover::release( )
{
	on_present( );
	unbend_depth( );
	g_open = false;
	for ( n_fx::target_t* const target : { &g_smoke, &g_white, &g_under_white, &g_before, &g_clean, &g_after, &g_out, &g_depth } )
		target->release( );
	for ( blend_t& blend : g_left )
		safe_release( blend.m_state );
}
