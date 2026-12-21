// built + run by scene_cover_test.bat: the real scene_cover.cpp + fx.cpp on a software gpu. truth = effect first, then the game's smoke / lens / white over it
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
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

#include "fx_under_test.cpp"
#include "../core/features/screen/scene_cover.h"
#include "../core/features/world/vp_grenadefx.h"
#include "../core/features/world/vp_sky.h"
#include "../core/features/world/vp_sky_shader.h"
#include "scene_cover_under_test.cpp"

using Microsoft::WRL::ComPtr;
using picture_t = std::vector< unsigned char >;
using n_scene_cover::e_layer;
constexpr UINT W = 640, H = 360;

ComPtr< ID3D11Device > dev;
ComPtr< ID3D11DeviceContext > ctx;

/* ---- what scene_cover.cpp asks the rest of the dll ---- */
ComPtr< ID3D11ShaderResourceView > g_flat;
n_scene_depth::view_t g_bent{ };
float g_opacity = 1.f;
bool g_own      = false;
bool n_vp_sky::wanted( ) { return true; }
bool n_reflections::wanted( ) { return false; }
bool n_ambient_occlusion::wanted( ) { return false; }
bool n_depth_fx::wanted( ) { return false; }
float n_vp_grenadefx::smoke_alpha::opacity( ) { return g_opacity; }
void n_scene_depth::own( const bool on ) { g_own = on; }
void n_scene_depth::replace( ID3D11ShaderResourceView* srv, const UINT w, const UINT h ) { g_bent = { srv, w, h, 1 }; }
bool n_scene_depth::get( view_t& out )
{
	out = g_bent.m_srv ? g_bent : view_t{ g_flat.Get( ), W, H, 1 };
	out.m_srv->AddRef( );
	return true;
}

void check( const bool ok, const std::string& what )
{
	std::printf( "%s %s\n", ok ? "ok  " : "FAIL", what.c_str( ) );
	if ( !ok )
		std::exit( 1 );
}

ID3D11PixelShader* shader( const std::string& body )
{
	for ( int i = 0; i < 3000; ++i ) {
		if ( ID3D11PixelShader* const ready = n_fx::pixel_shader( body ) )
			return ready;
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
	}
	check( false, "shader compiles" );
	return nullptr;
}

/* the game's target: typeless, drawn to through an srgb view */
struct surface_t {
	ComPtr< ID3D11Texture2D > m_texture;
	ComPtr< ID3D11RenderTargetView > m_rtv;
	ComPtr< ID3D11ShaderResourceView > m_srv;
	explicit surface_t( const UINT samples = 1 )
	{
		const D3D11_TEXTURE2D_DESC d{ W, H, 1, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, { samples, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE };
		bool ok = SUCCEEDED( dev->CreateTexture2D( &d, nullptr, &m_texture ) );
		const D3D11_RENDER_TARGET_VIEW_DESC rd{ DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, samples > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D };
		ok = ok && SUCCEEDED( dev->CreateRenderTargetView( m_texture.Get( ), &rd, &m_rtv ) );
		const D3D11_SHADER_RESOURCE_VIEW_DESC sd{ DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, D3D11_SRV_DIMENSION_TEXTURE2D, { 0, 1 } };
		if ( samples == 1 )
			ok = ok && SUCCEEDED( dev->CreateShaderResourceView( m_texture.Get( ), &sd, &m_srv ) );
		if ( !ok )
			check( false, "surface" );
	}
};

picture_t pixels( ID3D11Texture2D* source )
{
	D3D11_TEXTURE2D_DESC d{ };
	source->GetDesc( &d );
	ComPtr< ID3D11Texture2D > flat = source, read;
	if ( d.SampleDesc.Count > 1 ) {
		d.SampleDesc.Count = 1;
		dev->CreateTexture2D( &d, nullptr, &flat );
		ctx->ResolveSubresource( flat.Get( ), 0, source, 0, DXGI_FORMAT_R8G8B8A8_UNORM );
	}
	d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	D3D11_MAPPED_SUBRESOURCE m{ };
	dev->CreateTexture2D( &d, nullptr, &read );
	ctx->CopyResource( read.Get( ), flat.Get( ) );
	if ( FAILED( ctx->Map( read.Get( ), 0, D3D11_MAP_READ, 0, &m ) ) )
		check( false, "readback" );
	picture_t out( W * H * 4 );
	for ( UINT y = 0; y < H; ++y )
		std::memcpy( &out[ y * W * 4 ], static_cast< const unsigned char* >( m.pData ) + y * m.RowPitch, W * 4 );
	ctx->Unmap( read.Get( ), 0 );
	return out;
}

const std::string k_scene = "float4 main(float2 uv:TEXCOORD0):SV_Target{float post=frac(uv.x*16.0)<0.1?0.05:0.0;return float4(0.03+0.25*uv.y+post,0.05+0.2*uv.x,0.12,1.0);}";
/* 0 left of a quarter, 1 right of three quarters */
const std::string k_smoke = "float4 main(float2 uv:TEXCOORD0):SV_Target{float a=saturate(uv.x*2.0-0.5);return float4(float3(0.2,0.2,0.2)*(c0.x>0.5?1.0:a),a*c0.y);}";
const std::string k_white = "float4 main(float2 uv:TEXCOORD0):SV_Target{return float4(c0.xxx,0.0);}";
const std::string k_lens  = std::string( n_vp_sky_shader::k_scope ) + "float4 main(float2 uv:TEXCOORD0,float4 pos:SV_Position):SV_Target{float2 r,g,b;float l=scope_lens(pos.xy,c0.xy,r,g,b);"
                                                                     "return float4(float3(tex2D(s0,r).r,tex2D(s0,g).g,tex2D(s0,b).b)*l,1.0);}";
/* fog by depth, on raw values like the passes do */
const std::string k_effect = "Texture2D<float> scene_depth:register(t8);float4 main(float2 uv:TEXCOORD0):SV_Target{float4 c=tex2Dpt(s0,uv);"
                             "float d=scene_depth.Load(int3(uv*float2(640,360),0));return float4(lerp(c.rgb,float3(0.9,0.4,0.2),d),c.a);}";

ComPtr< ID3D11BlendState > blend( const bool on, const D3D11_BLEND from, const D3D11_BLEND to )
{
	D3D11_BLEND_DESC d{ };
	d.RenderTarget[ 0 ] = { on, from, to, D3D11_BLEND_OP_ADD, D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL };
	ComPtr< ID3D11BlendState > out;
	dev->CreateBlendState( &d, &out );
	return out;
}

/* game draw + what our draw hook does after it */
void game_draw( const std::string& body, const float ( &c )[ 4 ], ID3D11RenderTargetView* rtv, ID3D11BlendState* state )
{
	static n_fx::target_t dummy{ };
	dummy.ensure( dev.Get( ), W, H, DXGI_FORMAT_R8G8B8A8_UNORM );
	n_fx::draw( shader( body ), dummy.m_rtv, W, H, { }, c, 1 ); /* binds shaders, viewport, constants */
	const float factor[ 4 ]{ 1.f, 1.f, 1.f, 1.f };
	ctx->OMSetRenderTargets( 1, &rtv, nullptr );
	ctx->OMSetBlendState( state, factor, 0xffffffff );
	const auto again = [] { ctx->Draw( 3, 0 ); };
	again( );
	n_scene_cover::after_draw( ctx.Get( ), { []( const void* f ) { ( *static_cast< const decltype( again )* >( f ) )( ); }, &again } );
	ComPtr< ID3D11RenderTargetView > now;
	ComPtr< ID3D11BlendState > now_state;
	float now_factor[ 4 ]{ };
	UINT mask = 0;
	ctx->OMGetRenderTargets( 1, &now, nullptr );
	ctx->OMGetBlendState( &now_state, now_factor, &mask );
	if ( now.Get( ) != rtv || now_state.Get( ) != state || now_factor[ 0 ] != 1.f || g_own )
		check( false, "game pipeline put back" );
}

void draw_scene( ID3D11RenderTargetView* rtv ) { n_fx::draw( shader( k_scene ), rtv, W, H, { }, nullptr, 0 ); }

void effect( n_fx::frame_t& frame )
{
	static n_fx::target_t copy{ }, out{ };
	n_scene_depth::view_t depth{ };
	n_scene_depth::get( depth );
	ID3D11ShaderResourceView* const picture = n_fx::grab( ctx.Get( ), frame.m_back, copy );
	out.ensure( dev.Get( ), W, H, copy.m_format );
	n_fx::draw( shader( k_effect ), out.m_rtv, W, H, { picture, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, depth.m_srv }, nullptr, 0 );
	ctx->CopyResource( frame.m_back, out.m_texture );
	depth.m_srv->Release( );
}

void lens_draw( surface_t& from, surface_t& to, const n_vp_sky::scope_t& scope )
{
	float rows[ 26 ][ 4 ]{ { W, H } };
	n_vp_sky::scope_rows( scope, &rows[ 24 ] );
	n_fx::draw( shader( k_lens ), to.m_rtv.Get( ), W, H, { from.m_srv.Get( ) }, rows[ 0 ], 26 );
}

void in_frame( ID3D11RenderTargetView* rtv, const std::function< void( n_fx::frame_t& ) >& run )
{
	rtv->AddRef( );
	const n_fx::state_guard_t guard( ctx.Get( ) );
	n_fx::frame_t frame{ };
	if ( !n_fx::begin_frame( frame, ctx.Get( ), rtv ) )
		check( false, "frame" );
	run( frame );
	n_fx::end_frame( frame );
}

struct miss_t { double m_mean; double m_share; int m_worst; };
miss_t compare( const picture_t& a, const picture_t& b, const std::function< bool( UINT, UINT ) >& where = {} )
{
	double sum = 0.0;
	int count = 0, far_off = 0, worst = 0;
	for ( UINT y = 0; y < H; ++y )
		for ( UINT x = 0; x < W; ++x ) {
			if ( where && !where( x, y ) )
				continue;
			for ( int c = 0; c < 3; ++c ) {
				const std::size_t i = ( y * W + x ) * 4 + c;
				const int off       = std::abs( a[ i ] - b[ i ] );
				sum += off, ++count, far_off += off > 12, worst = std::max( worst, off );
			}
		}
	return { sum / count, 100.0 * far_off / count, worst };
}
void show( const char* what, const miss_t& now, const miss_t& old )
{
	std::printf( "     %s: mean off %.2f worst %d over 12: %.1f%% | without cover: mean %.2f worst %d over 12: %.1f%%\n", what, now.m_mean, now.m_worst, now.m_share, old.m_mean,
	             old.m_worst, old.m_share );
}

/* scene -> smoke / inside smoke -> lens -> white. truth takes the effect right after the scene */
struct cover_t {
	bool m_smoke = false, m_inside = false, m_white = false;
	float m_power = 0.f;
	n_vp_sky::scope_t m_scope{ };
	UINT m_samples = 1;
};

picture_t play( const cover_t& c, const bool truth, const bool bracket )
{
	const auto premult = blend( true, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA ), alpha = blend( true, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA ),
	           add = blend( true, D3D11_BLEND_ONE, D3D11_BLEND_ONE );
	n_scene_cover::on_present( );
	surface_t scene( c.m_scope.m_on ? 1 : c.m_samples ), lens( c.m_samples );
	draw_scene( scene.m_rtv.Get( ) );
	if ( truth )
		in_frame( scene.m_rtv.Get( ), effect );
	if ( c.m_smoke ) {
		n_scene_cover::on_layer( e_layer::smoke );
		game_draw( k_smoke, { 0.f, 1.f }, scene.m_rtv.Get( ), premult.Get( ) );
	}
	if ( c.m_inside ) {
		n_scene_cover::on_layer( e_layer::inside_smoke );
		game_draw( k_smoke, { 1.f, 0.8f }, scene.m_rtv.Get( ), alpha.Get( ) );
	}
	n_scene_cover::on_layer( e_layer::none );
	surface_t& last = c.m_scope.m_on ? lens : scene;
	if ( c.m_scope.m_on )
		lens_draw( scene, lens, c.m_scope );
	if ( c.m_white ) {
		n_scene_cover::on_layer( e_layer::white );
		game_draw( k_white, { c.m_power }, last.m_rtv.Get( ), add.Get( ) );
	}
	if ( !truth )
		in_frame( last.m_rtv.Get( ), [ & ]( n_fx::frame_t& frame ) {
			if ( bracket ) {
				n_scene_cover::open( frame, c.m_scope, false );
				n_scene_cover::close( frame );
				n_scene_cover::bend_depth( frame, c.m_scope );
				n_scene_cover::open( frame, c.m_scope, true );
			}
			effect( frame );
			n_scene_cover::close( frame );
			n_scene_cover::unbend_depth( );
		} );
	return pixels( last.m_texture.Get( ) );
}

int main( )
{
	check( SUCCEEDED( D3D11CreateDevice( nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx ) ), "warp device" );
	const D3D11_TEXTURE2D_DESC fd{ 4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE };
	ComPtr< ID3D11Texture2D > font;
	ComPtr< ID3D11ShaderResourceView > font_view;
	dev->CreateTexture2D( &fd, nullptr, &font );
	dev->CreateShaderResourceView( font.Get( ), nullptr, &font_view );
	ImGui::g_atlas.TexID = font_view.Get( );
	check( n_fx::acquire( ), "fx device" );

	/* fog 0.9 far, 0.1 on thin posts */
	std::vector< float > z( W * H );
	for ( UINT i = 0; i < W * H; ++i )
		z[ i ] = i % W % 40 < 5 ? 0.1f : 0.9f;
	const D3D11_TEXTURE2D_DESC zd{ W, H, 1, 1, DXGI_FORMAT_R32_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE };
	const D3D11_SUBRESOURCE_DATA init{ z.data( ), W * 4 };
	ComPtr< ID3D11Texture2D > depth;
	dev->CreateTexture2D( &zd, &init, &depth );
	dev->CreateShaderResourceView( depth.Get( ), nullptr, &g_flat );

	n_scene_cover::preload( );
	for ( const std::string& body : { k_depth[ 0 ], k_depth[ 1 ], k_clean, k_close, k_scene, k_smoke, k_white, k_lens, k_effect, k_write_back } )
		shader( body );

	const auto run = [ & ]( const char* name, const cover_t& c, const double mean, const double share ) {
		const picture_t want = play( c, true, false ), got = play( c, false, true ), old = play( c, false, false );
		const miss_t now = compare( got, want ), before = compare( old, want );
		show( name, now, before );
		check( now.m_mean < mean && now.m_share <= share, std::string( name ) + ": like the game's own cover over the finished effect" );
		check( before.m_mean > now.m_mean * 3.0 + 1.0, std::string( name ) + ": check sees the old bug" );
		return got;
	};

	{
		const cover_t c{ };
		check( play( c, false, true ) == play( c, false, false ), "nothing over the scene: effect untouched" );
	}
	for ( const UINT samples : { 1u, 4u } ) {
		std::printf( "-- target x%u\n", samples );
		cover_t c{ };
		c.m_samples = samples;
		c.m_smoke   = true;
		run( "smoke", c, 8.0, 30.0 );
		const picture_t want = play( c, true, false ), got = play( c, false, true );
		check( compare( got, want, []( UINT x, UINT ) { return x > W * 3 / 4 + 2; } ).m_worst <= 1, "full smoke: nothing comes through" );
		check( compare( got, want, []( UINT x, UINT ) { return x < W / 4 - 2; } ).m_worst <= 1, "next to the smoke: effect whole" );
		c.m_inside = true;
		run( "smoke + inside smoke", c, 8.0, 30.0 );
		c.m_smoke = c.m_inside = false;
		c.m_white = true;
		for ( const float power : { 0.05f, 0.3f } ) {
			c.m_power = power;
			run( "flash", c, 1.0, 1.0 );
		}
		c.m_power = 1.f;
		check( compare( play( c, false, true ), play( c, true, false ) ).m_worst == 0, "full flash: white only" );
	}
	for ( const n_vp_sky::scope_t& scope : { n_vp_sky::scope_t{ true, 0.f, { }, 1, 0 }, n_vp_sky::scope_t{ true, 0.1f, { 6.f, -9.f }, 2, 12 } } ) {
		std::printf( "-- scope inaccuracy %.2f\n", scope.m_inaccuracy );
		cover_t c{ };
		c.m_scope            = scope;
		const picture_t got  = run( "scope", c, 1.5, 5.0 );
		const miss_t corners  = compare( got, picture_t( W * H * 4, 0 ), [ & ]( UINT x, UINT y ) {
            return std::hypot( x + 0.5f - W * 0.5f + 1.2f * scope.m_bob[ 0 ], y + 0.5f - H * 0.5f + 1.2f * scope.m_bob[ 1 ] ) > 0.43f * H;
        } );
		check( corners.m_worst == 0, "outside the lens stays black" );
		c.m_samples = 4, c.m_white = true, c.m_power = 0.1f;
		run( "scope + flash x4", c, 2.0, 6.0 );
		c.m_white = false, c.m_smoke = true;
		run( "scope + smoke x4", c, 6.0, 20.0 );
	}

	/* layers */
	{
		surface_t s{ };
		const auto add = blend( true, D3D11_BLEND_ONE, D3D11_BLEND_ONE ), opaque = blend( false, D3D11_BLEND_ONE, D3D11_BLEND_ZERO );
		n_scene_cover::on_present( );
		game_draw( k_white, { 0.5f }, s.m_rtv.Get( ), add.Get( ) );
		check( !g_has_white && !g_has_smoke, "no layer open: draws ignored" );
		n_scene_cover::on_layer( e_layer::white );
		game_draw( k_white, { 0.5f }, s.m_rtv.Get( ), add.Get( ) );
		check( g_has_white && !g_draws, "flash layer: first draw only" );
		n_scene_cover::on_present( );
		check( !g_has_white, "next frame starts clean" );
		n_scene_cover::on_layer( e_layer::smoke );
		game_draw( k_white, { 0.5f }, s.m_rtv.Get( ), opaque.Get( ) );
		check( !g_has_smoke, "draw without a blend is no cover" );
		check( n_scene_cover::is_inside_layer( "OverlaySmoke" ) && !n_scene_cover::is_inside_layer( "OverlaySmokeUpdate" ), "layer name whole" );
	}
	n_scene_cover::release( );
	n_fx::release( );
	std::printf( "all good\n" );
}
