#include "fx.h"

#include "../../../ext/imgui/imgui.h"
#include "../../menu/menu_deps.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace
{
	const char k_copy_shader[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{return float4(tex2D(s0,uv).rgb,1);}";

	/* botox airflow_blur_x / _y: 9 tap gaussian as 5 linear fetches, c0.xy = spread texel along the axis */
	const char k_blur_shader[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{"
	                             "float2 o=c0.xy;"
	                             "float3 c=tex2Dlod(s0,float4(uv,0,0)).rgb*0.2270270;"
	                             "c+=(tex2Dlod(s0,float4(uv+o*1.3846154,0,0)).rgb+tex2Dlod(s0,float4(uv-o*1.3846154,0,0)).rgb)*0.3162162;"
	                             "c+=(tex2Dlod(s0,float4(uv+o*3.2307692,0,0)).rgb+tex2Dlod(s0,float4(uv-o*3.2307692,0,0)).rgb)*0.0702702;"
	                             "return float4(c,1);}";

	const char k_composite_shader[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{return float4(tex2D(s0,uv).rgb,1)*c0;}";

	/* celerity / velocity dual kawase ( both ship the same pair, read from their bytecode ), c0.xy = source texel */
	const char k_kawase_down_shader[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{float2 h=c0.xy*0.5;"
	                                    "return (tex2D(s0,uv)*4+tex2D(s0,uv-h)+tex2D(s0,uv+h)"
	                                    "+tex2D(s0,uv+float2(h.x,-h.y))+tex2D(s0,uv+float2(-h.x,h.y)))/8;}";

	const char k_kawase_up_shader[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{float2 t=c0.xy,h=t*0.5;"
	                                  "return (tex2D(s0,uv+float2(t.x,0))+tex2D(s0,uv-float2(t.x,0))+tex2D(s0,uv+float2(0,t.y))+tex2D(s0,uv-float2(0,t.y))"
	                                  "+(tex2D(s0,uv+h)+tex2D(s0,uv-h)+tex2D(s0,uv+float2(h.x,-h.y))+tex2D(s0,uv+float2(-h.x,h.y)))*2)/12;}";

	/* runs on imgui's own geometry: alpha = its edge aa, colour by screen pixel so dpi / aspect moved vertices still match */
	const char k_panel_shader[] = "#undef COLOR0\n"
	                              "float4 main(float4 pos:SV_POSITION,float4 col:COLOR0,float2 uv:TEXCOORD0):SV_Target{"
	                              "float2 size;s2.GetDimensions(size.x,size.y);return float4(s1.SampleLevel(fx_linear,pos.xy/size,0).rgb,col.a);}";

	n_fx::target_t g_full{ };
	n_fx::target_t g_panel[ 4 ]{ };
	int g_panel_frame = -1;
	n_fx::target_t g_steps[ 4 ]{ };
	n_fx::target_t g_small[ 2 ]{ };

	struct request_t {
		float m_tint[ 4 ]{ };
		int m_passes   = 0;
		float m_spread = 1.f;
	} g_request{ };

	/* menu blur chain: 2x halvings down to ~270 rows, no shimmer */
	struct chain_t {
		UINT m_small_width = 1, m_small_height = 1;
		int m_steps = 0;
	};

	chain_t chain_for( const UINT width, const UINT height )
	{
		UINT w = width, h = height;
		int halvings = 0;

		while ( h / 2 >= 240 && halvings < 5 ) {
			w /= 2;
			h /= 2;
			++halvings;
		}

		return { std::max( w, 1u ), std::max( h, 1u ), std::max( halvings - 1, 0 ) };
	}

	/* one capture a frame, shared by every panel: first one drawn wins */
	void panel_capture( const ImDrawList*, const ImDrawCmd* )
	{
		std::lock_guard lock( n_fx::g_lock );

		ID3D11DeviceContext* const context = n_fx::context( );
		if ( n_fx::g_dead || !context || g_panel_frame == ImGui::GetFrameCount( ) )
			return;

		ID3D11PixelShader* const down = n_fx::pixel_shader( k_kawase_down_shader );
		ID3D11PixelShader* const up   = n_fx::pixel_shader( k_kawase_up_shader );
		if ( !down || !up )
			return;

		const n_fx::state_guard_t guard( context );

		ID3D11RenderTargetView* target = nullptr;
		context->OMGetRenderTargets( 1, &target, nullptr );
		if ( !target )
			return;

		ID3D11Resource* resource = nullptr;
		ID3D11Texture2D* texture = nullptr;
		target->GetResource( &resource );
		target->Release( );
		if ( resource ) {
			resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &texture ) );
			resource->Release( );
		}
		if ( !texture )
			return;

		bool ready = n_fx::grab( context, texture, g_full ) != nullptr;
		texture->Release( );
		for ( UINT i = 0; ready && i < std::size( g_panel ); ++i )
			ready = g_panel[ i ].ensure( n_fx::device( ), std::max( g_full.m_width >> ( i + 1 ), 1u ), std::max( g_full.m_height >> ( i + 1 ), 1u ),
			                             DXGI_FORMAT_R8G8B8A8_UNORM );
		if ( !ready )
			return;

		const auto pass = []( ID3D11PixelShader* shader, const n_fx::target_t& from, const n_fx::target_t& to ) {
			const float texel[ 4 ] = { 1.f / static_cast< float >( from.m_width ), 1.f / static_cast< float >( from.m_height ), 0.f, 0.f };
			n_fx::draw( shader, to.m_rtv, to.m_width, to.m_height, { from.m_srv }, texel, 1 );
		};
		for ( std::size_t i = 0; i < std::size( g_panel ); ++i )
			pass( down, i ? g_panel[ i - 1 ] : g_full, g_panel[ i ] );
		for ( std::size_t i = std::size( g_panel ) - 1; i > 0; --i )
			pass( up, g_panel[ i ], g_panel[ i - 1 ] );

		g_panel_frame = ImGui::GetFrameCount( );
	}

	void panel_bind( const ImDrawList*, const ImDrawCmd* )
	{
		std::lock_guard lock( n_fx::g_lock );

		ID3D11DeviceContext* const context = n_fx::context( );
		if ( n_fx::g_dead || !context || g_panel_frame != ImGui::GetFrameCount( ) )
			return;

		if ( ID3D11PixelShader* const shader = n_fx::pixel_shader( k_panel_shader ) ) {
			ID3D11ShaderResourceView* const views[ 2 ] = { g_panel[ 0 ].m_srv, g_full.m_srv };
			context->PSSetShader( shader, nullptr, 0 );
			context->PSSetShaderResources( 1, 2, views );
		}
	}

	void panel_unbind( const ImDrawList*, const ImDrawCmd* )
	{
		std::lock_guard lock( n_fx::g_lock );

		ID3D11ShaderResourceView* const none[ 2 ]{ };
		if ( ID3D11DeviceContext* const context = n_fx::context( ); context && !n_fx::g_dead )
			context->PSSetShaderResources( 1, 2, none );
	}

	/* imgui draw callback, inside ImGui_ImplDX11_RenderDrawData: blurs everything drawn so far and composites it */
	void blur_callback( const ImDrawList*, const ImDrawCmd* )
	{
		std::lock_guard lock( n_fx::g_lock );

		ID3D11DeviceContext* const context = n_fx::context( );
		if ( n_fx::g_dead || !context || g_request.m_passes <= 0 )
			return;

		ID3D11PixelShader* const copy      = n_fx::pixel_shader( k_copy_shader );
		ID3D11PixelShader* const blur      = n_fx::pixel_shader( k_blur_shader );
		ID3D11PixelShader* const composite = n_fx::pixel_shader( k_composite_shader );
		if ( !copy || !blur || !composite )
			return;

		const n_fx::state_guard_t guard( context );

		ID3D11RenderTargetView* target = nullptr;
		context->OMGetRenderTargets( 1, &target, nullptr );
		if ( !target )
			return;

		ID3D11Resource* resource = nullptr;
		ID3D11Texture2D* texture = nullptr;
		target->GetResource( &resource );
		if ( resource ) {
			resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &texture ) );
			resource->Release( );
		}

		if ( texture ) {
			D3D11_TEXTURE2D_DESC desc{ };
			texture->GetDesc( &desc );

			const chain_t chain       = chain_for( desc.Width, desc.Height );
			ID3D11Device* const device = n_fx::device( );

			bool ready = n_fx::grab( context, texture, g_full ) != nullptr;
			for ( int i = 0; ready && i < chain.m_steps; ++i )
				ready = g_steps[ i ].ensure( device, std::max( desc.Width >> ( i + 1 ), 1u ), std::max( desc.Height >> ( i + 1 ), 1u ), DXGI_FORMAT_R8G8B8A8_UNORM );
			for ( auto& half : g_small )
				ready = ready && half.ensure( device, chain.m_small_width, chain.m_small_height, DXGI_FORMAT_R8G8B8A8_UNORM );

			if ( ready ) {
				ID3D11ShaderResourceView* source = g_full.m_srv;

				/* each 2x linear step = exact 2x2 average, no texel skipped */
				for ( int i = 0; i < chain.m_steps; ++i ) {
					n_fx::draw( copy, g_steps[ i ].m_rtv, g_steps[ i ].m_width, g_steps[ i ].m_height, { source }, nullptr, 0 );
					source = g_steps[ i ].m_srv;
				}

				n_fx::draw( copy, g_small[ 0 ].m_rtv, g_small[ 0 ].m_width, g_small[ 0 ].m_height, { source }, nullptr, 0 );

				const float x_axis[ 4 ] = { g_request.m_spread / static_cast< float >( chain.m_small_width ), 0.f, 0.f, 0.f };
				const float y_axis[ 4 ] = { 0.f, g_request.m_spread / static_cast< float >( chain.m_small_height ), 0.f, 0.f };

				for ( int pass = 0; pass < g_request.m_passes; ++pass ) {
					n_fx::draw( blur, g_small[ 1 ].m_rtv, g_small[ 1 ].m_width, g_small[ 1 ].m_height, { g_small[ 0 ].m_srv }, x_axis, 1 );
					n_fx::draw( blur, g_small[ 0 ].m_rtv, g_small[ 0 ].m_width, g_small[ 0 ].m_height, { g_small[ 1 ].m_srv }, y_axis, 1 );
				}

				n_fx::draw( composite, target, desc.Width, desc.Height, { g_small[ 0 ].m_srv }, g_request.m_tint, 1, n_fx::e_blend::alpha );
			}

			texture->Release( );
		}

		target->Release( );
		g_request.m_passes = 0;
	}
}

/* render thread ( record time ). blurs the whole frame drawn so far: game, our passes, the list up to this call */
bool screen_blur_fullscreen_smooth( ImDrawList* list, const ImU32 tint, const float amount )
{
	if ( !list || !( amount > 0.f ) )
		return false;

	std::lock_guard lock( n_fx::g_lock );
	if ( n_fx::g_dead || !n_fx::acquire( ) )
		return false;

	const ImVec2 display( g_ctx.m_width, g_ctx.m_height );
	if ( display.x < 1.f || display.y < 1.f )
		return false;

	const chain_t chain = chain_for( static_cast< UINT >( display.x ), static_cast< UINT >( display.y ) );

	/* amount 1 = boot screen radius: 5 passes of sigma 1.69 texels at 1/9 = 34 screen px; same px here at the chain's res */
	constexpr float k_tap_sigma = 1.69f, k_boot_sigma = 34.f;
	const float sigma = amount * k_boot_sigma * static_cast< float >( chain.m_small_height ) / display.y;
	const int passes  = std::clamp( static_cast< int >( std::ceil( ( sigma / k_tap_sigma ) * ( sigma / k_tap_sigma ) ) ), 1, 64 );

	const ImVec4 colour = ImGui::ColorConvertU32ToFloat4( tint );

	g_request.m_tint[ 0 ] = colour.x;
	g_request.m_tint[ 1 ] = colour.y;
	g_request.m_tint[ 2 ] = colour.z;
	g_request.m_tint[ 3 ] = colour.w;
	g_request.m_passes    = passes;
	g_request.m_spread    = sigma / ( k_tap_sigma * std::sqrt( static_cast< float >( passes ) ) );

	list->AddCallback( blur_callback, nullptr );
	list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
	return true;
}

/* render thread ( record time ). hazard: null texture on purpose. the backend rebinds its pixel shader only when a command swaps between
   font and plain, null = plain = ours stays. shader not ready = plain shader on a null texture = transparent */
void screen_blur_panel( ImDrawList* list, const ImVec2 min, const ImVec2 max, const float rounding )
{
	{
		std::lock_guard lock( n_fx::g_lock );
		if ( n_fx::g_dead || !n_fx::acquire( ) )
			return;
	}

	list->AddCallback( panel_capture, nullptr );
	list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
	list->AddCallback( panel_bind, nullptr );
	list->AddImageRounded( nullptr, min, max, ImVec2( 0.f, 0.f ), ImVec2( 1.f, 1.f ), IM_COL32_WHITE, rounding );
	list->AddCallback( panel_unbind, nullptr );
	list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
}

void n_screen_blur::preload( )
{
	n_fx::prefetch( k_kawase_down_shader );
	n_fx::prefetch( k_kawase_up_shader );
	n_fx::prefetch( k_panel_shader );
	n_fx::prefetch( k_copy_shader );
	n_fx::prefetch( k_blur_shader );
	n_fx::prefetch( k_composite_shader );
}

void n_screen_blur::release( )
{
	g_full.release( );
	for ( auto& level : g_panel )
		level.release( );
	for ( auto& step : g_steps )
		step.release( );
	for ( auto& half : g_small )
		half.release( );
	g_request = { };
}
