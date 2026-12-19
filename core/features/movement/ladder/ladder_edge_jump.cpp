#include "../shared/feature_api.h"
#include "../shared/trick_common.h"
#include "../../../config/variables.h"

namespace
{
	using namespace MovementInternal;

	// the climb keys pull you back on the ladder: out of the flight until let go, at most this long
	constexpr uint32_t KEYS_OUT_CMDS = 64;
	// 270 u/s: past the ladder's reach, the rides may have the cmds again
	constexpr uint32_t CLEAR_CMDS = 8;
	// caught again anyway: climb as you do, no push every 2 cmds
	constexpr uint32_t RETRY_CMDS = 32;

	uint32_t PushCommand = 0; // the push still keeps keys out
	uint32_t LastPush = 0;
	uint64_t PushKeys = 0;
}

namespace MovementInternal
{
	uint8_t MoveTypeNow()
	{
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		return TrickCore::Read<uint8_t>(pawn, TrickCore::Field("C_BaseEntity", "m_nActualMoveType"), MOVETYPE_WALK);
	}

	Vector3D LadderNormal()
	{
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		const uintptr_t services = TrickCore::Read<uintptr_t>(pawn, TrickCore::Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
		return services ? TrickCore::Read<Vector3D>(services, TrickCore::Field("CCSPlayer_MovementServices", "m_vecLadderNormal"), Vector3D(0.f, 0.f, 0.f)) : Vector3D(0.f, 0.f, 0.f);
	}

	bool LadderPushAway(CUserCmd* pCommand, const PreState& pre)
	{
		if (!PushCommand)
			return false;

		const uint32_t since = pCommand->CommandNumber - PushCommand;
		if (since == 1)
			MESSAGE_INFO("[ladder] edge jump: cmd %u after the push: moving %.1f %.1f %.1f", pCommand->CommandNumber, pre.Velocity.x, pre.Velocity.y, pre.Velocity.z);

		PushKeys &= pre.Buttons;
		if (!PushKeys || pre.OnGround || since > KEYS_OUT_CMDS)
		{
			PushCommand = 0;
			return false;
		}

		KeepMoveKeys(pCommand, pre, pre.Buttons & MOVE_KEYS & ~PushKeys);
		LadderTopCommand = pCommand->CommandNumber;
		return since <= CLEAR_CMDS;
	}

	// climbing (user 12-19: "push off ladder"): the last cmd on the ladder jumps at 0 = the game throws you 270 off it, vz 0.
	// Off the ladder's end going down = murky MOVEMENT::LadderJump 1:1: cmd predicted off the ladder = exit cmd;
	// exit + next = jump held, keys out; 2..14 = duck held, keys out
	bool LadderEdgeJump(CUserCmd* pCommand, const PreState& pre, bool enabled)
	{
		static uint32_t savedCommand = 0;
		static bool found = false;

		const uint32_t command = pCommand->CommandNumber;
		const bool onLadder = MoveTypeNow() == MOVETYPE_LADDER;
		if (onLadder && PushCommand)
		{
			MESSAGE_INFO("[ladder] edge jump: cmd %u on the ladder %u cmds after the push", command, command - PushCommand);
			PushCommand = 0;
		}

		if (!enabled)
		{
			found = false;
			return false;
		}

		if (!found && onLadder)
		{
			TrialPlayer start, after;
			const bool tried = TrialTick(pCommand, start, after);
			// yours, held or inside the cmd (wheel)
			float pressedAt = 0.f;
			const bool jumps = ((pre.Buttons | pCommand->ButtonState.ValueScroll) & IN_JUMP) != 0 || GameJumpPress(pCommand, pressedAt);
			static ULONGLONG lastQuiet = 0;
			if ((!tried || jumps) && LogEvery(lastQuiet, 1000))
				MESSAGE_INFO("[ladder] edge jump: cmd %u on the ladder, kept out: %s", command, tried ? "jump is held / pressed" : "the trial could not run");

			bool leaves = tried && after.MoveType != MOVETYPE_LADDER;
			if (tried && (start.Velocity.z > 0.f || after.Velocity.z > 0.f))
			{
				if (jumps || (LastPush && command - LastPush <= RETRY_CMDS))
					return false;

				// the next cmd starts above the ladder = too late to jump off it: look 2 ahead.
				// fast ladder writes 400 up after this (RunPost), the trial climbs with your keys
				const bool fast = GET_VARIABLE(g_variables.m_mv_fast_ladder, bool) && BindActive(g_variables.m_mv_fast_ladder_key);
				TrialPlayer from, ahead;
				leaves = leaves || (TrialTick(pCommand, from, ahead, fast ? 4 : 2) && ahead.MoveType != MOVETYPE_LADDER);
				if (!leaves)
					return false;

				KeepMoveKeys(pCommand, pre, 0);
				TakeOver(pCommand, IN_JUMP, false);
				AddButtonStep(pCommand, IN_JUMP, true, 0.f);
				AddButtonStep(pCommand, IN_JUMP, false, 0.f);
				DropRecorded(pCommand, IN_JUMP, true);
				NoteJumpPress(command, 0.f);
				LadderJumpCommand = LadderTopCommand = PushCommand = LastPush = command;
				PushKeys = pre.Buttons & MOVE_KEYS;
				MESSAGE_INFO("[ladder] edge jump: cmd %u last cmd on the ladder, pushed off it | keys 0x%llx out, yaw %.1f, z %.2f, climbing %.1f", command,
					static_cast<unsigned long long>(PushKeys), pre.BaseYaw, pre.Origin.z, start.Velocity.z);
				return true;
			}

			if (leaves)
			{
				savedCommand = command;
				found = true;
				MESSAGE_INFO("[ladder] edge jump: cmd %u leaves the ladder (move type after %u, vz after %.1f) -> jump 2 cmds, duck 13, keys out", command,
					static_cast<unsigned>(after.MoveType), after.Velocity.z);
			}
		}

		const uint32_t since = command - savedCommand;
		// deviation: murky clears found only on key release; botox bind style 0 (always) would never release = once per session.
		// cmd numbers restart per level: an old mark is ahead, the wrap makes it far
		if (!savedCommand || since >= 15)
		{
			found = false;
			savedCommand = 0;
			return false;
		}

		const uint64_t button = since <= 1 ? IN_JUMP : IN_DUCK;
		KeepMoveKeys(pCommand, pre, 0);
		TakeOver(pCommand, button, false);
		const bool fresh = !(pre.HeldBefore & button);
		if (fresh)
			AddButtonStep(pCommand, button, true, 0.f);
		HoldRecorded(pCommand, button, fresh);
		if (button == IN_JUMP)
		{
			if (fresh)
				NoteJumpPress(command, 0.f);
			LadderJumpCommand = command;
		}
		return true;
	}
}
