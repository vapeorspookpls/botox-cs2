#include "fx.h"
#include "depth_warp_shader.h"
#include "reflections_math.h"

#include "../../config/variables.h"
#include "../../utils/utils.h"
#include "../../../valve/interfaces/interfaces.h"
#include "../../../valve/math/math.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>

/* botox csgo depth passes at the hud point: emphasize + show depth, adaptive fog, depth distort + depth based channel shift ( csgo order around
   reflections / ao ). the csgo shaders run as they were: scene depth is rebuilt once a frame into csgo's own z buffer values ( near 7, far 28378 ).
   effect -> g_result -> finish ( gun pixels + alpha of the picture put back ) -> picture */
namespace
{
	constexpr float k_near = 7.f, k_far = 28377.92f;

	/* r = csgo z, g = how much of the pixel is gun. c0..c3 inverse view proj, c8.zw depth size, c10.w gun slice, c11 = { near, far } */
	const char k_depth_body[] = MB_DEPTH_COMMON
		"float4 main(float2 uv:TEXCOORD0):COLOR0{\n"
		"int2 p=int2(min(uv*c8.zw,c8.zw-1.0));float gun=0.0;\n"
		"#ifdef MS\n"
		"uint w,h,n;scene_depth.GetDimensions(w,h,n);\n"
		"float d=scene_depth.Load(p,0);bool have=false;\n"
		"[loop]for(uint i=0;i<n;i++){float s=scene_depth.Load(p,i);if(s<c10.w)gun+=1.0;else if(!have){d=s;have=true;}}\n"
		"gun/=(float)n;\n"
		"#else\n"
		"float d=scene_depth.Load(int3(p,0));gun=d<c10.w?1.0:0.0;\n"
		"#endif\n"
		"float q=dot(c3,float4(uv.x*2.0-1.0,1.0-uv.y*2.0,d,1.0));\n"
		"float z=d>=1.0||q<1e-7?1e7:1.0/q;\n"
		"return float4(z>=c11.y?1.0:saturate(c11.y*(z-c11.x)/(z*(c11.y-c11.x))),gun,0.0,1.0);}\n";
	const std::string k_depth[ 2 ] = { k_depth_body, std::string( "#define MS 1\n" ) + k_depth_body };

	/* s0 = effect, s1 = picture before, s2 = depth, c0.x = gun stays as it was */
	const char k_finish[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{float4 b=tex2Dpt(s1,uv);"
	                        "return float4(lerp(tex2Dpt(s0,uv).rgb,b.rgb,c0.x*tex2Dpt(s2,uv).g),b.a);}";

	/* csgo depth_view.cpp: reshade Emphasize + DisplayDepth. s0 = depth, s1 = picture */
	const char k_view[] = R"(
float lin(float2 uv){float d=tex2Dpt(s0,uv).r;return d/(1000.0-d*999.0);}
float lin_view(float2 uv){
	if(c4.z<0.5)return lin(uv);
	if(c5.x>0.5)uv.y=1.0-uv.y;
	uv/=c6.xy;
	uv.x-=c6.z*c0.z;
	uv.y+=c6.w*c0.w;
	float d=tex2Dpt(s0,uv).r*c7.x;
	if(c5.z>0.5)d=(exp(d*log(1.01))-1.0)/0.01;
	if(c5.y>0.5)d=1.0-d;
	d/=c5.w-d*(c5.w-1.0);
	return d;
}
float3 normal_at(float2 uv){
	float2 pn=uv-float2(0,c0.w);
	float2 pe=uv+float2(c0.z,0);
	float3 vc=float3(uv-0.5,1)*lin_view(uv);
	float3 vn=float3(pn-0.5,1)*lin_view(pn);
	float3 ve=float3(pe-0.5,1)*lin_view(pe);
	return normalize(cross(vc-vn,vc-ve))*0.5+0.5;
}
float4 main(float2 uv:TEXCOORD0):COLOR0{
	float4 col=tex2Dpt(s1,uv);
	if(c0.x>0.5){
		float sd=lin(uv);
		float sf=c1.x;
		float full=c1.y+c1.z;
		float dd;
		if(c1.w>0.5){
			float2 t=(uv-c2.yz)*c7.yz;
			float fd=sqrt(dot(t,t))*(c2.x/c7.y);
			dd=sqrt(max(sd*sd+sf*sf-2.0*sd*sf*cos(fd*(2.0*3.1415927/360.0)),0.0));
		}else{
			dd=abs(sd-sf);
		}
		float coc=saturate(dd>full?1.0:smoothstep(c1.y,full,dd));
		float g=(col.r+col.g+col.b)/3.0;
		float4 des=float4(g,g,g,coc);
		des=lerp(des,float4(c3.rgb,coc),c3.w);
		col=lerp(col,des,saturate(coc*c2.w));
	}
	if(c0.y>0.5){
		float3 depth=lin_view(uv).xxx;
		float3 n=normal_at(uv);
		float grid=frac(dot(uv,(c7.yz*float2(1.0/16.0,10.0/36.0))+0.25));
		float ds=0.25*(1.0/(pow(2.0,8.0)-1.0));
		float3 dsr=float3(ds,-ds,ds);
		dsr=lerp(2.0*dsr,-2.0*dsr,grid);
		depth+=dsr;
		float3 c=depth;
		if(c4.x>0.5&&c4.x<1.5)c=n;
		if(c4.x>1.5)c=lerp(n,depth,step(0.5,uv.x));
		if(c4.y>0.5){
			float3 o=col.rgb;
			c=lerp(2.0*c*o,1.0-2.0*(1.0-c)*(1.0-o),max(c.r,max(c.g,c.b))<0.5?0.0:1.0);
		}
		col.rgb=c;
	}
	return col;
}
)";

	/* csgo depth_view.cpp: OtisFX AdaptiveFog, both passes in one. s0 = depth, s1 = picture */
	const char k_fog[] = R"(
float lin(float2 uv){
	float d=tex2Dpt(s0,uv).r;
	if(d>=1.0)return 1.0;
	float z=c3.x*c3.y/(c3.y-d*(c3.y-c3.x));
	float r=saturate(28377.9*(z-7.0)/(z*28370.9));
	return r/(1000.0-r*999.0);
}
float4 main(float2 uv:TEXCOORD0):COLOR0{
	float4 col=tex2Dpt(s1,uv);
	float f=clamp(saturate(lin(uv)-c2.y)*c2.x,0.0,c1.w);
	[branch]if(f<=0.0)return col;
	[branch]if(f>=1.0)return float4(c1.rgb,col.a);
	float2 tap=uv*c0.xy*c0.z;
	float3 sum=0;
	[unroll]for(int i=0;i<5;i++){
		float bx=2.5-i;
		[unroll]for(int j=0;j<5;j++){
			float by=-2.5+j;
			float3 t=tex2Dlod(s1,float4(uv+float2(bx,by)*tap,0,0)).rgb;
			sum+=lerp(t,col.rgb,sqrt((bx*bx+by*by)/8.0));
		}
	}
	float3 bloom=saturate(lerp(col.rgb,sum*c2.z,dot(col.rgb,float3(0.299,0.587,0.114))));
	return float4(lerp(col.rgb,lerp(bloom,c1.rgb,f),f),col.a);
}
)";

	/* csgo samplers by hand: picture mirrors at the border, slit history wraps.
	   csgo warped a picture without the gun, ours has it: a tap that touches the gun ( any of its 4 texels ) reads its own pixel instead, else the gun smears into the world */
	const char k_warp_head[] = R"(
#define s_depth 0
#define s_frame 1
#define s_hist 2
static float2 own_uv;
float4 wtex(int s,float4 q){
	float2 p=q.xy;
	[branch]if(s==0)return tex2Dpt(s0,p);
	[branch]if(s==2)return tex2D(s2,frac(p));
	p=abs(p-2.0*round(p*0.5));
	[branch]if(c17.y>0.5){
		float4 e=p.xyxy+float4(-0.5,-0.5,0.5,0.5)*c0.xyxy;
		if(tex2Dpt(s0,e.xy).g+tex2Dpt(s0,e.zy).g+tex2Dpt(s0,e.xw).g+tex2Dpt(s0,e.zw).g>0.0)p=own_uv;
	}
	return tex2D(s1,p);
}
#define main warp_main
)";
	const char k_warp_tail[] = "\n#undef main\nfloat4 main(float2 uv:TEXCOORD0):COLOR0{own_uv=uv;return warp_main(uv);}\n";

	/* 43 of them: only what is picked compiles ( off thread ), picture stays plain until it is ready */
	const std::string& warp_source( const int effect, const int write, const int blend )
	{
		static std::map< int, std::string > s_sources;
		std::string& source = s_sources[ effect * 8 + write * 4 + blend ];
		if ( source.empty( ) )
			source = "#define EFFECT " + std::to_string( effect ) + "\n#define WRITE " + std::to_string( write ) + "\n#define BLEND " + std::to_string( blend ) + "\n" +
			         k_warp_head + n_depth_warp::k_body + k_warp_tail;
		return source;
	}

	int blend_group( const int mode ) { return mode <= 0 ? 0 : mode <= 10 ? 1 : mode <= 19 ? 2 : 3; }

	float ping_pong( const double t )
	{
		const double p = std::fmod( t, 2.0 );
		return static_cast< float >( p < 1.0 ? p : 2.0 - p );
	}

	bool view_on( ) { return GET_VARIABLE( g_variables.m_emphasize, bool ) || GET_VARIABLE( g_variables.m_show_depth, bool ); }

	/* max 0 or curve 0 = no fog on any pixel */
	bool fog_on( )
	{
		return GET_VARIABLE( g_variables.m_adaptive_fog, bool ) && GET_VARIABLE( g_variables.m_adaptive_fog_max, float ) > 0.f &&
		       GET_VARIABLE( g_variables.m_adaptive_fog_curve, float ) > 0.f;
	}

	bool shift_on( ) { return GET_VARIABLE( g_variables.m_channel_shift, bool ) && GET_VARIABLE( g_variables.m_channel_shift_depth, bool ); }
	bool warp_on( ) { return GET_VARIABLE( g_variables.m_depth_distort, bool ) || shift_on( ); }

	n_fx::target_t g_frame{ }, g_depth{ }, g_result{ }, g_out{ }, g_history{ };
	bool g_depth_ready   = false; /* this frame's */
	int g_history_effect = -1;
	long long g_scan_frame = 0;
	std::atomic< float > g_clock{ 0.f };

	int g_drawn[ 3 ]{ }, g_no_depth = 0, g_compiling = 0, g_failed = 0;
	double g_last_log = 0.0;

	double seconds( ) { return std::chrono::duration< double >( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( ); }

	bool build_depth( n_fx::frame_t& frame, const float ( *view_proj )[ 4 ] )
	{
		if ( g_depth_ready )
			return true;

		float matrix[ 4 ][ 4 ], rows[ 12 ][ 4 ]{ };
		if ( view_proj )
			std::memcpy( matrix, view_proj, sizeof( matrix ) );
		else if ( const auto* const live = Math::ViewMatrix( ) )
			std::memcpy( matrix, *live, sizeof( matrix ) );
		else
			return false;

		n_scene_depth::view_t depth{ };
		if ( !n_scene_depth::get( depth ) ) {
			++g_no_depth;
			return false;
		}
		ID3D11PixelShader* const shader = n_fx::pixel_shader( k_depth[ depth.m_samples > 1 ? 1 : 0 ] );
		float inverse[ 4 ][ 4 ];
		if ( !shader )
			++g_compiling;
		else if ( !n_motion_blur_math::invert4( matrix, inverse ) || !g_depth.ensure( frame.m_device, frame.m_width, frame.m_height, DXGI_FORMAT_R32G32_FLOAT ) )
			++g_failed;
		else {
			std::memcpy( rows[ 0 ], inverse, sizeof( inverse ) );
			rows[ 8 ][ 2 ] = static_cast< float >( depth.m_width ), rows[ 8 ][ 3 ] = static_cast< float >( depth.m_height );
			rows[ 10 ][ 3 ] = n_scene_depth::gun_slice( );
			rows[ 11 ][ 0 ] = k_near, rows[ 11 ][ 1 ] = k_far;
			n_fx::draw( shader, g_depth.m_rtv, g_depth.m_width, g_depth.m_height, { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, depth.m_srv },
			            rows[ 0 ], 12 );
			g_depth_ready = true;
		}
		depth.m_srv->Release( );
		return g_depth_ready;
	}

	/* shader into g_result, then finish */
	bool paint( n_fx::frame_t& frame, ID3D11PixelShader* shader, ID3D11ShaderResourceView* picture, ID3D11ShaderResourceView* history, const float* constants,
	            const UINT rows, const bool skip_gun )
	{
		ID3D11PixelShader* const finish = n_fx::pixel_shader( k_finish );
		if ( !finish ) {
			++g_compiling;
			return false;
		}
		if ( !g_result.ensure( frame.m_device, frame.m_width, frame.m_height, g_frame.m_format ) || !g_out.ensure( frame.m_device, frame.m_width, frame.m_height, g_frame.m_format ) ) {
			++g_failed;
			return false;
		}
		n_fx::draw( shader, g_result.m_rtv, frame.m_width, frame.m_height, { g_depth.m_srv, picture, history }, constants, rows );
		const float last[ 4 ] = { skip_gun ? 1.f : 0.f };
		n_fx::draw( finish, g_out.m_rtv, frame.m_width, frame.m_height, { g_result.m_srv, picture, g_depth.m_srv }, last, 1 );
		frame.m_context->CopyResource( frame.m_back, g_out.m_texture );
		return true;
	}

	bool draw_view( n_fx::frame_t& frame, ID3D11PixelShader* shader, ID3D11ShaderResourceView* picture )
	{
		const float width = static_cast< float >( frame.m_width ), height = static_cast< float >( frame.m_height );
		const bool show           = GET_VARIABLE( g_variables.m_show_depth, bool );
		const c_color blend_color = GET_VARIABLE( g_variables.m_emphasize_blend_color, c_color );
		const float scale_x = std::max( GET_VARIABLE( g_variables.m_show_depth_scale_x, float ), 0.001f ), scale_y = std::max( GET_VARIABLE( g_variables.m_show_depth_scale_y, float ), 0.001f );

		const float constants[ 8 ][ 4 ] = {
			{ GET_VARIABLE( g_variables.m_emphasize, bool ) ? 1.f : 0.f, show ? 1.f : 0.f, 1.f / width, 1.f / height },
			{ GET_VARIABLE( g_variables.m_emphasize_focus_depth, float ), GET_VARIABLE( g_variables.m_emphasize_focus_range, float ),
			  GET_VARIABLE( g_variables.m_emphasize_focus_edge, float ), GET_VARIABLE( g_variables.m_emphasize_spherical, bool ) ? 1.f : 0.f },
			{ static_cast< float >( GET_VARIABLE( g_variables.m_emphasize_sphere_fov, int ) ), GET_VARIABLE( g_variables.m_emphasize_sphere_x, float ),
			  GET_VARIABLE( g_variables.m_emphasize_sphere_y, float ), GET_VARIABLE( g_variables.m_emphasize_effect_factor, float ) },
			{ blend_color[ 0 ] / 255.f, blend_color[ 1 ] / 255.f, blend_color[ 2 ] / 255.f, GET_VARIABLE( g_variables.m_emphasize_blend_factor, float ) },
			{ static_cast< float >( GET_VARIABLE( g_variables.m_show_depth_present_type, int ) ), GET_VARIABLE( g_variables.m_show_depth_blend, bool ) ? 1.f : 0.f,
			  GET_VARIABLE( g_variables.m_show_depth_live_preview, bool ) ? 1.f : 0.f, 0.f },
			{ GET_VARIABLE( g_variables.m_show_depth_upside_down, bool ) ? 1.f : 0.f, GET_VARIABLE( g_variables.m_show_depth_reversed, bool ) ? 1.f : 0.f,
			  GET_VARIABLE( g_variables.m_show_depth_logarithmic, bool ) ? 1.f : 0.f, GET_VARIABLE( g_variables.m_show_depth_far_plane, float ) },
			{ scale_x, scale_y, static_cast< float >( GET_VARIABLE( g_variables.m_show_depth_offset_x, int ) ),
			  static_cast< float >( GET_VARIABLE( g_variables.m_show_depth_offset_y, int ) ) },
			{ GET_VARIABLE( g_variables.m_show_depth_multiplier, float ), width, height, 0.f } };
		return paint( frame, shader, picture, nullptr, constants[ 0 ], 8, !show && !GET_VARIABLE( g_variables.m_emphasize_viewmodel, bool ) );
	}

	bool draw_fog( n_fx::frame_t& frame, ID3D11PixelShader* shader, ID3D11ShaderResourceView* picture )
	{
		const c_color color = GET_VARIABLE( g_variables.m_adaptive_fog_color, c_color );
		const float power   = GET_VARIABLE( g_variables.m_adaptive_fog_bloom_power, float );

		/* Otis: blur / ( 25 - ( power - threshold * 5 ) ) * ( power + 4 ), folded to one gain */
		float divisor = 25.f - ( power - GET_VARIABLE( g_variables.m_adaptive_fog_bloom_threshold, float ) * 5.f );
		if ( std::fabs( divisor ) < 1e-4f )
			divisor = 1e-4f;

		const float constants[ 4 ][ 4 ] = {
			{ 1.f / static_cast< float >( frame.m_width ), 1.f / static_cast< float >( frame.m_height ), GET_VARIABLE( g_variables.m_adaptive_fog_bloom_width, float ), 0.f },
			{ color[ 0 ] / 255.f, color[ 1 ] / 255.f, color[ 2 ] / 255.f, GET_VARIABLE( g_variables.m_adaptive_fog_max, float ) },
			{ GET_VARIABLE( g_variables.m_adaptive_fog_curve, float ), GET_VARIABLE( g_variables.m_adaptive_fog_start, float ), ( power + 4.f ) / divisor, 0.f },
			{ k_near, k_far, 0.f, 0.f } };
		return paint( frame, shader, picture, nullptr, constants[ 0 ], 4, !GET_VARIABLE( g_variables.m_adaptive_fog_viewmodel, bool ) );
	}

	/* csgo depth_warp.cpp execute */
	bool draw_warp( n_fx::frame_t& frame, ID3D11PixelShader* shader, ID3D11PixelShader* writer, ID3D11ShaderResourceView* picture, const int effect, const int blend )
	{
		const bool distort = effect > 0, shift = shift_on( ), skip_gun = !GET_VARIABLE( g_variables.m_depth_distort_viewmodel, bool );
		const float width = static_cast< float >( frame.m_width ), height = static_cast< float >( frame.m_height );
		const double clock = g_clock.load( );

		if ( writer ) {
			const ID3D11Texture2D* const old = g_history.m_texture;
			if ( !g_history.ensure( frame.m_device, frame.m_width, frame.m_height, g_frame.m_format ) ) {
				++g_failed;
				return false;
			}
			if ( g_history_effect != effect || old != g_history.m_texture ) {
				const float black[ 4 ]{ 0.f, 0.f, 0.f, 1.f };
				frame.m_context->ClearRenderTargetView( g_history.m_rtv, black );
				g_history_effect = effect;
			}
		}

		float amount = 0.f, angle = 0.f, period = 0.f, option = 0.f;
		switch ( effect ) {
		case 1: amount = GET_VARIABLE( g_variables.m_depth_distort_magnitude, float ); break;
		case 2:
			angle  = GET_VARIABLE( g_variables.m_depth_distort_angle, float );
			option = GET_VARIABLE( g_variables.m_depth_distort_inverse, bool ) ? 1.f : 0.f;
			break;
		case 3: angle = GET_VARIABLE( g_variables.m_depth_distort_angle, float ); break;
		case 4:
		case 5:
			amount = GET_VARIABLE( g_variables.m_depth_distort_amplitude, float );
			angle  = GET_VARIABLE( g_variables.m_depth_distort_angle, float );
			period = GET_VARIABLE( g_variables.m_depth_distort_period, float );
			break;
		case 6:
			amount = GET_VARIABLE( g_variables.m_depth_distort_wave_amplitude, float );
			angle  = GET_VARIABLE( g_variables.m_depth_distort_wave_angle, float );
			period = GET_VARIABLE( g_variables.m_depth_distort_wave_period, float );
			option = static_cast< float >( GET_VARIABLE( g_variables.m_depth_distort_wave_type, int ) );
			break;
		case 9: option = static_cast< float >( std::clamp( GET_VARIABLE( g_variables.m_depth_distort_slit_direction, int ), 0, 3 ) ); break;
		default: break;
		}

		const int animate      = GET_VARIABLE( g_variables.m_depth_distort_animate, int );
		const float anim_speed = GET_VARIABLE( g_variables.m_depth_distort_anim_speed, float );
		const float position   = GET_VARIABLE( g_variables.m_depth_distort_slit_position, float );

		++g_scan_frame;
		float slit[ 4 ]{ };
		if ( effect == 9 ) {
			const int direction = static_cast< int >( option );
			const double pixel  = std::max( GET_VARIABLE( g_variables.m_depth_distort_slit_speed, float ), 0.01f ) / ( direction < 2 ? width : height );
			const double scroll = std::fmod( static_cast< double >( g_scan_frame ) * pixel, 1.0 );
			const float column  = animate ? ping_pong( clock * anim_speed ) : position;
			const bool forward  = direction == 0 || direction == 2;

			slit[ 0 ] = column;
			slit[ 1 ] = static_cast< float >( forward ? scroll : std::fabs( 1.0 - scroll ) );
			slit[ 2 ] = static_cast< float >( forward ? scroll - column : scroll - std::fmod( 1.0 - column, 1.0 ) );
			slit[ 3 ] = static_cast< float >( pixel );
		}
		const float fill = animate ? ping_pong( clock * 0.1 * anim_speed ) : position;

		const auto shift_by = [ & ]( const std::uint32_t variable, const float size ) { return shift ? GET_VARIABLE( variable, float ) / size : 0.f; };
		const bool planet    = effect == 8;
		const c_color border = GET_VARIABLE( g_variables.m_depth_distort_border_color, c_color );

		const float constants[ 18 ][ 4 ] = {
			{ 1.f / width, 1.f / height, width, height },
			{ static_cast< float >( clock * 1000.0 ), static_cast< float >( animate ), anim_speed, height / width },
			{ planet ? GET_VARIABLE( g_variables.m_depth_distort_planet_rot_x, float ) : GET_VARIABLE( g_variables.m_depth_distort_center_x, float ),
			  planet ? GET_VARIABLE( g_variables.m_depth_distort_planet_rot_y, float ) : GET_VARIABLE( g_variables.m_depth_distort_center_y, float ),
			  GET_VARIABLE( g_variables.m_depth_distort_offset_x, float ), GET_VARIABLE( g_variables.m_depth_distort_offset_y, float ) },
			{ GET_VARIABLE( g_variables.m_depth_distort_radius, float ), GET_VARIABLE( g_variables.m_depth_distort_tension, float ), amount, angle },
			{ period, GET_VARIABLE( g_variables.m_depth_distort_phase, float ), GET_VARIABLE( g_variables.m_depth_distort_inner_radius, float ),
			  GET_VARIABLE( g_variables.m_depth_distort_aspect, float ) },
			{ GET_VARIABLE( g_variables.m_depth_distort_aspect_angle, float ), GET_VARIABLE( g_variables.m_depth_distort_use_offset, bool ) ? 1.f : 0.f, option,
			  static_cast< float >( std::max( GET_VARIABLE( g_variables.m_depth_distort_splices, int ), 1 ) ) },
			{ GET_VARIABLE( g_variables.m_depth_distort_depth_distance, float ), GET_VARIABLE( g_variables.m_depth_distort_depth_range, float ),
			  1.f / std::max( GET_VARIABLE( g_variables.m_depth_distort_depth_ramp, float ), 1.f ),
			  static_cast< float >( GET_VARIABLE( g_variables.m_depth_distort_depth_mode, int ) ) },
			{ static_cast< float >( blend ), distort ? GET_VARIABLE( g_variables.m_depth_distort_opacity, float ) : 0.f,
			  GET_VARIABLE( g_variables.m_depth_distort_fade, bool ) ? 1.f : 0.f, GET_VARIABLE( g_variables.m_depth_distort_protect, bool ) ? 1.f : 0.f },
			{ k_near, k_far, 0.f, 0.f },
			{ shift_by( g_variables.m_channel_shift_red_x, width ), shift_by( g_variables.m_channel_shift_red_y, height ),
			  shift_by( g_variables.m_channel_shift_green_x, width ), shift_by( g_variables.m_channel_shift_green_y, height ) },
			{ shift_by( g_variables.m_channel_shift_blue_x, width ), shift_by( g_variables.m_channel_shift_blue_y, height ), shift ? 1.f : 0.f, 0.f },
			{ GET_VARIABLE( g_variables.m_channel_shift_depth_distance, float ), GET_VARIABLE( g_variables.m_channel_shift_depth_range, float ),
			  1.f / std::max( GET_VARIABLE( g_variables.m_channel_shift_depth_ramp, float ), 1.f ),
			  static_cast< float >( GET_VARIABLE( g_variables.m_channel_shift_depth_mode, int ) ) },
			{ GET_VARIABLE( g_variables.m_depth_distort_drunk_strength_x, float ), GET_VARIABLE( g_variables.m_depth_distort_drunk_strength_y, float ),
			  GET_VARIABLE( g_variables.m_depth_distort_drunk_speed, float ), 0.f },
			{ GET_VARIABLE( g_variables.m_depth_distort_drunk_angle, float ), GET_VARIABLE( g_variables.m_depth_distort_drunk_angle_speed, float ),
			  GET_VARIABLE( g_variables.m_depth_distort_planet_scale, float ), GET_VARIABLE( g_variables.m_depth_distort_planet_rot_z, float ) },
			{ GET_VARIABLE( g_variables.m_depth_distort_planet_offset_x, float ), GET_VARIABLE( g_variables.m_depth_distort_planet_offset_y, float ),
			  std::clamp( GET_VARIABLE( g_variables.m_depth_distort_planet_seam, float ), 0.5f, 1.f ), 0.f },
			{ slit[ 0 ], slit[ 1 ], slit[ 2 ], slit[ 3 ] },
			{ border[ 0 ] / 255.f, border[ 1 ] / 255.f, border[ 2 ] / 255.f, border[ 3 ] / 255.f },
			{ fill, skip_gun ? 1.f : 0.f, 0.f, 0.f } };

		if ( writer )
			n_fx::draw( writer, g_history.m_rtv, g_history.m_width, g_history.m_height, { g_depth.m_srv, picture }, constants[ 0 ], 18 );
		return paint( frame, shader, picture, writer ? g_history.m_srv : nullptr, constants[ 0 ], 18, skip_gun );
	}
}

void n_depth_fx::preload( )
{
	for ( const std::string& shader : { k_depth[ 0 ], std::string( k_finish ), std::string( k_view ), std::string( k_fog ) } )
		n_fx::prefetch( shader );
}

bool n_depth_fx::wanted( ) { return view_on( ) || fog_on( ) || warp_on( ); }

/* game thread */
void n_depth_fx::on_override_view( )
{
	if ( const CGlobalVars* const globals = Interfaces::GlobalVars( ) )
		g_clock = globals->CurTime;
}

/* render thread at the hud point, lock held */
bool n_depth_fx::run( n_fx::frame_t& frame, const float ( *view_proj )[ 4 ], const e_pass pass )
{
	if ( pass == e_pass::view )
		g_depth_ready = false;

	bool drawn = false;
	if ( pass == e_pass::view ? view_on( ) : pass == e_pass::fog ? fog_on( ) : warp_on( ) ) {
		const int effect = GET_VARIABLE( g_variables.m_depth_distort, bool ) ? std::clamp( GET_VARIABLE( g_variables.m_depth_distort_effect, int ), 0, 9 ) + 1 : 0;
		const int blend  = std::clamp( GET_VARIABLE( g_variables.m_depth_distort_blend, int ), 0, 30 );
		const bool scan  = pass == e_pass::warp && effect >= 9;

		ID3D11PixelShader* const shader = n_fx::pixel_shader( pass == e_pass::view  ? k_view
		                                                      : pass == e_pass::fog ? k_fog
		                                                                            : warp_source( effect, 0, effect ? blend_group( blend ) : 0 ) );
		ID3D11PixelShader* const writer = scan ? n_fx::pixel_shader( warp_source( effect, 1, 0 ) ) : nullptr;
		if ( !shader || ( scan && !writer ) )
			++g_compiling;
		else if ( build_depth( frame, view_proj ) ) {
			if ( ID3D11ShaderResourceView* const picture = n_fx::grab( frame.m_context, frame.m_back, g_frame ) )
				drawn = pass == e_pass::view ? draw_view( frame, shader, picture ) : pass == e_pass::fog ? draw_fog( frame, shader, picture ) : draw_warp( frame, shader, writer, picture, effect, blend );
			else
				++g_failed;
		}
	}
	g_drawn[ static_cast< int >( pass ) ] += drawn;

	if ( const double now = seconds( ); pass == e_pass::warp && wanted( ) && now - g_last_log >= 5.0 ) {
		g_last_log = now;
		MESSAGE_INFO( "[f_screen] depth fx: drawn view %d fog %d distort %d, no depth %d, shaders not ready %d, failed %d | %ux%u gun slice %.4f", g_drawn[ 0 ], g_drawn[ 1 ],
		              g_drawn[ 2 ], g_no_depth, g_compiling, g_failed, frame.m_width, frame.m_height, n_scene_depth::gun_slice( ) );
		std::fill( std::begin( g_drawn ), std::end( g_drawn ), 0 );
		g_no_depth = g_compiling = g_failed = 0;
	}
	return drawn;
}

void n_depth_fx::release( )
{
	for ( n_fx::target_t* const target : { &g_frame, &g_depth, &g_result, &g_out, &g_history } )
		target->release( );
	g_history_effect = -1;
}
