#include "../screen/fx.h"
#include "world_internal.h"
#include "vp_sky.h"
#include "vp_sky_shader.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>
#include <string>

/* amphs live sky ( sky_shader.cpp fill_live + screen path ) on n_fx at the hud point: the 3d picture is finished there and the hud is not drawn
   yet, so the amphs hud mask is not needed. sky = scene depth equal to the far clear ( 3d skybox draws in the back depth range, never equal ) */
namespace
{
	enum e_row : int {
		k_row_sky = 0,
		k_row_vp,
		k_row_ray_c,
		k_row_ray_x,
		k_row_ray_y,
		k_row_frame,
		k_row_depth,
		k_row_out,
		k_row_live,
		k_row_scope = k_row_live + 16,
		k_row_scope2,
		k_rows
	};

	enum e_live : int {
		live_base = 0, live_top, live_bottom, live_cloud, live_cloud_col, live_cloud2, live_storm, live_misc, live_orb, live_orb_col, live_orb2,
		live_aurora, live_aurora_a, live_aurora_b, live_fx, live_fx_col
	};

	/* amphs default pack ( amphs_skies.json ) resolution: star pixel size */
	constexpr float k_detail = 1024.f;
	/* no finite far plane: D24 steps under the clear value */
	constexpr float k_sky_epsilon = 1e-6f;

	const std::string k_shader =
		std::string( n_vp_sky_shader::k_head ) + n_vp_sky_shader::k_layers + n_vp_sky_shader::k_meteors + n_vp_sky_shader::k_scope + n_vp_sky_shader::k_main;
	const std::string k_shader_ms = "#define MS 1\n" + k_shader;

	/* render thread */
	n_fx::target_t g_source{ }, g_out{ };
	struct clock_state_t {
		std::chrono::steady_clock::time_point m_last{ };
		float m_real_time = 0.f;
		float m_wind[ 2 ]{ };
		float m_evolve = 0.f, m_aurora = 0.f;
		std::uint64_t m_frame = 0;
	} g_clock{ };
	int g_drawn = 0, g_no_depth = 0, g_no_matrix = 0, g_no_shader = 0;
	UINT g_depth_w = 0, g_depth_h = 0, g_depth_samples = 0;
	float g_sky_z = 1.f;
	double g_last_log = 0.0;
	bool g_logged_first = false;

	/* game thread writes, any thread reads */
	std::atomic< float > g_sun[ 3 ]{ };
	std::atomic< long long > g_sun_ms{ 0 };

	std::mutex g_scope_lock;
	n_vp_sky::scope_t g_scope{ };
	int g_scope_age = 0;

	/* game thread */
	struct light_find_t {
		C_BaseEntity* m_entity = nullptr;
		int m_index            = -1;
		float m_next_search    = 0.f;
	} g_light{ };

	long long now_ms( )
	{
		return std::chrono::duration_cast< std::chrono::milliseconds >( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
	}

	double seconds( )
	{
		return std::chrono::duration< double >( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
	}

	float clampf( const float v, const float lo, const float hi, const float def ) { return std::isfinite( v ) ? std::clamp( v, lo, hi ) : def; }

	float srgb_to_linear( const float c ) { return c <= 0.04045f ? c / 12.92f : std::pow( ( c + 0.055f ) / 1.055f, 2.4f ); }

	void color_to( float* o, const c_color& col, const float mul = 1.f )
	{
		o[ 0 ] = srgb_to_linear( col.base< color_type_r >( ) ) * mul;
		o[ 1 ] = srgb_to_linear( col.base< color_type_g >( ) ) * mul;
		o[ 2 ] = srgb_to_linear( col.base< color_type_b >( ) ) * mul;
	}

	void set3( float* o, const float a, const float b, const float c )
	{
		o[ 0 ] = a;
		o[ 1 ] = b;
		o[ 2 ] = c;
	}

	template< class T >
	T var( const std::uint32_t id )
	{
		return GET_VARIABLE( id, T );
	}

	/* amphs camera_rays: [ row0; row1; row3 ] * v = ( ndc.x, ndc.y, 1 ), inverse columns = ray_x, ray_y, ray_c */
	bool camera_rays( const float m[ 4 ][ 4 ], float block[ k_rows ][ 4 ] )
	{
		const double a[ 3 ][ 3 ]{ { m[ 0 ][ 0 ], m[ 0 ][ 1 ], m[ 0 ][ 2 ] }, { m[ 1 ][ 0 ], m[ 1 ][ 1 ], m[ 1 ][ 2 ] }, { m[ 3 ][ 0 ], m[ 3 ][ 1 ], m[ 3 ][ 2 ] } };
		const double det = a[ 0 ][ 0 ] * ( a[ 1 ][ 1 ] * a[ 2 ][ 2 ] - a[ 1 ][ 2 ] * a[ 2 ][ 1 ] ) - a[ 0 ][ 1 ] * ( a[ 1 ][ 0 ] * a[ 2 ][ 2 ] - a[ 1 ][ 2 ] * a[ 2 ][ 0 ] ) +
		                   a[ 0 ][ 2 ] * ( a[ 1 ][ 0 ] * a[ 2 ][ 1 ] - a[ 1 ][ 1 ] * a[ 2 ][ 0 ] );
		if ( !std::isfinite( det ) || std::fabs( det ) < 1e-12 )
			return false;
		double inv[ 3 ][ 3 ]{ };
		inv[ 0 ][ 0 ] = ( a[ 1 ][ 1 ] * a[ 2 ][ 2 ] - a[ 1 ][ 2 ] * a[ 2 ][ 1 ] ) / det;
		inv[ 0 ][ 1 ] = ( a[ 0 ][ 2 ] * a[ 2 ][ 1 ] - a[ 0 ][ 1 ] * a[ 2 ][ 2 ] ) / det;
		inv[ 0 ][ 2 ] = ( a[ 0 ][ 1 ] * a[ 1 ][ 2 ] - a[ 0 ][ 2 ] * a[ 1 ][ 1 ] ) / det;
		inv[ 1 ][ 0 ] = ( a[ 1 ][ 2 ] * a[ 2 ][ 0 ] - a[ 1 ][ 0 ] * a[ 2 ][ 2 ] ) / det;
		inv[ 1 ][ 1 ] = ( a[ 0 ][ 0 ] * a[ 2 ][ 2 ] - a[ 0 ][ 2 ] * a[ 2 ][ 0 ] ) / det;
		inv[ 1 ][ 2 ] = ( a[ 0 ][ 2 ] * a[ 1 ][ 0 ] - a[ 0 ][ 0 ] * a[ 1 ][ 2 ] ) / det;
		inv[ 2 ][ 0 ] = ( a[ 1 ][ 0 ] * a[ 2 ][ 1 ] - a[ 1 ][ 1 ] * a[ 2 ][ 0 ] ) / det;
		inv[ 2 ][ 1 ] = ( a[ 0 ][ 1 ] * a[ 2 ][ 0 ] - a[ 0 ][ 0 ] * a[ 2 ][ 1 ] ) / det;
		inv[ 2 ][ 2 ] = ( a[ 0 ][ 0 ] * a[ 1 ][ 1 ] - a[ 0 ][ 1 ] * a[ 1 ][ 0 ] ) / det;
		for ( int i = 0; i < 3; ++i ) {
			block[ k_row_ray_x ][ i ] = static_cast< float >( inv[ i ][ 0 ] );
			block[ k_row_ray_y ][ i ] = static_cast< float >( inv[ i ][ 1 ] );
			block[ k_row_ray_c ][ i ] = static_cast< float >( inv[ i ][ 2 ] );
		}
		return std::isfinite( block[ k_row_ray_c ][ 0 ] ) && std::isfinite( block[ k_row_ray_x ][ 0 ] ) && std::isfinite( block[ k_row_ray_y ][ 0 ] );
	}

	/* amphs sky test ( postfx_depth sky_z = far * 0.995 ) on raw depth: ndc z = a + b / w along the view, threshold = ndc at 0.995 of the far
	   plane. standard z ( clear 1 ): sky = depth >= threshold, reversed ( clear 0 ): depth <= threshold. no finite far = clear value -/+ epsilon */
	void sky_depth( const float m[ 4 ][ 4 ], float& threshold, float& sign )
	{
		threshold = 1.f - k_sky_epsilon;
		sign      = 1.f;
		double eye[ 3 ]{ };
		const double a[ 3 ][ 3 ]{ { m[ 0 ][ 0 ], m[ 0 ][ 1 ], m[ 0 ][ 2 ] }, { m[ 1 ][ 0 ], m[ 1 ][ 1 ], m[ 1 ][ 2 ] }, { m[ 3 ][ 0 ], m[ 3 ][ 1 ], m[ 3 ][ 2 ] } };
		const double rhs[ 3 ]{ -m[ 0 ][ 3 ], -m[ 1 ][ 3 ], -m[ 3 ][ 3 ] };
		const auto det3 = []( const double x[ 3 ][ 3 ] ) {
			return x[ 0 ][ 0 ] * ( x[ 1 ][ 1 ] * x[ 2 ][ 2 ] - x[ 1 ][ 2 ] * x[ 2 ][ 1 ] ) - x[ 0 ][ 1 ] * ( x[ 1 ][ 0 ] * x[ 2 ][ 2 ] - x[ 1 ][ 2 ] * x[ 2 ][ 0 ] ) +
			       x[ 0 ][ 2 ] * ( x[ 1 ][ 0 ] * x[ 2 ][ 1 ] - x[ 1 ][ 1 ] * x[ 2 ][ 0 ] );
		};
		const double det = det3( a );
		if ( !( std::fabs( det ) > 1e-12 ) )
			return;
		for ( int col = 0; col < 3; ++col ) {
			double t[ 3 ][ 3 ]{ };
			for ( int r = 0; r < 3; ++r )
				for ( int k = 0; k < 3; ++k )
					t[ r ][ k ] = k == col ? rhs[ r ] : a[ r ][ k ];
			eye[ col ] = det3( t ) / det;
		}
		const double fwd_len = std::sqrt( a[ 2 ][ 0 ] * a[ 2 ][ 0 ] + a[ 2 ][ 1 ] * a[ 2 ][ 1 ] + a[ 2 ][ 2 ] * a[ 2 ][ 2 ] );
		if ( !( fwd_len > 1e-12 ) )
			return;
		/* along the view axis: w and ndc z at a distance */
		const auto clip = [ & ]( const double dist, double& w ) {
			double p[ 3 ];
			for ( int i = 0; i < 3; ++i )
				p[ i ] = eye[ i ] + a[ 2 ][ i ] / fwd_len * dist;
			const double z = m[ 2 ][ 0 ] * p[ 0 ] + m[ 2 ][ 1 ] * p[ 1 ] + m[ 2 ][ 2 ] * p[ 2 ] + m[ 2 ][ 3 ];
			w              = m[ 3 ][ 0 ] * p[ 0 ] + m[ 3 ][ 1 ] * p[ 1 ] + m[ 3 ][ 2 ] * p[ 2 ] + m[ 3 ][ 3 ];
			return z / w;
		};
		double w1 = 0.0, w2 = 0.0;
		const double n1 = clip( 100.0, w1 ), n2 = clip( 1000.0, w2 );
		const bool reversed = n2 < n1;
		sign                = reversed ? -1.f : 1.f;
		threshold           = reversed ? k_sky_epsilon : 1.f - k_sky_epsilon;
		if ( !std::isfinite( n1 ) || !std::isfinite( n2 ) || !( w1 > 0.0 ) || !( w2 > w1 ) )
			return;
		const double b      = ( n1 - n2 ) / ( 1.0 / w1 - 1.0 / w2 );
		const double a0     = n1 - b / w1;
		const double clear  = reversed ? 0.0 : 1.0;
		const double far_w  = std::fabs( clear - a0 ) > 1e-12 ? b / ( clear - a0 ) : 0.0;
		if ( !std::isfinite( far_w ) || far_w <= w2 || far_w > 1.0e7 )
			return;
		const double at = a0 + b / ( far_w * 0.995 );
		if ( std::isfinite( at ) && ( reversed ? at > 0.0 && at < 0.5 : at < 1.0 && at > 0.5 ) )
			threshold = static_cast< float >( at );
	}

	/* amphs fill_live: layer off = its rows zero ( the shader skips on zero ) */
	void fill_live( float block[ k_rows ][ 4 ], const float dt )
	{
		float( *const k )[ 4 ] = &block[ k_row_live ];
		constexpr float deg     = std::numbers::pi_v< float > / 180.f;

		k[ live_base ][ 0 ] = 1.f;
		k[ live_base ][ 1 ] = 1.f;
		color_to( k[ live_top ], var< c_color >( g_variables.m_vp_sky_top ) );
		color_to( k[ live_bottom ], var< c_color >( g_variables.m_vp_sky_bottom ) );
		/* amphs: skybox color tints the gradient = botox skybox modulation */
		if ( var< bool >( g_variables.m_skybox_modulation ) ) {
			float tint[ 3 ];
			color_to( tint, var< c_color >( g_variables.m_skybox_modulation_color ),
			          std::clamp( var< float >( g_variables.m_skybox_modulation_brightness ) * 0.01f, 0.f, 4.f ) );
			for ( int i = 0; i < 3; ++i ) {
				k[ live_top ][ i ] *= tint[ i ];
				k[ live_bottom ][ i ] *= tint[ i ];
			}
		}

		const float drift = clampf( var< float >( g_variables.m_vp_sky_cloud_drift ), -360.f, 360.f, 45.f ) * deg;
		const float speed = clampf( var< float >( g_variables.m_vp_sky_cloud_speed ), 0.f, 10.f, 1.f );
		g_clock.m_wind[ 0 ] = std::fmod( g_clock.m_wind[ 0 ] + std::cos( drift ) * speed * 0.05f * dt, 4096.f );
		g_clock.m_wind[ 1 ] = std::fmod( g_clock.m_wind[ 1 ] + std::sin( drift ) * speed * 0.05f * dt, 4096.f );
		g_clock.m_evolve    = std::fmod( g_clock.m_evolve + speed * 0.012f * dt, 4096.f );
		g_clock.m_aurora    = std::fmod( g_clock.m_aurora + clampf( var< float >( g_variables.m_vp_sky_aurora_speed ), 0.f, 10.f, 1.f ) * dt, 3600.f );

		const bool clouds = var< bool >( g_variables.m_vp_sky_clouds );
		if ( clouds ) {
			k[ live_cloud ][ 0 ] = clampf( var< float >( g_variables.m_vp_sky_cloud_cover ), 0.f, 1.f, 0.45f );
			k[ live_cloud ][ 1 ] = 1.6f / clampf( var< float >( g_variables.m_vp_sky_cloud_size ), 0.1f, 8.f, 1.f );
			color_to( k[ live_cloud_col ], var< c_color >( g_variables.m_vp_sky_cloud_color ) );
			k[ live_cloud_col ][ 3 ] = clampf( var< float >( g_variables.m_vp_sky_cloud_opacity ), 0.f, 1.f, 1.f );
			k[ live_cloud2 ][ 0 ]    = clampf( var< float >( g_variables.m_vp_sky_cloud_softness ), 0.f, 1.f, 0.35f );
			k[ live_cloud2 ][ 1 ]    = clampf( var< float >( g_variables.m_vp_sky_cloud_brightness ), 0.f, 4.f, 1.f );
			k[ live_cloud2 ][ 2 ]    = clampf( var< float >( g_variables.m_vp_sky_cloud_horizon ), 0.f, 1.f, 0.3f );
		}
		k[ live_cloud ][ 2 ]  = g_clock.m_wind[ 0 ];
		k[ live_cloud ][ 3 ]  = g_clock.m_wind[ 1 ];
		k[ live_cloud2 ][ 3 ] = g_clock.m_evolve;
		k[ live_misc ][ 1 ]   = static_cast< float >( std::clamp( var< int >( g_variables.m_vp_sky_cloud_style ), 0, 2 ) );
		k[ live_misc ][ 2 ]   = drift;

		k[ live_storm ][ 2 ] = g_clock.m_real_time;
		if ( var< bool >( g_variables.m_vp_sky_storm ) ) {
			k[ live_storm ][ 0 ] = clampf( var< float >( g_variables.m_vp_sky_storm_flashes ), 0.f, 5.f, 0.4f );
			k[ live_storm ][ 1 ] = clampf( var< float >( g_variables.m_vp_sky_storm_power ), 0.f, 8.f, 1.f );
			k[ live_storm ][ 3 ] = clampf( var< float >( g_variables.m_vp_sky_storm_darkness ), 0.f, 1.f, 0.6f );
			k[ live_misc ][ 0 ]  = var< bool >( g_variables.m_vp_sky_storm_bolts ) ? 1.f : 0.f;
			k[ live_misc ][ 3 ]  = 0.15f + 0.35f * k[ live_storm ][ 3 ];
			if ( !clouds ) {
				k[ live_cloud ][ 1 ] = 1.6f;
				set3( k[ live_cloud_col ], 0.8f, 0.82f, 0.86f );
				k[ live_cloud_col ][ 3 ] = 1.f;
				k[ live_cloud2 ][ 0 ]    = 0.45f;
				k[ live_cloud2 ][ 1 ]    = 1.f;
				k[ live_cloud2 ][ 2 ]    = 0.3f;
			}
		}

		float map_dir[ 3 ]{ };
		if ( var< int >( g_variables.m_vp_sky_orb_position ) == 0 && n_vp_sky::map_sun_dir( map_dir ) ) {
			const float len = std::sqrt( map_dir[ 0 ] * map_dir[ 0 ] + map_dir[ 1 ] * map_dir[ 1 ] + map_dir[ 2 ] * map_dir[ 2 ] );
			set3( k[ live_orb ], map_dir[ 0 ] / len, map_dir[ 1 ] / len, map_dir[ 2 ] / len );
		} else {
			const float oh = clampf( var< float >( g_variables.m_vp_sky_orb_height ), -90.f, 90.f, 35.f ) * deg;
			const float oa = clampf( var< float >( g_variables.m_vp_sky_orb_direction ), -360.f, 360.f, 120.f ) * deg;
			set3( k[ live_orb ], std::cos( oh ) * std::cos( oa ), std::cos( oh ) * std::sin( oa ), std::sin( oh ) );
		}
		if ( var< bool >( g_variables.m_vp_sky_orb ) ) {
			k[ live_orb ][ 3 ] = 0.03f * clampf( var< float >( g_variables.m_vp_sky_orb_size ), 0.1f, 10.f, 1.f );
			color_to( k[ live_orb_col ], var< c_color >( g_variables.m_vp_sky_sun_color ), clampf( var< float >( g_variables.m_vp_sky_orb_brightness ), 0.f, 50.f, 6.f ) );
			k[ live_orb_col ][ 3 ] = clampf( var< float >( g_variables.m_vp_sky_orb_glow ), 0.f, 4.f, 0.6f );
			k[ live_orb2 ][ 0 ]    = static_cast< float >( std::clamp( var< int >( g_variables.m_vp_sky_orb_style ), 0, 2 ) );
			k[ live_orb2 ][ 1 ]    = clampf( var< float >( g_variables.m_vp_sky_orb_phase ), 0.f, 1.f, 0.5f );
		}

		if ( var< bool >( g_variables.m_vp_sky_aurora ) ) {
			k[ live_aurora ][ 0 ] = clampf( var< float >( g_variables.m_vp_sky_aurora_strength ), 0.f, 8.f, 1.f );
			k[ live_aurora ][ 2 ] = clampf( var< float >( g_variables.m_vp_sky_aurora_height ), 0.1f, 5.f, 1.f );
			k[ live_aurora ][ 3 ] = clampf( var< float >( g_variables.m_vp_sky_aurora_wave ), 0.f, 4.f, 1.f );
			color_to( k[ live_aurora_a ], var< c_color >( g_variables.m_vp_sky_aurora_low ) );
			color_to( k[ live_aurora_b ], var< c_color >( g_variables.m_vp_sky_aurora_high ) );
		}
		k[ live_aurora ][ 1 ] = g_clock.m_aurora * 8.f;

		if ( var< bool >( g_variables.m_vp_sky_meteors ) )
			k[ live_fx ][ 0 ] = clampf( var< float >( g_variables.m_vp_sky_meteor_rate ), 0.01f, 10.f, 0.5f );
		if ( var< bool >( g_variables.m_vp_sky_stars ) )
			k[ live_fx ][ 1 ] = clampf( var< float >( g_variables.m_vp_sky_stars_amount ), 0.f, 1.f, 0.6f );
		if ( var< bool >( g_variables.m_vp_sky_horizon ) ) {
			k[ live_fx ][ 2 ] = clampf( var< float >( g_variables.m_vp_sky_horizon_glow ), 0.f, 4.f, 1.f );
			color_to( k[ live_fx_col ], var< c_color >( g_variables.m_vp_sky_horizon_color ) );
			k[ live_fx_col ][ 3 ] = clampf( var< float >( g_variables.m_vp_sky_haze ), 0.f, 1.f, 0.f );
		}
		if ( var< bool >( g_variables.m_vp_sky_rainbow ) )
			k[ live_fx ][ 3 ] = clampf( var< float >( g_variables.m_vp_sky_rainbow_strength ), 0.f, 2.f, 0.6f );
	}

	/* amphs: time pauses on hitches ( > 250 ms ), wraps at 2 h ( float precision ) */
	float tick( )
	{
		const auto now = std::chrono::steady_clock::now( );
		float dt       = g_clock.m_last.time_since_epoch( ).count( ) ? std::chrono::duration< float >( now - g_clock.m_last ).count( ) : 0.f;
		g_clock.m_last = now;
		if ( !( dt > 0.f && dt < 0.25f ) )
			dt = 0.f;
		g_clock.m_real_time += dt;
		if ( g_clock.m_real_time > 7200.f )
			g_clock.m_real_time -= 7200.f;
		++g_clock.m_frame;
		return dt;
	}

	/* ---- game thread: map sun ---- */

	std::uint32_t angle_offset( )
	{
		static const std::uint32_t offset = SchemaManager::GetOffset( "CGameSceneNode", "m_angRotation" );
		return offset;
	}

	C_BaseEntity* find_light( int& index )
	{
		for ( int i = EntitySystem::NextEntityIndex( 0 ); i >= 0; i = EntitySystem::NextEntityIndex( i ) ) {
			C_BaseEntity* entity = EntitySystem::GetEntityByIndex( i );
			if ( !entity )
				continue;
			const CSchemaClassBinding* binding = entity->GetSchemaClassBinding( );
			if ( binding && binding->szName && !std::strcmp( binding->szName, "C_LightEnvironmentEntity" ) ) {
				index = i;
				return entity;
			}
		}
		return nullptr;
	}

	bool read_angles( C_BaseEntity* entity, Vector3D& out )
	{
		__try {
			CGameSceneNode* node = entity->GetSceneNode( );
			if ( !node )
				return false;
			out = *reinterpret_cast< Vector3D* >( reinterpret_cast< std::uintptr_t >( node ) + angle_offset( ) );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	void update_map_sun( )
	{
		if ( !angle_offset( ) || !n_world::local_pawn( ) )
			return;
		if ( g_light.m_entity && EntitySystem::GetEntityByIndex( g_light.m_index ) != g_light.m_entity )
			g_light.m_entity = nullptr;
		if ( !g_light.m_entity ) {
			const float now = n_world::now( );
			if ( now < g_light.m_next_search )
				return;
			g_light.m_next_search = now + 2.f;
			if ( !( g_light.m_entity = find_light( g_light.m_index ) ) )
				return;
			MESSAGE_INFO( "[vp_sky] map sun: light_environment index %d", g_light.m_index );
		}

		Vector3D angles{ };
		if ( !read_angles( g_light.m_entity, angles ) || !std::isfinite( angles.x ) || !std::isfinite( angles.y ) )
			return;
		Vector3D forward{ };
		n_world::angle_vectors( angles, &forward, nullptr, nullptr );
		/* light shines along forward: the sun sits the other way */
		g_sun[ 0 ] = -forward.x;
		g_sun[ 1 ] = -forward.y;
		g_sun[ 2 ] = -forward.z;
		g_sun_ms   = now_ms( );
	}
}

bool n_vp_sky::wanted( ) { return GET_VARIABLE( g_variables.m_vp_sky_live, bool ); }

void n_vp_sky::preload( )
{
	n_fx::prefetch( k_shader );
	n_fx::prefetch( k_shader_ms );
}

bool n_vp_sky::map_sun_dir( float out[ 3 ] )
{
	const long long stamp = g_sun_ms.load( std::memory_order_acquire );
	if ( !stamp || now_ms( ) - stamp > 2000 )
		return false;
	for ( int i = 0; i < 3; ++i )
		out[ i ] = g_sun[ i ].load( std::memory_order_relaxed );
	return std::isfinite( out[ 0 ] ) && std::isfinite( out[ 1 ] ) && std::isfinite( out[ 2 ] ) &&
	       out[ 0 ] * out[ 0 ] + out[ 1 ] * out[ 1 ] + out[ 2 ] * out[ 2 ] > 0.5f;
}

/* amphs live_orb_drives_light + patch_sun_light: light yaw points into the world ( orb direction - 180 ), height 5..89 */
bool n_vp_sky::orb_light_angles( Vector3D& out )
{
	if ( !wanted( ) || !GET_VARIABLE( g_variables.m_vp_sky_orb, bool ) || GET_VARIABLE( g_variables.m_vp_sky_orb_position, int ) != 1 ||
	     !GET_VARIABLE( g_variables.m_vp_sky_orb_shadows, bool ) )
		return false;
	const float height = clampf( GET_VARIABLE( g_variables.m_vp_sky_orb_height, float ), 5.f, 89.f, 35.f );
	const float yaw    = clampf( GET_VARIABLE( g_variables.m_vp_sky_orb_direction, float ), -360.f, 360.f, 120.f ) - 180.f;
	out                = Vector3D( height, yaw, 0.f );
	return true;
}

void n_vp_sky::on_paint( )
{
	update_map_sun( );
	dome_frame( false );
}

void n_vp_sky::on_level_shutdown( )
{
	g_light = { };
	g_sun_ms = 0;
	dome_level_shutdown( );
}

void n_vp_sky::restore( ) { dome_frame( true ); }

void n_vp_sky::on_scope( const scope_t& scope )
{
	std::lock_guard lock( g_scope_lock );
	g_scope     = scope;
	g_scope_age = 0;
}

/* the game skips its layer builder when no post fx is on, so nobody says "scope off": value dies by age.
   2 frames, the builder may already be one frame ahead of the recording */
n_vp_sky::scope_t n_vp_sky::take_scope( )
{
	std::lock_guard lock( g_scope_lock );
	if ( g_scope.m_on && ++g_scope_age > 2 )
		g_scope = { };
	return g_scope;
}

/* render thread at the hud point, lock held */
bool n_vp_sky::run( n_fx::frame_t& frame, const float ( *view_proj )[ 4 ], const scope_t& scope )
{
	const float dt = tick( );

	float matrix[ 4 ][ 4 ];
	if ( view_proj )
		std::memcpy( matrix, view_proj, sizeof( matrix ) );
	else if ( const auto* const live = Math::ViewMatrix( ) )
		std::memcpy( matrix, *live, sizeof( matrix ) );
	else {
		++g_no_matrix;
		return false;
	}

	alignas( 16 ) float block[ k_rows ][ 4 ]{ };
	fill_live( block, dt );

	bool drawn = false;
	n_scene_depth::view_t depth{ };
	if ( !camera_rays( matrix, block ) )
		++g_no_matrix;
	else if ( !n_scene_depth::get( depth ) )
		++g_no_depth;
	else {
		g_depth_w = depth.m_width, g_depth_h = depth.m_height, g_depth_samples = depth.m_samples;
		float sign = 1.f;
		sky_depth( matrix, g_sky_z, sign );

		block[ k_row_sky ][ 1 ]   = clampf( GET_VARIABLE( g_variables.m_vp_sky_intensity, float ), 0.f, 64.f, 1.f );
		block[ k_row_vp ][ 2 ]    = 1.f / static_cast< float >( frame.m_width );
		block[ k_row_vp ][ 3 ]    = 1.f / static_cast< float >( frame.m_height );
		block[ k_row_frame ][ 0 ] = block[ k_row_frame ][ 1 ] = k_detail;
		block[ k_row_frame ][ 2 ] = 1.f / k_detail;
		block[ k_row_frame ][ 3 ] = static_cast< float >( g_clock.m_frame % 100000 );
		block[ k_row_depth ][ 0 ] = static_cast< float >( depth.m_width );
		block[ k_row_depth ][ 1 ] = static_cast< float >( depth.m_height );
		block[ k_row_depth ][ 2 ] = g_sky_z;
		block[ k_row_depth ][ 3 ] = sign;
		block[ k_row_out ][ 0 ]   = 1.f;
		if ( scope.m_on ) {
			block[ k_row_scope ][ 0 ]  = 1.f;
			block[ k_row_scope ][ 1 ]  = clampf( scope.m_inaccuracy * 2.f, 0.f, 1.f, 0.f );
			block[ k_row_scope ][ 2 ]  = clampf( scope.m_bob[ 0 ], -4096.f, 4096.f, 0.f );
			block[ k_row_scope ][ 3 ]  = clampf( scope.m_bob[ 1 ], -4096.f, 4096.f, 0.f );
			block[ k_row_scope2 ][ 0 ] = static_cast< float >( std::clamp( scope.m_line_width, 0, 4096 ) );
			block[ k_row_scope2 ][ 1 ] = static_cast< float >( std::clamp( scope.m_gap, 0, 4096 ) );
		}

		ID3D11PixelShader* const shader = n_fx::pixel_shader( depth.m_samples > 1 ? k_shader_ms : k_shader );
		if ( !shader )
			++g_no_shader;
		else {
			ID3D11ShaderResourceView* const input = n_fx::grab( frame.m_context, frame.m_back, g_source );
			if ( input && g_out.ensure( frame.m_device, frame.m_width, frame.m_height, g_source.m_format ) ) {
				n_fx::draw( shader, g_out.m_rtv, frame.m_width, frame.m_height, { input, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, depth.m_srv },
				            block[ 0 ], k_rows );
				frame.m_context->CopyResource( frame.m_back, g_out.m_texture );
				drawn = true;
			}
		}
		depth.m_srv->Release( );
	}

	if ( drawn ) {
		++g_drawn;
		if ( !g_logged_first ) {
			g_logged_first = true;
			MESSAGE_INFO( "[vp_sky] live sky first draw: target %ux%u, depth %ux%u x%u, sky z %.7f", frame.m_width, frame.m_height, g_depth_w, g_depth_h,
			              g_depth_samples, g_sky_z );
		}
	}
	if ( const double now = seconds( ); now - g_last_log >= 5.0 ) {
		g_last_log = now;
		MESSAGE_INFO( "[vp_sky] live sky: drawn %d, no depth %d, no matrix %d, no shader %d | depth %ux%u x%u sky z %.7f", g_drawn, g_no_depth, g_no_matrix,
		              g_no_shader, g_depth_w, g_depth_h, g_depth_samples, g_sky_z );
		g_drawn = g_no_depth = g_no_matrix = g_no_shader = 0;
	}
	return drawn;
}

void n_vp_sky::release( )
{
	g_source.release( );
	g_out.release( );
}
