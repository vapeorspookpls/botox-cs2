#pragma once

#include "../../../valve/vectors/vectors.h"

class CUserCmd;

// engine2!CNetworkGameClient::ClientSidePredict stages (the ones the client calls itself)
enum class PredictionStage : int
{
	CLIENT_COMMAND_TICK = 0,
	DEMO_PREENTITY,
	DEMO_SIMULATION,
	POSTNETUPDATE,
	SERVER_STARVED_AND_ADDED_USERCMD,
	CLIENT_FRAME_SIMULATE,
};

struct PredictedState {
	bool Valid = false;
	int Flags = 0;
	Vector3D Velocity; // C_BaseEntity::m_vecAbsVelocity
	Vector3D Origin; // CGameSceneNode::m_vecAbsOrigin
};

class Prediction {
public:
	// The v1 engine prediction (engine2!ClientSidePredict + CLIENT_COMMAND_TICK), before the game's CreateMove: online the
	// client leaves every command since the last server snapshot unpredicted (at 250 ms ~32 of them) and each trial start
	// below replays them through the game's RunCommand; this runs the engine's own prediction instead (0.46 ms a frame).
	// Call with the newest cmd of the slot (the one the last pass left). Runs once per tick (CreateMove goes over it 2-4
	// times) unless EngineSkipRepeats is off. False: engine2 signature or network client unavailable.
	static bool RunBeforeCreateMove(CUserCmd* pCmd);
	static inline bool EngineSkipRepeats = true;
	static bool RunClientPrediction(PredictionStage stage);

	// call after oCreateMove and after editing pCmd: snapshots Pre, Post = a 1 tick trial of pCmd (state restored after).
	// the engine predicts pCmd itself after CreateMove.
	static void RestoreBeforeMove(CUserCmd* pCmd);
	static bool Run(CUserCmd* pCmd);
	static void RestorePreEntity(const CUserCmd* pCmd);
	static inline PredictedState Pre, Post;
	static inline uint32_t PostCommand = 0; // Post = end of this cmd's tick = start of the next one's
	// pass-1 trial end of cmd (later passes of a cmd find it predicted and run no trial; they do not wipe this)
	static bool TrialEndOf(uint32_t cmd, Vector3D& out) { if (cmd != TrialCommand) return false; out = TrialEnd; return true; }

	// after Run, every CreateMove pass: the server command queue on high ping and the "[prediction] net:" log
	// workMs: this pass's time in our CreateMove before the call
	static void NetTick(CUserCmd* pCmd, double workMs);
	// level shutdown / eject: the queue length the user had
	static void NetRestore();
	// the node's origin -> the exact one the last tick ended at, per axis the node holds the rounded copy of (exact_start.h Snap), as the
	// game's next tick and our trials start. True: an axis changed
	static bool ExactEnd(float origin[3]);
	// How far the server's z + m_flAccumulatedJumpError can be off ours at the start of cmd (never sent, exact_start.h Rests). False: not
	// at all, no split since the last jump
	static bool RestDoubt(uint32_t cmd, float& low, float& high);
	// 1 = the server ran cmd as a substitute (late: no subtick moves / presses), 0 = it ran ours, -1 = not acked yet / too old
	static int RanAsSubstitute(uint32_t cmd);
	// movement: the last cmd with a hop press of ours (bhop / jumpbug) and the cmd that pressed again for it; NetTick logs
	// when the server ran either as a substitute
	static inline uint32_t HopCommand = 0, HopRepressCommand = 0;

	// bullet origin the server computes for this cmd's shot (game shoot position history at the cmd's player time); falls back
	// to the drawn eye. Game thread, after oCreateMove.
	static Vector3D ShootPosition(CUserCmd* pCmd);

	// listen server only (server.dll in this process): the server's own copy of this client entity as raw 32-bit words
	// [origin xyz, velocity xyz, base velocity xyz, m_flAccumulatedJumpError, m_flDuckAmount, m_fFlags]; command = the last
	// cmd it ran, so the words are that cmd's end
	static bool ServerPlayerOf(void* clientPawn, uint32_t& command, uint32_t (&words)[12]);
	// listen server: the server pawn's m_flAccumulatedJumpError = the client's at the end of the cmd before pCmd (the client
	// copy is restored by CPrediction::Update, the server's is not). Call after a SyncPrediction that returned Ok.
	static void SyncJumpError(const CUserCmd* pCmd);
	// listen server: every movement services field (and a few pawn ones) whose bytes differ, server vs this client entity, as
	// text; serverCommand = the last cmd the server ran. -1 = no server.
	static int ServerDiff(void* clientPawn, uint32_t& serverCommand, char* out, size_t size);

	// diag 12-10 (ps on hull props: our trials fall where the real tick holds). WatchTick: ps names a ride cmd (pass-1 search).
	// TickCompareSent (end of every CreateMove pass): on the cmd's first pass its exact cmd is trialed (run command path twice,
	// the game's PlayerRunCommand path once), the game's air move pieces recorded, real ones too until the next cmd's first Run
	// logs `[ps] trial vs real`. TickCompareAirMove: the AirMove hook, before and after the original.
	static void WatchTick(uint32_t cmd, int ride);
	static void TickCompareSent(CUserCmd* pCmd);
	// every CreateMove pass, last: which cpu maker the server's wall casts answer like (cpu_match.h)
	static void CpuTest(CUserCmd* pCmd);
	static void TickCompareAirMove(void* pServices, const uint8_t* pMove, bool after);
	// the game's walk-or-air move (client 0x1808dfa80, once per movement piece). Real predictions only: a piece run again from
	// the rounded snapshot starts from where it did the first time (exact_start.h).
	using WalkOrAirFn = void(__fastcall*)(void* pServices, uint8_t* pMove, bool checked);
	static inline WalkOrAirFn oWalkOrAir = nullptr;
	static void __fastcall hkWalkOrAir(void* pServices, uint8_t* pMove, bool checked);
	// CheckFallingHook: calls seen [real, in a trial]; TrialFalling = the diag trial runs the game's CheckFalling too
	static inline uint32_t FallingCalls[2] = {};
	static inline bool TrialFalling = false;

private:
	static inline bool PostNodeValid = false;
	static inline Vector3D PostNode; // node m_vecOrigin after the engine predicted PostCommand
	static inline uint32_t TrialCommand = 0, CorrectionChecked = 0, Checked = 0;
	static inline Vector3D TrialEnd, TrialVelocity;
	static inline uint32_t Corrections = 0;
	static inline float MaxCorrection = 0.f, MaxVelocityCorrection = 0.f;
	static inline uint32_t ShootCalls = 0, ShootMisses = 0;
	static inline float MaxShootDiff = 0.f; // game shoot position vs the drawn eye
};
