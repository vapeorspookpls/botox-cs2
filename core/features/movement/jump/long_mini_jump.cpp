#include "jump_common.h"
#include "key_cancel.h"

namespace
{
	using namespace MovementInternal;

	bool JumpThisCommand(CUserCmd* pCommand, const PreState& pre, float& when, const char*& source)
	{
		if (JumpPressCommand == pCommand->CommandNumber)
		{
			when = JumpPressWhen;
			source = "ours";
			return true;
		}

		if (pre.OnGround && GameJumpPress(pCommand, when))
		{
			source = "your +jump";
			return true;
		}

		return false;
	}

	// the cmds of the last long / mini jump (their duck after it)
	uint32_t LongDuck = 0;
	uint32_t MiniDuck = 0;

	uint64_t CancelKey = 0; // 0 = not picked yet
	float CancelLastVz = 0.f;

	// a duck pressed at the jump's moment, run before the jump (the game runs steps of one moment in their order: ducked
	// first = a ducked jump). Ours: the duck goes before our jump steps; your +jump: the game's jump steps out, the duck,
	// then the jump pressed again at the same moment
	void DuckAtJump(CUserCmd* pCommand, float when, bool ours)
	{
		TakeOver(pCommand, IN_DUCK, false);
		if (ours)
		{
			AddButtonStep(pCommand, IN_DUCK, true, when);
			PutBeforeJump(pCommand);
			return;
		}

		TakeOver(pCommand, IN_JUMP, false);
		AddButtonStep(pCommand, IN_DUCK, true, when);
		AddButtonStep(pCommand, IN_JUMP, true, when);
	}
}

namespace MovementInternal
{
	using namespace Jump;

	uint32_t LongJumpCommand = 0;
	bool LongJumpCancels = false;

	// the duck long / mini jump keep after their jump: before the bhop, so its landing runs with the hull it will have
	void JumpDuckHold(CUserCmd* pCommand, const PreState& pre)
	{
		const uint32_t command = pCommand->CommandNumber;

		// a risebug / head surf / texturebug ride picking up mid flight keeps the held duck (no unduck mid climb)
		const bool keep = RideKeepsDuck(command);
		const bool longOn = GET_VARIABLE(g_variables.m_mv_long_jump, bool) && BindActive(g_variables.m_mv_long_jump_key) && (!OtherOwnsTick() || keep);
		if (!longOn)
			LongDuck = 0;
		else if (LongDuck && command == LongDuck + 1)
		{
			TakeOver(pCommand, IN_DUCK, false);
			HoldRecorded(pCommand, IN_DUCK, false);
			return;
		}

		const bool miniOn = GET_VARIABLE(g_variables.m_mv_mini_jump, bool) && BindActive(g_variables.m_mv_mini_jump_key) && (!OtherOwnsTick() || keep);
		if (!miniOn || !GET_VARIABLE(g_variables.m_mv_mini_jump_hold_duck, bool))
		{
			MiniDuck = 0;
			return;
		}

		// hold crouch: the duck stays for the flight
		if (!MiniDuck || command <= MiniDuck)
			return;

		if (pre.OnGround && command > MiniDuck + 1)
		{
			MiniDuck = 0;
			return;
		}

		if (!(pre.Buttons & IN_DUCK))
		{
			TakeOver(pCommand, IN_DUCK, false);
			HoldRecorded(pCommand, IN_DUCK, false);
		}
	}

	// only while your jump is in the cmd: a held key with no jump would log every tick
	void DuckJumpSkipped(const char* name, uint32_t command, const PreState& pre, const char* reason)
	{
		static ULONGLONG lastLog = 0;
		if ((pre.Buttons & IN_JUMP) && LogEvery(lastLog, 1000))
			MESSAGE_INFO("[jump] %s: cmd %u skipped, %s (on the ground %d)", name, command, reason, pre.OnGround ? 1 : 0);
	}

	// what the game makes of the duck + jump as written; the trial only runs when it logs
	void CheckDuckJump(CUserCmd* pCommand, const char* name, float when)
	{
		static ULONGLONG lastLog = 0;
		if (!LogEvery(lastLog, 500))
			return;

		SortSubtickSteps(pCommand);
		TrialPlayer start, after;
		if (!TrialTick(pCommand, start, after))
		{
			MESSAGE_INFO("[jump] %s check: cmd %u, trial could not run", name, pCommand->CommandNumber);
			return;
		}

		MESSAGE_INFO("[jump] %s check: cmd %u jump at %.4f -> %s, vz %.1f, duck %.2f -> %.2f", name, pCommand->CommandNumber, when,
			(after.Flags & FL_ONGROUND) ? "NO JUMP, still on the ground" : "in the air", after.Velocity.z, start.DuckAmount, after.DuckAmount);
	}

	// duck pressed at the jump's moment (before it), held through the next tick: a ducked jump
	void LongJump(CUserCmd* pCommand, const PreState& pre)
	{
		if (!GET_VARIABLE(g_variables.m_mv_long_jump, bool) || !BindActive(g_variables.m_mv_long_jump_key))
			return;

		const uint32_t command = pCommand->CommandNumber;
		if (OtherOwnsTick())
		{
			DuckJumpSkipped("long jump", command, pre, "a jumpbug / edgebug / ride owns the cmd");
			return;
		}

		float when = 0.f;
		const char* source = "";
		if (!JumpThisCommand(pCommand, pre, when, source))
		{
			DuckJumpSkipped("long jump", command, pre, "no jump press of ours or yours in it");
			return;
		}

		if (!(pre.Buttons & IN_DUCK))
		{
			DuckAtJump(pCommand, when, JumpPressCommand == command);
			HoldRecorded(pCommand, IN_DUCK, !(pre.HeldBefore & IN_DUCK));
		}

		LongDuck = command;
		LongJumpCommand = command;
		LongJumpCancels = GET_VARIABLE(g_variables.m_mv_long_jump_adaptive, bool);
		CancelKey = 0;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 500))
			MESSAGE_INFO("[jump] long jump: cmd %u, %s jump at %.4f -> duck pressed there%s, held through cmd %u", command, source, when,
				(pre.Buttons & IN_DUCK) ? " (yours already)" : "", command + 1);
		CheckDuckJump(pCommand, "long jump", when);
	}

	// ponytail: starts the cmd after the jump, the jump cmd's rest keeps the key (cutting it at 0 costs ground speed before the jump)
	void LongJumpKeyCancel(CUserCmd* pCommand, const PreState& pre)
	{
		if (!LongJumpCancels)
			return;

		if (!GET_VARIABLE(g_variables.m_mv_long_jump, bool) || !GET_VARIABLE(g_variables.m_mv_long_jump_adaptive, bool))
		{
			LongJumpCancels = false;
			return;
		}

		const uint32_t command = pCommand->CommandNumber;
		const uint32_t since = command - LongJumpCommand;
		if (!CancelKey)
		{
			// still on the ground = the jump did not run
			if (pre.OnGround || Speed2D(pre.Velocity) <= 1.f)
			{
				LongJumpCancels = false;
				return;
			}

			CancelKey = KeyToward(std::atan2f(pre.Velocity.y, pre.Velocity.x) * RAD_TO_DEG, pre.ViewAngles.y);
			CancelLastVz = pre.Velocity.z;
			MESSAGE_INFO("[jump] long jump: cmd %u cancels key 0x%llx", command, static_cast<unsigned long long>(CancelKey));
		}

		const auto& stop = GET_VARIABLE(g_variables.m_mv_long_jump_adaptive_stop, std::vector<bool>);
		const auto ticked = [&stop](size_t i) { return stop.size() > i && stop[i]; };
		const uint32_t maxSince = static_cast<uint32_t>(std::lroundf(GET_VARIABLE(g_variables.m_mv_long_jump_adaptive_time, float) / TICK_INTERVAL));

		const char* why = GET_VARIABLE(g_variables.m_mv_air_strafe, bool) && BindActive(g_variables.m_mv_air_strafe_key) ? "air strafe"
			: CancelStop(ticked(0), ticked(1), ticked(2), (pre.Buttons & CancelKey) != 0, pre.OnGround, CancelLastVz, pre.Velocity.z, since, maxSince);
		CancelLastVz = pre.Velocity.z;
		if (why)
		{
			LongJumpCancels = false;
			MESSAGE_INFO("[jump] long jump: cmd %u key cancel ends (%s) after %u cmds", command, why, since);
			return;
		}

		// what snap tap / null strafes left
		const uint64_t keys = pCommand->ButtonState.Value & pre.Buttons & MOVE_KEYS;
		if ((keys & CancelKey) && !OtherOwnsTick())
			KeepMoveKeys(pCommand, pre, keys & ~CancelKey);
	}

	// duck tapped at the jump's moment, let go 0.01 of a tick later
	void MiniJump(CUserCmd* pCommand, const PreState& pre)
	{
		if (!GET_VARIABLE(g_variables.m_mv_mini_jump, bool) || !BindActive(g_variables.m_mv_mini_jump_key))
			return;

		const uint32_t command = pCommand->CommandNumber;
		if (OtherOwnsTick())
		{
			DuckJumpSkipped("mini jump", command, pre, "a jumpbug / edgebug / ride owns the cmd");
			return;
		}

		if (LongJumpCommand == command)
		{
			DuckJumpSkipped("mini jump", command, pre, "long jump took the cmd (both keys on)");
			return;
		}

		float when = 0.f;
		const char* source = "";
		if (!JumpThisCommand(pCommand, pre, when, source))
		{
			DuckJumpSkipped("mini jump", command, pre, "no jump press of ours or yours in it");
			return;
		}

		// a duck you hold stays: only the jump
		if (pre.Buttons & IN_DUCK)
		{
			DuckJumpSkipped("mini jump", command, pre, "your duck is held");
			return;
		}

		const bool holdDuck = GET_VARIABLE(g_variables.m_mv_mini_jump_hold_duck, bool);
		DuckAtJump(pCommand, when, JumpPressCommand == command);
		if (holdDuck)
			HoldRecorded(pCommand, IN_DUCK, !(pre.HeldBefore & IN_DUCK));
		else
		{
			AddButtonStep(pCommand, IN_DUCK, false, std::fminf(when + 0.01f, 1.f));
			DropRecorded(pCommand, IN_DUCK, true);
		}

		MiniDuck = command;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 500))
			MESSAGE_INFO("[jump] mini jump: cmd %u, %s jump at %.4f -> duck %.4f..%s", command, source, when, when, holdDuck ? "held" : "+0.01");
		CheckDuckJump(pCommand, "mini jump", when);
	}
}
