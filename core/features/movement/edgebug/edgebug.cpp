// edgebug (style 0) on cs2. Search, variants, bands, duck sweeps, lip refine, full window,
// path bend, ebanat shapes, mouse steer paths, replay, mouse lock and visualize. Every sim tick is the game's
// own movement (RunCommandTrial from the cmd's start), a tick's input is keys + a silent move yaw in subtick steps (keys are
// -1 / 0 / 1 on cs2, so 450 moves become keys in the wish frame), runs restart from tick 0 (no snapshots).

#include "../shared/trick_plan.h"
#include "../movement.h"
#include "../shared/physics/command.h"
#include "../../practice/practice.h"
#include "../../../config/variables.h"
#include "eb_logic.h"
#include "eb_scout.h"

#include <array>
#include <bit>
#include <chrono>
#include <cstring>
#include <iterator>
#include <mutex>
#include <vector>

#undef min
#undef max

using namespace EdgeBugLogic;

namespace
{
	namespace shared = movement::shared;
	using Clock      = std::chrono::steady_clock;

	constexpr int k_max_ticks           = 128;   // 2 s @64: predict time slider top
	constexpr int k_plan_max            = 8;
	constexpr std::uint64_t k_owned     = 0x61e; // jump duck forward back left right
	constexpr std::uint32_t k_on_ground = 1, k_ducking = 2;
	constexpr float k_ipt               = 1.f / 64.f;

	// ---- the player ----

	struct Offsets
	{
		bool valid = false;
		std::uint32_t services = 0, velocity = 0, flags = 0, move_type = 0, impulses = 0, buttons = 0;
	};

	const Offsets& offsets( )
	{
		static const Offsets o = [ ] {
			using TrickCore::Field;
			Offsets v;
			v.services  = Field( "C_BasePlayerPawn", "m_pMovementServices" );
			v.velocity  = Field( "C_BaseEntity", "m_vecAbsVelocity" );
			v.flags     = Field( "C_BaseEntity", "m_fFlags" );
			v.move_type = Field( "C_BaseEntity", "m_nActualMoveType" );
			v.impulses  = Field( "CPlayer_MovementServices", "m_vecLastMovementImpulses" );
			v.buttons   = Field( "CPlayer_MovementServices", "m_nButtons" );
			v.valid     = v.services && v.velocity && v.flags && v.move_type && v.impulses && v.buttons;
			if ( !v.valid )
				MESSAGE_ERROR( "[eb] schema fields missing: edgebug off" );
			return v;
		}( );
		return o;
	}

	struct State
	{
		Vector3D origin, velocity, impulses;
		std::uint32_t flags = 0;
		std::uint8_t move_type = 0;
		std::uint64_t held = 0; // m_nButtons: what the last tick left held
	};

	struct Host
	{
		CCSPlayerController* controller = nullptr;
		C_CSPlayerPawn* pawn            = nullptr;
		std::uintptr_t services         = 0;
		std::vector< CUserCmd* > before;
	} host;

	bool read_state( State& s )
	{
		const auto& o    = offsets( );
		const auto pawn  = reinterpret_cast< std::uintptr_t >( host.pawn );
		float origin[ 3 ]{ };
		if ( !o.valid || !pawn || !host.services || !RunCommandTrial::PredictedOrigin( host.pawn, origin ) )
			return false;
		s.origin    = Vector3D( origin[ 0 ], origin[ 1 ], origin[ 2 ] );
		s.velocity  = TrickCore::Read< Vector3D >( pawn, o.velocity, Vector3D( NAN, NAN, NAN ) );
		s.flags     = TrickCore::Read< std::uint32_t >( pawn, o.flags, 0 );
		s.move_type = TrickCore::Read< std::uint8_t >( pawn, o.move_type, 0 );
		s.impulses  = TrickCore::Read< Vector3D >( host.services, o.impulses, Vector3D( NAN, NAN, NAN ) );
		s.held      = TrickCore::Read< std::uint64_t >( host.services, o.buttons + 8, 0 );
		return TrickCore::Finite( s.origin ) && TrickCore::Finite( s.velocity ) && TrickCore::Finite( s.impulses );
	}

	// the player at the start of this cmd's tick + the cmds the game has not predicted yet (every trial replays them first)
	bool capture_root( CUserCmd* cmd, State& root )
	{
		host.controller = Globals::LocalPlayerController;
		host.pawn       = Globals::LocalPlayerPawn;
		host.services   = host.pawn ? TrickCore::Read< std::uintptr_t >( reinterpret_cast< std::uintptr_t >( host.pawn ), offsets( ).services, 0 ) : 0;
		if ( !cmd || !host.controller || !host.pawn || !host.services || !offsets( ).valid || !RunCommandTrial::Ready( ) )
			return false;
		bool read = false;
		if ( !RunCommandTrial::CommandStart( host.controller, host.pawn, cmd, [ & ] { read = read_state( root ); } ) || !read )
			return false;
		return RunCommandTrial::Unpredicted( host.controller, host.pawn, cmd, host.before );
	}

	// ---- one tick of input: a cmd ( view, move, buttons ) as cs2 keys in a wish frame ----

	struct SimCmd
	{
		float view = 0.f;     // the strafe reads it, never sent
		float move_yaw = 0.f; // frame the keys push in (silent: subtick yaw steps)
		int fwd = 0, left = 0;
		bool duck = false;
		float duty = 1.f;     // keys released at this point of the tick ( bend's fractional last tick )
		Vector3D origin;      // where the tick starts
	};

	struct Tape
	{
		float forward = 0.f, left = 0.f, yaw = 0.f;
		std::uint64_t buttons[ 3 ]{ };
		std::array< shared::Step, 24 > events{ };
		int count = 0;
	};

	// make_tape (non-guided), the duty release kept: keys from what the last tick left held, one analog
	// step at 0 with the move yaw as a yaw delta off the camera, an explicit closing yaw at 1 (PerfectSilent)
	Tape make_tape( const SimCmd& c, const State& s, float camera_yaw )
	{
		Tape out;
		out.forward = static_cast< float >( c.fwd );
		out.left    = static_cast< float >( c.left );
		out.yaw     = camera_yaw;
		const std::uint64_t previous = s.held;
		const std::uint64_t desired  = ( c.fwd > 0 ? IN_FORWARD : c.fwd < 0 ? IN_BACK : 0 ) | ( c.left > 0 ? IN_MOVELEFT : c.left < 0 ? IN_MOVERIGHT : 0 ) |
		                              ( c.duck ? IN_DUCK : 0 );
		const auto push = [ & ]( const shared::Step& e ) { if ( out.count < static_cast< int >( out.events.size( ) ) ) out.events[ out.count++ ] = e; };
		float forward = ( previous & ( IN_FORWARD | IN_BACK ) ) ? s.impulses.x : 0.f;
		float left    = ( previous & ( IN_MOVELEFT | IN_MOVERIGHT ) ) ? s.impulses.y : 0.f;
		for ( const std::uint64_t key : { std::uint64_t( IN_FORWARD ), std::uint64_t( IN_BACK ), std::uint64_t( IN_MOVELEFT ), std::uint64_t( IN_MOVERIGHT ) } )
			if ( ( previous ^ desired ) & key ) {
				const float delta = ( key == IN_FORWARD || key == IN_MOVELEFT ? 1.f : -1.f ) * ( ( desired & key ) ? 1.f : -1.f );
				if ( key == IN_FORWARD || key == IN_BACK )
					forward += delta;
				else
					left += delta;
			}
		push( { 4 | 8 | 16 | 64, 0, false, 0.f, out.forward - forward, out.left - left, 0.f, std::remainder( c.move_yaw - camera_yaw, 360.f ) } );
		out.buttons[ 0 ] = previous & k_owned;
		const auto button = [ & ]( std::uint64_t key, bool held, float when ) {
			const std::uint64_t changed = ( out.buttons[ 0 ] ^ ( held ? key : 0 ) ) & key;
			if ( !changed )
				return;
			out.buttons[ 2 ] |= out.buttons[ 1 ] & changed;
			out.buttons[ 1 ] ^= changed;
			out.buttons[ 0 ] ^= changed;
			push( { 7, key, held, when } );
		};
		for ( const std::uint64_t key : { std::uint64_t( IN_FORWARD ), std::uint64_t( IN_BACK ), std::uint64_t( IN_MOVELEFT ), std::uint64_t( IN_MOVERIGHT ),
		                                  std::uint64_t( IN_DUCK ), std::uint64_t( IN_JUMP ) } )
			button( key, ( desired & key ) != 0, 0.f );
		if ( c.duty < 1.f && ( c.fwd || c.left ) ) {
			push( { 4 | 8 | 16, 0, false, c.duty, 0.f, 0.f } );
			for ( const std::uint64_t key : { std::uint64_t( IN_FORWARD ), std::uint64_t( IN_BACK ), std::uint64_t( IN_MOVELEFT ), std::uint64_t( IN_MOVERIGHT ) } )
				button( key, false, c.duty );
		}
		push( { 4 | 64, 0, false, 1.f } );
		for ( int i = 1; i < out.count; i++ ) {
			const shared::Step e = out.events[ i ];
			int j                = i;
			while ( j && out.events[ j - 1 ].when > e.when ) {
				out.events[ j ] = out.events[ j - 1 ];
				--j;
			}
			out.events[ j ] = e;
		}
		return out;
	}

	// publish: the game's own non-movement steps stay, ours go in, the first yaw step rebased on the cmd's yaw now
	bool publish( CUserCmd& cmd, const Tape& tape )
	{
		auto* base = cmd.CSGOUserCmd.BaseUserCmd;
		if ( !base || tape.count < 0 || tape.count > 24 )
			return false;
		const int old = base->SubtickMoves.nCurrentSize;
		if ( old < 0 || old > 64 )
			return false;
		const float yaw = base->ViewAngles ? base->ViewAngles->Angle.y : 0.f;
		std::array< shared::Step, 64 > output{ };
		int count       = 0;
		const auto push = [ & ]( const shared::Step& e ) {
			if ( count == 32 )
				return false;
			output[ count++ ] = e;
			return true;
		};
		for ( int i = 0; i < old; i++ ) {
			const auto* entry = shared::step_at( base, i );
			if ( !entry )
				return false;
			auto e = shared::read_step( *entry );
			e.button &= ~k_owned;
			if ( !e.button )
				e.fields &= ~3u;
			e.fields &= ~( 8u | 16u | 64u );
			if ( ( e.fields & ~4u ) && !push( e ) )
				return false;
		}
		bool rebased = false;
		for ( int i = 0; i < tape.count; i++ ) {
			auto e = tape.events[ i ];
			if ( ( e.fields & 64 ) && !rebased ) {
				e.yaw   = std::remainder( tape.yaw + e.yaw - yaw, 360.f );
				rebased = true;
			}
			if ( !push( e ) )
				return false;
		}
		for ( int i = 1; i < count; i++ ) {
			const shared::Step e = output[ i ];
			int j                = i;
			while ( j && output[ j - 1 ].when > e.when ) {
				output[ j ] = output[ j - 1 ];
				--j;
			}
			output[ j ] = e;
		}
		if ( !shared::reserve_steps( cmd, count ) )
			return false;
		for ( int i = 0; i < count; i++ ) {
			auto* entry = shared::step_at( base, i );
			if ( !entry )
				return false;
			shared::write_step( *entry, output[ i ] );
		}
		base->SetBits( BASE_BITS_FORWARDMOVE | BASE_BITS_LEFTMOVE );
		base->ForwardMove = tape.forward;
		base->SideMove    = tape.left;
		auto& b           = cmd.ButtonState;
		b.Value           = ( b.Value & ~k_owned ) | ( tape.buttons[ 0 ] & k_owned );
		b.ValueChanged    = ( b.ValueChanged & ~k_owned ) | ( tape.buttons[ 1 ] & k_owned );
		b.ValueScroll     = ( b.ValueScroll & ~k_owned ) | ( tape.buttons[ 2 ] & k_owned );
		shared::set_buttons_pb( cmd );
		MovementInternal::MoveRebuiltCommand = cmd.CommandNumber;
		return true;
	}

	// release_input: the first cmd after ours walks the keys back to yours from what ours left held
	void release_input( CUserCmd* cmd )
	{
		const auto& o = offsets( );
		if ( !cmd || !cmd->CSGOUserCmd.BaseUserCmd || !host.services || !o.valid )
			return;
		const auto forward = TrickCore::Field( "CPlayer_MovementServices", "m_flCmdForwardMove" );
		const auto left    = TrickCore::Field( "CPlayer_MovementServices", "m_flCmdLeftMove" );
		if ( !forward || !left || !host.controller || !host.pawn || !RunCommandTrial::Ready( ) )
			return;
		// the keys / move the last cmd left, at THIS cmd's start ( services lag while cmds are unpredicted )
		shared::physics::State_t state;
		const bool read = RunCommandTrial::CommandStart( host.controller, host.pawn, cmd, [ & ] {
			state.cmdMove = { TrickCore::Read< float >( host.services, forward, 0.f ), TrickCore::Read< float >( host.services, left, 0.f ), 0.f };
			for ( int i = 0; i < 3; i++ )
				state.buttons[ i ] = TrickCore::Read< std::uint64_t >( host.services, o.buttons + 8 + 8 * i, 0 );
		} );
		if ( !read )
			return;
		const auto* base = cmd->CSGOUserCmd.BaseUserCmd;
		shared::physics::CmdIn_t original{ };
		original.f0      = std::bit_cast< int >( base->ForwardMove );
		original.f4      = std::bit_cast< int >( base->SideMove );
		original.yaw     = base->ViewAngles ? base->ViewAngles->Angle.y : 0.f;
		original.pitch   = base->ViewAngles ? base->ViewAngles->Angle.x : 0.f;
		original.buttons[ 0 ] = cmd->ButtonState.Value;
		original.buttons[ 1 ] = cmd->ButtonState.ValueChanged;
		original.buttons[ 2 ] = cmd->ButtonState.ValueScroll;
		shared::publish( *cmd, shared::release_command( state, original ) );
		// our cmds let go of jump ( shared release does not own it ): a jump you still hold goes back in as a press
		if ( cmd->ButtonState.Value & IN_JUMP ) {
			MovementInternal::AddButtonStep( cmd, IN_JUMP, true, 0.f );
			MovementInternal::WriteHeld( cmd, IN_JUMP, true, true );
		}
	}

	// ---- traces ----

	bool trace( const char* why, const Vector3D& a, const Vector3D& b, const Vector3D& mins, const Vector3D& maxs, CGameTrace& tr )
	{
		return TrickCore::TraceHull( why, a, b, mins, maxs, tr ) && std::isfinite( tr.Fraction );
	}

	bool ray( const char* why, const Vector3D& a, const Vector3D& b, CGameTrace& tr )
	{
		return trace( why, a, b, Vector3D( 0.f, 0.f, 0.f ), Vector3D( 0.f, 0.f, 0.f ), tr );
	}

	struct Hull
	{
		Vector3D mins, maxs;
		float grav = 800.f, grow = 0.f;
		bool valid = false;
	};

	Hull make_hull( const State& root, float gravity, float grow = 32.f )
	{
		Hull h;
		TrickCore::PlayerHull( reinterpret_cast< std::uintptr_t >( host.pawn ), host.services, h.mins, h.maxs );
		if ( !TrickCore::Finite( h.mins ) || !TrickCore::Finite( h.maxs ) )
			return h;
		h.mins.x -= grow;
		h.mins.y -= grow;
		h.maxs.x += grow;
		h.maxs.y += grow;
		h.mins.z -= 1.f;
		if ( root.flags & k_ducking )
			h.mins.z -= 9.f;
		h.grav  = gravity;
		h.grow  = grow;
		h.valid = true;
		return h;
	}

	// first hull contact TICK along the window's ballistic arc ( 3 chords ), -1 = open air. solid_retry: grown hull starting in
	// solid ( wall / lip beside you ) traces again as your real hull; log: 32% of searches got reach 0 = 11 tick window
	int first_reach_tick( const Hull& hull, const Vector3D& origin, const Vector3D& vel, int window_ticks, bool* solid_retry = nullptr, int segs = 3 )
	{
		if ( !hull.valid || window_ticks <= 0 )
			return 0;
		const float window = static_cast< float >( window_ticks ) * k_ipt;
		const float seg_t  = window / static_cast< float >( segs );
		Vector3D maxs      = hull.maxs;
		maxs.z += hull.grav * seg_t * seg_t * 0.125f;
		Vector3D prev = origin;
		for ( int seg = 1; seg <= segs; seg++ ) {
			const float t0 = seg_t * static_cast< float >( seg - 1 );
			const float t  = seg_t * static_cast< float >( seg );
			Vector3D p( origin.x + vel.x * t, origin.y + vel.y * t, origin.z + vel.z * t - 0.5f * hull.grav * t * t );
			CGameTrace tr{ };
			if ( !trace( "eb reach", prev, p, hull.mins, maxs, tr ) )
				return 0; // no verdict: search
			if ( solid_retry && seg == 1 && hull.grow > 0.f && TrickCore::StartSolid( tr ) ) {
				// lip just under your feet beside you ( hits from 11 up ) = strafe can catch it: keep reach 0
				CGameTrace lip{ };
				if ( trace( "eb reach lip", Vector3D( origin.x, origin.y, origin.z + 11.f ), origin, hull.mins, hull.maxs, lip ) && !TrickCore::StartSolid( lip ) &&
				     lip.Fraction < 1.f )
					return 0;
				*solid_retry = true;
				Hull real = hull;
				real.mins.x += hull.grow;
				real.mins.y += hull.grow;
				real.maxs.x -= hull.grow;
				real.maxs.y -= hull.grow;
				real.grow = 0.f;
				return first_reach_tick( real, origin, vel, window_ticks, nullptr, segs );
			}
			if ( tr.Fraction < 1.f || TrickCore::StartSolid( tr ) ) {
				const float hit_time = t0 + ( t - t0 ) * tr.Fraction;
				return std::clamp( static_cast< int >( hit_time / k_ipt ), 0, window_ticks - 1 );
			}
			prev = p;
		}
		return -1;
	}

	bool near_edge( const State& s )
	{
		const float speed = TrickCore::Length2D( s.velocity );
		if ( speed < 1.f )
			return false;
		const Vector3D dir( s.velocity.x / speed, s.velocity.y / speed, 0.f );
		const int steps = speed < 120.f ? 2 : 3;
		for ( int step = 1; step <= steps; step++ ) {
			const float d = speed * k_ipt * static_cast< float >( step );
			const Vector3D p( s.origin.x + dir.x * d, s.origin.y + dir.y * d, 0.f );
			CGameTrace tr{ };
			if ( ray( "eb near edge", Vector3D( p.x, p.y, s.origin.z + 2.f ), Vector3D( p.x, p.y, s.origin.z - 64.f ), tr ) && tr.Fraction > 0.8f )
				return true;
		}
		return false;
	}

	bool steep_ring( const State& s )
	{
		for ( float a = 0.f; a < 6.2831855f; a += 0.3926991f ) {
			const float x = s.origin.x + std::cos( a ) * 32.f, y = s.origin.y + std::sin( a ) * 32.f;
			CGameTrace tr{ };
			if ( ray( "eb ring", Vector3D( x, y, s.origin.z + 200.f ), Vector3D( x, y, s.origin.z - 100.f ), tr ) && tr.Fraction < 1.f && tr.Normal.z < 0.6f )
				return true;
		}
		return false;
	}

	bool on_slant( const State& s )
	{
		Vector3D mins, maxs;
		TrickCore::PlayerHull( reinterpret_cast< std::uintptr_t >( host.pawn ), host.services, mins, maxs );
		CGameTrace tr{ };
		if ( !trace( "eb slant", s.origin, Vector3D( s.origin.x, s.origin.y, s.origin.z - 2.f ), mins, maxs, tr ) )
			return false;
		return !TrickCore::StartSolid( tr ) && tr.Fraction < 1.f && tr.Normal.z > 0.f && tr.Normal.z < 0.7f;
	}

	// ---- settings ----

	struct Settings
	{
		int mode = 0;
		bool to_edge = true, steer = true, keep_stance = false, dont_unduck = false, cur_stance = false;
		bool duck_timing = true, full_window = true, lip_refine = true, lip_exit = true, scout = true, path_bend = true, shapes = true;
		bool type_duck = true, type_stand = true;
		int paths = 3, refine_steps = 7;
		float predict_time = 0.35f, max_angle = 180.f, max_turn = 100.f, effort = 1.f;
		bool rising = false;
		bool lock = false;
		int lock_type = 1;
		float lock_strength = 100.f;
	};

	Settings read_settings( )
	{
		Settings s;
		s.mode          = std::clamp( GET_VARIABLE( g_variables.m_mv_edge_bug_detection_mode, int ), 0, 2 );
		s.to_edge       = GET_VARIABLE( g_variables.m_mv_edge_bug_autostrafe_to_edge, bool );
		s.max_angle     = std::clamp( GET_VARIABLE( g_variables.m_mv_edge_bug_autostrafe_max_angle, float ), 0.f, 180.f );
		s.max_turn      = std::clamp( GET_VARIABLE( g_variables.m_mv_edge_bug_max_turn, float ), 15.f, 360.f );
		const auto& types = GET_VARIABLE( g_variables.m_mv_edge_bug_types, std::vector< bool > );
		s.type_duck     = types.size( ) > 0 && types[ 0 ];
		s.type_stand    = types.size( ) > 1 && types[ 1 ];
		s.cur_stance    = GET_VARIABLE( g_variables.m_mv_edge_bug_cur_stance, bool );
		s.dont_unduck   = GET_VARIABLE( g_variables.m_mv_edge_bug_dont_unduck, bool );
		s.steer         = GET_VARIABLE( g_variables.m_mv_edge_bug_mouse_steer, bool );
		s.paths         = std::clamp( GET_VARIABLE( g_variables.m_mv_edge_bug_paths, int ), 1, k_plan_max );
		s.keep_stance   = GET_VARIABLE( g_variables.m_mv_edge_bug_steer_keep_stance, bool );
		s.effort        = std::clamp( GET_VARIABLE( g_variables.m_mv_edge_bug_search_effort, float ), 0.25f, 3.f );
		s.rising        = GET_VARIABLE( g_variables.m_mv_edge_bug_search_rising, bool );
		s.duck_timing   = GET_VARIABLE( g_variables.m_mv_edge_bug_duck_timing, bool );
		s.full_window   = GET_VARIABLE( g_variables.m_mv_edge_bug_full_window, bool );
		s.lip_refine    = GET_VARIABLE( g_variables.m_mv_edge_bug_lip_refine, bool );
		s.lip_exit      = GET_VARIABLE( g_variables.m_mv_edge_bug_lip_exit, bool );
		s.scout         = GET_VARIABLE( g_variables.m_mv_edge_bug_scout, bool );
		s.refine_steps  = std::clamp( GET_VARIABLE( g_variables.m_mv_edge_bug_refine_steps, int ), 1, 12 );
		s.path_bend     = GET_VARIABLE( g_variables.m_mv_edge_bug_path_bend, bool );
		s.shapes        = GET_VARIABLE( g_variables.m_mv_edge_bug_ebanat_shapes, bool );
		s.predict_time  = std::clamp( GET_VARIABLE( g_variables.m_mv_edge_bug_predict_time, float ), 0.02f, 2.f );
		s.lock          = GET_VARIABLE( g_variables.m_mv_edge_bug_mouse_lock, bool );
		s.lock_type     = GET_VARIABLE( g_variables.m_mv_edge_bug_mouse_lock_type, int );
		s.lock_strength = std::clamp( GET_VARIABLE( g_variables.m_mv_edge_bug_mouse_lock_strength, float ), 0.f, 100.f );
		return s;
	}

	// ---- edgebug state ----

	struct Plan
	{
		std::array< SimCmd, k_max_ticks + 1 > cmds{ };
		int ticks = 0, variant = 0, fam = 0;
		bool duck = false; // FL_DUCKING on the sim's bug tick
		float bend = 0.f, end_vz = 0.f, turn = 0.f;
		Vector3D end_pos;
	};

	struct Eb
	{
		bool found = false;
		int prediction_ticks = 0, replay_hits = 0;
		bool ducked = false;
		std::array< SimCmd, k_max_ticks + 1 > predicted{ };
		std::array< SimCmd, k_max_ticks + 1 > run_cmds{ };
		std::array< Plan, k_plan_max > plans{ };
		int plan_count = 0;
		Vector3D follow_end;
		float follow_vz = 0.f;
		float steer_since_plan = 0.f;
		int last_contact_tick = -1;
		float strafe_side = 1.f, strafe_last_yaw = 0.f;
		Vector3D edge_target;
		bool edge_target_valid = false;
		float course_yaw = 0.f;
		bool course_valid = false;
		int last_variant = 0, last_fam = 0, last_st = 3, last_bug_duck = -1;
		float last_bend = 0.f;
		// view yaw the last cmd went out with: hand turn = this cmd's raw yaw minus it
		bool have_yaw = false;
		float last_yaw = 0.f;
		bool lock_on = false;
		// RunLast writes this cmd's tape
		std::uint32_t write_cmd = 0;
		Tape write_tape;
		bool owned = false; // the last cmd was ours: the next one not ours walks the keys back
		bool fault = false;
		int resume_jobs = 0;          // later-pass jobs the last search got through before its budget ran out
		std::uint32_t resume_cmd = 0;
		int base_rot = 0;             // pass 0 slot the last search's budget cut at
		int scout_job = 0;            // the scout's next shape
		int dry_jobs = 0;             // shapes flown in a row with no plan, for one contact ( its cmd ) on one path
		int dry_contact = 0;
		bool dry_duck = false;
		Vector3D dry_velocity;
		Clock::time_point search_end{ };
		bool key_on = false;
		int n_vz = 0, n_air = 0, n_run = 0, n_hit = 0, n_dry = 0, n_keep = 0;
		ULONGLONG next_report = 0;
	} eb;

	// what a tick's tape is made of ( make_tape ): equal keys from an equal state = equal sim
	struct RunKey
	{
		int fwd = 0, left = 0;
		bool duck = false;
		std::uint32_t duty = 0, yaw = 0;
		bool operator==( const RunKey& ) const = default;
	};

	RunKey key_of( const SimCmd& c )
	{
		return { c.fwd, c.left, c.duck, std::bit_cast< std::uint32_t >( c.duty ), std::bit_cast< std::uint32_t >( c.move_yaw ) };
	}

	RunMemo< RunKey, State > memo;
	Scout scout;
	// share of "max turn" a scout shape may use, tried in this order ( 12-13: no order, no limit = circles for an eb a nudge gives )
	constexpr float k_scout_turn[] = { 0.3f, 1.f };
	constexpr int k_scout_tiers    = static_cast< int >( std::size( k_scout_turn ) );
	constexpr int k_scout_jobs     = static_cast< int >( Shape::count ) * 4; // a tier: both sides, both stances

	// ---- edge skip state ----

	constexpr int k_es_max_sims = 2048;
	// the twin keeps duck held up to this many ticks past its press until it lands ( a cs2 duck may finish over several
	// ticks ). Lands on the press tick = no extra hold
	constexpr int k_es_duck_hold = 8;

	struct EsSettings
	{
		bool on = false, key = false, use_eb = true;
		float predict_time = 0.35f, max_angle = 180.f;
		int depth = 2;
		bool lock = false;
		int lock_type = 1;
		float lock_strength = 100.f;
		int sound = 0;
	};

	// knob( eb var, own var ): "use edgebug settings" reads the eb ones
	EsSettings read_es_settings( )
	{
		EsSettings s;
		s.on     = GET_VARIABLE( g_variables.m_mv_edge_skip, bool );
		s.key    = s.on && n_practice::bind_active( GET_VARIABLE( g_variables.m_mv_edge_skip_key, key_bind_t ) );
		s.use_eb = GET_VARIABLE( g_variables.m_mv_edge_skip_use_eb, bool );
		const auto knob = [ & ]( std::uint32_t eb_var, std::uint32_t own ) { return s.use_eb ? eb_var : own; };
		s.predict_time  = std::clamp( GET_VARIABLE( knob( g_variables.m_mv_edge_bug_predict_time, g_variables.m_mv_edge_skip_predict_time ), float ), 0.02f, 2.f );
		s.max_angle     = std::clamp( GET_VARIABLE( knob( g_variables.m_mv_edge_bug_autostrafe_max_angle, g_variables.m_mv_edge_skip_max_angle ), float ), 0.f, 180.f );
		// eb knob: the eb has no search amount ( dropped 12-03 ) = 2
		s.depth         = s.use_eb ? 2 : std::clamp( GET_VARIABLE( g_variables.m_mv_edge_skip_search_amount, int ), 1, 4 );
		s.lock          = GET_VARIABLE( knob( g_variables.m_mv_edge_bug_mouse_lock, g_variables.m_mv_edge_skip_mouse_lock ), bool );
		s.lock_type     = GET_VARIABLE( knob( g_variables.m_mv_edge_bug_mouse_lock_type, g_variables.m_mv_edge_skip_mouse_lock_type ), int );
		s.lock_strength = std::clamp( GET_VARIABLE( knob( g_variables.m_mv_edge_bug_mouse_lock_strength, g_variables.m_mv_edge_skip_mouse_lock_strength ), float ), 0.f, 100.f );
		s.sound         = GET_VARIABLE( knob( g_variables.m_mv_edge_bug_sound, g_variables.m_mv_edge_skip_sound ), int );
		return s;
	}

	bool es_visualize( )
	{
		return GET_VARIABLE( GET_VARIABLE( g_variables.m_mv_edge_skip_use_eb, bool ) ? g_variables.m_mv_edge_bug_visualize : g_variables.m_mv_edge_skip_visualize, bool );
	}

	struct Es
	{
		// pre ( every cmd ): z of the last walk tick, its cmd, which way the velocity turns
		bool had_ground = false;
		std::uint32_t ground_cmd = 0;
		float ground_z = 0.f;
		bool yaw_valid = false, turn_left = false;
		float prev_yaw = 0.f;
		// the plan: plan[ 0..last ] flown one a cmd, last = the tick it lands on
		std::array< SimCmd, k_max_ticks + 1 > plan{ };
		std::array< SimCmd, k_max_ticks + 1 > twin{ };
		bool active = false;
		std::uint32_t active_cmd = 0;
		int hit = 0, last = 0;
		float plan_ground_z = 0.f;
		Vector3D land_pos;
		bool key_on = false;
		int n_eb = 0, n_vz = 0, n_duck = 0, n_run = 0;
		ULONGLONG next_report = 0;
	} es;

	// user 12-06: edge skip will search this cmd = the eb gets half the clock left, es the rest ( total stays the cmd cap )
	bool es_wants_clock = false;

	void es_reset( const bool forget = false )
	{
		es.active = false;
		es.hit    = 0;
		if ( forget ) {
			es.had_ground = false;
			es.yaw_valid  = false;
		}
	}

	// visualize: CreateMove writes, paint reads
	struct Viz
	{
		std::array< Vector3D, k_max_ticks + 2 > path{ };
		int count = 0;
		Vector3D pad;
		std::array< std::array< Vector3D, k_max_ticks + 2 >, k_plan_max > alt{ };
		std::array< int, k_plan_max > alt_count{ };
		std::array< Vector3D, k_plan_max > alt_pad{ };
		int alts = 0, sel = -1;
		std::uint32_t base = 0, alt_base = 0;
		int hits = 0;
		bool found = false;
		bool es = false; // the path is an edge skip's ( its own visualize knob )
	};
	std::mutex viz_mutex;
	Viz viz;

	void drop_plan( const char* why )
	{
		if ( eb.found )
			MESSAGE_INFO( "[eb] drop why=%s at %d/%d", why, eb.replay_hits, eb.prediction_ticks );
		eb.found            = false;
		eb.replay_hits      = 0;
		eb.ducked           = false;
		eb.steer_since_plan = 0.f;
	}

	void publish_viz( )
	{
		std::lock_guard lock( viz_mutex );
		viz.found = viz.es ? es.active : eb.found;
		viz.hits  = viz.es ? es.hit : eb.replay_hits;
	}

	float lock_progress( )
	{
		return eb.prediction_ticks > 0 ? std::clamp( static_cast< float >( eb.replay_hits + 1 ) / static_cast< float >( eb.prediction_ticks + 1 ), 0.f, 1.f ) : 1.f;
	}

	struct Turn
	{
		float hand = 0.f; // raw turn this cmd
		float view = 0.f; // turn the view really made ( after the lock )
	};

	// mouse lock ( style 0 ): this cmd's hand turn scaled. cs2 has no mouse hook, so the cmd's yaw, the
	// input history and the view are set to the scaled turn (what you see = what goes out)
	Turn apply_lock( CUserCmd* cmd, const Settings& set )
	{
		auto* base = cmd->CSGOUserCmd.BaseUserCmd;
		if ( !base || !base->ViewAngles )
			return { };
		const float raw = base->ViewAngles->Angle.y;
		if ( !eb.have_yaw ) {
			eb.have_yaw = true;
			eb.last_yaw = raw;
		}
		const float hand = std::remainder( raw - eb.last_yaw, 360.f );
		// an edge skip flying its plan locks with its own knobs
		const EsSettings es_set = read_es_settings( );
		const bool es_lock      = es.active && es_set.lock;
		const bool lock         = ( eb.found && set.lock ) || es_lock;
		static bool lock_es     = false; // who the lock log names when it lets go
		if ( lock )
			lock_es = es_lock;
		if ( lock != eb.lock_on ) {
			eb.lock_on = lock;
			if ( lock_es ) {
				MESSAGE_INFO( "[es] lock %s type=%d str=%.0f at=%d/%d", lock ? "on" : "off", es_set.lock_type, es_set.lock_strength, es.hit, es.last );
			} else {
				MESSAGE_INFO( "[eb] lock %s type=%d str=%.0f at=%d/%d", lock ? "on" : "off", set.lock_type, set.lock_strength, eb.replay_hits, eb.prediction_ticks );
			}
		}
		float out = raw;
		if ( lock && hand != 0.f ) {
			const float factor = 1.f - ( es_lock ? es_lock_amount( es_set.lock_strength / 100.f, es_set.lock_type, es.hit, es.last )
			                                     : set.lock_strength / 100.f * ( set.lock_type == 0 ? lock_progress( ) : 1.f ) );
			out                  = std::remainder( eb.last_yaw + hand * factor, 360.f );
			const float delta    = std::remainder( out - raw, 360.f );
			base->SetBits( BASE_BITS_VIEWANGLES );
			*reinterpret_cast< std::uint32_t* >( reinterpret_cast< std::uint8_t* >( base->ViewAngles ) + 0x10 ) |= 2; // CMsgQAngle y has-bit
			base->ViewAngles->Angle.y = out;
			if ( base->HasBits & BASE_BITS_MOUSEDX )
				base->MouseDX = static_cast< int >( std::lround( base->MouseDX * factor ) );
			auto& history     = cmd->CSGOUserCmd.InputHistoryEntry;
			const int entries = history.pRep ? std::min( history.nCurrentSize, history.pRep->nAllocatedSize ) : 0;
			for ( int i = 0; i < entries; i++ )
				if ( auto* entry = history.pRep->tElements[ i ]; entry && ( entry->HasBits & INPUT_HISTORY_BITS_VIEWANGLES ) && entry->ViewAngles )
					entry->ViewAngles->Angle.y = std::remainder( entry->ViewAngles->Angle.y + delta, 360.f );
			if ( Interfaces::pCSGOInput ) {
				Vector3D angles( base->ViewAngles->Angle.x, out, 0.f );
				Interfaces::pCSGOInput->SetViewAngles( angles );
			}
		}
		const Turn turn{ hand, std::remainder( out - eb.last_yaw, 360.f ) };
		eb.last_yaw = out;
		return turn;
	}

	// ---- the trial: tick i's input written before it runs, its outcome read after ----

	struct Budget
	{
		Clock::time_point start = Clock::now( );
		double limit_us         = 0.0;
		double used_us( ) const { return std::chrono::duration< double, std::micro >( Clock::now( ) - start ).count( ); }
		bool expired( ) const { return used_us( ) >= limit_us; }
		bool cannot_fit( double worst ) const { return used_us( ) + worst > limit_us; }
	};

	// after prediction, style 0
	void search_and_replay( CUserCmd* cmd, const PreState& pre, const Settings& set, const Turn& turn )
	{
		State root;
		if ( !capture_root( cmd, root ) ) {
			drop_plan( "native" );
			return;
		}
		if ( root.flags & k_on_ground ) {
			drop_plan( "landed" );
			eb.last_contact_tick = -1;
			return;
		}
		if ( !eb.found && eb.ducked && root.velocity.z < -40.f )
			eb.ducked = false;

		const float camera   = cmd->CSGOUserCmd.BaseUserCmd->ViewAngles ? cmd->CSGOUserCmd.BaseUserCmd->ViewAngles->Angle.y : pre.ViewAngles.y;
		const float gravity  = pre.Gravity * pre.GravityScale;
		const float grav_tick = gravity * 0.5f * k_ipt;
		const int mode       = set.mode;
		const bool steer     = set.steer;
		const bool to_edge   = set.to_edge, autostrafe = to_edge;
		// view delta the search carries forward: steer = the hand turn ( raw mouse, clamped ), else the view's own turn
		const float delta = steer && turn.hand != 0.f ? std::clamp( turn.hand, -30.f, 30.f ) : turn.view;

		int search_count = mode == 1 ? 4 : 6;
		if ( to_edge && search_count < 8 )
			search_count = 8;
		if ( !autostrafe && search_count > 4 )
			search_count = 4;
		const int max_ticks = std::clamp( static_cast< int >( std::round( set.predict_time / k_ipt ) ), 1, k_max_ticks );

		const float orig_view = camera;
		const int user_fwd    = pre.BaseForward > 0.5f ? 1 : pre.BaseForward < -0.5f ? -1 : 0;
		const int user_left   = pre.BaseLeft > 0.5f ? 1 : pre.BaseLeft < -0.5f ? -1 : 0;
		const bool user_duck  = ( pre.Buttons & IN_DUCK ) != 0;
		const bool keep_duck  = set.dont_unduck && user_duck;

		if ( eb.found && keep_duck && eb.replay_hits <= eb.prediction_ticks &&
		     std::any_of( eb.predicted.begin( ) + eb.replay_hits, eb.predicted.begin( ) + eb.prediction_ticks + 1, [ ]( const SimCmd& c ) { return !c.duck; } ) )
			drop_plan( "unduck" );

		// held plan vs the world first: spent ( its bug tick is behind ) or off its path = dropped and searched again THIS cmd
		// ( not searching again = a second eb right after the first waits a tick )
		if ( eb.found ) {
			const bool spent = eb.replay_hits > eb.prediction_ticks;
			const float dist = spent ? 0.f : ( root.origin - eb.predicted[ eb.replay_hits ].origin ).Length( );
			if ( spent ) {
				// want = sim vz after the bug tick, dist = real vs sim origin there: miss with dist ~0 = same spot, other outcome
				MESSAGE_INFO( "[eb] drop why=spent at %d/%d duck=%d sim=%d st=%d vz=%.2f want=%.2f dist=%.3f", eb.replay_hits, eb.prediction_ticks,
				              ( root.flags & k_ducking ) ? 1 : 0, eb.last_bug_duck, eb.last_st, root.velocity.z, eb.follow_vz, ( root.origin - eb.follow_end ).Length( ) );
				eb.found       = false;
				eb.replay_hits = 0;
			} else if ( dist > 1.f ) {
				MESSAGE_INFO( "[eb] replay drop at %d/%d dist=%.3f", eb.replay_hits, eb.prediction_ticks, dist );
				eb.found       = false;
				eb.replay_hits = 0;
			}
		}

		if ( eb.found && steer )
			eb.steer_since_plan += delta;
		// aim = view + half the turn over the plan's flight
		const auto aim_at = [ & ]( const int ticks ) { return orig_view + std::clamp( delta * static_cast< float >( ticks + 1 ) * 0.5f, -90.f, 90.f ); };
		bool replan       = eb.found && eb.prediction_ticks - eb.replay_hits >= 2 && steer && std::fabs( eb.steer_since_plan ) >= 1.f;
		float held_err    = 0.f;
		if ( replan ) {
			const int left    = eb.prediction_ticks - eb.replay_hits;
			const SimCmd& now = eb.predicted[ eb.replay_hits ];
			held_err          = aim_err( now.origin.x, now.origin.y, eb.follow_end.x, eb.follow_end.y, aim_at( left ) ) +
			           k_turn_cost * path_turn( left + 2, [ & ]( const int p ) { return p <= left ? eb.predicted[ eb.replay_hits + p ].origin : eb.follow_end; } );
			const float max_speed = TrickCore::PositiveOr( TrickCore::Read< float >( host.services, TrickCore::Field( "CPlayer_MovementServices", "m_flMaxspeed" ), 250.f ), 250.f );
			const float push      = max_speed * TrickCore::PositiveOr( MovementInternal::ConVarFloat( "sv_airaccelerate", 12.f ), 12.f ) / 128.f; // half of the tick's
			const float least     = least_plan_err( std::atan2( root.velocity.y, root.velocity.x ) * k_rad2deg, TrickCore::Length2D( root.velocity ), push, aim_at( 0 ), aim_at( max_ticks ) - aim_at( 0 ) );
			// not even the best plan there can be would replace it: no search ( the held one is still verified below )
			if ( keep_plan( least, held_err ) ) {
				replan              = false;
				eb.steer_since_plan = 0.f;
				eb.n_keep++;
			}
		}
		// near its bug tick the held plan's rest is run again natively from where you really are: still an eb = re-aligned on
		// this sim, gone = full search this cmd ( a plan trusted to the end misses once it drifted )
		const bool verify = eb.found && !replan && eb.prediction_ticks - eb.replay_hits <= 8;

		if ( !eb.found || replan || verify ) do {
			if ( const ULONGLONG now = GetTickCount64( ); now >= eb.next_report ) {
				eb.next_report = now + 1000;
				if ( eb.n_vz || eb.n_air || eb.n_run || eb.n_dry || eb.n_keep )
					MESSAGE_INFO( "[eb] gates vz=%d air=%d run=%d hit=%d dry=%d keep=%d", eb.n_vz, eb.n_air, eb.n_run, eb.n_hit, eb.n_dry, eb.n_keep );
				eb.n_vz = eb.n_air = eb.n_run = eb.n_hit = eb.n_dry = eb.n_keep = 0;
			}
			if ( !set.rising && root.velocity.z >= ( mode >= 1 ? -4.f : -10.f ) ) {
				eb.n_vz++;
				break;
			}
			const bool every_tick = eb.last_contact_tick >= 0 && eb.last_contact_tick <= 8;
			const Hull hull       = make_hull( root, gravity );
			bool reach_solid      = false;
			const int reach_tick  = first_reach_tick( hull, root.origin, root.velocity, max_ticks, &reach_solid );
			if ( reach_tick < 0 ) {
				eb.last_contact_tick = -1;
				eb.n_air++;
				break;
			}
			eb.steer_since_plan = 0.f;
			eb.plan_count       = 0;
			// every shape flown for this contact, no plan: the last ticks before it only reach less of the same
			const int contact_cmd = static_cast< int >( cmd->CommandNumber ) + reach_tick;
			if ( eb.found || eb.resume_cmd + 1 != cmd->CommandNumber || std::abs( contact_cmd - eb.dry_contact ) > 2 ||
			     user_duck != eb.dry_duck || TrickCore::Length2D( root.velocity - eb.dry_velocity ) > 20.f ) {
				eb.dry_jobs     = 0;
				eb.dry_contact  = contact_cmd;
				eb.dry_duck     = user_duck;
				eb.dry_velocity = root.velocity;
			}
			const bool dry = eb.dry_jobs >= k_scout_tiers * k_scout_jobs;
			if ( dry && reach_tick >= 1 && reach_tick <= 8 ) {
				eb.resume_cmd        = cmd->CommandNumber;
				eb.last_contact_tick = reach_tick;
				eb.n_dry++;
				break;
			}
			const int want_paths = steer ? set.paths : 1;
			bool verified        = false;
			// replan: scout finds that cannot replace the held plan ( most are that plan again ). They count as paths, the game never runs them
			std::array< Vector3D, k_plan_max > stale{ };
			int stale_count   = 0;
			const auto enough = [ & ] { return verified || eb.plan_count + stale_count >= want_paths; };
			const auto score  = [ & ]( const Vector3D& from, const Vector3D& to, const int ticks, const float turn ) {
				return aim_err( from.x, from.y, to.x, to.y, aim_at( ticks ) ) + turn * k_turn_cost;
			};

			if ( const float sp = TrickCore::Length2D( root.velocity ); sp > 30.f ) {
				eb.course_yaw   = std::atan2( root.velocity.y, root.velocity.x ) * k_rad2deg;
				eb.course_valid = true;
			} else
				eb.course_valid = false;

			// lip target: 9 lanes across the path near first contact, the boundary nearest the path
			eb.edge_target_valid = false;
			if ( to_edge ) [ & ] {
				const float speed = TrickCore::Length2D( root.velocity );
				if ( speed < 30.f )
					return;
				const int probe_tick = std::clamp( reach_tick >= 0 ? reach_tick + 1 : max_ticks / 3, 1, std::max( 1, max_ticks ) );
				const float t        = static_cast< float >( probe_tick ) * k_ipt;
				const Vector3D p( root.origin.x + root.velocity.x * t, root.origin.y + root.velocity.y * t,
				                  root.origin.z + root.velocity.z * t - 0.5f * gravity * t * t );
				const Vector3D right( root.velocity.y / speed, -root.velocity.x / speed, 0.f );
				constexpr int k_lanes  = 9;
				constexpr float k_lane = 16.f, k_step_up = 18.f;
				float lane_z[ k_lanes ];
				bool lane_solid[ k_lanes ];
				for ( int i = 0; i < k_lanes; i++ ) {
					const float off = static_cast< float >( i - k_lanes / 2 ) * k_lane;
					const Vector3D c( p.x + right.x * off, p.y + right.y * off, p.z );
					CGameTrace tr{ };
					const bool hit = ray( "eb lanes", Vector3D( c.x, c.y, c.z + 16.f ), Vector3D( c.x, c.y, c.z - 128.f ), tr ) && tr.Fraction < 1.f;
					lane_solid[ i ] = hit;
					lane_z[ i ]     = hit ? tr.End.z : -99999.f;
				}
				float best_off = 0.f, best_dist = 99999.f;
				const float n       = static_cast< float >( probe_tick + 1 );
				const float max_lat = 30.f * k_ipt * n * ( n + 1.f ) * 0.5f + 16.f;
				for ( int i = 0; i < k_lanes - 1; i++ ) {
					const bool a = lane_solid[ i ], b = lane_solid[ i + 1 ];
					if ( a == b && ( !a || std::fabs( lane_z[ i ] - lane_z[ i + 1 ] ) < k_step_up ) )
						continue;
					const float mid      = static_cast< float >( i - k_lanes / 2 ) * k_lane + k_lane * 0.5f;
					const float air_sign = a == b ? ( lane_z[ i ] < lane_z[ i + 1 ] ? -1.f : 1.f ) : ( a ? 1.f : -1.f );
					const float off      = mid + air_sign * 8.f;
					if ( std::fabs( off ) > max_lat )
						continue;
					if ( set.max_angle < 180.f && eb.course_valid ) {
						const Vector3D q( p.x + right.x * off, p.y + right.y * off, 0.f );
						const float bearing = std::remainder( std::atan2( q.y - root.origin.y, q.x - root.origin.x ) * k_rad2deg - eb.course_yaw, 360.f );
						if ( std::fabs( bearing ) > set.max_angle )
							continue;
					}
					if ( const float d = std::fabs( off ); d < best_dist ) {
						best_dist = d;
						best_off  = off;
					}
				}
				if ( best_dist > 90.f )
					return;
				eb.edge_target       = Vector3D( p.x + right.x * best_off, p.y + right.y * best_off, p.z );
				eb.edge_target_valid = true;
			}( );
			eb.n_run++;

			const int run_ticks       = std::min( max_ticks, reach_tick + 1 + 10 );
			int total_predictions     = 0;
			const bool near_geometry  = every_tick || reach_tick <= 12;
			const BudgetAsk ask       = budget_ask( mode, near_geometry, set.effort, run_ticks );
			const int MAX_PREDICTIONS = ask.max_sims;
			Budget budget;
			const bool catch_up   = MovementInternal::CmdClockStart - eb.search_end < std::chrono::milliseconds( 2 );
			const double cmd_left = ( cmd_cap_share( set.effort, catch_up ) * 1000000.0 * k_ipt -
			                          std::chrono::duration< double, std::micro >( Clock::now( ) - MovementInternal::CmdClockStart ).count( ) ) *
			                        ( es_wants_clock ? 0.5 : 1.0 );
			budget.limit_us       = std::max( 0.0, std::min( ask.share * 1000000.0 * k_ipt, cmd_left ) );
			if ( dry || replan ) // a replan has a plan to fly meanwhile: its shapes go round over the cmds
				budget.limit_us *= 0.5;
			double worst_run_us = 0.0;
			bool run_cut        = false; // the last run ended on the budget, no verdict
			const int duck_retry  = 3;
			const bool duck_sweep = set.duck_timing;
			bool allow_duck       = set.type_duck;
			bool allow_stand      = set.type_stand;
			if ( !allow_duck && !allow_stand )
				allow_duck = allow_stand = true;
			if ( set.dont_unduck ) {
				allow_duck  = true;
				allow_stand = !keep_duck;
			} else if ( set.cur_stance ) {
				allow_duck  = user_duck;
				allow_stand = !allow_duck;
			}
			const bool lock_stance = replan && steer && set.keep_stance && ( eb.last_bug_duck == 1 ? allow_duck : allow_stand );
			const bool held_duck   = lock_stance && eb.predicted[ eb.replay_hits ].duck;
			if ( lock_stance ) {
				allow_duck  = eb.last_bug_duck == 1;
				allow_stand = !allow_duck;
			}
			int turn_rej   = 0; // plans over "max turn"
			bool same_plan = false; // the last run found a plan already in the list
			int stance_rej = 0, fake_rej = 0, contact_tick = -1, dup_runs = 0, dup_ticks = 0;
			memo.clear( );
			float contact_z = 0.f;
			int fam_now     = 0;
			const int probe_every = 2;
			int tail_cut_ticks    = 0;
			constexpr float k_eb_turn = 4.f;
			const float eb_cap        = std::clamp( set.max_angle, 15.f, 180.f );
			const bool user_move_dead = user_fwd == 0 && user_left == 0 && std::fabs( delta ) < 0.01f;
			// lip exit shape the next runs carry ( 0 = none ): kind 1 late / 2 hook, amt, contact tick, out side ( + right )
			int exit_kind    = 0;
			float exit_amt   = 0.f, exit_n = 0.f, exit_side = 1.f;
			// scout find the game runs ( variant 16 )
			const ScoutStep* script = nullptr;
			int script_last         = 0;
			bool script_duck        = false;
			int script_duck_at      = 0;

			// trial publishes mark the cmd as rebuilt: put the mark back with the input ( FixTickStart must still run on a no-find cmd )
			const std::uint32_t rebuilt = MovementInternal::MoveRebuiltCommand;
			shared::CommandBackup backup( *cmd, &eb.fault );
			if ( backup.count < 0 ) {
				MESSAGE_INFO( "[eb] cmd has too many sub-tick steps, no search" );
				break;
			}

			// one pass. duck_at = press held from this tick ( -1 = variant's own ), undo_at = released and left
			// released, bend = first |bend| ticks pushed across the velocity ( + right ), fraction = last tick's duty
			auto run_variant = [ & ]( const int v, const int duck_at, const int undo_at = -1, const float bend = 0.f ) {
				const double run_started = budget.used_us( );
				run_cut                  = false;
				Vector3D search_vel_backup;
				SimCmd c;
				float current = orig_view;
				int pending   = -1;
				Vector3D pending_pos;
				float pending_vz  = 0.f;
				float pending_before_vz = 0.f;
				bool pending_duck = false;
				bool fell         = false;
				State cur;
				const auto reset = [ & ] {
					eb.strafe_side     = 1.f;
					eb.strafe_last_yaw = orig_view;
					search_vel_backup  = root.velocity;
					c                  = SimCmd{ };
					c.view = c.move_yaw = orig_view;
					c.fwd              = user_fwd;
					c.left             = user_left;
					c.duck             = user_duck;
					current            = orig_view;
					contact_tick       = -1;
					pending            = -1;
					fell               = false;
					cur                = root;
				};
				reset( );

				const auto latch = [ & ]( const int tick_index, const Vector3D& end_pos, const float end_vz, const bool duck ) {
					if ( lock_stance && !( v == 16 && script_duck ) && eb.run_cmds[ 0 ].duck != held_duck ) // late duck: still standing is the same stance
						return;
					for ( int p = 0; p < eb.plan_count; p++ )
						if ( eb.plans[ p ].variant == v && ( eb.plans[ p ].end_pos - end_pos ).Length( ) < 4.f ) {
							same_plan = true;
							return;
						}
					if ( eb.plan_count >= k_plan_max )
						return;
					const float turn = path_turn( tick_index + 2, [ & ]( const int p ) { return p <= tick_index ? eb.run_cmds[ p ].origin : end_pos; } );
					if ( v >= 0 && turn > set.max_turn ) {
						turn_rej++;
						return;
					}
					Plan& pl = eb.plans[ eb.plan_count++ ];
					std::copy_n( eb.run_cmds.begin( ), tick_index + 1, pl.cmds.begin( ) );
					pl.ticks   = tick_index;
					pl.variant = v;
					pl.bend    = bend;
					pl.fam     = fam_now;
					pl.duck    = duck;
					pl.end_pos = end_pos;
					pl.end_vz  = end_vz;
					pl.turn    = turn;
				};
				const auto commit = [ & ]( float wish ) {
					c.move_yaw = commit_yaw( wish, c.fwd, c.left, std::atan2( cur.velocity.y, cur.velocity.x ) * k_rad2deg, eb.course_yaw, eb.course_valid,
					                         set.max_angle, TrickCore::Length2D( cur.velocity ) );
				};
				const auto auto_strafe_tick = [ & ]( const bool duck ) {
					c.duck            = duck;
					const auto strafe = auto_strafe( c.view, cur.velocity.x, cur.velocity.y, eb.strafe_side, eb.strafe_last_yaw );
					c.fwd             = 0;
					c.left            = strafe.left;
					commit( strafe.wish_yaw );
				};
				const auto strafe_to_edge = [ & ]( const bool duck ) {
					if ( !eb.edge_target_valid ) {
						auto_strafe_tick( duck );
						return;
					}
					c.duck            = duck;
					const float speed = TrickCore::Length2D( cur.velocity );
					if ( speed < 1.f ) {
						c.fwd = c.left = 0;
						return;
					}
					const Vector3D dir( cur.velocity.x / speed, cur.velocity.y / speed, 0.f );
					const Vector3D to( eb.edge_target.x - cur.origin.x, eb.edge_target.y - cur.origin.y, 0.f );
					const float along = to.x * dir.x + to.y * dir.y;
					const Vector3D lat( to.x - dir.x * along, to.y - dir.y * along, 0.f );
					if ( TrickCore::Length2D( lat ) < 1.f ) {
						auto_strafe_tick( duck );
						return;
					}
					c.fwd  = 1;
					c.left = 0;
					commit( std::atan2( lat.y, lat.x ) * k_rad2deg );
				};
				const auto replay_user_move = [ & ]( const bool duck ) {
					c.duck = duck;
					c.fwd  = user_fwd;
					c.left = user_left;
					if ( !large_delta( current, orig_view ) )
						current = std::remainder( current + delta, 360.f );
					c.move_yaw = current;
					c.view     = orig_view;
				};
				const auto strafe = [ & ]( const bool duck ) {
					if ( steer && !large_delta( current, orig_view ) ) {
						current = std::remainder( current + delta, 360.f );
						c.view  = current;
					}
					auto_strafe_tick( duck );
				};
				const auto turn_move = [ & ]( const float step, const bool duck ) {
					current    = std::remainder( current + step, 360.f );
					c.duck     = duck;
					c.fwd      = user_move_dead ? 1 : user_fwd;
					c.left     = user_left;
					c.move_yaw = current;
					c.view     = orig_view;
				};
				const auto side_wish = [ & ]( const float off, const bool duck ) {
					c.duck = duck;
					c.fwd  = 0;
					c.left = off > 0.f ? 1 : -1;
					commit( std::remainder( orig_view + off, 360.f ) );
				};

				// tick i's keys from cur ( state before it ) + this run's strafe / turn carry
				const auto input = [ & ]( const int i ) {
					if ( v < 0 ) {
						// verify: the held plan's own cmds, its last one kept for the confirm tick
						const int at = eb.replay_hits + i;
						if ( at <= eb.prediction_ticks )
							c = eb.predicted[ at ];
					} else
						c.duty = 1.f;
					switch ( v ) {
					case 0:
						c.duck = false;
						c.fwd = c.left = 0;
						c.move_yaw = orig_view;
						break;
					case 1:
						c.duck = true;
						c.fwd = c.left = 0;
						c.move_yaw = orig_view;
						break;
					case 2:
					case 3:
						if ( autostrafe )
							strafe( v == 3 );
						else
							replay_user_move( v == 3 );
						break;
					case 4:
					case 5:
						if ( autostrafe )
							replay_user_move( v == 5 );
						else
							strafe( v == 5 );
						break;
					case 6:
						if ( to_edge )
							strafe_to_edge( false );
						else
							strafe( false );
						break;
					case 7:
						if ( to_edge )
							strafe_to_edge( true );
						else
							strafe( true );
						break;
					case 8: turn_move( k_eb_turn, false ); break;
					case 9: turn_move( -k_eb_turn, true ); break;
					case 10: turn_move( -k_eb_turn, false ); break;
					case 11: turn_move( k_eb_turn, true ); break;
					case 12: side_wish( eb_cap, false ); break;
					case 13: side_wish( -eb_cap, true ); break;
					case 14: side_wish( std::sin( static_cast< float >( i + 1 ) * 0.85f ) * eb_cap * 0.65f, true ); break;
					case 15: strafe( ( i & 1 ) != 0 ); break;
					case 16: {
						const bool push = i <= script_last && script[ i ].push;
						c.duck          = script_duck && i >= script_duck_at;
						c.fwd           = push ? 1 : 0;
						c.left          = 0;
						c.move_yaw      = push ? script[ i ].yaw : orig_view;
						break;
					}
					}
					// square to velocity: +30 u/s lateral a tick; fractional last tick = keys held that part of it
					if ( i < static_cast< int >( std::ceil( std::fabs( bend ) ) ) ) {
						if ( TrickCore::Length2D( cur.velocity ) > 1.f ) {
							const float frac = std::min( 1.f, std::fabs( bend ) - static_cast< float >( i ) );
							c.fwd            = 1;
							c.left           = 0;
							c.duty           = frac;
							commit( std::atan2( cur.velocity.y, cur.velocity.x ) * k_rad2deg + ( bend > 0.f ? -90.f : 90.f ) );
						}
					}
					if ( exit_kind ) {
						const float push = exit_push( exit_kind, exit_amt, exit_n, i );
						if ( push != 0.f && TrickCore::Length2D( cur.velocity ) > 1.f ) {
							c.fwd  = 1;
							c.left = 0;
							c.duty = std::fabs( push );
							commit( std::atan2( cur.velocity.y, cur.velocity.x ) * k_rad2deg + ( ( push > 0.f ) == ( exit_side > 0.f ) ? -90.f : 90.f ) );
						}
					}
					if ( duck_at >= 0 )
						c.duck = i >= duck_at;
					if ( undo_at >= 0 && i >= undo_at )
						c.duck = false;
					if ( keep_duck )
						c.duck = true;
					if ( pending >= 0 )
						c.duck = eb.run_cmds[ pending ].duck || user_duck;
					c.origin         = cur.origin;
					eb.run_cmds[ i ] = c;
				};

				// loop top of tick i ( state before it = cur ): false = the run ends before tick i
				const auto top = [ & ]( const int i ) -> bool {
					if ( !( i < run_ticks || ( pending >= 0 && i < max_ticks ) ) || i >= k_max_ticks || ( v == 16 && i > script_last + 2 ) )
						return false;
					if ( const bool grounded = ( cur.flags & k_on_ground ) != 0; run_over( grounded, cur.velocity.z, fell ) ) {
						if ( grounded ) {
							contact_tick = i;
							contact_z    = cur.origin.z;
						}
						pending = -1;
						return false;
					}
					input( i );
					memo.key( key_of( c ), pending );
					if ( total_predictions >= MAX_PREDICTIONS || budget.expired( ) ) {
						run_cut = true;
						return false;
					}
					total_predictions++;
					return publish( *cmd, make_tape( c, cur, camera ) );
				};

				// tick i ran, cur = after it: true = the run is over
				const auto after = [ & ]( const int i, const State& s ) -> bool {
					cur = s;
					if ( s.move_type != MovementInternal::MOVETYPE_WALK ) {
						pending = -1;
						return true;
					}
					if ( pending >= 0 ) {
						const bool landed = ( s.flags & k_on_ground ) != 0;
						if ( landed ) {
							contact_tick = i + 1;
							contact_z    = s.origin.z;
						}
						if ( confirmed_candidate( landed, s.velocity.z, pending_before_vz, pending_vz, grav_tick, mode == 2 ) )
							latch( pending, pending_pos, pending_vz, pending_duck );
						pending = -1;
						return true;
					}
					BugTick ctx;
					ctx.vz0         = search_vel_backup.z;
					ctx.vz          = s.velocity.z;
					ctx.g           = grav_tick;
					ctx.was_falling = search_vel_backup.z < -6.f;
					ctx.on_ground   = ( s.flags & k_on_ground ) != 0;
					ctx.mode        = mode;
					bool bug_tick = edgebug_check( ctx, [ & ] { return near_edge( s ); }, [ & ] { return steep_ring( s ); }, [ & ] { return on_slant( s ); } );
					if ( bug_tick && !physical_bug( ctx.vz0, ctx.vz, grav_tick, TrickCore::Length2D( search_vel_backup ), TrickCore::Length2D( s.velocity ) ) ) {
						bug_tick = false;
						fake_rej++;
					}
					const bool bug_duck = ( s.flags & k_ducking ) != 0;
					if ( bug_tick && !( bug_duck ? allow_duck : allow_stand ) )
						stance_rej++;
					if ( bug_tick && ( bug_duck ? allow_duck : allow_stand ) ) {
						if ( !candidate_has_followup( i, max_ticks ) )
							return true;
						pending      = i;
						pending_pos  = s.origin;
						pending_vz   = s.velocity.z;
						pending_before_vz = ctx.vz0;
						pending_duck = bug_duck;
					}
					search_vel_backup = s.velocity;
					if ( pending < 0 && i > reach_tick && i + probe_every < run_ticks && ( ( i - reach_tick ) % probe_every ) == 0 &&
					     first_reach_tick( hull, s.origin, s.velocity, run_ticks - i - 1 ) < 0 ) {
						tail_cut_ticks += run_ticks - i - 1;
						return true;
					}
					return false;
				};

				// keys that follow a finished run of this search to its end = that run again: its outcome, no trial
				if ( v >= 0 && !memo.runs.empty( ) ) {
					memo.replay( );
					for ( int i = 0;; i++ ) {
						if ( const auto* r = memo.ended( i ) ) {
							contact_tick = r->contact;
							contact_z    = r->contact_z;
							dup_runs++;
							dup_ticks += r->len;
							return;
						}
						if ( i )
							cur = memo.before( i );
						pending = memo.pending_at( i );
						input( i );
						if ( !memo.follow( i, key_of( c ) ) )
							break;
					}
					reset( );
				}

				memo.start( );
				bool faulted = false;
				if ( top( 0 ) ) {
					RunCommandTrial::Run( host.controller, host.pawn, cmd, host.before, k_max_ticks, [ & ]( int tick ) -> bool {
						State s;
						if ( !read_state( s ) ) {
							faulted = true;
							pending = -1;
							return true;
						}
						memo.state( s );
						return after( tick - 1, s ) || !top( tick );
					} );
					if ( faulted )
						MESSAGE_INFO( "[eb] trial state unreadable" );
				}
				memo.finish( !run_cut && !faulted && v != 16, contact_tick, contact_z ); // 16 stops right after its bug
				worst_run_us = std::max( worst_run_us, budget.used_us( ) - run_started );
			};

			int best_contact         = -1;
			const int replay_variant = autostrafe ? 4 : 2;
			int sweep_center[ 8 ];
			for ( int& x : sweep_center )
				x = -1;
			bool sweep_approx[ 8 ]{ };
			bool base_ran[ 8 ]{ };
			int base_runs = 0, sweep_runs = 0, release_runs = 0;
			const int first_variant = ( eb.last_variant > 0 && eb.last_variant < search_count ) ? eb.last_variant : 0;
			const auto variant_at   = [ & ]( const int idx ) { return idx == 0 ? first_variant : ( idx == first_variant ? 0 : idx ); };
			const auto out_of_budget = [ & ] { return total_predictions + scout.runs > 0 && ( total_predictions >= MAX_PREDICTIONS || budget.cannot_fit( worst_run_us ) ); };
			int base_contact[ 8 ];
			float base_contact_z[ 8 ]{ };
			for ( int& x : base_contact )
				x = -1;

			if ( verify ) {
				fam_now = eb.last_fam;
				run_variant( -1, -1 );
				verified = eb.plan_count > 0;
				if ( !verified ) {
					MESSAGE_INFO( "[eb] drop why=verify at %d/%d", eb.replay_hits, eb.prediction_ticks );
					eb.found       = false; // like spent: the duck hold stays
					eb.replay_hits = 0;
				}
			}

			// WORK CARRY: no snapshots, so a cut search costs whole runs. A search the budget cut with no plan leaves how
			// many later-pass jobs ( press / release / wide / bend / shape ) it got through: the next cmd of the same fall skips
			// those and spends its budget on the ones not tried yet ( wraps when nothing is left )
			int skip_jobs = !verify && eb.resume_cmd + 1 == cmd->CommandNumber ? eb.resume_jobs : 0;
			int job             = 0;
			int jobs_run        = 0;
			const auto take     = [ & ] {
				if ( job++ < skip_jobs )
					return false;
				jobs_run++;
				return true;
			};

			// SCOUT: shapes on the air model, finds run through the game ( eb_scout.h )
			int scout_ok = 0, scout_bad = 0;
			const auto scout_pass = [ & ] {
				scout.runs = scout.ticks = scout.clear.count = 0;
				// mouse rate is your own keys: runs with autostrafe to edge off too, the shapes do not
				const bool rate_on = ( user_fwd || user_left ) && std::fabs( delta ) >= 0.05f;
				if ( !set.scout || !( autostrafe || rate_on ) || verified || !host.services )
					return;
				const auto pawn = reinterpret_cast< std::uintptr_t >( host.pawn );
				const auto rest = [ & ] {
					return TrickCore::Read< float >( host.services, TrickCore::Field( "CCSPlayer_MovementServices", "m_flAccumulatedJumpError" ), 0.f );
				};
				AirModel::Build( pawn, host.services, scout.rules );
				scout.duck_rules = scout.rules;
				scout.duck_rules.MaxSpeed *= ( 1.f * 0.34f + 1.f ) - 1.f;
				bool read = false;
				RunCommandTrial::CommandStart( host.controller, host.pawn, cmd, [ & ] {
					scout.root             = { };
					scout.root.Remainder   = rest( );
					scout.root.Friction    = TrickCore::PositiveOr( TrickCore::Read< float >( host.services, TrickCore::Field( "CPlayer_MovementServices_Humanoid", "m_flSurfaceFriction" ), 1.f ), 1.f );
					scout.root.ApexPending = TrickCore::Read< bool >( host.services, TrickCore::Field( "CCSPlayer_MovementServices", "m_bJumpApexPending" ), false );
					read                   = true;
				} );
				if ( !read )
					return;
				scout.root.Origin   = root.origin;
				scout.root.Velocity = root.velocity;
				scout.root.Ducked   = ( root.flags & k_ducking ) != 0;
				scout.limit         = std::min( run_ticks, k_max_ticks );
				scout.half_gravity  = grav_tick;
				scout.course_yaw    = eb.course_yaw;
				scout.course_valid  = eb.course_valid;
				scout.cone          = set.max_angle;
				scout.strict        = mode == 2;
				// a find still needs its run through the game: ~60 us + ~25 us a tick ( log 12-13 )
				const double spare = std::min( budget.limit_us * 0.25, 60.0 + 25.0 * ( reach_tick + 6 ) );
				const auto expired = [ & ] { return budget.used_us( ) + spare >= budget.limit_us || enough( ); };
				// the first ticks of a stance you are not in, as the game runs them
				const auto settle = [ & ]( const bool duck ) {
					scout.stance.clear( );
					if ( scout.root.Ducked == duck && ( ( root.held & IN_DUCK ) != 0 ) == duck )
						return;
					SimCmd c;
					c.view = c.move_yaw = camera;
					c.duck = duck;
					State cur = root;
					if ( !publish( *cmd, make_tape( c, cur, camera ) ) )
						return;
					RunCommandTrial::Run( host.controller, host.pawn, cmd, host.before, 8, [ & ]( int ) -> bool {
						State s;
						total_predictions++;
						if ( !read_state( s ) || ( s.flags & k_on_ground ) || std::fabs( s.velocity.z - cur.velocity.z + 2.f * grav_tick ) > 0.05f )
							return true;
						const bool ducked = ( s.flags & k_ducking ) != 0, settled = ducked == duck && ( ( cur.flags & k_ducking ) != 0 ) == duck;
						scout.stance.push_back( { s.origin.z, s.velocity.z, rest( ), ducked } );
						cur = s;
						return settled || !publish( *cmd, make_tape( c, cur, camera ) );
					} );
				};
				const bool first_duck = scout.root.Ducked;
				// a ducked tick pushes x0.34: from standing the duck waits for the lip
				const bool late_duck  = set.duck_timing && !first_duck && !user_duck && !( root.held & IN_DUCK );
				const float shift     = static_cast< float >( cmd->CommandNumber * 0.6180339887498949 - std::floor( cmd->CommandNumber * 0.6180339887498949 ) ) - 0.5f;
				const int full_limit  = scout.limit;
				struct
				{
					bool on = false, ready = false;
					std::vector< ScoutStance > ticks;
					float horizon = 1.f;
					int touch     = -1;
				} stances[ 2 ];
				stances[ 0 ].on  = allow_stand;
				stances[ 1 ].on  = allow_duck;
				const auto found = [ & ]( const Scout::Out& at, const std::array< ScoutStep, 129 >& steps ) {
					for ( int p = 0; p < eb.plan_count; p++ )
						if ( eb.plans[ p ].variant == 16 && ( eb.plans[ p ].end_pos - at.at ).Length( ) < 4.f )
							return true;
					for ( int p = 0; p < stale_count; p++ )
						if ( ( stale[ p ] - at.at ).Length( ) < 4.f )
							return true;
					const float turn = path_turn( at.tick + 2, [ & ]( const int p ) { return p <= at.tick ? scout.flown[ p ].Origin : at.at; } );
					if ( turn > set.max_turn ) {
						turn_rej++;
						return false;
					}
					if ( replan && stale_count < k_plan_max && keep_plan( score( root.origin, at.at, at.tick, turn ), held_err ) ) {
						stale[ stale_count++ ] = at.at;
						return true;
					}
					script          = steps.data( );
					script_last     = at.tick;
					script_duck_at  = at.duck;
					const int plans = eb.plan_count;
					same_plan       = false;
					run_variant( 16, -1 );
					if ( eb.plan_count > plans )
						scout_ok++;
					else if ( !same_plan && !run_cut )
						scout_bad++;
					return eb.plan_count > plans || same_plan;
				};
				const auto go = [ & ]( const int duck, const Shape shape, const float side, const int tier, const float speed ) {
					auto& st = stances[ duck ];
					if ( !st.on || expired( ) )
						return;
					scout.limit      = full_limit;
					const bool rate  = scout.rate_turn != 0.f;
					scout.late_duck  = duck && late_duck;
					if ( !st.ready ) {
						settle( duck && !late_duck );
						st.ready              = true;
						st.ticks              = scout.stance;
						scout.horizon         = static_cast< float >( full_limit );
						scout.rate_turn       = 0.f; // the shapes' horizon: no push
						const Scout::Out flat = scout.run( Shape::soft, 1.f, 0.f );
						scout.rate_turn       = rate ? delta : 0.f;
						st.horizon            = static_cast< float >( std::clamp( flat.end != Scout::End::open ? flat.tick + 1 : reach_tick + 6, 1, full_limit ) );
					} else
						scout.stance = st.ticks;
					scout.horizon    = st.horizon;
					scout.touch_tick = rate ? -1 : st.touch;
					// the lips are known: nothing to fly for past the last one ( shapes only: your keys fly a path of their own )
					if ( !rate && st.touch >= 0 )
						scout.limit = std::min( full_limit, st.touch + 3 );
					script_duck      = duck != 0;
					fam_now          = rate ? 17 : 10 + static_cast< int >( shape );
					const float cap  = Scout::push_cap( duck && !late_duck ? scout.duck_rules : scout.rules );
					const float from = rate || !tier ? 0.f : shape_effort( shape, k_scout_turn[ tier - 1 ] * set.max_turn, st.horizon, speed, cap );
					const float to   = rate ? 1.f : shape_effort( shape, k_scout_turn[ tier ] * set.max_turn, st.horizon, speed, cap );
					if ( to > from )
						scout.search( shape, side, from, to, 5, shift, 9, expired, found );
					if ( !rate )
						st.touch = scout.touch_tick;
				};
				// gentlest first: a harder tier only when every shape of the one before came up empty. Nothing new turns up in an empty
				// tier a cmd later ( same path, less time ), so the next cmd goes on where this one stopped
				const bool carry  = eb.resume_cmd + 1 == cmd->CommandNumber && !eb.found;
				const int total   = k_scout_tiers * k_scout_jobs;
				const int start   = carry ? eb.scout_job % total : replan ? eb.scout_job % k_scout_jobs : 0;
				const float speed = TrickCore::Length2D( root.velocity );
				// mouse rate: the path you are flying turned less, your stance first. Lab: first when the shapes are off ( 5.8 -> 8.6 % ),
				// before them it costs them 0.7 pts, so after
				const auto rate_pass = [ & ] {
					if ( !rate_on )
						return;
					scout.rate_turn = delta;
					scout.rate_yaw  = orig_view + std::atan2( static_cast< float >( user_left ), static_cast< float >( user_fwd ) ) * k_rad2deg;
					for ( int d = 0; d < 2 && !expired( ); d++ )
						go( ( d == 0 ) == first_duck ? 1 : 0, Shape::soft, 1.f, 0, speed );
					scout.rate_turn = 0.f;
				};
				if ( !autostrafe )
					rate_pass( );
				eb.scout_job = 0;
				for ( int j = 0; j < total && autostrafe && !expired( ); j++ ) {
					const int job  = ( start + j ) % total;
					const int tier = job / k_scout_jobs, at = job % k_scout_jobs;
					if ( eb.plan_count + stale_count > 0 && at == 0 && j )
						break; // paths of this tier only: no harder one next to a gentle plan
					go( ( ( at & 1 ) != 0 ) == first_duck ? 0 : 1, static_cast< Shape >( at / 4 ), ( at & 2 ) ? -1.f : 1.f, tier, speed );
					if ( eb.scout_job = job; !expired( ) ) {
						eb.scout_job++;
						if ( run_ticks > reach_tick + 10 ) // a window cut short leaves ticks unflown
							eb.dry_jobs++;
					}
				}
				if ( autostrafe )
					rate_pass( );
			};
			scout_pass( );
			// the passes below never had a first find after a scout that ran ( log 12-16: 0 of 105, lab 0 of 4044 ): only without one, or when
			// the game refused its finds ( air model off )
			const bool native = scout.runs == 0 || !autostrafe || ( scout_bad > 0 && eb.plan_count == 0 ) || TrickCore::Length2D( root.velocity ) < 1.f;
			if ( native || eb.plan_count > 0 )
				eb.dry_jobs = 0;

			// PASS 0: every variant once, from where the last cmd's budget cut it
			const int base_rot = !verify && eb.resume_cmd + 1 == cmd->CommandNumber ? eb.base_rot : 0;
			int base_used = 0, base_last = -1;
			bool base_cut = false;
			for ( int idx = 0; native && idx < search_count && !enough( ); idx++ ) {
				const int v = variant_at( base_slot( idx, search_count, base_rot ) );
				if ( user_move_dead && ( v == replay_variant || v == replay_variant + 1 ) )
					continue;
				if ( ( !to_edge || !eb.edge_target_valid ) && ( v == 6 || v == 7 ) )
					continue;
				if ( !allow_duck && ( v & 1 ) )
					continue;
				if ( keep_duck && !( v & 1 ) )
					continue;
				if ( out_of_budget( ) ) {
					base_used = idx;
					base_cut  = true;
					break;
				}
				run_variant( v, -1 );
				base_last = idx;
				base_runs++;
				base_ran[ v ]       = true;
				base_contact[ v ]   = contact_tick;
				base_contact_z[ v ] = contact_z;
				best_contact        = std::max( best_contact, contact_tick );
				sweep_center[ v ]   = contact_tick > 0 ? contact_tick : reach_tick + 1;
				sweep_approx[ v ]   = contact_tick <= 0;
			}
			// a run the budget ended mid-way gave no verdict: next cmd starts on it
			if ( run_cut && base_last >= 0 && eb.plan_count == 0 ) {
				base_used = base_last;
				base_cut  = true;
			}

			// PASS 0b: LIP REFINE: zero move pushed square to the path for b ticks, grid +-2 +-6 +-12, then bisect between a b that
			// lands on the lip and one that misses it
			int refine_runs = 0;
			const auto refine_pass = [ & ] {
				if ( set.lip_refine && autostrafe && near_geometry && eb.plan_count == 0 ) {
					constexpr float k_grid[] = { 2.f, -2.f, 6.f, -6.f, 12.f, -12.f };
					fam_now                  = 5;
					for ( int v = 0; v < 2 && eb.plan_count == 0 && !out_of_budget( ); v++ ) {
						if ( !base_ran[ v ] || ( v == 0 && !allow_stand ) )
							continue;
						float val[ 7 ], cz[ 7 ];
						int con[ 7 ], n = 0;
						val[ n ] = 0.f;
						con[ n ] = base_contact[ v ];
						cz[ n++ ] = base_contact_z[ v ];
						for ( const float g : k_grid ) {
							if ( eb.plan_count || out_of_budget( ) || std::fabs( g ) >= static_cast< float >( run_ticks ) )
								break;
							run_variant( v, -1, -1, g );
							refine_runs++;
							val[ n ] = g;
							con[ n ] = contact_tick;
							cz[ n++ ] = contact_z;
						}
						int idx[ 7 ], order[ 6 ], no = 0;
						for ( int j = 0; j < n; j++ )
							idx[ j ] = j;
						std::sort( idx, idx + n, [ & ]( const int a, const int b ) { return val[ a ] < val[ b ]; } );
						for ( int j = 0; j + 1 < n; j++ )
							order[ no++ ] = j;
						std::sort( order, order + no, [ & ]( const int a, const int b ) {
							return std::fabs( val[ idx[ a ] ] + val[ idx[ a + 1 ] ] ) < std::fabs( val[ idx[ b ] ] + val[ idx[ b + 1 ] ] );
						} );
						int near_land = -1;
						for ( int j = 0; j < n; j++ )
							if ( con[ j ] >= 0 && ( near_land < 0 || std::fabs( val[ j ] ) < std::fabs( val[ near_land ] ) ) )
								near_land = j;
						const float lip   = near_land >= 0 ? cz[ near_land ] : 0.f;
						const auto on_lip = [ & ]( const int j ) { return con[ j ] >= 0 && std::fabs( cz[ j ] - lip ) < 1.f; };
						for ( int q = 0; q < no && near_land >= 0 && eb.plan_count == 0 && !out_of_budget( ); q++ ) {
							const int ja = idx[ order[ q ] ], jb = idx[ order[ q ] + 1 ];
							const bool la = on_lip( ja ), lb = on_lip( jb );
							if ( la == lb )
								continue;
							float land = la ? val[ ja ] : val[ jb ], miss = la ? val[ jb ] : val[ ja ];
							for ( int st = 0; st < set.refine_steps && eb.plan_count == 0 && !out_of_budget( ); st++ ) {
								const float mid = 0.5f * ( land + miss );
								run_variant( v, -1, -1, mid );
								refine_runs++;
								if ( contact_tick >= 0 && std::fabs( contact_z - lip ) < 1.f )
									land = mid;
								else
									miss = mid;
							}
						}
					}
				}
			};

			// PASS 0c: LIP EXIT ( exit_push ): base lands = late push out ( fam 8 ), base misses = hook in then out ( fam 9 ). Grid on
			// the amount until a run lands / misses unlike the first, then bisect the two. Amount 0 = off the lip for both ( late 0
			// = base on it, hook 0 = out from tick 0 )
			int exit_runs = 0;
			const auto exit_pass = [ & ] {
				if ( !set.lip_exit || !autostrafe || !near_geometry || eb.plan_count )
					return;
				float target_off = 0.f;
				if ( const float sp = TrickCore::Length2D( root.velocity ); eb.edge_target_valid && sp > 1.f )
					target_off = ( ( eb.edge_target.x - root.origin.x ) * root.velocity.y - ( eb.edge_target.y - root.origin.y ) * root.velocity.x ) / sp;
				constexpr float k_late[] = { 2.f, 4.f, 7.f, 11.f };
				constexpr float k_hook[] = { 0.15f, 0.25f, 0.35f, 0.45f };
				for ( int v = 0; v < 2 && !eb.plan_count && !out_of_budget( ); v++ ) {
					if ( !base_ran[ v ] || ( v == 0 && !allow_stand ) )
						continue;
					const bool inside = base_contact[ v ] >= 0;
					const float n     = static_cast< float >( inside ? base_contact[ v ] : reach_tick + 1 );
					const float known = exit_out_side( target_off, inside );
					for ( int sd = 0; sd < ( known != 0.f ? 1 : 2 ) && n >= 2.f && !eb.plan_count && !out_of_budget( ); sd++ ) {
						exit_kind     = inside ? 1 : 2;
						exit_side     = known != 0.f ? known : ( sd ? -1.f : 1.f );
						exit_n        = n;
						fam_now       = inside ? 8 : 9;
						bool have_lip = inside;
						float lip     = inside ? base_contact_z[ v ] : 0.f;
						const auto on_lip = [ & ] { return contact_tick >= 0 && have_lip && std::fabs( contact_z - lip ) < 1.f; };
						float lo = 0.f, hi = -1.f;
						for ( int g = 0; g < 4 && !eb.plan_count && !out_of_budget( ); g++ ) {
							const float amt = inside ? k_late[ g ] : std::max( 0.5f, k_hook[ g ] * n );
							if ( amt > n )
								break;
							exit_amt = amt;
							run_variant( v, -1 );
							exit_runs++;
							if ( !have_lip && contact_tick >= 0 ) { // base fell past everything: the first landing is the lip
								have_lip = true;
								lip      = contact_z;
							}
							if ( on_lip( ) != inside ) {
								hi = amt;
								break;
							}
							lo = amt;
						}
						for ( int st = 0; hi > 0.f && st < set.refine_steps && !eb.plan_count && !out_of_budget( ); st++ ) {
							exit_amt = 0.5f * ( lo + hi );
							run_variant( v, -1 );
							exit_runs++;
							( on_lip( ) == inside ? lo : hi ) = exit_amt;
						}
					}
				}
				exit_kind = 0;
			};
			// which of 0b / 0c spends the budget first flips every cmd ( exit is new, unscored: the log's fam 5 vs 8 / 9 finds say who wins )
			const bool exit_first = set.lip_exit && ( cmd->CommandNumber & 1 ) != 0;
			if ( native ) {
				if ( exit_first )
					exit_pass( );
				refine_pass( );
				if ( !exit_first )
					exit_pass( );
			}

			int sweep_first[ 8 ]{ }, sweep_last[ 8 ]{ };
			int wide_runs = 0, bend_runs = 0, eb_runs = 0;
			const auto later_passes = [ & ] {
				// PASS 1: DUCK TIMING around contact, even variants, round robin on the offset ( latest = nearest the lip first )
				int max_off = -1;
				for ( int v = 0; v < 8; v++ )
					sweep_first[ v ] = sweep_last[ v ] = 0;
				if ( duck_sweep && !enough( ) ) {
					for ( int v = 0; v < 8; v += 2 ) {
						sweep_last[ v ] = -1;
						if ( sweep_center[ v ] <= 0 )
							continue;
						sweep_last[ v ]  = std::min( sweep_center[ v ] - 1 + ( sweep_approx[ v ] ? 2 : 0 ), run_ticks - 1 );
						sweep_first[ v ] = std::max( base_ran[ v + 1 ] ? 1 : 0, sweep_center[ v ] - duck_retry - ( sweep_approx[ v ] ? 2 : 0 ) );
						max_off          = std::max( max_off, sweep_last[ v ] - sweep_first[ v ] );
					}
					for ( int off = 0; off <= max_off && !enough( ); off++ ) {
						for ( int idx = 0; idx < search_count && !enough( ); idx++ ) {
							const int v = variant_at( idx );
							if ( v & 1 )
								continue;
							const int k = sweep_last[ v ] - off;
							if ( sweep_last[ v ] < 0 || k < sweep_first[ v ] )
								continue;
							if ( out_of_budget( ) ) {
								off = max_off;
								break;
							}
							if ( allow_duck && take( ) ) {
								fam_now = 1;
								run_variant( v, k );
								sweep_runs++;
							}
							if ( allow_stand && !enough( ) && k >= 1 && !out_of_budget( ) && take( ) ) {
								fam_now = 2;
								run_variant( v, 0, k );
								release_runs++;
							}
						}
					}
				}

				// PASS 1b: FULL WINDOW: the rest latest first while budget lasts, duck only
				if ( duck_sweep && set.full_window && !enough( ) ) {
					for ( int k = run_ticks - 1; k >= 1 && !enough( ) && !out_of_budget( ); k-- )
						for ( int idx = 0; idx < search_count && !enough( ) && !out_of_budget( ); idx++ ) {
							const int v = variant_at( idx );
							if ( ( v & 1 ) || !base_ran[ v ] || ( sweep_last[ v ] >= 0 && k >= sweep_first[ v ] && k <= sweep_last[ v ] ) )
								continue;
							if ( allow_duck && take( ) ) {
								fam_now = 6;
								run_variant( v, k );
								wide_runs++;
							}
							if ( allow_stand && !enough( ) && ( base_ran[ v + 1 ] || !allow_duck ) && !out_of_budget( ) && take( ) ) {
								fam_now = 7;
								run_variant( v, 0, k );
								wide_runs++;
							}
						}
				}

				// PASS 2: BEND: turn the heading a few ticks ( lip crossed at the wrong phase ), smallest first
				if ( set.path_bend && autostrafe && near_geometry && eb.plan_count == 0 ) {
					fam_now                = 3;
					constexpr int k_bend[] = { 1, 2, 3, 4, 6, 8, 12 };
					for ( int b = 0; b < 2 * static_cast< int >( std::size( k_bend ) ) && !enough( ) && !out_of_budget( ); b++ ) {
						const int bend = ( b & 1 ) ? -k_bend[ b / 2 ] : k_bend[ b / 2 ];
						if ( std::abs( bend ) >= run_ticks )
							break;
						for ( int idx = 0; idx < search_count && !enough( ) && !out_of_budget( ); idx++ ) {
							const int v = variant_at( idx );
							if ( !base_ran[ v ] || !take( ) )
								continue;
							run_variant( v, -1, -1, static_cast< float >( bend ) );
							bend_runs++;
						}
					}
				}

				// PASS 3: EBANAT SHAPES
				if ( set.shapes && autostrafe && near_geometry && eb.plan_count == 0 ) {
					fam_now = 4;
					for ( int v = 8; v < 16 && !enough( ) && !out_of_budget( ); v++ ) {
						if ( ( keep_duck && ( v == 8 || v == 10 || v == 15 ) ) || !take( ) )
							continue;
						run_variant( v, -1 );
						eb_runs++;
					}
				}
			};
			if ( native )
				later_passes( );
			// carry wrapped ( every job left was tried last cmd ): start the later passes over in this cmd
			if ( native && skip_jobs > 0 && jobs_run == 0 && !enough( ) && !out_of_budget( ) ) {
				skip_jobs = 0;
				job       = 0;
				later_passes( );
			}

			const bool restored = backup.restore( );
			eb.fault            = eb.fault || !restored;
			MovementInternal::MoveRebuiltCommand = rebuilt;
			// cut by the budget with nothing found and new jobs run: the next cmd carries on after them, else start over
			const bool cut      = eb.plan_count == 0 && out_of_budget( ) && jobs_run > 0;
			eb.resume_jobs      = cut ? job - ( run_cut ? 1 : 0 ) : 0;
			eb.base_rot         = next_base_rot( base_rot, base_used, search_count, base_cut && eb.plan_count == 0 );
			eb.resume_cmd       = cmd->CommandNumber;
			eb.last_contact_tick = best_contact >= 0 ? best_contact : reach_tick;

			// pick the plan heading closest to where the mouse turns, curves cost too
			int sel       = -1;
			float sel_err = 0.f;
			for ( int p = 0; p < eb.plan_count; p++ ) {
				const Plan& pl  = eb.plans[ p ];
				const float err = score( pl.cmds[ 0 ].origin, pl.end_pos, pl.ticks, pl.turn );
				if ( sel < 0 || err < sel_err - 0.5f ) {
					sel     = p;
					sel_err = err;
				}
			}
			if ( replan && sel >= 0 ) {
				const bool keep = keep_plan( sel_err, held_err );
				MESSAGE_INFO( "[eb] steer %s at %d/%d best=%.1f cur=%.1f of %d steer=%.2f", keep ? "keep" : "swap", eb.replay_hits, eb.prediction_ticks, sel_err,
				              held_err, eb.plan_count, delta );
				if ( keep )
					sel = -1;
			}
			if ( sel >= 0 ) {
				const Plan& pl = eb.plans[ sel ];
				std::copy_n( pl.cmds.begin( ), pl.ticks + 1, eb.predicted.begin( ) );
				eb.found            = true;
				eb.prediction_ticks = pl.ticks;
				eb.replay_hits      = 0;
				eb.follow_end       = pl.end_pos;
				eb.follow_vz        = pl.end_vz;
				if ( pl.variant >= 0 ) { // a verified plan keeps what it was found as
					eb.last_variant = pl.variant;
					eb.last_bend    = pl.bend;
					eb.last_fam     = pl.fam;
				}
				eb.last_bug_duck    = pl.duck ? 1 : 0;
				eb.last_st          = ( allow_duck ? 1 : 0 ) | ( allow_stand ? 2 : 0 );
				{
					std::lock_guard lock( viz_mutex );
					viz.count = 0;
					for ( int p = 0; p <= pl.ticks; p++ )
						viz.path[ viz.count++ ] = pl.cmds[ p ].origin;
					viz.path[ viz.count++ ] = pl.end_pos;
					viz.pad                 = pl.end_pos;
					for ( int a = 0; a < eb.plan_count; a++ ) {
						int n = 0;
						for ( int p = 0; p <= eb.plans[ a ].ticks; p++ )
							viz.alt[ a ][ n++ ] = eb.plans[ a ].cmds[ p ].origin;
						viz.alt[ a ][ n++ ] = eb.plans[ a ].end_pos;
						viz.alt_count[ a ]  = n;
						viz.alt_pad[ a ]    = eb.plans[ a ].end_pos;
					}
					viz.alts     = eb.plan_count;
					viz.sel      = sel;
					viz.base     = cmd->CommandNumber;
					viz.alt_base = cmd->CommandNumber;
					viz.es       = false;
				}
				if ( !verified )
					eb.n_hit++;
			}
			// ver = held plan re-run natively ( 1 still an eb, re-aligned ), skip / jobs = carried / new later-pass jobs
			// win = slider window, run = trimmed window, reach = first hull contact, edge = lip found, sims = spent / ceiling,
			// us = spent / share, fam = picked plan's family ( 0 base 1 press 2 release 3 bend 4 ebanat 5 refine 6 / 7 wide
			// 8 / 9 lip exit late / hook, 10+ scout, 17 scout mouse rate ), lx = lip exit runs, xf = lip exit ran before refine this cmd
			eb.search_end = Clock::now( );
			// cu = cmd came back to back with the last search ( base 0.3 tick cap, not the effort one ), dup = runs / ticks a finished run
			// answered ( no trial ), sc = scout runs / ticks / finds the game kept / refused, turn = degrees the new plan's path turns, trej = plans over max turn,
			// dry = eb.dry_jobs, stale = replan finds no better than the held plan ( no game run )
			MESSAGE_INFO( "[eb] ver=%d skip=%d jobs=%d mode=%d win=%d run=%d reach=%d edge=%d vars=%d base=%d sw=%d rel=%d sims=%d/%d cut=%d us=%.0f/%.0f con=%d vz=%.2f found=%d "
			              "var=%d at=%d pth=%d/%d bd=%d bnd=%.2f ebv=%d rf=%d wd=%d fam=%d st=%d srej=%d bst=%d rs=%d frej=%d rot=%d cu=%d esh=%d dup=%d/%d lx=%d xf=%d sc=%d/%d/%d/%d turn=%.0f trej=%d dry=%d stale=%d",
			              verify ? ( verified ? 1 : 0 ) : -1, skip_jobs, jobs_run, mode, max_ticks, run_ticks, reach_tick, eb.edge_target_valid ? 1 : 0, search_count, base_runs, sweep_runs, release_runs,
			              total_predictions, MAX_PREDICTIONS, tail_cut_ticks, budget.used_us( ), budget.limit_us, best_contact, root.velocity.z,
			              eb.found ? 1 : 0, eb.last_variant, eb.found ? eb.prediction_ticks : -1, eb.plan_count, want_paths, bend_runs, eb.last_bend, eb_runs,
			              refine_runs, wide_runs, eb.last_fam, ( allow_duck ? 1 : 0 ) | ( allow_stand ? 2 : 0 ), stance_rej,
			              eb.found ? eb.last_bug_duck : -1, reach_solid ? 1 : 0, fake_rej, base_rot, catch_up ? 1 : 0, es_wants_clock ? 1 : 0, dup_runs, dup_ticks, exit_runs, exit_first ? 1 : 0,
			              scout.runs, scout.ticks, scout_ok, scout_bad, sel >= 0 ? eb.plans[ sel ].turn : -1.f, turn_rej, eb.dry_jobs, stale_count );
		} while ( false );

		// the held ( checked above ) or new plan's cmd for this tick
		if ( eb.found ) {
			const SimCmd& c = eb.predicted[ eb.replay_hits ];
			eb.ducked       = c.duck;
			eb.write_cmd    = cmd->CommandNumber;
			eb.write_tape   = make_tape( c, root, camera );
			eb.replay_hits++;
			return;
		}
		// after a ducked plan the duck stays held until the fall passes 40 u/s ( jump released in the air )
		if ( eb.ducked ) {
			SimCmd c;
			c.view = c.move_yaw = camera;
			c.fwd               = user_fwd;
			c.left              = user_left;
			c.duck              = true;
			eb.write_cmd        = cmd->CommandNumber;
			eb.write_tape       = make_tape( c, root, camera );
		}
	}

	// ==== edge skip on the eb's trial. apply ( no forward, side 450 in the yaw
	// frame t.yaw ) = keys in a silent move yaw; snapshots = runs from tick 0 again ====

	bool es_catch_up = false; // this cmd came back to back with the last search ( EdgeBug sets it before any search runs )

	struct EsSearch
	{
		CUserCmd* cmd = nullptr;
		State root;
		float camera = 0.f, friction = 1.f, max_speed = 250.f, aa = 12.f, wish = 30.f;
		Budget budget;
		int sims = 0, max_ticks = 0;
		float course_yaw = 0.f, max_bend = 180.f;
		int bends = 0, bugs = 0, chains = 0, cands = 0, twins = 0, runs = 0, found_bug = -1;
		bool cut = false, fault = false;
		bool out( ) const { return sims >= k_es_max_sims || budget.expired( ); }
	};

	// strafe tick: no forward, side 450 toward the turn ( neg = left ), frame = velocity yaw -+ the perfect angle
	SimCmd es_strafe( const EsSearch& x, const State& cur, const bool neg )
	{
		SimCmd t;
		t.view              = x.camera;
		const float ang     = es_perfect_angle( TrickCore::Length2D( cur.velocity ), x.aa, x.wish, x.friction, x.max_speed, k_ipt );
		const float vel_yaw = std::atan2( cur.velocity.y, cur.velocity.x ) * k_rad2deg;
		t.move_yaw          = neg ? vel_yaw - ang : vel_yaw + ang;
		t.left              = neg ? 1 : -1;
		return t;
	}

	SimCmd es_coast( const EsSearch& x )
	{
		SimCmd t;
		t.view = t.move_yaw = x.camera;
		return t;
	}

	bool es_bent_now( EsSearch& x, const State& s )
	{
		if ( !es_bent( std::atan2( s.velocity.y, s.velocity.x ) * k_rad2deg, x.course_yaw, TrickCore::Length2D( s.velocity ), x.max_bend ) )
			return false;
		x.bends++;
		return true;
	}

	bool es_slope_under( const Vector3D& at, const bool ducked )
	{
		CGameTrace tr{ };
		return trace( "es slope", at, Vector3D( at.x, at.y, at.z - 2.f ), Vector3D( -16.f, -16.f, 0.f ), Vector3D( 16.f, 16.f, ducked ? 54.f : 72.f ), tr ) &&
		       tr.Fraction < 1.f && tr.Normal.z > 0.f && tr.Normal.z < 0.7f;
	}

	// one trial from the cmd's start. in( i, cur ) = tick i's input ( nullptr = the run ends before it ), after( i, s ) = the state
	// after tick i ( true = over ). false = cut by the budget / unreadable: no verdict
	template < class In, class After >
	bool es_trial( EsSearch& x, In&& in, After&& after )
	{
		State cur = x.root;
		bool cut  = false;
		const auto next = [ & ]( const int i ) -> bool {
			if ( i >= k_max_ticks )
				return false;
			SimCmd* c = in( i, static_cast< const State& >( cur ) );
			if ( !c )
				return false;
			if ( x.out( ) ) {
				cut = true;
				return false;
			}
			c->origin = cur.origin;
			x.sims++;
			return publish( *x.cmd, make_tape( *c, cur, x.camera ) );
		};
		x.runs++;
		if ( next( 0 ) )
			RunCommandTrial::Run( host.controller, host.pawn, x.cmd, host.before, k_max_ticks, [ & ]( int tick ) -> bool {
				State s;
				if ( !read_state( s ) ) {
					x.fault = true;
					return true;
				}
				if ( after( tick - 1, static_cast< const State& >( s ) ) )
					return true;
				cur = s;
				return !next( tick );
			} );
		x.cut = x.cut || cut;
		return !cut && !x.fault;
	}

	// grab: ticks before prefix replay the plan, then a full strafe to one side ( turn side first ) every tick. A tick a duck
	// could land from ( may_land ) is a candidate; its twin presses duck there ( held till it lands, k_es_duck_hold ). On the lip = plan
	bool es_grab( EsSearch& x, const int prefix, const float ground_z, const bool first_neg, const int window )
	{
		const int last = std::min( prefix + window, k_max_ticks ) - 1;
		if ( prefix < 0 || last < prefix )
			return false;
		// necessary, never sufficient: duck hull grown by the tick's travel, swept from the +9 start down past the catch band.
		// empty = no floor. start solid ( wall in the box ) = can't tell, sim it
		const auto may_land = [ & ]( const State& s ) {
			if ( !es_band_reachable( s.origin.z, s.velocity.z, ground_z, k_ipt ) )
				return false;
			const float top = s.origin.z + 9.f + std::max( s.velocity.z, 0.f ) * k_ipt;
			const float r   = ( TrickCore::Length2D( s.velocity ) + 30.f ) * k_ipt + 1.f;
			CGameTrace tr{ };
			if ( !trace( "es may land", Vector3D( s.origin.x, s.origin.y, top + 1.f ), Vector3D( s.origin.x, s.origin.y, ground_z - 4.5f ),
			             Vector3D( -16.f - r, -16.f - r, 0.f ), Vector3D( 16.f + r, 16.f + r, 54.f ), tr ) )
				return true;
			return TrickCore::StartSolid( tr ) || tr.Fraction < 1.f;
		};
		for ( int pass = 0; pass < 2; pass++ ) {
			const bool neg = ( pass == 0 ) == first_neg;
			x.chains++;
			constexpr int k_max_cand = 60;
			int cand[ k_max_cand ];
			int n_cand = 0, pending = -1, strafe_end = prefix - 1;
			const bool ok = es_trial(
				x,
				[ & ]( const int i, const State& cur ) -> SimCmd* {
					if ( i < prefix )
						return &es.plan[ i ];
					if ( i > last )
						return nullptr;
					es.plan[ i ] = es_strafe( x, cur, neg );
					pending      = may_land( cur ) ? i : -1;
					strafe_end   = i;
					return &es.plan[ i ];
				},
				[ & ]( const int i, const State& s ) -> bool {
					if ( i < prefix )
						return false;
					// landed without the duck: never taken on this tick
					if ( ( s.flags & k_on_ground ) || s.move_type != MovementInternal::MOVETYPE_WALK || es_bent_now( x, s ) )
						return true;
					if ( pending == i && n_cand < k_max_cand )
						cand[ n_cand++ ] = i;
					return es_below_lip( s.origin.z, s.velocity.z, ground_z );
				} );
			if ( !ok )
				return false;
			x.cands += n_cand;
			for ( int c = 0; c < n_cand; c++ ) {
				const int k   = cand[ c ];
				bool landed   = false;
				int land_tick = -1;
				Vector3D land;
				const bool twin_ok = es_trial(
					x,
					[ & ]( const int i, const State& ) -> SimCmd* {
						if ( i < k )
							return &es.plan[ i ];
						if ( i > k + k_es_duck_hold )
							return nullptr;
						es.twin[ i ]      = i <= strafe_end ? es.plan[ i ] : es_coast( x );
						es.twin[ i ].duck = true;
						return &es.twin[ i ];
					},
					[ & ]( const int i, const State& s ) -> bool {
						if ( i < k )
							return false;
						if ( s.flags & k_on_ground ) {
							landed    = true;
							land_tick = i;
							land      = s.origin;
							return true;
						}
						return s.move_type != MovementInternal::MOVETYPE_WALK || es_below_lip( s.origin.z, s.velocity.z, ground_z );
					} );
				x.twins++;
				if ( !twin_ok )
					return false;
				if ( landed && es_on_lip( land.z, ground_z ) ) {
					std::copy( es.twin.begin( ) + k, es.twin.begin( ) + land_tick + 1, es.plan.begin( ) + k );
					es.last          = land_tick;
					es.plan_ground_z = ground_z;
					es.land_pos      = land;
					return true;
				}
			}
		}
		return false;
	}

	// family: per side ( turn side first ) strafe n = 0..4 ticks, then no input, never duck. First tick vz rises airborne = bug
	// ( unless a steep slope sits under both ends ), then ledge grab onto its end z. A rise always ends the run
	bool es_family( EsSearch& x, const bool first_neg )
	{
		for ( int side = 0; side < 2; side++ ) {
			const bool neg = ( side == 0 ) == first_neg;
			// n = 0 never strafes: same run on both sides, once
			for ( int n = side == 0 ? 0 : 1; n <= 4; n++ ) {
				if ( x.out( ) )
					return false;
				float prev_vz     = x.root.velocity.z;
				Vector3D prev_end = x.root.origin;
				bool prev_ducked  = ( x.root.flags & k_ducking ) != 0;
				int bug_at        = -1;
				float bug_z       = 0.f;
				const bool ok     = es_trial(
					x,
					[ & ]( const int i, const State& cur ) -> SimCmd* {
						if ( i >= x.max_ticks )
							return nullptr;
						es.plan[ i ] = i < n ? es_strafe( x, cur, neg ) : es_coast( x );
						return &es.plan[ i ];
					},
					[ & ]( const int i, const State& s ) -> bool {
						if ( ( s.flags & k_on_ground ) || s.move_type != MovementInternal::MOVETYPE_WALK || es_bent_now( x, s ) )
							return true;
						const bool ducked = ( s.flags & k_ducking ) != 0;
						if ( s.velocity.z > prev_vz ) {
							if ( !es_slope_under( s.origin, ducked ) || !es_slope_under( prev_end, prev_ducked ) ) {
								x.bugs++;
								bug_at = i;
								bug_z  = s.origin.z;
							}
							return true;
						}
						prev_vz     = s.velocity.z;
						prev_end    = s.origin;
						prev_ducked = ducked;
						return false;
					} );
				if ( !ok )
					return false;
				if ( bug_at >= 0 && bug_at + 1 < x.max_ticks && es_grab( x, bug_at + 1, bug_z, true, x.max_ticks - ( bug_at + 1 ) ) ) {
					x.found_bug = bug_at;
					return true;
				}
			}
		}
		return false;
	}

	// pre, every cmd: z of the last walk tick, which way the velocity turns
	void es_track( const PreState& pre, const bool alive, const std::uint8_t move_type, const std::uint32_t command )
	{
		if ( !alive ) {
			es.had_ground = false;
			es.yaw_valid  = false;
			return;
		}
		if ( pre.OnGround && move_type == MovementInternal::MOVETYPE_WALK ) {
			es.ground_z   = pre.Origin.z;
			es.had_ground = true;
			es.ground_cmd = command;
		}
		const float yaw = std::atan2( pre.Velocity.y, pre.Velocity.x ) * k_rad2deg;
		es.turn_left    = es.yaw_valid && std::remainder( yaw - es.prev_yaw, 360.f ) > 0.f;
		es.prev_yaw     = yaw;
		es.yaw_valid    = true;
	}

	// reach test: duck-grown hull along the window's ballistic arc ( 3 chords ) hits something. no verdict = search
	bool es_reach( const Vector3D& origin, const Vector3D& vel, const bool ducked, const float grav, const int max_ticks )
	{
		const float window = static_cast< float >( max_ticks ) * k_ipt;
		const float grow   = 2.f + 30.f * 4.f * window;
		const float seg_t  = window / 3.f;
		const Vector3D mins( -16.f - grow, -16.f - grow, ducked ? -10.f : -1.f );
		const Vector3D maxs( 16.f + grow, 16.f + grow, 72.f + grav * seg_t * seg_t * 0.125f );
		Vector3D prev = origin;
		for ( int seg = 1; seg <= 3; seg++ ) {
			const float ts = seg_t * static_cast< float >( seg );
			const Vector3D p( origin.x + vel.x * ts, origin.y + vel.y * ts, origin.z + vel.z * ts - 0.5f * grav * ts * ts );
			CGameTrace tr{ };
			if ( !trace( "es reach", prev, p, mins, maxs, tr ) || TrickCore::StartSolid( tr ) || tr.Fraction < 1.f )
				return true;
			prev = p;
		}
		return false;
	}

	int es_window( const EsSettings& set )
	{
		return std::clamp( static_cast< int >( std::round( set.predict_time / k_ipt ) ), 2, k_max_ticks );
	}

	// search: walked off ( 1..6 cmds after a walk tick ) = grab back onto that ground, else something in reach = bug family
	bool es_search( CUserCmd* cmd, const PreState& pre, const State& root, const EsSettings& set, const float camera )
	{
		EsSearch x;
		x.cmd       = cmd;
		x.root      = root;
		x.camera    = camera;
		x.friction  = pre.SurfaceFriction;
		x.max_speed = pre.MaxSpeed;
		x.aa        = MovementInternal::ConVarFloat( "sv_airaccelerate", 12.f );
		x.wish      = MovementInternal::ConVarFloat( "sv_air_max_wishspeed", 30.f );
		x.max_ticks = es_window( set );
		const int air       = static_cast< int >( cmd->CommandNumber - es.ground_cmd );
		const bool walk_off = es_walk_off( es.had_ground, air );

		// 0.15 x depth of a 128 tick, inside the cmd clock every search shares ( the eb's, same cap ). catch up = read before
		// the eb searched this cmd ( its search_end is this cmd's by now )
		const double cmd_left = cmd_cap_share( GET_VARIABLE( g_variables.m_mv_edge_bug_search_effort, float ), es_catch_up ) * 1000000.0 * k_ipt -
		                        std::chrono::duration< double, std::micro >( Clock::now( ) - MovementInternal::CmdClockStart ).count( );
		x.budget.limit_us = std::max( 0.0, std::min( 0.15 * static_cast< double >( set.depth ) * 1000000.0 / 128.0, cmd_left ) );

		x.course_yaw = std::atan2( root.velocity.y, root.velocity.x ) * k_rad2deg;
		x.max_bend   = TrickCore::Length2D( root.velocity ) > 1.f ? set.max_angle : 180.f;

		// trial publishes mark the cmd as rebuilt: put the mark back with the input
		const std::uint32_t rebuilt = MovementInternal::MoveRebuiltCommand;
		shared::CommandBackup backup( *cmd, &eb.fault );
		if ( backup.count < 0 ) {
			MESSAGE_INFO( "[es] cmd has too many sub-tick steps, no search" );
			return false;
		}

		int src = 0;
		if ( walk_off && es_grab( x, 0, es.ground_z, es.turn_left, x.max_ticks ) )
			src = 1;

		bool reach = false;
		if ( !src ) {
			reach = es_reach( root.origin, root.velocity, ( root.flags & k_ducking ) != 0, pre.Gravity * pre.GravityScale, x.max_ticks );
			if ( reach && es_family( x, es.turn_left ) )
				src = 2;
		}

		const bool restored = backup.restore( );
		eb.fault            = eb.fault || !restored;
		MovementInternal::MoveRebuiltCommand = rebuilt;
		if ( x.runs )
			eb.search_end = Clock::now( );

		// src 1 walk off 2 bug family, runs = trials, cand = duck ticks found, twins = tried, cut = budget ended it, at = landing tick
		if ( walk_off || reach )
			MESSAGE_INFO( "[es] src=%d wo=%d air=%d gz=%.2f z=%.2f vz=%.2f turn=%d win=%d reach=%d runs=%d chains=%d bugs=%d cand=%d twins=%d sims=%d cut=%d "
			              "us=%.0f/%.0f bug=%d at=%d bend=%d/%.0f depth=%d eb=%d",
			              src, walk_off ? 1 : 0, air, es.ground_z, root.origin.z, root.velocity.z, es.turn_left ? 1 : 0, x.max_ticks, reach ? 1 : 0, x.runs,
			              x.chains, x.bugs, x.cands, x.twins, x.sims, x.cut ? 1 : 0, x.budget.used_us( ), x.budget.limit_us, x.found_bug, src ? es.last : -1,
			              x.bends, x.max_bend, set.depth, set.use_eb ? 1 : 0 );
		if ( x.fault )
			MESSAGE_INFO( "[es] trial state unreadable" );
		if ( !src || !restored )
			return false;

		es.active     = true;
		es.active_cmd = cmd->CommandNumber;
		es.hit        = 0;
		{
			std::lock_guard lock( viz_mutex );
			viz.count = 0;
			for ( int i = 0; i <= es.last; i++ )
				viz.path[ viz.count++ ] = es.plan[ i ].origin;
			viz.path[ viz.count++ ] = es.land_pos;
			viz.pad                 = es.land_pos;
			viz.alts                = 0;
			viz.sel                 = -1;
			viz.base                = cmd->CommandNumber;
			viz.alt_base            = cmd->CommandNumber;
			viz.es                  = true;
		}
		return true;
	}

	// landed: on the lip it aimed at = an edge skip ( sound unless the eb's rang since the plan was found )
	void es_landed( const std::uint32_t command, const float z, const EsSettings& set )
	{
		const bool on_lip              = es_on_lip( z, es.plan_ground_z );
		const std::uint32_t eb_sound   = MovementInternal::EdgeBugSoundCommand;
		const bool eb_rang             = eb_sound && eb_sound >= es.active_cmd;
		if ( on_lip )
			++MovementInternal::EdgeSkipFired;
		MESSAGE_INFO( "[es] landed hit=%d last=%d gz=%.2f z=%.2f lip=%d eb_rang=%d", es.hit - 1, es.last, es.plan_ground_z, z, on_lip ? 1 : 0, eb_rang ? 1 : 0 );
		if ( on_lip && !eb_rang && set.sound > 0 ) {
			MovementInternal::EdgeSkipSoundCommand = command;
			Movement::PlayTrickSound( set.use_eb ? Movement::trick_sound_eb : Movement::trick_sound_es );
		}
	}

	// post with a plan: landed = over, spent / off its path = dropped ( searched again this cmd ), else this tick's cmd
	bool es_fly( CUserCmd* cmd, const EsSettings& set, const float camera )
	{
		State root;
		if ( !capture_root( cmd, root ) ) {
			MESSAGE_INFO( "[es] drop why=native at %d/%d", es.hit, es.last );
			es_reset( );
			return false;
		}
		if ( root.flags & k_on_ground ) {
			es_landed( cmd->CommandNumber, root.origin.z, set );
			es_reset( );
			return false;
		}
		if ( es.hit > es.last ) {
			MESSAGE_INFO( "[es] missed spent=%d z=%.2f gz=%.2f", es.last, root.origin.z, es.plan_ground_z );
			es_reset( );
			return false;
		}
		if ( const float dist = ( root.origin - es.plan[ es.hit ].origin ).Length( ); dist > 1.f ) {
			MESSAGE_INFO( "[es] drop at %d/%d dist=%.3f", es.hit, es.last, dist );
			es_reset( );
			return false;
		}
		eb.write_cmd  = cmd->CommandNumber;
		eb.write_tape = make_tape( es.plan[ es.hit ], root, camera );
		es.hit++;
		return true;
	}

	// post without a plan: searched when no eb plan was held at the cmd's start, falling, duck not held
	bool es_try( CUserCmd* cmd, const PreState& pre, const EsSettings& set, const float camera, const bool eb_latched )
	{
		if ( const ULONGLONG now = GetTickCount64( ); now >= es.next_report ) {
			es.next_report = now + 1000;
			if ( es.n_eb || es.n_vz || es.n_duck || es.n_run )
				MESSAGE_INFO( "[es] gates eb=%d vz=%d duck=%d run=%d", es.n_eb, es.n_vz, es.n_duck, es.n_run );
			es.n_eb = es.n_vz = es.n_duck = es.n_run = 0;
		}
		if ( pre.OnGround )
			return false;
		if ( eb_latched ) {
			es.n_eb++;
			return false;
		}
		if ( pre.Buttons & IN_DUCK ) {
			es.n_duck++;
			return false;
		}
		State root;
		if ( !capture_root( cmd, root ) || ( root.flags & k_on_ground ) )
			return false;
		if ( root.velocity.z > 0.f ) {
			es.n_vz++;
			return false;
		}
		es.n_run++;
		if ( !es_search( cmd, pre, root, set, camera ) )
			return false;
		eb.write_cmd  = cmd->CommandNumber;
		eb.write_tape = make_tape( es.plan[ 0 ], root, camera );
		es.hit        = 1;
		return true;
	}
}

namespace MovementInternal
{
	bool EdgeSkipActive               = false;
	int EdgeSkipFired                 = 0;
	uint32_t EdgeBugSoundCommand      = 0;
	uint32_t EdgeSkipSoundCommand     = 0;

	void EdgeBug( CUserCmd* pCommand, const PreState& pre )
	{
		EdgeBugActive  = false;
		EdgeSkipActive = false;
		C_CSPlayerPawn* pawn = Globals::LocalPlayerPawn;
		const std::uint8_t move_type = pawn ? TrickCore::Read< std::uint8_t >( reinterpret_cast< std::uintptr_t >( pawn ), offsets( ).move_type, 0 ) : 0;
		const Settings set           = read_settings( );
		const bool key               = Variables::Misc::EdgeBug && Variables::Misc::EdgeBugKey.IsActive( );

		if ( !pCommand || !pCommand->CSGOUserCmd.BaseUserCmd )
			return;
		const bool alive               = pawn && pawn->IsEntityAlive( );
		const bool walk                = alive && move_type == MovementInternal::MOVETYPE_WALK;
		const std::uint32_t last_write = eb.write_cmd;
		eb.write_cmd                   = 0;
		// latched: the eb held a plan at the cmd's start ( edge skip never searches then )
		const bool eb_latched = eb.found;
		es_catch_up           = MovementInternal::CmdClockStart - eb.search_end < std::chrono::milliseconds( 2 );
		es_track( pre, alive, move_type, pCommand->CommandNumber );
		const EsSettings es_set = read_es_settings( );
		if ( es_set.key != es.key_on ) {
			es.key_on = es_set.key;
			MESSAGE_INFO( "[es] key %s", es_set.key ? "on" : "off" );
		}
		// edge skip off its gates ( key, alive, walking, no pixelsurf ride ) = reset before the lock reads it; a held
		// plan flies before the eb ( es post overwrites the eb's cmd )
		// RunHeld = last cmd's rise / head surf / texturebug ( surf glue ) ride: es reset on surf glue / bind owning the cmd
		const bool es_on = !eb.fault && es_set.key && walk && !PixelSurfActive && !RunHeld;
		if ( !es_on )
			es_reset( !alive );
		// a cmd skipped in between ( ladder, menu, chain off ) = stale plan, dropped before the lock reads it ( reset off walk )
		if ( es.active && pCommand->CommandNumber != es.active_cmd + static_cast< std::uint32_t >( es.hit ) ) {
			MESSAGE_INFO( "[es] drop why=gap at %d/%d cmd=%u", es.hit, es.last, pCommand->CommandNumber );
			es_reset( );
		}
		const Turn turn = apply_lock( pCommand, set );
		// log 12-05: 55 / 144 ebs had no search line near them: key off or something else, this says which
		if ( key != eb.key_on ) {
			eb.key_on = key;
			MESSAGE_INFO( "[eb] key %s spoof=%d stretch=%d aspect=%d", key ? "on" : "off", GET_VARIABLE( g_variables.m_resolution_spoof, bool ) ? 1 : 0,
			              GET_VARIABLE( g_variables.m_resolution_spoof_stretch, bool ) ? 1 : 0, GET_VARIABLE( g_variables.m_aspect_ratio_enable, bool ) ? 1 : 0 );
		}
		auto* base         = pCommand->CSGOUserCmd.BaseUserCmd;
		const float camera = base->ViewAngles ? base->ViewAngles->Angle.y : pre.ViewAngles.y;

		const bool es_owns = es_on && es.active && es_fly( pCommand, es_set, camera );
		// es_try's gates + es_search's walk off / reach, off the tick start ( vz / reach: networked origin + velocity stand in for the
		// trial root, near the apex they may disagree by a tick )
		es_wants_clock = es_on && !es_owns && !es.active && !eb_latched && !pre.OnGround && !( pre.Buttons & IN_DUCK ) && pre.Velocity.z <= 0.f &&
		                 ( es_walk_off( es.had_ground, static_cast< int >( pCommand->CommandNumber - es.ground_cmd ) ) ||
		                   es_reach( pre.Origin, pre.Velocity, ( pre.Flags & k_ducking ) != 0, pre.Gravity * pre.GravityScale, es_window( es_set ) ) );

		if ( eb.fault ) {
			static bool told = false;
			if ( !told ) {
				told = true;
				MESSAGE_ERROR( "[eb] input rollback failed, edgebug off until reload" );
			}
		} else if ( es_owns )
			drop_plan( "es" );
		else if ( !key )
			drop_plan( "key" );
		else if ( !walk )
			drop_plan( "move" );
		else
			search_and_replay( pCommand, pre, set, turn );

		// edge skip post after the eb's; a find takes the cmd from the eb's plan
		if ( es_on && !es_owns && !eb.fault && es_try( pCommand, pre, es_set, camera, eb_latched ) )
			drop_plan( "es" );

		if ( eb.write_cmd != pCommand->CommandNumber )
			eb.write_cmd = 0;
		const bool ours = eb.write_cmd != 0;
		if ( !ours && eb.owned && last_write + 1 == pCommand->CommandNumber )
			release_input( pCommand );
		eb.owned       = ours;
		EdgeBugActive  = eb.found;
		EdgeSkipActive = es.active;
		publish_viz( );
	}

	// pixelsurf owns this command
	void EdgeBugFeedback( uint32_t command, const PreState& pre )
	{
		C_CSPlayerPawn* pawn         = Globals::LocalPlayerPawn;
		const std::uint8_t move_type = pawn ? TrickCore::Read< std::uint8_t >( reinterpret_cast< std::uintptr_t >( pawn ), offsets( ).move_type, 0 ) : 0;
		es_track( pre, pawn && pawn->IsEntityAlive( ), move_type, command );
		if ( es.active )
			MESSAGE_INFO( "[es] drop why=ps at %d/%d", es.hit, es.last );
		es_reset( );
		EdgeSkipActive = false;
		drop_plan( "ps" );
		eb.write_cmd = 0;
		eb.owned     = false;
		publish_viz( );
	}

	bool WriteEdgeAssist( CUserCmd* pCommand )
	{
		if ( !pCommand || !eb.write_cmd || pCommand->CommandNumber != eb.write_cmd )
			return false;
		shared::CommandBackup backup( *pCommand, &eb.fault );
		if ( backup.count < 0 || !publish( *pCommand, eb.write_tape ) )
			return false;
		backup.armed = false;
		return true;
	}

	bool EdgeAssistMoves( uint32_t command )
	{
		return eb.write_cmd && eb.write_cmd == command;
	}

	// render: paths eased toward the plan each frame, the followed one from the player, others faded
	void DrawEdgeBug( )
	{
		struct Disp
		{
			std::array< Vector3D, k_max_ticks + 2 > pts{ };
			int n = 0;
			std::uint32_t base = 0;
			Vector3D pad;
			float alpha = 0.f;
		};
		static std::array< Disp, k_plan_max + 1 > disp;
		static Clock::time_point last = Clock::now( );
		static Viz v;
		{
			std::lock_guard lock( viz_mutex );
			v = viz;
		}
		const auto now   = Clock::now( );
		const float dt   = std::clamp( std::chrono::duration< float >( now - last ).count( ), 0.f, 0.1f );
		last             = now;
		const bool on    = ( v.es ? es_visualize( ) : GET_VARIABLE( g_variables.m_mv_edge_bug_visualize, bool ) ) && v.found && v.count >= 2;
		const float k    = 1.f - std::exp( -18.f * dt );
		const auto cur   = v.base + static_cast< std::uint32_t >( v.hits );

		const c_color& color_var = GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_color, c_color );
		const c_color& pad_var   = GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_pad_color, c_color );
		const float thickness    = GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_thickness, float );
		const bool circle        = GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_shape, int ) == 1;
		const int fill_mode      = GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_fill, int );
		const bool projected     = GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_projected, bool );
		const float reach        = GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_size, float );
		const float fill_alpha   = GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_fill_alpha, float );

		const auto ease = [ & ]( Disp& d, const Vector3D* path, const int count, const std::uint32_t base, const Vector3D& pad ) {
			const int from          = std::clamp( static_cast< int >( cur - base ), 0, count - 1 );
			const int n             = count - from;
			const std::uint32_t tb  = base + static_cast< std::uint32_t >( from );
			const int shift         = static_cast< int >( tb - d.base );
			if ( d.n < 2 || shift < 0 || shift >= d.n ) {
				std::copy_n( path + from, n, d.pts.begin( ) );
				d.n    = n;
				d.base = tb;
				d.pad  = pad;
				return;
			}
			if ( shift > 0 ) {
				std::copy( d.pts.begin( ) + shift, d.pts.begin( ) + d.n, d.pts.begin( ) );
				d.n -= shift;
				d.base = tb;
			}
			const Vector3D old_end = d.pts[ d.n - 1 ];
			const int m            = std::max( n, d.n );
			for ( int i = 0; i < m; i++ ) {
				const Vector3D& to = path[ from + std::min( i, n - 1 ) ];
				const Vector3D at  = i < d.n ? d.pts[ i ] : old_end;
				d.pts[ i ]         = at + ( to - at ) * k;
			}
			d.n = m;
			while ( d.n > n && d.n >= 2 && ( d.pts[ d.n - 1 ] - d.pts[ d.n - 2 ] ).Length( ) < 0.5f )
				d.n--;
			d.pad = d.pad + ( pad - d.pad ) * k;
		};

		const auto colors = [ ]( const c_color& c, float alpha ) {
			return Colors( c[ 0 ], c[ 1 ], c[ 2 ], static_cast< int >( std::clamp( static_cast< float >( c[ 3 ] ) * alpha, 0.f, 255.f ) ) );
		};

		const auto draw_plan = [ & ]( const Vector3D* path, const int count, const Vector3D& p, const float alpha ) {
			const Colors line_color = colors( color_var, alpha );
			const auto line         = [ & ]( const Vector3D& a, const Vector3D& b ) {
				Vector2D sa, sb;
				if ( Math::WorldToScreen( a, sa ) && Math::WorldToScreen( b, sb ) )
					RenderStackSystem::Line::Draw( sa, sb, line_color, thickness );
			};
			for ( int i = 0; i + 1 < count; i++ )
				line( path[ i ], path[ i + 1 ] );
			constexpr int k_max_pts = 32;
			const int pts           = circle || projected ? k_max_pts : 4;
			const int per_side      = pts / 4;
			Vector3D pad[ k_max_pts ];
			for ( int i = 0; i < pts; i++ ) {
				if ( circle ) {
					const float a = 6.28318530718f * static_cast< float >( i ) / static_cast< float >( pts );
					pad[ i ]      = Vector3D( p.x + std::cos( a ) * reach, p.y + std::sin( a ) * reach, p.z );
				} else {
					const int s0 = i / per_side, s1 = ( s0 + 1 ) % 4;
					const float t = static_cast< float >( i % per_side ) / static_cast< float >( per_side );
					const auto cx = [ & ]( const int s ) { return s < 2 ? -reach : reach; };
					const auto cy = [ & ]( const int s ) { return s == 1 || s == 2 ? reach : -reach; };
					pad[ i ]      = Vector3D( p.x + cx( s0 ) + ( cx( s1 ) - cx( s0 ) ) * t, p.y + cy( s0 ) + ( cy( s1 ) - cy( s0 ) ) * t, p.z );
				}
			}
			if ( projected ) {
				bool hit[ k_max_pts ];
				int first = -1;
				for ( int i = 0; i < pts; i++ ) {
					CGameTrace tr{ };
					hit[ i ] = ray( "eb pad", Vector3D( pad[ i ].x, pad[ i ].y, p.z + 18.f ), Vector3D( pad[ i ].x, pad[ i ].y, p.z - 18.f ), tr ) &&
					           tr.Fraction < 1.f && !TrickCore::StartSolid( tr );
					if ( hit[ i ] ) {
						pad[ i ].z = tr.End.z + 0.5f;
						if ( first < 0 )
							first = i;
					}
				}
				for ( int j = 1; first >= 0 && j < pts; j++ ) {
					const int i = ( first + j ) % pts;
					if ( !hit[ i ] )
						pad[ i ].z = pad[ ( i + pts - 1 ) % pts ].z;
				}
			}
			if ( fill_mode != 0 ) {
				// one convex fan without AA fringe ( AA per triangle = bright spokes )
				Vector2D s[ k_max_pts ];
				bool all_on_screen = true;
				for ( int i = 0; i < pts && all_on_screen; i++ )
					all_on_screen = Math::WorldToScreen( pad[ i ], s[ i ] );
				if ( all_on_screen ) {
					const Colors fill = colors( pad_var, fill_alpha * alpha );
					for ( int i = 1; i + 1 < pts; i++ )
						RenderStackSystem::Triangle::FillFlat( s[ 0 ], s[ i ], s[ i + 1 ], fill );
				}
			}
			if ( fill_mode != 1 )
				for ( int i = 0; i < pts; i++ )
					line( pad[ i ], pad[ ( i + 1 ) % pts ] );
		};

		for ( int a = 0; a < k_plan_max; a++ ) {
			Disp& d         = disp[ a ];
			const bool live = on && a < v.alts && a != v.sel;
			if ( live )
				ease( d, v.alt[ a ].data( ), v.alt_count[ a ], v.alt_base, v.alt_pad[ a ] );
			d.alpha += ( ( live ? 0.45f : 0.f ) - d.alpha ) * k;
			if ( d.alpha > 0.02f && d.n >= 2 )
				draw_plan( d.pts.data( ), d.n, d.pad, d.alpha );
			else if ( !live )
				d.n = 0;
		}
		Disp& f            = disp[ k_plan_max ];
		C_CSPlayerPawn* me = Globals::LocalPlayerPawn;
		if ( !on || !me ) {
			f.n = 0;
			return;
		}
		ease( f, v.path.data( ), v.count, v.base, v.pad );
		if ( f.n < 2 )
			return;
		float origin[ 3 ];
		const Vector3D first = f.pts[ 0 ];
		if ( RunCommandTrial::PredictedOrigin( me, origin ) )
			f.pts[ 0 ] = Vector3D( origin[ 0 ], origin[ 1 ], origin[ 2 ] );
		draw_plan( f.pts.data( ), f.n, f.pad, 1.f );
		f.pts[ 0 ] = first;
	}
}
