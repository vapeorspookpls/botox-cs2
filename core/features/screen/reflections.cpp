#include "fx.h"
#include "reflections_math.h"
#include "../world/vp_sky_shader.h"

#include "../../config/variables.h"
#include "../../../valve/math/math.h"

#include <chrono>
#include <cstring>

/* world reflections at the hud point, before ao + blur ( csgo order ). needs the scene depth copy */
namespace
{
	namespace math = n_reflections_math;

	n_fx::target_t g_frame{ }, g_out{ }, g_sky{ }, g_normals[ 2 ]{ }, g_reflection[ 2 ]{ };
	/* g_clean = picture before the crosshair, g_behind = the one rays read ( reflections_math.h ). both good for one hud point */
	n_fx::target_t g_clean{ }, g_behind{ };
	bool g_have_clean = false, g_have_behind = false;

	/* the ones that read depth have an msaa twin */
	const std::string k_normals[ 2 ] = { math::k_normals_shader, std::string( "#define MS 1\n" ) + math::k_normals_shader };
	const std::string k_sky[ 2 ]     = { math::k_sky_shader, std::string( "#define MS 1\n" ) + math::k_sky_shader };
	const std::string k_trace[ 2 ]   = { math::k_trace_shader, std::string( "#define MS 1\n" ) + math::k_trace_shader };

	const std::string k_unlens         = std::string( n_vp_sky_shader::k_scope ) + math::k_unlens_shader;
	const std::string k_lens_composite = std::string( n_vp_sky_shader::k_scope ) + math::k_lens_composite_shader;

	int g_crosshairs = 0, g_lenses = 0;
	int g_drawn = 0, g_no_depth = 0, g_compiling = 0, g_failed = 0;
	double g_last_log = 0.0;

	double seconds( ) { return std::chrono::duration< double >( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( ); }

	bool draw_passes( n_fx::frame_t& frame, const float matrix[ 4 ][ 4 ], const n_scene_depth::view_t& depth, const n_vp_sky::scope_t& scope )
	{
		const int ms                        = depth.m_samples > 1 ? 1 : 0;
		ID3D11PixelShader* const normals    = n_fx::pixel_shader( k_normals[ ms ] );
		ID3D11PixelShader* const smooth     = n_fx::pixel_shader( math::k_smooth_shader );
		ID3D11PixelShader* const sky        = n_fx::pixel_shader( k_sky[ ms ] );
		ID3D11PixelShader* const trace      = n_fx::pixel_shader( k_trace[ ms ] );
		ID3D11PixelShader* const blur       = n_fx::pixel_shader( math::k_blur_shader );
		ID3D11PixelShader* const composite  = n_fx::pixel_shader( scope.m_on ? k_lens_composite : math::k_composite_shader );
		ID3D11PixelShader* const unlens     = scope.m_on ? n_fx::pixel_shader( k_unlens ) : nullptr;
		if ( !normals || !smooth || !sky || !trace || !blur || !composite || ( scope.m_on && !unlens ) ) {
			++g_compiling;
			return false;
		}

		math::settings_t set{ };
		set.m_intensity = GET_VARIABLE( g_variables.m_reflections_intensity, float );
		set.m_falloff   = GET_VARIABLE( g_variables.m_reflections_falloff, float );
		set.m_distance  = GET_VARIABLE( g_variables.m_reflections_distance, float );
		set.m_blur      = GET_VARIABLE( g_variables.m_reflections_blur, float );
		set.m_quality   = GET_VARIABLE( g_variables.m_reflections_quality, int );
		set.m_debug     = GET_VARIABLE( g_variables.m_reflections_debug, bool );
		if ( GET_VARIABLE( g_variables.m_reflections_viewmodel, bool ) )
			set.m_gun_range = 0.f;

		const UINT w = frame.m_width, h = frame.m_height;
		float block[ math::k_rows ][ 4 ];
		ID3D11ShaderResourceView* const picture = n_fx::grab( frame.m_context, frame.m_back, g_frame );
		bool ok = picture && math::constants( matrix, static_cast< float >( w ), static_cast< float >( h ), static_cast< float >( depth.m_width ),
		                                      static_cast< float >( depth.m_height ), set, block ) &&
		          g_out.ensure( frame.m_device, w, h, g_frame.m_format ) && g_sky.ensure( frame.m_device, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT ) &&
		          ( !scope.m_on || g_behind.ensure( frame.m_device, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT ) );
		for ( int i = 0; i < 2; ++i )
			ok = ok && g_normals[ i ].ensure( frame.m_device, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT ) &&
			     g_reflection[ i ].ensure( frame.m_device, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT );
		if ( !ok ) {
			++g_failed;
			return false;
		}

		n_vp_sky::scope_rows( scope, &block[ math::k_row_scope ] );
		block[ 11 ][ 1 ] = scope.m_on ? 1.f : 0.f;

		const auto pass = [ & ]( ID3D11PixelShader* shader, const n_fx::target_t& target, ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b,
		                         ID3D11ShaderResourceView* c = nullptr, ID3D11ShaderResourceView* d = nullptr ) {
			n_fx::draw( shader, target.m_rtv, target.m_width, target.m_height, { a, b, c, d, nullptr, nullptr, nullptr, nullptr, depth.m_srv }, block[ 0 ], math::k_rows );
		};

		if ( scope.m_on ) {
			pass( unlens, g_behind, picture, nullptr );
			++g_lenses;
		}
		ID3D11ShaderResourceView* const behind = scope.m_on || g_have_behind ? g_behind.m_srv : nullptr;

		pass( normals, g_normals[ 0 ], nullptr, nullptr );
		if ( GET_VARIABLE( g_variables.m_reflections_smooth_normals, bool ) ) {
			math::axis( block, true );
			pass( smooth, g_normals[ 1 ], g_normals[ 0 ].m_srv, nullptr );
			math::axis( block, false );
			pass( smooth, g_normals[ 0 ], g_normals[ 1 ].m_srv, nullptr );
		}
		pass( sky, g_sky, picture, behind );
		pass( trace, g_reflection[ 0 ], g_normals[ 0 ].m_srv, picture, g_sky.m_srv, behind );
		math::axis( block, false );
		pass( blur, g_reflection[ 1 ], g_reflection[ 0 ].m_srv, g_normals[ 0 ].m_srv );
		math::axis( block, true );
		pass( blur, g_reflection[ 0 ], g_reflection[ 1 ].m_srv, g_normals[ 0 ].m_srv );
		pass( composite, g_out, g_reflection[ 0 ].m_srv, picture, behind );
		frame.m_context->CopyResource( frame.m_back, g_out.m_texture );
		return true;
	}
}

bool n_reflections::wanted( ) { return GET_VARIABLE( g_variables.m_reflections, bool ); }

void n_reflections::preload( )
{
	for ( const std::string& shader : { k_normals[ 0 ], k_sky[ 0 ], k_trace[ 0 ], std::string( math::k_smooth_shader ), std::string( math::k_blur_shader ),
	                                    std::string( math::k_composite_shader ), std::string( math::k_crosshair_shader ), k_unlens, k_lens_composite } )
		n_fx::prefetch( shader );
}

/* copies only, nothing bound: the game's state stays as it was */
void n_reflections::before_crosshair( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv )
{
	n_fx::frame_t frame{ };
	if ( !n_fx::begin_frame( frame, context, rtv ) )
		return;
	g_have_clean = n_fx::grab( context, frame.m_back, g_clean ) != nullptr;

	static bool logged = false;
	if ( !logged ) {
		logged = true;
		MESSAGE_INFO( "[f_screen] reflections: crosshair layer target %ux%u fmt %d x%u, copied %d", frame.m_width, frame.m_height, static_cast< int >( g_clean.m_format ),
		              frame.m_samples, g_have_clean );
	}
	/* read only: no write back over the msaa target */
	if ( frame.m_msaa ) {
		frame.m_msaa->Release( );
		frame.m_msaa = nullptr;
	}
	n_fx::end_frame( frame );
}

void n_reflections::find_crosshair( n_fx::frame_t& frame )
{
	const bool clean = g_have_clean && g_clean.m_width == frame.m_width && g_clean.m_height == frame.m_height;
	g_have_clean = g_have_behind = false;
	if ( !clean || !wanted( ) )
		return;
	ID3D11PixelShader* const shader         = n_fx::pixel_shader( math::k_crosshair_shader );
	ID3D11ShaderResourceView* const picture = shader ? n_fx::grab( frame.m_context, frame.m_back, g_frame ) : nullptr;
	if ( !picture || !g_behind.ensure( frame.m_device, frame.m_width, frame.m_height, DXGI_FORMAT_R16G16B16A16_FLOAT ) )
		return;
	n_fx::draw( shader, g_behind.m_rtv, frame.m_width, frame.m_height, { picture, g_clean.m_srv }, nullptr, 0 );
	g_have_behind = true;
	++g_crosshairs;
}

/* render thread at the hud point, lock held */
bool n_reflections::run( n_fx::frame_t& frame, const float ( *view_proj )[ 4 ], const n_vp_sky::scope_t& scope )
{
	float matrix[ 4 ][ 4 ];
	if ( view_proj )
		std::memcpy( matrix, view_proj, sizeof( matrix ) );
	else if ( const auto* const live = Math::ViewMatrix( ) )
		std::memcpy( matrix, *live, sizeof( matrix ) );
	else
		return false;

	bool drawn = false;
	n_scene_depth::view_t depth{ };
	if ( !n_scene_depth::get( depth ) )
		++g_no_depth;
	else {
		drawn = draw_passes( frame, matrix, depth, scope );
		depth.m_srv->Release( );
	}
	g_drawn += drawn;

	if ( const double now = seconds( ); now - g_last_log >= 5.0 ) {
		g_last_log = now;
		MESSAGE_INFO( "[f_screen] reflections: drawn %d, no depth %d, shaders not ready %d, failed %d, crosshair cut %d, scope lens %d | %ux%u", g_drawn, g_no_depth, g_compiling, g_failed,
		              g_crosshairs, g_lenses, frame.m_width, frame.m_height );
		g_crosshairs = g_lenses = 0;
		g_drawn = g_no_depth = g_compiling = g_failed = 0;
	}
	return drawn;
}

void n_reflections::release( )
{
	for ( n_fx::target_t* const target : { &g_clean, &g_behind, &g_frame, &g_out, &g_sky, &g_normals[ 0 ], &g_normals[ 1 ], &g_reflection[ 0 ], &g_reflection[ 1 ] } )
		target->release( );
	g_have_clean = g_have_behind = false;
}
