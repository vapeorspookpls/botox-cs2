#define NOMINMAX
#include "aimbot.h"
#include "aim_step.h"
#include "hit_chance.h"
#include "grenade_aim.h"
#include "../../cache/cache.h"
#include "../../config/variables.h"
#include "../../menu/menu.h"
#include "../../menu/menu_deps.h"
#include "../esp/esp.h"
#include "../prediction/prediction.h"
#include "../view/view.h"
#include "../../../ext/imgui/imgui.h"
#include "../../../valve/classes/classes.h"
#include "../../../valve/functions/bone_system.h"
#include "../../../valve/functions/entity_system.h"
#include "../../../valve/functions/trace_manager.h"
#include "../../../valve/interfaces/global_vars.h"
#include "../../../valve/interfaces/interfaces.h"
#include "../../../valve/math/math.h"
#include "../../../valve/structs/c_user_cmd.h"

#include <Windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
	constexpr float k_pi  = 3.14159265358979323846f;
	constexpr float k_rad = k_pi / 180.f;
	constexpr float k_deg = 180.f / k_pi;

	bool key_active( const key_bind_t& bind )
	{
		DWORD process = 0;
		GetWindowThreadProcessId( GetForegroundWindow( ), &process );
		const bool focused = process == GetCurrentProcessId( );
		const bool blocked = g_menu.m_opened || !focused;
		const auto down    = [ & ]( const int key ) { return key > 0 && key < 256 && focused && ( GetAsyncKeyState( key ) & 0x8000 ) != 0; };

		switch ( bind.m_key_style ) {
		case 0: return !g_menu.m_opened;
		case 1: return down( bind.m_key ) && !blocked;
		case 2: {
			struct toggle_t {
				bool was_down = false, on = false;
			};
			static std::unordered_map< const key_bind_t*, toggle_t > toggles; // one per bind, aim and trigger shared it before
			auto& [ was_down, on ] = toggles[ &bind ];
			const bool is_down     = down( bind.m_key );
			if ( was_down && !is_down && !blocked )
				on = !on;
			was_down = is_down;
			return on && !g_menu.m_opened;
		}
		default: return false;
		}
	}

	template< typename T >
	T read_schema( const void* base, const char* cls, const char* field, const T fallback = T{ } )
	{
		if ( !base )
			return fallback;
		const std::uint32_t off = SchemaManager::GetOffset( cls, field );
		if ( !off )
			return fallback;
		return *reinterpret_cast< const T* >( reinterpret_cast< std::uintptr_t >( base ) + off );
	}

	float normalize_yaw( float y )
	{
		while ( y > 180.f )
			y -= 360.f;
		while ( y < -180.f )
			y += 360.f;
		return y;
	}

	Vector3D normalize_angles( Vector3D a )
	{
		a.x = std::clamp( a.x, -89.f, 89.f );
		a.y = normalize_yaw( a.y );
		a.z = 0.f;
		return a;
	}

	float angle_fov( const Vector3D& view, const Vector3D& target )
	{
		const float dp = std::clamp( view.x - target.x, -89.f, 89.f );
		const float dy = normalize_yaw( view.y - target.y );
		return std::sqrt( dp * dp + dy * dy );
	}

	void angle_vectors( const Vector3D& ang, Vector3D& fwd )
	{
		const float sp = std::sin( ang.x * k_rad ), cp = std::cos( ang.x * k_rad );
		const float sy = std::sin( ang.y * k_rad ), cy = std::cos( ang.y * k_rad );
		fwd = Vector3D( cp * cy, cp * sy, -sp );
	}

	bool safe_bone_pos( C_CSPlayerPawn* pawn, const int bone_idx, Vector3D& out )
	{
		if ( !pawn )
			return false;
		__try {
			CGameSceneNode* node = pawn->GetSceneNode( );
			if ( !node )
				return false;
			CBoneData* bones = node->GetModelState( ).GetBoneData;
			if ( !bones )
				return false;
			out = bones[ bone_idx ].position;
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool is_visible( C_CSPlayerPawn* local_pawn, C_CSPlayerPawn* target_pawn, const Vector3D& from, const Vector3D& to )
	{
		CRay ray{ };
		CTraceFilter filter{ local_pawn, MASK_SHOT, 3, 15 };
		CGameTrace trace{ };
		__try {
			if ( !TraceManager::TraceShape( from, to, &ray, &filter, &trace ) )
				return true;
			return trace.Fraction > 0.97f || trace.Entity == target_pawn;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	// first thing a bullet along ang hits ( spread ignored ), null on miss / fault
	decltype( CGameTrace{ }.Entity ) trace_shot( C_CSPlayerPawn* local_pawn, const Vector3D& start, const Vector3D& ang )
	{
		Vector3D fwd{ };
		angle_vectors( normalize_angles( ang ), fwd );
		CRay ray{ };
		CTraceFilter filter{ local_pawn, MASK_SHOT, 3, 15 };
		CGameTrace trace{ };
		__try {
			if ( TraceManager::TraceShape( start, start + fwd * 8192.f, &ray, &filter, &trace ) )
				return trace.Entity;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
		return nullptr;
	}

	bool is_sniper( const std::uint16_t def_idx )
	{
		return def_idx == 9 || def_idx == 11 || def_idx == 38 || def_idx == 40; // awp, g3sg1, scar20, ssg08
	}

	bool is_non_gun( const std::uint16_t def_idx )
	{
		return def_idx == 0 || ( def_idx >= 41 && def_idx <= 49 ) || def_idx == 57 || def_idx == 59 || def_idx >= 500;
	}

	// botox csgo weapon_group, order = m_aimbot_class_*: pistol, heavy pistol, rifle, smg, sniper, scout, heavy; -1 = general
	int weapon_class( const std::uint16_t def_idx )
	{
		switch ( def_idx ) {
		case 4: case 2: case 36: case 30: case 63: case 61: case 32: case 3: return 0;   // glock elite p250 tec9 cz75 usp p2000 fiveseven
		case 1: case 64: return 1;                                                         // deagle revolver
		case 7: case 8: case 10: case 13: case 16: case 60: case 39: return 2;             // ak aug famas galil m4a4 m4a1s sg553
		case 17: case 33: case 24: case 19: case 26: case 34: case 23: return 3;           // mac10 mp7 ump p90 bizon mp9 mp5sd
		case 9: case 11: case 38: return 4;                                                // awp g3sg1 scar20
		case 40: return 5;                                                                 // ssg08
		case 35: case 25: case 29: case 14: case 28: case 27: return 6;                    // nova xm sawedoff m249 negev mag7
		default: return -1;
		}
	}

	struct aim_settings_t {
		float fov, smooth, rcs_scale;
		std::uint32_t hitboxes; // bit per slot: head, neck, chest, stomach
	};

	std::uint32_t hitbox_mask( const std::vector< bool >& v, const std::size_t base )
	{
		std::uint32_t m = 0;
		for ( std::size_t s = 0; s < 4 && base + s < v.size( ); ++s )
			if ( v[ base + s ] )
				m |= 1u << s;
		return m;
	}

	aim_settings_t weapon_settings( const std::uint16_t def_idx )
	{
		const int c = weapon_class( def_idx );
		if ( c >= 0 && GET_VARIABLE( g_variables.m_aimbot_class_override, std::vector< bool > )[ c ] )
			return { GET_VARIABLE( g_variables.m_aimbot_class_fov, std::vector< float > )[ c ],
			         GET_VARIABLE( g_variables.m_aimbot_class_smooth, std::vector< float > )[ c ],
			         GET_VARIABLE( g_variables.m_aimbot_class_rcs_scale, std::vector< float > )[ c ],
			         hitbox_mask( GET_VARIABLE( g_variables.m_aimbot_class_hitboxes, std::vector< bool > ), static_cast< std::size_t >( c ) * 7 ) };
		return { GET_VARIABLE( g_variables.m_aimbot_fov, float ), GET_VARIABLE( g_variables.m_aimbot_smooth, float ),
		         GET_VARIABLE( g_variables.m_aimbot_rcs, bool ) ? GET_VARIABLE( g_variables.m_aimbot_rcs_scale, float ) : 0.f,
		         hitbox_mask( GET_VARIABLE( g_variables.m_aimbot_hitboxes, std::vector< bool > ), 0 ) };
	}

	std::atomic< float > g_draw_fov{ 0.f }; // createmove -> render thread

	template< typename F >
	bool seh_punch( F fn, void* svc, Vector3D& out )
	{
		__try {
			fn( svc, &out, false );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	Vector3D get_aim_punch( C_CSPlayerPawn* pawn )
	{
		if ( !pawn )
			return { };

		if ( void* svc = read_schema< void* >( pawn, "C_CSPlayerPawn", "m_pAimPunchServices" ) ) {
			// Mori: native eval adds decay + interp, base angles alone go stale between taps; flag true doubles, raw kept for rcs scale
			using fn_punch_t     = Vector3D*( __fastcall* )( void*, Vector3D*, bool );
			static auto fn_punch = reinterpret_cast< fn_punch_t >(
				Utils::Memory::SignatureScan( "client.dll", "48 8B C4 48 89 58 10 48 89 68 18 48 89 70 20 57 48 83 EC 70 48 8B EA 41 0F B6 F0 48 8D 50 08" ) );
			static const bool layout_ok = SchemaManager::GetOffset( "CCSPlayer_AimPunchServices", "m_predictableBaseTick" ) == 0x48 &&
			                              SchemaManager::GetOffset( "CCSPlayer_AimPunchServices", "m_predictableBaseAngle" ) == 0x50 &&
			                              SchemaManager::GetOffset( "CCSPlayer_AimPunchServices", "m_unpredictableBaseAngle" ) == 0xa4;
			Vector3D v{ };
			if ( fn_punch && layout_ok && seh_punch( fn_punch, svc, v ) && std::isfinite( v.x ) && std::isfinite( v.y ) && std::abs( v.x ) < 90.f &&
			     std::abs( v.y ) < 90.f )
				return Vector3D( v.x, v.y, 0.f );
			const Vector3D pred   = read_schema< Vector3D >( svc, "CCSPlayer_AimPunchServices", "m_predictableBaseAngle" );
			const Vector3D unpred = read_schema< Vector3D >( svc, "CCSPlayer_AimPunchServices", "m_unpredictableBaseAngle" );
			return pred + unpred;
		}
		return read_schema< Vector3D >( pawn, "C_CSPlayerPawn", "m_aimPunchAngle" );
	}

	// aim tracking, cleared when the aim key / weapon stops aiming
	int g_aim_target  = -1;
	int g_aim_pending = -1;
	std::chrono::steady_clock::time_point g_aim_pending_since{ }, g_aim_last_step{ };

	// smooth 1: the angle your shot left with, kept for every later pass of its cmd
	n_aim_step::shot_hold_t g_shot{ };

	// every sample, the shot reads the one it started in
	void write_history( CUserCmd* cmd, const Vector3D& ang )
	{
		auto& hist = cmd->CSGOUserCmd.InputHistoryEntry;
		for ( int i = 0; hist.pRep && i < hist.nCurrentSize; ++i )
			if ( auto* entry = hist.pRep->tElements[ i ]; entry && entry->ViewAngles ) {
				entry->ViewAngles->Angle = ang;
				entry->SetBits( INPUT_HISTORY_BITS_VIEWANGLES );
			}
	}

	// true once per fresh click, first 64 for the log
	bool log_click( CUserCmd* cmd )
	{
		static std::uint32_t s_cmd = 0;
		static int s_count         = 0;
		if ( !cmd->IsHeld( IN_ATTACK ) || !( cmd->ButtonState.ValueChanged & IN_ATTACK ) || s_cmd == cmd->CommandNumber )
			return false;
		s_cmd = cmd->CommandNumber;
		return ++s_count <= 64;
	}

	// one roll per cmd: the 2-5 passes of it share the same flick
	struct flick_roll_t {
		std::uint32_t cmd = 0;
		float share = 1.f, pitch = 1.f, yaw = 1.f, over = 1.f;
	} g_roll{ };

	void roll_flick( const std::uint32_t cmd )
	{
		if ( g_roll.cmd == cmd )
			return;
		static std::mt19937 rng{ std::random_device{ }( ) };
		const auto normal = [ & ]( const float mean, const float dev, const float lo, const float hi ) {
			return std::clamp( std::normal_distribution< float >{ mean, dev }( rng ), lo, hi );
		};
		g_roll.cmd   = cmd;
		g_roll.share = normal( 1.f, 0.06f, 0.85f, 1.15f );
		g_roll.pitch = normal( 1.f, 0.02f, 0.95f, 1.05f );
		g_roll.yaw   = normal( 0.97f, 0.03f, 0.90f, 1.04f );
		g_roll.over  = std::uniform_real_distribution< float >{ 0.f, 1.f }( rng ) < 0.15f ? normal( 1.2f, 0.08f, 1.05f, 1.4f ) : 1.f;
	}

	void reset_aim_tracking( )
	{
		g_aim_target = g_aim_pending = -1;
		g_aim_last_step              = { };
	}

	std::chrono::steady_clock::time_point g_trigger_first_hit{ };
	int g_trigger_target = -1; // pawn the delay runs on
	n_aim_step::shot_hold_t g_trigger_shot{ };

	void reset_trigger( )
	{
		g_trigger_target = -1;
		g_trigger_shot   = { };
	}

	n_hit_chance::vec to_vec( const Vector3D& v ) { return { v.x, v.y, v.z }; }

	// menu slot of a hitgroup: head, chest + neck, stomach, arms, legs; -1 = gear and such
	int trigger_slot( const int group )
	{
		switch ( group ) {
		case 1: return 0;
		case 2: case 8: return 1;
		case 3: return 2;
		case 4: case 5: return 3;
		case 6: case 7: return 4;
		default: return -1;
		}
	}

	// pawn handle index the shot would hit right now, -1 = don't shoot
	int trigger_target( C_CSPlayerPawn* local_pawn, CCSPlayerController* local_ctrl, const Vector3D& eye, const Vector3D& shot )
	{
		Vector3D fwd{ };
		angle_vectors( shot, fwd );
		const n_hit_chance::vec origin = to_vec( eye ), dir = to_vec( fwd );
		const auto& slots    = GET_VARIABLE( g_variables.m_triggerbot_hitboxes, std::vector< bool > );
		const bool teammates = GET_VARIABLE( g_variables.m_triggerbot_teammates, bool );

		static std::vector< n_esp::esp_hitbox_t > boxes;
		static std::vector< n_hit_chance::capsule > caps, best_caps;
		C_CSPlayerPawn* best = nullptr;
		int best_id = -1, best_group = 0;
		float best_depth = FLT_MAX;

		for ( const auto& entry : Cache::GetEntitiesFromCache( ) ) {
			if ( !entry.pBaseEntity || std::strcmp( entry.ClassName, "CCSPlayerController" ) != 0 )
				continue;
			auto* ctrl = reinterpret_cast< CCSPlayerController* >( entry.pBaseEntity );
			if ( ctrl == local_ctrl || !ctrl->GetPawnHandle( ).IsValid( ) )
				continue;
			auto* pawn = reinterpret_cast< C_CSPlayerPawn* >( EntitySystem::GetEntityByHandle( ctrl->GetPawnHandle( ) ) );
			if ( !pawn || pawn == local_pawn || pawn->GetHealth( ) <= 0 || ( !teammates && pawn->GetTeamNum( ) == local_pawn->GetTeamNum( ) ) )
				continue;
			CGameSceneNode* node = pawn->GetSceneNode( );
			if ( !node || read_schema< bool >( node, "CGameSceneNode", "m_bDormant", false ) ||
			     read_schema< bool >( pawn, "C_CSPlayerPawn", "m_bGunGameImmunity", false ) )
				continue;

			// hitboxes are read only for bodies near the line
			const Vector3D feet = node->GetAbsOrigin( );
			if ( n_hit_chance::ray_segment_distance_sq( origin, dir, n_hit_chance::k_ray_range, to_vec( feet ), to_vec( feet + Vector3D( 0.f, 0.f, 72.f ) ) ) >
			     64.f * 64.f )
				continue;
			if ( !n_esp::hitbox_capsules( pawn, boxes ) )
				continue;
			caps.clear( );
			for ( const auto& box : boxes )
				caps.push_back( { to_vec( box.a ), to_vec( box.b ), box.radius, box.group } );

			float depth   = 0.f;
			const int hit = n_hit_chance::first_hit( caps.data( ), static_cast< int >( caps.size( ) ), origin, dir, depth );
			if ( hit < 0 || depth >= best_depth )
				continue;
			best       = pawn;
			best_id    = ctrl->GetPawnHandle( ).GetEntryIndex( );
			best_group = caps[ hit ].group;
			best_depth = depth;
			best_caps  = caps;
		}

		const auto wanted = [ & ]( const int group ) {
			const int slot = trigger_slot( group );
			return slot >= 0 && slot < static_cast< int >( slots.size( ) ) && slots[ slot ];
		};
		if ( !best || !wanted( best_group ) )
			return -1;

		const Vector3D point = eye + fwd * best_depth;
		if ( !is_visible( local_pawn, best, eye, point ) ) {
			if ( !GET_VARIABLE( g_variables.m_triggerbot_autowall, bool ) )
				return -1;
			const float dmg = n_esp::wall_damage( local_pawn, eye, point, best_id, best_group );
			if ( dmg <= 0.f || dmg < static_cast< float >( GET_VARIABLE( g_variables.m_triggerbot_min_damage, int ) ) )
				return -1;
		}

		const int need = GET_VARIABLE( g_variables.m_triggerbot_hitchance, int );
		float cone     = 0.f;
		if ( need > 0 && n_view::weapon_cone( Globals::ActiveWeapon, cone ) ) {
			std::erase_if( best_caps, [ & ]( const n_hit_chance::capsule& c ) { return !wanted( c.group ); } );
			constexpr int k_samples = 128;
			float xs[ k_samples ], ys[ k_samples ];
			n_hit_chance::cone( cone, xs, ys, k_samples );
			const float share = n_hit_chance::share( best_caps.data( ), static_cast< int >( best_caps.size( ) ), origin, shot.x, shot.y, xs, ys, k_samples );
			if ( share * 100.f < static_cast< float >( need ) )
				return -1;
		}
		return best_id;
	}

	void press_trigger( CUserCmd* cmd )
	{
		write_history( cmd, Vector3D( g_trigger_shot.pitch, g_trigger_shot.yaw, 0.f ) );
		cmd->SetButton( IN_ATTACK, true );
		cmd->AddSubtickButton( IN_ATTACK, true, 0.f );
	}

	// after the aim step, so it tests the angle the shot leaves with
	void run_triggerbot( C_CSPlayerPawn* local_pawn, CCSPlayerController* local_ctrl, CUserCmd* cmd, const std::uint16_t weapon_def )
	{
		// later passes of a fired cmd: the weapon already reads as shot, press again at the same angle
		if ( g_trigger_shot.holds( cmd->CommandNumber ) ) {
			press_trigger( cmd );
			return;
		}
		if ( !GET_VARIABLE( g_variables.m_triggerbot_enable, bool ) || !key_active( GET_VARIABLE( g_variables.m_triggerbot_key, key_bind_t ) ) ) {
			reset_trigger( );
			return;
		}

		const Vector3D* view = cmd->GetViewAngles( );
		auto* weapon         = Globals::ActiveWeapon;
		if ( !view || !weapon || is_non_gun( weapon_def ) || cmd->IsHeld( IN_ATTACK ) || weapon->GetClip( ) <= 0 )
			return;
		if ( GET_VARIABLE( g_variables.m_triggerbot_scoped_only, bool ) && is_sniper( weapon_def ) &&
		     !read_schema< bool >( local_pawn, "C_CSPlayerPawn", "m_bIsScoped", false ) ) {
			reset_trigger( );
			return;
		}

		const Vector3D shot = normalize_angles( *view + get_aim_punch( local_pawn ) * 2.f );
		const int id        = trigger_target( local_pawn, local_ctrl, Prediction::ShootPosition( cmd ), shot );
		if ( id < 0 ) {
			g_trigger_target = -1;
			return;
		}

		const auto now = std::chrono::steady_clock::now( );
		if ( g_trigger_target != id ) {
			g_trigger_first_hit = now;
			g_trigger_target    = id;
		}
		if ( now - g_trigger_first_hit < std::chrono::milliseconds( GET_VARIABLE( g_variables.m_triggerbot_delay_ms, int ) ) )
			return;
		if ( weapon->GetNextPrimaryAttackTick( ) > static_cast< int >( local_ctrl->GetTickBase( ) ) )
			return;

		g_trigger_shot.take( cmd->CommandNumber, 1.f, true, view->x, view->y );
		press_trigger( cmd );
		static int logged = 0;
		if ( ++logged <= 32 )
			MESSAGE_INFO( "[triggerbot] shot: cmd %u target %d", cmd->CommandNumber, id );
	}
}

void f_aimbot::setup( ) { }
void f_aimbot::shutdown( ) { }
void f_aimbot::on_frame_stage( int ) { }
void f_aimbot::on_override_view( CViewSetup* ) { }
void f_aimbot::on_paint( ) { n_grenade_aim::paint( ); }

void f_aimbot::on_render( ImDrawList* list )
{
	if ( !list || g_ctx.m_unloading || !GET_VARIABLE( g_variables.m_aimbot_enable, bool ) || !GET_VARIABLE( g_variables.m_aimbot_draw_fov, bool ) )
		return;
	if ( !Interfaces::pEngineClient || !Interfaces::pEngineClient->IsInGame( ) )
		return;

	const float fov = g_draw_fov.load( );
	if ( fov <= 0.f || fov >= 90.f )
		return;

	const float sw     = static_cast< float >( g_ctx.m_width );
	const float sh     = static_cast< float >( g_ctx.m_height );
	const float radius = std::tan( fov * 0.5f * k_rad ) / std::tan( 45.f * k_rad ) * ( sh * 0.5f );
	list->AddCircle( ImVec2( sw * 0.5f, sh * 0.5f ), radius, GET_VARIABLE( g_variables.m_aimbot_fov_color, c_color ).get_u32( ), 64, 1.f );
}

// aim step, true = autoshoot wants the press ( on_create_move presses it )
static bool run_aim( CUserCmd* cmd, C_CSPlayerPawn* local_pawn, CCSPlayerController* local_ctrl, const std::uint16_t weapon_def )
{
	const aim_settings_t settings = weapon_settings( weapon_def );
	g_draw_fov.store( Globals::ActiveWeapon && is_non_gun( weapon_def ) ? 0.f : settings.fov );

	if ( !key_active( GET_VARIABLE( g_variables.m_aimbot_key, key_bind_t ) ) || ( Globals::ActiveWeapon && is_non_gun( weapon_def ) ) ) {
		reset_aim_tracking( );
		return false;
	}

	Vector3D* base_view = cmd->GetViewAngles( );
	Vector3D* cam_view  = Interfaces::pCSGOInput ? Interfaces::pCSGOInput->GetViewAngles( ) : nullptr;
	Vector3D* active_view = ( !GET_VARIABLE( g_variables.m_aimbot_silent, bool ) && cam_view ) ? cam_view : base_view;
	if ( !active_view )
		return false;

	const Vector3D local_eye = Prediction::ShootPosition( cmd );
	const Vector3D punch     = get_aim_punch( local_pawn );
	const float rcs_scale    = settings.rcs_scale;
	const Vector3D cur_aim   = normalize_angles( *active_view + punch * rcs_scale );

	const float max_fov      = settings.fov;
	const bool teammates     = GET_VARIABLE( g_variables.m_aimbot_teammates, bool );
	const bool vis_check     = GET_VARIABLE( g_variables.m_aimbot_vis_check, bool );
	const bool autowall      = GET_VARIABLE( g_variables.m_aimbot_autowall, bool );
	const int min_damage     = GET_VARIABLE( g_variables.m_aimbot_min_damage, int );
	const std::uint32_t hitbox_mask = settings.hitboxes;
	const uint8_t local_team = local_pawn->GetTeamNum( );

	// fixed indices shift on agent models with a different skeleton: by-name hitbox centre first, index only as fallback
	static constexpr int k_bones[]              = { BONE_HEAD_0, BONE_NECK_0, BONE_SPINE_3, BONE_SPINE_1 };
	static constexpr const char* k_bone_names[] = { "head_0", "neck_0", "spine_3", "spine_1" };
	static constexpr int k_hitgroups[]          = { 1, 8, 2, 3 }; // head, neck, chest, stomach

	// Mori target switch: keep the tracked pawn while another waits out the delay
	struct cand_t {
		float fov            = FLT_MAX;
		float damage         = -1.f;
		bool kill            = false;
		Vector3D ang         = { };
		C_CSPlayerPawn* pawn = nullptr;
		int id               = -1;
		bool vis             = false;
	};
	int& s_target = g_aim_target;
	cand_t best{ }, tracked{ };
	int blocked = 0; // in fov, behind a wall

	const auto entities = Cache::GetEntitiesFromCache( );
	for ( const auto& entry : entities ) {
		if ( !entry.pBaseEntity || std::strcmp( entry.ClassName, "CCSPlayerController" ) != 0 )
			continue;

		auto* ctrl = reinterpret_cast< CCSPlayerController* >( entry.pBaseEntity );
		if ( ctrl == local_ctrl || !ctrl->GetPawnHandle( ).IsValid( ) )
			continue;

		auto* pawn = reinterpret_cast< C_CSPlayerPawn* >( EntitySystem::GetEntityByHandle( ctrl->GetPawnHandle( ) ) );
		if ( !pawn || pawn == local_pawn || pawn->GetHealth( ) <= 0 )
			continue;
		if ( read_schema< bool >( pawn->GetSceneNode( ), "CGameSceneNode", "m_bDormant", false ) )
			continue;
		if ( !teammates && pawn->GetTeamNum( ) == local_team )
			continue;
		if ( read_schema< bool >( pawn, "C_CSPlayerPawn", "m_bGunGameImmunity", false ) )
			continue;

		Vector3D centers[ 4 ]{ };
		const std::uint32_t have = n_esp::hitbox_centers( pawn, k_bone_names, 4, centers );
		const int id             = ctrl->GetPawnHandle( ).GetEntryIndex( );
		cand_t point{ };

		auto try_bone = [ & ]( const int slot ) {
			Vector3D pos{ };
			if ( have & ( 1u << slot ) )
				pos = centers[ slot ];
			else if ( !safe_bone_pos( pawn, k_bones[ slot ], pos ) )
				return;
			const Vector3D ang = normalize_angles( Math::CalculateAngle( local_eye, pos ) );
			const float fov    = angle_fov( cur_aim, ang );
			// Mori: tracked pawn also stays in when only recoil pushed its compensated angle out
			const bool retain = id == s_target && angle_fov( *active_view, ang ) <= max_fov;
			if ( fov > max_fov && !retain )
				return;
			// botox csgo passes_gate: seen, else autowall + min damage through the wall ( autowall alone also gates )
			const bool vis  = is_visible( local_pawn, pawn, local_eye, pos );
			const float dmg = n_esp::wall_damage( local_pawn, local_eye, pos, id, k_hitgroups[ slot ] );
			if ( ( vis_check || autowall ) && !vis ) {
				++blocked;
				if ( !autowall )
					return;
				if ( dmg <= 0.f || dmg < static_cast< float >( min_damage ) )
					return;
			}
			if ( n_aim_step::better_point( dmg, fov, point.damage, point.fov ) )
				point = { fov, dmg, dmg >= static_cast< float >( pawn->GetHealth( ) ), ang, pawn, id, vis };
		};

		for ( int s = 0; s < 4; ++s )
			if ( hitbox_mask & ( 1u << s ) )
				try_bone( s );

		if ( !point.pawn )
			continue;
		if ( id == s_target )
			tracked = point;
		if ( !best.pawn || n_aim_step::better_target( point.kill, point.damage, point.fov, best.kill, best.damage, best.fov ) )
			best = point;
	}

	const auto now = std::chrono::steady_clock::now( );
	const cand_t* sel = best.pawn ? &best : nullptr;
	if ( best.pawn && s_target >= 0 && best.id != s_target ) {
		if ( g_aim_pending != best.id ) {
			g_aim_pending       = best.id;
			g_aim_pending_since = now;
		}
		const float delay = GET_VARIABLE( g_variables.m_aimbot_no_switch, bool ) ? GET_VARIABLE( g_variables.m_aimbot_switch_delay, float ) : 0.f;
		if ( std::chrono::duration< float >( now - g_aim_pending_since ).count( ) < delay )
			sel = tracked.pawn ? &tracked : nullptr; // old target dead / gone: hold still until the delay ends
	} else
		g_aim_pending = -1;
	if ( sel )
		s_target = sel->id;
	else if ( !best.pawn )
		reset_aim_tracking( );
	const bool found = sel != nullptr;

	static Vector3D s_old_punch{ };
	if ( !found ) {
		if ( log_click( cmd ) )
			MESSAGE_INFO( "[aimbot] click: cmd %u no target, %d points in fov blocked, switch delay %d", cmd->CommandNumber, blocked, best.pawn != nullptr );
		g_aim_last_step = { };
		if ( rcs_scale > 0.f && cmd->IsHeld( IN_ATTACK ) && local_pawn->GetShotsFired( ) > 1 ) {
			const Vector3D delta = ( punch - s_old_punch ) * rcs_scale;
			Vector3D rcs_ang     = normalize_angles( *active_view - delta );
			if ( !GET_VARIABLE( g_variables.m_aimbot_silent, bool ) && Interfaces::pCSGOInput )
				Interfaces::pCSGOInput->SetViewAngles( rcs_ang );
			if ( base_view )
				*base_view = rcs_ang;
		}
		s_old_punch = punch;
		return false;
	}
	s_old_punch = punch;

	if ( GET_VARIABLE( g_variables.m_aimbot_autoscope, bool ) && is_sniper( weapon_def ) &&
	     !read_schema< bool >( local_pawn, "C_CSPlayerPawn", "m_bIsScoped", false ) ) {
		cmd->SetButton( IN_SECOND_ATTACK, true );
		return false;
	}

	const Vector3D target = normalize_angles( sel->ang - punch * rcs_scale );

	const bool silent  = GET_VARIABLE( g_variables.m_aimbot_silent, bool );
	const float smooth = silent ? 1.f : ( std::max )( settings.smooth, 1.f );
	Vector3D final_ang = *active_view;
	const float off_before = angle_fov( *active_view, target ); // active_view is the live camera, SetViewAngles below moves it
	if ( smooth > 1.f ) {
		// time based ( Mori ): 1/smooth per 64 Hz tick, so 2-5 CreateMove passes / fps no longer speed it up
		float dt = g_aim_last_step.time_since_epoch( ).count( ) ? std::chrono::duration< float >( now - g_aim_last_step ).count( ) : 1.f / 64.f;
		dt              = std::clamp( dt, 0.f, 0.1f );
		g_aim_last_step = now;
		roll_flick( cmd->CommandNumber );
		const float alpha = n_aim_step::eased_share( smooth, off_before, dt, g_roll.share );
		const float over  = off_before > 0.3f && off_before < 2.f ? g_roll.over : 1.f;
		final_ang.x += ( target.x - active_view->x ) * alpha * g_roll.pitch * over;
		final_ang.y += normalize_yaw( target.y - active_view->y ) * alpha * g_roll.yaw * over;
		final_ang = normalize_angles( final_ang );
	} else {
		final_ang = target;
	}

	if ( !silent && Interfaces::pCSGOInput )
		Interfaces::pCSGOInput->SetViewAngles( final_ang );

	if ( base_view )
		*base_view = final_ang;

	write_history( cmd, final_ang );

	const bool ready = cmd->IsHeld( IN_ATTACK ) && Globals::ActiveWeapon && Globals::ActiveWeapon->GetClip( ) > 0 &&
	                   Globals::ActiveWeapon->GetNextPrimaryAttackTick( ) <= static_cast< int >( local_ctrl->GetTickBase( ) ) + 1;
	g_shot.take( cmd->CommandNumber, smooth, ready, final_ang.x, final_ang.y );
	if ( log_click( cmd ) )
		MESSAGE_INFO( "[aimbot] click: cmd %u target %d was %.2f deg off, shot %.2f deg off, smooth %.1f ready %d", cmd->CommandNumber, sel->id, off_before,
		              angle_fov( final_ang, target ), smooth, ready );

	if ( !GET_VARIABLE( g_variables.m_aimbot_autoshoot, bool ) || !Globals::ActiveWeapon )
		return false;
	// shoot only once the bullet lands ( was: fired on the first smoothed step = miss, then snap ); wall targets = angle reached
	const bool on_target = angle_fov( final_ang, target ) < 0.25f ||
	                       ( sel->vis && reinterpret_cast< void* >( trace_shot( local_pawn, local_eye, final_ang + punch * 2.f ) ) == sel->pawn );
	return on_target && Globals::ActiveWeapon->GetClip( ) > 0 &&
	       Globals::ActiveWeapon->GetNextPrimaryAttackTick( ) <= static_cast< int >( local_ctrl->GetTickBase( ) );
}

void f_aimbot::on_create_move( CUserCmd* cmd )
{
	if ( g_ctx.m_unloading || !cmd || !cmd->Base( ) )
		return;

	C_CSPlayerPawn* local_pawn      = Globals::LocalPlayerPawn;
	CCSPlayerController* local_ctrl = Globals::LocalPlayerController;
	if ( !local_pawn || !local_ctrl || !local_pawn->IsEntityAlive( ) )
		return;

	n_grenade_aim::latch( cmd );

	std::uint16_t weapon_def = 0;
	if ( Globals::ActiveWeapon )
		weapon_def = reinterpret_cast< C_BaseEntity* >( Globals::ActiveWeapon )->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( );

	const bool enabled = GET_VARIABLE( g_variables.m_aimbot_enable, bool );
	if ( !enabled ) {
		run_triggerbot( local_pawn, local_ctrl, cmd, weapon_def );
		return;
	}

	const bool fire = run_aim( cmd, local_pawn, local_ctrl, weapon_def );
	// the game rebuilds the cmd 2-5 times: later passes have the shot's own recoil in, and may have lost the key or target
	if ( g_shot.holds( cmd->CommandNumber ) )
		write_history( cmd, Vector3D( g_shot.pitch, g_shot.yaw, 0.f ) );

	if ( fire ) {
		cmd->SetButton( IN_ATTACK, true );
		cmd->AddSubtickButton( IN_ATTACK, true, 0.f );
	}
	run_triggerbot( local_pawn, local_ctrl, cmd, weapon_def );
}

void f_aimbot::on_event( void*, const char* ) { }
void f_aimbot::on_level_init( const char* )
{
	reset_trigger( );
	g_shot = { };
	reset_aim_tracking( );
	n_grenade_aim::reset( );
}
void f_aimbot::on_level_shutdown( )
{
	reset_trigger( );
	n_grenade_aim::reset( );
}
