#include "movement_internal.h"
#include "shared/feature_api.h"
#include "shared/trick_common.h"
#include "fireman/options.h"
#include "../../config/variables.h"
#include "../practice/practice.h"
#include "leg_surf/leg_surf.h"
#include "texturebug/knobs.h"
#include "../../utils/perf.h"

// [perf] row per feature
#define MV_TIMED( name, call ) do { PERF_SCOPE( "mv " name ); call; } while ( 0 )
#include "../prediction/run_command_trial.h"

namespace MovementInternal
{
	uint64_t OwnMoveKeys = 0;
}

void Movement::RunPost(CUserCmd* pCommand)
{
	if (UI::Toggled || !pCommand || !pCommand->CSGOUserCmd.BaseUserCmd)
		return;

	// fireman's command is final-trialed as planned: nothing may rewrite it
	if (!FiremanActive && DescentCommand != pCommand->CommandNumber)
	{
		QuickStop(pCommand);
		FastLadder(pCommand);
	}

	// the risebug / head surf / texturebug / pixelsurf recode / fireman has the movement (RunLast writes it)
	if (RiseBugActive || HeadSurfActive || TextureBugActive || PixelRecodeActive || FiremanActive || EdgeAssistMoves(pCommand->CommandNumber) ||
		CornerStuckCommand == pCommand->CommandNumber)
	{
		if (TricksActive && Record.StepCount)
			SortSubtickSteps(pCommand);
		return;
	}

	if (!TricksActive)
		return;

	if (Replaying)
	{
		if (Record.MoveSet)
			SetBaseMove(pCommand, Record.ForwardMove, Record.LeftMove);

		return;
	}

	// whatever the features added, in the order of the tick
	if (Record.StepCount)
		SortSubtickSteps(pCommand);
}

void Movement::RunLast(CUserCmd* pCommand)
{
	if (!pCommand || !pCommand->CSGOUserCmd.BaseUserCmd)
		return;

	// the edgebug's / risebug's / head surf's command exactly as its trial ran it
	if (!UI::Toggled && (WriteEdgeAssist(pCommand) || WritePixelSurfRide(pCommand) || WriteRiseBug(pCommand) || WriteHeadSurfRide(pCommand) || WriteTextureBug(pCommand) || WriteFireman(pCommand) || WriteInstantDescent(pCommand) || WriteCornerStuck(pCommand)))
		return;

	if (!UI::Toggled)
		EmitStrafe(pCommand);

	// A cmd none of ours rebuilt still has to start where the game wrote it from. With the menu open as well: anti-aim
	// keeps turning cmds then (spin 180 with the menu open walked backwards on W).
	FixTickStart(pCommand);
}

void Movement::Run(CUserCmd* pCommand)
{
	TricksActive = false;
	Replaying = false;
	MoveRebuiltCommand = 0;
	TrickCore::NewCommand();
	CmdClockStart = std::chrono::steady_clock::now();

	if (!pCommand || !pCommand->CSGOUserCmd.BaseUserCmd)
		return;

	// your keys before any of ours (the quick stop leaves an axis you hold alone)
	OwnMoveKeys = pCommand->ButtonState.Value & MOVE_KEYS;

	// before anything moves the services: the start of this cmd's tick, for TickStartMove on every pass
	if (Globals::LocalPlayerPawn)
		CaptureTickStart(pCommand);

	if (UI::Toggled)
	{
		// no ride runs under the menu: a flag left on keeps the ps / tb indicator lit
		PixelSurfActive = TextureBugActive = PixelRecodeActive = LegSurfActive = false;
		return;
	}

	// where the player looks before the aim assist may turn the view
	Vector3D viewAngles(0.f, 0.f, 0.f);
	if (Interfaces::pCSGOInput)
	{
		if (Vector3D* pViewAngles = Interfaces::pCSGOInput->GetViewAngles())
			viewAngles = *pViewAngles;
	}

	MoveState state;
	if (!BuildState(state))
	{
		FiremanActive = LegSurfActive = false;
		return;
	}

	CornerStuckIdle(pCommand->CommandNumber);

	if (!TricksWanted())
	{
		Record.Valid = false;
		Plan.Valid = false;
		RiseBugActive = false;
		HeadSurfActive = false;
		TextureBugActive = false;
		PixelRecodeActive = false;
		PixelSurfActive = false;
		EdgeBugActive = false;
		JumpBugActive = false;
		LegSurfActive = false;
		EdgeSkipActive = false;
		ResetFireman();
		ResetAutoBounce();
		ResetCornerStuck();
		return;
	}

	const ULONGLONG now = GetTickCount64();

	// a later pass over a command that was already decided
	if (Record.Valid && Record.Command == pCommand->CommandNumber && now - Record.Time < 1000)
	{
		TricksActive = true;
		Replaying = true;
		ReplayRecord(pCommand);
		return;
	}

	PreState pre;
	if (!BuildPreState(state, pre))
	{
		static bool reported = false;
		if (!reported)
		{
			reported = true;
			MESSAGE_ERROR("movement: the movement services could not be read, bhop / strafe / jumpbug / edgebug / pixelsurf are off");
		}

		return;
	}

	pre.ViewAngles = viewAngles;

	// the drawn origin trails the tick start by up to one tick. Online Prediction::Post is gone by now (later passes wipe it), so
	// the drawn one stood in, 0.3-1.8 u off (12-13): the node origin, where the engine predicted the last cmd to end
	float start[3];
	if (RunCommandTrial::PredictedOrigin(state.Pawn, start))
	{
		const Vector3D predicted(start[0], start[1], start[2]);
		static ULONGLONG lastOriginLog = 0;
		if (now - lastOriginLog > 2000)
		{
			lastOriginLog = now;
			MESSAGE_INFO("[movement] tick start: drawn origin off by %.3f from the predicted one", (predicted - pre.Origin).Length());
		}
		pre.Origin = predicted;
	}

	// the cmd as the game built it: the ragebot and anti-aim change its keys and angles later
	CBaseUserCmdPB* pBaseCmd = pCommand->CSGOUserCmd.BaseUserCmd;
	pre.Buttons = pCommand->ButtonState.Value;
	pre.BaseForward = pBaseCmd->ForwardMove;
	pre.BaseLeft = pBaseCmd->SideMove;
	pre.BaseYaw = pBaseCmd->ViewAngles ? pBaseCmd->ViewAngles->Angle.y : viewAngles.y;

	Pre = pre;

	Record = CommandRecord{};
	Record.Valid = true;
	Record.Command = pCommand->CommandNumber;
	Record.Time = now;

	TricksActive = true;
	RunHeld = RiseBugActive || HeadSurfActive || TextureBugActive;
	EdgeBugActive = false;
	EdgeSkipActive = false;
	PixelSurfActive = false;
	TextureBugActive = false;
	PixelRecodeActive = false;
	LegSurfActive = false;

	// fireman (user 12-05): passive, only while no move key is held; a key stands it down, mid-ride too. Binds never
	// outrank it (an always-on edge jump bind made it yield forever); ej / lj / jb run when it does not own the cmd
	const bool userSteering = (Pre.Buttons & MOVE_KEYS) != 0 || std::fabsf(Pre.BaseForward) > 0.1f || std::fabsf(Pre.BaseLeft) > 0.1f;
	// user 12-06: style "always" ran it every cmd without move keys (widget hides the style) -> always = hold
	const key_bind_t& frKey = GET_VARIABLE(g_variables.m_mv_fireman_key, key_bind_t);
	const bool frBind = frKey.m_key_style != 0 ? BindActive(g_variables.m_mv_fireman_key) : n_practice::hold_active(frKey.m_key);
	const bool frHeld = FiremanVars::Enabled && frBind && !userSteering;
	const bool frSide = FiremanVars::Enabled && BindActive(g_variables.m_mv_fireman_side_key);

	// on a ladder only the ladder pieces; risebug / head surf end their rides there themselves
	if (state.OnLadder)
	{
		HeadSurfActive = false;
		ResetAutoBounce();
		ResetCornerStuck();

		// only the fireman writes in ladder movement while it owns it
		Fireman(pCommand, frHeld, frSide, nullptr);
		if (FiremanActive)
		{
			if (Record.StepCount)
				SortSubtickSteps(pCommand);
			return;
		}

		RiseBug(pCommand, Pre);
		HeadSurf(pCommand, Pre);
		if (InstantDescent(pCommand, Pre))
			return;
		if (!LadderGlideOff(pCommand, Pre))
			EdgeJump(pCommand, Pre);
		LadderRegrab(pCommand, Pre);
		if (Record.StepCount)
			SortSubtickSteps(pCommand);
		return;
	}

	// pushed off a ladder: before the rides, they would steer back to it
	if (LadderPushAway(pCommand, Pre))
	{
		HeadSurfActive = false;
		if (Record.StepCount)
			SortSubtickSteps(pCommand);
		return;
	}

	SlowWalk(pCommand, Pre);

	// order: pixelsurf, edgebug, texturebug, risebug / head surf, then jumps / bhop / strafe. The
	// first that owns the cmd ends the chain; risebug / head surf end their own runs when one before them owns it.
	// the hs bind joins the ps / tb engine call unless the old head surf held the last cmd (it goes first then)
	LegSurfHeadWanted = HeadEngineWanted(pCommand->CommandNumber);
	HeadSurfActive = false;

	// fireman bind held goes first (log 12-09: head surf took the -600 u/s catch cmd; 12-13 a5/a33/a36: head surf / seam
	// owned the whole fall, fireman first ran 8u over the floor at -500 u/s). Nothing to catch = the chain goes on
	const bool frFirst = frHeld;
	if (frFirst)
	{
		Fireman(pCommand, frHeld, frSide, nullptr);
		if (FiremanActive)
		{
			if (Record.StepCount)
				SortSubtickSteps(pCommand);
			return;
		}
	}

	// corner stuck bind held goes before the rides (live 12-14 17:18: steered / locked into the pocket at the jump apex, the leg surf
	// commit / approach ride took the same cmd with no leg line and slid off, every jump). Nothing to do = the chain goes on
	bool cornerOwns = false;
	MV_TIMED("corner stuck", cornerOwns = CornerStuck(pCommand, Pre));
	if (cornerOwns)
	{
		if (Record.StepCount)
			SortSubtickSteps(pCommand);
		return;
	}

	// pixelsurf / texturebug binds: the leg surf engine (ps slot first; the tb slot only if the ps slot did not search)
	MV_TIMED("pixelsurf", PixelSurfRide(pCommand, Pre));
	// the eb read the pinned vz of a glued hull as an edgebug due now and took the cmd: head holds reset, 1 of 5 fell (live 12-15 14:36 / 14:44).
	// Interium's kept tick claims the whole input the same way
	if (PixelRecodeActive || (RunHeld && SurfGlueVars::Held()))
		EdgeBugFeedback(pCommand->CommandNumber, Pre);
	else
		MV_TIMED("edgebug", EdgeBug(pCommand, Pre));
	MV_TIMED("texturebug", TextureBug(pCommand, Pre));
	MV_TIMED("risebug", RiseBug(pCommand, Pre));
	MV_TIMED("head surf + lip scan", HeadSurf(pCommand, Pre));
	MV_TIMED("head surf engine", HeadSurfEngine(pCommand, Pre));

	const bool ebOwns = EdgeBugActive || EdgeAssistMoves(pCommand->CommandNumber);
	const bool earlier = PixelRecodeActive || ebOwns || TextureBugActive || RiseBugActive || HeadSurfActive;
	const char* frOwner = PixelRecodeActive ? "Pixelsurf owns command" : ebOwns ? "Edgebug owns command" : TextureBugActive ? "Texturebug owns command"
		: (RiseBugActive || HeadSurfActive) ? "Rise Bug / Wallsurf owns command" : nullptr;
	if (!frFirst)
		Fireman(pCommand, frHeld, frSide, frOwner);
	// auto bounce: after the rides, before the jumps / strafes (its cmds keep their move; the bhop presses its owed jump)
	bool abOwns = false;
	MV_TIMED("auto bounce", abOwns = AutoBounce(pCommand, Pre, earlier || FiremanActive));
	if (earlier || FiremanActive || abOwns)
	{
		if ((FiremanActive || abOwns) && Record.StepCount)
			SortSubtickSteps(pCommand);
		return;
	}

	EdgeJump(pCommand, Pre);
	EdgeStop(pCommand, Pre);
	LadderRegrab(pCommand, Pre);
	JumpBug(pCommand, Pre);
	SnapTap(pCommand, Pre);
	NullStrafes(pCommand, Pre);
	CrouchBug(pCommand, Pre);
	DelayHop(pCommand, Pre);
	AirDuck(pCommand, Pre);
	AutoDuck(pCommand, Pre);
	JumpDuckHold(pCommand, Pre);
	Bhop(pCommand, Pre);
	LongJump(pCommand, Pre);
	MiniJump(pCommand, Pre);
	BlockBot(pCommand, Pre);
	LegitStrafe(pCommand, Pre);
	LadderGlide(pCommand, Pre);

	if (Record.StepCount)
		SortSubtickSteps(pCommand);

	PlanStrafe(pCommand, Pre);
}

void Movement::Paint()
{
	if (UI::Toggled || !Globals::LocalPlayerPawn || !Globals::LocalPlayerPawn->IsEntityAlive())
		return;

	DrawRiseBug();
	DrawHeadSurf();
	DrawEdgeBug();
	DrawAutoBounce();
	DrawCornerStuck();
}
