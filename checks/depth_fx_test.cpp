// built + run by depth_fx_test.bat: the real depth_fx.cpp + fx.cpp on a software gpu, scene with known distances
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <wrl/client.h>

#define MESSAGE_INFO( ... ) ( void )0
#define MESSAGE_ERROR( ... ) ( std::printf( __VA_ARGS__ ), std::printf( "\n" ) )
namespace n_console { enum class log_level { WARNING }; }
struct console_stub_t {
	template< n_console::log_level > void print( const char* text ) { std::printf( "%s\n", text ); }
} g_console;
namespace ImGui
{
	struct atlas_t { void* TexID = nullptr; } g_atlas;
	struct io_t { atlas_t* Fonts = &g_atlas; } g_io;
	void* GetCurrentContext( ) { return &g_io; }
	io_t& GetIO( ) { return g_io; }
}
struct CGlobalVars { float CurTime = 12.f; } g_globals;
struct Interfaces { static CGlobalVars* GlobalVars( ) { return &g_globals; } };
struct Math { static const float ( *ViewMatrix( ) )[ 4 ][ 4 ] { return nullptr; } };

#include "fx_under_test.cpp"
#include "../core/config/variables.h"
#include "depth_fx_under_test.cpp" // game includes cut, names fx.cpp has too renamed by the bat

using Microsoft::WRL::ComPtr;
constexpr UINT W = 160, H = 96;
constexpr float k_slice = 0.1f;

ComPtr< ID3D11Device > dev;
ComPtr< ID3D11DeviceContext > ctx;
ComPtr< ID3D11ShaderResourceView > g_scene_srv;
UINT g_scene_samples = 1;

bool n_scene_depth::get( view_t& out )
{
	g_scene_srv->AddRef( );
	out = { g_scene_srv.Get( ), W, H, g_scene_samples };
	return true;
}
float n_scene_depth::gun_slice( ) { return k_slice; }

void check( const bool ok, const std::string& what )
{
	if ( !ok ) {
		std::printf( "FAIL %s\n", what.c_str( ) );
		std::exit( 1 );
	}
	std::printf( "ok   %s\n", what.c_str( ) );
}

/* near wall | far wall, sky on top, 3d skybox strip, gun block at the bottom middle */
constexpr float k_near_wall = 120.f, k_far_wall = 3000.f;
enum class e_what { near_wall, far_wall, sky, skybox, gun };
e_what what_at( const UINT x, const UINT y )
{
	if ( x >= 70 && x < 100 && y >= 70 )
		return e_what::gun;
	if ( y < 12 )
		return e_what::sky;
	if ( y < 20 )
		return e_what::skybox;
	return x < W / 2 ? e_what::near_wall : e_what::far_wall;
}
float raw_of( const e_what what, const float m[ 4 ][ 4 ] )
{
	const auto buffer = [ & ]( const float z ) { return ( m[ 2 ][ 0 ] * z + m[ 2 ][ 3 ] ) / z * 0.95f; };
	switch ( what ) {
	case e_what::near_wall: return buffer( k_near_wall );
	case e_what::far_wall: return buffer( k_far_wall );
	case e_what::sky: return 1.f;
	case e_what::skybox: return 0.97f;
	default: return 0.05f;
	}
}

using picture_t = std::vector< unsigned char >;
picture_t read_pixels( ID3D11Texture2D* source, const UINT bytes )
{
	D3D11_TEXTURE2D_DESC d{ };
	source->GetDesc( &d );
	d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.MiscFlags = 0;
	ComPtr< ID3D11Texture2D > read;
	D3D11_MAPPED_SUBRESOURCE m{ };
	if ( FAILED( dev->CreateTexture2D( &d, nullptr, &read ) ) )
		check( false, "readback texture" );
	ctx->CopyResource( read.Get( ), source );
	if ( FAILED( ctx->Map( read.Get( ), 0, D3D11_MAP_READ, 0, &m ) ) )
		check( false, "readback map" );
	picture_t out( W * H * bytes );
	for ( UINT y = 0; y < H; ++y )
		std::memcpy( &out[ y * W * bytes ], static_cast< const unsigned char* >( m.pData ) + y * m.RowPitch, W * bytes );
	ctx->Unmap( read.Get( ), 0 );
	return out;
}

/* world = soft pattern with no red, gun = pure red, alpha = 77 everywhere */
picture_t scene_picture( )
{
	picture_t p( W * H * 4 );
	for ( UINT y = 0; y < H; ++y )
		for ( UINT x = 0; x < W; ++x ) {
			unsigned char* const c = &p[ ( y * W + x ) * 4 ];
			const bool gun         = what_at( x, y ) == e_what::gun;
			c[ 0 ] = gun ? 255 : 0;
			c[ 1 ] = gun ? 0 : static_cast< unsigned char >( 40 + x );
			c[ 2 ] = gun ? 0 : static_cast< unsigned char >( 40 + y * 2 );
			c[ 3 ] = 77;
		}
	return p;
}

void make_depth( const float m[ 4 ][ 4 ], const UINT samples )
{
	std::vector< float > z( W * H );
	for ( UINT y = 0; y < H; ++y )
		for ( UINT x = 0; x < W; ++x )
			z[ y * W + x ] = raw_of( what_at( x, y ), m );
	D3D11_TEXTURE2D_DESC d{ W, H, 1, 1, DXGI_FORMAT_R32_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE };
	const D3D11_SUBRESOURCE_DATA init{ z.data( ), W * 4 };
	ComPtr< ID3D11Texture2D > flat;
	ComPtr< ID3D11ShaderResourceView > flat_srv;
	check( SUCCEEDED( dev->CreateTexture2D( &d, &init, &flat ) ) && SUCCEEDED( dev->CreateShaderResourceView( flat.Get( ), nullptr, &flat_srv ) ), "scene depth" );
	g_scene_samples = samples;
	g_scene_srv     = flat_srv;
	if ( samples == 1 )
		return;

	/* same scene, x4, gun's left column only half covered ( far side = near wall ) */
	d.Format = DXGI_FORMAT_R32_TYPELESS, d.SampleDesc.Count = samples, d.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
	const D3D11_DEPTH_STENCIL_VIEW_DESC dd{ DXGI_FORMAT_D32_FLOAT, D3D11_DSV_DIMENSION_TEXTURE2DMS };
	const D3D11_SHADER_RESOURCE_VIEW_DESC sd{ DXGI_FORMAT_R32_FLOAT, D3D11_SRV_DIMENSION_TEXTURE2DMS };
	ComPtr< ID3D11Texture2D > ms;
	ComPtr< ID3D11DepthStencilView > dsv;
	check( SUCCEEDED( dev->CreateTexture2D( &d, nullptr, &ms ) ) && SUCCEEDED( dev->CreateDepthStencilView( ms.Get( ), &dd, &dsv ) ) &&
	           SUCCEEDED( dev->CreateShaderResourceView( ms.Get( ), &sd, g_scene_srv.ReleaseAndGetAddressOf( ) ) ),
	       "scene depth x4" );
	D3D11_DEPTH_STENCIL_DESC state{ TRUE, D3D11_DEPTH_WRITE_MASK_ALL, D3D11_COMPARISON_ALWAYS };
	ComPtr< ID3D11DepthStencilState > write;
	dev->CreateDepthStencilState( &state, &write );
	const std::string full = "float main(float2 uv:TEXCOORD0):SV_Depth{return tex2Dpt(s0,uv).r;}";
	const std::string half = "float main(float2 uv:TEXCOORD0):SV_Depth{int2 p=int2(uv*float2(" + std::to_string( W ) + "," + std::to_string( H ) +
	                         "));if(p.x!=70||p.y<70)discard;return s0.Load(int3(p.x-1,p.y,0)).r;}";
	const D3D11_VIEWPORT vp{ 0, 0, W, H, 0, 1 };
	for ( const std::string& body : { full, half } ) {
		ID3D11PixelShader* shader = nullptr;
		for ( int i = 0; i < 1000 && !shader; ++i, std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) ) )
			shader = n_fx::pixel_shader( body );
		check( shader, "depth writer" );
		ctx->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
		ctx->IASetInputLayout( nullptr );
		ctx->VSSetShader( g_vertex_shader, nullptr, 0 );
		ctx->PSSetShader( shader, nullptr, 0 );
		ctx->PSSetSamplers( 1, 1, &g_point );
		ctx->PSSetShaderResources( 0, 1, flat_srv.GetAddressOf( ) );
		ctx->RSSetState( g_raster );
		ctx->RSSetViewports( 1, &vp );
		ctx->OMSetDepthStencilState( write.Get( ), 0 );
		ctx->OMSetBlendState( nullptr, nullptr, &body == &full || body == full ? 0xffffffff : 0x3 );
		ctx->OMSetRenderTargets( 0, nullptr, dsv.Get( ) );
		ctx->Draw( 3, 0 );
	}
	ctx->OMSetRenderTargets( 0, nullptr, nullptr );
}

struct rig_t {
	float m_folded[ 4 ][ 4 ]{ };
	ComPtr< ID3D11Texture2D > m_target;
	ComPtr< ID3D11RenderTargetView > m_view;
	picture_t m_scene = scene_picture( );
	bool m_drawn      = false;

	/* one hud point frame. waits for shaders like the game does: frames go by undrawn */
	picture_t frame( const n_depth_fx::e_pass pass )
	{
		for ( int i = 0; i < 6000; ++i ) {
			ctx->UpdateSubresource( m_target.Get( ), 0, nullptr, m_scene.data( ), W * 4, 0 );
			n_fx::frame_t f{ };
			m_view->AddRef( );
			if ( !n_fx::begin_frame( f, ctx.Get( ), m_view.Get( ) ) )
				check( false, "frame accepted" );
			m_drawn = false;
			for ( const auto p : { n_depth_fx::e_pass::view, n_depth_fx::e_pass::fog, n_depth_fx::e_pass::warp } )
				m_drawn |= n_depth_fx::run( f, m_folded, p ) && p == pass;
			n_fx::end_frame( f );
			if ( m_drawn )
				break;
			if ( g_failed )
				check( false, "pass failed" );
			std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
		}
		return read_pixels( m_target.Get( ), 4 );
	}
};

float lin1000( const float z )
{
	const float d = k_far * ( z - k_near ) / ( z * ( k_far - k_near ) );
	return d / ( 1000.f - d * 999.f );
}

const unsigned char* px( const picture_t& p, const UINT x, const UINT y ) { return &p[ ( y * W + x ) * 4 ]; }
int off( const picture_t& a, const picture_t& b, const UINT x, const UINT y )
{
	int worst = 0;
	for ( int c = 0; c < 4; ++c )
		worst = std::max( worst, std::abs( px( a, x, y )[ c ] - px( b, x, y )[ c ] ) );
	return worst;
}
int worst_in( const picture_t& a, const picture_t& b, const e_what what )
{
	int worst = 0;
	for ( UINT y = 0; y < H; ++y )
		for ( UINT x = 0; x < W; ++x )
			if ( what_at( x, y ) == what )
				worst = std::max( worst, off( a, b, x, y ) );
	return worst;
}
bool alpha_kept( const picture_t& p )
{
	for ( std::size_t i = 3; i < p.size( ); i += 4 )
		if ( p[ i ] != 77 )
			return false;
	return true;
}
#define VAR( name, type ) GET_VARIABLE( g_variables.name, type )

void run_all( rig_t& rig, const float m[ 4 ][ 4 ], const UINT samples )
{
	std::printf( "-- depth x%u\n", samples );
	make_depth( m, samples );
	using e_pass = n_depth_fx::e_pass;

	/* ---- depth rebuild + show depth ---- */
	VAR( m_show_depth, bool ) = true;
	picture_t p               = rig.frame( e_pass::view );
	check( rig.m_drawn, "show depth drawn" );
	const picture_t z = read_pixels( g_depth.m_texture, 8 );
	const auto at     = [ & ]( const UINT x, const UINT y ) { return reinterpret_cast< const float* >( &z[ ( y * W + x ) * 8 ] ); };
	const auto units  = [ & ]( const UINT x, const UINT y ) { return k_near * k_far / ( k_far - at( x, y )[ 0 ] * ( k_far - k_near ) ); };
	std::printf( "     near wall %.2f ( %.0f ), far wall %.1f ( %.0f ), gun %.2f\n", units( 10, 60 ), k_near_wall, units( 150, 60 ), k_far_wall, units( 85, 85 ) );
	check( std::fabs( units( 10, 60 ) - k_near_wall ) < 0.2f && std::fabs( units( 150, 60 ) - k_far_wall ) < 8.f, "distances right at 0 .. 0.95 slice" );
	check( at( 10, 5 )[ 0 ] == 1.f && at( 10, 15 )[ 0 ] == 1.f, "sky + 3d skybox = far" );
	check( at( 85, 85 )[ 1 ] == 1.f && at( 10, 60 )[ 1 ] == 0.f && units( 85, 85 ) < 8.f, "gun mask" );
	if ( samples > 1 )
		check( at( 70, 85 )[ 1 ] == 0.5f && std::fabs( units( 70, 85 ) - k_near_wall ) < 0.2f, "half covered pixel = half gun, depth of the wall behind" );
	for ( const auto& [ x, dist ] : { std::pair{ 10u, k_near_wall }, std::pair{ 150u, k_far_wall } } )
		check( std::abs( px( p, x, 60 )[ 0 ] - static_cast< int >( std::lround( lin1000( dist ) * 255.f ) ) ) <= 2, "show depth grey = csgo value" );
	check( px( p, 10, 5 )[ 0 ] >= 254 && px( p, 85, 85 )[ 0 ] <= 1 && alpha_kept( p ), "show depth: sky white, gun black, alpha kept" );
	for ( const int type : { 1, 2 } ) {
		VAR( m_show_depth_present_type, int ) = type;
		p                                     = rig.frame( e_pass::view );
		check( off( p, rig.m_scene, 10, 60 ) > 10, "show depth type " + std::to_string( type ) );
	}
	VAR( m_show_depth_present_type, int ) = 0;
	VAR( m_show_depth, bool )             = false;

	/* ---- emphasize: focus at the far end, so the gun is out of focus too ---- */
	VAR( m_emphasize, bool )              = true;
	VAR( m_emphasize_spherical, bool )    = false;
	VAR( m_emphasize_focus_depth, float ) = 1.f;
	p                                     = rig.frame( e_pass::view );
	check( worst_in( p, rig.m_scene, e_what::sky ) == 0, "emphasize: in focus untouched" );
	const unsigned char* c = px( p, 10, 60 );
	const int grey         = static_cast< int >( ( 0 + 50 + 160 ) / 3.f * 0.8f + 0.5f );
	check( std::abs( c[ 0 ] - grey ) <= 1 && c[ 0 ] == c[ 1 ] && c[ 1 ] == c[ 2 ], "emphasize: out of focus = grey x blend color" );
	check( px( p, 85, 85 )[ 0 ] == 255 && px( p, 85, 85 )[ 1 ] == 0 && alpha_kept( p ), "emphasize: gun left alone" );
	VAR( m_emphasize_viewmodel, bool ) = true;
	p                                  = rig.frame( e_pass::view );
	check( px( p, 85, 85 )[ 0 ] == px( p, 85, 85 )[ 1 ], "emphasize: include viewmodel" );
	VAR( m_emphasize_viewmodel, bool )    = false;
	VAR( m_emphasize_focus_depth, float ) = 0.f;
	VAR( m_emphasize_spherical, bool )    = true;
	p                                     = rig.frame( e_pass::view );
	check( off( p, rig.m_scene, 150, 60 ) > 10, "emphasize: spherical" );
	VAR( m_emphasize, bool ) = false;

	/* ---- fog ---- */
	VAR( m_adaptive_fog, bool ) = true;
	p                           = rig.frame( e_pass::fog );
	check( worst_in( p, rig.m_scene, e_what::near_wall ) == 0 && worst_in( p, rig.m_scene, e_what::gun ) == 0, "fog: near wall + gun untouched" );
	const float f = std::clamp( ( lin1000( k_far_wall ) - 0.05f ) * 1.5f, 0.f, 0.8f );
	std::printf( "     fog at far wall %.3f, red 0 -> %d, sky red -> %d\n", f, px( p, 150, 60 )[ 0 ], px( p, 10, 5 )[ 0 ] );
	check( px( p, 150, 60 )[ 0 ] >= static_cast< int >( f * f * 230.f ) - 2 && px( p, 10, 5 )[ 0 ] > px( p, 150, 60 )[ 0 ], "fog: grows with distance" );
	check( std::abs( px( p, 10, 5 )[ 0 ] - 0.8f * 0.8f * 230.f ) < 12.f && alpha_kept( p ), "fog: sky at max" );
	VAR( m_adaptive_fog, bool ) = false;

	/* ---- channel shift by depth: 16 px red ---- */
	VAR( m_channel_shift, bool )           = VAR( m_channel_shift_depth, bool ) = true;
	VAR( m_channel_shift_green_x, float )  = 16.f;
	VAR( m_channel_shift_red_x, float )    = VAR( m_channel_shift_blue_x, float ) = 0.f;
	p                                      = rig.frame( e_pass::warp );
	check( worst_in( p, rig.m_scene, e_what::near_wall ) <= 1, "channel shift: near wall untouched" );
	check( std::abs( px( p, 120, 50 )[ 1 ] - ( 40 + 120 + 16 ) ) <= 1 && px( p, 120, 50 )[ 2 ] == 140, "channel shift: far wall green 16 px off, blue still" );
	check( worst_in( p, rig.m_scene, e_what::gun ) == 0 && alpha_kept( p ), "channel shift: gun untouched" );
	VAR( m_channel_shift, bool ) = VAR( m_channel_shift_depth, bool ) = false;

	/* ---- every distort ---- */
	VAR( m_depth_distort, bool )       = true;
	VAR( m_depth_distort_animate, int ) = 0;
	for ( int effect = 0; effect < 10; ++effect ) {
		VAR( m_depth_distort_effect, int )     = effect;
		VAR( m_depth_distort_depth_mode, int ) = 0;
		const std::string name                 = "distort " + std::to_string( effect );
		p                                      = rig.frame( e_pass::warp );
		check( rig.m_drawn, name + " drawn" );
		int moved = 0;
		for ( UINT y = 0; y < H; ++y )
			for ( UINT x = 0; x < W; ++x )
				moved += what_at( x, y ) != e_what::near_wall && off( p, rig.m_scene, x, y ) > 2;
		check( moved > 50, name + ": background bends ( " + std::to_string( moved ) + " px )" );
		check( worst_in( p, rig.m_scene, e_what::near_wall ) <= 1, name + ": foreground stays" );
		check( worst_in( p, rig.m_scene, e_what::gun ) == 0 && alpha_kept( p ), name + ": gun + alpha stay" );

		/* foreground side, no edge protection = worst case for gun smear */
		VAR( m_depth_distort_depth_mode, int ) = 2;
		VAR( m_depth_distort_depth_distance, float ) = 1000.f;
		VAR( m_depth_distort_protect, bool )         = false;
		c_color& border                              = VAR( m_depth_distort_border_color, c_color );
		border                                       = c_color( 0, 255, 0, 255 );
		p                                            = rig.frame( e_pass::warp );
		int red = 0;
		for ( UINT y = 0; y < H; ++y )
			for ( UINT x = 0; x < W; ++x )
				if ( what_at( x, y ) != e_what::gun && !( x >= 68 && x < 102 && y >= 68 ) )
					red += px( p, x, y )[ 0 ] > 40;
		check( red == 0, name + ": no gun ghost in the world ( " + std::to_string( red ) + " px )" );
		VAR( m_depth_distort_protect, bool )         = true;
		VAR( m_depth_distort_depth_distance, float ) = 200.f;
	}
	VAR( m_depth_distort_depth_mode, int ) = 0;
	VAR( m_depth_distort_effect, int )     = 1;
	for ( const int blend : { 0, 5, 15, 30 } ) {
		VAR( m_depth_distort_blend, int ) = blend;
		rig.frame( e_pass::warp );
		check( rig.m_drawn, "blend mode " + std::to_string( blend ) );
	}
	VAR( m_depth_distort_blend, int ) = 0;
	VAR( m_depth_distort, bool )      = false;
	check( !n_depth_fx::wanted( ), "all off = not wanted" );
}

int main( )
{
	check( SUCCEEDED( D3D11CreateDevice( nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx ) ), "warp device" );
	D3D11_TEXTURE2D_DESC d{ W, H, 1, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET };
	rig_t rig;
	dev->CreateTexture2D( &d, nullptr, &rig.m_target );
	const D3D11_SHADER_RESOURCE_VIEW_DESC sd{ DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_SRV_DIMENSION_TEXTURE2D, { 0, 1 } };
	const D3D11_RENDER_TARGET_VIEW_DESC rd{ DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, D3D11_RTV_DIMENSION_TEXTURE2D }; /* worst case: the game's view is srgb */
	ComPtr< ID3D11ShaderResourceView > font;
	check( SUCCEEDED( dev->CreateShaderResourceView( rig.m_target.Get( ), &sd, &font ) ) && SUCCEEDED( dev->CreateRenderTargetView( rig.m_target.Get( ), &rd, &rig.m_view ) ), "target" );
	ImGui::g_atlas.TexID = font.Get( );
	check( n_fx::acquire( ), "fx device" );

	/* source camera at 0, looks down + x, near 7 */
	constexpr float n = 7.f, fa = 30000.f;
	const float m[ 4 ][ 4 ] = { { 0.f, -0.75f, 0.f, 0.f }, { 0.f, 0.f, 1.3f, 0.f }, { fa / ( fa - n ), 0.f, 0.f, -n * fa / ( fa - n ) }, { 1.f, 0.f, 0.f, 0.f } };
	std::memcpy( rig.m_folded, m, sizeof( m ) );
	n_motion_blur_math::fold_depth_range( rig.m_folded, 0.f, 0.95f );
	n_depth_fx::on_override_view( );

	/* every warp variant compiles */
	const auto started = std::chrono::steady_clock::now( );
	std::vector< const std::string* > all;
	for ( int effect = 0; effect <= 10; ++effect ) {
		for ( int blend = 0; blend < ( effect ? 4 : 1 ); ++blend )
			all.push_back( &warp_source( effect, 0, blend ) );
		if ( effect >= 9 )
			all.push_back( &warp_source( effect, 1, 0 ) );
	}
	for ( const std::string* const source : all ) {
		n_fx::prefetch( *source );
		while ( g_compiling > 6 ) /* a few at a time */
			std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
	}
	while ( g_compiling > 0 )
		std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
	int built = 0;
	for ( const std::string* const source : all )
		built += n_fx::pixel_shader( *source ) != nullptr;
	std::printf( "     %d variants in %.1f s\n", built, std::chrono::duration< double >( std::chrono::steady_clock::now( ) - started ).count( ) );
	check( built == 43, "43 warp variants compile" );

	run_all( rig, m, 1 );
	run_all( rig, m, 4 );
	n_depth_fx::release( );
	n_fx::release( );
	std::printf( "all good\n" );
}
