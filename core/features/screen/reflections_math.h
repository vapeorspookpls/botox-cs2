#pragma once
#include "motion_blur_math.h"

/* botox csgo reflections ( qUINT ssr look ) on cs2 scene depth, no game / d3d deps: reflections.cpp and checks/motion_blur_test.cpp share it.
   passes: normals ( xyz, view z; w -1 = none ) -> smooth x, y -> trace ( rgb * a, a ) -> blur y, x -> composite.
   rays walk evenly over the screen ( 1 / w is linear there ); scene view z = 1 / homogeneous w of the rebuilt point.
   off screen: fades over the last 1/6 to the border into the average color of the visible sky ( own 1x1 pass, upward rays only ). edge pixels as
   stand-in smeared over floors
   c0..c3 inverse view proj, c4..c7 view proj, c8 = { target w, h, depth w, h }, c9 = { intensity, angle falloff, gun range, max distance },
   c10 eye, c11 = { steps ( multiple of 4 ), sniper lens on, blur px, only reflections }, c12.xy = pass axis, uv per px, c24 + c25 sniper lens
   ( n_vp_sky_shader::k_scope ).
   the game draws its crosshair and sniper lens into the 3d picture. behind = the picture without them, what rays read:
   rgb, a: 0 = nothing drawn here, 1 = crosshair on top, 0.5 = whole picture changed since. lens on: 1 = known, 0 = not visible through the lens */
namespace n_reflections_math
{
#define SSR_COMMON \
	MB_DEPTH_COMMON \
		"float view_z(float2 uv){float h=dot(c3,float4(uv.x*2.0-1.0,1.0-uv.y*2.0,depth_at(uv),1.0));return h>1e-7?1.0/h:1e7;}\n" \
		"float3 pos_at(float2 uv){float4 w=world_at(uv);return w.w<1e-9?float3(1e9,1e9,1e9):w.xyz/w.w;}\n" \
		"float4 to_clip(float4 p){return float4(dot(c4,p),dot(c5,p),dot(c6,p),dot(c7,p));}\n" \
		"float2 to_uv(float4 q){return float2(q.x/q.w*0.5+0.5,0.5-q.y/q.w*0.5);}\n"

	inline constexpr char k_normals_shader[] = SSR_COMMON
		"float4 main(float2 uv:TEXCOORD0):COLOR0{\n"
		"float4 w=world_at(uv);\n"
		"float z=view_z(uv);\n"
		"if(z>=c9.w||gun_at(w))return float4(0.0,0.0,1.0,-1.0);\n"
		"float3 p=w.xyz/w.w;\n"
		"float2 px=1.0/min(c8.xy,c8.zw);\n"
		"float3 r=pos_at(uv+float2(px.x,0.0))-p,l=p-pos_at(uv-float2(px.x,0.0));\n"
		"float3 u=pos_at(uv+float2(0.0,px.y))-p,d=p-pos_at(uv-float2(0.0,px.y));\n"
		"float3 n=cross(dot(r,r)<dot(l,l)?r:l,dot(u,u)<dot(d,d)?u:d);\n"
		"n*=rsqrt(max(dot(n,n),1e-30));\n"
		"return float4(dot(n,c10.xyz-p)<0.0?-n:n,z);}\n";

	inline constexpr char k_smooth_shader[] = 
		"float4 main(float2 uv:TEXCOORD0):COLOR0{\n"
		"float4 c=tex2Dpt(s0,uv);\n"
		"if(c.w<0.0)return c;\n"
		"float3 ns=c.xyz;\n"
		"[unroll]for(int j=1;j<=6;j++){\n"
		"float2 o=c12.xy*(j*1.2);float g=exp(-j*j*0.15);\n"
		"float4 a=tex2Dpt(s0,uv+o),b=tex2Dpt(s0,uv-o);\n"
		"ns+=a.xyz*g*saturate(1.0-abs(a.w-c.w)/(c.w*0.03))*saturate(dot(a.xyz,c.xyz)*4.0-2.8);\n"
		"ns+=b.xyz*g*saturate(1.0-abs(b.w-c.w)/(c.w*0.03))*saturate(dot(b.xyz,c.xyz)*4.0-2.8);}\n"
		"return float4(normalize(ns),c.w);}\n";

	/* s0 = frame at the hud point, s1 = copy from right before the game's crosshair. 4 corners changed too = a full screen layer, not a crosshair */
	inline constexpr char k_crosshair_shader[] =
		"float off(float2 t){float3 d=abs(tex2Dpt(s0,t).rgb-tex2Dpt(s1,t).rgb);return step(0.006,max(d.r,max(d.g,d.b)));}\n"
		"float4 main(float2 uv:TEXCOORD0):COLOR0{\n"
		"float all4=off(float2(0.1,0.1))*off(float2(0.9,0.1))*off(float2(0.1,0.9))*off(float2(0.9,0.9));\n"
		"return float4(tex2Dpt(s1,uv).rgb,off(uv)*(1.0-0.5*all4));}\n";

	/* both need n_vp_sky_shader::k_scope in front */
#define SSR_LENS_COMMON \
	"float3 to_linear(float3 c){return c<=0.04045?c/12.92:pow((abs(c)+0.055)/1.055,2.4);}\n" \
	"float3 to_srgb(float3 c){return c<=0.0031308?c*12.92:1.055*pow(abs(c),1.0/2.4)-0.055;}\n"

	/* s0 = frame. lens undone: where did the lens put this pixel, past its cross lines, light divided out. the bent rim is left out */
	inline constexpr char k_unlens_shader[] = SSR_LENS_COMMON
		"float4 main(float2 uv:TEXCOORD0):COLOR0{\n"
		"float2 size=c8.xy,r,g,b,p=uv;\n"
		"[unroll]for(int i=0;i<4;i++){scope_lens(p*size,size,r,g,b);p+=uv-g;}\n"
		"scope_lens(p*size,size,r,g,b);\n"
		"float miss=length((g-uv)*size);\n"
		"float k=scope_row.y;\n"
		"float2 c=size*0.5+0.25-4.0*k*scope_row.zw,q=p*size-c;\n"
		"float w=max(scope_row2.x*0.5,0.5)+min(k*size.y*0.1+0.25,8.0)+1.0;\n"
		"if(abs(q.x)<w)q.x=q.x<0.0?-w:w;\n"
		"if(abs(q.y)<w)q.y=q.y<0.0?-w:w;\n"
		"p=(q+c)/size;\n"
		"float light=scope_lens(q+c,size,r,g,b);\n"
		"float l=length((p-0.5)*float2(size.x/size.y,1.0)+1.2*scope_row.zw/size.y);\n"
		"bool known=miss<1.0&&light>0.1&&l<0.38-0.045*k;\n"
		"float3 s=float3(tex2D(s0,p-(r-g)).r,tex2D(s0,p).g,tex2D(s0,p-(b-g)).b);\n"
		"return known?float4(to_srgb(saturate(to_linear(s)/light)),1.0):0.0;}\n";

	/* s0 = reflections, s1 = frame: the reflections go through the lens the rest of the picture went through */
	inline constexpr char k_lens_composite_shader[] = SSR_LENS_COMMON
		"float4 main(float2 uv:TEXCOORD0,float4 pos:SV_Position):COLOR0{\n"
		"float2 ur,ug,ub;float light=scope_lens(pos.xy,c8.xy,ur,ug,ub);\n"
		"float4 r=tex2D(s0,ur),g=tex2D(s0,ug),b=tex2D(s0,ub),f=tex2Dpt(s1,uv);\n"
		"float3 a=float3(r.a,g.a,b.a);\n"
		"float3 seen=to_srgb(to_linear(float3(r.r,g.g,b.b)/max(a,1e-4))*light)*a;\n"
		"if(c11.w>0.5)return float4(seen,f.a);\n"
		"return float4(f.rgb*(1.0-a)+seen,f.a);}\n";

	/* s0 = frame, s1 = behind, a whole row of taps at once ( one by one = 0.2 ms of waiting ). rgb = mean sky color, a = enough sky in view. sky = depth at its clear value or 3d skybox */
	inline constexpr char k_sky_shader[] = SSR_COMMON
		"float4 main(float2 uv:TEXCOORD0):COLOR0{\n"
		"float4 s=0.0;\n"
		"[loop]for(int y=0;y<18;y++){[unroll]for(int x=0;x<32;x++){\n"
		"float2 t=(float2(x,y)+0.5)/float2(32.0,18.0);float d=depth_at(t);\n"
		"float4 h=tex2Dlod(s1,float4(t,0,0));bool lens=c11.y>0.5;\n"
		"if((d<=0.0||d>=1.0||view_z(t)>1e6)&&(!lens||h.a>0.99))s+=float4(lens||h.a>0.0?h.rgb:tex2Dlod(s0,float4(t,0,0)).rgb,1.0);}}\n"
		"return float4(s.rgb/max(s.a,1.0),saturate(s.a/40.0));}\n";

	/* speed, same picture ( lab\reflect\run.bat compares ):
	   - 1 / scene z = c3.z * depth + a part linear along the ray, so "scene in front of the ray" is just Q(s) > LIM(s)
	   - 4 steps read at once; 7 halvings = 3 x ( 3 reads at once, 2 halvings ) + 1
	   - was + still far behind the scene = nothing entered in between, no refine */
	inline constexpr char k_trace_shader[] = SSR_COMMON
		"#ifdef MS\n"
		"#define PX(x,y) scene_depth.Load(int2(x,y),0)\n"
		"#else\n"
		"#define PX(x,y) scene_depth.Load(int3(x,y,0))\n"
		"#endif\n"
		"#define Q(s) (c3.z*PX(min(p0.x+p1.x*(s),c8.z-1.0),min(p0.y+p1.y*(s),c8.w-1.0)))\n"
		"#define LIM(s) (t0+t1*(s))\n"
		"float4 main(float2 uv:TEXCOORD0):COLOR0{\n"
		"float4 nd=tex2Dpt(s0,uv);\n"
		"if(nd.w<0.0)return 0.0;\n"
		"float3 p=pos_at(uv),e=normalize(p-c10.xyz),n=nd.xyz;\n"
		"float z=view_z(uv);\n"
		"float3 d=reflect(e,n);\n"
		"float4 a4=to_clip(float4(p+n*z*0.002,1.0)),d4=to_clip(float4(d,0.0));\n"
		"float reach=20000.0;bool back=a4.w+d4.w*reach<1.0;\n"
		"if(back)reach=max(a4.w-1.0,0.0)/max(-d4.w,1e-6);\n"
		"float4 b4=a4+d4*reach;\n"
		"float2 ua=to_uv(a4),du=to_uv(b4)-ua;\n"
		"float ia=1.0/a4.w,di=1.0/b4.w-ia;\n"
		"float2 room=(step(0.0,du)-ua)/(abs(du)<1e-6?float2(1e-6,1e-6):du);\n"
		"float stop=min(1.0,min(du.x==0.0?1.0:abs(room.x),du.y==0.0?1.0:abs(room.y)));\n"
		"float facing=saturate((dot(e,d)+0.6)*1.25);\n"
		"if(facing<=0.0)return 0.0;\n"
		"float2 n0=float2(ua.x*2.0-1.0,1.0-ua.y*2.0),n1=float2(du.x,-du.y)*2.0,p0=ua*c8.zw,p1=du*c8.zw;\n"
		"float t0=ia-dot(c3.xyw,float3(n0,1.0)),t1=di-dot(c3.xy,n1);\n"
		"float s0n=0.0;float2 at=uv;float cover=0.0;bool hidden=false,was=false;\n"
		"[loop]for(float i=1.0;i<=c11.x;i+=4.0){\n"
		"float4 f=(i+float4(0.0,1.0,2.0,3.0))/c11.x;float4 sn=stop*f*(f*0.5+0.5),from=float4(s0n,sn.xyz);\n"
		"float4 q=float4(Q(sn.x),Q(sn.y),Q(sn.z),Q(sn.w)),iw=ia+di*sn,w=1.0/iw;\n"
		"bool4 under=q>LIM(sn);\n"
		"bool4 deep=under&&w-1.0/max(q-LIM(sn)+iw,1e-7)>2.0*(w*0.02+abs(w-1.0/(ia+di*from)));\n"
		"bool4 look=under&&!(deep&&bool4(was,deep.xyz));\n"
		"hidden=under.w;was=deep.w;s0n=sn.w;\n"
		"[branch]if(any(look)){[loop]for(int j=0;j<4;j++){\n"
		"float lo=from[j],hi=sn[j];float4 g=float4(n0+n1*hi,q[j]/c3.z,1.0);\n"
		"[branch]if(look[j]&&!gun_at(float4(dot(c0,g),dot(c1,g),dot(c2,g),dot(c3,g)))){\n"
		"[unroll]for(int k=0;k<3;k++){\n"
		"float3 m=lo+(hi-lo)*float3(0.25,0.5,0.75);bool3 u=float3(Q(m.x),Q(m.y),Q(m.z))>LIM(m);\n"
		"if(u.y){if(u.x)hi=m.x;else{lo=m.x;hi=m.y;}}\n"
		"else{if(u.z){lo=m.y;hi=m.z;}else lo=m.z;}}\n"
		"float mid=(lo+hi)*0.5;if(Q(mid)>LIM(mid))hi=mid;else lo=mid;\n"
		"float wh=1.0/(ia+di*hi);\n"
		"if(wh-view_z(ua+du*hi)<wh*0.02+abs(wh-1.0/(ia+di*lo))){at=ua+du*hi;cover=1.0;hidden=false;break;}}}\n"
		"if(cover>0.0)break;}}\n"
		"if(cover<=0.0&&!hidden&&!back){at=ua+du*stop;cover=1.0;}\n"
		"float4 h=tex2Dlod(s3,float4(at,0,0));bool lens=c11.y>0.5;if(lens&&h.a<0.99)cover=0.0;\n"
		"float2 b=saturate(min(at,1.0-at)*6.0);\n"
		"cover*=b.x*b.x*(3.0-2.0*b.x)*b.y*b.y*(3.0-2.0*b.y);\n"
		"float4 sky=tex2Dpt(s2,float2(0.5,0.5));\n"
		"float up=sky.a*saturate(d.z*4.0)*(hidden?0.0:1.0)*(1.0-cover);\n"
		"float3 seen=lens||h.a>0.0?h.rgb:tex2Dlod(s1,float4(at,0,0)).rgb;\n"
		"float3 col=(seen*cover+sky.rgb*up)/max(cover+up,1e-4);cover+=up;\n"
		"float nv=saturate(1.0+dot(e,n));\n"
		"float fres=0.04+0.96*pow(nv,5.0);\n"
		"float a=saturate(c9.x*lerp(1.0,fres,c9.y))*cover*facing*saturate(2.0-2.0*z/c9.w);\n"
		"return float4(col*a,a);}\n";

	inline constexpr char k_blur_shader[] = 
		"float4 main(float2 uv:TEXCOORD0):COLOR0{\n"
		"float4 cm=tex2Dpt(s1,uv),ck=tex2Dpt(s0,uv);\n"
		"if(cm.w<0.0||c11.z<=0.0)return ck;\n"
		"float4 s=ck;float sw=1.0;float kk=-2.0/(c11.z*c11.z+1e-3);int ext=(int)ceil(c11.z);\n"
		"[loop]for(int j=1;j<=ext;j++){\n"
		"float g=exp(j*j*kk);\n"
		"[unroll]for(int k=-1;k<=1;k+=2){\n"
		"float2 t=uv+c12.xy*(2.0*j*k);\n"
		"float4 m=tex2Dpt(s1,t);\n"
		"float w=m.w<0.0?0.0:g*saturate(1.0-abs(m.w-cm.w)/cm.w*20.0)*saturate((dot(m.xyz,cm.xyz)-0.866)*7.4);\n"
		"s+=tex2Dlod(s0,float4(t,0,0))*w;sw+=w;}}\n"
		"return s/sw;}\n";

	/* s2 = behind: the crosshair stays on top */
	inline constexpr char k_composite_shader[] = 
		"float4 main(float2 uv:TEXCOORD0):COLOR0{\n"
		"float4 r=tex2Dpt(s0,uv),f=tex2Dpt(s1,uv);\n"
		"if(c11.w>0.5)return float4(r.rgb,f.a);\n"
		"if(tex2Dpt(s2,uv).a>0.9)return f;\n"
		"return float4(f.rgb*(1.0-r.a)+r.rgb,f.a);}\n";

	struct settings_t {
		float m_intensity = 0.5f;
		float m_falloff   = 0.3f;
		float m_distance  = 4000.f;
		float m_blur      = 0.5f;
		float m_gun_range = 54.f; /* 0 = viewmodel reflects too */
		int m_quality     = 1;
		bool m_debug      = false;
	};

	inline constexpr int k_rows      = 26;
	inline constexpr int k_row_scope = 24; /* 2 rows, n_vp_sky::scope_rows */

	/* false = singular matrix */
	inline bool constants( const float view_proj[ 4 ][ 4 ], const float width, const float height, const float depth_width, const float depth_height,
	                       const settings_t& set, float block[ k_rows ][ 4 ] )
	{
		std::memset( block, 0, sizeof( float ) * 4 * k_rows );
		float inverse[ 4 ][ 4 ];
		if ( !n_motion_blur_math::invert4( view_proj, inverse ) || !n_motion_blur_math::eye_from_view_proj( view_proj, block[ 10 ] ) )
			return false;
		std::memcpy( block[ 0 ], inverse, sizeof( inverse ) );
		std::memcpy( block[ 4 ], view_proj, sizeof( float ) * 16 );
		block[ 8 ][ 0 ] = width, block[ 8 ][ 1 ] = height, block[ 8 ][ 2 ] = depth_width, block[ 8 ][ 3 ] = depth_height;
		block[ 9 ][ 0 ] = std::clamp( set.m_intensity, 0.f, 1.f );
		block[ 9 ][ 1 ] = std::clamp( set.m_falloff, 0.f, 1.f );
		block[ 9 ][ 2 ] = std::max( set.m_gun_range, 0.f );
		block[ 9 ][ 3 ] = std::clamp( set.m_distance, 100.f, 20000.f );
		constexpr float k_steps[ 3 ] = { 24.f, 48.f, 96.f };
		block[ 11 ][ 0 ]             = k_steps[ std::clamp( set.m_quality, 0, 2 ) ];
		block[ 11 ][ 2 ] = std::clamp( set.m_blur, 0.f, 5.f );
		block[ 11 ][ 3 ] = set.m_debug ? 1.f : 0.f;
		return true;
	}

	inline void axis( float block[ k_rows ][ 4 ], const bool horizontal )
	{
		block[ 12 ][ 0 ] = horizontal ? 1.f / block[ 8 ][ 0 ] : 0.f;
		block[ 12 ][ 1 ] = horizontal ? 0.f : 1.f / block[ 8 ][ 1 ];
	}
}
