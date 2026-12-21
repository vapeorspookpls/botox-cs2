#pragma once

// edgebug scout: steer shapes flown on AirModel ( the game's air tick, bit exact, one to three traces ) instead of the game's
// RunCommand ( ~23 us a tick + ~38 us a run ): hundreds of falls per cmd where the native search fits five to ten. An eb sits
// between a fall that lands on a lip and the next one that misses it, so every shape is a grid on one amount, bisected where the
// outcome flips. Finds are only proposals: edgebug.cpp runs each one through the game before it is a plan.

#include "../shared/air_model.h"
#include "eb_logic.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace EdgeBugLogic
{
	struct ScoutStep
	{
		float yaw = 0.f; // where the push goes
		bool push = false;
	};

	// z part of a stance change as the game did it: state after tick i
	struct ScoutStance
	{
		float z = 0.f, vz = 0.f, rest = 0.f;
		bool ducked = false;
	};

	struct Scout
	{
		AirModel::Rules rules, duck_rules;
		AirModel::Player root;
		std::vector< ScoutStance > stance; // first ticks of the stance ( empty = the one you are in )
		int limit = 0;                     // window
		float horizon = 1.f, half_gravity = 6.25f;
		float course_yaw = 0.f, cone = 180.f;
		bool course_valid = false;
		bool strict = false;               // confirmed_candidate's
		bool late_duck = false;            // stand ( full push ) until the standing hull would touch, duck on that tick
		int runs = 0, ticks = 0;
		int touch_tick = -1;               // latest landing that met its lip
		// mouse rate ( murky extended paths ): your keys held toward rate_yaw, turning s x rate_turn a tick. 0 = shapes
		float rate_turn = 0.f, rate_yaw = 0.f;

		std::array< ScoutStep, 129 > steps{ };
		std::array< AirModel::Player, 130 > flown{ }; // state before tick i, with nothing in the way past the last contact
		ClearSweeps< Vector3D > clear;

		enum class End { open, land, bug };
		struct Out
		{
			End end = End::open;
			int tick = -1;  // of the bug / landing
			float z = 0.f;
			int duck = 0;       // late duck: the tick it goes down, -1 = never
			bool touch = false; // landing: met the lip in its last tick. Without = the ground check's 2 u reached it: no eb on that lip in this stance
			Vector3D at;        // after the bug tick
		};

		// one tick's push; the player is at the start of tick i
		void steer( const Shape shape, const float side, const float s, const int i, const AirModel::Player& p, float& x, float& y )
		{
			ScoutStep& step   = steps[ i ];
			step              = { };
			x = y             = 0.f;
			if ( rate_turn != 0.f ) {
				step.yaw  = std::remainder( rate_yaw + std::clamp( rate_turn * s * static_cast< float >( i + 1 ), -179.f, 179.f ), 360.f );
				step.push = true;
				x         = std::cos( step.yaw / k_rad2deg );
				y         = std::sin( step.yaw / k_rad2deg );
				return;
			}
			const float speed = std::sqrt( p.Velocity.x * p.Velocity.x + p.Velocity.y * p.Velocity.y );
			const float push  = shape_push( shape, side, s, horizon, i, push_cap( rules_at( i, p ) ) );
			if ( std::fabs( push ) < 0.01f || speed < 1.f )
				return;
			const float path = std::atan2( p.Velocity.y, p.Velocity.x ) * k_rad2deg;
			const float off  = push_angle( push, speed, rules.AirWishSpeed );
			step.yaw         = commit_yaw( path + ( push > 0.f ? -off : off ), 1, 0, path, course_yaw, course_valid, cone, speed );
			step.push        = true;
			x                = std::cos( step.yaw / k_rad2deg );
			y                = std::sin( step.yaw / k_rad2deg );
		}

		// a ducked tick's max speed is cut ( client 0x1808c9cb5 ), the duck comes before the move
		AirModel::Rules& rules_at( const int i, const AirModel::Player& p )
		{
			return ( i < static_cast< int >( stance.size( ) ) ? stance[ i ].ducked : p.Ducked ) ? duck_rules : rules;
		}
		// most speed one tick of keys adds
		static float push_cap( const AirModel::Rules& r ) { return std::min( r.AirWishSpeed, r.MaxSpeed * r.AirAccelerate / 64.f ); }

		// tick i with nothing in the way
		void fly( const Shape shape, const float side, const float s, const int i )
		{
			AirModel::Player& p = flown[ i + 1 ];
			p                   = flown[ i ];
			float x, y;
			steer( shape, side, s, i, p, x, y );
			AirModel::Free( rules_at( i, p ), p, x, y, steps[ i ].push ? 1.f : 0.f );
			if ( i < static_cast< int >( stance.size( ) ) ) {
				p.Origin.z   = stance[ i ].z;
				p.Velocity.z = stance[ i ].vz;
				p.Remainder  = stance[ i ].rest;
				p.Ducked     = stance[ i ].ducked;
			}
			ticks++;
		}

		// ticks i .. i + n - 1 as one sweep, the hull grown by how far they leave its straight line: how many of them are clear
		int clear_ticks( const int i, const int n )
		{
			const Vector3D &from = flown[ i ].Origin, &to = flown[ i + n ].Origin;
			const Vector3D way( to.x - from.x, to.y - from.y, to.z - from.z );
			Vector3D mins = rules.Mins, maxs = rules.Maxs;
			maxs.z = flown[ i + n ].Ducked ? 54.f : 72.f;
			for ( int k = 1; k < n; k++ ) {
				const float f     = static_cast< float >( k ) / static_cast< float >( n );
				const Vector3D& o = flown[ i + k ].Origin;
				const Vector3D d( o.x - ( from.x + way.x * f ), o.y - ( from.y + way.y * f ), o.z - ( from.z + way.z * f ) );
				mins = Vector3D( std::min( mins.x, rules.Mins.x + d.x ), std::min( mins.y, rules.Mins.y + d.y ), std::min( mins.z, rules.Mins.z + d.z ) );
				maxs = Vector3D( std::max( maxs.x, rules.Maxs.x + d.x ), std::max( maxs.y, rules.Maxs.y + d.y ), maxs.z + std::max( 0.f, d.z ) );
			}
			constexpr float k_slack = 0.05f;
			mins = Vector3D( mins.x - k_slack, mins.y - k_slack, mins.z - 2.f - k_slack );
			maxs = Vector3D( maxs.x + k_slack, maxs.y + k_slack, maxs.z + k_slack );
			if ( clear.covers( i, n, from, to, mins, maxs ) )
				return n;
			float g = n >= 4 ? 2.f : 0.f; // room for the next runs: near twins
			Vector3D wide_mins, wide_maxs;
			CGameTrace tr{ };
			const auto sweep = [ & ] {
				wide_mins = Vector3D( mins.x - g, mins.y - g, mins.z );
				wide_maxs = Vector3D( maxs.x + g, maxs.y + g, maxs.z );
				return TrickCore::TraceHull( "eb scout", from, to, wide_mins, wide_maxs, tr );
			};
			bool ran = sweep( );
			if ( ran && g > 0.f && TrickCore::StartSolid( tr ) ) { // a wall beside you
				g   = 0.f;
				ran = sweep( );
			}
			if ( !ran || TrickCore::StartSolid( tr ) )
				return 0;
			const float part = std::clamp( tr.Fraction, 0.f, 1.f );
			if ( part > 0.f )
				clear.add( i, part >= 1.f ? n : static_cast< int >( part * static_cast< float >( n ) ) + 1, from, Vector3D( way.x * part, way.y * part, way.z * part ), wide_mins, wide_maxs );
			return part >= 1.f ? n : std::min( static_cast< int >( part * static_cast< float >( n ) ), n - 1 );
		}

		Out run( const Shape shape, const float side, const float s )
		{
			runs++;
			flown[ 0 ] = root;
			int made = 0, chunk = 8, duck = late_duck ? -1 : 0;
			bool tick = false;
			for ( int i = 0; i < limit; ) {
				const int stance_end = static_cast< int >( stance.size( ) );
				const int n          = std::min( tick ? 1 : chunk, ( i < stance_end ? stance_end : limit ) - i );
				for ( ; made < i + n; made++ )
					fly( shape, side, s, made );
				bool stance_change = false;
				for ( int k = i; k < std::min( i + n, stance_end ); k++ )
					stance_change = stance_change || flown[ k ].Ducked != flown[ k + 1 ].Ducked;
				if ( stance_change ) { // the game's own run had nothing under it there
					i += n;
					continue;
				}
				if ( !tick ) {
					const int free = clear_ticks( i, n );
					i += free;
					if ( free == n ) {
						chunk = std::min( 16, n * 2 );
						continue;
					}
					if ( free || n <= 8 )
						tick = true;
					else
						chunk = n / 2;
					if ( n > 1 )
						continue;
				}
				if ( duck < 0 ) { // air duck: instant, feet up 9, before the move
					flown[ i ].Ducked = true;
					flown[ i ].Origin.z += 9.f;
					duck  = made = i;
					chunk = 4;
					tick  = false;
					continue;
				}
				tick = false;
				const AirModel::Player at = flown[ i ];
				AirModel::Player& p       = flown[ i + 1 ];
				float x, y;
				p = at;
				steer( shape, side, s, i, p, x, y );
				AirModel::Tick( rules_at( i, p ), p, x, y, steps[ i ].push ? 1.f : 0.f );
				made = i + 1;
				if ( p.OnGround ) {
					if ( p.Touched )
						touch_tick = std::max( touch_tick, i );
					return { End::land, i, p.Origin.z, duck, p.Touched };
				}
				if ( p.Touched && at.Velocity.z < -15.f &&
				     physical_bug( at.Velocity.z, p.Velocity.z, half_gravity, TrickCore::Length2D( at.Velocity ), TrickCore::Length2D( p.Velocity ) ) ) {
					// the game run's own proof: a tick without keys falls on. Landing there = still on the lip
					AirModel::Player next = p;
					AirModel::Tick( rules, next, 1.f, 0.f, 0.f );
					if ( confirmed_candidate( next.OnGround, next.Velocity.z, at.Velocity.z, p.Velocity.z, half_gravity, strict ) )
						return { End::bug, i, p.Origin.z, duck, false, p.Origin };
					if ( next.OnGround ) {
						touch_tick = std::max( touch_tick, i );
						return { End::land, i, next.Origin.z, duck, true };
					}
				}
				if ( p.Velocity.z > 0.f && at.Velocity.z <= 0.f ) // bounced
					return { };
				i++;
				chunk = 2;
			}
			return { };
		}

		// one shape to one side: effort from .. to in `grid` steps, bisect every flip. `expired` ends it, `found( out, steps )` true = enough
		template < class Expired, class Found >
		void search( const Shape shape, const float side, const float from, const float to, const int grid, const float shift, const int bisect, Expired&& expired, Found&& found )
		{
			// the same side of a lip: both land at one height, or neither lands
			const auto same = []( const Out& a, const Out& b ) {
				return ( a.end == End::land ) == ( b.end == End::land ) && ( a.end != End::land || std::fabs( a.z - b.z ) < 1.f );
			};
			// the lip of a flip ( the higher landing ) can give an eb at all
			const auto live = []( const Out& a, const Out& b ) {
				const Out& lip = b.end != End::land || ( a.end == End::land && a.z > b.z ) ? a : b;
				return lip.touch;
			};
			const auto hit = [ & ]( float bug, float lo, float hi, Out at ) {
				// the middle of the window: the steer that forgives most. `bug` stays inside it
				for ( const float way : { lo, hi } ) {
					float in = bug, out = way;
					for ( int k = 0; k < 3 && !expired( ); k++ ) {
						const float mid = 0.5f * ( in + out );
						const Out r     = run( shape, side, mid );
						( r.end == End::bug && r.tick == at.tick ? in : out ) = mid;
					}
					( way == lo ? lo : hi ) = in;
				}
				const Out mid = run( shape, side, 0.5f * ( lo + hi ) );
				if ( mid.end == End::bug && found( mid, steps ) )
					return true;
				const Out raw = run( shape, side, bug );
				return raw.end == End::bug && found( raw, steps );
			};
			Out last;
			float last_s = 0.f;
			for ( int g = 0; g <= grid && !expired( ); g++ ) {
				const float s = g == 0 || g == grid ? ( g ? to : from ) : from + ( to - from ) * ( static_cast< float >( g ) + shift ) / static_cast< float >( grid );
				const Out out = run( shape, side, s );
				if ( out.end == End::bug ) {
					if ( hit( s, g ? last_s : s, s, out ) )
						return;
				} else if ( g && last.end != End::bug && !same( last, out ) && live( last, out ) ) {
					Out a = last, b = out;
					float sa = last_s, sb = s;
					for ( int k = 0; k < bisect && !expired( ); k++ ) {
						const float mid = 0.5f * ( sa + sb );
						const Out m     = run( shape, side, mid );
						if ( m.end == End::bug ) {
							if ( hit( mid, sa, sb, m ) )
								return;
							break;
						}
						if ( same( m, a ) ) {
							sa = mid;
							a  = m;
						} else {
							sb = mid;
							b  = m;
						}
					}
				}
				last   = out;
				last_s = s;
			}
		}
	};
}
