#include "fx.h"

#include "../../config/console.h"
#include "../../config/variables.h"
#include "../../menu/color_curve.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <string>

static const char k_shader[] =
	"float3 raw(float2 t){return tex2Dlod(s0,float4(t,0,0)).rgb;}"
	"float3 src(float2 t){\n"
	"#if SHIFT\n"
	"float4 q=t.xyxy+c10;"
	"return float3(tex2Dlod(s0,float4(q.xy,0,0)).r,tex2Dlod(s0,float4(q.zw,0,0)).g,tex2Dlod(s0,float4(t+c11.xy,0,0)).b);\n"
	"#else\n"
	"return raw(t);\n"
	"#endif\n"
	"}\n"
	"#if GRAIN\n"
	"float4 rnm(float2 tc){"
	"float n=sin(dot(tc,float2(12.9898,78.233)))*43758.5453;"
	"return float4(frac(n),frac(n*1.2154),frac(n*1.3453),frac(n*1.3647))*2.0-1.0;}"
	"float2 grad(float perm,float z){return rnm(float2(perm,z)).rg*4.0-1.0;}"
	"float pnoise(float2 p,float z){"
	"float2 pi=0.00390625*floor(p)+0.001953125;"
	"float2 pf=frac(p);"
	"float n00=dot(grad(rnm(pi).a,z),pf);"
	"float n01=dot(grad(rnm(pi+float2(0.0,0.00390625)).a,z),pf-float2(0.0,1.0));"
	"float n10=dot(grad(rnm(pi+float2(0.00390625,0.0)).a,z),pf-float2(1.0,0.0));"
	"float n11=dot(grad(rnm(pi+0.00390625).a,z),pf-1.0);"
	"float2 f=pf*pf*pf*(pf*(pf*6.0-15.0)+10.0);"
	"return lerp(lerp(n00,n01,f.y),lerp(n10,n11,f.y),f.x);}\n"
	"#endif\n"
	"float4 main(float2 uv:TEXCOORD0):COLOR0{"
	"float3 c=src(uv);\n"
	"#if DEBAND\n"
	"float2 dq=uv*c11.zw,dh=c13.xy*0.5;"
	"float dn=frac(52.9829189*frac(dot(dq+c16.w,float2(0.06711056,0.00583715))));"
	"float2 dd;sincos(6.2831853*dn,dd.y,dd.x);"
	"float3 d0=raw(uv),da=0.0;"
	"[loop]for(float di=0.5;di<16.0;di+=1.0){"
	"if(di>c17.x)break;"
	"float3 dp=d0,dj=0.0;float dk=1.0,dl=0.0;"
	"[loop]for(float dm=0.0;dm<12.0;dm+=1.0){"
	"float2 df=dq+dd*dk;"
	"float3 ds=raw((df-frac(df))*c13.xy+dh);"
	"dj+=clamp(ds-dp,-c16.x,c16.x);dp=ds;"
	"da+=dj*(sqrt(dk)*exp2(-dk*c16.y)*(dk-dl));dl=dk;dk=max(dk+1.0,dk*c18.z);}"
	"dd=float2(dd.x*c9.z-dd.y*c9.w,dd.x*c9.w+dd.y*c9.z);}"
	"c+=da*c18.w;\n"
	"#endif\n"
	"#if VIGNETTE\n"
	"float2 vt=uv-0.5;"
	"vt.x*=c7.z;"
	"float vm=smoothstep(c7.x,c7.y,length(vt));"
	"vm=lerp(vm,1.0-vm,c7.w);"
	"if(vm*c9.x>0.5){"
	"float2 vp=uv*c11.zw;"
	"float2 vd;"
	"sincos(6.2831853*frac(52.9829189*frac(dot(vp,float2(0.06711056,0.00583715)))),vd.y,vd.x);"
	"float2 vs=vm*c9.x*c13.xy;"
	"float3 vb=c;"
	"[loop]for(float i=0.5;i<24.0;i+=1.0){"
	"vb+=src(uv+vd*sqrt(i/24.0)*vs);"
	"vd=float2(vd.x*-0.73736888-vd.y*0.67549029,vd.x*0.67549029+vd.y*-0.73736888);}"
	"c=vb/25.0;}\n"
	"#endif\n"
	"#if SHARPEN\n"
	"float3 b=src(uv+float2(c13.x,-c13.y)*0.5);"
	"b+=src(uv-c13.xy*0.5);"
	"b+=src(uv+c13.xy*0.5);"
	"b+=src(uv-float2(c13.x,-c13.y)*0.5);"
	"float d=dot(c-b*0.25,float3(0.2126,0.7152,0.0722));"
	"d=sign(d)*max(abs(d)-c13.w,0.0);\n"
	"#if VIGNETTE\n"
	"d*=1.0-vm*c9.y;\n"
	"#endif\n"
	"float hc=0.1*max(c13.z,1.0);"
	"c=saturate(c+clamp(d*c13.z,-hc,hc));\n"
	"#endif\n"
	"#if BASIC\n"
	"c*=c0.rgb*c1.z;\n"
	"#endif\n"
	"#if TEMPERATURE\n"
	"c.r=saturate(c.r+c1.y*0.15);"
	"c.g=saturate(c.g+c1.y*0.05);"
	"c.b=saturate(c.b-c1.y*0.15);\n"
	"#else\n"
	"c=saturate(c);\n"
	"#endif\n"
	"#if LEVELS\n"
	"float3 li=saturate((c-c5.x)/(c5.y-c5.x));"
	"c=pow(li,c5.z);\n"
	"#endif\n"
	"#if BASIC\n"
	"float luma=dot(c,float3(0.2126,0.7152,0.0722));"
	"c=luma+(c-luma)*c1.x;\n"
	"#endif\n"
	"#if HUE\n"
	"float3 h;"
	"h.r=dot(c,c2.xyz);"
	"h.g=dot(c,c3.xyz);"
	"h.b=dot(c,c4.xyz);"
	"c=saturate(h);\n"
	"#else\n"
	"c=saturate(c);\n"
	"#endif\n"
	"#if CURVES\n"
	"float3 cu=c*(255.0/256.0)+(0.5/256.0);"
	"c=float3(tex2Dlod(s1,float4(cu.r,0.5,0,0)).r,tex2Dlod(s1,float4(cu.g,0.5,0,0)).g,tex2Dlod(s1,float4(cu.b,0.5,0,0)).b);\n"
	"#endif\n"
	"#if BASIC\n"
	"c=saturate(c6.x+c*c6.y);\n"
	"#endif\n"
	"#if TONE\n"
	"float tl=dot(c,float3(0.2126,0.7152,0.0722));"
	"float hw=smoothstep(0.5,1.0,tl);"
	"float sw=1.0-smoothstep(0.0,0.5,tl);"
	"c=saturate(c+c6.z*hw+c6.w*sw);\n"
	"#endif\n"
	"#if BASIC\n"
	"c=saturate((c-0.5)*c0.w+0.5);\n"
	"#endif\n"
	"#if POSTERIZE\n"
	"float pn=frac(52.9829189*frac(dot(uv*c11.zw,float2(0.06711056,0.00583715))))-0.5;"
	"float3 pq=floor(saturate(c)*c17.y+0.5+pn*c17.z)/c17.y;"
	"c=lerp(c,saturate(pq),c17.w);\n"
	"#endif\n"
	"#if INVERT\n"
	"float3 iv=c18.y>0.5?c+1.0-2.0*dot(c,float3(0.2126,0.7152,0.0722)):1.0-c;"
	"c=lerp(c,saturate(iv),c18.x);\n"
	"#endif\n"
	"#if VIGNETTE\n"
	"c=lerp(c,c8.rgb,vm*c8.a);\n"
	"#endif\n"
	"#if GRAIN\n"
	"float2 q=uv*2.0-1.0;"
	"q.x*=c15.z;"
	"float2 r=float2(q.x*c14.x-q.y*c14.y,q.y*c14.x+q.x*c14.y);"
	"r.x/=c15.z;"
	"float n=pnoise((r*0.5+0.5)*c15.xy,c14.z);"
	"float gl=saturate(abs(dot(c,float3(0.299,0.587,0.114))-c12.x)*c12.y);"
	"gl*=gl;"
	"c=saturate(c+n*lerp(1.0-gl*gl,1.0,c12.z)*c14.w);\n"
	"#endif\n"
	"#if DEBAND\n"
	"c+=c16.z*(dn+frac(52.9829189*frac(dot(dq+c16.w*1.7+37.0,float2(0.00583715,0.06711056))))-1.0);\n"
	"#endif\n"
	"return float4(c,1);"
	"}";

namespace
{
	enum e_grade_flag : unsigned int {
		grade_temperature = 1u << 0,
		grade_levels      = 1u << 1,
		grade_hue         = 1u << 2,
		grade_curves      = 1u << 3,
		grade_tone        = 1u << 4,
		grade_basic       = 1u << 5,
		grade_sharpen     = 1u << 6,
		grade_grain       = 1u << 7,
		grade_vignette    = 1u << 8,
		grade_invert      = 1u << 9,
		grade_posterize   = 1u << 10,
		grade_deband      = 1u << 11,
		grade_shift       = 1u << 12,
	};

	ID3D11Texture2D* g_lut_texture  = nullptr;
	ID3D11ShaderResourceView* g_lut = nullptr;
	n_color_curve::curve_t g_lut_key[ 4 ]{ };
	bool g_lut_valid           = false;
	unsigned int g_grain_frame = 0;

	std::string variant( const unsigned int flags )
	{
		const auto bit = [ flags ]( const unsigned int flag ) { return ( flags & flag ) ? 1 : 0; };

		return std::format( "#define TEMPERATURE {}\n#define LEVELS {}\n#define HUE {}\n#define CURVES {}\n#define TONE {}\n#define BASIC {}\n"
		                    "#define SHARPEN {}\n#define GRAIN {}\n#define VIGNETTE {}\n#define INVERT {}\n#define POSTERIZE {}\n#define DEBAND {}\n"
		                    "#define SHIFT {}\n",
		                    bit( grade_temperature ), bit( grade_levels ), bit( grade_hue ), bit( grade_curves ), bit( grade_tone ), bit( grade_basic ),
		                    bit( grade_sharpen ), bit( grade_grain ), bit( grade_vignette ), bit( grade_invert ), bit( grade_posterize ),
		                    bit( grade_deband ), bit( grade_shift ) ) +
		       k_shader;
	}

	void compute_hue_matrix( const float theta, float matrix[ 3 ][ 3 ] )
	{
		const float cosine = std::cos( theta ), sine = std::sin( theta );
		const float lx = 0.213f, ly = 0.715f, lz = 0.072f;
		const float inverse = 1.f - cosine;

		matrix[ 0 ][ 0 ] = cosine + inverse * lx * lx;
		matrix[ 0 ][ 1 ] = inverse * lx * ly - sine * lz;
		matrix[ 0 ][ 2 ] = inverse * lx * lz + sine * ly;
		matrix[ 1 ][ 0 ] = inverse * ly * lx + sine * lz;
		matrix[ 1 ][ 1 ] = cosine + inverse * ly * ly;
		matrix[ 1 ][ 2 ] = inverse * ly * lz - sine * lx;
		matrix[ 2 ][ 0 ] = inverse * lz * lx - sine * ly;
		matrix[ 2 ][ 1 ] = inverse * lz * ly + sine * lx;
		matrix[ 2 ][ 2 ] = cosine + inverse * lz * lz;
	}

	void load_curves( n_color_curve::curve_t ( &curves )[ 4 ] )
	{
		curves[ 0 ] = n_color_curve::load( GET_VARIABLE( g_variables.m_color_correction_curve_points, std::vector< float > ) );
		curves[ 1 ] = n_color_curve::load( GET_VARIABLE( g_variables.m_color_correction_curve_red_points, std::vector< float > ) );
		curves[ 2 ] = n_color_curve::load( GET_VARIABLE( g_variables.m_color_correction_curve_green_points, std::vector< float > ) );
		curves[ 3 ] = n_color_curve::load( GET_VARIABLE( g_variables.m_color_correction_curve_blue_points, std::vector< float > ) );
	}

	bool update_lut( ID3D11Device* device, ID3D11DeviceContext* context, const n_color_curve::curve_t ( &curves )[ 4 ] )
	{
		if ( g_lut_valid && std::memcmp( curves, g_lut_key, sizeof( g_lut_key ) ) == 0 )
			return true;

		if ( !g_lut_texture ) {
			D3D11_TEXTURE2D_DESC desc{ };
			desc.Width            = 256;
			desc.Height           = 1;
			desc.MipLevels        = 1;
			desc.ArraySize        = 1;
			desc.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
			desc.SampleDesc.Count = 1;
			desc.Usage            = D3D11_USAGE_DYNAMIC;
			desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
			desc.CPUAccessFlags   = D3D11_CPU_ACCESS_WRITE;

			if ( FAILED( device->CreateTexture2D( &desc, nullptr, &g_lut_texture ) ) || FAILED( device->CreateShaderResourceView( g_lut_texture, nullptr, &g_lut ) ) ) {
				n_color_correction::release( );
				return false;
			}
		}

		D3D11_MAPPED_SUBRESOURCE mapped{ };
		if ( FAILED( context->Map( g_lut_texture, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) )
			return g_lut_valid;

		auto* row = static_cast< unsigned char* >( mapped.pData );
		for ( int i = 0; i < 256; i++ ) {
			const float master = n_color_curve::evaluate( curves[ 0 ], i / 255.f );

			for ( int channel = 0; channel < 3; channel++ )
				row[ i * 4 + channel ] = static_cast< unsigned char >( n_color_curve::evaluate( curves[ 1 + channel ], master ) * 255.f + 0.5f );

			row[ i * 4 + 3 ] = 255;
		}

		context->Unmap( g_lut_texture, 0 );

		std::memcpy( g_lut_key, curves, sizeof( g_lut_key ) );
		g_lut_valid = true;
		return true;
	}

	unsigned int grade_flags( )
	{
		unsigned int flags = 0;

		if ( GET_VARIABLE( g_variables.m_sharpen, bool ) && GET_VARIABLE( g_variables.m_sharpen_strength, float ) > 0.f )
			flags |= grade_sharpen;

		if ( GET_VARIABLE( g_variables.m_film_grain, bool ) && GET_VARIABLE( g_variables.m_film_grain_intensity, float ) > 0.f )
			flags |= grade_grain;

		if ( GET_VARIABLE( g_variables.m_vignette, bool ) &&
		     ( GET_VARIABLE( g_variables.m_vignette_color, c_color ).get< color_type_a >( ) > 0 || GET_VARIABLE( g_variables.m_vignette_blur, float ) > 0.f ) )
			flags |= grade_vignette;

		if ( GET_VARIABLE( g_variables.m_invert_filter, bool ) && GET_VARIABLE( g_variables.m_invert_filter_strength, float ) > 0.f )
			flags |= grade_invert;

		if ( GET_VARIABLE( g_variables.m_posterize, bool ) && GET_VARIABLE( g_variables.m_posterize_strength, float ) > 0.f )
			flags |= grade_posterize;

		if ( GET_VARIABLE( g_variables.m_deband, bool ) )
			flags |= grade_deband;

		/* depth based = depth_fx.cpp draws it */
		if ( GET_VARIABLE( g_variables.m_channel_shift, bool ) && !GET_VARIABLE( g_variables.m_channel_shift_depth, bool ) ) {
			const float offsets[ 6 ] = { GET_VARIABLE( g_variables.m_channel_shift_red_x, float ),   GET_VARIABLE( g_variables.m_channel_shift_red_y, float ),
				                         GET_VARIABLE( g_variables.m_channel_shift_green_x, float ), GET_VARIABLE( g_variables.m_channel_shift_green_y, float ),
				                         GET_VARIABLE( g_variables.m_channel_shift_blue_x, float ),  GET_VARIABLE( g_variables.m_channel_shift_blue_y, float ) };

			if ( std::any_of( std::begin( offsets ), std::end( offsets ), [ ]( const float offset ) { return offset != 0.f; } ) )
				flags |= grade_shift;
		}

		if ( !GET_VARIABLE( g_variables.m_color_correction, bool ) )
			return flags;

		if ( GET_VARIABLE( g_variables.m_color_correction_temperature, float ) != 0.f )
			flags |= grade_temperature;

		if ( GET_VARIABLE( g_variables.m_color_correction_levels_in_black, float ) != 0.f ||
		     GET_VARIABLE( g_variables.m_color_correction_levels_in_white, float ) != 1.f ||
		     GET_VARIABLE( g_variables.m_color_correction_levels_gamma, float ) != 1.f )
			flags |= grade_levels;

		if ( GET_VARIABLE( g_variables.m_color_correction_hue, float ) != 0.f )
			flags |= grade_hue;

		n_color_curve::curve_t curves[ 4 ];
		load_curves( curves );

		for ( const n_color_curve::curve_t& curve : curves )
			if ( !n_color_curve::is_identity( curve ) )
				flags |= grade_curves;

		if ( GET_VARIABLE( g_variables.m_color_correction_highlights, float ) != 0.f ||
		     GET_VARIABLE( g_variables.m_color_correction_shadows, float ) != 0.f )
			flags |= grade_tone;

		if ( GET_VARIABLE( g_variables.m_color_correction_red, float ) != 1.f || GET_VARIABLE( g_variables.m_color_correction_green, float ) != 1.f ||
		     GET_VARIABLE( g_variables.m_color_correction_blue, float ) != 1.f || GET_VARIABLE( g_variables.m_color_correction_exposure, float ) != 0.f ||
		     GET_VARIABLE( g_variables.m_color_correction_saturation, float ) != 1.f ||
		     GET_VARIABLE( g_variables.m_color_correction_contrast, float ) != 1.f ||
		     GET_VARIABLE( g_variables.m_color_correction_levels_out_black, float ) != 0.f ||
		     GET_VARIABLE( g_variables.m_color_correction_levels_out_white, float ) != 1.f )
			flags |= grade_basic;

		return flags;
	}
}

void n_color_correction::preload( )
{
	n_fx::prefetch( variant( grade_flags( ) ) );
}

void n_color_correction::run( n_fx::frame_t& frame )
{
	const unsigned int flags = grade_flags( );
	if ( !flags )
		return;

	/* new stage mix compiles off thread: the pass sits out until it lands, never a hitch on the toggle */
	ID3D11PixelShader* const shader = n_fx::pixel_shader( variant( flags ) );
	if ( !shader )
		return;

	if ( flags & grade_curves ) {
		n_color_curve::curve_t curves[ 4 ];
		load_curves( curves );

		if ( !update_lut( frame.m_device, frame.m_context, curves ) ) {
			static bool logged_lut = false;
			if ( !std::exchange( logged_lut, true ) )
				g_console.print< n_console::log_level::WARNING >( "color correction: curves table creation failed" );
			return;
		}
	}

	ID3D11ShaderResourceView* const input = n_fx::grab( frame );
	if ( !input )
		return;

	const float width  = static_cast< float >( frame.m_width );
	const float height = static_cast< float >( frame.m_height );

	float block[ 19 ][ 4 ]{ };

	block[ 0 ][ 0 ] = GET_VARIABLE( g_variables.m_color_correction_red, float );
	block[ 0 ][ 1 ] = GET_VARIABLE( g_variables.m_color_correction_green, float );
	block[ 0 ][ 2 ] = GET_VARIABLE( g_variables.m_color_correction_blue, float );
	block[ 0 ][ 3 ] = GET_VARIABLE( g_variables.m_color_correction_contrast, float );

	block[ 1 ][ 0 ] = GET_VARIABLE( g_variables.m_color_correction_saturation, float );
	block[ 1 ][ 1 ] = GET_VARIABLE( g_variables.m_color_correction_temperature, float );
	block[ 1 ][ 2 ] = std::pow( 2.f, GET_VARIABLE( g_variables.m_color_correction_exposure, float ) );

	float hue_matrix[ 3 ][ 3 ];
	compute_hue_matrix( GET_VARIABLE( g_variables.m_color_correction_hue, float ) * ( 3.14159265f / 180.f ), hue_matrix );
	for ( int row = 0; row < 3; ++row )
		for ( int column = 0; column < 3; ++column )
			block[ 2 + row ][ column ] = hue_matrix[ row ][ column ];

	const float in_black = GET_VARIABLE( g_variables.m_color_correction_levels_in_black, float );
	const float in_white = std::max( GET_VARIABLE( g_variables.m_color_correction_levels_in_white, float ), in_black + 0.001f );
	const float gamma    = GET_VARIABLE( g_variables.m_color_correction_levels_gamma, float );

	block[ 5 ][ 0 ] = in_black;
	block[ 5 ][ 1 ] = in_white;
	block[ 5 ][ 2 ] = gamma > 0.001f ? 1.f / gamma : 1.f;

	const float out_black = GET_VARIABLE( g_variables.m_color_correction_levels_out_black, float );

	block[ 6 ][ 0 ] = out_black;
	block[ 6 ][ 1 ] = GET_VARIABLE( g_variables.m_color_correction_levels_out_white, float ) - out_black;
	block[ 6 ][ 2 ] = GET_VARIABLE( g_variables.m_color_correction_highlights, float );
	block[ 6 ][ 3 ] = GET_VARIABLE( g_variables.m_color_correction_shadows, float );

	block[ 13 ][ 0 ] = 1.f / width;
	block[ 13 ][ 1 ] = 1.f / height;
	block[ 13 ][ 2 ] = GET_VARIABLE( g_variables.m_sharpen_strength, float );
	block[ 13 ][ 3 ] = GET_VARIABLE( g_variables.m_sharpen_threshold, float );

	const unsigned int grain_frame = g_grain_frame++;
	const float grain_angle        = std::fmod( static_cast< float >( grain_frame % 4096u ) * 2.39996323f, 6.28318531f );
	const float grain_size         = std::max( GET_VARIABLE( g_variables.m_film_grain_size, float ), 0.5f );

	block[ 14 ][ 0 ] = std::cos( grain_angle );
	block[ 14 ][ 1 ] = std::sin( grain_angle );
	block[ 14 ][ 2 ] = static_cast< float >( grain_frame % 256u ) / 256.f + 0.5f / 256.f;
	block[ 14 ][ 3 ] = GET_VARIABLE( g_variables.m_film_grain_intensity, float );

	block[ 15 ][ 0 ] = width / grain_size;
	block[ 15 ][ 1 ] = height / grain_size;
	block[ 15 ][ 2 ] = width / height;

	/* range floor: 1 / 0 would be inf * 0 = nan at the position */
	block[ 12 ][ 0 ] = GET_VARIABLE( g_variables.m_film_grain_response_position, float );
	block[ 12 ][ 1 ] = 1.f / std::max( GET_VARIABLE( g_variables.m_film_grain_response_range, float ), 0.01f );
	block[ 12 ][ 2 ] = GET_VARIABLE( g_variables.m_film_grain_response_minimum, float );

	const float vignette_radius = GET_VARIABLE( g_variables.m_vignette_radius, float );
	const float vignette_aspect = std::max( GET_VARIABLE( g_variables.m_vignette_aspect, float ), 0.1f );
	const float vignette_blur   = std::max( GET_VARIABLE( g_variables.m_vignette_blur, float ), 0.f );
	const c_color vignette      = GET_VARIABLE( g_variables.m_vignette_color, c_color );

	block[ 7 ][ 0 ] = vignette_radius;
	block[ 7 ][ 1 ] = vignette_radius + std::max( GET_VARIABLE( g_variables.m_vignette_feather, float ), 0.001f );
	block[ 7 ][ 2 ] = ( width / height ) / vignette_aspect;
	block[ 7 ][ 3 ] = GET_VARIABLE( g_variables.m_vignette_invert, bool ) ? 1.f : 0.f;

	block[ 8 ][ 0 ] = vignette.get< color_type_r >( ) / 255.f;
	block[ 8 ][ 1 ] = vignette.get< color_type_g >( ) / 255.f;
	block[ 8 ][ 2 ] = vignette.get< color_type_b >( ) / 255.f;
	block[ 8 ][ 3 ] = vignette.get< color_type_a >( ) / 255.f;

	/* deband tap growth: 12 taps from 1 px, r = max( r + 1, r * q ), q bisected so tap 12 lands on 5 * radius */
	const float deband_radius = std::clamp( GET_VARIABLE( g_variables.m_deband_radius, float ), 4.f, 48.f );
	const int deband_rays     = std::clamp( GET_VARIABLE( g_variables.m_deband_iterations, int ), 1, 4 ) * 4;
	float deband_low = 1.f, deband_high = 4.f;
	for ( int pass = 0; pass < 32; pass++ ) {
		const float growth = ( deband_low + deband_high ) * 0.5f;
		float reach        = 1.f;
		for ( int tap = 1; tap < 12; tap++ )
			reach = std::max( reach + 1.f, reach * growth );
		( reach < 5.f * deband_radius ? deband_low : deband_high ) = growth;
	}

	const float deband_growth = ( deband_low + deband_high ) * 0.5f;
	float deband_weight = 0.f, deband_reach = 1.f, deband_last = 0.f;
	for ( int tap = 0; tap < 12; tap++ ) {
		deband_weight += std::sqrt( deband_reach ) * std::exp2( -deband_reach * 1.4426950f / deband_radius ) * ( deband_reach - deband_last );
		deband_last  = deband_reach;
		deband_reach = std::max( deband_reach + 1.f, deband_reach * deband_growth );
	}

	const float deband_turn = 6.28318531f / static_cast< float >( deband_rays );

	block[ 9 ][ 0 ] = vignette_blur;
	block[ 9 ][ 1 ] = vignette_blur > 0.f ? 1.f : 0.f;
	block[ 9 ][ 2 ] = std::cos( deband_turn );
	block[ 9 ][ 3 ] = std::sin( deband_turn );

	block[ 10 ][ 0 ] = GET_VARIABLE( g_variables.m_channel_shift_red_x, float ) / width;
	block[ 10 ][ 1 ] = GET_VARIABLE( g_variables.m_channel_shift_red_y, float ) / height;
	block[ 10 ][ 2 ] = GET_VARIABLE( g_variables.m_channel_shift_green_x, float ) / width;
	block[ 10 ][ 3 ] = GET_VARIABLE( g_variables.m_channel_shift_green_y, float ) / height;

	block[ 11 ][ 0 ] = GET_VARIABLE( g_variables.m_channel_shift_blue_x, float ) / width;
	block[ 11 ][ 1 ] = GET_VARIABLE( g_variables.m_channel_shift_blue_y, float ) / height;
	block[ 11 ][ 2 ] = width;
	block[ 11 ][ 3 ] = height;

	block[ 16 ][ 0 ] = std::clamp( GET_VARIABLE( g_variables.m_deband_strength, float ), 1.f, 50.f ) * 0.001f;
	block[ 16 ][ 1 ] = 1.4426950f / deband_radius;
	block[ 16 ][ 2 ] = GET_VARIABLE( g_variables.m_deband_grain, float ) / ( 16.f * 255.f );
	block[ 16 ][ 3 ] = static_cast< float >( grain_frame % 64u ) * 5.588238f;

	block[ 17 ][ 0 ] = static_cast< float >( deband_rays );
	block[ 17 ][ 1 ] = static_cast< float >( std::clamp( GET_VARIABLE( g_variables.m_posterize_levels, int ), 2, 64 ) - 1 );
	block[ 17 ][ 2 ] = GET_VARIABLE( g_variables.m_posterize_dither, float );
	block[ 17 ][ 3 ] = GET_VARIABLE( g_variables.m_posterize_strength, float );

	block[ 18 ][ 0 ] = GET_VARIABLE( g_variables.m_invert_filter_strength, float );
	block[ 18 ][ 1 ] = GET_VARIABLE( g_variables.m_invert_filter_mode, int ) == 1 ? 1.f : 0.f;
	block[ 18 ][ 2 ] = deband_growth;
	block[ 18 ][ 3 ] = 1.f / ( static_cast< float >( deband_rays ) * deband_weight );

	n_fx::draw( shader, frame.m_rtv, frame.m_width, frame.m_height, { input, ( flags & grade_curves ) ? g_lut : nullptr }, block[ 0 ], 19 );

	static bool logged_draw = false;
	if ( !std::exchange( logged_draw, true ) )
		g_console.print( std::format( "color correction: first pass drawn, stages {:#x}", flags ).c_str( ) );
}

void n_color_correction::release( )
{
	if ( g_lut ) {
		g_lut->Release( );
		g_lut = nullptr;
	}
	if ( g_lut_texture ) {
		g_lut_texture->Release( );
		g_lut_texture = nullptr;
	}
	g_lut_valid = false;
}
