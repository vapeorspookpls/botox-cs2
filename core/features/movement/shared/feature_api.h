#pragma once

#include "../movement_internal.h"

namespace MovementInternal
{
	// ---- feature_common.cpp ----

	bool BindActive(std::uint32_t bindVariable); // botox bind: style 0 always, 1 hold, 2 toggle
	bool AnyFeatureWanted();                        // any of these features on: Run has to build the command
	// input apply: the game's forward / left steps out, the move as one analog step at the tick's start
	void FeatureMove(CUserCmd* pCommand, float forward, float left, bool record);
	// a jump press of ours in this cmd and its moment (bhop, edge jump, ground press): long / mini jump duck there
	extern uint32_t JumpPressCommand;
	extern float JumpPressWhen;
	void NoteJumpPress(uint32_t command, float when);
	// a jumpbug / edgebug / pixelsurf / risebug / head surf / texturebug has this cmd: the small features keep out
	bool RideOwnsTick(uint32_t command);
	// the game's own jump press step in the cmd (manual +jump), its moment
	bool GameJumpPress(CUserCmd* pCommand, float& when);
	// the step just added (last in the cmd and in Record) goes before the jump step at the same moment
	void PutBeforeJump(CUserCmd* pCommand);

	// ---- trial.cpp ----

	struct TrialPlayer
	{
		bool Ok = false;
		uint32_t Flags = 0;
		uint8_t MoveType = 0;
		Vector3D Velocity;
		bool HasLanded = false; // m_ModernJump found
		int LandedTick = 0;
		float LandedFrac = 0.f;
		bool HasJumpPress = false; // m_nLastActualJumpPressTick / Frac found
		int JumpPressTick = 0;
		float JumpPressFrac = 0.f;
		int TickBase = 0;          // the controller's m_nTickBase
		float DuckAmount = 0.f;    // m_flDuckAmount
		bool HasOrigin = false;    // scene node origin read
		Vector3D Origin;
		float LadderJumpTime = 0.f; // m_ignoreLadderJumpTime
	};
	// the player at the start of pCommand's tick and after `ticks` ticks of it, run through the game's movement
	bool TrialTick(CUserCmd* pCommand, TrialPlayer& start, TrialPlayer& after, int ticks = 1);
	// a controller tick base as m_nLastLandedTick / m_nLastJumpTick count it (world-group conversion, jump_common.cpp)
	int MoveTick(int tickBase);
	// the same with a jump tapped at `when` (taken out again after): true = the jump happened. held = the jump is held: let go
	// and pressed again there. duckPulse = jumpbug's duck too: pressed at 0, let go at `when`
	bool TrialJumpAt(CUserCmd* pCommand, float when, TrialPlayer& after, bool held = false, bool duckPulse = false);
	// `ticks` ticks of the cmd with duck held (duck) or let go: landed / z = the first tick on the ground and its origin z. Returns the ticks run
	int TrialFall(CUserCmd* pCommand, bool duck, bool heldBefore, int ticks, bool& landed, float& z);

	// ---- ground\ ----

	void SlowWalk(CUserCmd* pCommand, const PreState& pre);
	void EdgeJump(CUserCmd* pCommand, const PreState& pre);
	void EdgeStop(CUserCmd* pCommand, const PreState& pre);
	void FastLadder(CUserCmd* pCommand);
	// blockbot wrote this cmd's move: the strafers keep out
	void BlockBot(CUserCmd* pCommand, const PreState& pre);
	extern uint32_t BlockBotCommand;

	// ---- jump\ ----

	void CrouchBug(CUserCmd* pCommand, const PreState& pre);
	void DelayHop(CUserCmd* pCommand, const PreState& pre);
	void JumpDuckHold(CUserCmd* pCommand, const PreState& pre);
	void LongJump(CUserCmd* pCommand, const PreState& pre);
	// long jump "adaptive key cancelling": the key along the flight stays out of the cmds after the jump, until a ticked stop.
	// Goes before the bhop (its landing search runs the keys as sent); goes on with the long jump key let go
	void LongJumpKeyCancel(CUserCmd* pCommand, const PreState& pre);
	extern bool LongJumpCancels;
	void MiniJump(CUserCmd* pCommand, const PreState& pre);
	void AirDuck(CUserCmd* pCommand, const PreState& pre);
	void AutoDuck(CUserCmd* pCommand, const PreState& pre);
	// the tick lands (FindLanding, once per cmd): the first moment a press in it jumps. false = no landing or no press jumps
	bool LandingJumpAt(CUserCmd* pCommand, float& when);

	// ---- ladder\ ----

	uint8_t MoveTypeNow();
	// edge jump "on ladders": true = it has the cmd (the push off at the top, a fall off the ladder's end)
	bool LadderEdgeJump(CUserCmd* pCommand, const PreState& pre, bool enabled);
	// in the air after that push: the climb keys stay out until let go. Goes before every ride; true = it has the cmd
	bool LadderPushAway(CUserCmd* pCommand, const PreState& pre);
	void LadderRegrab(CUserCmd* pCommand, const PreState& pre);
	// Ladder Glide: in the air, a cmd that would catch a ladder flies on without move keys
	void LadderGlide(CUserCmd* pCommand, const PreState& pre);
	// on a ladder the cmd after a glide (caught anyway): jump off, keys out. true = it has the cmd
	bool LadderGlideOff(CUserCmd* pCommand, const PreState& pre);
	extern uint32_t GlideCommand;
	Vector3D LadderNormal();
	// Instant Descent: on a ladder, holding the key that climbs down. true = it has the cmd (RunLast writes it)
	bool InstantDescent(CUserCmd* pCommand, const PreState& pre);
	bool WriteInstantDescent(CUserCmd* pCommand);
	extern uint32_t DescentCommand;

	// ---- strafe\ ----

	// only these of your move keys stay in the cmd (the others let go, forward / left from what is left)
	void KeepMoveKeys(CUserCmd* pCommand, const PreState& pre, uint64_t keep);
	// the key whose direction (relative to the view) is nearest a world yaw
	uint64_t KeyToward(float worldYaw, float viewYaw);
	// the mouse's yaw since the last cmd (left positive), 0 when the last one is not on record
	float MouseTurn(uint32_t command, float yaw);
	void SnapTap(CUserCmd* pCommand, const PreState& pre);
	void NullStrafes(CUserCmd* pCommand, const PreState& pre);
	void LegitStrafe(CUserCmd* pCommand, const PreState& pre);

	// ---- bounce\auto_bounce.cpp ----

	// after the rides (yield = one of them / the fireman has the cmd): true = it wrote this cmd's move, nothing after it moves
	bool AutoBounce(CUserCmd* pCommand, const PreState& pre, bool yield);
	void ResetAutoBounce();
	void DrawAutoBounce();
	// the bounce owes a jump on its landing: the bhop presses it in this cmd as if jump were held
	extern uint32_t AutoBounceJumpCommand;

	// ---- corner_stuck\corner_stuck.cpp ----

	// bind held in the air near a wall's outer corner, before the rides (fireman-first only goes earlier): true = it wrote this cmd's move
	bool CornerStuck(CUserCmd* pCommand, const PreState& pre);
	// RunLast: the kept plan written again
	bool WriteCornerStuck(CUserCmd* pCommand);
	void ResetCornerStuck();
	// a map loads: the kept spots are the old map's
	void CornerStuckLevelInit();
	void DrawCornerStuck();
	// every cmd, bind or not: reads the map's corners once, looks which kept spots' marks the eye sees (traces: CreateMove, not Paint)
	void CornerStuckIdle(uint32_t command);
	// the cmd corner stuck wrote (RunPost leaves it alone)
	extern uint32_t CornerStuckCommand;

	// "performed" signals: the cmd number the trick was actually written into (indicators / sounds read these)
	extern uint32_t EdgeJumpCommand;
	extern uint32_t LadderJumpCommand;
	extern uint32_t LadderTopCommand; // pushed off a ladder top, the climb keys are out: fast ladder / strafers keep out
	extern uint32_t LongJumpCommand;
	extern uint32_t JumpBugCommand;
	extern uint32_t CrouchBugCommand;
	extern uint32_t DelayHopCommand;
	extern uint32_t AirDuckCommand;
	extern uint32_t AutoDuckCommand;
	extern uint32_t NoRegrabCommand;
}
