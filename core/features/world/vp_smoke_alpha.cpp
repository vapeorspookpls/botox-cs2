#define NOMINMAX
#include "vp_grenadefx.h"
#include "../screen/fx.h"
#include "../../utils/utils.h"
#include "../../menu/menu_deps.h"

#include <algorithm>
#include <cmath>
#include <cstring>

/* amphs features/world/impl/smoke_alpha.cpp: cs2 smoke is moment based oit, the "MboitFinalPass" layer composes it over the scene with ONE
   fullscreen draw ( target' = A * ( 1 - a ) + c * a ). copy the target before ( A ) and after ( B ) that draw, then target = lerp( A, B, f ):
   the whole smoke at opacity f, shape and shading kept. lerp drawn with n_fx::draw ( per sample on msaa targets ) */
namespace
{
	const std::string k_ps = "float4 main(float2 uv:TEXCOORD0,float4 pos:SV_Position):SV_Target{"
	                         "int3 p=int3((int2)pos.xy,0);return lerp(s0.Load(p),s1.Load(p),c0.x);}";
	const std::string k_ps_ms = "Texture2DMS<float4> gfx_before:register(t8);Texture2DMS<float4> gfx_after:register(t9);"
	                            "float4 main(float2 uv:TEXCOORD0,float4 pos:SV_Position,uint si:SV_SampleIndex):SV_Target{"
	                            "int2 p=(int2)pos.xy;return lerp(gfx_before.Load(p,si),gfx_after.Load(p,si),c0.x);}";

	template< class T >
	void safe_release( T*& p )
	{
		if ( p ) {
			p->Release( );
			p = nullptr;
		}
	}

	struct copy_pair_t {
		ID3D11Texture2D* m_tex[ 2 ]{ };
		ID3D11ShaderResourceView* m_srv[ 2 ]{ };
		UINT m_width = 0, m_height = 0, m_mips = 0, m_samples = 1, m_quality = 0;
		DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
	};

	struct state_t {
		ID3D11PixelShader* m_ps    = nullptr;
		ID3D11PixelShader* m_ps_ms = nullptr;
		copy_pair_t m_copies{ };
		bool m_want     = false;
		float m_opacity = 1.f;
		bool m_window = false, m_armed = false;
		ID3D11RenderTargetView* m_rtv = nullptr;
		ID3D11Resource* m_res         = nullptr;
		bool m_logged_first = false, m_logged_msaa = false, m_logged_unusable = false, m_logged_shader = false;
	} g{ };

	DXGI_FORMAT srv_format( const DXGI_FORMAT format )
	{
		switch ( format ) {
		case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
		case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
		case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
		case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
		case DXGI_FORMAT_R32G32B32A32_TYPELESS: return DXGI_FORMAT_R32G32B32A32_FLOAT;
		default: return format;
		}
	}

	void release_copies( )
	{
		for ( int i = 0; i < 2; ++i ) {
			safe_release( g.m_copies.m_srv[ i ] );
			safe_release( g.m_copies.m_tex[ i ] );
		}
		g.m_copies = { };
	}

	void disarm( )
	{
		safe_release( g.m_rtv );
		safe_release( g.m_res );
		g.m_armed = false;
	}

	bool texture_desc( ID3D11Resource* resource, D3D11_TEXTURE2D_DESC& out )
	{
		ID3D11Texture2D* texture = nullptr;
		if ( !resource || FAILED( resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &texture ) ) ) || !texture )
			return false;
		texture->GetDesc( &out );
		texture->Release( );
		return true;
	}

	/* two copies with the target's own desc ( CopyResource needs it ), srv bind only; rebuilt when the target changes */
	bool ensure_copies( const D3D11_TEXTURE2D_DESC& td )
	{
		copy_pair_t& c = g.m_copies;
		if ( c.m_tex[ 0 ] && c.m_tex[ 1 ] && c.m_width == td.Width && c.m_height == td.Height && c.m_format == td.Format && c.m_mips == td.MipLevels &&
		     c.m_samples == td.SampleDesc.Count && c.m_quality == td.SampleDesc.Quality )
			return true;
		release_copies( );

		ID3D11Device* const device = n_fx::device( );
		if ( !device )
			return false;
		D3D11_TEXTURE2D_DESC d{ };
		d.Width      = td.Width;
		d.Height     = td.Height;
		d.MipLevels  = td.MipLevels;
		d.ArraySize  = 1;
		d.Format     = td.Format;
		d.SampleDesc = td.SampleDesc;
		d.Usage      = D3D11_USAGE_DEFAULT;
		d.BindFlags  = D3D11_BIND_SHADER_RESOURCE;

		D3D11_SHADER_RESOURCE_VIEW_DESC sd{ };
		sd.Format = srv_format( td.Format );
		if ( td.SampleDesc.Count > 1 )
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
		else {
			sd.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE2D;
			sd.Texture2D.MipLevels = 1;
		}

		for ( int i = 0; i < 2; ++i )
			if ( FAILED( device->CreateTexture2D( &d, nullptr, &c.m_tex[ i ] ) ) || !c.m_tex[ i ] ||
			     FAILED( device->CreateShaderResourceView( c.m_tex[ i ], &sd, &c.m_srv[ i ] ) ) || !c.m_srv[ i ] ) {
				if ( !g.m_logged_unusable ) {
					g.m_logged_unusable = true;
					MESSAGE_ERROR( "[vp_grenadefx] smoke alpha copy %ux%u format %u failed", td.Width, td.Height, static_cast< unsigned >( td.Format ) );
				}
				release_copies( );
				return false;
			}
		c.m_width   = td.Width;
		c.m_height  = td.Height;
		c.m_format  = td.Format;
		c.m_mips    = td.MipLevels;
		c.m_samples = td.SampleDesc.Count;
		c.m_quality = td.SampleDesc.Quality;
		return true;
	}

	/* before the composition draw: keep its target, copy the scene without smoke */
	void arm( ID3D11DeviceContext* context )
	{
		ID3D11RenderTargetView* rtv = nullptr;
		context->OMGetRenderTargets( 1, &rtv, nullptr );
		if ( !rtv )
			return;
		ID3D11Resource* resource = nullptr;
		rtv->GetResource( &resource );
		D3D11_TEXTURE2D_DESC td{ };
		if ( !resource || !texture_desc( resource, td ) || td.ArraySize != 1 || td.MipLevels < 1 ) {
			if ( !g.m_logged_unusable ) {
				g.m_logged_unusable = true;
				MESSAGE_ERROR( "[vp_grenadefx] smoke alpha composition target unusable ( array %u mips %u )", td.ArraySize, td.MipLevels );
			}
			safe_release( resource );
			rtv->Release( );
			return;
		}
		if ( td.SampleDesc.Count > 1 && !g.m_ps_ms ) {
			if ( !g.m_logged_msaa ) {
				g.m_logged_msaa = true;
				MESSAGE_ERROR( "[vp_grenadefx] smoke alpha target msaa x%u and no per sample shader, off", td.SampleDesc.Count );
			}
			resource->Release( );
			rtv->Release( );
			return;
		}
		if ( !ensure_copies( td ) ) {
			resource->Release( );
			rtv->Release( );
			return;
		}
		context->CopyResource( g.m_copies.m_tex[ 0 ], resource );
		g.m_rtv   = rtv;
		g.m_res   = resource;
		g.m_armed = true;
		if ( !g.m_logged_first ) {
			g.m_logged_first = true;
			MESSAGE_INFO( "[vp_grenadefx] smoke alpha first composition: target %ux%u format %u samples %u", td.Width, td.Height, static_cast< unsigned >( td.Format ),
			              td.SampleDesc.Count );
		}
	}

	/* after the draw: copy the scene with smoke, write lerp( A, B, f ) into the target */
	void resolve( ID3D11DeviceContext* context )
	{
		ID3D11RenderTargetView* const rtv = g.m_rtv;
		ID3D11Resource* const resource    = g.m_res;
		g.m_rtv   = nullptr;
		g.m_res   = nullptr;
		g.m_armed = false;
		if ( !rtv || !resource ) {
			if ( rtv )
				rtv->Release( );
			if ( resource )
				resource->Release( );
			return;
		}
		context->CopyResource( g.m_copies.m_tex[ 1 ], resource );
		{
			const n_fx::state_guard_t guard( context );
			const float constants[ 4 ]{ g.m_opacity, 0.f, 0.f, 0.f };
			ID3D11ShaderResourceView* const a = g.m_copies.m_srv[ 0 ];
			ID3D11ShaderResourceView* const b = g.m_copies.m_srv[ 1 ];
			if ( g.m_copies.m_samples > 1 )
				n_fx::draw( g.m_ps_ms, rtv, g.m_copies.m_width, g.m_copies.m_height, { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, a, b },
				            constants, 1 );
			else
				n_fx::draw( g.m_ps, rtv, g.m_copies.m_width, g.m_copies.m_height, { a, b }, constants, 1 );
		}
		rtv->Release( );
		resource->Release( );
	}
}

bool n_vp_grenadefx::smoke_alpha::is_final_layer( const char* name ) { return !std::memcmp( name, "MboitFinalPass", sizeof( "MboitFinalPass" ) ); }

void n_vp_grenadefx::smoke_alpha::preload( )
{
	n_fx::prefetch( k_ps );
	n_fx::prefetch( k_ps_ms );
}

void n_vp_grenadefx::smoke_alpha::on_present( )
{
	/* the window never crosses a frame; armed without its draw = refs dropped */
	g.m_window = false;
	if ( g.m_armed )
		disarm( );

	const float pct  = GET_VARIABLE( g_variables.m_vp_grenadefx_smoke_opacity, float );
	g.m_opacity      = std::clamp( std::isfinite( pct ) ? pct / 100.f : 1.f, 0.f, 1.f );
	const bool want  = GET_VARIABLE( g_variables.m_vp_grenadefx_smoke_transparency, bool ) && !GET_VARIABLE( g_variables.m_remove_smoke, bool ) && g.m_opacity < 0.995f;
	if ( want ) {
		g.m_ps    = n_fx::pixel_shader( k_ps );
		g.m_ps_ms = n_fx::pixel_shader( k_ps_ms );
	}
	g.m_want = want && g.m_ps;
	if ( g.m_want && !g.m_logged_shader ) {
		g.m_logged_shader = true;
		MESSAGE_INFO( "[vp_grenadefx] smoke alpha shaders ready ( msaa variant %s )", g.m_ps_ms ? "ok" : "missing" );
	}
}

bool n_vp_grenadefx::smoke_alpha::wants( ) { return g.m_want; }

float n_vp_grenadefx::smoke_alpha::opacity( ) { return g.m_want ? g.m_opacity : 1.f; }

void n_vp_grenadefx::smoke_alpha::on_layer( const bool final_pass )
{
	if ( final_pass ) {
		g.m_window = g.m_want;
		return;
	}
	/* any other layer closes the window ( the composition draw never came ) */
	g.m_window = false;
	if ( g.m_armed )
		disarm( );
}

void n_vp_grenadefx::smoke_alpha::before_draw( ID3D11DeviceContext* context )
{
	if ( !g.m_want || !g.m_window || g.m_armed || n_fx::g_dead || context != n_fx::context( ) )
		return;
	g.m_window = false; /* the layer's first draw only */
	arm( context );
}

void n_vp_grenadefx::smoke_alpha::after_draw( ID3D11DeviceContext* context )
{
	if ( g.m_armed && !n_fx::g_dead && context == n_fx::context( ) )
		resolve( context );
}

void n_vp_grenadefx::smoke_alpha::release( )
{
	if ( g.m_armed )
		disarm( );
	release_copies( );
	g.m_want = g.m_window = false;
	g.m_ps = g.m_ps_ms = nullptr; /* n_fx owns them */
}
