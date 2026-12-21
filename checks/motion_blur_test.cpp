// built + run by motion_blur_test.bat: production shaders + math on a WARP device
#define NOMINMAX
#include "../core/features/screen/motion_blur_math.h"
#include "../core/features/screen/reflections_math.h"
#include "../core/features/screen/ambient_occlusion_math.h"
#include "../core/features/world/vp_sky_shader.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>
#include "prelude.h" // k_prelude, k_vertex cut out of fx.cpp by the bat

using Microsoft::WRL::ComPtr;
using namespace n_motion_blur_math;

constexpr int W = 640, H = 360;
struct px { float r, g, b, a; };
using image = std::vector< px >;

void check( bool ok, const char* what )
{
	std::printf( "%s %s\n", ok ? "ok  " : "FAIL", what );
	if ( !ok )
		std::exit( 1 );
}

struct gpu_t {
	ComPtr< ID3D11Device > dev;
	ComPtr< ID3D11DeviceContext > ctx;
	ComPtr< ID3D11VertexShader > vs;
	ComPtr< ID3D11SamplerState > smp[ 2 ];

	ComPtr< ID3DBlob > compile( const std::string& src, const char* profile )
	{
		ComPtr< ID3DBlob > code, err;
		if ( FAILED( D3DCompile( src.data( ), src.size( ), nullptr, nullptr, nullptr, "main", profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err ) ) ) {
			std::printf( "%s\n", err ? static_cast< char* >( err->GetBufferPointer( ) ) : "?" );
			std::exit( 1 );
		}
		return code;
	}

	gpu_t( )
	{
		check( SUCCEEDED( D3D11CreateDevice( nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx ) ), "warp device" );
		const auto code = compile( k_vertex, "vs_5_0" );
		dev->CreateVertexShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, &vs );
		D3D11_SAMPLER_DESC d{ };
		d.AddressU = d.AddressV = d.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		d.MaxLOD   = D3D11_FLOAT32_MAX;
		d.Filter   = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		dev->CreateSamplerState( &d, &smp[ 0 ] );
		d.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
		dev->CreateSamplerState( &d, &smp[ 1 ] );
	}

	image run( const char* body, const image& in, const float* rows, int count, const image* second = nullptr, const std::vector< float >* depth = nullptr, const image* third = nullptr,
	           const image* fourth = nullptr )
	{
		const auto code = compile( std::string( k_prelude ) + body, "ps_5_0" );
		ComPtr< ID3D11PixelShader > ps;
		dev->CreatePixelShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, &ps );

		float block[ 96 ][ 4 ]{ };
		if ( rows )
			std::memcpy( block, rows, sizeof( float ) * 4 * count );
		D3D11_BUFFER_DESC bd{ sizeof( block ), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER };
		D3D11_SUBRESOURCE_DATA bi{ block };
		ComPtr< ID3D11Buffer > cb;
		dev->CreateBuffer( &bd, &bi, &cb );

		D3D11_TEXTURE2D_DESC td{ W, H, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET };
		D3D11_SUBRESOURCE_DATA ti{ in.data( ), W * sizeof( px ) };
		ComPtr< ID3D11Texture2D > src, src2, src3, src4, dst, read, dep;
		ComPtr< ID3D11ShaderResourceView > srv[ 4 ], dsrv;
		ComPtr< ID3D11RenderTargetView > rtv;
		dev->CreateTexture2D( &td, &ti, &src );
		dev->CreateTexture2D( &td, nullptr, &dst );
		dev->CreateShaderResourceView( src.Get( ), nullptr, &srv[ 0 ] );
		if ( second ) {
			D3D11_SUBRESOURCE_DATA ti2{ second->data( ), W * sizeof( px ) };
			dev->CreateTexture2D( &td, &ti2, &src2 );
			dev->CreateShaderResourceView( src2.Get( ), nullptr, &srv[ 1 ] );
		}
		if ( third ) {
			D3D11_SUBRESOURCE_DATA ti3{ third->data( ), W * sizeof( px ) };
			dev->CreateTexture2D( &td, &ti3, &src3 );
			dev->CreateShaderResourceView( src3.Get( ), nullptr, &srv[ 2 ] );
		}
		if ( fourth ) {
			D3D11_SUBRESOURCE_DATA ti4{ fourth->data( ), W * sizeof( px ) };
			dev->CreateTexture2D( &td, &ti4, &src4 );
			dev->CreateShaderResourceView( src4.Get( ), nullptr, &srv[ 3 ] );
		}
		dev->CreateRenderTargetView( dst.Get( ), nullptr, &rtv );
		td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		dev->CreateTexture2D( &td, nullptr, &read );

		const D3D11_VIEWPORT vp{ 0, 0, W, H, 0, 1 };
		ctx->RSSetViewports( 1, &vp );
		ctx->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
		ctx->VSSetShader( vs.Get( ), nullptr, 0 );
		ctx->PSSetShader( ps.Get( ), nullptr, 0 );
		ctx->PSSetConstantBuffers( 0, 1, cb.GetAddressOf( ) );
		ctx->PSSetSamplers( 0, 1, smp[ 0 ].GetAddressOf( ) );
		ctx->PSSetSamplers( 1, 1, smp[ 1 ].GetAddressOf( ) );
		if ( depth ) {
			D3D11_TEXTURE2D_DESC dd = td;
			dd.Format    = DXGI_FORMAT_R32_FLOAT;
			dd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			dd.Usage     = D3D11_USAGE_DEFAULT;
			dd.CPUAccessFlags = 0;
			D3D11_SUBRESOURCE_DATA di{ depth->data( ), W * sizeof( float ) };
			check( SUCCEEDED( dev->CreateTexture2D( &dd, &di, &dep ) ), "depth texture" );
			dev->CreateShaderResourceView( dep.Get( ), nullptr, &dsrv );
		}
		ID3D11ShaderResourceView* views[ 9 ] = { srv[ 0 ].Get( ), srv[ 1 ].Get( ), srv[ 2 ].Get( ), srv[ 3 ].Get( ), nullptr, nullptr, nullptr, nullptr, dsrv.Get( ) };
		ctx->PSSetShaderResources( 0, 9, views );
		ctx->OMSetRenderTargets( 1, rtv.GetAddressOf( ), nullptr );
		ctx->Draw( 3, 0 );
		ctx->CopyResource( read.Get( ), dst.Get( ) );

		image out( W * H );
		D3D11_MAPPED_SUBRESOURCE m{ };
		check( SUCCEEDED( ctx->Map( read.Get( ), 0, D3D11_MAP_READ, 0, &m ) ), "readback" );
		for ( int y = 0; y < H; ++y )
			std::memcpy( &out[ y * W ], static_cast< char* >( m.pData ) + y * m.RowPitch, W * sizeof( px ) );
		ctx->Unmap( read.Get( ), 0 );
		return out;
	}
};

image make( const std::function< float( int, int ) >& f )
{
	image out( W * H );
	for ( int y = 0; y < H; ++y )
		for ( int x = 0; x < W; ++x ) {
			const float v    = f( x, y );
			out[ y * W + x ] = { v, v, v, 0.25f };
		}
	return out;
}

/* lit pixels on the line through the centre = smear length */
int smear( const image& img, const bool horizontal )
{
	int n = 0;
	for ( int i = 0; i < ( horizontal ? W : H ); ++i )
		n += img[ horizontal ? H / 2 * W + i : i * W + W / 2 ].r > 0.002f;
	return n;
}

float diff( const image& a, const image& b )
{
	float worst = 0.f;
	for ( size_t i = 0; i < a.size( ); ++i )
		worst = std::max( { worst, std::fabs( a[ i ].r - b[ i ].r ), std::fabs( a[ i ].a - b[ i ].a ) } );
	return worst;
}

int main( )
{
	gpu_t gpu;
	const image vline = make( []( int x, int ) { return std::abs( x - W / 2 ) <= 1 ? 1.f : 0.f; } );

	/* frame blend: blend pass -> float history, resolve pass -> screen */
	const auto frame = [ & ]( const image& now, const image& history, float weight, float gamma, image& next ) {
		float c[ k_blend_rows ][ 4 ]{ };
		blend_constants( weight, weight, gamma, weight > 0.f, c );
		next = gpu.run( k_blend_shader, now, c[ 0 ], k_blend_rows, &history );
		return gpu.run( k_resolve_shader, now, c[ 0 ], k_blend_rows, &next );
	};
	const image black = make( []( int, int ) { return 0.f; } );
	const image white = make( []( int, int ) { return 1.f; } );
	image nan_history = white;
	for ( px& p : nan_history )
		p.r = p.g = p.b = std::nanf( "" );
	image next;

	check( diff( frame( vline, nan_history, 0.f, 2.2f, next ), vline ) < 1e-4f, "blend: weight 0 = picture untouched, junk history ignored" );
	const image half = frame( black, white, 0.5f, 1.f, next );
	check( std::fabs( half[ 7 ].r - 0.5f ) < 1e-5f && half[ 7 ].a == 0.25f, "blend: weight .5 gamma 1 = average, alpha from frame now" );
	check( frame( black, white, 0.5f, 2.2f, next )[ 7 ].r > 0.7f, "blend: gamma 2.2 = brights win" );

	/* moving bar ( forward walk / bob = any change on screen ) leaves a trail behind it */
	image history = black, shown;
	const float w144 = blend_weight( 1.f / 144.f, 0.008f );
	for ( int i = 0; i < 10; ++i ) {
		const image bar = make( [ i ]( int x, int ) { return std::abs( x - ( 100 + i * 20 ) ) <= 2 ? 1.f : 0.f; } );
		shown = frame( bar, history, i ? w144 : 0.f, 1.f, next );
		history = next;
	}
	const float at_now = shown[ H / 2 * W + 280 ].r, one_back = shown[ H / 2 * W + 260 ].r, far_back = shown[ H / 2 * W + 100 ].r;
	std::printf( "     trail: now %.3f, 1 frame back %.3f, 9 frames back %.4f\n", at_now, one_back, far_back );
	check( one_back > 0.2f && one_back < at_now && far_back < one_back, "blend: moving bar trails and fades" );

	/* still picture: history settles on it exactly ( no ghost stuck in the float buffer ) */
	for ( int i = 0; i < 400; ++i ) {
		shown   = frame( black, history, blend_weight( 1.f / 300.f, 0.1f ), 1.f, next );
		history = next;
	}
	check( shown[ H / 2 * W + 280 ].r < 1.f / 512.f, "blend: old frames fade out fully" );

	/* trail length in seconds is the same at 144 and 360 fps */
	const float left144 = std::pow( blend_weight( 1.f / 144.f, 0.02f ), 144.f * 0.05f ), left360 = std::pow( blend_weight( 1.f / 360.f, 0.02f ), 360.f * 0.05f );
	std::printf( "     left after 50 ms: 144 fps %.4f, 360 fps %.4f\n", left144, left360 );
	check( std::fabs( left144 - left360 ) < 1e-4f, "blend: fps independent" );
	check( blend_weight( 0.f, 0.01f ) == 0.f && blend_weight( 0.01f, 0.f ) == 0.f && blend_weight( 1.f, 1000.f ) <= 0.98f, "blend: weight edges" );

	/* streak history: 400 fps, shutter 1 / 120 s = motion from 4 frames back ( 10 ms ), not 1 */
	{
		static vp_history_t hist{ };
		const float id[ 4 ][ 4 ]{ };
		check( hist.pick( 1.0, 1.0 / 120.0 ) == -1, "vp history: empty = none" );
		for ( int i = 0; i < 100; ++i )
			hist.push( i * 0.0025, id );
		const double now = 100 * 0.0025;
		const int p      = hist.pick( now, 1.0 / 120.0 );
		check( p >= 0 && std::fabs( ( now - hist.m_time[ p ] ) - 0.01 ) < 1e-9, "vp history: newest frame one shutter back" );
		check( std::fabs( ( now - hist.m_time[ hist.pick( now, 0.0 ) ] ) - 0.0025 ) < 1e-9, "vp history: shutter 0 = last frame" );
		check( std::fabs( ( now - hist.m_time[ hist.pick( now, 1.0 ) ] ) - 64 * 0.0025 ) < 1e-9, "vp history: too short = oldest kept" );
		hist.clear( );
		check( hist.pick( now, 0.0 ) == -1, "vp history: clear" );
	}

	/* ---- viewmodel bone tracker ---- */
	{
		{
			const float yaw90[ 4 ] = { 0.f, 0.f, 0.70710678f, 0.70710678f }, junk[ 4 ]{ };
			float axis[ 3 ][ 3 ];
			check( quat_axes( yaw90, axis ) && std::fabs( axis[ 0 ][ 1 ] - 1.f ) < 1e-6f && std::fabs( axis[ 1 ][ 0 ] + 1.f ) < 1e-6f && std::fabs( axis[ 2 ][ 2 ] - 1.f ) < 1e-6f &&
			           !quat_axes( junk, axis ),
			       "vm bones: quat yaw 90 = x axis to +y, y to -x; zero quat refused" );
		}

		float tan_x = 0.f, tan_y = 0.f;
		fov_tangents( 68.f, 16.f / 9.f, tan_x, tan_y );
		/* root local ( forward, left, up ): wpn + both hands, rest not ready */
		const float local[ 3 ][ 3 ] = { { 20.f, -5.f, -5.f }, { 22.f, 3.f, 2.f }, { 18.f, 0.f, -8.f } };
		static gun_tracker_t tracker{ };
		gun_sample_t s{ };
		s.m_model = &s;
		float bob = 0.f;       /* walk bob: the hook places the arms this far off the camera, other amount every frame */
		float post_hook = 0.f; /* game lowers the arms this much ( up axis ) after the hook, ironsight style */
		float spin = 0.f;      /* wpn bone yaw per frame, deg */
		float pose[ 6 ]{ }, last_pose[ 6 ]{ };
		/* frame f: camera turns 2 deg + walks 1 u, arms ride it, bones still sit on last frame's pose. slide = bones' own move right per frame */
		const auto step = [ & ]( const int f, const float slide, const float jump, gun_out_t& out ) {
			std::memcpy( last_pose, pose, sizeof( pose ) );
			const float now_pose[ 6 ] = { static_cast< float >( f ), 3.f, 64.f, 0.f, normalize_angle( f * 2.f ), 0.f };
			std::memcpy( pose, now_pose, sizeof( pose ) );
			std::memcpy( s.m_camera_origin, pose, 12 );
			std::memcpy( s.m_camera_angles, pose + 3, 12 );
			pose[ 1 ] += bob * std::sin( f * 0.7f );
			pose[ 2 ] += bob * std::cos( f * 0.5f );
			std::memcpy( s.m_arms_origin, pose, 12 );
			std::memcpy( s.m_arms_angles, pose + 3, 12 );
			s.m_have_built = f > 0;
			std::memcpy( s.m_built_origin, last_pose, 12 );
			std::memcpy( s.m_built_angles, last_pose + 3, 12 );
			std::memcpy( s.m_node_angles, f ? last_pose + 3 : pose + 3, 12 );
			float basis[ 3 ][ 3 ];
			view_basis( s.m_node_angles, basis );
			for ( int c = 0; c < 3; ++c )
				s.m_node_origin[ c ] = ( f ? last_pose[ c ] : pose[ c ] ) - post_hook * basis[ 1 ][ c ];
			const auto yaw_quat = []( const float deg, float q[ 4 ] ) {
				q[ 0 ] = q[ 1 ] = 0.f;
				q[ 2 ] = std::sin( deg * k_pi / 360.f );
				q[ 3 ] = std::cos( deg * k_pi / 360.f );
			};
			s.m_bones[ 0 ].m_ready = true;
			std::memcpy( s.m_bones[ 0 ].m_pos, s.m_node_origin, 12 );
			yaw_quat( s.m_node_angles[ 1 ], s.m_bones[ 0 ].m_quat );
			for ( int b = 0; b < 3; ++b ) {
				gun_bone_t& bone = s.m_bones[ b + 1 ];
				bone.m_ready     = true;
				for ( int c = 0; c < 3; ++c )
					bone.m_pos[ c ] = s.m_node_origin[ c ] + local[ b ][ 0 ] * basis[ 2 ][ c ] + ( slide * f + jump - local[ b ][ 1 ] ) * basis[ 0 ][ c ] + local[ b ][ 2 ] * basis[ 1 ][ c ];
				yaw_quat( s.m_node_angles[ 1 ] + ( b ? 0.f : spin * f ), bone.m_quat );
			}
			s.m_time = f * 0.0025;
			return tracker.update( s, 0.01, tan_x, tan_y, out );
		};
		/* where proxy i's own centre + a point 10 u along x from it came from */
		const auto back_of = []( const gun_out_t& out, const int i, const float at[ 3 ], float back[ 3 ] ) {
			for ( int r = 0; r < 3; ++r )
				back[ r ] = dot3( out.m_back[ i ][ r ], at ) + out.m_back[ i ][ r ][ 3 ];
		};
		const auto widest = [ & ]( const gun_out_t& out ) {
			float m = 0.f;
			for ( int i = 0; i < out.m_count; ++i )
				for ( const float side : { 0.f, 10.f } ) {
					const float at[ 3 ] = { out.m_center[ i ][ 0 ] + side, out.m_center[ i ][ 1 ], out.m_center[ i ][ 2 ] };
					float back[ 3 ];
					back_of( out, i, at, back );
					m = std::max( m, std::sqrt( dist2( at, back ) ) );
				}
			return m;
		};
		gun_out_t out{ };
		const int expected = 7; /* 5 spots on wpn + 2 hands */
		check( step( 0, 0.f, 0.f, out ) && out.m_count == expected && widest( out ) < 1e-4f, "vm bones: first frame = proxies of the ready bones, no motion" );
		for ( int f = 1; f < 40; ++f )
			step( f, 0.f, 0.f, out );
		std::printf( "     glued gun on a 800 deg/s turn: widest move %.6f u\n", widest( out ) );
		check( out.m_count == expected && widest( out ) < 2e-3f, "vm bones: gun glued to a turning camera = no motion ( bones a frame late )" );

		post_hook = 2.f;
		tracker.reset( );
		for ( int f = 0; f < 40; ++f )
			step( f, 0.f, 0.f, out );
		/* hand_L = proxy 5: camera space right, up, forward */
		const float want[ 3 ] = { -local[ 1 ][ 1 ], local[ 1 ][ 2 ] - post_hook, local[ 1 ][ 0 ] };
		check( dist2( out.m_center[ 5 ], want ) < 1e-5f && widest( out ) < 2e-3f, "vm bones: post-hook offset carried, gun on its drawn spot, still glued" );
		post_hook = 0.f;

		bob = 3.f;
		tracker.reset( );
		for ( int f = 0; f < 40; ++f )
			step( f, 0.f, 0.f, out );
		std::printf( "     walk bob 3 u: widest move %.6f u\n", widest( out ) );
		check( widest( out ) < 2e-3f, "vm bones: walk bob never blurs the gun" );
		for ( int f = 40; f < 80; ++f )
			step( f, 0.2f, 0.f, out );
		check( widest( out ) > 0.5f, "vm bones: gun anim still blurs while walking" );
		bob = 0.f;

		/* 10 ms shutter = 4 frames = 0.8 u to the right */
		tracker.reset( );
		for ( int f = 0; f < 40; ++f )
			step( f, 0.2f, 0.f, out );
		float worst = 0.f;
		for ( int i = 0; i < out.m_count; ++i ) {
			float back[ 3 ];
			back_of( out, i, out.m_center[ i ], back );
			const float right[ 3 ] = { out.m_center[ i ][ 0 ] - 0.8f, out.m_center[ i ][ 1 ], out.m_center[ i ][ 2 ] };
			worst                  = std::max( worst, std::sqrt( dist2( back, right ) ) );
		}
		std::printf( "     bones slide right: worst error %.6f u\n", worst );
		check( worst < 2e-3f, "vm bones: own motion over one shutter, right way" );
		check( out.m_rect[ 0 ] < out.m_rect[ 2 ] && out.m_rect[ 1 ] < out.m_rect[ 3 ], "vm bones: rect spans the proxies" );

		/* gun turns 1 deg left a frame: a point 20 u down the barrel was 4 deg to the right */
		spin = 1.f;
		tracker.reset( );
		for ( int f = 0; f < 8; ++f )
			step( f, 0.f, 0.f, out );
		{
			const float bone[ 3 ] = { 5.f, -5.f, 20.f }, a = 7.f * k_pi / 180.f, b = 3.f * k_pi / 180.f;
			const float tip[ 3 ]  = { bone[ 0 ] - 20.f * std::sin( a ), bone[ 1 ], bone[ 2 ] + 20.f * std::cos( a ) }, was[ 3 ] = { bone[ 0 ] - 20.f * std::sin( b ), bone[ 1 ], bone[ 2 ] + 20.f * std::cos( b ) };
			float back[ 3 ];
			back_of( out, 0, tip, back );
			std::printf( "     gun turns: barrel tip back at %.3f %.3f %.3f ( %.3f %.3f %.3f )\n", back[ 0 ], back[ 1 ], back[ 2 ], was[ 0 ], was[ 1 ], was[ 2 ] );
			check( dist2( back, was ) < 1e-4f, "vm bones: rotation swings the barrel" );
		}
		spin = 0.f;

		const int resets = tracker.m_resets;
		step( 8, 0.f, 30.f, out );
		check( tracker.m_resets == resets + 1 && widest( out ) < 1e-3f, "vm bones: 30 u pop = history dropped" );
		s.m_model = &tracker;
		step( 9, 0.f, 0.f, out );
		check( out.m_count == expected && widest( out ) < 1e-3f, "vm bones: model swap = no motion across it" );
		for ( int f = 10; f < 20; ++f )
			step( f, 0.f, 0.f, out );
		/* other gun in the hands, same arms: its pose ( 4 u off, under the pop limit ) comes with the next call */
		s.m_gun = 7;
		step( 20, 0.f, 0.f, out );
		float swapped = widest( out );
		for ( int f = 21; f < 30; ++f ) {
			step( f, 0.f, 4.f, out );
			swapped = std::max( swapped, widest( out ) );
		}
		std::printf( "     weapon swap: widest move %.6f u\n", swapped );
		check( swapped < 2e-3f, "vm bones: weapon swap = no streak between two guns" );
		/* one bone not ready for a frame: the rest keeps blurring */
		for ( int f = 30; f < 40; ++f )
			step( f, 0.2f, 0.f, out );
		s.m_bones[ 3 ].m_ready = false;
		s.m_time += 0.0025;
		tracker.update( s, 0.01, tan_x, tan_y, out );
		check( out.m_count == expected - 1 && widest( out ) > 0.3f, "vm bones: one bone dropping out does not stop the blur" );
		s.m_bones[ 0 ].m_ready = false;
		check( !tracker.update( s, 0.01, tan_x, tan_y, out ) && out.m_count == 0, "vm bones: no root = nothing" );
	}

	/* ---- depth streak: camera at origin looking +x. wall at x = 500 below ndc y 0.3, sky above, gun patch at 20 units ---- */
	{
		float probe[ 4 ][ 4 ] = { { 2, 0, 0, 1 }, { 0, 3, 1, 0 }, { 0, 0, 1, 4 }, { 1, 0, 0, 1 } }, inv[ 4 ][ 4 ];
		check( invert4( probe, inv ), "invert4: invertible" );
		gpu.compile( std::string( k_prelude ) + "#define MS 1\n" + k_depth_shader, "ps_5_0" );
		check( true, "depth shader msaa variant compiles" );
		float worst = 0.f;
		for ( int r = 0; r < 4; ++r )
			for ( int c = 0; c < 4; ++c ) {
				float v = 0.f;
				for ( int k = 0; k < 4; ++k )
					v += probe[ r ][ k ] * inv[ k ][ c ];
				worst = std::max( worst, std::fabs( v - ( r == c ? 1.f : 0.f ) ) );
			}
		check( worst < 1e-5f, "invert4: m x inverse = identity" );

		const float tan_x = 16.f / 9.f * 0.75f, tan_y = 0.75f; /* fov 90 */
		const float fx = 1.f / tan_x, fy = 1.f / tan_y;
		struct z_t { float a, b, sky; const char* name; };
		const z_t reversed{ 0.f, 4.f, 0.f, "reversed z" }, standard{ 100000.f / ( 100000.f - 4.f ), -4.f * 100000.f / ( 100000.f - 4.f ), 1.f, "standard z" };

		/* clip = ( fx x, fy y, a z + b, z ) in view space, d = a + b / z */
		const auto view_proj = [ & ]( const float eye[ 3 ], const float angles[ 3 ], const z_t& z, float m[ 4 ][ 4 ] ) {
			float basis[ 3 ][ 3 ];
			view_basis( angles, basis );
			const float scale[ 3 ] = { fx, fy, 1.f };
			for ( int r = 0; r < 2; ++r ) {
				for ( int c = 0; c < 3; ++c )
					m[ r ][ c ] = basis[ r ][ c ] * scale[ r ];
				m[ r ][ 3 ] = -dot3( basis[ r ], eye ) * scale[ r ];
			}
			for ( int c = 0; c < 3; ++c ) {
				m[ 2 ][ c ] = basis[ 2 ][ c ] * z.a;
				m[ 3 ][ c ] = basis[ 2 ][ c ];
			}
			m[ 2 ][ 3 ] = -dot3( basis[ 2 ], eye ) * z.a + z.b;
			m[ 3 ][ 3 ] = -dot3( basis[ 2 ], eye );
		};
		const auto is_gun = [ ]( int x, int y ) { return x > W * 6 / 10 && x < W * 9 / 10 && y > H * 7 / 10 && y < H * 95 / 100; };
		const auto is_sky = [ ]( int, int y ) { return 1.f - ( y + 0.5f ) / H * 2.f > 0.3f; };
		const auto scene_depth = [ & ]( const z_t& z ) {
			std::vector< float > d( W * H );
			for ( int y = 0; y < H; ++y )
				for ( int x = 0; x < W; ++x )
					d[ y * W + x ] = is_gun( x, y ) ? z.a + z.b / 20.f : is_sky( x, y ) ? z.sky : z.a + z.b / 500.f;
			return d;
		};
		const image stripes = make( [ & ]( int x, int y ) { return is_gun( x, y ) ? 0.5f : ( x / 4 ) % 2 ? 1.f : 0.f; } );

		const float zero[ 3 ]{ };
		const auto streak = [ & ]( const z_t& z, const float eye_last[ 3 ], const float angles_last[ 3 ], int debug ) {
			float now[ 4 ][ 4 ], last[ 4 ][ 4 ], b[ k_depth_rows ][ 4 ];
			view_proj( zero, zero, z, now );
			view_proj( eye_last, angles_last, z, last );
			depth_settings_t set{ };
			set.m_scale  = 4.f;
			set.m_max_px = 60.f;
			set.m_debug  = debug;
			check( depth_constants( now, last, W, H, W, H, set, b ), "depth constants" );
			const std::vector< float > d = scene_depth( z );
			return gpu.run( k_depth_shader, stripes, b[ 0 ], k_depth_rows, nullptr, &d );
		};
		const auto at = [ ]( const image& img, float u, float v ) { return img[ static_cast< int >( v * H ) * W + static_cast< int >( u * W ) ]; };

		const float back10[ 3 ] = { -10.f, 0.f, 0.f };
		for ( const z_t* z : { &reversed, &standard } ) {
			std::printf( "     -- %s\n", z->name );
			check( diff( streak( *z, zero, zero, 0 ), stripes ) == 0.f, "depth: camera still = picture untouched" );

			/* moved 10 forward: wall point at ndc x 0.8 was at 0.8 x 500 / 510. px = ndc delta x W / 2, x scale 4 */
			const image motion = streak( *z, back10, zero, 2 );
			const float expect = 0.8f * ( 1.f - 500.f / 510.f ) * W * 0.5f * 4.f;
			const float got    = at( motion, 0.9f, 0.8f ).r * 60.f;
			std::printf( "     forward: edge streak expect %.2f px, got %.2f, centre %.3f\n", expect, got, at( motion, 0.5f, 0.5f ).r * 60.f );
			check( std::fabs( got - expect ) < 0.5f, "depth: forward walk = radial streak, right length" );
			check( at( motion, 0.5f, 0.5f ).r * 60.f < 0.2f, "depth: forward walk = centre still" );
			std::printf( "     sky motion %.3f %.3f px\n", at( motion, 0.1f, 0.2f ).r * 60.f, at( motion, 0.1f, 0.2f ).g * 60.f );
			check( at( motion, 0.1f, 0.2f ).r * 60.f < 0.5f && at( motion, 0.1f, 0.2f ).g * 60.f < 0.5f, "depth: forward walk = sky under the blur threshold" );
			check( at( motion, 0.75f, 0.8f ).b == 1.f && at( motion, 0.75f, 0.8f ).r == 0.f, "depth: gun flagged, no motion" );

			const image walked = streak( *z, back10, zero, 0 );
			check( std::fabs( at( walked, 0.5f, 0.5f ).r - at( stripes, 0.5f, 0.5f ).r ) < 1e-4f, "depth: forward walk leaves centre sharp" );
			check( std::fabs( at( walked, 0.05f, 0.8f ).r - at( stripes, 0.05f, 0.8f ).r ) > 0.1f, "depth: forward walk smears the edge" );
			float gun_err = 0.f;
			for ( int y = 0; y < H; ++y )
				for ( int x = 0; x < W; ++x )
					if ( is_gun( x, y ) )
						gun_err = std::max( gun_err, std::fabs( walked[ y * W + x ].r - stripes[ y * W + x ].r ) );
			check( gun_err == 0.f, "depth: gun stays sharp" );

			const float turned[ 3 ] = { 0.f, -3.f, 0.f };
			const image turn = streak( *z, zero, turned, 0 );
			check( std::fabs( at( turn, 0.1f, 0.2f ).r - at( stripes, 0.1f, 0.2f ).r ) > 0.1f, "depth: turn smears the sky" );
			check( turn[ 1000 ].a == 0.25f, "depth: alpha kept" );

			const image view = streak( *z, zero, zero, 1 );
			check( at( view, 0.75f, 0.8f ).r == 1.f && at( view, 0.75f, 0.8f ).g < 0.3f, "depth view: gun red" );
			check( at( view, 0.3f, 0.8f ).r > at( view, 0.3f, 0.2f ).r, "depth view: wall brighter than sky" );

			/* viewmodel streak: off = gun sharp on a turn, on = gun gets the turn smear, not the walk */
			const float gun_u = 0.75f, gun_v = 0.8f;
			const auto gun_motion = [ & ]( const float eye_last[ 3 ], const float angles_last[ 3 ], float gun_streak ) {
				float now[ 4 ][ 4 ], last[ 4 ][ 4 ], b[ k_depth_rows ][ 4 ];
				view_proj( zero, zero, *z, now );
				view_proj( eye_last, angles_last, *z, last );
				depth_settings_t set{ };
				set.m_scale      = 4.f;
				set.m_max_px     = 60.f;
				set.m_debug      = 2;
				set.m_gun_streak = gun_streak;
				depth_constants( now, last, W, H, W, H, set, b );
				const std::vector< float > d = scene_depth( *z );
				return at( gpu.run( k_depth_shader, stripes, b[ 0 ], k_depth_rows, nullptr, &d ), gun_u, gun_v ).r * 60.f;
			};
			/* small turn: no clamp. yaw x motion depends on screen x only, so wall right above the gun = same smear */
			const float nudge[ 3 ] = { 0.f, -0.5f, 0.f };
			const float turn_off = gun_motion( zero, nudge, 0.f ), turn_on = gun_motion( zero, nudge, 1.f ), walk_on = gun_motion( back10, zero, 1.f );
			const float wall_turn = at( streak( *z, zero, nudge, 2 ), gun_u, 0.6f ).r * 60.f;
			std::printf( "     gun turn: off %.2f px, on %.2f px ( wall above %.2f ), walk on %.3f px\n", turn_off, turn_on, wall_turn, walk_on );
			check( turn_off == 0.f, "vm streak off: gun still on a turn" );
			check( turn_on > 5.f && std::fabs( turn_on - wall_turn ) < 0.05f * wall_turn, "vm streak 1: gun turn smear = world turn smear" );
			check( walk_on < 0.01f, "vm streak: walking does not smear the gun" );

			/* gun aware blend: gun pixels + their old spots take the gun weight, world the world weight */
			const std::string gun_blend = std::string( "#define GUN 1\n" ) + k_blend_shader;
			const auto blend_gun = [ & ]( float world_w, float gun_w, const image& history_in ) {
				float now[ 4 ][ 4 ], b[ k_blend_rows ][ 4 ]{ };
				view_proj( zero, zero, *z, now );
				depth_settings_t set{ };
				depth_constants( now, now, W, H, W, H, set, b );
				blend_constants( world_w, gun_w, 1.f, true, b );
				const std::vector< float > d = scene_depth( *z );
				return gpu.run( gun_blend.c_str( ), black, b[ 0 ], k_blend_rows, &history_in, &d );
			};
			image hist = white;
			for ( int y = 0; y < H; ++y )
				for ( int x = 0; x < W; ++x )
					hist[ y * W + x ].a = x < W / 10 ? 1.f : 0.f; /* left strip: gun was here last frame */
			const image vm_sharp = blend_gun( 0.5f, 0.f, hist );
			std::printf( "     gun blend ( world .5, gun 0 ): world %.3f, gun %.3f, old gun spot %.3f\n", at( vm_sharp, 0.3f, 0.8f ).r, at( vm_sharp, gun_u, gun_v ).r,
			             at( vm_sharp, 0.05f, 0.8f ).r );
			check( std::fabs( at( vm_sharp, 0.3f, 0.8f ).r - 0.5f ) < 1e-4f, "gun blend: world takes world weight" );
			check( at( vm_sharp, gun_u, gun_v ).r == 0.f && at( vm_sharp, gun_u, gun_v ).a == 1.f, "gun blend: gun 0 = sharp, flagged in history" );
			check( at( vm_sharp, 0.05f, 0.8f ).r == 0.f && at( vm_sharp, 0.05f, 0.8f ).a == 0.f, "gun blend: no gun ghost left where it was" );
			{
				int x = W * 3 / 4;
				while ( is_gun( x, H * 8 / 10 ) )
					--x; /* first world pixel left of the gun */
				const int row = H * 8 / 10 * W;
				check( vm_sharp[ row + x ].r == 0.f && std::fabs( vm_sharp[ row + x - 1 ].r - 0.5f ) < 1e-4f, "gun blend: 1 px rim beside the gun = gun, next one = world" );
			}
			const image vm_trail = blend_gun( 0.f, 0.5f, hist );
			check( at( vm_trail, 0.3f, 0.8f ).r == 0.f, "gun blend: world 0 = world sharp" );
			check( std::fabs( at( vm_trail, gun_u, gun_v ).r - 0.5f ) < 1e-4f && std::fabs( at( vm_trail, 0.05f, 0.8f ).r - 0.5f ) < 1e-4f,
			       "gun blend: gun trail on gun + its old spot" );
			gpu.compile( std::string( k_prelude ) + "#define GUN 1\n#define MS 1\n" + k_blend_shader, "ps_5_0" );
			gpu.compile( std::string( k_prelude ) + k_blend_shader, "ps_5_0" );

			/* viewmodel bones, camera still: gun = thin stripes ( 0.1 / 0.9 ), world white. gun sits at 20 in its own depth slice, a wall at 25 hugs it */
			if ( z->sky == 1.f ) {
				const image gun_lines = make( [ & ]( int x, int y ) { return is_gun( x, y ) ? ( ( x / 2 ) % 2 ? 0.9f : 0.1f ) : 1.f; } );
				const float slice = 0.1f, near_z = 1.f, far_z = 100.f;
				std::vector< float > d( W * H );
				for ( int y = 0; y < H; ++y )
					for ( int x = 0; x < W; ++x )
						d[ y * W + x ] = is_gun( x, y ) ? slice * far_z / ( far_z - near_z ) * ( 1.f - near_z / 20.f ) : 0.95f * ( z->a + z->b / 25.f );
				const auto bones_run = [ & ]( const gun_out_t* gun, const float amount, const int debug, const float slice_in ) {
					float now[ 4 ][ 4 ], b[ k_streak_rows ][ 4 ];
					view_proj( zero, zero, *z, now );
					fold_depth_range( now, 0.f, 0.95f );
					depth_settings_t set{ };
					set.m_scale     = 4.f;
					set.m_max_px    = 60.f;
					set.m_debug     = debug;
					set.m_gun_slice = slice_in;
					depth_constants( now, now, W, H, W, H, set, b );
					gun_constants( gun, amount, near_z, far_z, W, H, set.m_max_px, b );
					return gpu.run( k_depth_shader, gun_lines, b[ 0 ], k_streak_rows, nullptr, &d );
				};
				/* one proxy on the gun at 20 units, moved 12 px right over the shutter */
				const float pu = 0.75f, pv = 0.825f;
				const auto still = [ & ]( const float u, const float v, const float px_x, const float px_y, gun_out_t& gun ) {
					const int i        = gun.m_count++;
					gun.m_tan[ 0 ]     = tan_x;
					gun.m_tan[ 1 ]     = tan_y;
					const float at[ 3 ] = { ( u * 2.f - 1.f ) * tan_x * 20.f, ( 1.f - v * 2.f ) * tan_y * 20.f, 20.f };
					std::memcpy( gun.m_center[ i ], at, sizeof( at ) );
					for ( int r = 0; r < 3; ++r )
						gun.m_back[ i ][ r ][ r ] = 1.f;
					gun.m_back[ i ][ 0 ][ 3 ] = -px_x / W * 2.f * tan_x * 20.f;
					gun.m_back[ i ][ 1 ][ 3 ] = px_y / H * 2.f * tan_y * 20.f;
				};
				gun_out_t one{ };
				still( pu, pv, 12.f, 0.f, one );
				const float rect[ 4 ] = { pu - 12.f / W, pv, pu, pv };
				std::memcpy( one.m_rect, rect, sizeof( rect ) );
				check( diff( bones_run( &one, 0.f, 0, slice ), gun_lines ) == 0.f && diff( bones_run( nullptr, 1.f, 0, slice ), gun_lines ) == 0.f,
				       "vm bones: amount 0 / no proxies = picture untouched" );
				check( at( bones_run( nullptr, 1.f, 2, slice ), 0.3f, 0.8f ).b == 0.f && at( bones_run( nullptr, 1.f, 2, 0.f ), 0.3f, 0.8f ).b == 1.f,
				       "gun slice: wall 25 u away is world, by distance alone it counted as gun" );

				for ( const float known : { slice, 0.f } ) {
					const image dbg = bones_run( &one, 1.f, 2, known );
					const float red = at( dbg, 0.7f, 0.8f ).r * 60.f, green = at( dbg, 0.7f, 0.8f ).g * 60.f;
					std::printf( "     vm bones: gun motion %.2f %.2f px ( 12 0 ), slice %.1f\n", red, green, known );
					/* no slice = distance guessed from the bones */
					check( std::fabs( red - 12.f ) < ( known > 0.f ? 0.5f : 1.f ) && green < 0.1f, "vm bones: one proxy = its motion over the whole gun" );
					const px dot_now = at( dbg, pu, pv ), dot_then = at( dbg, pu - 12.f / W, pv );
					check( dot_now.r == 1.f && dot_now.b == 1.f && dot_then.r == 1.f && dot_then.g == 1.f && dot_then.b == 0.f, "vm bones: debug dots now white, back yellow" );
				}
				const image moved = bones_run( &one, 1.f, 0, slice );
				const int edge    = W * 6 / 10 - 2; /* world, 3 px left of the gun */
				const float cover = moved[ static_cast< int >( pv * H ) * W + edge ].r, far_world = at( moved, 0.3f, 0.8f ).r;
				std::printf( "     vm bones: gun centre %.3f, world beside gun %.3f, far %.3f\n", at( moved, pu, pv ).r, cover, far_world );
				check( std::fabs( at( moved, pu, pv ).r - 0.5f ) < 0.15f, "vm bones: gun streaks along its bones" );
				check( cover < 0.95f && cover > 0.6f, "vm bones: gun smears out over the world beside it" );
				check( far_world == 1.f, "vm bones: world away from the gun untouched" );

				/* running forward far out on the map, gun smear on turns on: a glued gun must not streak */
				{
					const float eye_now[ 3 ] = { 2900.f, -2300.f, 164.f }, eye_last[ 3 ] = { 2897.8f, -2301.f, 164.f }, look[ 3 ] = { 4.f, 25.f, 0.f };
					float now[ 4 ][ 4 ], last[ 4 ][ 4 ], b[ k_streak_rows ][ 4 ];
					view_proj( eye_now, look, *z, now );
					view_proj( eye_last, look, *z, last );
					fold_depth_range( now, 0.f, 0.95f );
					depth_settings_t set{ };
					set.m_scale      = 1.f;
					set.m_max_px     = 60.f;
					set.m_debug      = 2;
					set.m_gun_slice  = slice;
					set.m_gun_streak = 1.f;
					depth_constants( now, last, W, H, W, H, set, b );
					gun_constants( nullptr, 1.f, near_z, far_z, W, H, set.m_max_px, b );
					const image run = gpu.run( k_depth_shader, gun_lines, b[ 0 ], k_streak_rows, nullptr, &d );
					float worst     = 0.f;
					for ( const px& p : run )
						if ( p.b == 1.f )
							worst = std::max( { worst, p.r * 60.f, p.g * 60.f } );
					std::printf( "     gun while running: widest streak %.3f px\n", worst );
					check( worst < 0.3f, "vm streak: running forward never streaks the gun" );
				}
				/* idle drift, 0.8 px at 720p = still */
				gun_out_t drift{ };
				still( pu, pv, 0.4f, 0.f, drift );
				std::memcpy( drift.m_rect, rect, sizeof( rect ) );
				check( diff( bones_run( &drift, 8.f, 0, slice ), gun_lines ) == 0.f, "vm bones: idle drift never flickers the gun, at any amount" );

				/* two proxies: left one moves down 10 px, right one right 10 px. each spot follows its own proxy */
				gun_out_t two{ };
				still( 0.65f, 0.8f, 0.f, 10.f, two );
				still( 0.85f, 0.8f, 10.f, 0.f, two );
				const image field = bones_run( &two, 1.f, 2, slice );
				const px near_a = at( field, 0.66f, 0.83f ), near_c = at( field, 0.84f, 0.83f );
				std::printf( "     vm bones field: near left %.2f %.2f px, near right %.2f %.2f px\n", near_a.r * 60.f, near_a.g * 60.f, near_c.r * 60.f, near_c.g * 60.f );
				check( near_a.g * 60.f > 9.f && near_a.r * 60.f < 1.f && near_c.r * 60.f > 9.f && near_c.g * 60.f < 1.f, "vm bones: each spot follows its nearest proxy" );
			}

			/* ---- colored ao: floor z -64 meets wall x 300 ( up to z 150, sky above ), gun patch at 20 units ---- */
			{
				float eye[ 3 ], moved[ 4 ][ 4 ];
				const float spot[ 3 ] = { 12.f, -40.f, 70.f }, look[ 3 ] = { 20.f, 33.f, 0.f };
				view_proj( spot, look, *z, moved );
				check( eye_from_view_proj( moved, eye ) && std::fabs( eye[ 0 ] - 12.f ) + std::fabs( eye[ 1 ] + 40.f ) + std::fabs( eye[ 2 ] - 70.f ) < 1e-2f,
				       "ao: eye from view proj" );

				float vp[ 4 ][ 4 ], inv[ 4 ][ 4 ];
				view_proj( zero, zero, *z, vp );
				invert4( vp, inv );
				const auto clip = [ & ]( const float p[ 3 ], float out[ 4 ] ) {
					for ( int r = 0; r < 4; ++r )
						out[ r ] = vp[ r ][ 0 ] * p[ 0 ] + vp[ r ][ 1 ] * p[ 1 ] + vp[ r ][ 2 ] * p[ 2 ] + vp[ r ][ 3 ];
				};
				std::vector< float > d( W * H );
				for ( int y = 0; y < H; ++y )
					for ( int x = 0; x < W; ++x ) {
						if ( is_gun( x, y ) ) {
							d[ y * W + x ] = z->a + z->b / 20.f;
							continue;
						}
						const float n[ 4 ] = { ( x + 0.5f ) / W * 2.f - 1.f, 1.f - ( y + 0.5f ) / H * 2.f, z->a + z->b / 100.f, 1.f };
						float w[ 4 ]{ };
						for ( int r = 0; r < 4; ++r )
							w[ r ] = inv[ r ][ 0 ] * n[ 0 ] + inv[ r ][ 1 ] * n[ 1 ] + inv[ r ][ 2 ] * n[ 2 ] + inv[ r ][ 3 ] * n[ 3 ];
						const float dir[ 3 ] = { w[ 0 ] / w[ 3 ], w[ 1 ] / w[ 3 ], w[ 2 ] / w[ 3 ] };
						float t = 1e30f;
						if ( dir[ 2 ] < 0.f )
							t = -64.f / dir[ 2 ];
						if ( dir[ 0 ] > 0.f && 300.f / dir[ 0 ] < t && 300.f / dir[ 0 ] * dir[ 2 ] < 150.f )
							t = 300.f / dir[ 0 ];
						const float hit[ 3 ] = { dir[ 0 ] * t, dir[ 1 ] * t, dir[ 2 ] * t };
						float c[ 4 ];
						clip( hit, c );
						d[ y * W + x ] = t < 1e29f && c[ 3 ] < 90000.f ? c[ 2 ] / c[ 3 ] : z->sky;
					}
				const auto uv_of = [ & ]( const float p[ 3 ], float& u, float& v ) {
					float c[ 4 ];
					clip( p, c );
					u = c[ 0 ] / c[ 3 ] * 0.5f + 0.5f;
					v = 0.5f - c[ 1 ] / c[ 3 ] * 0.5f;
				};
				const image grey = make( []( int, int ) { return 0.5f; } );
				namespace hbao = n_ambient_occlusion_math;
				const auto ao_with = [ & ]( const hbao::settings_t& set, const hbao::scene_t& scene, const float m[ 4 ][ 4 ], const std::vector< float >& z_buffer ) {
					float b[ hbao::k_rows ][ 4 ];
					check( hbao::constants( m, W, H, W, H, W, H, set, scene, b ), "ao constants" );
					const image normals = gpu.run( n_reflections_math::k_normals_shader, grey, b[ 0 ], hbao::k_rows, nullptr, &z_buffer );
					/* targets here are all full size: every half texel comes out 2x2, pack them */
					const image wide = gpu.run( hbao::k_half_shader, grey, b[ 0 ], hbao::k_rows, nullptr, &z_buffer );
					image half       = wide;
					for ( int y = 0; y < H / 2; ++y )
						for ( int x = 0; x < W / 2; ++x )
							half[ y * W + x ] = wide[ y * 2 * W + x * 2 ];
					const image raw = gpu.run( hbao::k_occlusion_shader, normals, b[ 0 ], hbao::k_rows, &half, &z_buffer );
					image out       = gpu.run( hbao::k_composite_shader, raw, b[ 0 ], hbao::k_rows, &normals, &z_buffer );
					for ( int i = 0; i < W * H; ++i ) { /* e_blend::alpha */
						const px s = out[ i ], g = grey[ i ];
						out[ i ]   = { g.r + ( s.r - g.r ) * s.a, g.g + ( s.g - g.g ) * s.a, g.b + ( s.b - g.b ) * s.a, g.a };
					}
					return out;
				};
				const auto ao = [ & ]( bool debug, const float color[ 4 ] ) {
					hbao::settings_t set{ };
					set.m_debug = debug;
					std::memcpy( set.m_color, color, sizeof( set.m_color ) );
					return ao_with( set, { }, vp, d );
				};
				const float black4[ 4 ] = { 0.f, 0.f, 0.f, 1.f }, red4[ 4 ] = { 1.f, 0.f, 0.f, 1.f };
				const image occ = ao( true, black4 );
				const float p_corner[ 3 ] = { 300.f, 0.f, -60.f }, p_floor[ 3 ] = { 120.f, 0.f, -64.f }, p_wall[ 3 ] = { 300.f, 0.f, 60.f }, p_sky[ 3 ] = { 1000.f, 0.f, 700.f };
				float u, v;
				uv_of( p_corner, u, v );
				const float o_corner = 1.f - at( occ, u, v ).r;
				uv_of( p_floor, u, v );
				const float o_floor = 1.f - at( occ, u, v ).r;
				uv_of( p_wall, u, v );
				const float o_wall = 1.f - at( occ, u, v ).r;
				const float p_base[ 3 ] = { 296.f, 0.f, -64.f }, p_base12[ 3 ] = { 288.f, 0.f, -64.f };
				uv_of( p_base, u, v );
				const float o_base = 1.f - at( occ, u, v ).r;
				uv_of( p_base12, u, v );
				const float o_base12 = 1.f - at( occ, u, v ).r;
				std::printf( "     ao: wall 4 above floor %.3f, floor 4 before wall %.3f, 12 before %.3f, open floor %.3f, open wall %.3f\n", o_corner, o_base, o_base12, o_floor,
				             o_wall );
				check( o_base > 0.2f && o_corner > 0.03f && o_base > o_base12, "ao: floor / wall corner occluded, fades out from it" );
				check( o_floor < 0.05f && o_wall < 0.05f, "ao: open floor + wall clean" );

				const image tinted = ao( false, red4 );
				uv_of( p_base, u, v );
				check( at( tinted, u, v ).r > at( tinted, u, v ).g + 0.1f && tinted[ 1000 ].a == 0.25f, "ao: color goes into the corner, alpha kept" );
				uv_of( p_sky, u, v );
				check( at( tinted, u, v ).r == 0.5f && at( tinted, u, v ).g == 0.5f, "ao: sky untouched" );
				check( at( tinted, gun_u, gun_v ).r == 0.5f && at( tinted, gun_u, gun_v ).g == 0.5f, "ao: gun untouched" );

				{
					uv_of( p_base, u, v );
					hbao::settings_t set{ };
					set.m_debug         = true;
					const auto corner   = [ & ]( const hbao::settings_t& s, const hbao::scene_t& scene ) { return 1.f - at( ao_with( s, scene, vp, d ), u, v ).r; };
					hbao::settings_t off = set;
					off.m_intensity     = 0.f;
					check( corner( off, { } ) < 1e-4f, "ao: strength 0 = nothing" );
					off = set, off.m_fade_start = 100.f, off.m_fade_end = 200.f;
					check( corner( off, { } ) == 0.f, "ao: gone past fade to" );

					/* corner at 296: fog half way in, full opacity */
					hbao::scene_t fog{ };
					fog.m_fog_start = 196.f, fog.m_fog_end = 396.f, fog.m_fog_opacity = 1.f;
					const float fogged = corner( set, fog );
					fog.m_fog_exponent = 2.f;
					const float fogged2 = corner( set, fog );
					std::printf( "     ao fog: clear %.3f, half fog %.3f, exponent 2 %.3f\n", o_base, fogged, fogged2 );
					check( std::fabs( fogged - o_base * 0.5f ) < 0.02f && std::fabs( fogged2 - o_base * 0.75f ) < 0.02f, "ao: fades with the fog" );

					hbao::scene_t smoke{ };
					smoke.m_smoke_count = 1;
					const auto place    = [ & ]( float x, float y, float z_at, float radius ) {
						const float s[ 4 ] = { x, y, z_at, radius };
						std::memcpy( smoke.m_smoke[ 0 ], s, sizeof( s ) );
						return corner( set, smoke );
					};
					const float between = place( 160.f, 0.f, -34.f, 70.f ), beside = place( 160.f, 200.f, -34.f, 70.f ), behind = place( 500.f, 0.f, -110.f, 70.f ),
					            back = place( -160.f, 0.f, 34.f, 70.f ), inside = place( 20.f, 0.f, 0.f, 70.f );
					std::printf( "     ao smoke: between %.3f, beside %.3f, behind the wall %.3f, behind the eye %.3f, eye inside %.3f\n", between, beside, behind, back, inside );
					check( between < 0.01f && inside == 0.f, "ao: gone under a smoke + inside one" );
					check( std::fabs( beside - o_base ) < 1e-3f && std::fabs( behind - o_base ) < 1e-3f && std::fabs( back - o_base ) < 1e-3f, "ao: smoke elsewhere changes nothing" );

					/* skip viewmodel off: the gun darkens the world around it ( radius has to reach from 20 to the floor ) */
					off = set, off.m_radius = 300.f;
					const image skipped = ao_with( off, { }, vp, d );
					off.m_gun_range     = 0.f;
					check( diff( ao_with( off, { }, vp, d ), skipped ) > 0.05f, "ao: skip viewmodel off = gun takes part" );

					if ( z->sky == 1.f ) {
						std::vector< float > slice = d;
						for ( float& value : slice )
							value = value == z->sky ? 1.f : value * 0.95f;
						float folded[ 4 ][ 4 ];
						std::memcpy( folded, vp, sizeof( folded ) );
						fold_depth_range( folded, 0.f, 0.95f );
						const float got = 1.f - at( ao_with( set, { }, folded, slice ), u, v ).r;
						std::printf( "     ao: depth slice 0.95 corner %.3f ( %.3f )\n", got, o_base );
						check( std::fabs( got - o_base ) < 0.05f, "ao: depth slice undone" );
					}
				}

				/* ---- reflections, same scene: wall carries its height in red + green 1, floor + gun dark, sky blue ---- */
				{
					namespace ssr = n_reflections_math;
					image scene( W * H );
					for ( int y = 0; y < H; ++y )
						for ( int x = 0; x < W; ++x ) {
							const float n[ 4 ] = { ( x + 0.5f ) / W * 2.f - 1.f, 1.f - ( y + 0.5f ) / H * 2.f, d[ y * W + x ], 1.f };
							float w[ 4 ]{ };
							for ( int r = 0; r < 4; ++r )
								w[ r ] = inv[ r ][ 0 ] * n[ 0 ] + inv[ r ][ 1 ] * n[ 1 ] + inv[ r ][ 2 ] * n[ 2 ] + inv[ r ][ 3 ] * n[ 3 ];
							px& c = scene[ y * W + x ];
							if ( is_gun( x, y ) )
								c = { 0.f, 0.f, 0.f, 0.25f };
							else if ( d[ y * W + x ] == z->sky )
								c = { 0.f, 0.f, 1.f, 0.25f };
							else if ( w[ 2 ] / w[ 3 ] > -63.9f )
								c = { ( w[ 2 ] / w[ 3 ] + 64.f ) / 214.f, 1.f, 0.f, 0.25f };
							else
								c = { 0.f, 0.f, 0.f, 0.25f };
						}
					for ( int quality = 0; quality < 3; ++quality ) {
						ssr::settings_t set{ };
						set.m_intensity = 1.f, set.m_falloff = 0.f, set.m_quality = quality;
						float b[ ssr::k_rows ][ 4 ];
						check( ssr::constants( vp, W, H, W, H, set, b ), "reflections: constants" );
						image normals = gpu.run( ssr::k_normals_shader, scene, b[ 0 ], ssr::k_rows, nullptr, &d );
						uv_of( p_floor, u, v );
						check( at( normals, u, v ).b > 0.99f, "reflections: floor normal up" );
						ssr::axis( b, true );
						normals = gpu.run( ssr::k_smooth_shader, normals, b[ 0 ], ssr::k_rows );
						ssr::axis( b, false );
						normals = gpu.run( ssr::k_smooth_shader, normals, b[ 0 ], ssr::k_rows );
						const image sky = gpu.run( ssr::k_sky_shader, scene, b[ 0 ], ssr::k_rows, nullptr, &d );
						check( sky[ 0 ].b > 0.99f && sky[ 0 ].g < 0.01f && sky[ 0 ].a > 0.9f, "reflections: sky color = sky pixels only" );
						image r = gpu.run( ssr::k_trace_shader, normals, b[ 0 ], ssr::k_rows, &scene, &d, &sky );
						const image raw = r;
						r = gpu.run( ssr::k_blur_shader, r, b[ 0 ], ssr::k_rows, &normals );
						ssr::axis( b, true );
						r = gpu.run( ssr::k_blur_shader, r, b[ 0 ], ssr::k_rows, &normals );
						const image done = gpu.run( ssr::k_composite_shader, r, b[ 0 ], ssr::k_rows, &scene );

						/* floor at x reflects the wall at -64 + ( 300 - x ) * 64 / x */
						float worst = 0.f;
						int holes   = 0;
						for ( float x = 110.f; x <= 290.f; x += 2.f )
							for ( float y = -60.f; y <= 60.f; y += 4.f ) {
								const float p[ 3 ] = { x, y, -64.f };
								uv_of( p, u, v );
								if ( u < 0.02f || u > 0.98f || v > 0.98f || is_gun( static_cast< int >( u * W ), static_cast< int >( v * H ) ) )
									continue;
								const px c = at( raw, u, v );
								if ( c.g < 0.5f * c.a || c.a < 0.3f ) {
									++holes;
									continue;
								}
								worst = std::max( worst, std::fabs( c.r / c.a * 214.f - ( 300.f - x ) * 64.f / x ) );
							}
						std::printf( "     reflections q%d: mirrored wall height off by max %.1f units, %d holes\n", quality, worst, holes );
						check( worst < 6.f && holes == 0, "reflections: floor mirrors the right part of the wall, no holes" );

						/* no smear: next to the screen border only faded reflections or the plain sky color, never edge pixels of the wall */
						float smear_g = 0.f;
						for ( int y = H / 2; y < H; ++y )
							for ( const int x : { 1, W - 2 } )
								smear_g = std::max( smear_g, scene[ y * W + x ].g > 0.f ? 0.f : raw[ y * W + x ].g );
						std::printf( "     reflections q%d: wall color left at the border %.3f\n", quality, smear_g );
						check( smear_g < 0.35f, "reflections: border does not smear" );

						const float p_mid[ 3 ] = { 200.f, 0.f, -64.f };
						uv_of( p_mid, u, v );
						check( at( done, u, v ).g > 0.5f && at( done, u, v ).a == 0.25f, "reflections: end up on the floor, alpha kept" );
						uv_of( p_sky, u, v );
						check( at( done, u, v ).b == 1.f && at( done, u, v ).r == 0.f, "reflections: sky untouched" );
						check( at( done, gun_u, gun_v ).g == 0.f && at( done, gun_u, gun_v ).b == 0.f, "reflections: gun untouched" );

						/* the game's crosshair sits in the picture: rays must not see it, and it stays on top */
						if ( quality == 1 ) {
							image crossed = scene;
							const auto on_cross = []( const int x, const int y ) {
								const int dx = std::abs( x - W / 2 ), dy = std::abs( y - H / 2 );
								return ( dx < 2 && dy < 16 ) || ( dy < 2 && dx < 16 );
							};
							for ( int y = 0; y < H; ++y )
								for ( int x = 0; x < W; ++x )
									if ( on_cross( x, y ) )
										crossed[ y * W + x ] = { 0.f, 0.f, 4.f, 0.25f };
							const image behind  = gpu.run( ssr::k_crosshair_shader, crossed, nullptr, 0, &scene );
							const image dirty   = gpu.run( ssr::k_trace_shader, normals, b[ 0 ], ssr::k_rows, &crossed, &d, &sky );
							const image cut     = gpu.run( ssr::k_trace_shader, normals, b[ 0 ], ssr::k_rows, &crossed, &d, &sky, &behind );
							const image cut_sky = gpu.run( ssr::k_sky_shader, crossed, b[ 0 ], ssr::k_rows, &behind, &d );
							std::printf( "     reflections: crosshair seen by rays %.4f, with the copy %.6f\n", diff( dirty, raw ), diff( cut, raw ) );
							check( diff( dirty, raw ) > 0.1f, "reflections: crosshair is mirrored without the clean copy" );
							check( diff( cut, raw ) < 1e-5f && std::fabs( cut_sky[ 0 ].b - sky[ 0 ].b ) < 1e-5f, "reflections: crosshair gone from rays + sky color" );
							const image full( W * H, px{ 0.5f, 0.5f, 0.5f, 0.5f } );
							const image over = gpu.run( ssr::k_composite_shader, full, b[ 0 ], ssr::k_rows, &crossed, nullptr, &behind );
							bool on_top = true;
							for ( int y = 0; y < H; ++y )
								for ( int x = 0; x < W; ++x )
									on_top = on_top && ( over[ y * W + x ].b == 4.f ) == on_cross( x, y );
							check( on_top, "reflections: crosshair stays on top, nothing else does" );
							/* a full screen layer after the copy is not a crosshair: reflections still drawn */
							const image grey_all = make( []( int, int ) { return 0.3f; } );
							const image washed   = gpu.run( ssr::k_crosshair_shader, grey_all, nullptr, 0, &scene );
							check( washed[ H / 2 * W + W / 2 ].a == 0.5f, "reflections: full screen change is no crosshair" );
						}

						/* cs2: world drawn into 0 .. 0.95 of the buffer. folded = same picture, unfolded = bent */
						if ( z->sky == 1.f ) {
							std::vector< float > slice = d;
							for ( float& value : slice )
								value = value == z->sky ? 1.f : value * 0.95f;
							const auto mirror_error = [ & ]( const bool fold ) {
								float m[ 4 ][ 4 ], s[ ssr::k_rows ][ 4 ];
								std::memcpy( m, vp, sizeof( m ) );
								if ( fold )
									fold_depth_range( m, 0.f, 0.95f );
								ssr::constants( m, W, H, W, H, set, s );
								const image nn = gpu.run( ssr::k_normals_shader, scene, s[ 0 ], ssr::k_rows, nullptr, &slice );
								const image rr = gpu.run( ssr::k_trace_shader, nn, s[ 0 ], ssr::k_rows, &scene, &slice, &sky );
								float off = 0.f;
								for ( float x = 110.f; x <= 290.f; x += 4.f ) {
									const float p[ 3 ] = { x, 0.f, -64.f };
									uv_of( p, u, v );
									const px c = at( rr, u, v );
									off = std::max( off, c.a > 0.f ? std::fabs( c.r / c.a * 214.f - ( 300.f - x ) * 64.f / x ) : 99.f );
								}
								return off;
							};
							const float good = mirror_error( true ), bent = mirror_error( false );
							std::printf( "     reflections q%d: depth slice 0.95, off by %.1f folded, %.1f unfolded\n", quality, good, bent );
							check( good < 6.f && bent > 15.f, "reflections: depth slice undone" );
						}

						set.m_intensity = 0.f;
						ssr::constants( vp, W, H, W, H, set, b );
						const image none = gpu.run( ssr::k_composite_shader, gpu.run( ssr::k_trace_shader, normals, b[ 0 ], ssr::k_rows, &scene, &d, &sky ), b[ 0 ], ssr::k_rows, &scene );
						check( diff( none, scene ) < 1e-6f, "reflections: intensity 0 = picture untouched" );
					}
				}
			}
		}
	}
	/* sniper lens: undone for the rays, put back on top of the reflections */
	for ( const float k : { 0.f, 0.15f } ) {
		namespace ssr = n_reflections_math;
		const std::string head = n_vp_sky_shader::k_scope;
		float b[ ssr::k_rows ][ 4 ]{ };
		b[ 8 ][ 0 ] = W, b[ 8 ][ 1 ] = H;
		b[ 24 ][ 0 ] = 1.f, b[ 24 ][ 1 ] = k, b[ 24 ][ 2 ] = k * 20.f, b[ 24 ][ 3 ] = k * -10.f, b[ 25 ][ 0 ] = 2.f;
		const image world = make( []( const int x, const int y ) { return 0.5f + 0.2f * std::sin( x * 0.02f ) + 0.1f * std::cos( y * 0.03f ); } );
		const std::string lens = head + SSR_LENS_COMMON
			"float4 main(float2 uv:TEXCOORD0,float4 pos:SV_Position):COLOR0{float2 r,g,b;float l=scope_lens(pos.xy,c8.xy,r,g,b);"
			"return float4(to_srgb(to_linear(float3(tex2D(s0,r).r,tex2D(s0,g).g,tex2D(s0,b).b))*l),1);}";
		const image seen = gpu.run( lens.c_str( ), world, b[ 0 ], ssr::k_rows );
		const image back = gpu.run( ( head + ssr::k_unlens_shader ).c_str( ), seen, b[ 0 ], ssr::k_rows );
		float worst = 0.f;
		int known   = 0;
		for ( int i = 0; i < W * H; ++i )
			if ( back[ i ].a > 0.99f )
				++known, worst = std::max( { worst, std::fabs( back[ i ].r - world[ i ].r ), std::fabs( back[ i ].g - world[ i ].g ), std::fabs( back[ i ].b - world[ i ].b ) } );
		std::printf( "     lens k %.2f: off by max %.3f, known %.1f%%\n", k, worst, 100.f * known / ( W * H ) );
		/* moving = the game blurs the lines, only a still scope has them black */
		check( k > 0.f || seen[ H / 2 * W + W / 2 ].g < 0.15f, "lens: cross line is dark in the picture" );
		check( worst < 0.05f && known > W * H * 0.15f, "lens: picture behind it comes back, no lines, no black" );

		const image full( W * H, px{ 0.5f, 0.5f, 0.5f, 0.5f } );
		const image over = gpu.run( ( head + ssr::k_lens_composite_shader ).c_str( ), full, b[ 0 ], ssr::k_rows, &seen );
		float leak = 0.f;
		for ( int y = 0; y < H; ++y )
			for ( int x = 0; x < W; ++x )
				if ( std::hypot( x + 0.5f - W * 0.5f + 1.2f * b[ 24 ][ 2 ], y + 0.5f - H * 0.5f + 1.2f * b[ 24 ][ 3 ] ) > 0.43f * H )
					leak = std::max( leak, over[ y * W + x ].g );
		check( leak < 1e-4f, "lens: no reflection on the black" );
		check( over[ ( H / 2 + 40 ) * W + W / 2 + 40 ].g > seen[ ( H / 2 + 40 ) * W + W / 2 + 40 ].g + 0.05f, "lens: reflection inside it" );
	}
	gpu.compile( std::string( k_prelude ) + "#define MS 1\n" + n_ambient_occlusion_math::k_half_shader, "ps_5_0" );
	gpu.compile( std::string( k_prelude ) + "#define MS 1\n" + n_ambient_occlusion_math::k_occlusion_shader, "ps_5_0" );
	gpu.compile( std::string( k_prelude ) + "#define MS 1\n" + n_ambient_occlusion_math::k_composite_shader, "ps_5_0" );
	gpu.compile( std::string( k_prelude ) + "#define MS 1\n" + n_reflections_math::k_normals_shader, "ps_5_0" );
	gpu.compile( std::string( k_prelude ) + "#define MS 1\n" + n_reflections_math::k_trace_shader, "ps_5_0" );
	gpu.compile( std::string( k_prelude ) + "#define MS 1\n" + n_reflections_math::k_sky_shader, "ps_5_0" );
	check( true, "ao + reflections msaa variants compile" );

	const image red = gpu.run( k_tint_shader, vline, nullptr, 0 );
	check( red[ H / 2 * W + W / 2 ].r == 1.f && red[ H / 2 * W + W / 2 ].g < 0.4f, "tint" );
	std::puts( "ALL OK" );
}
