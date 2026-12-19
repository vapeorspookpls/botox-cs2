// built + run by csgo_crosshair_test.bat: the csgo part of crosshair.cpp on a WARP swapchain, pixels against linear-light math
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include <wrl/client.h>

struct ImVec2 { float x = 0.f, y = 0.f; ImVec2( ) = default; ImVec2( float a, float b ) : x( a ), y( b ) { } };
using ImU32       = unsigned int;
using ImTextureID = void*;
#define IM_COL32( r, g, b, a ) ( ( ImU32 )( a ) << 24 | ( ImU32 )( b ) << 16 | ( ImU32 )( g ) << 8 | ( ImU32 )( r ) )
struct ImDrawList;
struct ImDrawCmd { void* UserCallbackData = nullptr; };
using ImDrawCallback = void ( * )( const ImDrawList*, const ImDrawCmd* );
#define ImDrawCallback_ResetRenderState ( ImDrawCallback )( -1 )

struct vert_t { float x, y, u, v; ImU32 col; };
struct ImDrawList {
	struct item_t { ImDrawCallback cb = nullptr; ImDrawCmd cmd{ }; vert_t v[ 4 ]{ }; void* tex = nullptr; };
	std::vector< item_t > m_items;
	void AddCallback( ImDrawCallback cb, void* data ) { m_items.push_back( { cb, { data } } ); }
	void AddImageQuad( void* t, ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 d, ImVec2 ua, ImVec2 ub, ImVec2 uc, ImVec2 ud, ImU32 col )
	{
		m_items.push_back( { nullptr, { }, { { a.x, a.y, ua.x, ua.y, col }, { b.x, b.y, ub.x, ub.y, col }, { d.x, d.y, ud.x, ud.y, col }, { c.x, c.y, uc.x, uc.y, col } }, t } );
	}
	void AddRectFilled( ImVec2 a, ImVec2 b, ImU32 col ) { AddImageQuad( nullptr, a, { b.x, a.y }, b, { a.x, b.y }, { }, { }, { }, { }, col ); }
};
namespace ImGui
{
	struct io_t { float DeltaTime = 0.01f; void* BackendRendererUserData = nullptr; } g_io;
	void* GetCurrentContext( ) { return &g_io; }
	io_t& GetIO( ) { return g_io; }
	double GetTime( ) { return 1.0; }
}

struct c_color { int v[ 4 ]; int operator[ ]( int i ) const { return v[ i ]; } };
struct {
	int m_csgo_crosshair_style = 1;
	float m_csgo_crosshair_vel_sens = 1.f, m_csgo_crosshair_smooth = 0.f, m_csgo_crosshair_scale = 1.f, m_csgo_crosshair_black = 1.f, m_csgo_crosshair_gap = 0.f,
	      m_csgo_crosshair_aspect = 1.f, m_csgo_crosshair_gap_aspect = 1.f;
	bool m_csgo_crosshair_crisp = true, m_csgo_crosshair_additive = true, m_csgo_crosshair_pips = true, m_csgo_crosshair_arcs = true, m_csgo_crosshair_enemy_red = true,
	     m_csgo_crosshair_linear = true;
	c_color m_csgo_crosshair_color{ { 130, 177, 22, 255 } };
} g_variables;
#define GET_VARIABLE( name, type ) ( name )
struct { float m_width = 64.f, m_height = 64.f; } g_ctx;
namespace n_hud
{
	struct game_t { bool m_local = true, m_alive = true; float m_velocity[ 3 ]{ }; float m_speed = 0.f; int m_flags = 1, m_id_target = 0; bool m_id_enemy = false; };
}

#include "crosshair_under_test.cpp" // cut from crosshair.cpp by the bat

using Microsoft::WRL::ComPtr;
constexpr int N = 64;

void check( const bool ok, const std::string& what )
{
	std::printf( "%s %s\n", ok ? "ok  " : "FAIL", what.c_str( ) );
	if ( !ok )
		std::exit( 1 );
}

struct rig_t {
	ComPtr< ID3D11Device > dev;
	ComPtr< ID3D11DeviceContext > ctx;
	ComPtr< IDXGISwapChain > chain;
	ComPtr< ID3D11VertexShader > vs;
	ComPtr< ID3D11PixelShader > ps;
	ComPtr< ID3D11InputLayout > layout;
	ComPtr< ID3D11RasterizerState > raster;
	ComPtr< ID3D11SamplerState > linear;
	ComPtr< ID3D11ShaderResourceView > white;
	DXGI_FORMAT format{ };
	dx11_backend_t bd{ };

	rig_t( DXGI_SWAP_EFFECT effect, DXGI_FORMAT fmt ) : format( fmt )
	{
		const HWND wnd = CreateWindowA( "STATIC", "", WS_POPUP, 0, 0, N, N, nullptr, nullptr, nullptr, nullptr );
		DXGI_SWAP_CHAIN_DESC sd{ };
		sd.BufferDesc.Width = sd.BufferDesc.Height = N;
		sd.BufferDesc.Format = fmt;
		sd.SampleDesc.Count  = 1;
		sd.BufferUsage       = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		sd.BufferCount       = 2;
		sd.OutputWindow      = wnd;
		sd.Windowed          = TRUE;
		sd.SwapEffect        = effect;
		check( SUCCEEDED( D3D11CreateDeviceAndSwapChain( nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &chain, &dev, nullptr, &ctx ) ), "swapchain" );

		const char* src = "Texture2D t:register(t0);SamplerState s:register(s0);struct V{float4 p:SV_POSITION;float4 c:COLOR;float2 u:TEXCOORD;};"
		                  "V vs(float2 p:POSITION,float2 u:TEXCOORD,float4 c:COLOR){V o;o.p=float4(p.x/32-1,1-p.y/32,0,1);o.c=c;o.u=u;return o;}"
		                  "float4 ps(V i):SV_Target{return i.c*t.Sample(s,i.u);}";
		ComPtr< ID3DBlob > v, p;
		D3DCompile( src, strlen( src ), nullptr, nullptr, nullptr, "vs", "vs_4_0", 0, 0, &v, nullptr );
		D3DCompile( src, strlen( src ), nullptr, nullptr, nullptr, "ps", "ps_4_0", 0, 0, &p, nullptr );
		dev->CreateVertexShader( v->GetBufferPointer( ), v->GetBufferSize( ), nullptr, &vs );
		dev->CreatePixelShader( p->GetBufferPointer( ), p->GetBufferSize( ), nullptr, &ps );
		const D3D11_INPUT_ELEMENT_DESC el[ ] = { { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0 }, { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8 }, { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16 } };
		check( SUCCEEDED( dev->CreateInputLayout( el, 3, v->GetBufferPointer( ), v->GetBufferSize( ), &layout ) ), "layout" );
		D3D11_RASTERIZER_DESC rd{ };
		rd.FillMode = D3D11_FILL_SOLID;
		rd.CullMode = D3D11_CULL_NONE;
		dev->CreateRasterizerState( &rd, &raster );
		D3D11_SAMPLER_DESC smp{ };
		smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		dev->CreateSamplerState( &smp, &linear );
		const UINT one = ~0u;
		const D3D11_TEXTURE2D_DESC td{ 1, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, { 1, 0 }, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE };
		const D3D11_SUBRESOURCE_DATA init{ &one, 4, 0 };
		ComPtr< ID3D11Texture2D > wt;
		dev->CreateTexture2D( &td, &init, &wt );
		dev->CreateShaderResourceView( wt.Get( ), nullptr, &white );
		bd.m_device  = dev.Get( );
		bd.m_context = ctx.Get( );
	}

	std::vector< BYTE > shot( const int bg )
	{
		ImGui::g_io.BackendRendererUserData = &bd;
		ComPtr< ID3D11Texture2D > back;
		chain->GetBuffer( 0, IID_PPV_ARGS( &back ) );
		ComPtr< ID3D11RenderTargetView > rtv;
		check( SUCCEEDED( dev->CreateRenderTargetView( back.Get( ), nullptr, &rtv ) ), "target" );
		const float g = bg / 255.f, clear[ 4 ] = { g, g, g, 1.f };
		ctx->ClearRenderTargetView( rtv.Get( ), clear );
		ctx->OMSetRenderTargets( 1, rtv.GetAddressOf( ), nullptr );

		ImDrawList dl;
		draw_csgo( &dl, { }, N / 2.f, N / 2.f );

		const D3D11_VIEWPORT vp{ 0, 0, N, N, 0, 1 };
		const UINT stride = sizeof( vert_t ), zero = 0;
		ctx->RSSetViewports( 1, &vp );
		ctx->RSSetState( raster.Get( ) );
		ctx->IASetInputLayout( layout.Get( ) );
		ctx->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP );
		ctx->VSSetShader( vs.Get( ), nullptr, 0 );
		ctx->PSSetShader( ps.Get( ), nullptr, 0 );
		ctx->PSSetSamplers( 0, 1, linear.GetAddressOf( ) );
		for ( auto& item : dl.m_items ) {
			if ( item.cb == ImDrawCallback_ResetRenderState )
				continue;
			if ( item.cb ) {
				item.cb( &dl, &item.cmd );
				continue;
			}
			const D3D11_BUFFER_DESC b{ sizeof( item.v ), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER };
			const D3D11_SUBRESOURCE_DATA init{ item.v };
			ComPtr< ID3D11Buffer > vb;
			dev->CreateBuffer( &b, &init, &vb );
			ctx->IASetVertexBuffers( 0, 1, vb.GetAddressOf( ), &stride, &zero );
			ID3D11ShaderResourceView* t = item.tex ? static_cast< ID3D11ShaderResourceView* >( item.tex ) : white.Get( );
			ctx->PSSetShaderResources( 0, 1, &t );
			ctx->Draw( 4, 0 );
		}

		ComPtr< ID3D11RenderTargetView > bound;
		ctx->OMGetRenderTargets( 1, &bound, nullptr );
		check( bound.Get( ) == rtv.Get( ), "own target bound again" );

		D3D11_TEXTURE2D_DESC d{ };
		back->GetDesc( &d );
		d.Usage          = D3D11_USAGE_STAGING;
		d.BindFlags      = d.MiscFlags = 0;
		d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ComPtr< ID3D11Texture2D > st;
		check( SUCCEEDED( dev->CreateTexture2D( &d, nullptr, &st ) ), "staging" );
		ctx->CopyResource( st.Get( ), back.Get( ) );
		D3D11_MAPPED_SUBRESOURCE m{ };
		ctx->Map( st.Get( ), 0, D3D11_MAP_READ, 0, &m );
		std::vector< BYTE > out( N * N * 3 );
		for ( int y = 0; y < N; ++y )
			for ( int x = 0; x < N; ++x ) {
				const UINT px = reinterpret_cast< const UINT* >( static_cast< BYTE* >( m.pData ) + y * m.RowPitch )[ x ];
				for ( int c = 0; c < 3; ++c )
					out[ ( y * N + x ) * 3 + c ] = format == DXGI_FORMAT_R10G10B10A2_UNORM ? static_cast< BYTE >( ( px >> c * 10 & 1023 ) * 255 / 1023 ) : static_cast< BYTE >( px >> c * 8 );
			}
		ctx->Unmap( st.Get( ), 0 );
		return out;
	}
};

float lin( const float c8 ) { const float c = c8 / 255.f; return c <= 0.04045f ? c / 12.92f : std::pow( ( c + 0.055f ) / 1.055f, 2.4f ); }
float enc( float l ) { l = std::clamp( l, 0.f, 1.f ); return 255.f * ( l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow( l, 1.f / 2.4f ) - 0.055f ); }

void near_px( const std::vector< BYTE >& img, const int x, const int y, const float ( &want )[ 3 ], const std::string& what, const float tol = 2.5f )
{
	const BYTE* p = &img[ ( y * N + x ) * 3 ];
	char text[ 160 ];
	sprintf_s( text, "%s: %d %d %d, want %.0f %.0f %.0f", what.c_str( ), p[ 0 ], p[ 1 ], p[ 2 ], want[ 0 ], want[ 1 ], want[ 2 ] );
	check( std::fabs( p[ 0 ] - want[ 0 ] ) <= tol && std::fabs( p[ 1 ] - want[ 1 ] ) <= tol && std::fabs( p[ 2 ] - want[ 2 ] ) <= tol, text );
}

int main( int argc, char** argv )
{
	const int col[ 3 ] = { 130, 177, 22 }, C = N / 2, bg = 110;
	const auto add = [ & ]( const float a, const bool linear, float ( &w )[ 3 ] ) {
		for ( int i = 0; i < 3; ++i )
			w[ i ] = linear ? enc( lin( bg ) + lin( static_cast< float >( col[ i ] ) ) * a ) : std::min( bg + col[ i ] * a, 255.f );
	};
	float w[ 3 ];

	/* one target per process: a second WARP device in the same one gets removed */
	const std::string mode = argc > 1 ? argv[ 1 ] : "flip";
	if ( mode != "deep" ) {
		const DXGI_SWAP_EFFECT effect = mode == "blt" ? DXGI_SWAP_EFFECT_DISCARD : DXGI_SWAP_EFFECT_FLIP_DISCARD;
		rig_t rig( effect, DXGI_FORMAT_R8G8B8A8_UNORM );
		const std::string name = effect == DXGI_SWAP_EFFECT_DISCARD ? "blt " : "flip ";
		const auto img         = rig.shot( bg );
		add( 1.f, true, w );
		near_px( img, C, C, w, name + "dot adds in linear light" );
		add( 0.99f, true, w );
		near_px( img, C, C - 10, w, name + "arm core" );
		add( 0.99f * 127.f / 255.f * lin( 232.f ), true, w );
		for ( float& v : w )
			v = enc( lin( v ) * ( 1.f - 213.f * 170.f / 65025.f ) ); /* black pip lies over the arm's inner end */
		near_px( img, C, C - 7, w, name + "arm taper under black pip" );
		const float ring = enc( lin( bg ) * ( 1.f - 200.f * 136.f / 65025.f ) );
		near_px( img, C - 2, C - 2, { ring, ring, ring }, name + "ring wash" );
		near_px( img, 2, 2, { 110.f, 110.f, 110.f }, name + "frame untouched" );
		if ( argc > 2 )
			std::ofstream( std::string( argv[ 2 ] ) + "/linear.rgb", std::ios::binary ).write( reinterpret_cast< const char* >( img.data( ) ), img.size( ) );

		g_variables.m_csgo_crosshair_linear = false;
		const auto gamma = rig.shot( bg );
		g_variables.m_csgo_crosshair_linear = true;
		add( 1.f, false, w );
		near_px( gamma, C, C, w, name + "linear off = byte add" );
		if ( argc > 2 )
			std::ofstream( std::string( argv[ 2 ] ) + "/gamma.rgb", std::ios::binary ).write( reinterpret_cast< const char* >( gamma.data( ) ), gamma.size( ) );

		rig.ctx->ClearState( );
		rig.ctx->Flush( );
		check( SUCCEEDED( rig.chain->ResizeBuffers( 0, 32, 32, DXGI_FORMAT_UNKNOWN, 0 ) ), name + "backbuffer not pinned, resize works" );
		return 0;
	}

	rig_t deep( DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_FORMAT_R10G10B10A2_UNORM );
	const auto img = deep.shot( bg );
	add( 1.f, false, w );
	near_px( img, C, C, w, "10 bit target falls back to byte add" );
}
