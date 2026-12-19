#include "vp_hud.h"
#include "hud.h"
#include "../view/view.h"
#include "../skins/skins_econ.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <mutex>
#include <numbers>
#include <string>
#include <vector>

/* velocity misc::hud ( hat, scope overlay ), misc::scoreboard_weapons, misc::other reveal radar */
namespace
{
	constexpr float k_pi = std::numbers::pi_v< float >;

	struct seg_t {
		ImVec2 m_a{ }, m_b{ };
		ImU32 m_color     = 0;
		float m_thickness = 1.f;
		bool m_glow       = false;
	};

	struct snapshot_t {
		bool m_alive = false, m_scoped = false;
		float m_spread_px = 0.f;
		std::vector< seg_t > m_hat{ };
	};

	std::mutex g_lock;
	snapshot_t g_snapshot{ };

	bool in_game( ) { return Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( ) && EntitySystem::pEntitySystem; }

	std::uint32_t offset_in( const char* cls, const char* base, const char* name )
	{
		const std::uint32_t o = SchemaManager::FindOffsetIn( cls, name );
		return o ? o : base ? SchemaManager::FindOffsetIn( base, name ) : 0;
	}

	Vector3D cross( const Vector3D& a, const Vector3D& b ) { return Vector3D( a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x ); }
	float length_sqr( const Vector3D& v ) { return v.x * v.x + v.y * v.y + v.z * v.z; }

	/* ---- drawing: velocity glow = blurred additive layer, here gaussian-ish stacked strokes under the line ---- */
	void stroke( ImDrawList* list, const ImVec2& a, const ImVec2& b, const ImU32 color, const float thickness, const bool glow, const bool fade_in )
	{
		const int first = list->VtxBuffer.Size;
		if ( glow ) {
			/* ponytail: stacked strokes, not velocity's 3-pass blur rt; add a blur pass if the halo looks too hard */
			static constexpr float k_width[] = { 11.f, 7.f, 4.f, 2.f };
			static constexpr float k_alpha[] = { 0.07f, 0.15f, 0.3f, 0.5f };
			const float base = static_cast< float >( ( color >> IM_COL32_A_SHIFT ) & 0xFF );
			for ( int i = 0; i < 4; ++i )
				list->AddLine( a, b, ( color & ~IM_COL32_A_MASK ) | ( static_cast< ImU32 >( base * k_alpha[ i ] ) << IM_COL32_A_SHIFT ),
				               thickness + k_width[ i ] );
		} else
			list->AddLine( a, b, color, thickness );

		if ( !fade_in )
			return;
		/* velocity polyline_gradient { clear, solid, solid } over start / mid / end */
		const float dx = b.x - a.x, dy = b.y - a.y, len2 = dx * dx + dy * dy;
		if ( len2 < 0.0001f )
			return;
		for ( int v = first; v < list->VtxBuffer.Size; ++v ) {
			ImDrawVert& vert = list->VtxBuffer.Data[ v ];
			const float t    = std::clamp( ( ( vert.pos.x - a.x ) * dx + ( vert.pos.y - a.y ) * dy ) / len2, 0.f, 1.f );
			const float f    = std::min( t * 2.f, 1.f );
			const ImU32 al   = ( vert.col >> IM_COL32_A_SHIFT ) & 0xFF;
			vert.col         = ( vert.col & ~IM_COL32_A_MASK ) | ( static_cast< ImU32 >( static_cast< float >( al ) * f ) << IM_COL32_A_SHIFT );
		}
	}

	/* ---- hat: head hitbox capsule ( client GetHitboxSet + HitboxToWorldTransforms, same sigs as esp.cpp ) ---- */
	using fn_get_hitbox_set_t  = CHitboxSet*( __fastcall* )( void*, std::uint32_t );
	using fn_hitbox_to_world_t = int( __fastcall* )( void*, CHitboxSet*, Transform_t*, int );
	constexpr int k_max_hitboxes = 32;

	bool seh_head_box( void* pawn, const fn_get_hitbox_set_t get_set, const fn_hitbox_to_world_t to_world, Transform_t& xf, Vector3D& mins, Vector3D& maxs )
	{
		__try {
			CHitboxSet* const set = get_set( pawn, 0 );
			if ( !set || !set->Hitboxes.data || set->Hitboxes.size <= 0 )
				return false;
			Transform_t all[ k_max_hitboxes ];
			if ( to_world( pawn, set, all, k_max_hitboxes ) <= 0 )
				return false;
			xf   = all[ 0 ];
			mins = set->Hitboxes.data[ 0 ].Mins;
			maxs = set->Hitboxes.data[ 0 ].Maxs;
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	void build_hat( C_CSPlayerPawn* pawn, std::vector< seg_t >& out )
	{
		if ( !GET_VARIABLE( g_variables.m_hat, bool ) || !Interfaces::pCSGOInput || !Interfaces::pCSGOInput->IsInThirdPerson( ) )
			return;

		static const auto get_set = reinterpret_cast< fn_get_hitbox_set_t >(
			Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 ? 48 89 74 24 ? 57 48 81 EC ? ? ? ? 8B DA 48 8B F9 E8 ? ? ? ? 48 8B F0" ) );
		static const auto to_world =
			reinterpret_cast< fn_hitbox_to_world_t >( Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 ? 56 57 41 54 41 56 41 57 48 83 EC ? 41 8B F1" ) );
		static bool logged = false;
		if ( !logged ) {
			logged = true;
			if ( get_set && to_world ) {
				MESSAGE_INFO( "[vp_hud] hat: hitbox fns get_set %p to_world %p", reinterpret_cast< void* >( get_set ), reinterpret_cast< void* >( to_world ) );
			} else {
				MESSAGE_ERROR( "[vp_hud] hat: hitbox sig missing ( get_set %p to_world %p ), hat off", reinterpret_cast< void* >( get_set ),
				               reinterpret_cast< void* >( to_world ) );
			}
		}
		if ( !get_set || !to_world )
			return;

		Transform_t xf{ };
		Vector3D mins{ }, maxs{ };
		if ( !seh_head_box( pawn, get_set, to_world, xf, mins, maxs ) )
			return;

		const Matrix3x4_t matrix = xf.ToMatrix3x4( );
		Vector3D cap_a{ }, cap_b{ };
		Math::VectorTransform( mins, matrix, cap_a );
		Math::VectorTransform( maxs, matrix, cap_b );
		if ( length_sqr( xf.m_pos ) < 1.f )
			return;

		const Vector3D center  = ( cap_a + cap_b ) * 0.5f;
		const Vector3D top_cap = cap_a.z > cap_b.z ? cap_a : cap_b;
		const Vector3D up      = ( top_cap - center ).Normalize( );

		Vector3D right = cross( up, Vector3D( 0.f, 1.f, 0.f ) );
		right          = length_sqr( right ) < 0.001f ? Vector3D( 1.f, 0.f, 0.f ) : right.Normalize( );
		const Vector3D forward = cross( up, right ).Normalize( );
		const Vector3D origin  = top_cap + up * 0.55f;

		const c_color primary   = GET_VARIABLE( g_variables.m_hat_color, c_color );
		const c_color secondary = GET_VARIABLE( g_variables.m_hat_secondary_color, c_color );
		const bool glow         = GET_VARIABLE( g_variables.m_hat_glow, bool );
		const float strength    = std::clamp( GET_VARIABLE( g_variables.m_hat_glow_strength, float ), 0.f, 1.f );

		const auto line = [ & ]( const ImVec2& a, const ImVec2& b, const ImU32 color, const float thickness, const bool is_glow ) {
			out.push_back( { a, b, color, thickness, is_glow } );
		};
		const auto ring_point = [ & ]( const Vector3D& c, const float radius, const float angle ) {
			return c + right * ( std::cos( angle ) * radius ) + forward * ( std::sin( angle ) * radius );
		};
		const auto project_ring = [ & ]( const Vector3D& c, const float radius, ImVec2* pts, const int count ) {
			for ( int i = 0; i < count; ++i )
				if ( !n_hud::world_to_screen( ring_point( c, radius, static_cast< float >( i ) / static_cast< float >( count ) * 2.f * k_pi ), pts[ i ] ) )
					return false;
			return true;
		};
		const auto ring = [ & ]( const ImVec2* pts, const int count, const ImU32 color, const float thickness, const bool is_glow ) {
			for ( int i = 0; i < count; ++i )
				line( pts[ i ], pts[ ( i + 1 ) % count ], color, thickness, is_glow );
		};

		if ( GET_VARIABLE( g_variables.m_hat_type, int ) == 0 ) {
			/* kasa */
			constexpr float k_base_radius = 10.f;
			constexpr int k_rim = 24, k_spokes = 24;

			ImVec2 peak{ };
			if ( !n_hud::world_to_screen( origin + up * 7.f, peak ) )
				return;
			ImVec2 base[ k_rim ];
			if ( !project_ring( origin, k_base_radius, base, k_rim ) )
				return;

			if ( glow ) {
				ring( base, k_rim, primary.get_u32( strength ), 3.f, true );
				for ( int i = 0; i < k_spokes; ++i )
					line( base[ i * k_rim / k_spokes ], peak, secondary.get_u32( strength ), 2.f, true );
			}
			ring( base, k_rim, primary.get_u32( ), 1.2f, false );
			for ( int i = 0; i < k_spokes; ++i )
				line( base[ i * k_rim / k_spokes ], peak, secondary.get_u32( ), 0.75f, false );
			return;
		}

		/* bucket */
		constexpr int k_segments          = 32;
		constexpr float k_brim_radius     = 6.5f;
		constexpr float k_crown_base      = 5.f;
		constexpr float k_crown_top       = 4.2f;
		constexpr float k_crown_height    = 3.f;
		constexpr float k_brim_droop      = 1.5f;
		constexpr float k_dome_height     = 1.8f;
		constexpr int k_crown_stitches    = 2;
		constexpr int k_brim_stitches     = 4;
		constexpr float k_dash_on         = 3.f;
		constexpr float k_dash_off        = 3.f;
		constexpr int k_arc_steps         = 16;

		const Vector3D junction  = origin;
		const Vector3D crown_top = junction + up * k_crown_height;
		const Vector3D brim_edge = junction - up * k_brim_droop;

		const auto ring_dashed = [ & ]( const ImVec2* pts, const int count, const ImU32 color, const float thickness ) {
			float accum  = 0.f;
			bool drawing = true;
			for ( int i = 0; i < count; ++i ) {
				const ImVec2& p = pts[ i ];
				const ImVec2& q = pts[ ( i + 1 ) % count ];
				const float dx = q.x - p.x, dy = q.y - p.y;
				const float seg_len = std::sqrt( dx * dx + dy * dy );
				if ( seg_len < 0.001f )
					continue;
				float t_start = 0.f;
				while ( t_start < 1.f ) {
					const float budget = drawing ? k_dash_on : k_dash_off;
					const float t_end  = std::min( t_start + ( budget - accum ) / seg_len, 1.f );
					if ( drawing )
						line( ImVec2( p.x + dx * t_start, p.y + dy * t_start ), ImVec2( p.x + dx * t_end, p.y + dy * t_end ), color, thickness, false );
					accum += ( t_end - t_start ) * seg_len;
					if ( accum >= budget - 0.01f ) {
						drawing = !drawing;
						accum   = 0.f;
					}
					t_start = t_end;
				}
			}
		};
		const auto extremes = [ ]( const ImVec2* pts, const int count, int& left, int& right_index ) {
			float min_x = std::numeric_limits< float >::max( ), max_x = std::numeric_limits< float >::lowest( );
			left = right_index = 0;
			for ( int i = 0; i < count; ++i ) {
				if ( pts[ i ].x < min_x ) {
					min_x = pts[ i ].x;
					left  = i;
				}
				if ( pts[ i ].x > max_x ) {
					max_x       = pts[ i ].x;
					right_index = i;
				}
			}
		};

		ImVec2 brim_pts[ k_segments ], junction_pts[ k_segments ], top_pts[ k_segments ];
		if ( !project_ring( brim_edge, k_brim_radius, brim_pts, k_segments ) || !project_ring( junction, k_crown_base, junction_pts, k_segments ) ||
		     !project_ring( crown_top, k_crown_top, top_pts, k_segments ) )
			return;
		ImVec2 pole{ };
		if ( !n_hud::world_to_screen( crown_top + up * k_dome_height, pole ) )
			return;

		int brim_l = 0, brim_r = 0, junc_l = 0, junc_r = 0, top_l = 0, top_r = 0;
		extremes( brim_pts, k_segments, brim_l, brim_r );
		extremes( junction_pts, k_segments, junc_l, junc_r );
		extremes( top_pts, k_segments, top_l, top_r );

		ImVec2 arc_left[ k_arc_steps + 1 ], arc_right[ k_arc_steps + 1 ];
		const float left_azimuth  = static_cast< float >( top_l ) / k_segments * 2.f * k_pi;
		const float right_azimuth = static_cast< float >( top_r ) / k_segments * 2.f * k_pi;
		for ( int i = 0; i <= k_arc_steps; ++i ) {
			const float phi = static_cast< float >( i ) / k_arc_steps * ( k_pi * 0.5f );
			const float r   = k_crown_top * std::cos( phi );
			const Vector3D c = crown_top + up * ( std::sin( phi ) * k_dome_height );
			if ( !n_hud::world_to_screen( ring_point( c, r, left_azimuth ), arc_left[ i ] ) ||
			     !n_hud::world_to_screen( ring_point( c, r, right_azimuth ), arc_right[ i ] ) )
				return;
		}

		const ImU32 col = primary.get_u32( );
		if ( glow ) {
			const ImU32 glow_col = primary.get_u32( strength );
			ring( brim_pts, k_segments, glow_col, 3.f, true );
			for ( int i = 0; i < k_arc_steps; ++i ) {
				line( arc_left[ i ], arc_left[ i + 1 ], glow_col, 3.f, true );
				line( arc_right[ i ], arc_right[ i + 1 ], glow_col, 3.f, true );
			}
		}

		ring( brim_pts, k_segments, col, 1.4f, false );
		ring( junction_pts, k_segments, col, 1.2f, false );
		line( brim_pts[ brim_l ], junction_pts[ junc_l ], col, 1.4f, false );
		line( brim_pts[ brim_r ], junction_pts[ junc_r ], col, 1.4f, false );
		line( junction_pts[ junc_l ], top_pts[ top_l ], col, 1.2f, false );
		line( junction_pts[ junc_r ], top_pts[ top_r ], col, 1.2f, false );
		for ( int i = 0; i < k_arc_steps; ++i ) {
			line( arc_left[ i ], arc_left[ i + 1 ], col, 1.2f, false );
			line( arc_right[ i ], arc_right[ i + 1 ], col, 1.2f, false );
		}

		const ImU32 stitch = secondary.get_u32( 0.7f );
		ImVec2 stitch_ring[ k_segments ];
		for ( int s = 1; s <= k_crown_stitches; ++s ) {
			const float t = static_cast< float >( s ) / ( k_crown_stitches + 1 );
			if ( project_ring( junction + ( crown_top - junction ) * t, k_crown_base + ( k_crown_top - k_crown_base ) * t, stitch_ring, k_segments ) )
				ring_dashed( stitch_ring, k_segments, stitch, 0.6f );
		}
		for ( int s = 1; s <= k_brim_stitches; ++s ) {
			const float t = static_cast< float >( s ) / ( k_brim_stitches + 1 );
			if ( project_ring( junction + ( brim_edge - junction ) * t, k_crown_base + ( k_brim_radius - k_crown_base ) * t, stitch_ring, k_segments ) )
				ring_dashed( stitch_ring, k_segments, stitch, 0.6f );
		}
	}

	/* ---- scope overlay: velocity's own inaccuracy model ( move + air + turning + penalty ) -> reticle px ---- */
	float scope_spread_px( C_CSPlayerPawn* pawn )
	{
		struct offsets_t {
			std::uint32_t subclass, mode, penalty, turning, max_speed, inacc_move, jump_initial, jump_apex, walking;
			bool ok;
		};
		static const offsets_t o = [ ] {
			offsets_t r{ };
			r.subclass     = SchemaManager::FindOffsetIn( "C_BaseEntity", "m_nSubclassID" );
			r.mode         = offset_in( "C_CSWeaponBase", nullptr, "m_weaponMode" );
			r.penalty      = offset_in( "C_CSWeaponBase", nullptr, "m_fAccuracyPenalty" );
			r.turning      = offset_in( "C_CSWeaponBase", nullptr, "m_flTurningInaccuracy" );
			r.max_speed    = offset_in( "CCSWeaponBaseVData", nullptr, "m_flMaxSpeed" );
			r.inacc_move   = offset_in( "CCSWeaponBaseVData", nullptr, "m_flInaccuracyMove" );
			r.jump_initial = offset_in( "CCSWeaponBaseVData", nullptr, "m_flInaccuracyJumpInitial" );
			r.jump_apex    = offset_in( "CCSWeaponBaseVData", nullptr, "m_flInaccuracyJumpApex" );
			r.walking      = offset_in( "C_CSPlayerPawn", "C_CSPlayerPawnBase", "m_bIsWalking" );
			r.ok = r.subclass && r.mode && r.penalty && r.turning && r.max_speed && r.inacc_move && r.jump_initial && r.jump_apex && r.walking;
			if ( r.ok ) {
				MESSAGE_INFO( "[vp_hud] scope overlay: spread fields ok ( mode %#x penalty %#x turning %#x vdata max speed %#x )", r.mode, r.penalty, r.turning,
				              r.max_speed );
			} else {
				MESSAGE_ERROR( "[vp_hud] scope overlay: spread field missing ( subclass %#x mode %#x penalty %#x turning %#x maxspd %#x move %#x jump %#x/%#x "
				               "walking %#x ), gap = setting only",
				               r.subclass, r.mode, r.penalty, r.turning, r.max_speed, r.inacc_move, r.jump_initial, r.jump_apex, r.walking );
			}
			return r;
		}( );
		if ( !o.ok )
			return 0.f;

		CPlayer_WeaponServices* const services = pawn->GetWeaponServices( );
		C_BaseEntity* const weapon             = services ? EntitySystem::GetEntityByHandle( services->GetWeaponHandle( ) ) : nullptr;
		if ( !weapon )
			return 0.f;
		const auto* const w = reinterpret_cast< const std::uint8_t* >( weapon );
		const auto* const vdata = *reinterpret_cast< const std::uint8_t* const* >( w + o.subclass + 8 );
		const std::uint32_t vdata_end = std::max( { o.max_speed + 8, o.inacc_move + 8, o.jump_initial + 4, o.jump_apex + 4 } );
		if ( !vdata || IsBadReadPtr( vdata, vdata_end ) )
			return 0.f;

		const int mode               = *reinterpret_cast< const int* >( w + o.mode );
		const float penalty          = *reinterpret_cast< const float* >( w + o.penalty );
		const float turning          = *reinterpret_cast< const float* >( w + o.turning );
		const float* const max_speed = reinterpret_cast< const float* >( vdata + o.max_speed );
		const float* const move      = reinterpret_cast< const float* >( vdata + o.inacc_move );
		const float jump_initial     = *reinterpret_cast< const float* >( vdata + o.jump_initial );
		const float jump_apex        = *reinterpret_cast< const float* >( vdata + o.jump_apex );

		const float speed_max  = mode ? max_speed[ 1 ] : max_speed[ 0 ];
		const float move_inacc = mode ? move[ 1 ] : move[ 0 ];

		const Vector3D vel   = pawn->GetAbsVelocity( );
		const float speed    = std::sqrt( vel.x * vel.x + vel.y * vel.y );
		const bool on_ground = ( pawn->GetFlags( ) & 1 ) != 0;
		const bool walking   = *reinterpret_cast< const bool* >( reinterpret_cast< const std::uint8_t* >( pawn ) + o.walking );

		const float edge0 = speed_max * 0.34f, edge1 = speed_max * 0.95f;
		float move_factor = edge0 == edge1 ? ( speed >= edge1 ? 1.f : 0.f ) : std::clamp( ( speed - edge0 ) / ( edge1 - edge0 ), 0.f, 1.f );
		float move_term   = 0.f;
		if ( move_factor > 0.f ) {
			if ( !walking )
				move_factor = std::pow( move_factor, 0.25f );
			move_term = move_factor * move_inacc;
		}

		float air_term = 0.f;
		if ( !on_ground ) {
			float impulse = std::strtof( n_view::convar_string( "sv_jump_impulse" ).c_str( ), nullptr );
			if ( !( impulse > 0.f ) )
				impulse = 301.993377f;
			const float sqrt_threshold = std::sqrt( std::fabs( impulse ) );
			const float sqrt_vertical  = std::sqrt( std::fabs( vel.z ) );
			const float lo             = sqrt_threshold * 0.25f;
			if ( lo == sqrt_threshold )
				air_term = sqrt_vertical >= sqrt_threshold ? jump_initial : jump_apex;
			else
				air_term = jump_apex + ( sqrt_vertical - lo ) / ( sqrt_threshold - lo ) * ( jump_initial - jump_apex );
			air_term = std::clamp( air_term, 0.f, jump_initial * 2.f );
		}

		const float inaccuracy = std::min( 1.f, turning + move_term + air_term + penalty );

		/* fov = camera m_iFOV ( zoomed ) or 90, same source as the inaccuracy overlay */
		void** const camera          = n_hud::field< void* >( pawn, "C_BasePlayerPawn", "m_pCameraServices" );
		const std::uint32_t* fov_raw = camera && *camera ? n_hud::field< std::uint32_t >( *camera, "CCSPlayerBase_CameraServices", "m_iFOV" ) : nullptr;
		const float fov              = fov_raw && *fov_raw > 0 && *fov_raw < 180 ? static_cast< float >( *fov_raw ) : 90.f;
		const float px               = inaccuracy * 320.f / std::tan( fov * k_pi / 180.f * 0.5f ) * ( g_ctx.m_height / 480.f );
		return std::isfinite( px ) ? px : 0.f;
	}

	void draw_scope( ImDrawList* list, const snapshot_t& s )
	{
		static float anim = 0.f, smooth = 0.f;
		if ( !GET_VARIABLE( g_variables.m_scope_overlay, bool ) )
			return;

		const float dt = ImGui::GetIO( ).DeltaTime;
		anim           = std::lerp( anim, s.m_scoped ? 1.f : 0.f, std::min( dt * GET_VARIABLE( g_variables.m_scope_overlay_anim_speed, float ), 1.f ) );
		if ( anim < 0.01f )
			return;
		smooth = std::lerp( smooth, s.m_spread_px, std::min( dt * 50.f, 1.f ) );

		const float cx = g_ctx.m_width * 0.5f, cy = g_ctx.m_height * 0.5f;
		const float gap       = std::max( GET_VARIABLE( g_variables.m_scope_overlay_gap, float ), smooth ) + 40.f * ( 1.f - anim );
		const float length    = GET_VARIABLE( g_variables.m_scope_overlay_line_length, float ) * anim;
		const float thickness = GET_VARIABLE( g_variables.m_scope_overlay_thickness, float );
		const bool fade_in    = GET_VARIABLE( g_variables.m_scope_overlay_fade_in, bool );
		const c_color color   = GET_VARIABLE( g_variables.m_scope_overlay_color, c_color );
		const ImU32 solid     = color.get_u32( anim );

		const int first = list->VtxBuffer.Size;
		const auto arms = [ & ]( const ImU32 c, const float t, const bool glow ) {
			stroke( list, ImVec2( cx, cy - gap ), ImVec2( cx, cy - gap - length ), c, t, glow, fade_in );
			stroke( list, ImVec2( cx, cy + gap ), ImVec2( cx, cy + gap + length ), c, t, glow, fade_in );
			stroke( list, ImVec2( cx - gap, cy ), ImVec2( cx - gap - length, cy ), c, t, glow, fade_in );
			stroke( list, ImVec2( cx + gap, cy ), ImVec2( cx + gap + length, cy ), c, t, glow, fade_in );
		};
		if ( GET_VARIABLE( g_variables.m_scope_overlay_glow, bool ) && ( ( solid >> IM_COL32_A_SHIFT ) & 0xFF ) > 0 )
			arms( color.get_u32( anim * std::clamp( GET_VARIABLE( g_variables.m_scope_overlay_glow_strength, float ), 0.f, 1.f ) ), thickness + 0.5f, true );
		arms( solid, thickness, false );

		/* aspect changer: same x widen the stretched world got ( crosshair.cpp ) */
		if ( const float aspect = n_view::overlay_aspect_scale( ); std::fabs( aspect - 1.f ) >= 0.001f )
			for ( int v = first; v < list->VtxBuffer.Size; ++v )
				list->VtxBuffer[ v ].pos.x = cx + ( list->VtxBuffer[ v ].pos.x - cx ) * aspect;
	}

	/* ---- reveal radar: enemy m_entitySpottedState.m_bSpotted = true ( velocity other::do_reveal_radar ) ---- */
	struct spotted_offsets_t {
		std::uint32_t state = 0, spotted = 0, mask = 0;
		bool ok             = false;
	};

	const spotted_offsets_t& spotted_offsets( )
	{
		static const spotted_offsets_t o = [ ] {
			spotted_offsets_t r{ };
			r.state   = offset_in( "C_CSPlayerPawn", "C_CSPlayerPawnBase", "m_entitySpottedState" );
			r.spotted = SchemaManager::FindOffsetIn( "EntitySpottedState_t", "m_bSpotted" );
			r.mask    = SchemaManager::FindOffsetIn( "EntitySpottedState_t", "m_bSpottedByMask" );
			r.ok      = r.state && r.mask > r.spotted;
			if ( r.ok ) {
				MESSAGE_INFO( "[vp_hud] reveal radar: m_entitySpottedState %#x m_bSpotted %#x m_bSpottedByMask %#x", r.state, r.spotted, r.mask );
			} else {
				MESSAGE_ERROR( "[vp_hud] reveal radar: schema missing ( state %#x spotted %#x mask %#x ), off", r.state, r.spotted, r.mask );
			}
			return r;
		}( );
		return o;
	}

	template< class F >
	int for_each_enemy_pawn( F&& fn )
	{
		C_CSPlayerPawn* const local = C_CSPlayerPawn::GetLocalPlayer( );
		if ( !local )
			return 0;
		const int local_team = local->GetTeamNum( );
		int count            = 0;
		for ( int i = 1; i <= 64; ++i ) {
			C_BaseEntity* const entity = EntitySystem::GetEntityByIndex( i );
			if ( !entity || !entity->IsEntityPlayerController( ) )
				continue;
			const bool* const alive = n_hud::field< bool >( entity, "CCSPlayerController", "m_bPawnIsAlive" );
			if ( !alive || !*alive )
				continue;
			C_BaseEntity* const pawn = EntitySystem::GetEntityByHandle( reinterpret_cast< CCSPlayerController* >( entity )->GetPawnHandle( ) );
			if ( !pawn || pawn == reinterpret_cast< C_BaseEntity* >( local ) || pawn->GetTeamNum( ) == local_team )
				continue;
			fn( reinterpret_cast< std::uint8_t* >( pawn ) );
			++count;
		}
		return count;
	}

	bool g_radar_on = false;

	void reveal_radar( const bool off )
	{
		const bool want = !off && GET_VARIABLE( g_variables.m_reveal_radar, bool ) && !GET_VARIABLE( g_variables.m_safe_mode, bool ) && in_game( );
		if ( !want ) {
			if ( g_radar_on && in_game( ) && spotted_offsets( ).ok ) {
				/* hand back the server's answer: spotted by anyone = any mask bit */
				const spotted_offsets_t& o = spotted_offsets( );
				const int n                = for_each_enemy_pawn( [ & ]( std::uint8_t* pawn ) {
                    const auto* mask                = reinterpret_cast< const std::uint32_t* >( pawn + o.state + o.mask );
                    *( pawn + o.state + o.spotted ) = ( mask[ 0 ] | mask[ 1 ] ) != 0;
                } );
				MESSAGE_INFO( "[vp_hud] reveal radar off, %d enemies back on server spotted mask", n );
			}
			g_radar_on = false;
			return;
		}

		const spotted_offsets_t& o = spotted_offsets( );
		if ( !o.ok )
			return;
		const int n = for_each_enemy_pawn( [ & ]( std::uint8_t* pawn ) { *( pawn + o.state + o.spotted ) = 1; } );
		if ( !g_radar_on )
			MESSAGE_INFO( "[vp_hud] reveal radar on ( %d enemies )", n );
		g_radar_on = true;
	}

	/* ---- scoreboard weapons: panorama js on the CSGOHud context ( velocity scoreboard_weapons.cpp ), icon wash = colour option ---- */
	constexpr char k_setup_script[] = R"PANORAMA(
(function () {

	if (typeof SClient !== "undefined") {
		SClient = undefined;
	}

	SClient = (function () {
		var handlers = {};
		return {
			register_handler: function (type, callback) { handlers[type] = callback; },
			receive: function (msg) {
				if (msg && handlers[msg.type]) handlers[msg.type](msg);
			}
		};
	})();

	SWeaponManager = (function () {

		function isValid(panel) {
			return panel && panel.IsValid();
		}

		function getScoreboard() {
			var root = $.GetContextPanel();
			if (!isValid(root)) return null;
			var scoreboard = root.id === "Scoreboard" ? root : root.FindChildTraverse("Scoreboard");
			return isValid(scoreboard) ? scoreboard : null;
		}

		function getRow(sb, xuid, account_id) {
			var keys = [xuid, account_id];
			var prefixes = ["player-", "id-", "id-player-", "player_"];
			for (var i = 0; i < keys.length; ++i) {
				if (!keys[i]) continue;
				for (var j = 0; j < prefixes.length; ++j) {
					var row = sb.FindChildTraverse(prefixes[j] + keys[i]);
					if (isValid(row)) return row;
				}
			}
			return null;
		}

		function getSize(w) {
			var t = w.type, p = w.path;
			if (t === 1) {
				if (p.indexOf("usp_silencer") !== -1) return "42px";
				if (p.indexOf("deagle")       !== -1) return "36px";
				if (p.indexOf("revolver")     !== -1) return "32px";
				if (p.indexOf("tec9")         !== -1) return "36px";
				if (p.indexOf("elite")        !== -1) return "32px";
				return "30px";
			}
			if (t === 2 || t === 3 || t === 4 || t === 5 || t === 6)
				return p.indexOf("mac10") !== -1 ? "30px" : "52px";
			if (t === 9) {
				if (p.indexOf("incgrenade")   !== -1 || p.indexOf("smokegrenade") !== -1) return "14px";
				if (p.indexOf("molotov")      !== -1 || p.indexOf("flashbang")    !== -1) return "16px";
				return "14px";
			}
			if (t === 7)  return "16px";
			if (t === 8)  return "22px";
			if (t === 11) return p.indexOf("healthshot") !== -1 ? "18px" : "14px";
			if (t === 0)  return "46px";
			return "16px";
		}

		function updateWeaponIcon(parent, w, active_path, color) {
			var id   = "wep_" + w.path.replace(/[^a-zA-Z0-9]/g, "_");
			var img  = parent.FindChildTraverse(id);
			if (!isValid(img)) {
				img = $.CreatePanel("Image", parent, id);
			}

			img.style.verticalAlign = "center";
			img.style.margin        = "0px 1px";
			img.scaling    = "stretch-aspect-preserve";

			var finalPath = w.path;
			if (finalPath.indexOf("file://") !== 0) {
				if (finalPath.indexOf("icons/equipment") === -1)
					finalPath = "icons/equipment/" + finalPath;
				if (finalPath.indexOf(".svg") === -1 && finalPath.indexOf(".vsvg") === -1)
					finalPath += ".svg";
				finalPath = "file://{images}/" + finalPath;
			}
			img.SetImage(finalPath);

			var sz           = getSize(w);
			img.style.height = "16px";
			img.style.width  = sz;
			img.style.opacity = (w.path === active_path) ? "1.0" : "0.35";
			if (color) { try { img.style.washColor = color; } catch (e) {} }
			img.style.visibility = "visible";
		}

		function updateNow(xuid, account_id, weapons, active_path, color) {
			var sb = getScoreboard();
			if (!sb) return;

			var row = getRow(sb, xuid, account_id);
			if (!row) return;

			var nameIcons = row.FindChildTraverse("id-sb-name__nameicons");
			if (!isValid(nameIcons)) return;

			var containerId = "custom-weapons-container-" + xuid;
			var container   = nameIcons.FindChildTraverse(containerId);

			if (!weapons || weapons.length === 0) {
				if (isValid(container)) container.style.visibility = "collapse";
				return;
			}

			if (!isValid(container)) {
				container = $.CreatePanel("Panel", nameIcons, containerId);
				container.AddClass("custom-weapons-container");
				container.style.flowChildren     = "right";
				container.style.height           = "20px";
				container.style.width            = "fit-children";
				container.style.padding          = "1px 4px";
				container.style.verticalAlign    = "center";
				container.style.marginLeft       = "3px";
				container.style.backgroundColor  = "rgba(0,0,0,0.35)";
				container.style.borderRadius     = "3px";
				container.style.border           = "1px solid rgba(255,255,255,0.18)";
			}

			var children = container.Children();
			for (var i = 0; i < children.length; ++i) {
				if (isValid(children[i])) children[i].style.visibility = "collapse";
			}

			var primary = [], pistols = [], equip = [];
			weapons.forEach(function (w) {
				if (w.type === 2 || w.type === 3 || w.type === 4 || w.type === 5 || w.type === 6)
					primary.push(w);
				else if (w.type === 1)
					pistols.push(w);
				else
					equip.push(w);
			});

			primary.concat(pistols).concat(equip).forEach(function (w) {
				updateWeaponIcon(container, w, active_path, color);
			});
			container.style.visibility = "visible";
		}

		return {
			update: function (xuid, account_id, weapons, active_path, color) {
				updateNow(xuid, account_id, weapons, active_path, color);
			},

			clear: function () {
				var sb = getScoreboard();
				if (!sb) return;
				var containers = sb.FindChildrenWithClassTraverse("custom-weapons-container");
				for (var i = 0; i < containers.length; ++i) {
					if (isValid(containers[i])) containers[i].style.visibility = "collapse";
				}
			}
		};

	})();

	SClient.register_handler("updateWeapons", function (msg) {
		if (msg && msg.content)
			SWeaponManager.update(msg.content.xuid, msg.content.account_id, msg.content.weapons, msg.content.active_path, msg.content.color);
	});

	SClient.register_handler("clearWeapons", function (msg) {
		if (msg && msg.content)
			SWeaponManager.update(msg.content.xuid, msg.content.account_id, [], "", "");
	});

})();
)PANORAMA";

	constexpr std::uint64_t k_steam_id_base = 76561197960265728ull;

	struct weapon_entry_t {
		std::string m_name{ };
		int m_type = 0;
		bool operator==( const weapon_entry_t& ) const = default;
	};

	struct player_weapons_t {
		std::vector< weapon_entry_t > m_weapons{ };
		std::string m_active{ }, m_color{ };
		bool operator==( const player_weapons_t& ) const = default;
	};

	struct owned_item_t {
		C_BaseEntity* m_owner = nullptr;
		C_BaseEntity* m_item  = nullptr;
	};

	struct scoreboard_t {
		std::map< std::uint64_t, player_weapons_t > m_cache{ };
		bool m_injected = false, m_open = false;
		int m_throttle = 0, m_init_throttle = 0;
		void* m_root = nullptr;
	} g_sb;

	void sb_reset( )
	{
		g_sb.m_injected = false;
		g_sb.m_open     = false;
		g_sb.m_cache.clear( );
		g_sb.m_throttle = g_sb.m_init_throttle = 0;
		g_sb.m_root     = nullptr;
	}

	/* velocity run_script: hud panel changed since setup = setup gone, inject again */
	bool sb_run( const std::string& script )
	{
		void* const root = n_view::hud_root( );
		if ( !root || root != g_sb.m_root ) {
			g_sb.m_injected = false;
			g_sb.m_root     = nullptr;
			g_sb.m_cache.clear( );
			return false;
		}
		return n_view::run_hud_script_now( script.c_str( ) );
	}

	void sb_try_init( )
	{
		if ( g_sb.m_injected )
			return;
		void* const root = n_view::hud_root( );
		if ( !root ) {
			static bool logged = false;
			if ( !logged ) {
				logged = true;
				MESSAGE_ERROR( "[vp_hud] scoreboard weapons: hud panel not ready ( f_view panorama off? )" );
			}
			return;
		}
		g_sb.m_root = root;
		if ( n_view::run_hud_script_now( k_setup_script ) ) {
			g_sb.m_injected = true;
			MESSAGE_INFO( "[vp_hud] scoreboard weapons: setup script injected ( panel %p )", root );
		}
	}

	void sb_clear_all( )
	{
		if ( !g_sb.m_injected )
			return;
		sb_run( "if(typeof(SWeaponManager)!=='undefined'){SWeaponManager.clear();}" );
		g_sb.m_cache.clear( );
	}

	bool read_weapon( C_BaseEntity* weapon, weapon_entry_t& out )
	{
		static const std::uint32_t subclass = SchemaManager::FindOffsetIn( "C_BaseEntity", "m_nSubclassID" );
		static const std::uint32_t name_off = SchemaManager::FindOffsetIn( "CCSWeaponBaseVData", "m_szName" );
		static const std::uint32_t type_off = SchemaManager::FindOffsetIn( "CCSWeaponBaseVData", "m_WeaponType" );
		if ( !weapon || !subclass || !name_off || !type_off )
			return false;
		const auto* const vdata = *reinterpret_cast< const std::uint8_t* const* >( reinterpret_cast< const std::uint8_t* >( weapon ) + subclass + 8 );
		if ( !vdata || IsBadReadPtr( vdata, std::max( name_off, type_off ) + 8 ) )
			return false;
		const char* const knife = n_skins_econ::knife_class( weapon->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( ) );
		const char* const name  = knife ? knife : *reinterpret_cast< const char* const* >( vdata + name_off );
		if ( !name || IsBadStringPtrA( name, 64 ) || std::strncmp( name, "weapon_", 7 ) )
			return false;
		out.m_name = std::string( name + 7, strnlen( name + 7, 56 ) );
		out.m_type = static_cast< int >( *reinterpret_cast< const std::uint32_t* >( vdata + type_off ) );
		return true;
	}

	/* velocity entities::classify_entity type::item */
	bool is_item_class( const char* cls )
	{
		static constexpr const char* k_items[] = { "C_AK47",        "C_DEagle",           "C_Knife",           "C_C4",
		                                           "C_Item_Healthshot", "C_HEGrenade",     "C_Flashbang",       "C_SmokeGrenade",
		                                           "C_MolotovGrenade",  "C_IncendiaryGrenade", "C_DecoyGrenade" };
		if ( !cls )
			return false;
		if ( !std::strncmp( cls, "C_Weapon", 8 ) )
			return true;
		for ( const char* item : k_items )
			if ( !std::strcmp( cls, item ) )
				return true;
		return false;
	}

	std::string hex( const c_color& c )
	{
		char text[ 16 ]{ };
		std::snprintf( text, sizeof( text ), "#%02X%02X%02X%02X", c[ 0 ], c[ 1 ], c[ 2 ], c[ 3 ] );
		return text;
	}

	void sb_send_player( C_BaseEntity* controller, const std::vector< owned_item_t >& items, const std::string& color )
	{
		const std::uint64_t* const steam = n_hud::field< std::uint64_t >( controller, "CBasePlayerController", "m_steamID" );
		if ( !steam || *steam < k_steam_id_base )
			return;
		const std::uint64_t steamid = *steam;

		C_BaseEntity* const pawn = EntitySystem::GetEntityByHandle( reinterpret_cast< CCSPlayerController* >( controller )->GetPawnHandle( ) );

		player_weapons_t state{ };
		state.m_color = color;
		if ( pawn && pawn->GetHealth( ) > 0 ) {
			CPlayer_WeaponServices* const services = reinterpret_cast< C_CSPlayerPawn* >( pawn )->GetWeaponServices( );
			weapon_entry_t active{ };
			if ( services && read_weapon( EntitySystem::GetEntityByHandle( services->GetWeaponHandle( ) ), active ) )
				state.m_active = active.m_name;

			/* enemy m_hMyWeapons is not reliably filled: collect by weapon owner instead ( velocity ) */
			for ( const owned_item_t& item : items ) {
				weapon_entry_t entry{ };
				if ( item.m_owner == pawn && read_weapon( item.m_item, entry ) )
					state.m_weapons.push_back( std::move( entry ) );
			}
		}

		if ( g_sb.m_throttle == 8 )
			MESSAGE_INFO( "[vp_hud] scoreboard weapons: xuid %llu collected %d", steamid, static_cast< int >( state.m_weapons.size( ) ) );

		const auto it = g_sb.m_cache.find( steamid );
		if ( it != g_sb.m_cache.end( ) && it->second == state )
			return;

		const std::uint64_t account_id = steamid - k_steam_id_base;
		if ( state.m_weapons.empty( ) ) {
			const std::string script = std::format(
				R"(if(typeof(SClient)!=='undefined'){{SClient.receive({{type:"clearWeapons",content:{{xuid:"{}",account_id:"{}"}}}});}})", steamid, account_id );
			if ( sb_run( script ) )
				g_sb.m_cache[ steamid ] = state;
			return;
		}

		const auto sort_key = [ ]( const int type ) { return type >= 2 && type <= 6 ? 0 : type == 1 ? 1 : 2; };
		std::stable_sort( state.m_weapons.begin( ), state.m_weapons.end( ),
		                  [ & ]( const weapon_entry_t& a, const weapon_entry_t& b ) { return sort_key( a.m_type ) < sort_key( b.m_type ); } );

		std::string weapons_json = "[";
		for ( std::size_t i = 0; i < state.m_weapons.size( ); ++i ) {
			weapons_json += std::format( R"({{path:"{}",type:{}}})", state.m_weapons[ i ].m_name, state.m_weapons[ i ].m_type );
			if ( i + 1 < state.m_weapons.size( ) )
				weapons_json += ",";
		}
		weapons_json += "]";

		const std::string script = std::format(
			R"(if(typeof(SClient)!=='undefined'){{SClient.receive({{type:"updateWeapons",content:{{xuid:"{}",account_id:"{}",weapons:{},active_path:"{}",color:"{}"}}}});}})",
			steamid, account_id, weapons_json, state.m_active, color );
		if ( sb_run( script ) )
			g_sb.m_cache[ steamid ] = std::move( state );
	}

	void scoreboard_frame( const bool off )
	{
		if ( off || !GET_VARIABLE( g_variables.m_scoreboard_weapons, bool ) ) {
			if ( g_sb.m_injected ) {
				sb_clear_all( );
				g_sb.m_injected = false;
			}
			g_sb.m_open = false;
			g_sb.m_cache.clear( );
			return;
		}

		/* velocity on_level_change */
		if ( !in_game( ) ) {
			if ( g_sb.m_root )
				MESSAGE_INFO( "[vp_hud] scoreboard weapons: left game, state reset" );
			sb_reset( );
			return;
		}
		if ( !C_CSPlayerPawn::GetLocalPlayer( ) || !CCSPlayerController::GetLocalPlayer( ) )
			return;

		const bool open = ( GetAsyncKeyState( VK_TAB ) & 0x8000 ) != 0;
		if ( !open ) {
			if ( g_sb.m_open && g_sb.m_injected )
				sb_clear_all( );
			g_sb.m_open = false;
			return;
		}

		if ( !g_sb.m_open ) {
			g_sb.m_open = true;
			g_sb.m_cache.clear( );
			g_sb.m_throttle = 0;
			sb_try_init( );
		}

		if ( !g_sb.m_injected ) {
			if ( ++g_sb.m_init_throttle % 30 == 0 )
				sb_try_init( );
			if ( !g_sb.m_injected )
				return;
		}

		++g_sb.m_throttle;
		if ( g_sb.m_throttle % 8 != 0 )
			return;
		if ( g_sb.m_throttle % 64 == 0 )
			g_sb.m_cache.clear( );

		std::vector< owned_item_t > items{ };
		static const std::uint32_t owner_off = SchemaManager::FindOffsetIn( "C_BaseEntity", "m_hOwnerEntity" );
		for ( int i = EntitySystem::NextEntityIndex( 64 ); owner_off && i >= 0; i = EntitySystem::NextEntityIndex( i ) ) {
			C_BaseEntity* const entity = EntitySystem::GetEntityByIndex( i );
			CSchemaClassBinding* const binding = entity ? entity->GetSchemaClassBinding( ) : nullptr;
			if ( !binding || !is_item_class( binding->szName ) )
				continue;
			const std::uint32_t owner = *reinterpret_cast< const std::uint32_t* >( reinterpret_cast< const std::uint8_t* >( entity ) + owner_off );
			if ( C_BaseEntity* const owner_entity = n_hud::from_handle( owner ) )
				items.push_back( { owner_entity, entity } );
		}

		int players = 0;
		const std::string color = hex( GET_VARIABLE( g_variables.m_scoreboard_weapons_color, c_color ) );
		for ( int i = 1; i <= 64; ++i ) {
			C_BaseEntity* const entity = EntitySystem::GetEntityByIndex( i );
			if ( !entity || !entity->IsEntityPlayerController( ) )
				continue;
			++players;
			sb_send_player( entity, items, color );
		}
		if ( g_sb.m_throttle == 8 )
			MESSAGE_INFO( "[vp_hud] scoreboard weapons: scoreboard opened, players %d weapon entities %d", players, static_cast< int >( items.size( ) ) );
	}
}

void n_vp_hud::on_frame_stage( const int stage )
{
	if ( g_ctx.m_unloading ) {
		reveal_radar( true );
		scoreboard_frame( true );
		return;
	}
	if ( stage != 7 )
		return;
	reveal_radar( false );
	scoreboard_frame( false );
}

void n_vp_hud::on_paint( )
{
	snapshot_t s{ };
	if ( !g_ctx.m_unloading && in_game( ) ) {
		C_CSPlayerPawn* const pawn = C_CSPlayerPawn::GetLocalPlayer( );
		if ( pawn && pawn->GetHealth( ) > 0 ) {
			s.m_alive = true;
			if ( const bool* scoped = n_hud::field< bool >( pawn, "C_CSPlayerPawn", "m_bIsScoped" ) )
				s.m_scoped = *scoped;
			if ( GET_VARIABLE( g_variables.m_scope_overlay, bool ) )
				s.m_spread_px = scope_spread_px( pawn );
			build_hat( pawn, s.m_hat );
		}
	}

	std::lock_guard lock( g_lock );
	g_snapshot = std::move( s );
}

void n_vp_hud::on_render( )
{
	if ( g_ctx.m_unloading )
		return;

	snapshot_t s{ };
	{
		std::lock_guard lock( g_lock );
		s = g_snapshot;
	}
	if ( !s.m_alive )
		return;

	ImDrawList* const list = ImGui::GetBackgroundDrawList( );
	draw_scope( list, s );

	for ( const seg_t& seg : s.m_hat )
		if ( seg.m_glow )
			stroke( list, seg.m_a, seg.m_b, seg.m_color, seg.m_thickness, true, false );
	for ( const seg_t& seg : s.m_hat )
		if ( !seg.m_glow )
			stroke( list, seg.m_a, seg.m_b, seg.m_color, seg.m_thickness, false, false );
}
