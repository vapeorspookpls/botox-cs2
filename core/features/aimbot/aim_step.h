#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace n_aim_step
{
	// part of the way to the target this pass covers: 1/smooth per 64 Hz tick by real time, smooth 1 = all of it
	inline float share( const float smooth, const float dt )
	{
		return smooth <= 1.f ? 1.f : 1.f - std::pow( 1.f - 1.f / smooth, dt * 64.f );
	}

	// velocity legit: slow start far out, full rate near the target; roll = random part, once per cmd
	inline float eased_share( const float smooth, const float off, const float dt, const float roll )
	{
		if ( smooth <= 1.f )
			return 1.f;
		const float far_part = std::clamp( off / 10.f, 0.f, 1.f );
		const float per_tick = std::clamp( ( 0.3f + ( 1.f - far_part * far_part ) * 0.7f ) / smooth * roll, 0.f, 0.95f );
		return 1.f - std::pow( 1.f - per_tick, dt * 64.f );
	}

	// velocity legit: most damage wins a player's points, a kill wins between players
	inline bool better_point( const float damage, const float fov, const float best_damage, const float best_fov )
	{
		return damage > best_damage || ( damage == best_damage && fov < best_fov );
	}

	inline bool better_target( const bool kill, const float damage, const float fov, const bool best_kill, const float best_damage, const float best_fov )
	{
		if ( kill != best_kill )
			return kill;
		return damage * 100.f - fov > best_damage * 100.f - best_fov;
	}

	struct shot_hold_t {
		bool on           = false;
		std::uint32_t cmd = 0;
		float pitch = 0.f, yaw = 0.f;

		bool holds( const std::uint32_t number ) const { return on && cmd == number; }

		// first ready pass of a cmd wins; smooth on = nothing held
		void take( const std::uint32_t number, const float smooth, const bool ready, const float p, const float y )
		{
			if ( smooth > 1.f || !ready || holds( number ) )
				return;
			*this = { true, number, p, y };
		}
	};
}
