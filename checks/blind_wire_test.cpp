// built + run by blind_wire_test.bat
#define NOMINMAX
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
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

#include "fx_under_test.cpp"
#include "../core/features/screen/blind_wire_draw.h"

using Microsoft::WRL::ComPtr;
using n_vp_mapgeo::Vec3;
constexpr UINT W = 1280, H = 720;
using image_t = std::vector< unsigned char >;

void check( const bool ok, const char* what )
{
	std::printf( "%s %s\n", ok ? "ok  " : "FAIL", what );
	if ( !ok )
		std::exit( 1 );
}

ComPtr< ID3D11Device > dev;
ComPtr< ID3D11DeviceContext > ctx;

/* source view matrix, 90 fov, rows like Math::ViewMatrix */
void camera( const Vec3 eye, const float pitch, const float yaw, float ( &rows )[ 6 ][ 4 ] )
{
	const float p = pitch * 0.0174533f, y = yaw * 0.0174533f, aspect = float( W ) / H, fov = 1.f / 1.3333f; /* 4:3 90 -> 106 wide */
	const float f[ 3 ] = { std::cos( p ) * std::cos( y ), std::cos( p ) * std::sin( y ), -std::sin( p ) }, r[ 3 ] = { std::sin( y ), -std::cos( y ), 0.f };
	const float u[ 3 ] = { std::sin( p ) * std::cos( y ), std::sin( p ) * std::sin( y ), std::cos( p ) };
	const auto row = [ & ]( float* out, const float* axis, const float scale ) {
		for ( int i = 0; i < 3; ++i )
			out[ i ] = axis[ i ] * scale;
		out[ 3 ] = -( axis[ 0 ] * eye.x + axis[ 1 ] * eye.y + axis[ 2 ] * eye.z ) * scale;
	};
	row( rows[ 0 ], r, 1.f / ( aspect * fov ) );
	row( rows[ 1 ], u, 1.f / fov );
	row( rows[ 3 ], f, 1.f );
}

ID3D11PixelShader* shader( const std::string& body )
{
	for ( int i = 0; i < 3000; ++i ) {
		if ( ID3D11PixelShader* const ready = n_fx::pixel_shader( body ) )
			return ready;
		Sleep( 10 );
	}
	check( false, "shader compiles" );
	return nullptr;
}

image_t render( n_blind_wire::pass_t& pass, const float back, float ( &rows )[ 6 ][ 4 ], ID3D11ShaderResourceView* depth = nullptr, const bool ms = false )
{
	n_fx::target_t target{ };
	check( target.ensure( dev.Get( ), W, H, DXGI_FORMAT_R8G8B8A8_UNORM ), "target" );
	const float clear[ 4 ] = { back, back, back, 1.f };
	ctx->ClearRenderTargetView( target.m_rtv, clear );
	ComPtr< ID3D11Buffer > mine, after;
	const D3D11_BUFFER_DESC bd{ 16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER };
	dev->CreateBuffer( &bd, nullptr, &mine );
	ctx->VSSetConstantBuffers( 13, 1, mine.GetAddressOf( ) );
	{
		const n_fx::state_guard_t guard( ctx.Get( ) );
		check( pass.draw( dev.Get( ), ctx.Get( ), shader( ms ? n_blind_wire::k_pixel_ms : n_blind_wire::k_pixel ), target.m_rtv, W, H, depth, rows ), "draw" );
	}
	ctx->VSGetConstantBuffers( 13, 1, &after );
	check( after == mine, "game's vs constants back" );

	const D3D11_TEXTURE2D_DESC d{ W, H, 1, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, { 1, 0 }, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ };
	ComPtr< ID3D11Texture2D > read;
	dev->CreateTexture2D( &d, nullptr, &read );
	ctx->CopyResource( read.Get( ), target.m_texture );
	D3D11_MAPPED_SUBRESOURCE m{ };
	check( SUCCEEDED( ctx->Map( read.Get( ), 0, D3D11_MAP_READ, 0, &m ) ), "readback" );
	image_t out( W * H * 4 );
	for ( UINT y = 0; y < H; ++y )
		std::memcpy( &out[ y * W * 4 ], static_cast< const unsigned char* >( m.pData ) + y * m.RowPitch, W * 4 );
	ctx->Unmap( read.Get( ), 0 );
	target.release( );
	return out;
}

/* pixels that moved off the background */
float covered( const image_t& image, const int back, const UINT x0 = 0, const UINT x1 = W )
{
	int n = 0;
	for ( UINT y = 0; y < H; ++y )
		for ( UINT x = x0; x < x1; ++x )
			n += std::abs( image[ ( y * W + x ) * 4 ] - back ) > 12;
	return float( n ) / float( ( x1 - x0 ) * H );
}

void save( const image_t& image, const std::string& path )
{
	image_t bgra = image;
	for ( std::size_t i = 0; i < bgra.size( ); i += 4 )
		std::swap( bgra[ i ], bgra[ i + 2 ] );
	BITMAPINFOHEADER info{ sizeof( info ), LONG( W ), -LONG( H ), 1, 32, BI_RGB };
	BITMAPFILEHEADER file{ 0x4D42, DWORD( sizeof( file ) + sizeof( info ) + bgra.size( ) ), 0, 0, sizeof( file ) + sizeof( info ) };
	std::ofstream f( path, std::ios::binary );
	f.write( reinterpret_cast< char* >( &file ), sizeof( file ) );
	f.write( reinterpret_cast< char* >( &info ), sizeof( info ) );
	f.write( reinterpret_cast< char* >( bgra.data( ) ), bgra.size( ) );
}

/* depth copy stand in: left half gun ( 0.05 ), right half world ( 0.9 ), half the target's size like fsr */
ComPtr< ID3D11ShaderResourceView > gun_depth( const UINT samples )
{
	const D3D11_TEXTURE2D_DESC d{ W / 2, H / 2, 1, 1, DXGI_FORMAT_R32_FLOAT, { samples, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE };
	ComPtr< ID3D11Texture2D > texture;
	ComPtr< ID3D11RenderTargetView > rtv;
	ComPtr< ID3D11ShaderResourceView > srv;
	check( SUCCEEDED( dev->CreateTexture2D( &d, nullptr, &texture ) ) && SUCCEEDED( dev->CreateRenderTargetView( texture.Get( ), nullptr, &rtv ) ) &&
	           SUCCEEDED( dev->CreateShaderResourceView( texture.Get( ), nullptr, &srv ) ), "depth stand in" );
	const n_fx::state_guard_t guard( ctx.Get( ) );
	n_fx::draw( shader( "float4 main(float2 uv:TEXCOORD0):COLOR0{return uv.x<0.5?0.05:0.9;}" ), rtv.Get( ), W / 2, H / 2, { }, nullptr, 0 );
	return srv;
}

void looks( )
{
	const float smoke[ 4 ] = { 0.f, 0.5f, 1.f, 1.f }, flash[ 4 ] = { 1.f, 0.f, 0.f, 0.5f }, off[ 4 ]{ };
	const auto near_to = []( const float a, const float b ) { return std::fabs( a - b ) < 1e-4f; };
	check( n_blind_wire::look( 0.f, 0.f, smoke, flash ).m_alpha == 0.f, "clear view = nothing" );
	check( near_to( n_blind_wire::look( 0.5f, 0.f, smoke, flash ).m_alpha, 0.5f ) && near_to( n_blind_wire::look( 1.f, 0.f, smoke, flash ).m_rgb[ 2 ], 1.f ), "smoke strength + colour" );
	check( near_to( n_blind_wire::look( 0.f, 1.f, smoke, flash ).m_alpha, 0.5f ) && near_to( n_blind_wire::look( 0.f, 0.3f, smoke, flash ).m_rgb[ 0 ], 1.f ), "full flash ( game's 1.0 ) = full lines, own colour" );
	check( near_to( n_blind_wire::look( 1.f, 1.f, smoke, flash ).m_rgb[ 0 ], 1.f ), "full flash wins over smoke" );
	check( n_blind_wire::look( 1.f, 0.f, off, flash ).m_alpha == 0.f && n_blind_wire::look( 0.f, 1.f, smoke, off ).m_alpha == 0.f, "each toggle alone" );
	check( n_blind_wire::look( NAN, NAN, smoke, flash ).m_alpha == 0.f, "nan = nothing" );
	check( n_blind_wire::wait_for_white( true, 1.f ) && n_blind_wire::wait_for_white( true, 0.16f ), "playing + flashed = lines after the white" );
	check( !n_blind_wire::wait_for_white( false, 1.f ), "spectating: white is under the hud point already" );
	check( !n_blind_wire::wait_for_white( true, 0.f ) && !n_blind_wire::wait_for_white( true, NAN ), "smoke only = under the hud" );
}

/* the game's alpha falls 1.0 / s after leaving. every = paints per game update ( 1 = each frame, 5 = 64 hz under 320 fps ) */
void fades( const int every )
{
	constexpr float dt = 1.f / 320.f;
	n_blind_wire::smoke_fade_t fade{ };
	float alpha = 1.f, out = 0.f;
	for ( int i = 0; i < 320; ++i )
		out = fade.step( alpha, dt );
	check( out == 1.f, "deep in smoke: full, steady" );
	int frames = 0;
	for ( ; out > 0.f && frames < 640; ++frames ) {
		if ( frames % every == 0 )
			alpha = std::max( alpha - dt * every, 0.f );
		out = fade.step( alpha, dt );
	}
	std::printf( "     gone %.2f s after leaving\n", frames * dt );
	check( frames * dt < 0.25f, "lines gone fast after leaving" );
	for ( ; frames < 640; ++frames ) {
		if ( frames % every == 0 )
			alpha = std::max( alpha - dt * every, 0.f );
		if ( fade.step( alpha, dt ) > 0.f )
			check( false, "stays gone while the game's value trails down" );
	}

	/* into thinner smoke, still blind: lines come back */
	fade = { };
	for ( int i = 0; i < 100; ++i )
		fade.step( 1.f, dt );
	for ( alpha = 1.f; alpha > 0.85f; alpha -= dt )
		fade.step( alpha, dt );
	for ( int i = 0; i < 100; ++i )
		out = fade.step( alpha, dt );
	check( out == 1.f, "still in smoke = lines stay" );
	check( n_blind_wire::smoke_fade_t{ }.step( NAN, dt ) == 0.f, "nan smoke = nothing" );
}

int main( int, char** argv )
{
	const std::string dir = argv[ 1 ];
	looks( );
	fades( 1 );
	fades( 5 );
	check( SUCCEEDED( D3D11CreateDevice( nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx ) ), "warp device" );
	g_device = dev.Get( ), g_context = ctx.Get( );
	g_device->AddRef( ), g_context->AddRef( );
	check( create_common( ), "fx common" );

	n_blind_wire::pass_t pass{ };
	check( pass.create( dev.Get( ) ), "pass objects" );

	/* box behind a wall: its lines must not come through */
	{
		auto g = std::make_shared< n_vp_mapgeo::Geometry >( );
		const auto quad = [ & ]( const float x, const float half ) {
			const auto n = std::uint32_t( g->vertices.size( ) );
			g->vertices.insert( g->vertices.end( ), { { x, -half, -half }, { x, half, -half }, { x, half, half }, { x, -half, half } } );
			for ( const auto& [ b, c ] : { std::pair{ 1u, 2u }, std::pair{ 2u, 3u } } )
				g->triangles.push_back( { n, n + b, n + c, 0, 0, n_vp_mapgeo::Solid, 0 } );
		};
		float rows[ 6 ][ 4 ]{ };
		camera( { 0, 0, 0 }, 0, 0, rows );
		rows[ 4 ][ 0 ] = rows[ 4 ][ 3 ] = 1.f;
		quad( 300.f, 20.f );
		check( pass.upload( dev.Get( ), *n_vp_mapgeo::prepare_geometry( g ) ), "small box upload" );
		const float alone = covered( render( pass, 0.f, rows ), 0 );
		check( alone > 0.0003f, "box seen without wall" );
		quad( 200.f, 2000.f ); /* edges off screen but the diagonal, which crosses the middle */
		check( pass.upload( dev.Get( ), *n_vp_mapgeo::prepare_geometry( g ) ), "wall upload" );
		const image_t walled = render( pass, 0.f, rows );
		/* box edge midpoint: right side of the box, off the diagonal */
		bool leak = false;
		const int edge = int( W / 2 + 20.f / 300.f * rows[ 0 ][ 1 ] * -1.f * W / 2 );
		for ( int x = edge - 3; x <= edge + 3; ++x )
			leak |= walled[ ( H / 2 * W + x ) * 4 ] > 12;
		check( !leak && covered( walled, 0 ) > 0.0005f, "wall hides it, wall's own edge drawn" );
	}

	std::ifstream file( dir + "/map.vmdl_c", std::ios::binary );
	const std::vector< std::uint8_t > bytes{ std::istreambuf_iterator< char >( file ), { } };
	auto geometry = std::make_shared< n_vp_mapgeo::Geometry >( );
	std::string error;
	check( n_vp_mapgeo::DecodeResourceGeometry( bytes.data( ), bytes.size( ), *geometry, error ), "mirage decodes" );
	const long long start = ticks( );
	const auto prepared   = n_vp_mapgeo::prepare_geometry( geometry );
	const long long mid   = ticks( );
	check( pass.upload( dev.Get( ), *prepared ), "mirage upload" );
	std::printf( "     %u tris %u lines, upload %.1f ms ( prepare %.1f, worker )\n", pass.m_triangle_vertices / 3, pass.m_line_vertices / 2, tick_seconds( ticks( ) - mid ) * 1000.0,
	             tick_seconds( mid - start ) * 1000.0 );

	struct shot_t { const char* name; Vec3 eye; float pitch, yaw, back; float rgb[ 3 ]; };
	for ( const shot_t& s : { shot_t{ "t_spawn", { 1216, -300, -100 }, 0, 200, 0.45f, { 0.35f, 0.7f, 1.f } }, shot_t{ "mid", { 150, -620, -100 }, 0, 180, 0.45f, { 0.35f, 0.7f, 1.f } },
	                          shot_t{ "a_site", { 100, -2100, 30 }, 0, 150, 1.f, { 20 / 255.f, 70 / 255.f, 190 / 255.f } } } ) {
		float rows[ 6 ][ 4 ]{ };
		camera( s.eye, s.pitch, s.yaw, rows );
		std::memcpy( rows[ 4 ], s.rgb, sizeof( s.rgb ) );
		rows[ 4 ][ 3 ]      = 1.f;
		const int back      = int( std::lround( s.back * 255.f ) );
		const image_t image = render( pass, s.back, rows );
		save( image, dir + "/" + s.name + ".bmp" );
		std::printf( "     %s lines cover %.1f%%\n", s.name, covered( image, back ) * 100.f );
		check( covered( image, back ) > 0.005f && covered( image, back ) < 0.5f, "lines there, picture still there" );
		for ( const UINT samples : { 1u, 4u } ) {
			rows[ 5 ][ 0 ] = rows[ 5 ][ 1 ] = 0.5f, rows[ 5 ][ 2 ] = 0.1f;
			const image_t masked = render( pass, s.back, rows, gun_depth( samples ).Get( ), samples > 1 );
			check( covered( masked, back, 0, W / 2 ) == 0.f && covered( masked, back, W / 2, W ) == covered( image, back, W / 2, W ), samples > 1 ? "gun mask msaa" : "gun mask" );
		}
	}
	pass.release( );
	std::printf( "blind_wire_test: all passed\n" );
	std::fflush( stdout );
	std::_Exit( 0 );
}
