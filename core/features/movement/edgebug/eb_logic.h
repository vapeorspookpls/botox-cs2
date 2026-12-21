#pragma once

// edgebug style 0, the parts with no game in them: detection bands, bend cone, autostrafe, plan heading.
// cs2 = 64 tick only, so the tick scale s is 1 and eb_ticks( n ) is n. tools\eb_check.cpp runs these offline.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#undef min
#undef max

namespace EdgeBugLogic
{
	// A candidate at the end of a trial has no next state to prove the bounce.
	inline bool candidate_has_followup( int tick, int max_ticks )
	{
		return tick + 1 < max_ticks;
	}
	inline bool clean_landing_snap( float candidate_vz, float half_gravity )
	{
		return candidate_vz < 0.f && std::fabs( candidate_vz + half_gravity ) <= 0.75f;
	}
	inline bool confirmed_candidate( bool landed, float next_vz, float before_vz, float candidate_vz, float half_gravity, bool strict )
	{
		if ( landed )
			return !strict && before_vz < -15.f && clean_landing_snap( candidate_vz, half_gravity );
		const float expected = candidate_vz - 2.f * half_gravity;
		return next_vz <= 0.f && std::fabs( next_vz - expected ) <= ( strict ? 0.75f : 2.f );
	}
	inline bool confirmed_landing_hop( bool bhop_pressed, float next_vz, float candidate_vz, float half_gravity )
	{
		return bhop_pressed && next_vz > 0.f && clean_landing_snap( candidate_vz, half_gravity );
	}
	// indicators.cpp chat / sound rule ( lip zeroes vz, gravity leaves -g, xy kept ): bands alone took slope / wall clips
	// ( log: vz -560 -> -553, -127, -217 ) that the game never shows as an eb, the plan held and the real eb was missed
	inline bool physical_bug( float vz0, float vz, float g, float speed0, float speed )
	{
		return vz < 1.f - g && vz > -g - std::max( 1.f, vz0 * -0.25f ) && speed > 1.f && speed >= speed0 * 0.5f;
	}
	// a run may rise before it falls ( search while rising ); up again after it fell = bounced, over
	inline bool run_over( bool grounded, float vz, bool& fell )
	{
		fell = fell || vz <= 0.f;
		return grounded || ( vz > 0.f && fell );
	}
	// chat / sound: a catch within 16 ticks of head surf / pixelsurf / texturebug owning the move is theirs; our own plan's bug counts
	inline bool surf_catch_veto( int tick, int surf_tick, int eb_plan_tick )
	{
		return tick - surf_tick <= 16 && tick - eb_plan_tick > 3;
	}
	constexpr float k_rad2deg = 57.29577951308232f;

	// ---- detection bands ( s = 1 ) ----

	struct GravBand { float mul, off, fall, tol; };
	struct AbsBand { float fall, tol; };
	struct ChgBand { float change, fall, tol; };
	struct RatioBand { float ratio, fall; };

	template < std::size_t N >
	inline bool any_band( const GravBand ( &bands )[ N ], float vz0, float vz, float g )
	{
		for ( const auto& b : bands )
			if ( vz0 < -( g * b.mul + b.off + b.fall ) && std::fabs( vz + g ) < b.tol )
				return true;
		return false;
	}
	template < std::size_t N >
	inline bool any_band( const AbsBand ( &bands )[ N ], float vz0, float vz )
	{
		for ( const auto& b : bands )
			if ( vz0 < -b.fall && std::fabs( vz ) < b.tol )
				return true;
		return false;
	}
	template < std::size_t N >
	inline bool any_band( const ChgBand ( &bands )[ N ], float vz0, float vz, float change )
	{
		for ( const auto& b : bands )
			if ( change > b.change && vz0 < -b.fall && std::fabs( vz ) < b.tol )
				return true;
		return false;
	}
	template < std::size_t N >
	inline bool any_band( const RatioBand ( &bands )[ N ], float vz0, float ratio )
	{
		for ( const auto& b : bands )
			if ( ratio < b.ratio && vz0 < -b.fall )
				return true;
		return false;
	}

	inline constexpr GravBand k_normal_grav[] = {
		{ 0.65f, 0.f, 0.f, 2.8f },  { 1.00f, 0.25f, 0.f, 4.8f }, { 1.40f, 0.f, 0.f, 5.8f },
		{ 1.44f, 0.f, 0.f, 1.4f },  { 0.50f, 0.f, 0.f, 2.5f },   { 2.00f, 0.f, 0.f, 6.5f },
		{ 0.40f, 0.f, 0.f, 2.0f },  { 2.50f, 0.f, 0.f, 7.0f },   { 0.30f, 0.f, 0.f, 1.7f },
		{ 3.00f, 0.f, 0.f, 7.5f },  { 0.25f, 0.f, 0.f, 1.5f },   { 3.50f, 0.f, 0.f, 8.0f },
	};
	inline constexpr AbsBand k_normal_abs[] = {
		{ 75.f, 14.5f }, { 18.f, 7.5f }, { 5.f, 2.2f },   { 95.f, 16.f },  { 3.f, 1.8f },
		{ 105.f, 17.5f },{ 2.f, 1.5f },  { 115.f, 19.f }, { 1.5f, 1.2f },  { 125.f, 20.5f },
	};
	inline constexpr GravBand k_enhanced_grav[] = {
		{ 0.60f, 0.f, 0.f, 3.0f },  { 1.12f, 0.f, 0.f, 1.8f },  { 1.10f, 0.f, 0.f, 3.8f },
		{ 0.40f, 0.f, 0.f, 2.2f },  { 0.30f, 0.f, 0.f, 2.0f },  { 1.50f, 0.f, 0.f, 4.5f },
		{ 2.00f, 0.f, 0.f, 5.5f },  { 0.25f, 0.f, 0.f, 1.8f },  { 2.50f, 0.f, 0.f, 6.0f },
		{ 0.20f, 0.f, 0.f, 1.5f },  { 3.00f, 0.f, 0.f, 7.0f },  { 4.00f, 0.f, 0.f, 9.0f },
		{ 5.00f, 0.f, 0.f, 10.5f },
	};
	inline constexpr AbsBand k_enhanced_abs[] = {
		{ 20.f, 10.f }, { 4.f, 2.5f },  { 35.f, 13.f },  { 55.f, 18.f }, { 75.f, 23.f },
		{ 3.f, 2.0f },  { 90.f, 28.f }, { 100.f, 32.f }, { 2.5f, 1.5f }, { 110.f, 35.f },
		{ 120.f, 38.f },{ 2.0f, 1.2f }, { 1.0f, 0.8f },  { 130.f, 22.f },{ 140.f, 24.f },
	};
	inline constexpr GravBand k_edge_grav[] = { { 0.f, 0.f, 12.f, 4.5f }, { 0.f, 0.f, 18.f, 6.5f } };
	inline constexpr AbsBand k_edge_abs[] = {
		{ 25.f, 9.f },  { 8.f, 4.5f },  { 65.f, 28.f }, { 5.f, 3.5f },   { 40.f, 14.f }, { 80.f, 32.f },
		{ 3.f, 2.5f },  { 50.f, 17.f }, { 90.f, 35.f }, { 100.f, 38.f }, { 2.f, 1.8f },
	};
	inline constexpr ChgBand k_enhanced_chg[] = {
		{ 15.f, 20.f, 11.f }, { 25.f, 35.f, 15.f }, { 40.f, 50.f, 20.f }, { 10.f, 15.f, 8.f },
		{ 35.f, 45.f, 18.f }, { 50.f, 60.f, 23.f }, { 60.f, 70.f, 25.f }, { 80.f, 85.f, 30.f },
	};
	inline constexpr RatioBand k_enhanced_ratio[] = {
		{ 0.30f, 15.f }, { 0.20f, 10.f }, { 0.15f, 8.f }, { 0.25f, 12.f },
		{ 0.18f, 9.f },  { 0.12f, 7.f },  { 0.08f, 5.f }, { 0.05f, 3.f },
	};
	inline constexpr AbsBand k_enhanced_rise[] = { { 30.f, 18.f }, { 45.f, 28.f } };

	// vz0 = vel.z before the sim tick, vz = after, g = half gravity per tick. near_edge / steep_ring / on_slant = the traces,
	// only asked when the bands already passed ( traces per candidate, never per tick )
	struct BugTick
	{
		float vz0 = 0.f, vz = 0.f, g = 6.25f;
		bool was_falling = false, on_ground = false;
		int mode = 0; // 0 normal 1 enhanced 2 ebanat
	};

	template < class NearEdge, class SteepRing, class OnSlant >
	bool edgebug_check( const BugTick& c, NearEdge&& near_edge, SteepRing&& steep_ring, OnSlant&& on_slant )
	{
		if ( !c.was_falling || c.on_ground )
			return false;
		const float g = c.g, vz0 = c.vz0, vz = c.vz;
		if ( c.mode == 2 ) {
			if ( vz0 < -g && std::round( vz ) == -std::round( g ) )
				return true;
			return vz0 < -g + 0.25f && vz0 < vz && vz < -g + 0.25f && !steep_ring( );
		}
		if ( c.mode == 0 ) {
			if ( any_band( k_normal_grav, vz0, vz, g ) || any_band( k_normal_abs, vz0, vz ) )
				return true;
			return vz0 < -g * 0.7f && std::round( vz ) == -std::round( g );
		}
		const float change = std::fabs( vz - vz0 );
		const float ratio  = vz0 != 0.f ? std::fabs( vz / vz0 ) : 0.f;
		const bool bands   = [ & ] {
			if ( any_band( k_enhanced_grav, vz0, vz, g ) || any_band( k_enhanced_abs, vz0, vz ) || any_band( k_enhanced_chg, vz0, vz, change ) ||
			     any_band( k_enhanced_ratio, vz0, ratio ) )
				return true;
			if ( ( any_band( k_edge_grav, vz0, vz, g ) || any_band( k_edge_abs, vz0, vz ) ) && near_edge( ) )
				return true;
			for ( const auto& b : k_enhanced_rise )
				if ( vz0 < -b.fall && vz > vz0 + b.tol )
					return true;
			if ( vz0 < -g * 0.9f && std::round( vz ) == -std::round( g ) )
				return true;
			if ( vz0 < -12.f && std::fabs( vz - vz0 ) < 1.8f )
				return true;
			return vz0 < -15.f && vz > -2.f && vz < 2.f;
		}( );
		return bands && !on_slant( );
	}

	// ---- bend cone ( CommitStrafe ): cap how far the PATH bends off course_yaw. cs2 keys sit in the wish frame, so the
	// cone mirrors the frame yaw. left = +1 key left ( side -450 ), fwd = +1 key forward ----

	inline float commit_yaw( float wish_yaw, int fwd, int left, float vel_yaw, float course_yaw, bool course_valid, float cap, float speed2d )
	{
		if ( cap >= 180.f || !course_valid || speed2d <= 1.f || ( fwd == 0 && left == 0 ) )
			return wish_yaw;
		const float dev      = std::remainder( vel_yaw - course_yaw, 360.f );
		const float move_off = std::atan2( static_cast< float >( left ), static_cast< float >( fwd ) ) * k_rad2deg;
		const float rel      = std::remainder( wish_yaw + move_off - vel_yaw, 360.f );
		if ( std::fabs( dev ) >= cap && ( ( dev > 0.f ) == ( rel > 0.f ) ) )
			return vel_yaw - rel - move_off;
		return wish_yaw;
	}

	// ---- ApplyAutoStrafe: one tick of the flip strafe. side / last_yaw = per run state ----

	struct StrafeOut
	{
		float wish_yaw = 0.f; // frame of the keys, before the cone
		int left = 0;
	};

	inline StrafeOut auto_strafe( float view_yaw, float vel_x, float vel_y, float& side, float& last_yaw )
	{
		side = -side;
		const float speed = std::sqrt( vel_x * vel_x + vel_y * vel_y );
		const float ideal = speed > 0.f ? std::clamp( std::atan( 15.f / speed ) * k_rad2deg, 0.f, 90.f ) : 90.f;
		const float yaw_delta = std::remainder( view_yaw - last_yaw, 360.f );
		const float abs_delta = std::fabs( yaw_delta );
		last_yaw              = view_yaw;
		StrafeOut out;
		out.wish_yaw = view_yaw;
		if ( abs_delta <= ideal || abs_delta >= 30.f ) {
			const float vel_yaw   = std::atan2( vel_y, vel_x ) * k_rad2deg;
			const float vel_delta = std::remainder( view_yaw - vel_yaw, 360.f );
			const float retrack   = speed > 0.f ? std::clamp( std::atan( 30.f / speed ) * k_rad2deg, 0.f, 90.f ) * 2.f : 180.f;
			if ( vel_delta <= retrack || speed <= 15.f ) {
				if ( -retrack <= vel_delta || speed <= 15.f ) {
					out.wish_yaw = view_yaw + side * ideal;
					out.left     = side > 0.f ? -1 : 1; // side_move = sidespeed * side ( + = right )
				} else {
					out.wish_yaw = vel_yaw - retrack;
					out.left     = -1;
				}
			} else {
				out.wish_yaw = vel_yaw + retrack;
				out.left     = 1;
			}
		} else
			out.left = yaw_delta > 0.f ? 1 : -1;
		return out;
	}

	// heading error of start -> end vs aim yaw; 90 = path too short to have a heading
	inline float aim_err( float sx, float sy, float ex, float ey, float aim_yaw )
	{
		const float dx = ex - sx, dy = ey - sy;
		if ( dx * dx + dy * dy < 4.f )
			return 90.f;
		return std::fabs( std::remainder( std::atan2( dy, dx ) * k_rad2deg - aim_yaw, 360.f ) );
	}

	constexpr float k_turn_cost = 0.5f; // plan score = aim err + this x path turn

	// least score any plan can have. Its end lies at most its own turn T off its first heading, so facing an aim D away costs
	// ( D - T ) + T / 2 >= D / 2. aim runs from `aim` over `sweep` degrees ( plan length ), first_push = most u/s before the first move
	inline float least_plan_err( const float vel_yaw, const float speed, const float first_push, const float aim, const float sweep )
	{
		if ( first_push >= speed )
			return 0.f;
		const float a = std::remainder( aim - vel_yaw, 360.f ), b = a + sweep;
		if ( a * b <= 0.f || std::fabs( b ) >= 360.f )
			return 0.f;
		const float away = std::min( std::fabs( a ), std::fabs( std::remainder( b, 360.f ) ) );
		return k_turn_cost * std::max( 0.f, away - std::asin( first_push / speed ) * k_rad2deg );
	}
	// a new plan replaces the held one only when clearly better
	inline bool keep_plan( const float best_err, const float held_err )
	{
		return best_err > held_err - 4.f;
	}

	// large delta: only a near-180 flip counts
	inline bool large_delta( float y1, float y2 )
	{
		float d = std::fabs( y1 - y2 );
		if ( d > 180.f )
			d = 360.f - d;
		return d >= 179.f;
	}

	// pass 0 order across the cmds of one fall: start at the slot the last cmd's budget cut at. log 12-05: far contact = runs of
	// 30+ ticks, 2-4 of 6-8 variants fit, fixed order re-ran the same ones every cmd and to-edge 6 / 7 never ran
	inline int base_slot( int idx, int count, int rot )
	{
		return count > 0 ? ( idx + rot ) % count : 0;
	}
	inline int next_base_rot( int rot, int consumed, int count, bool cut )
	{
		return cut && count > 0 ? ( rot + consumed ) % count : 0;
	}

	// ---- lip exit ( fam 8 late / 9 hook ): an eb = hull hits the lip's top mid-tick then slides off the edge before the
	// ground check, so the window is ( rest of tick ) x speed OUT across the edge. Lip refine pushes only the first ticks:
	// small out speed from inside, and from outside it crosses moving IN ( lands, never an eb ).
	// late ( base lands ): coast, push out the last `amt` ticks before contact tick n. hook ( base misses ): push in the
	// first `amt` ticks, out after. Tick i: + out duty, - in duty, 0 keys untouched ----
	inline float exit_push( int kind, float amt, float n, int i )
	{
		const float t = static_cast< float >( i );
		if ( kind == 1 )
			return std::clamp( t + 1.f - ( n - amt ), 0.f, 1.f );
		return t < std::ceil( amt ) ? -std::min( 1.f, amt - t ) : 1.f;
	}
	// out side ( + = right of the path ) from the lip target's lateral offset: on the platform = toward the lip, in the air
	// beside it = away. 0 = no target, try both
	inline float exit_out_side( float target_off, bool inside )
	{
		if ( std::fabs( target_off ) < 1.f )
			return 0.f;
		return ( target_off > 0.f ) == inside ? 1.f : -1.f;
	}

	// ---- scout shapes ( eb_scout.h ): push square to the path, + = right, in u/s a tick ( 30 = the air cap ). e = 0 your own straight
	// path .. 1 full push all n ticks, so the total turn of a shape is ~e x n x one tick's turn: small e first = gentlest eb first.
	// Never against the path: no brake ----

	enum class Shape { soft, late, early, ess, hook, zigzag, count };

	inline float shape_push( const Shape shape, const float side, const float e, const float n, const int i, const float cap )
	{
		const auto before = [ & ]( const float s ) { return std::clamp( s - static_cast< float >( i ), 0.f, 1.f ); }; // part of tick i before s
		switch ( shape ) {
		case Shape::soft: return side * cap * e;
		case Shape::late: return side * cap * ( 1.f - before( n * ( 1.f - e ) ) );
		case Shape::early: return side * cap * before( n * e );
		case Shape::ess: return side * cap * e * ( 2.f * before( n * 0.5f ) - 1.f );    // over and back: shifts the path, heading kept
		case Shape::hook: return side * cap * e * ( 2.f * before( n * 0.3f ) - 1.f );   // a bit one way, then off the lip the other
		default: return side * cap * e * ( ( i & 1 ) ? -1.f : 1.f );
		}
	}

	// most a shape may use to stay under `turn` degrees in all ( n ticks, full push turns the path atan( cap / speed ) a tick )
	inline float shape_effort( const Shape shape, const float turn, const float n, const float speed, const float cap )
	{
		const float tick = std::atan2( cap, std::max( speed, 1.f ) ) * k_rad2deg * ( shape == Shape::zigzag ? 2.f : 1.f );
		return std::clamp( turn / std::max( tick * n, 0.01f ), 0.f, 1.f );
	}

	// degrees a path turns in all, left and right both count
	template < class At >
	inline float path_turn( const int points, At&& at )
	{
		float sum = 0.f, last = 0.f;
		bool have = false;
		for ( int i = 0; i + 1 < points; i++ ) {
			const auto a = at( i ), b = at( i + 1 );
			const float dx = b.x - a.x, dy = b.y - a.y;
			if ( dx * dx + dy * dy < 0.01f )
				continue;
			const float yaw = std::atan2( dy, dx ) * k_rad2deg;
			if ( have )
				sum += std::fabs( std::remainder( yaw - last, 360.f ) );
			last = yaw;
			have = true;
		}
		return sum;
	}

	// the air move adds cap - v . wish along the wish: turned this far off the path it adds exactly |push|. Degrees, 0 .. 90
	inline float push_angle( const float push, const float speed, const float cap )
	{
		const float along = cap - std::min( std::fabs( push ), cap );
		return along >= speed ? 0.f : std::acos( along / speed ) * k_rad2deg;
	}

	// ---- run memo: one search's finished runs. Same root + same keys every tick = same sim, so a run whose keys follow a
	// finished one to its end is that run again ( 12-11: refine grid +-2 / 6 / 12 re-run by bend, a bend past the run's end
	// gives every variant the same keys, wide / release duck past where the base run ended ) ----

	template < class Key, class State >
	struct RunMemo
	{
		struct Run
		{
			std::size_t first = 0;
			int len = 0, contact = -1;
			float contact_z = 0.f;
		};
		std::vector< Run > runs;
		std::vector< Key > keys;
		std::vector< int > pending;
		std::vector< State > states;
		std::vector< int > alive;
		std::size_t open = 0;

		void clear( )
		{
			runs.clear( );
			open = 0;
			start( );
		}
		// recording: start, key( ) at the top of tick i, state( ) after it, finish
		void start( )
		{
			keys.resize( open );
			pending.resize( open );
			states.resize( open );
		}
		void key( const Key& k, int pend )
		{
			keys.push_back( k );
			pending.push_back( pend );
		}
		void state( const State& s ) { states.push_back( s ); }
		// natural = the run ended on its own ( budget / fault cut runs have no outcome to reuse )
		void finish( bool natural, int contact, float contact_z )
		{
			const int len = static_cast< int >( states.size( ) - open );
			if ( !natural || len <= 0 || keys.size( ) != states.size( ) ) {
				start( );
				return;
			}
			runs.push_back( { open, len, contact, contact_z } );
			open = states.size( );
		}

		// replay: per tick i, ended( i ) first ( a live run stopped before tick i: this one does too ), then before( i ) /
		// pending_at( i ) to build tick i's keys from, follow( ) keeps the runs with those keys ( false = a new run )
		void replay( )
		{
			alive.clear( );
			for ( int r = 0; r < static_cast< int >( runs.size( ) ); r++ )
				alive.push_back( r );
		}
		const Run* ended( int i ) const
		{
			for ( const int r : alive )
				if ( runs[ r ].len == i )
					return &runs[ r ];
			return nullptr;
		}
		const State& before( int i ) const { return states[ runs[ alive[ 0 ] ].first + i - 1 ]; }
		int pending_at( int i ) const { return pending[ runs[ alive[ 0 ] ].first + i ]; }
		bool follow( int i, const Key& k )
		{
			std::erase_if( alive, [ & ]( const int r ) { return !( keys[ runs[ r ].first + i ] == k ); } );
			return !alive.empty( );
		}
	};

	// ---- hull sweeps this cmd's traces came back clear on: one that stays inside another needs no trace ( runs of one bisect are
	// near twins ) ----

	template < class Vec >
	struct ClearSweeps
	{
		struct Sweep
		{
			int first = 0, last = 0; // ticks
			Vec from, way, mins, maxs;
		};
		static constexpr int k_kept = 64;
		std::array< Sweep, k_kept > kept{ };
		int count = 0;

		void add( const int tick, const int n, const Vec& from, const Vec& way, const Vec& mins, const Vec& maxs ) { kept[ count++ % k_kept ] = { tick, tick + n, from, way, mins, maxs }; }

		// the box at `at` fits in the kept one somewhere along its way
		static bool holds( const Sweep& k, const Vec& at, const Vec& mins, const Vec& maxs )
		{
			float first = 0.f, last = 1.f;
			const auto axis = [ & ]( const float off, const float way, const float lo, const float hi, const float klo, const float khi ) {
				const float most = off + lo - klo, least = off + hi - khi; // least <= way * t <= most
				if ( least > most )
					return false;
				if ( std::fabs( way ) < 0.001f )
					return most >= 0.001f && least <= -0.001f;
				const float a = least / way, b = most / way;
				first         = std::max( first, std::min( a, b ) );
				last          = std::min( last, std::max( a, b ) );
				return first <= last;
			};
			return axis( at.z - k.from.z, k.way.z, mins.z, maxs.z, k.mins.z, k.maxs.z ) && axis( at.x - k.from.x, k.way.x, mins.x, maxs.x, k.mins.x, k.maxs.x ) &&
			       axis( at.y - k.from.y, k.way.y, mins.y, maxs.y, k.mins.y, k.maxs.y );
		}
		// both ends inside one kept sweep = all of the way between ( convex )
		bool covers( const int tick, const int n, const Vec& from, const Vec& to, const Vec& mins, const Vec& maxs ) const
		{
			for ( int i = count - 1; i >= 0 && i >= count - k_kept; i-- )
				if ( const Sweep& k = kept[ i % k_kept ]; k.first <= tick && k.last >= tick + n && holds( k, from, mins, maxs ) && holds( k, to, mins, maxs ) )
					return true;
			return false;
		}
	};

	// ---- edge skip ----

	// n_edge_skip::perfect_angle: strafe yaw off the velocity that turns hardest. 0 = keys square to it ( cs2 64 tick: aa x max
	// speed x dt is past the 30 wish cap, so the push is capped and square turns most )
	inline float es_perfect_angle( float speed2d, float airaccelerate, float air_wish, float friction, float max_speed, float dt )
	{
		const float diff = air_wish - airaccelerate * friction * max_speed * dt;
		if ( diff <= 0.f || speed2d == 0.f )
			return 0.f;
		return std::fabs( 90.f - std::acos( std::clamp( diff / speed2d, -1.f, 1.f ) ) * k_rad2deg );
	}
	// walked off: 1..6 cmds after the last walk tick ( 6 ticks, s = 1 )
	inline bool es_walk_off( bool had_ground, int air )
	{
		return had_ground && air >= 1 && air <= 6;
	}
	// the path turned past the cone off its starting course
	inline bool es_bent( float vel_yaw, float course_yaw, float speed2d, float max_bend )
	{
		return max_bend < 180.f && speed2d > 1.f && std::fabs( std::remainder( vel_yaw - course_yaw, 360.f ) ) > max_bend;
	}
	// a duck lifts the feet 9u: falling with lifted feet under the lip band = can never land on it
	inline bool es_below_lip( float z, float vz, float ground_z )
	{
		return z + 9.f < ground_z - 2.f && vz <= 0.f;
	}
	// may_land's first test: lifted feet + this tick's rise still reach the band
	inline bool es_band_reachable( float z, float vz, float ground_z, float dt )
	{
		return z + 9.f + std::max( vz, 0.f ) * dt >= ground_z - 2.f;
	}
	inline bool es_on_lip( float z, float ground_z )
	{
		return z >= ground_z - 2.f;
	}
	// lock amount: full = strength, smooth = ramps over the plan ( type 0 )
	inline float es_lock_amount( float strength01, int type, int hit, int last )
	{
		const float ramp = type == 0 ? std::clamp( static_cast< float >( hit + 1 ) / static_cast< float >( last + 1 ), 0.f, 1.f ) : 1.f;
		return std::clamp( strength01, 0.f, 1.f ) * ramp;
	}

	// ---- search budget ( at 64 tick ): wall clock share of a tick ----

	// share of a tick the cmd clock gives the search: 0.3 up to effort 1, effort scales it to 0.9 ( log 12-06: slider at 3x was a
	// no-op past ~0.7x ). catch_up = cmds back to back ( game behind ): base share, or the search itself keeps it behind
	inline double cmd_cap_share( float effort, bool catch_up )
	{
		return 0.3 * ( catch_up ? 1.0 : std::clamp( static_cast< double >( effort ), 1.0, 3.0 ) );
	}

	struct BudgetAsk
	{
		double share = 0.0;   // of a tick
		int max_sims  = 0;    // runaway ceiling
	};

	inline BudgetAsk budget_ask( int mode, bool near_geometry, float effort, int run_ticks )
	{
		constexpr double ipt = 1.0 / 64.0;
		effort               = std::clamp( effort, 0.25f, 3.f );
		const double want_s  = ( mode >= 1 ? 0.45 : 0.30 ) * ipt * ( near_geometry ? 1.0 : 0.5 ) * effort;
		BudgetAsk out;
		out.share = std::min( std::min( 0.9, ( mode >= 1 ? 0.75 : 0.60 ) * std::max( 1.0, static_cast< double >( effort ) ) ), want_s / ipt );
		out.max_sims = std::clamp( std::max( static_cast< int >( ipt * 1000000.0 * out.share / 8.0 ), run_ticks * ( mode >= 1 ? 6 : 4 ) ), 16, 2048 );
		return out;
	}
}
