#include "view.h"
#include "resource_runtime.h"
#include "geometry_view.h"
#include "../world_internal.h"
#include "../../screen/blind_wire.h"
#include "../../movement/shared/move_vars.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <mutex>
#include <vector>

void view_screen_size( float& w, float& h ); // view.cpp
bool view_is_mirroring( );               // view.cpp
float view_overlay_x( float x );         // view.cpp

namespace n_vp_mapgeo
{
	namespace
	{
		struct line_t {
			ImVec2 a, b;
			ImU32 color;
			float thickness;
		};

		std::string g_level; /* game thread */
		std::mutex g_draw_mutex;
		std::vector< line_t > g_build, g_draws;
		std::string g_build_info, g_info;

		std::array< float, 4 > color_of( const std::uint32_t var )
		{
			const c_color& c = GET_VARIABLE( var, c_color );
			return { c.base< 0 >( ), c.base< 1 >( ), c.base< 2 >( ), c.base< 3 >( ) };
		}

		/* same view-projection Math::WorldToScreen reads ( client "48 8D 0D ? ? ? ? 48 89 44 24 ? 48 89 4C 24 ? 4C 8D 0D", rel 3/7 ) */
		bool camera_matrix( std::array< float, 16 >& out )
		{
			static float( *view )[ 4 ][ 4 ] = reinterpret_cast< float( * )[ 4 ][ 4 ] >(
				Utils::Memory::RelativeAddress( Utils::Memory::SignatureScan( "client.dll", "48 8D 0D ? ? ? ? 48 89 44 24 ? 48 89 4C 24 ? 4C 8D 0D" ), 3, 7 ) );
			if ( !view )
				return false;
			for ( int r = 0; r < 4; r++ )
				for ( int c = 0; c < 4; c++ )
					out[ r * 4 + c ] = ( *view )[ r ][ c ];
			return true;
		}

		/* render camera = the point clip x, y and w all send to 0 ( Mori reads its own camera origin hook instead ) */
		bool camera_eye( const std::array< float, 16 >& m, Vec3& eye )
		{
			const double a = m[ 0 ], b = m[ 1 ], c = m[ 2 ], d = m[ 4 ], e = m[ 5 ], f = m[ 6 ], g = m[ 12 ], h = m[ 13 ], i = m[ 14 ];
			const double rx = -m[ 3 ], ry = -m[ 7 ], rz = -m[ 15 ];
			const double det = a * ( e * i - f * h ) - b * ( d * i - f * g ) + c * ( d * h - e * g );
			if ( !std::isfinite( det ) || std::abs( det ) < 1e-12 )
				return false;
			eye = { float( ( rx * ( e * i - f * h ) - b * ( ry * i - f * rz ) + c * ( ry * h - e * rz ) ) / det ),
			        float( ( a * ( ry * i - f * rz ) - rx * ( d * i - f * g ) + c * ( d * rz - ry * g ) ) / det ),
			        float( ( a * ( e * rz - ry * h ) - b * ( d * rz - ry * g ) + rx * ( d * h - e * g ) ) / det ) };
			return std::isfinite( eye.x ) && std::isfinite( eye.y ) && std::isfinite( eye.z );
		}

		void log_status( const ResourceSnapshot& s )
		{
			static std::uint64_t generation = ~0ull;
			static RuntimeStatus status     = RuntimeStatus::Disabled;
			if ( s.generation == generation && s.status == status )
				return;
			generation = s.generation;
			status     = s.status;
			if ( s.status == RuntimeStatus::Ready && s.prepared && s.prepared->geometry ) {
				const auto& g  = *s.prepared->geometry;
				const auto& st = g.statistics;
				MESSAGE_INFO( "[vp_mapgeo] %s ready: %s %zu bytes, kv3 v%u method %u, %zu tris %zu lines, hulls %u meshes %u spheres %u capsules %u ignored %u",
				              s.map.c_str( ), s.resourcePath.c_str( ), s.resourceBytes, st.kv3Version, st.compressionMethod, g.triangles.size( ),
				              s.prepared->lines.size( ), st.hulls, st.meshes, st.spheres, st.capsules, st.ignoredShapes );
			} else if ( s.status != RuntimeStatus::Reading && s.status != RuntimeStatus::Decoding )
				MESSAGE_INFO( "[vp_mapgeo] %s status %d: %s", s.map.c_str( ), static_cast< int >( s.status ), s.message.c_str( ) );
		}

		/* Mori map_visuals::draw, emitting screen lines for the render thread */
		void build( const ResourceSnapshot& snapshot, const std::array< float, 16 >& camera, const Vec3 eye )
		{
			const bool collision = GET_VARIABLE( g_variables.m_map_geo_collision, bool );
			const bool clips     = GET_VARIABLE( g_variables.m_map_geo_clips, bool );
			const bool seams     = GET_VARIABLE( g_variables.m_map_geo_seams, bool );
			const float dist_var = GET_VARIABLE( g_variables.m_map_geo_distance, float );
			const float line_var = GET_VARIABLE( g_variables.m_map_geo_line_width, float );
			float sw = 0.f, sh = 0.f;
			view_screen_size( sw, sh );
			const bool mirror = view_is_mirroring( );

			const float distance  = std::isfinite( dist_var ) ? std::clamp( dist_var, 64.f, 4096.f ) : 1024.f;
			const float thickness = std::isfinite( line_var ) ? std::clamp( line_var, .5f, 3.f ) : 1.f;
			static std::vector< uint32_t > candidates;
			size_t emitted = 0, examined = 0;
			bool capped    = false;
			auto render    = [ & ]( const PreparedGeometry& geometry, const std::array< float, 12 >* transform ) {
				Vec3 local         = eye;
				float query_radius = distance;
				if ( transform ) {
					if ( !InverseTransformPoint( *transform, eye, local ) )
						return;
					const auto& m     = *transform;
					const float scale = std::sqrt( m[ 0 ] * m[ 0 ] + m[ 4 ] * m[ 4 ] + m[ 8 ] * m[ 8 ] );
					if ( !std::isfinite( scale ) || scale < .001f )
						return;
					query_radius /= scale;
				}
				const auto pass = [ & ]( uint32_t flags, uint8_t kinds, const std::array< float, 4 >& color, size_t limit, bool seam ) {
					if ( emitted >= 16000 || examined >= 24000 ) {
						capped = true;
						return;
					}
					const auto budget = ( std::min )( { limit, 16000 - emitted, 24000 - examined } );
					query_lines( geometry, local, query_radius, flags, kinds, budget, candidates );
					examined += candidates.size( );
					capped |= candidates.size( ) == budget;
					for ( auto id : candidates ) {
						const auto& line = geometry.lines[ id ];
						auto a = line.a, b = line.b;
						if ( transform ) {
							a = TransformPoint( *transform, a );
							b = TransformPoint( *transform, b );
						}
						ScreenPoint p, q;
						if ( !project_line( camera, a, b, sw, sh, p, q ) )
							continue;
						if ( mirror ) {
							p.x = sw - p.x;
							q.x = sw - q.x;
						}
						p.x = view_overlay_x( p.x );
						q.x = view_overlay_x( q.x );
						const float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
						const float length = ux * ux + uy * uy + uz * uz;
						const float t = length > 0 ? std::clamp( ( ( eye.x - a.x ) * ux + ( eye.y - a.y ) * uy + ( eye.z - a.z ) * uz ) / length, 0.f, 1.f ) : 0;
						const float dx = a.x + ux * t - eye.x, dy = a.y + uy * t - eye.y, dz = a.z + uz * t - eye.z;
						const float fade = std::clamp( ( distance - std::sqrt( dx * dx + dy * dy + dz * dz ) ) / ( distance * .2f ), 0.f, 1.f );
						if ( fade <= 0 )
							continue;
						const auto col = ImGui::ColorConvertFloat4ToU32( { color[ 0 ], color[ 1 ], color[ 2 ], std::clamp( color[ 3 ], 0.f, 1.f ) * fade } );
						if ( seam )
							g_build.push_back( { { p.x, p.y }, { q.x, q.y }, IM_COL32( 0, 0, 0, int( 130 * fade ) ), thickness + 2.f } );
						g_build.push_back( { { p.x, p.y }, { q.x, q.y }, col, thickness } );
						++emitted;
					}
				};
				// Show informative edges first so dense triangulation cannot starve clips/seams.
				if ( seams )
					pass( Solid | PlayerClip, Boundary | Crease | NonManifold | ShapeJoin, color_of( g_variables.m_map_geo_seams_color ), 5000, true );
				if ( clips )
					pass( PlayerClip, TriangleEdge, color_of( g_variables.m_map_geo_clips_color ), 5000, false );
				if ( collision )
					pass( Solid, TriangleEdge, color_of( g_variables.m_map_geo_collision_color ), 8000, false );
			};
			// A missing/failed current map never renders geometry from a previous map.
			if ( snapshot.prepared )
				render( *snapshot.prepared, nullptr );
			for ( const auto& instance : snapshot.instances )
				if ( instance.prepared && emitted < 16000 && examined < 24000 )
					render( *instance.prepared, &instance.transform );
			if ( GET_VARIABLE( g_variables.m_map_geo_info, bool ) || !snapshot.prepared ) {
				g_build_info = "Map geometry | " + snapshot.message;
				if ( snapshot.resourceBytes )
					g_build_info += std::format( " | {:.0f}%", 100. * snapshot.readBytes / snapshot.resourceBytes );
				if ( snapshot.prepared )
					g_build_info += std::format( " | {} nearby lines{} | {} models", emitted, capped ? " (limit)" : "", snapshot.modelsReady );
			}
		}

		void publish( )
		{
			std::lock_guard lock( g_draw_mutex );
			g_draws.swap( g_build );
			g_info.swap( g_build_info );
		}
	}

	void on_paint( )
	{
		g_build.clear( );
		g_build_info.clear( );
		if ( g_ctx.m_unloading ) {
			UpdateResourceRuntime( "", false );
			n_blind_wire::update( nullptr );
			publish( );
			return;
		}

		const bool enabled = GET_VARIABLE( g_variables.m_map_geo_collision, bool ) || GET_VARIABLE( g_variables.m_map_geo_clips, bool ) ||
		                     GET_VARIABLE( g_variables.m_map_geo_seams, bool );
		const bool in_game = Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( );
		/* injected mid-map: level init never ran */
		if ( in_game && g_level.empty( ) )
			if ( const char* name = Interfaces::pEngineClient->GetLevelNameShort( ); name && *name )
				on_level_init( name );
		/* head surf reads the hull lips ( props, pipes, beams ), corner stuck its corners from the same decoded world_physics */
		const bool pixel_geo = GET_VARIABLE( g_variables.m_mv_pixel_surf, bool ) && GET_VARIABLE( g_variables.m_mv_pixel_surf_lines, bool ) &&
		                       GET_VARIABLE( g_variables.m_mv_pixel_surf_map, bool );
		UpdateResourceRuntime( in_game ? g_level : std::string( ), enabled || Variables::Misc::HeadSurf || GET_VARIABLE( g_variables.m_mv_corner_stuck, bool ) || n_blind_wire::enabled( ) || pixel_geo, enabled );

		const auto snapshot = ResourceSnapshotNow( );
		if ( snapshot )
			log_status( *snapshot );
		n_blind_wire::update( snapshot ? snapshot->prepared : nullptr );
		std::array< float, 16 > camera{ };
		Vec3 eye{ };
		if ( enabled && snapshot && camera_matrix( camera ) && camera_eye( camera, eye ) )
			build( *snapshot, camera, eye );
		publish( );
	}

	void on_render( ImDrawList* list )
	{
		if ( !list )
			return;
		std::lock_guard lock( g_draw_mutex );
		for ( const line_t& l : g_draws )
			list->AddLine( l.a, l.b, l.color, l.thickness );
		if ( g_info.empty( ) )
			return;
		const ImVec2 position( 16.f, ImGui::GetIO( ).DisplaySize.y * .32f );
		for ( int x = -1; x <= 1; ++x )
			for ( int y = -1; y <= 1; ++y )
				if ( x || y )
					list->AddText( { position.x + x, position.y + y }, IM_COL32( 0, 0, 0, 220 ), g_info.c_str( ) );
		list->AddText( position, IM_COL32( 230, 240, 255, 255 ), g_info.c_str( ) );
	}

	void on_level_init( const char* map )
	{
		g_level = map ? map : "";
		MESSAGE_INFO( "[vp_mapgeo] level %s -> %s", g_level.c_str( ), WorldResourcePaths( g_level ).empty( ) ? "no resource path" : WorldResourcePaths( g_level ).front( ).c_str( ) );
	}

	void on_level_shutdown( ) { g_level.clear( ); }

	void shutdown( )
	{
		ShutdownResourceRuntime( );
		std::lock_guard lock( g_draw_mutex );
		g_draws.clear( );
		g_info.clear( );
	}

	std::string status( )
	{
		const auto s = ResourceSnapshotNow( );
		return s ? s->message : std::string( );
	}
}
