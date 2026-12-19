// CALL SITE: subtick_steps.cpp TricksWanted() return -> append `|| AnyFeatureWanted()` (edge jump / edge stop / slow walk / quick stop need Run's Pre + Record)
#include "feature_api.h"
#include "../../practice/practice.h"
#include "../../../config/variables.h"

namespace MovementInternal
{
	uint32_t JumpPressCommand = 0;
	float JumpPressWhen = 0.f;
	uint32_t EdgeJumpCommand = 0;
	uint32_t LadderJumpCommand = 0;
	uint32_t LadderTopCommand = 0;
	uint32_t NoRegrabCommand = 0;

	bool BindActive(std::uint32_t bindVariable)
	{
		return n_practice::bind_active(GET_VARIABLE(bindVariable, key_bind_t));
	}

	bool AnyFeatureWanted()
	{
		const auto on = [](std::uint32_t enabled, std::uint32_t key) { return GET_VARIABLE(enabled, bool) && BindActive(key); };

		return GET_VARIABLE(g_variables.m_mv_bhop, bool) || GET_VARIABLE(g_variables.m_mv_quick_stop, bool) ||
			on(g_variables.m_mv_air_strafe, g_variables.m_mv_air_strafe_key) ||
			on(g_variables.m_mv_jump_bug, g_variables.m_mv_jump_bug_key) ||
			on(g_variables.m_mv_edge_jump, g_variables.m_mv_edge_jump_key) ||
			on(g_variables.m_mv_edge_stop, g_variables.m_mv_edge_stop_key) ||
			on(g_variables.m_mv_slow_walk, g_variables.m_mv_slow_walk_key) ||
			on(g_variables.m_mv_blockbot, g_variables.m_mv_blockbot_key) ||
			on(g_variables.m_mv_long_jump, g_variables.m_mv_long_jump_key) ||
			on(g_variables.m_mv_mini_jump, g_variables.m_mv_mini_jump_key) ||
			on(g_variables.m_mv_crouch_bug, g_variables.m_mv_crouch_bug_key) ||
			on(g_variables.m_mv_delay_hop, g_variables.m_mv_delay_hop_key) ||
			on(g_variables.m_mv_air_duck, g_variables.m_mv_air_duck_key) ||
			on(g_variables.m_mv_auto_duck, g_variables.m_mv_auto_duck_key) ||
			on(g_variables.m_mv_legit_strafe, g_variables.m_mv_legit_strafe_key) ||
			GET_VARIABLE(g_variables.m_mv_no_ladder_regrab, bool) || GET_VARIABLE(g_variables.m_mv_snap_tap, bool) ||
			on(g_variables.m_mv_ladder_glide, g_variables.m_mv_ladder_glide_key) || on(g_variables.m_mv_instant_descent, g_variables.m_mv_instant_descent_key) ||
			on(g_variables.m_mv_auto_bounce, g_variables.m_mv_auto_bounce_key) ||
			on(g_variables.m_mv_corner_stuck, g_variables.m_mv_corner_stuck_key) ||
			GET_VARIABLE(g_variables.m_mv_null_strafes, bool) || LongJumpCancels;
	}

	void FeatureMove(CUserCmd* pCommand, float forward, float left, bool record)
	{
		// a second move of the same cmd goes on from the first one (both at 0)
		float startForward = 0.f, startLeft = 0.f;
		if (record && Record.MoveSet)
		{
			startForward = Record.ForwardMove;
			startLeft = Record.LeftMove;
		}
		else
			TickStartMove(pCommand, startForward, startLeft);

		if (record)
		{
			TakeOver(pCommand, MOVE_KEYS, true);
			Record.MoveSet = true;
			Record.ForwardMove = forward;
			Record.LeftMove = left;
		}
		else
			RemoveMovementSteps(pCommand, MOVE_KEYS, true);

		SetBaseMove(pCommand, forward, left);
		AddStep(pCommand, 0, false, 0.f, forward - startForward, left - startLeft, false, true, record);
		MoveRebuiltCommand = pCommand->CommandNumber;
	}

	bool RideOwnsTick(uint32_t command)
	{
		// RunHeld: the risebug / head surf / texturebug ride of the last cmd goes on (their flags of this cmd are set later)
		return RunHeld || JumpBugActive || JumpBugCommand == command || EdgeBugActive || PixelSurfActive || PixelRecodeActive;
	}

	void NoteJumpPress(uint32_t command, float when)
	{
		JumpPressCommand = command;
		JumpPressWhen = when;
	}

	bool GameJumpPress(CUserCmd* pCommand, float& when)
	{
		auto& subtickMoves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		if (!subtickMoves.pRep)
			return false;

		const int count = SubtickStepCount(pCommand);
		for (int i = 0; i < count; i++)
		{
			const CSubtickMoveStep* pStep = subtickMoves.pRep->tElements[i];
			if (pStep && (pStep->CachedBits & MOVESTEP_BITS_BUTTON) && (pStep->Buttons & IN_JUMP) && pStep->Pressed)
			{
				when = std::clamp(pStep->When, 0.f, 1.f);
				return true;
			}
		}

		return false;
	}

	// the game runs a duck and a jump at the same moment in the order of the steps: the duck first makes it a ducked jump
	void PutBeforeJump(CUserCmd* pCommand)
	{
		auto& subtickMoves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		if (subtickMoves.pRep)
		{
			auto* elements = subtickMoves.pRep->tElements;
			for (int i = SubtickStepCount(pCommand) - 1; i > 0; i--)
			{
				CSubtickMoveStep* pPrev = elements[i - 1];
				CSubtickMoveStep* pThis = elements[i];
				if (!pPrev || !pThis || !(pPrev->CachedBits & MOVESTEP_BITS_BUTTON) || !(pPrev->Buttons & IN_JUMP) || pPrev->When < pThis->When)
					break;

				elements[i - 1] = pThis;
				elements[i] = pPrev;
			}
		}

		for (int i = Record.StepCount - 1; i > 0; i--)
		{
			RecordedStep& prev = Record.Steps[i - 1];
			if (!prev.HasButton || !(prev.Button & IN_JUMP) || prev.When < Record.Steps[i].When)
				break;

			std::swap(prev, Record.Steps[i]);
		}
	}
}
