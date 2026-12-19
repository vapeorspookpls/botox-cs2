#include "hud.h"
#include "../misc/misc.h"
#include "../view/view.h"
#include "../../../valve/interfaces/interfaces.h"

#include <d3d11.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>

namespace
{
	constexpr float k_unit_to_px = 2.0f;

	struct settings_t {
		bool aa;
		int blend;
		float color[ 4 ], outline_color[ 4 ];
		float thickness, length, gap;
		bool sides_only, sides[ 4 ];         /* L R B T */
		bool dot, dot_circle;
		bool outline;
		float outline_thick;
		bool outline_sides_only, outline_sides[ 4 ]; /* L R T B */
		bool outline_on_lines, outline_on_dot, outline_blur;
		float outline_blur_radius;
		float aspect, gap_aspect;
		bool dynamic;
		float dynamic_min, dynamic_max, dynamic_ref;
		bool gradient;
		float grad_center[ 4 ], grad_outer[ 4 ], grad_start, grad_end;
		bool taper;
		float taper_near, taper_far;
		bool dot_custom_color;
		float dot_color[ 4 ];
		float rotation;
	};

	struct arm_t {
		float x1, y1, x2, y2;
	};

	/* render thread only: in-game callback and menu preview never overlap */
	bool s_aa = false;

	constexpr int k_blend_count = 122;

	void to_float4( const c_color& c, float out[ 4 ] )
	{
		for ( int i = 0; i < 4; ++i )
			out[ i ] = c[ i ] / 255.f;
	}

	int clamp_blend( const int m )
	{
		return ( m >= 0 && m < k_blend_count ) ? m : 0;
	}

	settings_t read_settings( )
	{
		settings_t s{ };
		s.aa    = GET_VARIABLE( g_variables.m_custom_crosshair_antialias, bool );
		s.blend = clamp_blend( GET_VARIABLE( g_variables.m_custom_crosshair_blend, int ) );

		to_float4( GET_VARIABLE( g_variables.m_custom_crosshair_color, c_color ), s.color );
		to_float4( GET_VARIABLE( g_variables.m_custom_crosshair_outline_color, c_color ), s.outline_color );

		s.thickness  = GET_VARIABLE( g_variables.m_custom_crosshair_thickness, float );
		s.length     = GET_VARIABLE( g_variables.m_custom_crosshair_length, float );
		s.gap        = GET_VARIABLE( g_variables.m_custom_crosshair_gap, float );
		s.sides_only = GET_VARIABLE( g_variables.m_custom_crosshair_sides_only, bool );
		s.sides[ 0 ] = GET_VARIABLE( g_variables.m_custom_crosshair_side_left, bool );
		s.sides[ 1 ] = GET_VARIABLE( g_variables.m_custom_crosshair_side_right, bool );
		s.sides[ 2 ] = GET_VARIABLE( g_variables.m_custom_crosshair_side_bottom, bool );
		s.sides[ 3 ] = GET_VARIABLE( g_variables.m_custom_crosshair_side_top, bool );
		s.dot        = GET_VARIABLE( g_variables.m_custom_crosshair_dot, bool );
		s.dot_circle = GET_VARIABLE( g_variables.m_custom_crosshair_dot_circle, bool );

		s.outline                = GET_VARIABLE( g_variables.m_custom_crosshair_outline, bool );
		s.outline_thick          = GET_VARIABLE( g_variables.m_custom_crosshair_outline_thickness, float );
		s.outline_sides_only     = GET_VARIABLE( g_variables.m_custom_crosshair_outline_sides_only, bool );
		s.outline_sides[ 0 ]     = GET_VARIABLE( g_variables.m_custom_crosshair_outline_side_left, bool );
		s.outline_sides[ 1 ]     = GET_VARIABLE( g_variables.m_custom_crosshair_outline_side_right, bool );
		s.outline_sides[ 2 ]     = GET_VARIABLE( g_variables.m_custom_crosshair_outline_side_top, bool );
		s.outline_sides[ 3 ]     = GET_VARIABLE( g_variables.m_custom_crosshair_outline_side_bottom, bool );
		s.outline_on_lines       = GET_VARIABLE( g_variables.m_custom_crosshair_outline_on_lines, bool );
		s.outline_on_dot         = GET_VARIABLE( g_variables.m_custom_crosshair_outline_on_dot, bool );
		s.outline_blur           = GET_VARIABLE( g_variables.m_custom_crosshair_outline_blur, bool );
		s.outline_blur_radius    = GET_VARIABLE( g_variables.m_custom_crosshair_outline_blur_radius, float );

		s.aspect      = GET_VARIABLE( g_variables.m_custom_crosshair_aspect, float );
		s.gap_aspect  = GET_VARIABLE( g_variables.m_custom_crosshair_gap_aspect, float );
		s.dynamic     = GET_VARIABLE( g_variables.m_custom_crosshair_dynamic, bool );
		s.dynamic_min = GET_VARIABLE( g_variables.m_custom_crosshair_dynamic_min, float );
		s.dynamic_max = GET_VARIABLE( g_variables.m_custom_crosshair_dynamic_max, float );
		s.dynamic_ref = GET_VARIABLE( g_variables.m_custom_crosshair_dynamic_ref, float );

		s.gradient = GET_VARIABLE( g_variables.m_custom_crosshair_gradient, bool );
		to_float4( GET_VARIABLE( g_variables.m_custom_crosshair_gradient_center, c_color ), s.grad_center );
		to_float4( GET_VARIABLE( g_variables.m_custom_crosshair_gradient_outer, c_color ), s.grad_outer );
		s.grad_start = GET_VARIABLE( g_variables.m_custom_crosshair_gradient_start, float );
		s.grad_end   = GET_VARIABLE( g_variables.m_custom_crosshair_gradient_end, float );

		s.taper      = GET_VARIABLE( g_variables.m_custom_crosshair_taper, bool );
		s.taper_near = GET_VARIABLE( g_variables.m_custom_crosshair_taper_near, float );
		s.taper_far  = GET_VARIABLE( g_variables.m_custom_crosshair_taper_far, float );

		s.dot_custom_color = GET_VARIABLE( g_variables.m_custom_crosshair_dot_custom_color, bool );
		to_float4( GET_VARIABLE( g_variables.m_custom_crosshair_dot_color, c_color ), s.dot_color );
		s.rotation = GET_VARIABLE( g_variables.m_custom_crosshair_rotation, float );
		return s;
	}

	ImU32 lerp_color( const ImU32 c0, const ImU32 c1, const float t )
	{
		if ( t <= 0.f )
			return c0;
		if ( t >= 1.f )
			return c1;
		auto l = []( int a, int b, float t ) { return static_cast< int >( a + ( b - a ) * t + 0.5f ); };
		return IM_COL32( l( ( c0 >> 0 ) & 0xFF, ( c1 >> 0 ) & 0xFF, t ), l( ( c0 >> 8 ) & 0xFF, ( c1 >> 8 ) & 0xFF, t ),
		                 l( ( c0 >> 16 ) & 0xFF, ( c1 >> 16 ) & 0xFF, t ), l( ( c0 >> 24 ) & 0xFF, ( c1 >> 24 ) & 0xFF, t ) );
	}

	ImU32 scale_alpha( const ImU32 col, const float t )
	{
		if ( t <= 0.f )
			return col & 0x00FFFFFFu;
		if ( t >= 1.f )
			return col;
		const int a = static_cast< int >( ( ( col >> 24 ) & 0xFF ) * t + 0.5f );
		return ( col & 0x00FFFFFFu ) | ( static_cast< ImU32 >( a ) << 24 );
	}

	/* sub-pixel rect: solid core + 1px fringe at fractional coverage */
	void draw_rect( ImDrawList* dl, const float x1, const float y1, const float x2, const float y2, const ImU32 col )
	{
		if ( !s_aa ) {
			dl->AddRectFilled( ImVec2( floorf( x1 ), floorf( y1 ) ), ImVec2( ceilf( x2 ), ceilf( y2 ) ), col );
			return;
		}

		const float cx1 = ceilf( x1 ), cy1 = ceilf( y1 );
		const float cx2 = floorf( x2 ), cy2 = floorf( y2 );

		const float fl = cx1 - x1;
		const float fr = x2 - cx2;
		const float ft = cy1 - y1;
		const float fb = y2 - cy2;

		if ( cx1 < cx2 && cy1 < cy2 )
			dl->AddRectFilled( ImVec2( cx1, cy1 ), ImVec2( cx2, cy2 ), col );

		if ( fl > 0.001f )
			dl->AddRectFilled( ImVec2( cx1 - 1.f, cy1 ), ImVec2( cx1, cy2 ), scale_alpha( col, fl ) );
		if ( fr > 0.001f )
			dl->AddRectFilled( ImVec2( cx2, cy1 ), ImVec2( cx2 + 1.f, cy2 ), scale_alpha( col, fr ) );
		if ( ft > 0.001f )
			dl->AddRectFilled( ImVec2( cx1, cy1 - 1.f ), ImVec2( cx2, cy1 ), scale_alpha( col, ft ) );
		if ( fb > 0.001f )
			dl->AddRectFilled( ImVec2( cx1, cy2 ), ImVec2( cx2, cy2 + 1.f ), scale_alpha( col, fb ) );

		if ( fl > 0.001f && ft > 0.001f )
			dl->AddRectFilled( ImVec2( cx1 - 1.f, cy1 - 1.f ), ImVec2( cx1, cy1 ), scale_alpha( col, fl * ft ) );
		if ( fr > 0.001f && ft > 0.001f )
			dl->AddRectFilled( ImVec2( cx2, cy1 - 1.f ), ImVec2( cx2 + 1.f, cy1 ), scale_alpha( col, fr * ft ) );
		if ( fl > 0.001f && fb > 0.001f )
			dl->AddRectFilled( ImVec2( cx1 - 1.f, cy2 ), ImVec2( cx1, cy2 + 1.f ), scale_alpha( col, fl * fb ) );
		if ( fr > 0.001f && fb > 0.001f )
			dl->AddRectFilled( ImVec2( cx2, cy2 ), ImVec2( cx2 + 1.f, cy2 + 1.f ), scale_alpha( col, fr * fb ) );
	}

	arm_t make_arm( const float cx, const float cy, const float th_px, const float len, const float gap, const int dir )
	{
		const float lo = s_aa ? ( th_px * 0.5f ) : floorf( th_px * 0.5f );
		const float hi = s_aa ? ( th_px * 0.5f ) : ( th_px - lo );
		arm_t a{ };
		switch ( dir ) {
		case 0: a = { cx - gap - len, cy - lo, cx - gap, cy + hi }; break;
		case 1: a = { cx + gap, cy - lo, cx + gap + len, cy + hi }; break;
		case 2: a = { cx - lo, cy + gap, cx + hi, cy + gap + len }; break;
		case 3: a = { cx - lo, cy - gap - len, cx + hi, cy - gap }; break;
		}
		return a;
	}

	/* 1px axial slices so draw_rect AAs tapered edges. dir 0=L 1=R 2=B 3=T */
	void draw_arm_fancy( ImDrawList* dl, const arm_t& a, const int dir, const ImU32 center_col, const ImU32 outer_col, float grad_start, float grad_end,
	                     const float near_scale, const float far_scale )
	{
		grad_start = ImClamp( grad_start, 0.f, 1.f );
		grad_end   = ImClamp( grad_end, grad_start, 1.f );

		const float base_half   = ( dir <= 1 ) ? ( a.y2 - a.y1 ) * 0.5f : ( a.x2 - a.x1 ) * 0.5f;
		const float inner_half  = base_half * near_scale;
		const float outer_half  = base_half * far_scale;
		const float center_line = ( dir <= 1 ) ? ( a.y1 + a.y2 ) * 0.5f : ( a.x1 + a.x2 ) * 0.5f;
		const float g_range     = grad_end - grad_start;
		const bool hz           = ( dir <= 1 );

		float ax_start, ax_end;
		switch ( dir ) {
		case 0: ax_start = a.x2; ax_end = a.x1; break;
		case 1: ax_start = a.x1; ax_end = a.x2; break;
		case 2: ax_start = a.y1; ax_end = a.y2; break;
		default: ax_start = a.y2; ax_end = a.y1; break;
		}

		const float x_min   = fminf( ax_start, ax_end );
		const float x_max   = fmaxf( ax_start, ax_end );
		const float ax_span = ax_end - ax_start;

		for ( float x = floorf( x_min ); x < x_max - 1e-4f; x += 1.f ) {
			const float rx1   = fmaxf( x, x_min );
			const float rx2   = fminf( x + 1.f, x_max );
			const float x_mid = ( rx1 + rx2 ) * 0.5f;

			const float t   = ( fabsf( ax_span ) > 1e-5f ) ? ImClamp( ( x_mid - ax_start ) / ax_span, 0.f, 1.f ) : 0.5f;
			const float h   = inner_half + t * ( outer_half - inner_half );
			const float g   = ( g_range > 0.001f ) ? ImClamp( ( t - grad_start ) / g_range, 0.f, 1.f ) : ( t >= grad_start ? 1.f : 0.f );
			const ImU32 col = lerp_color( center_col, outer_col, g );

			if ( hz )
				draw_rect( dl, rx1, center_line - h, rx2, center_line + h, col );
			else
				draw_rect( dl, center_line - h, rx1, center_line + h, rx2, col );
		}
	}

	/* ot < 1 = 1px, else floor(ot * 2) px on each enabled side */
	void draw_outline( ImDrawList* dl, const float ax1, const float ay1, const float ax2, const float ay2, const float ot_units, const ImU32 col,
	                   const bool side_l, const bool side_r, const bool side_t, const bool side_b )
	{
		const float px = s_aa ? ( ot_units * k_unit_to_px ) : ( ( ot_units < 1.0f ) ? 1.0f : floorf( ot_units * k_unit_to_px ) );

		draw_rect( dl, ax1 - ( side_l ? px : 0.f ), ay1 - ( side_t ? px : 0.f ), ax2 + ( side_r ? px : 0.f ), ay2 + ( side_b ? px : 0.f ), col );
	}

	/* per-layer alpha inverts OVER compositing so cumulative alpha at r = base * gauss(r) */
	void draw_outline_blur( ImDrawList* dl, const float ax1, const float ay1, const float ax2, const float ay2, const float ot_units, const ImU32 col,
	                        const float blur_radius, const bool side_l, const bool side_r, const bool side_t, const bool side_b )
	{
		const float base_a     = static_cast< float >( ( col >> 24 ) & 0xFF ) / 255.f;
		const ImU32 rgb        = col & 0x00FFFFFFu;
		const float max_expand = blur_radius * k_unit_to_px;
		const float sigma      = max_expand * 0.4f + 0.5f;
		const int n            = 16;
		const float base_thick = s_aa ? ( ot_units * k_unit_to_px ) : ( ( ot_units < 1.0f ) ? 1.0f : floorf( ot_units * k_unit_to_px ) );

		const bool all_sides = side_l && side_r && side_t && side_b;
		float cum_transp     = 1.f;
		for ( int i = n - 1; i >= 0; --i ) {
			const float br     = ( static_cast< float >( i + 1 ) / n ) * max_expand;
			const float target = base_a * expf( -0.5f * ( br / sigma ) * ( br / sigma ) );
			if ( cum_transp < 1e-4f )
				break;
			const float layer_a = 1.f - ( 1.f - target ) / cum_transp;
			if ( layer_a <= 0.f )
				continue;
			const int ai = static_cast< int >( layer_a * 255.f + 0.5f );
			if ( ai <= 0 )
				continue;
			cum_transp *= ( 1.f - layer_a );
			const float px = base_thick + br;
			if ( all_sides )
				dl->AddRectFilled( ImVec2( ax1 - px, ay1 - px ), ImVec2( ax2 + px, ay2 + px ), rgb | ( static_cast< ImU32 >( ai ) << 24 ), px );
			else
				draw_rect( dl, ax1 - ( side_l ? px : 0.f ), ay1 - ( side_t ? px : 0.f ), ax2 + ( side_r ? px : 0.f ), ay2 + ( side_b ? px : 0.f ),
				           rgb | ( static_cast< ImU32 >( ai ) << 24 ) );
		}
		draw_outline( dl, ax1, ay1, ax2, ay2, ot_units, col, side_l, side_r, side_t, side_b );
	}

	/* hazard: mirrors the head of ImGui_ImplDX11_Data ( ext/imgui/imgui_impl_dx11.cpp ), keep in step */
	struct dx11_backend_t {
		ID3D11Device* m_device;
		ID3D11DeviceContext* m_context;
		void *m_vb, *m_ib, *m_vs, *m_layout, *m_vcb;
		ID3D11PixelShader* m_ps;
		ID3D11PixelShader* m_ps_a8;
	};

	dx11_backend_t* backend( )
	{
		return ImGui::GetCurrentContext( ) ? static_cast< dx11_backend_t* >( ImGui::GetIO( ).BackendRendererUserData ) : nullptr;
	}

	ID3D11BlendState* s_add_state = nullptr;

	void blend_add_on( const ImDrawList*, const ImDrawCmd* )
	{
		dx11_backend_t* bd = backend( );
		if ( !bd || !bd->m_device )
			return;
		if ( !s_add_state ) {
			D3D11_BLEND_DESC desc{ };
			auto& rt                 = desc.RenderTarget[ 0 ];
			rt.BlendEnable           = TRUE;
			rt.SrcBlend              = D3D11_BLEND_SRC_ALPHA;
			rt.DestBlend             = D3D11_BLEND_ONE;
			rt.BlendOp               = D3D11_BLEND_OP_ADD;
			rt.SrcBlendAlpha         = D3D11_BLEND_ONE;
			rt.DestBlendAlpha        = D3D11_BLEND_INV_SRC_ALPHA;
			rt.BlendOpAlpha          = D3D11_BLEND_OP_ADD;
			rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
			if ( FAILED( bd->m_device->CreateBlendState( &desc, &s_add_state ) ) )
				s_add_state = nullptr;
		}
		const float factor[ 4 ] = { 0.f, 0.f, 0.f, 0.f };
		if ( s_add_state )
			bd->m_context->OMSetBlendState( s_add_state, factor, 0xffffffff );
	}

	/* modes 2+: krita formulas ( botox fx_chblend_ps.hlsl, the modes the menu offers ) on a copy of the frame under the arms.
	   imgui atlas = A8: src = vertex color, alpha x atlas alpha ( pixel_shader_a8 ) */
	constexpr const char* k_blend_ps = R"(
Texture2D t_tex : register(t0);
SamplerState s_tex : register(s0);
Texture2D t_dst : register(t1);

static const float Z    = 0.5 / 255.0;
static const float ONE  = 1.0 - 0.5 / 255.0;
static const float TINY = 1e-6;
static const float EPSF = 1.1920929e-7;

float3 Screen(float3 s, float3 d) { return s + d - s * d; }
float3 Dodge(float3 s, float3 d) { return (s >= ONE) ? ((d <= Z) ? 0.0 : 1.0) : saturate(d / max(1.0 - s, TINY)); }
float3 Burn(float3 s, float3 d) { return (d >= ONE) ? 1.0 : ((s <= Z) ? 0.0 : 1.0 - saturate((1.0 - d) / max(s, TINY))); }
float3 HardLight(float3 s, float3 d) { return (s > 0.5) ? Screen(2.0 * s - 1.0, d) : 2.0 * s * d; }
float3 SoftLightPS(float3 s, float3 d) { return (s > 0.5) ? d + (2.0 * s - 1.0) * (sqrt(d) - d) : d - (1.0 - 2.0 * s) * d * (1.0 - d); }

float Mx(float3 c) { return max(c.r, max(c.g, c.b)); }
float Mn(float3 c) { return min(c.r, min(c.g, c.b)); }
float GetL(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
float GetS(float3 c) { return Mx(c) - Mn(c); }
float3 SetS(float3 c, float sat)
{
    float mx = Mx(c), mn = Mn(c), ch = mx - mn;
    return (ch > EPSF) ? (c - mn) * sat / max(ch, TINY) : 0.0;
}
float3 ToneMap(float3 c)
{
    float l = GetL(c), n = Mn(c), x = Mx(c);
    if (n < 0.0)
    {
        float st = l - n;
        c = (l <= 0.0 || st < EPSF) ? 0.0 : l + (c - l) * l / max(st, TINY);
    }
    if (x > 1.0)
    {
        float st = x - l;
        c = (l > 1.0 || st < EPSF) ? 1.0 : l + (c - l) * (1.0 - l) / max(st, TINY);
    }
    return c;
}
float3 SetL(float3 c, float l) { return ToneMap(c + (l - GetL(c))); }

float3 Blend(float m, float3 s, float3 d)
{
    if (m < 3.5)  return saturate(d - s);
    if (m < 4.5)  return s * d;
    if (m < 17.5) return Burn(s, d);
    if (m < 19.5) return min(s, d);
    if (m < 25.5) return Dodge(s, d);
    if (m < 27.5) return max(s, d);
    if (m < 29.5) return Screen(s, d);
    if (m < 33.5) return HardLight(s, d);
    if (m < 36.5) return SoftLightPS(s, d);
    if (m < 53.5) return abs(s - d);
    if (m < 56.5) return saturate(d + s - 2.0 * s * d);
    if (m < 60.5) return HardLight(d, s);
    if (m < 81.5) return SetL(s, GetL(d));
    if (m < 82.5) return SetL(SetS(s, GetS(d)), GetL(d));
    return SetL(d, GetL(s));
}

struct PS_INPUT { float4 pos : SV_POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; };

float4 main(PS_INPUT i) : SV_Target
{
    float4 src = i.col;
    src.a *= t_tex.Sample(s_tex, i.uv).a;
    float3 dst = t_dst.Load(int3(i.pos.xy, 0)).rgb;
    return float4(saturate(Blend(MODE, saturate(src.rgb), dst)), src.a);
}
)";

	constexpr int k_shader_modes[ ] = { 3, 4, 17, 19, 25, 27, 29, 33, 36, 53, 56, 60, 81, 82, 85 };

	std::thread s_compile_thread{ };
	std::atomic< bool > s_compiled{ false };
	ID3DBlob* s_blobs[ k_blend_count ]{ };

	/* render thread */
	ID3D11PixelShader* s_ps[ k_blend_count ]{ };
	ID3D11Texture2D* s_copy         = nullptr;
	ID3D11ShaderResourceView* s_srv = nullptr;
	D3D11_TEXTURE2D_DESC s_copy_desc{ };
	int s_copy_frame               = -1;
	ID3D11PixelShader* s_saved[ 2 ]{ };
	bool s_live                    = false;

	void compile_all( )
	{
		for ( const int mode : k_shader_modes ) {
			char value[ 8 ]{ };
			sprintf_s( value, "%d", mode );
			const D3D_SHADER_MACRO macros[ ] = { { "MODE", value }, { nullptr, nullptr } };
			ID3DBlob *blob = nullptr, *errors = nullptr;
			if ( SUCCEEDED( D3DCompile( k_blend_ps, std::strlen( k_blend_ps ), nullptr, macros, nullptr, "main", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
			                            &blob, &errors ) ) )
				s_blobs[ mode ] = blob;
			else if ( errors )
				g_console.print< n_console::log_level::WARNING >( static_cast< const char* >( errors->GetBufferPointer( ) ) );
			if ( errors )
				errors->Release( );
		}
		s_compiled = true;
	}

	void* blend_pack( const int mode )
	{
		return reinterpret_cast< void* >( ( static_cast< intptr_t >( ImGui::GetFrameCount( ) ) << 8 ) | static_cast< intptr_t >( mode ) );
	}

	/* one copy per imgui frame: re-copying would blend onto our own last pass */
	bool frame_copy( dx11_backend_t* bd, const int frame )
	{
		ID3D11RenderTargetView* rtv = nullptr;
		bd->m_context->OMGetRenderTargets( 1, &rtv, nullptr );
		if ( !rtv )
			return false;

		ID3D11Resource* resource = nullptr;
		rtv->GetResource( &resource );
		rtv->Release( );
		ID3D11Texture2D* target = nullptr;
		if ( !resource || FAILED( resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &target ) ) ) ) {
			if ( resource )
				resource->Release( );
			return false;
		}
		resource->Release( );

		D3D11_TEXTURE2D_DESC desc{ };
		target->GetDesc( &desc );

		if ( !s_copy || s_copy_desc.Width != desc.Width || s_copy_desc.Height != desc.Height || s_copy_desc.Format != desc.Format ) {
			if ( s_srv )
				s_srv->Release( );
			if ( s_copy )
				s_copy->Release( );
			s_srv  = nullptr;
			s_copy = nullptr;

			D3D11_TEXTURE2D_DESC copy = desc;
			copy.MipLevels = copy.ArraySize = 1;
			copy.SampleDesc = { 1, 0 };
			copy.Usage      = D3D11_USAGE_DEFAULT;
			copy.BindFlags  = D3D11_BIND_SHADER_RESOURCE;
			copy.CPUAccessFlags = copy.MiscFlags = 0;
			if ( FAILED( bd->m_device->CreateTexture2D( &copy, nullptr, &s_copy ) ) || FAILED( bd->m_device->CreateShaderResourceView( s_copy, nullptr, &s_srv ) ) ) {
				if ( s_copy )
					s_copy->Release( );
				s_copy = nullptr;
				s_srv  = nullptr;
				target->Release( );
				return false;
			}
			s_copy_desc  = desc;
			s_copy_frame = -1;
		}

		if ( s_copy_frame != frame ) {
			if ( desc.SampleDesc.Count > 1 )
				bd->m_context->ResolveSubresource( s_copy, 0, target, 0, desc.Format );
			else
				bd->m_context->CopyResource( s_copy, target );
			s_copy_frame = frame;
		}
		target->Release( );
		return true;
	}

	void blend_on( const ImDrawList*, const ImDrawCmd* cmd )
	{
		s_live                = false;
		dx11_backend_t* bd    = backend( );
		const intptr_t packed = reinterpret_cast< intptr_t >( cmd->UserCallbackData );
		const int mode        = static_cast< int >( packed & 0xFF );
		const int frame       = static_cast< int >( packed >> 8 );
		if ( !bd || !bd->m_device || mode < 2 || mode >= k_blend_count || !s_compiled )
			return;

		if ( !s_ps[ mode ] && s_blobs[ mode ] ) {
			if ( FAILED( bd->m_device->CreatePixelShader( s_blobs[ mode ]->GetBufferPointer( ), s_blobs[ mode ]->GetBufferSize( ), nullptr, &s_ps[ mode ] ) ) )
				s_ps[ mode ] = nullptr;
			s_blobs[ mode ]->Release( );
			s_blobs[ mode ] = nullptr;
		}
		if ( !s_ps[ mode ] || !frame_copy( bd, frame ) )
			return;

		/* the backend picks its ps per draw cmd: point both at ours until blend_off */
		s_saved[ 0 ] = bd->m_ps;
		s_saved[ 1 ] = bd->m_ps_a8;
		bd->m_ps = bd->m_ps_a8 = s_ps[ mode ];
		bd->m_context->PSSetShader( s_ps[ mode ], nullptr, 0 );
		bd->m_context->PSSetShaderResources( 1, 1, &s_srv );
		s_live = true;
	}

	void blend_off( const ImDrawList*, const ImDrawCmd* )
	{
		dx11_backend_t* bd = backend( );
		if ( !s_live || !bd )
			return;
		s_live      = false;
		bd->m_ps    = s_saved[ 0 ];
		bd->m_ps_a8 = s_saved[ 1 ];
		ID3D11ShaderResourceView* none = nullptr;
		bd->m_context->PSSetShaderResources( 1, 1, &none );
	}

	ImU32 pack_rgba( const float c[ 4 ] )
	{
		return IM_COL32( static_cast< int >( c[ 0 ] * 255.f ), static_cast< int >( c[ 1 ] * 255.f ), static_cast< int >( c[ 2 ] * 255.f ),
		                 static_cast< int >( c[ 3 ] * 255.f ) );
	}

	void draw_custom( ImDrawList* dl, const settings_t& s, float cx, float cy, const float sc, const float speed )
	{
		s_aa                 = s.aa;
		const int vtx_start  = dl->VtxBuffer.Size;
		const int blend      = s.blend;
		if ( blend == 1 )
			dl->AddCallback( blend_add_on, nullptr );

		const bool sub_pixel = ( s.thickness < 1.0f );
		const float th_px    = s_aa ? ( s.thickness * k_unit_to_px * sc ) : ( sub_pixel ? 1.0f : floorf( s.thickness * k_unit_to_px * sc ) );

		if ( !s_aa ) {
			const float off = ( static_cast< int >( th_px ) % 2 != 0 ) ? 0.5f : 0.0f;
			cx              = floorf( cx ) + off;
			cy              = floorf( cy ) + off;
		}

		const float len = s_aa ? ( s.length * k_unit_to_px * sc ) : floorf( s.length * k_unit_to_px * sc );
		const float gap = s_aa ? ( s.gap * k_unit_to_px * sc ) : floorf( s.gap * k_unit_to_px * sc );

		float dyn_gap_px = 0.f;
		if ( s.dynamic && s.dynamic_ref > 0.f && speed >= 0.f && speed > s.dynamic_min ) {
			const float range = s.dynamic_ref - s.dynamic_min;
			float t           = ( range > 0.f ) ? ( speed - s.dynamic_min ) / range : 1.f;
			if ( t > 1.f )
				t = 1.f;
			dyn_gap_px = s_aa ? ( t * s.dynamic_max * k_unit_to_px * sc ) : floorf( t * s.dynamic_max * k_unit_to_px * sc );
		}
		const float effective_gap = gap + dyn_gap_px;
		const float gap_asp       = s.gap_aspect > 0.01f ? s.gap_aspect : 0.01f;
		const float h_gap         = s_aa ? ( effective_gap * ( gap_asp >= 1.0f ? gap_asp : 1.0f ) )
		                                 : floorf( effective_gap * ( gap_asp >= 1.0f ? gap_asp : 1.0f ) );
		const float v_gap         = s_aa ? ( effective_gap * ( gap_asp <= 1.0f ? ( 1.0f / gap_asp ) : 1.0f ) )
		                                 : floorf( effective_gap * ( gap_asp <= 1.0f ? ( 1.0f / gap_asp ) : 1.0f ) );

		const float aspect = s.aspect > 0.01f ? s.aspect : 0.01f;
		const float h_len  = s_aa ? ( len * ( aspect >= 1.0f ? aspect : 1.0f ) ) : floorf( len * ( aspect >= 1.0f ? aspect : 1.0f ) );
		const float v_len  = s_aa ? ( len * ( aspect <= 1.0f ? ( 1.0f / aspect ) : 1.0f ) ) : floorf( len * ( aspect <= 1.0f ? ( 1.0f / aspect ) : 1.0f ) );

		const ImU32 col = pack_rgba( s.color );

		const bool fancy_arm = !sub_pixel && ( s.gradient || s.taper );
		ImU32 grad_center_col = col, grad_outer_col = col;
		float grad_start = 0.f, grad_end = 1.f;
		float taper_near = 1.0f, taper_far = 1.0f;
		if ( fancy_arm ) {
			if ( s.gradient ) {
				grad_center_col = pack_rgba( s.grad_center );
				grad_outer_col  = pack_rgba( s.grad_outer );
				grad_start      = s.grad_start;
				grad_end        = s.grad_end;
			}
			taper_near = s.taper ? s.taper_near : 1.0f;
			taper_far  = s.taper ? s.taper_far : 1.0f;
		}

		const ImU32 outl = pack_rgba( s.outline_color );

		const bool sl = !s.outline_sides_only || s.outline_sides[ 0 ];
		const bool sr = !s.outline_sides_only || s.outline_sides[ 1 ];
		const bool st = !s.outline_sides_only || s.outline_sides[ 2 ];
		const bool sb = !s.outline_sides_only || s.outline_sides[ 3 ];

		auto arm_len     = [ & ]( int dir ) { return ( dir <= 1 ) ? h_len : v_len; };
		auto arm_gap     = [ & ]( int dir ) { return ( dir <= 1 ) ? h_gap : v_gap; };
		auto arm_enabled = [ & ]( int dir ) { return !s.sides_only || s.sides[ dir ]; };

		if ( s.outline ) {
			const float ot            = s.outline_thick < 0.1f ? 0.1f : s.outline_thick;
			const float ot_px         = s_aa ? ( ot * k_unit_to_px ) : ( ( ot < 1.f ) ? 1.f : floorf( ot * k_unit_to_px ) );
			const float arm_base_half = th_px * 0.5f;
			if ( s.outline_on_lines ) {
				for ( int i = 0; i < 4; ++i ) {
					if ( !arm_enabled( i ) )
						continue;
					const arm_t a = make_arm( cx, cy, th_px, arm_len( i ), arm_gap( i ), i );
					if ( fancy_arm && !s.outline_blur ) {
						arm_t out_a = a;
						if ( i <= 1 ) {
							out_a.x1 -= ot_px;
							out_a.x2 += ot_px;
						} else {
							out_a.y1 -= ot_px;
							out_a.y2 += ot_px;
						}
						const float add_scale = arm_base_half > 0.f ? ot_px / arm_base_half : 0.f;
						draw_arm_fancy( dl, out_a, i, outl, outl, 0.f, 0.f, taper_near + add_scale, taper_far + add_scale );
					} else if ( s.outline_blur )
						draw_outline_blur( dl, a.x1, a.y1, a.x2, a.y2, ot, outl, s.outline_blur_radius, sl, sr, st, sb );
					else
						draw_outline( dl, a.x1, a.y1, a.x2, a.y2, ot, outl, sl, sr, st, sb );
				}
			}
			if ( s.dot && s.outline_on_dot ) {
				const float r = th_px * 0.5f;
				if ( s.dot_circle && s.outline_blur ) {
					const float base_a  = static_cast< float >( ( outl >> 24 ) & 0xFF ) / 255.f;
					const ImU32 o_rgb   = outl & 0x00FFFFFFu;
					const float max_exp = s.outline_blur_radius * k_unit_to_px;
					const float sigma   = max_exp * 0.4f + 0.5f;
					float cum_t         = 1.f;
					for ( int i = 15; i >= 0; --i ) {
						const float br  = ( static_cast< float >( i + 1 ) / 16 ) * max_exp;
						const float tgt = base_a * expf( -0.5f * ( br / sigma ) * ( br / sigma ) );
						if ( cum_t < 1e-4f )
							break;
						const float la = 1.f - ( 1.f - tgt ) / cum_t;
						if ( la <= 0.f )
							continue;
						const int ai = static_cast< int >( la * 255.f + 0.5f );
						if ( ai <= 0 )
							continue;
						cum_t *= ( 1.f - la );
						dl->AddCircleFilled( ImVec2( cx, cy ), r + ot_px + br, o_rgb | ( static_cast< ImU32 >( ai ) << 24 ) );
					}
					dl->AddCircleFilled( ImVec2( cx, cy ), r + ot_px, outl );
				} else if ( s.dot_circle )
					dl->AddCircleFilled( ImVec2( cx, cy ), r + ot_px, outl );
				else if ( s.outline_blur )
					draw_outline_blur( dl, cx - r, cy - r, cx + r, cy + r, ot, outl, s.outline_blur_radius, sl, sr, st, sb );
				else
					draw_outline( dl, cx - r, cy - r, cx + r, cy + r, ot, outl, sl, sr, st, sb );
			}
		}

		/* frame copy lands here: outline is in it, arms blend on top */
		if ( blend >= 2 )
			dl->AddCallback( blend_on, blend_pack( blend ) );

		for ( int i = 0; i < 4; ++i ) {
			if ( !arm_enabled( i ) )
				continue;
			const arm_t a = make_arm( cx, cy, th_px, arm_len( i ), arm_gap( i ), i );
			if ( sub_pixel ) {
				draw_rect( dl, a.x1, a.y1, a.x2, a.y1 + 1.f, col );
				draw_rect( dl, a.x1, a.y1, a.x1 + 1.f, a.y2, col );
			} else if ( fancy_arm )
				draw_arm_fancy( dl, a, i, grad_center_col, grad_outer_col, grad_start, grad_end, taper_near, taper_far );
			else
				draw_rect( dl, a.x1, a.y1, a.x2, a.y2, col );
		}

		if ( s.dot ) {
			const float lo     = th_px * 0.5f;
			const ImU32 dot_col = s.dot_custom_color ? pack_rgba( s.dot_color ) : ( ( s.gradient && !sub_pixel ) ? grad_center_col : col );
			if ( s.dot_circle )
				dl->AddCircleFilled( ImVec2( cx, cy ), lo, dot_col );
			else
				draw_rect( dl, cx - lo, cy - lo, cx + lo, cy + lo, dot_col );
		}

		if ( fabsf( s.rotation ) > 0.01f ) {
			const float rad = s.rotation * IM_PI / 180.f;
			const float ca = cosf( rad ), sa = sinf( rad );
			for ( int vi = vtx_start; vi < dl->VtxBuffer.Size; ++vi ) {
				const float dx           = dl->VtxBuffer[ vi ].pos.x - cx;
				const float dy           = dl->VtxBuffer[ vi ].pos.y - cy;
				dl->VtxBuffer[ vi ].pos.x = cx + dx * ca - dy * sa;
				dl->VtxBuffer[ vi ].pos.y = cy + dx * sa + dy * ca;
			}
		}

		if ( blend == 1 )
			dl->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
		else if ( blend >= 2 ) {
			dl->AddCallback( blend_off, nullptr );
			dl->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
		}
	}
}

void n_custom_crosshair::draw_preview( ImDrawList* list, const ImVec2& min, const ImVec2& max, const float test_speed )
{
	const float w = max.x - min.x, h = max.y - min.y;
	if ( w < 4.f || h < 4.f )
		return;

	const settings_t s = read_settings( );

	/* shrink until the widest arm fits the box */
	const float aspect       = s.aspect > 0.01f ? s.aspect : 0.01f;
	const float longer_scale = aspect >= 1.f ? aspect : 1.f / aspect;
	const float extent_px    = fmaxf( 0.f, floorf( s.gap * k_unit_to_px ) ) + floorf( s.length * k_unit_to_px * longer_scale ) +
	                        floorf( s.thickness * k_unit_to_px * 0.5f );
	const float max_extent = ( w < h ? w : h ) * 0.45f;
	const float scale      = ( extent_px > max_extent && extent_px > 0.f ) ? max_extent / extent_px : 1.f;

	list->PushClipRect( min, max, true );
	draw_custom( list, s, min.x + w * 0.5f, min.y + h * 0.5f, scale, test_speed );
	list->PopClipRect( );
}

/* ==== csgo default crosshair ( cl_crosshairstyle 0 / 1 ), botox tf2 hud/crosshair.cpp RenderCsgoPanorama port ====
   panorama crosshair.xml / crosshair.css, placed by CCSGO_HudReticle::UpdateCrosshairUI ( csgo_hudreticle.cpp:894-1010 ).
   sizes are real screen px at any res, only gap / spread are res-scaled.
   panorama blends in linear light: draw through an srgb view of the same target, vertex colors + art decoded to match.
   no such view ( 10 bit / float target ) = gamma blend, black washes take the exact gamma-space equivalent */
namespace
{
	constexpr float k_cs_pip_offset       = 7.f; /* cppPipDefaultOffset */
	constexpr float k_cs_black_pip_offset = 2.f; /* cppBlackPipDefaultOffset */
	constexpr float k_cs_arc_offset       = 4.f; /* cppArcDefaultOffset */
	constexpr float k_cs_arc_size         = 9.f;
	constexpr float k_cs_fixed_gap        = 3.f; /* cl_fixedcrosshairgap */

	/* art as it lands on screen: even-length pips box-filtered by the 0.5px panel shift ( 12 -> 13, 6 -> 7 ), circle 8 -> 7 */
	const unsigned char k_cs_pip[ 13 ][ 5 ][ 4 ] = {
		{ { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 } },
		{ { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 } },
		{ { 255, 255, 255, 0 }, { 255, 255, 255, 23 }, { 255, 255, 255, 128 }, { 255, 255, 255, 23 }, { 255, 255, 255, 0 } },
		{ { 255, 255, 255, 0 }, { 247, 247, 247, 42 }, { 255, 255, 255, 255 }, { 247, 247, 247, 42 }, { 255, 255, 255, 0 } },
		{ { 255, 255, 255, 0 }, { 231, 231, 231, 34 }, { 255, 255, 255, 255 }, { 231, 231, 231, 34 }, { 255, 255, 255, 0 } },
		{ { 255, 255, 255, 0 }, { 240, 240, 240, 14 }, { 255, 255, 255, 255 }, { 240, 240, 240, 14 }, { 255, 255, 255, 0 } },
		{ { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 255 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 } },
		{ { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 255 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 } },
		{ { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 247, 247, 247, 206 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 } },
		{ { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 232, 232, 232, 127 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 } },
		{ { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 241, 241, 241, 48 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 } },
		{ { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 } },
		{ { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 0 } },
	};
	const unsigned char k_cs_black_pip[ 7 ][ 1 ][ 4 ] = {
		{ { 255, 255, 255, 117 } }, { { 255, 255, 255, 213 } }, { { 255, 255, 255, 170 } }, { { 255, 255, 255, 128 } },
		{ { 255, 255, 255, 86 } },  { { 255, 255, 255, 42 } },  { { 255, 255, 255, 10 } },
	};
	const unsigned char k_cs_circle[ 7 ][ 7 ][ 4 ] = {
		{ { 0, 0, 0, 5 }, { 0, 0, 0, 70 }, { 0, 0, 0, 185 }, { 0, 0, 0, 218 }, { 0, 0, 0, 184 }, { 0, 0, 0, 70 }, { 0, 0, 0, 5 } },
		{ { 0, 0, 0, 70 }, { 0, 0, 0, 200 }, { 0, 0, 0, 97 }, { 0, 0, 0, 48 }, { 0, 0, 0, 98 }, { 0, 0, 0, 200 }, { 0, 0, 0, 69 } },
		{ { 0, 0, 0, 185 }, { 0, 0, 0, 98 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 100 }, { 0, 0, 0, 184 } },
		{ { 0, 0, 0, 218 }, { 0, 0, 0, 50 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 50 }, { 0, 0, 0, 218 } },
		{ { 0, 0, 0, 185 }, { 0, 0, 0, 100 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 101 }, { 0, 0, 0, 183 } },
		{ { 0, 0, 0, 70 }, { 0, 0, 0, 200 }, { 0, 0, 0, 99 }, { 0, 0, 0, 49 }, { 0, 0, 0, 100 }, { 0, 0, 0, 200 }, { 0, 0, 0, 68 } },
		{ { 0, 0, 0, 5 }, { 0, 0, 0, 69 }, { 0, 0, 0, 184 }, { 0, 0, 0, 217 }, { 0, 0, 0, 184 }, { 0, 0, 0, 69 }, { 0, 0, 0, 5 } },
	};
	constexpr float k_cs_pip_opacity    = 0.99f;
	constexpr float k_cs_black_pip_wash = 170.f; /* #000000AA */
	constexpr float k_cs_circle_wash    = 136.f; /* #00000088 */

	/* ak-47 ( weapon_ak47_prefab ), schema x 0.001; movement state is live */
	constexpr float k_cs_inacc_stand        = 0.00641f;
	constexpr float k_cs_inacc_crouch       = 0.00481f;
	constexpr float k_cs_inacc_move         = 0.17506f;
	constexpr float k_cs_inacc_jump         = 0.14076f;
	constexpr float k_cs_inacc_jump_initial = 0.10094f;
	constexpr float k_cs_inacc_land         = 0.000242f;
	constexpr float k_cs_spread             = 0.00060f;
	constexpr float k_cs_recovery_stand     = 0.368f;
	constexpr float k_cs_recovery_crouch    = 0.305257f;
	constexpr float k_cs_duck_speed_mod     = 0.34f;
	constexpr float k_cs_move_curve_exp     = 0.25f;
	constexpr float k_cs_jump_impulse       = 301.993377f;
	constexpr float k_cs_max_speed          = 215.f; /* ak max_player_speed = csgo GetMaxSpeed */
	constexpr float k_cs_fov                = 90.f;  /* drawn unscoped only */

	struct cs_state_t {
		bool valid = false, on_ground = true, ducking = false;
		float speed_2d = 0.f, vel_z = 0.f;
	};

	float cs_remap_clamped( const float v, const float a, const float b, const float ra, const float rb )
	{
		if ( a == b )
			return v >= b ? rb : ra;
		const float t = std::clamp( ( v - a ) / ( b - a ), 0.f, 1.f );
		return ra + ( rb - ra ) * t;
	}

	/* tau > 0 eases csgo's hard snaps, display only */
	float cs_ease( float& cur, const float target, const float dt, const float tau )
	{
		if ( tau <= 0.001f || dt <= 0.f )
			return cur = target;
		cur += ( target - cur ) * std::min( 1.f - std::exp( -dt / tau ), 1.f );
		return cur;
	}

	/* CWeaponCSBase::UpdateAccuracyPenalty + GetInaccuracy, minus fire / reload / ladder terms */
	float cs_update_inaccuracy( const cs_state_t& st, const float dt, const float vel_sens )
	{
		static float s_penalty    = 0.f;
		static bool s_was_ground  = true;
		static float s_last_vel_z = 0.f;

		if ( st.on_ground && !s_was_ground )
			s_penalty += k_cs_inacc_land * std::fabs( s_last_vel_z ) * vel_sens;
		s_was_ground  = st.on_ground;
		s_last_vel_z  = st.vel_z;

		const float target = !st.on_ground ? k_cs_inacc_stand + k_cs_inacc_jump * vel_sens : st.ducking ? k_cs_inacc_crouch : k_cs_inacc_stand;
		if ( target > s_penalty )
			s_penalty = target;
		else {
			const float recovery = !st.on_ground ? k_cs_recovery_crouch * 4.f : st.ducking ? k_cs_recovery_crouch : k_cs_recovery_stand;
			s_penalty = target + ( s_penalty - target ) * std::exp( dt * -( std::log( 10.f ) / recovery ) );
		}

		float acc = s_penalty;
		const float move_scale = cs_remap_clamped( st.speed_2d, k_cs_max_speed * k_cs_duck_speed_mod, k_cs_max_speed * 0.95f, 0.f, 1.f );
		if ( move_scale > 0.f )
			acc += std::pow( move_scale, k_cs_move_curve_exp ) * k_cs_inacc_move * vel_sens;

		if ( !st.on_ground ) {
			const float sq_max = std::sqrt( k_cs_jump_impulse );
			const float air    = std::min( cs_remap_clamped( std::sqrt( std::fabs( st.vel_z ) ), sq_max * 0.25f, sq_max, 0.f, k_cs_inacc_jump_initial ),
			                               2.f * k_cs_inacc_jump_initial );
			acc += air * vel_sens;
		}
		return std::min( acc, 1.f );
	}

	/* black wash as 8-bit coverage. soften = linear light wanted but not available: its gamma-space equivalent */
	float cs_wash_alpha( const float a255, const float black, const bool soften )
	{
		const float a = std::clamp( a255 * std::clamp( black, 0.f, 1.f ) / 255.f, 0.f, 1.f );
		return ( soften ? 1.f - std::pow( 1.f - a, 1.f / 2.2f ) : a ) * 255.f;
	}

	int cs_to_linear8( const int c8 )
	{
		const float c = c8 / 255.f;
		return static_cast< int >( ( c <= 0.04045f ? c / 12.92f : std::pow( ( c + 0.055f ) / 1.055f, 2.4f ) ) * 255.f + 0.5f );
	}

	/* caller releases. made per use: a kept view pins the backbuffer and ResizeBuffers fails */
	ID3D11RenderTargetView* cs_srgb_view( const dx11_backend_t* bd, ID3D11RenderTargetView* target )
	{
		if ( !bd || !bd->m_device || !target )
			return nullptr;
		D3D11_RENDER_TARGET_VIEW_DESC desc{ };
		target->GetDesc( &desc );
		if ( desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM )
			desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
		else if ( desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM )
			desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
		else
			return nullptr;

		ID3D11Resource* resource = nullptr;
		target->GetResource( &resource );
		ID3D11RenderTargetView* view = nullptr;
		if ( FAILED( bd->m_device->CreateRenderTargetView( resource, &desc, &view ) ) )
			view = nullptr;
		resource->Release( );
		return view;
	}

	bool cs_linear_ok( )
	{
		const dx11_backend_t* bd = backend( );
		if ( !bd || !bd->m_context )
			return false;
		ID3D11RenderTargetView* target = nullptr;
		bd->m_context->OMGetRenderTargets( 1, &target, nullptr );
		ID3D11RenderTargetView* view = cs_srgb_view( bd, target );
		const bool ok                = view != nullptr;
		if ( view )
			view->Release( );
		if ( target )
			target->Release( );
		return ok;
	}

	/* held only between the two callbacks of one draw list */
	ID3D11RenderTargetView* s_cs_target = nullptr;
	ID3D11DepthStencilView* s_cs_depth  = nullptr;

	void cs_linear_on( const ImDrawList*, const ImDrawCmd* )
	{
		dx11_backend_t* bd = backend( );
		if ( !bd || !bd->m_context )
			return;
		bd->m_context->OMGetRenderTargets( 1, &s_cs_target, &s_cs_depth );
		if ( ID3D11RenderTargetView* view = cs_srgb_view( bd, s_cs_target ) ) {
			bd->m_context->OMSetRenderTargets( 1, &view, s_cs_depth );
			view->Release( );
		}
	}

	void cs_linear_off( const ImDrawList*, const ImDrawCmd* )
	{
		dx11_backend_t* bd = backend( );
		if ( bd && bd->m_context && s_cs_target )
			bd->m_context->OMSetRenderTargets( 1, &s_cs_target, s_cs_depth );
		if ( s_cs_target )
			s_cs_target->Release( );
		if ( s_cs_depth )
			s_cs_depth->Release( );
		s_cs_target = nullptr;
		s_cs_depth  = nullptr;
	}

	/* ---- atlas: pip 5x13, circle 7x7, black pip 1x7, 2px clamp border each, baked at integer prescale n ---- */
	struct cs_sprite_t {
		int x, y, w, h;
	};
	constexpr int k_cs_pad         = 2;
	constexpr int k_cs_atlas_n_max = 8;
	cs_sprite_t s_sp_pip{ }, s_sp_circle{ }, s_sp_black_pip{ };
	ID3D11ShaderResourceView* s_cs_srv = nullptr;
	ID3D11Device* s_cs_dev            = nullptr;
	ID3D11SamplerState* s_cs_point    = nullptr;
	ID3D11BlendState* s_cs_normal     = nullptr;
	bool s_cs_tried = false, s_cs_linear = false;
	int s_cs_dim = 32, s_cs_n = 0;

	/* linear at scale > 1 smears a texel over `scale` px; bake the enlarging with a sharp bilinear instead, crisp = raw art */
	int cs_want_n( const float scale, const bool crisp )
	{
		if ( crisp )
			return 1;
		return std::clamp( static_cast< int >( std::ceil( scale - 0.001f ) ), 1, k_cs_atlas_n_max );
	}

	float cs_sharp_w( const float f, const int n )
	{
		return std::clamp( ( f - 0.5f ) * static_cast< float >( n ) + 0.5f, 0.f, 1.f );
	}

	/* premultiplied 4-tap so a covered texel never pulls rgb from a transparent one; BGRA out */
	void cs_blit_sprite( unsigned char* bits, const int pitch, const cs_sprite_t& sp, const unsigned char* rgba, const int src_w, const int src_h,
	                     const int n )
	{
		for ( int y = -k_cs_pad; y < sp.h + k_cs_pad; ++y ) {
			unsigned int* row = reinterpret_cast< unsigned int* >( bits + ( sp.y + y ) * pitch );
			const float fy    = ( y + 0.5f ) / n - 0.5f;
			const int y0      = static_cast< int >( std::floor( fy ) );
			const float wy    = cs_sharp_w( fy - y0, n );

			for ( int x = -k_cs_pad; x < sp.w + k_cs_pad; ++x ) {
				const float fx = ( x + 0.5f ) / n - 0.5f;
				const int x0   = static_cast< int >( std::floor( fx ) );
				const float wx = cs_sharp_w( fx - x0, n );

				float acc[ 4 ] = { };
				for ( int j = 0; j < 2; ++j )
					for ( int i = 0; i < 2; ++i ) {
						const float w = ( i ? wx : 1.f - wx ) * ( j ? wy : 1.f - wy );
						if ( w <= 0.f )
							continue;
						const int sx           = std::clamp( x0 + i, 0, src_w - 1 );
						const int sy           = std::clamp( y0 + j, 0, src_h - 1 );
						const unsigned char* t = rgba + ( sy * src_w + sx ) * 4;
						const float a          = t[ 3 ] / 255.f;
						acc[ 0 ] += w * t[ 0 ] * a;
						acc[ 1 ] += w * t[ 1 ] * a;
						acc[ 2 ] += w * t[ 2 ] * a;
						acc[ 3 ] += w * a;
					}

				unsigned int px = 0;
				if ( acc[ 3 ] > 0.0001f ) {
					const float inv = 1.f / acc[ 3 ];
					auto ch         = []( const float v ) { return static_cast< unsigned int >( std::clamp( static_cast< int >( v + 0.5f ), 0, 255 ) ); };
					px = ( ch( acc[ 3 ] * 255.f ) << 24 ) | ( ch( acc[ 0 ] * inv ) << 16 ) | ( ch( acc[ 1 ] * inv ) << 8 ) | ch( acc[ 2 ] * inv );
				}
				row[ sp.x + x ] = px;
			}
		}
	}

	int cs_layout_atlas( const int n )
	{
		int x          = k_cs_pad;
		s_sp_pip       = { x, k_cs_pad, 5 * n, 13 * n };
		x += 5 * n + k_cs_pad * 2;
		s_sp_circle    = { x, k_cs_pad, 7 * n, 7 * n };
		x += 7 * n + k_cs_pad * 2;
		s_sp_black_pip = { x, k_cs_pad, 1 * n, 7 * n };
		x += 1 * n + k_cs_pad;

		const int need = std::max( 13 * n + k_cs_pad * 2, x );
		int dim        = 32;
		while ( dim < need )
			dim <<= 1;
		return dim;
	}

	void cs_release_atlas( )
	{
		if ( s_cs_srv )
			s_cs_srv->Release( );
		s_cs_srv   = nullptr;
		s_cs_dev   = nullptr;
		s_cs_tried = false;
		s_cs_n     = 0;
	}

	/* rebake before any AddImage of this frame, so no draw list holds the dropped srv */
	bool cs_ensure_atlas( const int want_n, const bool linear )
	{
		dx11_backend_t* bd = backend( );
		if ( !bd || !bd->m_device )
			return false;
		if ( s_cs_dev != bd->m_device || ( s_cs_tried && ( want_n != s_cs_n || linear != s_cs_linear ) ) )
			cs_release_atlas( );
		if ( s_cs_tried )
			return s_cs_srv != nullptr;

		s_cs_tried  = true;
		s_cs_linear = linear;
		s_cs_dev    = bd->m_device;
		s_cs_n      = want_n;
		s_cs_dim    = cs_layout_atlas( want_n );

		std::vector< unsigned int > bits( static_cast< std::size_t >( s_cs_dim ) * s_cs_dim, 0u );
		unsigned char* raw = reinterpret_cast< unsigned char* >( bits.data( ) );
		const int pitch    = s_cs_dim * 4;
		cs_blit_sprite( raw, pitch, s_sp_pip, &k_cs_pip[ 0 ][ 0 ][ 0 ], 5, 13, want_n );
		cs_blit_sprite( raw, pitch, s_sp_circle, &k_cs_circle[ 0 ][ 0 ][ 0 ], 7, 7, want_n );
		cs_blit_sprite( raw, pitch, s_sp_black_pip, &k_cs_black_pip[ 0 ][ 0 ][ 0 ], 1, 7, want_n );

		D3D11_TEXTURE2D_DESC desc{ };
		desc.Width            = s_cs_dim;
		desc.Height           = s_cs_dim;
		desc.MipLevels        = 1;
		desc.ArraySize        = 1;
		desc.Format           = linear ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : DXGI_FORMAT_B8G8R8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.Usage            = D3D11_USAGE_IMMUTABLE;
		desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
		const D3D11_SUBRESOURCE_DATA init{ bits.data( ), static_cast< UINT >( pitch ), 0 };

		ID3D11Texture2D* tex = nullptr;
		if ( FAILED( bd->m_device->CreateTexture2D( &desc, &init, &tex ) ) || !tex )
			return false;
		if ( FAILED( bd->m_device->CreateShaderResourceView( tex, nullptr, &s_cs_srv ) ) )
			s_cs_srv = nullptr;
		tex->Release( );
		return s_cs_srv != nullptr;
	}

	/* UserCallbackData non-null = crisp ( point sampler ). ImDrawCallback_ResetRenderState undoes both */
	void cs_state( const ImDrawCmd* cmd, const bool add )
	{
		dx11_backend_t* bd = backend( );
		if ( !bd || !bd->m_device )
			return;
		if ( add )
			blend_add_on( nullptr, nullptr );
		else {
			if ( !s_cs_normal ) {
				D3D11_BLEND_DESC desc{ };
				auto& rt                 = desc.RenderTarget[ 0 ];
				rt.BlendEnable           = TRUE;
				rt.SrcBlend              = D3D11_BLEND_SRC_ALPHA;
				rt.DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
				rt.BlendOp               = D3D11_BLEND_OP_ADD;
				rt.SrcBlendAlpha         = D3D11_BLEND_ONE;
				rt.DestBlendAlpha        = D3D11_BLEND_INV_SRC_ALPHA;
				rt.BlendOpAlpha          = D3D11_BLEND_OP_ADD;
				rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				if ( FAILED( bd->m_device->CreateBlendState( &desc, &s_cs_normal ) ) )
					s_cs_normal = nullptr;
			}
			const float factor[ 4 ] = { };
			if ( s_cs_normal )
				bd->m_context->OMSetBlendState( s_cs_normal, factor, 0xffffffff );
		}

		if ( cmd && cmd->UserCallbackData ) {
			if ( !s_cs_point ) {
				D3D11_SAMPLER_DESC desc{ };
				desc.Filter         = D3D11_FILTER_MIN_MAG_MIP_POINT;
				desc.AddressU       = D3D11_TEXTURE_ADDRESS_CLAMP;
				desc.AddressV       = D3D11_TEXTURE_ADDRESS_CLAMP;
				desc.AddressW       = D3D11_TEXTURE_ADDRESS_CLAMP;
				desc.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
				if ( FAILED( bd->m_device->CreateSamplerState( &desc, &s_cs_point ) ) )
					s_cs_point = nullptr;
			}
			if ( s_cs_point )
				bd->m_context->PSSetSamplers( 0, 1, &s_cs_point );
		}
	}
	void cs_add( const ImDrawList*, const ImDrawCmd* cmd )
	{
		cs_state( cmd, true );
	}
	void cs_normal( const ImDrawList*, const ImDrawCmd* cmd )
	{
		cs_state( cmd, false );
	}

	/* fallback without atlas: one rect per baked texel. dir 0 top, 1 right, 2 bottom, 3 left ( art turned clockwise ) */
	void cs_draw_texels( ImDrawList* dl, const unsigned char* art, const int w, const int h, const float cx, const float cy, const float off,
	                     const int dir, const int r, const int g, const int b, const float alpha_mul, const float s )
	{
		const bool horiz = ( dir & 1 ) != 0;
		const float pcx  = dir == 1 ? cx + off : dir == 3 ? cx - off : cx;
		const float pcy  = dir == 0 ? cy - off : dir == 2 ? cy + off : cy;
		const float ox   = pcx - ( horiz ? h : w ) * 0.5f * s;
		const float oy   = pcy - ( horiz ? w : h ) * 0.5f * s;

		for ( int ty = 0; ty < h; ++ty )
			for ( int tx = 0; tx < w; ++tx ) {
				const unsigned char* t = art + ( ty * w + tx ) * 4;
				const int a            = static_cast< int >( t[ 3 ] * alpha_mul + 0.5f );
				if ( a <= 0 )
					continue;
				int lx, ly;
				switch ( dir ) {
				case 1: lx = h - 1 - ty; ly = tx; break;
				case 2: lx = w - 1 - tx; ly = h - 1 - ty; break;
				case 3: lx = ty; ly = w - 1 - tx; break;
				default: lx = tx; ly = ty; break;
				}
				dl->AddRectFilled( ImVec2( ox + lx * s, oy + ly * s ), ImVec2( ox + ( lx + 1 ) * s, oy + ( ly + 1 ) * s ),
				                   IM_COL32( r * t[ 0 ] / 255, g * t[ 1 ] / 255, b * t[ 2 ] / 255, a ) );
			}
	}

	/* orient = xml orientation 0/90/180/270, panel w/h already swapped on the horizontal pair */
	void cs_draw_image( ImDrawList* dl, const cs_sprite_t& sp, const float pcx, const float pcy, const float w, const float h, const int orient,
	                    const ImU32 col )
	{
		const ImVec2 p1( pcx - w * 0.5f, pcy - h * 0.5f ), p2( pcx + w * 0.5f, pcy - h * 0.5f ), p3( pcx + w * 0.5f, pcy + h * 0.5f ),
			p4( pcx - w * 0.5f, pcy + h * 0.5f );
		const float d = static_cast< float >( s_cs_dim );
		const ImVec2 A( sp.x / d, sp.y / d ), B( ( sp.x + sp.w ) / d, sp.y / d ), C( ( sp.x + sp.w ) / d, ( sp.y + sp.h ) / d ),
			D( sp.x / d, ( sp.y + sp.h ) / d );
		const ImTextureID id = static_cast< ImTextureID >( s_cs_srv );
		switch ( orient ) {
		case 1: dl->AddImageQuad( id, p1, p2, p3, p4, D, A, B, C, col ); break;
		case 2: dl->AddImageQuad( id, p1, p2, p3, p4, C, D, A, B, col ); break;
		case 3: dl->AddImageQuad( id, p1, p2, p3, p4, B, C, D, A, col ); break;
		default: dl->AddImageQuad( id, p1, p2, p3, p4, A, B, C, D, col ); break;
		}
	}

	ImVec2 cs_part_center( const float cx, const float cy, const float off, const int dir )
	{
		return ImVec2( dir == 1 ? cx + off : dir == 3 ? cx - off : cx, dir == 0 ? cy - off : dir == 2 ? cy + off : cy );
	}

	/* csgo target id timers ( C_CSPlayer::GetIDTarget, mp_playerid_delay 0.4 / mp_playerid_hold 0.2 ), tf2 targetid_pure.h */
	struct cs_target_id_t {
		float delay_ts = -1.f, delay_dur = 0.f, hold_ts = -1.f, hold_dur = 0.f, last = -1.f;
		int idx = 0, old = 0;
		bool old_enemy = false;

		static float ratio( const float ts, const float dur, const float now )
		{
			return ( ts <= 0.f || dur <= 0.f ) ? 0.f : std::clamp( ( ts - now ) / dur, 0.f, 1.f );
		}
		int get( const float now ) const
		{
			if ( !( now > delay_ts ) )
				return 0;
			if ( idx )
				return idx;
			return ( old && !( now > hold_ts ) ) ? old : 0;
		}
		void update( const float now, const int hit, const bool enemy )
		{
			if ( now < last )
				*this = cs_target_id_t{ };
			last = now;
			idx  = 0;
			if ( !hit )
				return;
			if ( !get( now ) && ( !old || ( ratio( delay_ts, delay_dur, now ) == 0.f && ratio( hold_ts, hold_dur, now ) == 0.f ) ) ) {
				delay_ts  = now + 0.4f;
				delay_dur = 0.4f;
			}
			idx       = hit;
			old       = hit;
			old_enemy = enemy;
			hold_ts   = now + 0.2f;
			hold_dur  = 0.2f;
		}
	};

	void draw_csgo( ImDrawList* dl, const n_hud::game_t& game, const float cx_in, const float cy_in )
	{
		const int scr_h = static_cast< int >( g_ctx.m_height );
		if ( scr_h <= 0 )
			return;

		const bool is_static  = GET_VARIABLE( g_variables.m_csgo_crosshair_style, int ) == 1;
		const float vel_sens  = std::max( GET_VARIABLE( g_variables.m_csgo_crosshair_vel_sens, float ), 0.f );
		const float tau       = std::max( GET_VARIABLE( g_variables.m_csgo_crosshair_smooth, float ), 0.f );
		const float scale_var = GET_VARIABLE( g_variables.m_csgo_crosshair_scale, float );
		const float s         = scale_var > 0.05f ? scale_var : 1.f;
		const bool crisp      = GET_VARIABLE( g_variables.m_csgo_crosshair_crisp, bool );
		const bool additive   = GET_VARIABLE( g_variables.m_csgo_crosshair_additive, bool );
		const bool pips       = GET_VARIABLE( g_variables.m_csgo_crosshair_pips, bool );
		const float black     = GET_VARIABLE( g_variables.m_csgo_crosshair_black, float );
		void* const crisp_tag = crisp ? reinterpret_cast< void* >( 1 ) : nullptr;

		cs_state_t st{ };
		st.valid     = game.m_local && game.m_alive;
		st.on_ground = ( game.m_flags & 1 ) != 0; /* FL_ONGROUND */
		st.ducking   = ( game.m_flags & 2 ) != 0; /* FL_DUCKING */
		st.speed_2d  = game.m_speed;
		st.vel_z     = game.m_velocity[ 2 ];

		const float dt = std::clamp( ImGui::GetIO( ).DeltaTime, 0.f, 0.25f );

		/* GetReticleCrosshairGap; style 1 parks on cl_fixedcrosshairgap */
		float gap = k_cs_fixed_gap;
		if ( !is_static ) {
			float gap_units = 10.f;
			if ( st.valid ) {
				if ( !st.on_ground )
					gap_units = 30.f;
				else if ( st.ducking )
					gap_units = 3.f;
				else if ( std::sqrt( st.speed_2d * st.speed_2d + st.vel_z * st.vel_z ) > 100.f )
					gap_units = 20.f;
			}
			gap_units = 10.f + ( gap_units - 10.f ) * vel_sens;
			gap       = std::floor( scr_h * gap_units / 768.f );
		}
		gap += GET_VARIABLE( g_variables.m_csgo_crosshair_gap, float );
		static float s_gap_sm = 0.f;
		gap                   = cs_ease( s_gap_sm, gap, dt, tau );

		/* GetReticleWeaponSpread */
		float arc_off        = 0.f;
		const bool draw_arcs = !is_static && GET_VARIABLE( g_variables.m_csgo_crosshair_arcs, bool );
		if ( draw_arcs ) {
			const float inacc       = st.valid ? cs_update_inaccuracy( st, dt, vel_sens ) : 0.f;
			const float spread_dist = ( inacc + k_cs_spread ) * 320.f / std::tan( k_cs_fov * 0.5f * 3.14159265f / 180.f );
			arc_off                 = std::floor( spread_dist * scr_h / 480.f + 0.5f ) + k_cs_arc_offset;
			static float s_arc_sm   = 0.f;
			arc_off                 = cs_ease( s_arc_sm, arc_off, dt, tau );
		}

		/* .crosshair translate3d( 0.5px, 0.5px, 0 ) */
		const float cx = std::floor( cx_in ) + 0.5f;
		const float cy = std::floor( cy_in ) + 0.5f;

		/* .crosshair--enemy #c93121 on GetIDTarget() enemy */
		const c_color col_var = GET_VARIABLE( g_variables.m_csgo_crosshair_color, c_color );
		int r = col_var[ 0 ], g = col_var[ 1 ], b = col_var[ 2 ];
		{
			static cs_target_id_t s_tid{ };
			const float now = static_cast< float >( ImGui::GetTime( ) );
			s_tid.update( now, game.m_id_target, game.m_id_enemy );
			const int cur = s_tid.get( now );
			const bool enemy = cur && ( cur == s_tid.idx ? game.m_id_enemy : s_tid.old_enemy );
			if ( enemy && GET_VARIABLE( g_variables.m_csgo_crosshair_enemy_red, bool ) ) {
				r = 0xc9;
				g = 0x31;
				b = 0x21;
			}
		}
		const bool want_linear = GET_VARIABLE( g_variables.m_csgo_crosshair_linear, bool );
		const bool linear      = want_linear && cs_linear_ok( );
		if ( linear ) {
			r = cs_to_linear8( r );
			g = cs_to_linear8( g );
			b = cs_to_linear8( b );
		}
		const float a_mul  = col_var[ 3 ] / 255.f;
		const ImU32 lit    = IM_COL32( r, g, b, static_cast< int >( 255.f * a_mul + 0.5f ) );
		const float pip_a  = a_mul * k_cs_pip_opacity;
		const ImU32 pip    = IM_COL32( r, g, b, static_cast< int >( 255.f * pip_a + 0.5f ) );
		const float bpip_a = cs_wash_alpha( k_cs_black_pip_wash, black, want_linear && !linear );
		const float circ_a = cs_wash_alpha( k_cs_circle_wash, black, want_linear && !linear );
		const ImU32 bpip   = IM_COL32( 0, 0, 0, static_cast< int >( bpip_a + 0.5f ) );
		const ImU32 circ   = IM_COL32( 0, 0, 0, static_cast< int >( circ_a + 0.5f ) );

		const bool tex        = cs_ensure_atlas( cs_want_n( s, crisp ), linear );
		const float pip_off   = ( gap + k_cs_pip_offset ) * s;
		const float black_off = ( gap + k_cs_black_pip_offset ) * s;
		/* arm aspect stretches the 13 ( length ) axis, inner edge stays put */
		const float c_asp  = std::max( GET_VARIABLE( g_variables.m_csgo_crosshair_aspect, float ), 0.01f );
		const float pip_hm = c_asp >= 1.f ? c_asp : 1.f;
		const float pip_vm = c_asp <= 1.f ? 1.f / c_asp : 1.f;
		const float g_asp  = std::max( GET_VARIABLE( g_variables.m_csgo_crosshair_gap_aspect, float ), 0.01f );
		const float gap_hm = g_asp >= 1.f ? g_asp : 1.f;
		const float gap_vm = g_asp <= 1.f ? 1.f / g_asp : 1.f;
		const float arc_s  = arc_off * s;

		/* pips / arcs / dot = SRGBadditive; off = plain alpha so a bright pick keeps its hue */
		const ImDrawCallback lit_cb = additive ? cs_add : cs_normal;
		if ( linear )
			dl->AddCallback( cs_linear_on, nullptr );
		dl->AddCallback( lit_cb, crisp_tag );

		if ( pips )
			for ( int i = 0; i < 4; ++i ) {
				const bool horiz = ( i & 1 ) != 0;
				const float off  = pip_off * ( horiz ? gap_hm : gap_vm );
				if ( !tex ) {
					cs_draw_texels( dl, &k_cs_pip[ 0 ][ 0 ][ 0 ], 5, 13, cx, cy, off, i, r, g, b, pip_a, s );
					continue;
				}
				const float len = 13.f * ( horiz ? pip_hm : pip_vm ) * s;
				const ImVec2 c  = cs_part_center( cx, cy, off + ( len - 13.f * s ) * 0.5f, i );
				cs_draw_image( dl, s_sp_pip, c.x, c.y, horiz ? len : 5.f * s, horiz ? 5.f * s : len, i, pip );
			}

		if ( draw_arcs ) {
			const float h = k_cs_arc_size * 0.5f * s;
			const float t = 0.5f * s;
			dl->AddRectFilled( ImVec2( cx - h, cy - arc_s - t ), ImVec2( cx + h, cy - arc_s + t ), lit );
			dl->AddRectFilled( ImVec2( cx - h, cy + arc_s - t ), ImVec2( cx + h, cy + arc_s + t ), lit );
			dl->AddRectFilled( ImVec2( cx - arc_s - t, cy - h ), ImVec2( cx - arc_s + t, cy + h ), lit );
			dl->AddRectFilled( ImVec2( cx + arc_s - t, cy - h ), ImVec2( cx + arc_s + t, cy + h ), lit );
		}

		dl->AddCallback( cs_normal, crisp_tag );

		/* black pips = the arms' shadow, drop with the arms */
		if ( pips )
			for ( int i = 0; i < 4; ++i ) {
				const bool horiz = ( i & 1 ) != 0;
				const float off  = black_off * ( horiz ? gap_hm : gap_vm );
				if ( !tex ) {
					cs_draw_texels( dl, &k_cs_black_pip[ 0 ][ 0 ][ 0 ], 1, 7, cx, cy, off, i, 0, 0, 0, bpip_a / 255.f, s );
					continue;
				}
				const ImVec2 c = cs_part_center( cx, cy, off, i );
				cs_draw_image( dl, s_sp_black_pip, c.x, c.y, ( horiz ? 7.f : 1.f ) * s, ( horiz ? 1.f : 7.f ) * s, i, bpip );
			}

		if ( tex )
			cs_draw_image( dl, s_sp_circle, cx, cy, 7.f * s, 7.f * s, 0, circ );
		else
			cs_draw_texels( dl, &k_cs_circle[ 0 ][ 0 ][ 0 ], 7, 7, cx, cy, 0.f, 0, 0, 0, 0, circ_a / 255.f, s );

		/* dot = panel background-color: opaque, additive, 1px */
		dl->AddCallback( lit_cb, crisp_tag );
		dl->AddRectFilled( ImVec2( cx - 0.5f * s, cy - 0.5f * s ), ImVec2( cx + 0.5f * s, cy + 0.5f * s ), lit );
		if ( linear )
			dl->AddCallback( cs_linear_off, nullptr );
		dl->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
	}
}

namespace
{
	std::atomic< bool > s_stock_hidden{ false };
	bool s_stock_saved = true;

	bool stock_crosshair_value( )
	{
		CConVar* const convar = Interfaces::pConVar ? Interfaces::pConVar->FindVar( "crosshair" ) : nullptr;
		if ( !convar )
			return true;
		/* EConVarType 0 = bool, else read as int */
		return convar->nType == 0 ? convar->value.i1 : convar->value.i32 != 0;
	}
}

/* game thread: stock "crosshair" convar off while ours is on ( botox mc_hud ), saved value back on disable / eject */
void n_hud::crosshair_sync_stock( )
{
	const bool want = n_hud::crosshair_owns_stock( );
	if ( want == s_stock_hidden )
		return;

	if ( want ) {
		s_stock_saved = stock_crosshair_value( );
		n_misc_impl::exec_now( "crosshair 0" );
	}
	else
		n_misc_impl::exec_now( s_stock_saved ? "crosshair 1" : "crosshair 0" );

	s_stock_hidden = want;
}

void n_hud::crosshair_setup( )
{
	if ( !s_compile_thread.joinable( ) )
		s_compile_thread = std::thread( compile_all );
}

void n_hud::crosshair_shutdown( )
{
	/* on_paint restores the stock crosshair once m_unloading is set */
	for ( int i = 0; i < 50 && s_stock_hidden; ++i )
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );

	if ( s_compile_thread.joinable( ) )
		s_compile_thread.join( );
}

/* render thread: shaders + frame copy */
void n_hud::crosshair_release( )
{
	for ( ID3D11PixelShader*& ps : s_ps )
		if ( ps ) {
			ps->Release( );
			ps = nullptr;
		}
	if ( s_srv )
		s_srv->Release( );
	if ( s_copy )
		s_copy->Release( );
	if ( s_add_state )
		s_add_state->Release( );
	s_srv       = nullptr;
	s_copy      = nullptr;
	s_add_state = nullptr;

	cs_release_atlas( );
	if ( s_cs_point )
		s_cs_point->Release( );
	if ( s_cs_normal )
		s_cs_normal->Release( );
	s_cs_point  = nullptr;
	s_cs_normal = nullptr;
}

bool n_hud::crosshair_owns_stock( )
{
	return ( GET_VARIABLE( g_variables.m_custom_crosshair, bool ) || GET_VARIABLE( g_variables.m_csgo_crosshair, bool ) ) && !g_ctx.m_unloading;
}

void n_hud::crosshair_render( const game_t& game )
{
	const bool custom = GET_VARIABLE( g_variables.m_custom_crosshair, bool );
	const bool csgo   = GET_VARIABLE( g_variables.m_csgo_crosshair, bool );
	if ( ( !custom && !csgo ) || !game.m_local || !game.m_alive || game.m_scoped )
		return;

	if ( !GET_VARIABLE( g_variables.m_force_crosshair, bool ) && game.m_sniper )
		return;

	ImDrawList* const list = ImGui::GetBackgroundDrawList( );
	const float cx = g_ctx.m_width * 0.5f;
	const int first = list->VtxBuffer.Size;
	if ( custom )
		draw_custom( list, read_settings( ), cx, g_ctx.m_height * 0.5f, 1.f, game.m_speed );
	if ( csgo )
		draw_csgo( list, game, cx, g_ctx.m_height * 0.5f );

	/* aspect changer: same x widen the stretched world got ( csgo overlay_aspect_scale ) */
	if ( const float aspect = n_view::overlay_aspect_scale( ); std::fabs( aspect - 1.f ) >= 0.001f )
		for ( int v = first; v < list->VtxBuffer.Size; ++v )
			list->VtxBuffer[ v ].pos.x = cx + ( list->VtxBuffer[ v ].pos.x - cx ) * aspect;
}
