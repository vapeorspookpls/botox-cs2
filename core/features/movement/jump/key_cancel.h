#pragma once

#include <cstdint>

namespace MovementInternal::Jump
{
	// long jump adaptive key cancelling: why it ends this cmd, nullptr = goes on. No stop ticked = landed, or it would never end.
	// lastVz / vz: a hop lands and jumps inside one tick, no cmd starts on the ground: only the new jump's speed shows it
	inline const char* CancelStop(bool stopLetGo, bool stopLanded, bool stopTimed, bool keyHeld, bool onGround, float lastVz, float vz, uint32_t since, uint32_t maxSince)
	{
		if (stopLetGo && !keyHeld)
			return "let go";
		if ((stopLanded || (!stopLetGo && !stopTimed)) && (onGround || (vz > 100.f && vz > lastVz + 100.f)))
			return "landed";
		if (stopTimed && since >= maxSince)
			return "time";
		return nullptr;
	}
}
