#include "strafe_common.h"

namespace MovementInternal::StrafeCommon
{
	bool SurfOwnsTick()
	{
		return MovementInternal::RideOwnsTick(MovementInternal::Record.Command);
	}
}

namespace MovementInternal
{
	void KeepMoveKeys(CUserCmd* pCommand, const PreState& pre, uint64_t keep)
	{
		const float forwardSize = std::fabsf(pre.BaseForward) > 0.001f ? std::fabsf(pre.BaseForward) : 1.f;
		const float leftSize = std::fabsf(pre.BaseLeft) > 0.001f ? std::fabsf(pre.BaseLeft) : 1.f;
		const float forward = ((keep & IN_FORWARD) ? forwardSize : 0.f) - ((keep & IN_BACK) ? forwardSize : 0.f);
		const float left = ((keep & IN_MOVELEFT) ? leftSize : 0.f) - ((keep & IN_MOVERIGHT) ? leftSize : 0.f);

		FeatureMove(pCommand, forward, left, true);
		DropRecorded(pCommand, MOVE_KEYS & ~keep, false);
	}

	uint64_t KeyToward(float worldYaw, float viewYaw)
	{
		const float relative = NormalizeYaw(worldYaw - viewYaw);
		if (std::fabsf(relative) <= 45.f)
			return IN_FORWARD;
		if (std::fabsf(relative) >= 135.f)
			return IN_BACK;
		return relative > 0.f ? IN_MOVELEFT : IN_MOVERIGHT;
	}

	float MouseTurn(uint32_t command, float yaw)
	{
		static uint32_t lastCommand = 0;
		static float lastYaw = 0.f;
		static float turn = 0.f;
		if (command == lastCommand)
			return turn;

		turn = (lastCommand && command == lastCommand + 1) ? NormalizeYaw(yaw - lastYaw) : 0.f;
		lastCommand = command;
		lastYaw = yaw;
		return turn;
	}
}
