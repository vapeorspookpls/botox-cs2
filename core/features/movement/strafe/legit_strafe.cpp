#include "strafe_common.h"

namespace
{
	using MovementInternal::PreState;
	using MovementInternal::StrafeCommon::SurfOwnsTick;

	uint64_t Opposite(uint64_t key)
	{
		switch (key)
		{
		case IN_FORWARD: return IN_BACK;
		case IN_BACK: return IN_FORWARD;
		case IN_MOVELEFT: return IN_MOVERIGHT;
		default: return IN_MOVELEFT;
		}
	}

	// the key or neighbour pair (8 ways, as a player holds them) whose air push this tick turns the flight to `side` and keeps the
	// most speed. A push under ~84 deg off the flight adds nothing (sv_air_max_wishspeed), so the nearest key to square wasted ticks.
	uint64_t BestStrafeKeys(const PreState& pre, float viewYaw, float flightYaw, float side, float& afterSpeed)
	{
		struct Way
		{
			float Yaw;
			uint64_t Keys;
		};
		const Way ways[8] = { { 0.f, IN_FORWARD }, { 45.f, IN_FORWARD | IN_MOVELEFT }, { 90.f, IN_MOVELEFT }, { 135.f, IN_BACK | IN_MOVELEFT },
			{ 180.f, IN_BACK }, { -135.f, IN_BACK | IN_MOVERIGHT }, { -90.f, IN_MOVERIGHT }, { -45.f, IN_FORWARD | IN_MOVERIGHT } };

		const float speed = MovementInternal::Speed2D(pre.Velocity);
		const float cap = MovementInternal::ConVarFloat("sv_air_max_wishspeed", 30.f);
		const float accel = MovementInternal::ConVarFloat("sv_airaccelerate", 12.f) * pre.MaxSpeed * TICK_INTERVAL * pre.SurfaceFriction;

		uint64_t best = 0;
		afterSpeed = -1.f;
		for (const Way& way : ways)
		{
			const float off = MovementInternal::NormalizeYaw(viewYaw + way.Yaw - flightYaw) * DEG_TO_RAD;
			const float across = std::sinf(off) * side;
			const float add = std::fminf(accel, cap - speed * std::cosf(off));
			if (across <= 0.001f || add <= 0.f)
				continue;

			const float along = speed + add * std::cosf(off);
			const float after = std::sqrtf(along * along + add * add * across * across);
			if (after > afterSpeed)
			{
				afterSpeed = after;
				best = way.Keys;
			}
		}

		return best;
	}
}

namespace MovementInternal
{
	// Legit Auto Strafer: one key at a time, the push square to the flight on the side it turns to.
	// check mouse: only while the mouse turns, to its side; off: toward the nearest view side (forward / sideways / back).
	// check buttons: only while the key of the flight's direction is held, a key against the flight pauses it.
	void LegitStrafe(CUserCmd* pCommand, const PreState& pre)
	{
		const float turn = MouseTurn(pCommand->CommandNumber, pre.ViewAngles.y);
		if (!GET_VARIABLE(g_variables.m_mv_legit_strafe, bool) || !BindActive(g_variables.m_mv_legit_strafe_key) || pre.OnGround || SurfOwnsTick() ||
			BlockBotCommand == pCommand->CommandNumber || LadderTopCommand == pCommand->CommandNumber)
			return;

		// the rage strafer has the air
		if (GET_VARIABLE(g_variables.m_mv_air_strafe, bool) && BindActive(g_variables.m_mv_air_strafe_key))
			return;

		if (MoveTypeNow() != MOVETYPE_WALK || Speed2D(pre.Velocity) < 30.f)
			return;

		const float viewYaw = pre.ViewAngles.y;
		const float flightYaw = std::atan2f(pre.Velocity.y, pre.Velocity.x) * RAD_TO_DEG;
		const uint64_t keys = pre.Buttons & MOVE_KEYS;

		if (GET_VARIABLE(g_variables.m_mv_legit_strafe_check_buttons, bool))
		{
			const uint64_t along = KeyToward(flightYaw, viewYaw);
			if (!(keys & along) || (keys & Opposite(along)))
				return;
		}

		float side = 0.f;
		if (std::fabsf(turn) > 0.01f)
			side = turn > 0.f ? 1.f : -1.f;
		else if (!GET_VARIABLE(g_variables.m_mv_legit_strafe_check_mouse, bool))
		{
			const float nearest = viewYaw + std::round(NormalizeYaw(flightYaw - viewYaw) / 90.f) * 90.f;
			const float off = NormalizeYaw(nearest - flightYaw);
			if (std::fabsf(off) < 1.f)
				return;
			side = off > 0.f ? 1.f : -1.f;
		}

		if (side == 0.f)
			return;

		float afterSpeed = 0.f;
		const uint64_t push = BestStrafeKeys(pre, viewYaw, flightYaw, side, afterSpeed);
		if (!push)
			return;

		KeepMoveKeys(pCommand, pre, push);
		HoldRecorded(pCommand, push & pre.HeldBefore, false);
		HoldRecorded(pCommand, push & ~pre.HeldBefore, true);

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 1000))
			MESSAGE_INFO("[strafe] legit strafer: cmd %u mouse %.2f deg, flight %.0f view %.0f -> keys 0x%llx, speed %.1f -> %.1f", pCommand->CommandNumber, turn,
				flightYaw, viewYaw, static_cast<unsigned long long>(push), Speed2D(pre.Velocity), afterSpeed);
	}
}
