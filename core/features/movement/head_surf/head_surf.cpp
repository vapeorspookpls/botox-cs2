#include "../shared/trick_plan.h"
#include "head_lips.h"
#include "../shared/edge_policy.h"
#include "../shared/air_model.h"
#include "../../prediction/air_probe.h"
#include "head_policy.h"
#include <cstring>
#include "head_audit.h"
#include "../../../config/variables.h"

#include "../air_stuck/air_stuck.h"
#include "../texturebug/edge_surf.h"
#include "../texturebug/knobs.h"
#include "edgesurf_search.h"
#include <cstdint>

namespace head_lifecycle
{
// A later CreateMove pass is another decision for this command, not another
// elapsed movement command. Reevaluate it from the same logical baseline.
template<class State> class CommandState
{
public:
    void begin(std::uint32_t command,State& state)
    {
        if(valid_&&command_==command)state=before_;
        else {before_=state;command_=command;valid_=true;}
    }
    void reset(){valid_=false;before_={};command_=0;}
private:
    State before_{};std::uint32_t command_{};bool valid_{};
};
}

// Log says nothing while an AirStuck acquisition runs the planner; the advanced headsurf
// budget is not used (plain-headsurf values)
#undef MESSAGE_INFO
#define MESSAGE_INFO(...) do { if (!AirStuckCore::rise_acquisition_active()) Utils::Console::LogToConsole(ConsoleColor::Info, "[INFO] ", __FILE__, __LINE__, __VA_ARGS__); } while (0)
using AirStuckCore::rise_acquisition_active;
using AirStuckCore::rise_acquisition_budget;
using AirStuckCore::head_acquisition_phase;
namespace head_wallbug = movement::stuck::head_wallbug;
namespace
{
	double HeadSearchLimit = 1e30, HeadSearchDeadline = 1e30;   // advanced head surf narrows them per search
}

// ---- head surf ----
//
// In the air the surfaces around the hull are probed every command:
// - a slope, a wall seam or something over the head: commands that push against it (every wall with 12 strengths, the way
//   the player goes with the walls mixed in, a ring of 16 directions, the tick in two pieces, the duck let go or pressed)
//   run through the game's own movement on a copy of the player; one that ends higher than the free fall holds there;
// - a wall whose face ends somewhere above the feet (an overhang lip) while falling: the hull is kept next to the face and
//   the approach that catches the lip is searched, up to 520 of them.
// The next command confirms an observed catch for indicator/audio; six in a row retain the sustained-ride chat log.
// The rails (SearchRail, head_lips.h): what holds at a lip is the hull's top passing under the wall's lower edge,
// the same as the risebug's slanted ones, so edge_policy.cpp keeps the player on it. The lip search only finds a lip that is at
// least half a unit under the top of the hull, and a held player sinks past that within three commands.

using namespace TrickCore;

namespace
{
	constexpr double SEARCH_BUDGET_MS = 3.5;
	constexpr double HEAD_LIP_BUDGET_MS = 6.0;
	constexpr int MAX_PLANES = 20;
	constexpr int MAX_LOCK = 6;

	constexpr int RAIL_TRIES = 500;             // as the risebug's edges
	constexpr double RAIL_BUDGET_MS = 4.0;
	constexpr double RAIL_TRIAL_BUDGET_MS = 6.5;
	constexpr double RAIL_RESCUE_MS = 3.0;      // the tick in two pieces
	constexpr double RAIL_ALL_MS = 9.0;        // no further wall after that
	constexpr int RAIL_LOST = 24;               // commands without a catch

	struct HeadPlan : MovePlan
	{
		bool Release = false; // the duck let go
		bool Press = false;   // the duck pressed now, let go in the next command
		bool Coast = false;   // with a cut: no key before it, the plan's key from it on
		bool Drop = false;    // with a cut: the plan's key up to it, none from it on
	};

	// taken back when a later pass goes over the same cmd
	struct RunState
	{
		bool Holding = false;
		bool Recovering = false;
		int Held = 0;                 // held commands
		int Live = 0;                 // commands in a row the player was really held
		bool HitLogged = false;
		bool HaveLast = false;
		uint32_t LastProcessed = 0;
		Vector3D LastOrigin;
		Vector3D LastVelocity;
		bool LastDucked = false;
		float HeadingX = 0.f;
		float HeadingY = 0.f;
		bool HaveHeading = false;
		int LockCount = 0;
		int LiveHeld = 0;             // catches of this run the game was seen to hold
		int LiveMost = 0;             // most of them in a row
        head_policy::Contact Contact; // known lip, copied with command-local state
	};

	struct HeadSurfState
	{
		bool Active = false;
		RunState Run;
		RunState Copy;
		int64_t CopyCommand = -1;
		HeadPlan Move;
		float ViewYaw = 0.f;
		float ViewPitch = 0.f;
		uint64_t FirstButtons[3] = {};  // value / changed / scroll of the cmd's first pass (the trial's)
		float StartForward = 0.f;
		float StartLeft = 0.f;
		uint32_t Command = 0;         // the cmd the plan is in, written again on every later pass
		HeadPlan Written;
		float WrittenCut = 0.f;
		bool WrittenDuckHeld = false;

		// the picture
		Vector3D Feet;
		Vector3D PlaneNormal;
		Vector3D PlanePoint;
		Vector3D Velocity;
		float HalfX = 16.f;
		float HalfY = 16.f;
		bool ShownHit = false;
		ULONGLONG DrawUntil = 0;
	};

	HeadSurfState State;

	// server telemetry: the trial end of the cmd hs wrote vs where the next cmd really starts, and the cmd as the trial
	// ran it vs as it went out (local = same; online hs holds were lost on the next cmd)
	struct PlanCheck
	{
		uint32_t Command = 0;
		bool Ok = false;
		bool Catch = false;
		Vector3D Origin, Velocity;
		Vector3D Start, StartVelocity;  // the trial's start (this cmd's, from the game's command start)
		char Exact[1024] = {};          // the cmd as its trial ran it, every bit
		char Sent[1024] = {};           // as it went out (Movement::NoteSent, last pass)
		Vector3D SentRerun;             // Prediction::TrialEndOf: the game's movement of the cmd as pass 1 left it (Run skips later passes)
		bool SentRerunValid = false;
		int Fragile = -1;
		char Steps[320] = {};
		uint32_t DiffLogged = 0;
	};
	PlanCheck Planned;
	PlanCheck PlanRing[32];  // the last planned cmds: online the server's first fall shows ~10 cmds later
	ULONGLONG PlanLog = 0;
	Vector3D SearchStart, SearchStartVelocity;  // the cmd being searched, for Planned

	// every bit the move reads: view, moves, buttons, steps (hex floats)
	void ExactSignature(CUserCmd* pCommand, char* out, size_t size)
	{
		out[0] = 0;
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		if (!pBase)
			return;
		int used = snprintf(out, size, "view %a %a f %a l %a b %llx/%llx/%llx |", pBase->ViewAngles ? pBase->ViewAngles->Angle.x : NAN, pBase->ViewAngles ? pBase->ViewAngles->Angle.y : NAN,
			pBase->ForwardMove, pBase->SideMove, static_cast<unsigned long long>(pCommand->ButtonState.Value), static_cast<unsigned long long>(pCommand->ButtonState.ValueChanged),
			static_cast<unsigned long long>(pCommand->ButtonState.ValueScroll));
		auto& moves = pBase->SubtickMoves;
		for (int i = 0; moves.pRep && i < StepCount(pCommand) && used > 0 && used + 120 < static_cast<int>(size); ++i)
			if (const CSubtickMoveStep* pStep = moves.pRep->tElements[i])
				used += snprintf(out + used, size - used, " %a:%llx%s/%a/%a/%a/%a", pStep->When, static_cast<unsigned long long>(pStep->Buttons), pStep->Pressed ? "p" : "",
					pStep->AnalogForwardDelta, pStep->AnalogLeftDelta, pStep->AnalogPitchDelta, pStep->AnalogYawDelta);
	}

	void StepSignature(CUserCmd* pCommand, char* out, size_t size)
	{
		out[0] = 0;
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		if (!pBase)
			return;
		// move yaw = view + the first step's turn (silent yaw); the view alone follows the mouse between passes
		auto& moves = pBase->SubtickMoves;
		const CSubtickMoveStep* pFirst = (moves.pRep && StepCount(pCommand) > 0) ? moves.pRep->tElements[0] : nullptr;
		const float view = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : NAN;
		int used = snprintf(out, size, "f%.4f l%.4f move yaw %.3f |", pBase->ForwardMove, pBase->SideMove, view + (pFirst ? pFirst->AnalogYawDelta : 0.f));
		for (int i = 0; moves.pRep && i < StepCount(pCommand) && used > 0 && used + 48 < static_cast<int>(size); ++i)
		{
			const CSubtickMoveStep* pStep = moves.pRep->tElements[i];
			if (!pStep)
				continue;
			used += snprintf(out + used, size - used, " %.5f:%llx%s/%.6f/%.6f/%.4f", pStep->When, static_cast<unsigned long long>(pStep->Buttons), pStep->Pressed ? "p" : "",
				pStep->AnalogForwardDelta, pStep->AnalogLeftDelta, i ? pStep->AnalogYawDelta : 0.f);
		}
	}

	// 12-09 dropped catches the client game code holds too (pass-1 rerun off 0): the listen server's own player against the client's
	// at each cmd boundary. Client = start of Command, server = end of Command.
	struct BoundaryRow
	{
		uint32_t Command = 0;
		uint32_t Words[12] = {};
	};
	BoundaryRow ClientStarts[16], ServerEnds[16];
	struct DiffRow
	{
		uint32_t Command = 0, Server = 0;
		int Count = -1;
		char Text[1800] = {};
	};
	DiffRow Diffs[16]; // every movement field, at the start of Command (after the jump error sync) against the server's end of Server
	uint32_t BoundaryPending = 0, ServerLatest = 0;
	constexpr const char* BOUNDARY_NAMES[12] = { "origin x", "origin y", "origin z", "velocity x", "velocity y", "velocity z", "base velocity x",
		"base velocity y", "base velocity z", "jump error", "duck amount", "flags" };

	void LogBoundary(uint32_t k)
	{
		const BoundaryRow& client = ClientStarts[(k + 1) % 16];
		const BoundaryRow& server = ServerEnds[k % 16];
		const char* tag = k == BoundaryPending ? " (the dropped catch)" : "";
		if (client.Command != k + 1 || server.Command != k)
		{
			MESSAGE_INFO("[headsurf] server check end of cmd %u%s: %s", k, tag, client.Command != k + 1 ? "no client start of the next cmd" : "server never seen at it");
			return;
		}
		char text[900];
		int used = 0;
		text[0] = 0;
		for (int i = 0; i < 12 && used >= 0 && used < 760; ++i)
		{
			if (client.Words[i] == server.Words[i])
				continue;
			float c, s;
			std::memcpy(&c, &client.Words[i], 4);
			std::memcpy(&s, &server.Words[i], 4);
			used += i == 11 ? snprintf(text + used, sizeof(text) - used, " %s client %08x server %08x;", BOUNDARY_NAMES[i], client.Words[i], server.Words[i])
				: snprintf(text + used, sizeof(text) - used, " %s client %.7f (%08x) server %.7f (%08x);", BOUNDARY_NAMES[i], c, client.Words[i], s, server.Words[i]);
		}
		MESSAGE_INFO("[headsurf] server check end of cmd %u%s:%s", k, tag, text[0] ? text : " server == client, every bit");
		const DiffRow& diff = Diffs[(k + 1) % 16];
		if (diff.Command == k + 1 && diff.Server == k && diff.Count >= 0)
			MESSAGE_INFO("[headsurf] server fields end of cmd %u: %d differ:%s", k, diff.Count, diff.Count ? diff.Text : " none");
	}

	// every pass-1 search: the server's row; a pending drop prints once the server ran it (or 4 cmds later)
	void NoteServer(C_CSPlayerPawn* pPawn, uint32_t command)
	{
		BoundaryRow row;
		if (Prediction::ServerPlayerOf(pPawn, row.Command, row.Words))
		{
			ServerEnds[row.Command % 16] = row;
			ServerLatest = row.Command;
		}
		if (BoundaryPending && (ServerLatest >= BoundaryPending || command >= BoundaryPending + 4))
		{
			for (uint32_t k = BoundaryPending - 3; k <= BoundaryPending; ++k)
				LogBoundary(k);
			BoundaryPending = 0;
		}
	}

	int HeadPlanFragile = -1; // the rail catch written: EdgePolicy::Output::FragileMask, -1 unchecked / not a rail catch
	int FragileSeen[4] = {};  // checked rail catches since the last surf over: kept robust, kept fragile, lost robust, lost fragile

	const char* FragileText(int mask, char (&out)[24])
	{
		if (mask < 0)
			return "unchecked";
		if (!mask)
			return "no";
		static constexpr const char* KIND[] = { "o-", "o+", "v-", "v+", "r-", "r+" };
		out[0] = 0;
		for (int k = 0; k < 6; ++k)
			if (mask & (1 << k))
				strcat_s(out, KIND[k]);
		return out;
	}

	void NotePlanned(CUserCmd* pCommand, bool caught)
	{
		Planned.Fragile = HeadPlanFragile;
		HeadPlanFragile = -1;
		Planned.Command = pCommand->CommandNumber;
		Planned.Ok = head_audit::picked_ok;
		Planned.Catch = caught;
		Planned.Origin = Vector3D(head_audit::picked_origin[0], head_audit::picked_origin[1], head_audit::picked_origin[2]);
		Planned.Velocity = Vector3D(head_audit::picked_velocity[0], head_audit::picked_velocity[1], head_audit::picked_velocity[2]);
		Planned.Start = SearchStart;
		Planned.StartVelocity = SearchStartVelocity;
		ExactSignature(pCommand, Planned.Exact, sizeof(Planned.Exact));
		Planned.Sent[0] = 0;
		Planned.SentRerunValid = false;
		StepSignature(pCommand, Planned.Steps, sizeof(Planned.Steps));
	}

	int Ping(CCSPlayerController* pController)
	{
		return pController ? Read<int>(reinterpret_cast<uintptr_t>(pController), Field("CCSPlayerController", "m_iPing"), -1) : -1;
	}

    head_wallbug::Work* wallbug_acquisition_work{};
	bool HeadPlanCatch=false;
	bool ObservedHeadCatch = false; // reporting only; never a movement-policy input
	bool Announced = false;
	ULONGLONG NoPlaneLog = 0;
	double LastLipApproach = 0.0;
	bool LastLipCaught = false;
	ULONGLONG LipLog = 0;
	ULONGLONG SurfLog = 0;
	int SurfCaught = 0;
	int SurfCommands = 0;
	ULONGLONG NothingLog = 0;

	// the run on a rail, for the log
	struct RailRun
	{
		bool Active = false;
		float NormalX = 0.f;         // its wall, when the probes next to the lip come back with the lip's plane instead
		float NormalY = 0.f;
		double Face = 0.0;
		float Lean = 0.f;
		int Commands = 0;
		int Catches = 0;
		int Misses = 0;
		int Rescued = 0;
		const char* Why = "";          // the last command that was not the rail's
		int Left = 0;                  // and how many of those
		int Moved = 0;                // catches moved to another height by a cut
		int MoveAsked = 0;            // catches that ended at a height the next command cannot hold from
		int DeadAhead = 0;            // catches taken though no approach of the next command gave the lip
		int LastAhead = -2;           // the last catch: how many of the next command's approaches gave the lip (-1: it does not pass it)
		int LastAheadTried = 0;
		int LastCatches = 0;
		int LastTries = 0;
		double LastMs = 0.0;
		double GapLow = 1.0, GapHigh = 0.0;
		double InsideLow = 99.0, InsideHigh = 0.0;
		int SinceCatch = 0;
		int MostTries = 0;
		double MostMs = 0.0;
		int Mismatches = 0;
		int Refused = 0;
		int PickRobust = 0, PickFragile = 0;    // rail catches written, checked from starts 1 ulp off
		int TriedRobust = 0, TriedFragile = 0;  // every checked catch of the searches
		int EntryTries = 0, Entered = 0, DeepKept = 0;  // band entry searches, cut catches taken, deep catches kept
		int EntryBands[4]{};
		int Wrapped = 0;              // pushes whose old step yaw delta passed the server's +-180 wrap (12-13)
		float StartZ = 0.f;
		float LastZ = 0.f;
		float LipZ = 0.f;
		ULONGLONG Started = 0;
		bool GlueHas = false;         // surf glue: slowed down once, the place along the wall
		double GluePlace = 0.0;
		int GlueCommands = 0;
		float GlueFrom = 0.f;
	};

	RailRun Surf;
	EdgePolicy::RestPlans GlueRest;
	ULONGLONG GlueLog = 0;
	bool TurnNow = false;            // "change direction": this cmd pushes the ride back the other way
	int64_t TurnCommand = -1;
	float TurnX = 0.f, TurnY = 0.f;  // the held keys in the world
	ULONGLONG TurnLog = 0;
	bool Steered = false;            // the last command was steered to a lip that is still to come
	ULONGLONG ComingOff = 0;
	ULONGLONG RailLog = 0;
	ULONGLONG RailTimeLog = 0;
	ULONGLONG EntryLog = 0;
	ULONGLONG PhaseCutLog = 0;
	ULONGLONG FaceLog = 0;
	ULONGLONG NextGapLog = 0;
	ULONGLONG NextCheckLog = 0;
	// 12-10 diag: what the cmd before (EdgePolicy PlanNext) said this cmd's catch is
	struct NextPredicted
	{
		bool Have = false;
		uint32_t Command = 0;
		EdgePolicy::Outcome Start;  // the cmd before's end
		EdgePolicy::Move Move;
		EdgePolicy::Outcome End;
		double Gap = 0.0;
		int Next = 0;
	} NextPredict;
	ULONGLONG PhaseLog = 0;
	uint32_t ScannedCommand = 0;
	int64_t RootCommand = -1;        // cmd whose plan was made on its first pass (pawn at the tick start)
    struct RailCommandState {RailRun surf;bool steered{};ULONGLONG coming_off{};};
    head_lifecycle::CommandState<RailCommandState> RailCommand;
    int64_t EndLoggedCommand=-1;

    void BeginRailCommand(uint32_t command)
    {
        RailCommandState current{Surf,Steered,ComingOff};
        RailCommand.begin(command,current);
        Surf=current.surf;Steered=current.steered;ComingOff=current.coming_off;
    }

	void EndSurf(const char* reason)
	{
		if (!Surf.Active)
			return;

		Surf.Active = false;
        if(EndLoggedCommand==State.CopyCommand)return;
        EndLoggedCommand=State.CopyCommand;
		MESSAGE_INFO("[headsurf] surf over: %d commands in %.1f s (%d on the lip, %d missed, %d of them by a cut, %d of %d to another height; %d without it: %s), z %.3f -> %.3f (lip %.3f), at most %d tries and %.2f ms, %d mismatches, probe refused %d times: %s",
			Surf.Commands, static_cast<double>(GetTickCount64() - Surf.Started) / 1000.0, Surf.Catches, Surf.Misses, Surf.Rescued, Surf.Moved, Surf.MoveAsked, Surf.Left, Surf.Why, Surf.StartZ, Surf.LastZ, Surf.LipZ, Surf.MostTries, Surf.MostMs,
			Surf.Mismatches, Surf.Refused, reason);
		if (Surf.Catches > 0)
			MESSAGE_INFO("[headsurf] surf held: gap %.5f .. %.5f, top %.4f .. %.4f over the lip, %d catches with no approach of the next command known to hold; the last catch: %d of %d tries caught in %.2f ms, the next command's approaches %d of %d",
				Surf.GapLow, Surf.GapHigh, Surf.InsideLow, Surf.InsideHigh, Surf.DeadAhead, Surf.LastCatches, Surf.LastTries, Surf.LastMs, Surf.LastAhead, Surf.LastAheadTried);
		MESSAGE_INFO("[headsurf] surf fragility: written %d robust / %d fragile (of %d / %d catches tried); the game kept %d robust, %d fragile, lost %d robust, %d fragile",
			Surf.PickRobust, Surf.PickFragile, Surf.TriedRobust, Surf.TriedFragile, FragileSeen[0], FragileSeen[1], FragileSeen[2], FragileSeen[3]);
		std::fill(std::begin(FragileSeen), std::end(FragileSeen), 0);
		if (Surf.EntryTries > 0)
			MESSAGE_INFO("[headsurf] surf entries: %d of %d band entries taken (bands %d / %d / %d / %d), %d deep catches kept", Surf.Entered, Surf.EntryTries,
				Surf.EntryBands[0], Surf.EntryBands[1], Surf.EntryBands[2], Surf.EntryBands[3], Surf.DeepKept);
		if (Surf.Wrapped > 0)
			MESSAGE_INFO("[headsurf] surf yaw: %d of %d cmds pushed past the server's +-180 step yaw wrap (sent inside it now)", Surf.Wrapped, Surf.Commands);
	}

	bool RunEndedSinceStage = false;

	void EndRun(const char* reason)
	{
		RunEndedSinceStage = true;
		RunState& run = State.Run;
		if (run.Held > 0)
			MESSAGE_INFO("[headsurf] run over after %d held commands (the game held %d of them, %d in a row at most): %s", run.Held, run.LiveHeld, run.LiveMost, reason);

		EndSurf(reason);
		run.Holding = false;
		run.Recovering = false;
		run.Held = 0;
		run.LiveHeld = 0;
		run.LiveMost = 0;
		run.HitLogged = false;
		run.HaveHeading = false;
		run.LockCount = 0;
		run.Contact={};
	}

	void Abort(const char* reason)
	{
        if(wallbug_acquisition_work)wallbug_acquisition_work->acquisition_reason=reason;
		EndRun(reason);
		RailCommand.reset();State.CopyCommand=-1;
		State.Run.Live = 0;
		State.Run.HaveLast = false;
	}

	// ---- the cmd ----

	// held: the duck stays down, else it goes down at 0
	void PressDuck(CUserCmd* pCommand, bool held)
	{
		if (!held)
		{
			CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
			bool there = false;
			auto& moves = pBase->SubtickMoves;
			for (int i = 0; moves.pRep && i < StepCount(pCommand) && !there; ++i)
			{
				CSubtickMoveStep* pStep = moves.pRep->tElements[i];
				there = pStep && pStep->Buttons == IN_DUCK && pStep->Pressed && pStep->When == 0.f;
			}

			if (!there)
			{
				if (CSubtickMoveStep* pStep = AcquireSubtickStep(pCommand))
				{
					pStep->SetBits(MOVESTEP_BITS_BUTTON | MOVESTEP_BITS_PRESSED | MOVESTEP_BITS_WHEN | MOVESTEP_BITS_ANALOG_FORWARD_DELTA | MOVESTEP_BITS_ANALOG_LEFT_DELTA);
					pStep->Buttons = IN_DUCK;
					pStep->Pressed = true;
					pStep->When = 0.f;
					SortSubtickSteps(pCommand);
				}
			}
		}

		pCommand->ButtonState.Value |= IN_DUCK;
		if (held)
			pCommand->ButtonState.ValueChanged &= ~static_cast<uint64_t>(IN_DUCK);
		else
			pCommand->ButtonState.ValueChanged |= IN_DUCK;
		pCommand->ButtonState.ValueScroll &= ~static_cast<uint64_t>(IN_DUCK);
	}

	// no duck in the cmd
	void ReleaseDuck(CUserCmd* pCommand, bool wasHeld)
	{
		auto& moves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		for (int i = 0; moves.pRep && i < StepCount(pCommand); ++i)
		{
			CSubtickMoveStep* pStep = moves.pRep->tElements[i];
			if (pStep && (pStep->Buttons & IN_DUCK))
			{
				pStep->SetBits(MOVESTEP_BITS_BUTTON);
				pStep->Buttons &= ~static_cast<uint64_t>(IN_DUCK);
			}
		}

		pCommand->ButtonState.Value &= ~static_cast<uint64_t>(IN_DUCK);
		if (wasHeld)
			pCommand->ButtonState.ValueChanged |= IN_DUCK;
		else
			pCommand->ButtonState.ValueChanged &= ~static_cast<uint64_t>(IN_DUCK);
		pCommand->ButtonState.ValueScroll &= ~static_cast<uint64_t>(IN_DUCK);
	}

	// the first piece without a key (the held one of the cmd must not leak into it), the plan's key at the cut
	void CoastFirstPiece(CUserCmd* pCommand, float startForward, float startLeft, const HeadPlan& plan, float cut)
	{
		auto& moves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		const int count = StepCount(pCommand);
		CSubtickMoveStep* pFirst = moves.pRep && count > 0 ? moves.pRep->tElements[0] : nullptr;
		if (!pFirst || pFirst->Buttons != 0 || pFirst->When > 0.f)
			return;
		for (int i = 1; i < count; ++i)
		{
			CSubtickMoveStep* pStep = moves.pRep->tElements[i];
			if (!pStep || pStep->Buttons != 0 || pStep->When != cut)
				continue;
			pFirst->SetBits(MOVESTEP_BITS_ANALOG_FORWARD_DELTA | MOVESTEP_BITS_ANALOG_LEFT_DELTA);
			pFirst->AnalogForwardDelta = -startForward;
			pFirst->AnalogLeftDelta = -startLeft;
			pStep->SetBits(MOVESTEP_BITS_ANALOG_FORWARD_DELTA | MOVESTEP_BITS_ANALOG_LEFT_DELTA);
			pStep->AnalogForwardDelta = plan.Forward;
			pStep->AnalogLeftDelta = plan.Left;
			return;
		}
	}

	// the plan's key let go at the cut, the cmd ends without one
	void DropSecondPiece(CUserCmd* pCommand, const HeadPlan& plan, float cut)
	{
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		for (int i = 1; pBase->SubtickMoves.pRep && i < StepCount(pCommand); ++i)
		{
			CSubtickMoveStep* pStep = pBase->SubtickMoves.pRep->tElements[i];
			if (!pStep || pStep->Buttons != 0 || pStep->When != cut)
				continue;
			pStep->SetBits(MOVESTEP_BITS_ANALOG_FORWARD_DELTA | MOVESTEP_BITS_ANALOG_LEFT_DELTA);
			pStep->AnalogForwardDelta = -plan.Forward;
			pStep->AnalogLeftDelta = -plan.Left;
			pBase->ForwardMove = 0.f;
			pBase->SideMove = 0.f;
			pCommand->ButtonState.ValueChanged |= pCommand->ButtonState.Value & MOVE_KEYS;
			pCommand->ButtonState.Value &= ~static_cast<uint64_t>(MOVE_KEYS);
			return;
		}
	}

	// A button step of the player's inside the tick (a shot, a reload, keys of a later CreateMove pass) cuts the move into pieces
	// the trial never ran (game BuildSteps: a step at the moment of another cuts nothing): the catch is lost. Moved to 0; the duck
	// is the plan's, walk / jump changes are dropped.
	void SettleSteps(CUserCmd* pCommand)
	{
		auto& moves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
		bool moved = false;
		for (int i = 0; moves.pRep && i < StepCount(pCommand); ++i)
		{
			CSubtickMoveStep* pStep = moves.pRep->tElements[i];
			if (!pStep || !pStep->Buttons || !(pStep->When > 0.f && pStep->When < 1.f))
				continue;

			pStep->SetBits(MOVESTEP_BITS_BUTTON);
			pStep->Buttons &= ~static_cast<uint64_t>(IN_DUCK | IN_JUMP | IN_SPRINT);
			if (pStep->Buttons)
			{
				pStep->SetBits(MOVESTEP_BITS_WHEN);
				pStep->When = 0.f;
				moved = true;
			}
		}
		if (moved)
			SortSubtickSteps(pCommand);
	}

	void Apply(CUserCmd* pCommand, float startForward, float startLeft, float viewYaw, const HeadPlan& plan, float cut, bool duckHeld)
	{
		ApplyMove(pCommand, startForward, startLeft, viewYaw, plan, cut, SILENT);
		if (plan.Coast && cut > 0.f && cut < 1.f)
			CoastFirstPiece(pCommand, startForward, startLeft, plan, cut);
		if (plan.Drop && cut > 0.f && cut < 1.f)
			DropSecondPiece(pCommand, plan, cut);

		if (plan.Press)
			PressDuck(pCommand, false);
		else if (!plan.Release && duckHeld)
			PressDuck(pCommand, true);
		else
			ReleaseDuck(pCommand, plan.Release && duckHeld);

		SettleSteps(pCommand);
		DropEmptySteps(pCommand);
		SyncButtons(pCommand);
	}

	// ---- the search ----

	// what a probe met
	struct Plane
	{
		Vector3D Normal;
		Vector3D Point;   // the hull there
		int Kind = 0;     // 0 wall, 1 slope, 2 over the head
	};

	struct Candidate
	{
		HeadPlan Move;
		float Cut = 0.f;
		int Group = 0;
	};

	struct Best
	{
		bool Ok = false;
		Candidate Choice;
		float Score = -1e9f;
		float Steer = 0.f;
		Vector3D Velocity;
        TrialResult Result; // HS diagnostics: the selected native outcome.
	};

	struct Search
	{
		CUserCmd* Command = nullptr;
		C_CSPlayerPawn* Pawn = nullptr;
		CCSPlayerController* Controller = nullptr;
		uintptr_t Services = 0;
		std::vector<CUserCmd*> Before;
		CommandSave Save;
		LARGE_INTEGER Started{};
		double Budget = SEARCH_BUDGET_MS;
		bool BudgetCut = false;

		Vector3D Origin;
		Vector3D Velocity;
		Vector3D ProbeVelocity;      // after half a tick of gravity
		float Gravity = 800.f;
		bool Ducked = false;
		bool DuckHeld = false;
		float HalfFall = 6.25f;
		float Standable = 0.7f;
		Vector3D Mins, Maxs;

		Plane Planes[MAX_PLANES];
		int PlaneCount = 0;
		int Stuck = 0;               // probes that started in something
		Vector3D Normals[MAX_PLANES];
		int NormalCount = 0;

		Vector3D Walls[2];
		int WallCount = 0;
		const Plane* pPlane = nullptr;

		bool Engaged = false;        // holding or recovering
		float HeadingX = 0.f;
		float HeadingY = 0.f;
		float HeadingSquared = 0.f;  // before it was made a unit one
		float RefYaw = 0.f;

        bool LastChecked=false;
        HeadPlan LastPlan;
        TrialResult LastResult;
        bool ReleaseForTravel=false; // terminal decline: do not fall through to another inward controller
	};

	double ElapsedMs(const Search& search)
	{
		LARGE_INTEGER now, frequency;
		QueryPerformanceCounter(&now);
		QueryPerformanceFrequency(&frequency);
		return static_cast<double>(now.QuadPart - search.Started.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
	}

	bool InBudget(Search& search)
	{
		if (rise_acquisition_budget() && (HeadSearchDeadline>=1e29||AirModel::Clock()<HeadSearchDeadline)&&ElapsedMs(search) < (std::min)(search.Budget,HeadSearchLimit))
			return true;
		search.BudgetCut = true;
		return false;
	}

	void Probe(Search& search, const Vector3D& end)
	{
		if (search.PlaneCount >= MAX_PLANES)
			return;

		CGameTrace trace{};
        const bool traced=TraceHull("head surf probe", search.Origin, end, search.Mins, search.Maxs, trace);
        if(wallbug_acquisition_work){if(!traced)++wallbug_acquisition_work->probe_failures;}
		if (StartSolid(trace))
		{
			++search.Stuck;
			return;
		}

		if (!ValidHit(trace))
			return;

		if (search.NormalCount < MAX_PLANES)
			search.Normals[search.NormalCount++] = trace.Normal;

		const float nz = trace.Normal.z;
		const bool slope = nz > 0.05f && nz < search.Standable;
		const bool over = nz < -0.05f;
		if (!slope && std::fabs(nz) > 0.05f && !over)
			return;
		if (!over && trace.Normal.x * trace.Normal.x + trace.Normal.y * trace.Normal.y < 1e-06f)
			return;

		Plane& plane = search.Planes[search.PlaneCount++];
		plane.Normal = trace.Normal;
		plane.Point = Vector3D((end.x - search.Origin.x) * trace.Fraction + search.Origin.x, (end.y - search.Origin.y) * trace.Fraction + search.Origin.y,
			(end.z - search.Origin.z) * trace.Fraction + search.Origin.z);
		plane.Kind = over ? 2 : slope ? 1 : 0;
	}

	void ProbeAround(Search& search)
	{
		const Vector3D& o = search.Origin;
		const Vector3D& v = search.ProbeVelocity;

		Probe(search, Vector3D(o.x, o.y, o.z - ((std::max)(-v.z * TICK_F, 0.f) + 1.5f)));

		if ((v.z * v.z + v.x * v.x + v.y * v.y) * TICK_F * TICK_F > 0.0001f)
			Probe(search, Vector3D(o.x + v.x * TICK_F, o.y + v.y * TICK_F, o.z + v.z * TICK_F));

		const float up = (std::max)(v.z * TICK_F, 0.f) + (search.Ducked ? 9.f : 0.f) + 1.5f;
		Probe(search, Vector3D(o.x, o.y, o.z + up));

		for (int level = 0; level < 2; ++level)
		{
			for (int i = 0; i < 8; ++i)
			{
				const float angle = static_cast<float>(i) * 45.f * DEG_TO_RAD;
				Probe(search, Vector3D(o.x + cosf(angle) * 0.75f, o.y + sinf(angle) * 0.75f, o.z + (level ? up : 0.f)));
			}
		}
	}

	TrialResult RunTrial(Search& search, const HeadPlan& plan, float cut)
	{
		TrialResult out;
        if(!rise_acquisition_budget())return out;
        if((HeadSearchDeadline<1e29&&AirModel::Clock()>=HeadSearchDeadline)||ElapsedMs(search)>=HeadSearchLimit)return out;
		search.Save.Restore(search.Command);
		Apply(search.Command, State.StartForward, State.StartLeft, State.ViewYaw, plan, cut, search.DuckHeld);

		const uint32_t number = search.Command->CommandNumber;
		AirStuckCore::Run(search.Controller, search.Pawn, search.Command, search.Before, plan.Press ? 2 : 1, [&](int tick) -> bool
			{
				if (tick == 1 && plan.Press)
				{
					// the next command lets go of the duck
					search.Save.Restore(search.Command);
					HeadPlan next = plan;
					next.Release = true;
					next.Press = false;
					Apply(search.Command, 0.f, plan.Left, State.ViewYaw, next, 0.f, true);
					search.Command->CommandNumber = number + 1;
					return false;
				}

				out.Ok = ReadAfter(search.Pawn, search.Services, out);
				return true;
			}, true);

		search.Command->CommandNumber = number;
		search.Save.Restore(search.Command);
		return out;
	}

	// where the run goes from here
	void KeepHeading(const Vector3D& velocity)
	{
		State.Run.LockCount = 0;
		RunState& run = State.Run;
		// turned round: at once, a key let go under 20 u/s left the run guarding its old way (lab: turn kept 18 -> 42 %)
		if (TurnNow && !rise_acquisition_active() && run.HaveHeading && velocity.x * run.HeadingX + velocity.y * run.HeadingY < -2.f)
		{
			run.HeadingX = -run.HeadingX;
			run.HeadingY = -run.HeadingY;
			return;
		}
		const float speed = Length2D(velocity);
		if (!(speed > 20.f))
			return;

		State.Run.HeadingX = velocity.x / speed;
		State.Run.HeadingY = velocity.y / speed;
		State.Run.HaveHeading = true;
	}

    bool SafeProgress(const Search& search,const TrialResult& result,double minimum,const Vector3D* previousNormal=nullptr)
    {
        if(!result.Ok||result.Landed)return false;
        const auto& normal=previousNormal?*previousNormal:(search.pPlane?search.pPlane->Normal:State.PlaneNormal);
        if(!head_policy::safe(search.Velocity.x,search.Velocity.y,result.Velocity.x,result.Velocity.y,normal.x,normal.y,minimum))return false;
        if(!Variables::Misc::HeadSurfReverseBrake&&
           !head_policy::travel(search.Velocity.x,search.Velocity.y,result.Velocity.x,result.Velocity.y,normal.x,normal.y)){
            return false;
        }
        const float speed=Length2D(result.Velocity);
        return search.HeadingSquared<=1e-6f||speed<=1.f||
            (result.Velocity.x*search.HeadingX+result.Velocity.y*search.HeadingY)/speed>=-.25f;
    }

    bool SafeRecovery(const Search& search,const TrialResult& result,const Vector3D* previousNormal=nullptr)
    {
        // With neither a current face nor a known finite lip, a same-speed
        // free-fall result is not proof that an old inward command still helps.
        if(!search.pPlane&&!State.Run.Contact.valid&&result.Ok&&
           result.Velocity.z<search.Velocity.z-2.f*search.HalfFall+1.f)return false;
        return SafeProgress(search,result,.8,previousNormal)&&head_policy::recovery(State.Run.Contact,
            search.Origin,search.Velocity,search.Ducked,result.Origin,result.Velocity,result.Ducked,search.HalfFall*128.);
    }

	// the choice goes into the cmd
	void Write(Search& search, const HeadPlan& plan, float cut)
	{
		State.Move = plan;
		State.Active = true;
		State.Command = search.Command->CommandNumber;
		State.Written = plan;
		State.WrittenCut = cut;
		State.WrittenDuckHeld = search.DuckHeld;
		if (Surf.Active && (plan.Left != 0.f || plan.Forward != 0.f) && std::fabs(WrapYaw(plan.Yaw) - State.ViewYaw) > 180.f)
			++Surf.Wrapped;
		Apply(search.Command, State.StartForward, State.StartLeft, State.ViewYaw, plan, cut, search.DuckHeld);
		NotePlanned(search.Command, HeadPlanCatch);
	}

	void Picture(const Search& search, const Plane& plane, const Vector3D& velocity)
	{
		State.Feet = Vector3D(search.Origin.x, search.Origin.y, search.Origin.z + search.Mins.z);
		State.PlaneNormal = plane.Normal;
		State.PlanePoint = plane.Point;
		State.Velocity = velocity;
		State.HalfX = (std::max)(std::fabs(search.Mins.x), std::fabs(search.Maxs.x));
		State.HalfY = (std::max)(std::fabs(search.Mins.y), std::fabs(search.Maxs.y));
		State.ShownHit = State.Run.Live > 5;
		State.DrawUntil = GetTickCount64() + 350;
	}

    // Fallback is allowed only while the selected endpoint still has the wall
    // it is correcting toward. A nearby root face is not a future contact.
    bool RecoveryFaceContinues(Search& search,const TrialResult& result,const Vector3D* previousNormal=nullptr)
    {
        const Vector3D* wall=nullptr;
        if(previousNormal&&Length2D(*previousNormal)>.001f&&std::fabs(previousNormal->z)<.1f)wall=previousNormal;
        else if(search.pPlane&&search.pPlane->Kind==0)wall=&search.pPlane->Normal;
        if(!wall)return true;
        if(!InBudget(search))return false;
        const auto& n=*wall;
        const float flat=Length2D(n);if(!(flat>.001f))return false;
        const float nx=n.x/flat,ny=n.y/flat;
        const float closing=(std::max)(0.f,-(search.Velocity.x*nx+search.Velocity.y*ny)*TICK_F);
        const Vector3D start(result.Origin.x+nx*.125f,result.Origin.y+ny*.125f,result.Origin.z);
        const Vector3D end(start.x-nx*(4.125f+closing),start.y-ny*(4.125f+closing),start.z);
        CGameTrace trace{};
        auto maxs=search.Maxs;
        if(result.Ducked!=search.Ducked)maxs.z=result.Ducked?54.f:72.f;
        TraceHull("head surf recovery face",start,end,search.Mins,maxs,trace);
        return !StartSolid(trace)&&ValidHit(trace)&&std::fabs(trace.Normal.z)<.1f&&
            trace.Normal.x*nx+trace.Normal.y*ny>.9f;
    }

	// while a run goes on the last heading is kept for up to 6 commands
	bool MovementLock(Search& search, const char* reason)
	{
		RunState& run = State.Run;
		if ((!run.Holding && !run.Recovering) || run.LockCount >= MAX_LOCK)
			return false;
        if(!head_policy::reachable(run.Contact,search.Origin,search.Velocity,search.Ducked,search.HalfFall*128.)){
            return false;}

        if(!search.LastChecked){
            if(!InBudget(search))return false;
            search.LastPlan=State.Move;search.LastPlan.Release|=search.LastPlan.Press;search.LastPlan.Press=false;
            search.LastResult=RunTrial(search,search.LastPlan,0.f);search.LastChecked=true;
        }
        const bool safe=SafeRecovery(search,search.LastResult,&State.PlaneNormal)&&RecoveryFaceContinues(search,search.LastResult,&State.PlaneNormal);
        if(!safe){return false;}
		++run.LockCount;
		MESSAGE_INFO("[headsurf] movement lock: %s - keeping the last heading (%d/%d)", reason, run.LockCount, MAX_LOCK);

        head_audit::selected(search.LastPlan,0.f,search.LastResult,"Validated prior-plan continuation");
		HeadPlan plan = search.LastPlan;
		plan.Press = false;
		State.Active = true;
		State.Command = search.Command->CommandNumber;
		State.Written = plan;
		State.WrittenCut = 0.f;
		State.WrittenDuckHeld = search.DuckHeld;
		Apply(search.Command, State.StartForward, State.StartLeft, State.ViewYaw, plan, 0.f, search.DuckHeld);
		NotePlanned(search.Command, false);
		return true;
	}

	// what the player really did since the last command; true: it kicked up off something
	bool FollowLive(uint32_t processed, const Vector3D& origin, const Vector3D& velocity, bool ducked, float halfFall, float commandYaw, float commandLeft)
	{
		RunState& run = State.Run;
		bool kick = false;
		bool held = false;

		if (run.HaveLast && run.LastProcessed + 1 == processed && run.LastDucked == ducked)
		{
			const float dz = origin.z - run.LastOrigin.z;
			const float freeFall = (run.LastVelocity.z - halfFall) * TICK_F;
			held = run.LastVelocity.z <= 0.f && velocity.z <= 0.f && dz >= -0.1f && dz - freeFall >= 0.06f;
			if (held)
			{
				const uint64_t buttons = HeldButtons();
				const char keys[7] = {
					(buttons & IN_FORWARD) ? 'W' : '-', (buttons & IN_MOVELEFT) ? 'A' : '-', (buttons & IN_BACK) ? 'S' : '-',
					(buttons & IN_MOVERIGHT) ? 'D' : '-', (buttons & IN_JUMP) ? 'J' : '-', (buttons & IN_DUCK) ? 'C' : '-', 0 };
				MESSAGE_INFO("[headsurf] live hold #%d: origin %.4f %.4f %.4f, dz %.4f (free fall %.4f), velocity %.3f %.3f %.3f, keys %s, camera yaw %.2f, command yaw %.2f, left %.3f",
					run.Live + 1, origin.x, origin.y, origin.z, dz, freeFall, velocity.x, velocity.y, velocity.z, keys, Pre.ViewAngles.y, commandYaw, commandLeft);
			}

			kick = halfFall * -1.3f <= velocity.z && run.LastVelocity.z < halfFall * -3.f;
		}

		ObservedHeadCatch = held && run.Holding;
		run.Live = held ? run.Live + 1 : 0;
		run.LiveHeld += ObservedHeadCatch;
		if (run.Holding)
			run.LiveMost = (std::max)(run.LiveMost, run.Live);

		run.HaveLast = true;
		run.LastProcessed = processed;
		run.LastOrigin = origin;
		run.LastVelocity = velocity;
		run.LastDucked = ducked;

		if (run.Live > 5 && run.Holding && !run.HitLogged)
		{
			run.HitLogged = true;
			MESSAGE_INFO("[headsurf] hit: held %d commands in a row at z %.3f, %.0f u/s, vz %.2f", run.Live, origin.z, Length2D(velocity), velocity.z);
			// under glue the indicators name it surfglued
			if (!rise_acquisition_active() && !SurfGlueVars::Held())
			{
				DetectionLine(detect_hs, "headsurfed");
				Movement::PlayTrickSound(Movement::trick_sound_hs);
			}
		}

		return kick;
	}

	// ---- an overhang lip next to a wall ----

	struct Lip
	{
		float NormalX = 0.f;
		float NormalY = 0.f;
		float Support = 16.f;      // how far the hull reaches toward the wall
		float Closing = 0.f;       // this tick's way toward it
		float Height = NAN;        // the lip over the feet
        float WallHeight = NAN;    // a height actually measured to contain this wall
		double Face = NAN;
		double Gap = 0.0;
		double ClosingSpeed = 0.0;
		AirPlanner Planner;
		float StartSpeed = 0.f;
		float SinkLimit = 0.f;     // 1.3 half ticks of gravity
		float FreeVelocityZ = 0.f;
		int Trials = 0;
		int Braked = 0;
		int Caught = 0;

		bool Have = false;
		float Score = -1e9f;
		HeadPlan Move;
		double Approach = 0.0;
		TrialResult Result;
	};

	// is there a wall face at this height (1), none (0), in something (-1)
	int WallAt(const Search& search, const Lip& lip, float height)
	{
		const Vector3D start(search.Origin.x, search.Origin.y, search.Origin.z + height);
		const float reach = lip.Support + 4.f + lip.Closing;
		const Vector3D end(start.x - reach * lip.NormalX, start.y - reach * lip.NormalY, start.z);

		CGameTrace trace{};
		TraceHull("head surf lip", start, end, Vector3D(-0.125f, -0.125f, 0.f), Vector3D(0.125f, 0.125f, 0.125f), trace);
		if (StartSolid(trace))
			return -1;

		if (!ValidHit(trace) || !(trace.Normal.x * lip.NormalX + trace.Normal.y * lip.NormalY > 0.9f))
			return 0;

		return std::fabs(trace.Normal.z) < 0.1f ? 1 : 0;
	}

	// where the wall ends, from the head down
	float FindLip(const Search& search, Lip& lip)
	{
		static constexpr float DOWN[] = { 0.5f, 2.f, 4.f, 6.f, 8.f, 12.f, 24.f, 36.f, 48.f, 54.f, 60.f, 66.f, 71.f };
		const float top = search.Maxs.z;
		float lowestWall = 1e9f;
		float previous = 1e9f;

		for (float down : DOWN)
		{
			const float height = (std::max)(top - down, 1.f);
			if (!(height < previous))
				continue;

			const int wall = WallAt(search, lip, height);
			previous = height;
			if (wall == 1){
				lowestWall = (std::min)(lowestWall, height);lip.WallHeight=lowestWall;
            }
			else if (wall == 0 && lowestWall < 1e9f)
				return (lowestWall + height) * 0.5f;
		}

		// the wall goes on under the feet
		if (lowestWall <= 1.f)
		{
			static constexpr float BELOW[] = { -8.f, -16.f, -32.f, -48.f, -64.f, -96.f };
			for (float height : BELOW)
			{
				const int wall = WallAt(search, lip, height);
				if (wall == 0)
					return height;
				if (wall < 0)
					break;
			}
		}

		return NAN;
	}

	// true: stop searching
	bool TryLip(Search& search, Lip& lip, double approach)
	{
		if (!InBudget(search))
			return true;

		HeadPlan plan;
		MovePlan move;
		if (!lip.Planner.For(approach * 64.0 - lip.ClosingSpeed, move))
			return false;
		static_cast<MovePlan&>(plan) = move;

		const TrialResult result = RunTrial(search, plan, 0.f);
		++lip.Trials;
		if (!result.Ok || result.Landed || !(-lip.SinkLimit <= result.Velocity.z) || !(result.Velocity.z - lip.FreeVelocityZ >= 1.f))
			return false;

        if(!Variables::Misc::HeadSurfReverseBrake&&
           !head_policy::travel(search.Velocity.x,search.Velocity.y,result.Velocity.x,result.Velocity.y,lip.NormalX,lip.NormalY)){
            ++lip.Braked;return false;
        }
		if (!(lip.StartSpeed * 0.8f <= Length2D(result.Velocity)))
		{
			++lip.Braked;
			return false;
		}

		++lip.Caught;

		const float dz = result.Origin.z - search.Origin.z;
		const double gap = (static_cast<double>(lip.NormalY) * static_cast<double>(result.Origin.y) + static_cast<double>(lip.NormalX) * static_cast<double>(result.Origin.x)) - lip.Face;
		const float score = static_cast<float>(head_policy::lip_score(dz, gap));
		if (score > lip.Score)
		{
			lip.Score = score;
			lip.Have = true;
			lip.Move = plan;
			lip.Approach = approach;
			lip.Result = result;
		}

		return score >= 5.f;
	}

    // Test only the selected endpoint. Use the player's full XY footprint:
    // its center may pass an end while its hull still has a useful lip catch.
    // Clamp the measured wall height into the ACTUAL endpoint hull so a face
    // left above a falling player's head cannot authorize inward recovery.
    bool LipFaceContinues(Search& search,const Lip& lip,const TrialResult& result)
    {
        if(!InBudget(search)||!Finite(lip.WallHeight))return false;
        const float top=result.Ducked==search.Ducked?search.Maxs.z:(result.Ducked?54.f:72.f);
        const float floor=result.Origin.z+search.Mins.z;
        if(!Finite(top)||top<=search.Mins.z+.125f)return false;
        const float z=std::clamp(search.Origin.z+lip.WallHeight,floor,result.Origin.z+top-.125f);
        const Vector3D start(result.Origin.x+lip.NormalX*.125f,result.Origin.y+lip.NormalY*.125f,z);
        const float reach=4.125f+lip.Closing;
        const Vector3D end(start.x-reach*lip.NormalX,start.y-reach*lip.NormalY,start.z);
        CGameTrace trace{};
        TraceHull("head surf forward face",start,end,Vector3D(search.Mins.x,search.Mins.y,0.f),Vector3D(search.Maxs.x,search.Maxs.y,.125f),trace);
        return !StartSolid(trace)&&ValidHit(trace)&&std::fabs(trace.Normal.z)<.1f&&
            trace.Normal.x*lip.NormalX+trace.Normal.y*lip.NormalY>.9f;
    }
    // nullptr = the approach holds up; else the gate it failed
    const char* LipApproachFails(Search& search,Lip& lip,const HeadPlan& plan)
    {
        if(!InBudget(search))return "unproductive lip approach declined: allowance";
        const auto result=RunTrial(search,plan,0.f);
        if(!result.Ok)return "unproductive lip approach declined: trial";
        const bool travel=!result.Landed&&
            (Variables::Misc::HeadSurfReverseBrake||head_policy::travel(search.Velocity.x,search.Velocity.y,
                result.Velocity.x,result.Velocity.y,lip.NormalX,lip.NormalY));
        if(!travel)return result.Landed?"unproductive lip approach declined: lands":"unproductive lip approach declined: travel";
        const bool support=LipFaceContinues(search,lip,result);
        if(!support)return "unproductive lip approach declined: face ends";
        if(!head_policy::recovery(State.Run.Contact,search.Origin,search.Velocity,search.Ducked,
            result.Origin,result.Velocity,result.Ducked,search.HalfFall*128.))
            return "unproductive lip approach declined: not closing";
        lip.Result=result;return nullptr;
    }
    // a 7/256 target that costs speed is aimed again at 1/32, then 0.0622 (less push into the face).
    bool ValidateLipApproach(Search& search,Lip& lip,HeadPlan& plan,double& approach)
    {
        const char* why=LipApproachFails(search,lip,plan);
        static constexpr double LOOSER[]={1./32.,.0622};
        for(double target:LOOSER){
            if(!why||(!std::strstr(why,": travel")&&!std::strstr(why,": not closing")&&!std::strstr(why,": lands")))break;
            if(!(lip.Gap>target+.0001))continue;
            MovePlan move;
            if(!lip.Planner.For((lip.Gap-target)*64.-lip.ClosingSpeed,move))continue;
            HeadPlan looser;static_cast<MovePlan&>(looser)=move;
            if(!(why=LipApproachFails(search,lip,looser))){plan=looser;approach=lip.Gap-target;}
        }
        if(!why)return true;
        // An exhausted/invalid approach must not be republished by SurfPlane
        // or a previous-plan fallback on this callback.
        search.ReleaseForTravel=true;EndRun(why);
        return false;
    }
	// true: the command is the lip's
	bool SurfLip(Search& search)
	{
		RunState& run = State.Run;
		if (!(search.ProbeVelocity.z < search.HalfFall * -1.3f) || search.PlaneCount < 1)
			return false;

		const Plane* pWall = nullptr;
		for (int i = 0; i < search.PlaneCount && !pWall; ++i)
		{
			if (search.Planes[i].Kind == 0)
				pWall = &search.Planes[i];
		}

		if (!pWall || !InBudget(search))
			return false;

		Lip lip;
		const float flat = Length2D(pWall->Normal);
		lip.NormalX = flat > 0.f ? pWall->Normal.x / flat : pWall->Normal.x;
		lip.NormalY = flat > 0.f ? pWall->Normal.y / flat : pWall->Normal.y;
		SnapAxis(lip.NormalX, lip.NormalY);

		const float halfX = (std::max)(std::fabs(search.Mins.x), std::fabs(search.Maxs.x));
		const float halfY = (std::max)(std::fabs(search.Mins.y), std::fabs(search.Maxs.y));
		lip.Support = std::fabs(lip.NormalX) * halfX + std::fabs(lip.NormalY) * halfY;
		lip.Closing = (std::max)((lip.NormalX * search.ProbeVelocity.x + lip.NormalY * search.ProbeVelocity.y) * -TICK_F, 0.f);

		lip.Height = FindLip(search, lip);
		if (!Finite(lip.Height))
			return false;

		// the face
		{
			const Vector3D start(lip.NormalX * 0.125f + search.Origin.x, lip.NormalY * 0.125f + search.Origin.y, search.Origin.z);
			const float length = lip.Closing + 4.125f;
			const Vector3D end(start.x - length * lip.NormalX, start.y - length * lip.NormalY, search.Origin.z);
			CGameTrace trace{};
			TraceHull("head surf gap", start, end, search.Mins, search.Maxs, trace);
			if (ValidHit(trace) && trace.Fraction > 0.f && trace.Normal.x * lip.NormalX + trace.Normal.y * lip.NormalY > 0.9f && std::fabs(trace.Normal.z) < 0.2f)
			{
				const double fraction = static_cast<double>(trace.Fraction);
				const double y = (static_cast<double>(end.y) - static_cast<double>(start.y)) * fraction + static_cast<double>(start.y);
				const double x = (static_cast<double>(end.x) - static_cast<double>(start.x)) * fraction + static_cast<double>(start.x);
				lip.Face = static_cast<double>(lip.NormalY) * y + static_cast<double>(lip.NormalX) * x - 0.03125;
			}
		}

		if (!std::isfinite(lip.Face))
			return false;

		lip.Gap = (static_cast<double>(lip.NormalY) * static_cast<double>(search.Origin.y) + static_cast<double>(lip.NormalX) * static_cast<double>(search.Origin.x)) - lip.Face;

		const float top = search.Maxs.z;
		const bool offHead = top + 0.5f < lip.Height || lip.Height < top - 8.f;
		if (!offHead)
			search.Budget = HEAD_LIP_BUDGET_MS;

		AirMove(search.Services, lip.Planner.WishSpeed, lip.Planner.Accel);
		lip.Planner.NormalX = lip.NormalX;
		lip.Planner.NormalY = lip.NormalY;
		lip.Planner.AlongX = -lip.NormalY;
		lip.Planner.AlongY = lip.NormalX;
		lip.Planner.Velocity = search.ProbeVelocity;
		lip.Planner.RefYaw = search.RefYaw;
		lip.Planner.NothingForZero = true;

		// the way the run goes
		const bool haveHeading = search.HeadingSquared > 1e-06f;
		const float wayX = haveHeading ? search.HeadingX : search.Velocity.x;
		const float wayY = haveHeading ? search.HeadingY : search.Velocity.y;
		if (wayY * lip.NormalX - wayX * lip.NormalY < 0.f)
		{
			lip.Planner.AlongX = -lip.Planner.AlongX;
			lip.Planner.AlongY = -lip.Planner.AlongY;
		}

		lip.ClosingSpeed = -(static_cast<double>(lip.NormalY) * static_cast<double>(search.ProbeVelocity.y) + static_cast<double>(lip.NormalX) * static_cast<double>(search.ProbeVelocity.x));
		lip.FreeVelocityZ = search.Velocity.z - (search.HalfFall + search.HalfFall);
		lip.SinkLimit = search.HalfFall * 1.3f;
		lip.StartSpeed = Length2D(search.Velocity);

		if (!search.Engaged)
			LastLipCaught = false;

		if (lip.Height > -0.5f && lip.Gap > -0.02 && lip.Gap < 0.06)
		{
			bool stop = false;
			if (LastLipCaught)
			{
				static constexpr double AGAIN[] = { 1.0, 0.9995, 1.0005, 0.999, 1.001 };
				for (double factor : AGAIN)
				{
					if ((stop = TryLip(search, lip, LastLipApproach * factor)))
						break;
				}
			}

			const double gap = (std::max)(lip.Gap, 0.002);
			if (!stop)
			{
				static constexpr double FACTORS[] = { 1.0, 1.1, 1.25, 1.33, 1.45, 1.5, 2.0, 3.0 };
				for (double factor : FACTORS)
				{
					if ((stop = TryLip(search, lip, gap * factor)))
						break;
				}
			}

			if (!stop && !search.BudgetCut)
			{
				for (int i = 0; i < 512; ++i)
				{
					const double factor = std::fmod(static_cast<double>(i) * 0.6180339887498949 + 0.5, 1.0) * 1.7 + 0.9;
					if (TryLip(search, lip, factor * gap) || search.BudgetCut)
						break;
				}
			}
		}

		// no catch: next to the face, or closer to it
		HeadPlan plan;
		double approach = 0.0;
		if (!lip.Have)
		{
			MovePlan move;
			bool planned = false;
			if (head_policy::approach_keeps(lip.Gap))
				planned = lip.Planner.For(-lip.ClosingSpeed, move);
			else
			{
				const double room = head_policy::approach_room(lip.Gap);
				static constexpr double FACTORS[] = { 1.0, 0.75, 0.5, 0.35, 0.25, 0.12, 0.06, 0.03 };
				for (double factor : FACTORS)
				{
					if (lip.Planner.For(room * factor * 64.0 - lip.ClosingSpeed, move))
					{
						planned = true;
						approach = room * factor;
						break;
					}
				}
			}

			if (!planned)
			{
				move = MovePlan{};
				move.Yaw = WrapYaw(search.RefYaw);
				approach = 0.0;
			}

			static_cast<MovePlan&>(plan) = move;
		}

        if(!lip.Have&&!ValidateLipApproach(search,lip,plan,approach))return false;
		const float speed = Length2D(search.Velocity);
		if (lip.Have)
		{
			if (!run.Holding)
			{
				run.HitLogged = false;
				SurfCaught = 0;
				SurfCommands = 0;
				SurfLog = GetTickCount64();
				MESSAGE_INFO("[headsurf] holding at z %.3f on an overhang lip %.1f above the feet%s (wall normal %.3f %.3f): gap %.5f, approach %.5f (%.3f x gap), %.0f -> %.0f u/s, vz %.1f -> %.1f, dz %+.4f, %d of %d trials caught",
					search.Origin.z, lip.Height, offHead ? "" : ", at the head", lip.NormalX, lip.NormalY, lip.Gap, lip.Approach, lip.Gap > 0.0 ? lip.Approach / lip.Gap : 0.0,
					speed, Length2D(lip.Result.Velocity), search.Velocity.z, lip.Result.Velocity.z, lip.Result.Origin.z - search.Origin.z, lip.Caught, lip.Trials);
			}

			++run.Held;
			run.Holding = true;
			run.Recovering = false;
			KeepHeading(lip.Result.Velocity);
		}
		else
		{
			const ULONGLONG now = GetTickCount64();
			if ((!search.Engaged && !offHead) || now - LipLog > 1000)
			{
				LipLog = now;

				char doing[64];
				if (approach > 0.0)
					snprintf(doing, sizeof(doing), "closing %.5f toward the face", approach);
				else
					snprintf(doing, sizeof(doing), "keeping the gap");

				char braked[64] = "";
				if (lip.Braked)
					snprintf(braked, sizeof(braked), " (%d caught but braked, not sent)", lip.Braked);

				MESSAGE_INFO("[headsurf] lip %.1f %s the feet%s at z %.3f (wall normal %.3f %.3f, %.0f u/s, vz %.1f): gap %.5f, %d trials%s, %s%s",
					std::fabs(lip.Height), lip.Height >= 0.f ? "above" : "below", offHead ? "" : " (head band)", search.Origin.z, lip.NormalX, lip.NormalY, speed,
					search.Velocity.z, lip.Gap, lip.Trials, braked, doing, search.BudgetCut ? ", time budget cut" : "");
			}

			bool keep = false;
			if (search.Engaged)
			{
				if (run.LockCount < MAX_LOCK)
				{
					++run.LockCount;
					keep = true;
				}
				else
				{
					MESSAGE_INFO("[headsurf] lip chain broke at z %.3f: gap %.5f, %.0f u/s, vz %.2f, lip %.1f above the feet, %d trials%s",
						search.Origin.z, lip.Gap, speed, search.Velocity.z, lip.Height, lip.Trials, search.BudgetCut ? ", time budget cut" : "");
					EndRun("the lip no longer catches");
				}
			}

			if (!keep)
			{
				run.Holding = false;
				run.Recovering = false;
			}
		}

		if (run.Holding)
		{
			++SurfCommands;
			if (lip.Have)
				++SurfCaught;

			const ULONGLONG now = GetTickCount64();
			if (now - SurfLog > 999)
			{
				MESSAGE_INFO("[headsurf] surfing: %d of %d commands caught in the last second, lip %.2f above the feet, gap %.5f, %.0f u/s, z %.3f",
					SurfCaught, SurfCommands, lip.Height, lip.Gap, speed, search.Origin.z);
				SurfLog = now;
				SurfCaught = 0;
				SurfCommands = 0;
			}
		}

		LastLipCaught = lip.Have;
		if (lip.Have)
		{
			LastLipApproach = lip.Approach;
			plan = lip.Move;
		}

		plan.Release = false;
		plan.Press = false;
        if(lip.Have)run.Contact={}; // native sampled lip supersedes the old exact rail
        else if(!head_policy::reachable(run.Contact,search.Origin,search.Velocity,search.Ducked,search.HalfFall*128.)){
            EndRun("previous lip no longer reachable");return false;}
		Picture(search, *pWall, lip.Have ? lip.Result.Velocity : search.Velocity);
        HeadPlanCatch=lip.Have;
        head_audit::selected(plan,0.f,lip.Result,lip.Have?"Native lip catch":"Native lip approach / recovery");
		Write(search, plan, 0.f);
		return true;
	}

	// ---- a lip as a rail ----

	// a ducked player's wish and max speed, in the air too (client 0x1808c9cb5)
	constexpr float AIR_DUCK = (1.f * 0.34f + 1.f) - 1.f;

	struct RailSearch
	{
		Search* pSearch = nullptr;
		EdgePolicy::Input Input;
		EdgePolicy::Output Output;
		AirProbe::Call* pCall = nullptr;  // null: whole trials
		HeadPlan Base;
		double Until = 0.0;
		const char* Refused = nullptr;
		int JumpTick = 0;
		bool TimedOut = false;
		bool Crop = false;                // surf glue ducked: the push really is a third
	};

	HeadPlan RailPlan(const Search& search, const EdgePolicy::Move& move)
	{
		HeadPlan plan;
		static_cast<MovePlan&>(plan) = move.Push ? MakePlan(move.X, move.Y, search.RefYaw, 1.f) : MakePlan(0.0, 0.0, search.RefYaw, 0.f);
		if (SILENT && plan.Left != 0.f)
			plan.Yaw = ReachableYaw(State.ViewYaw, plan.Yaw);
		return plan;
	}

	bool EvaluateRail(void* pContext, const EdgePolicy::Move& move, EdgePolicy::Outcome& out)
	{
		RailSearch& rail = *static_cast<RailSearch*>(pContext);
		Search& search = *rail.pSearch;
		if ((HeadSearchDeadline<1e29&&AirModel::Clock()>=HeadSearchDeadline)||ElapsedMs(search) >= (std::min)(rail.Until,HeadSearchLimit)){rail.TimedOut=true;return false;}

		const HeadPlan plan = RailPlan(search, move);
		if (rail.pCall)
		{
			AirProbe::Result result;
			rail.pCall->Run(plan.Yaw, plan.Left, result);
			out.Origin = EdgePolicy::Vec{ result.Origin[0], result.Origin[1], result.Origin[2] };
			out.Velocity = EdgePolicy::Vec{ result.Velocity[0], result.Velocity[1], result.Velocity[2] };
			out.Remainder = result.Remainder;
			return true;
		}

		const TrialResult result = RunTrial(search, plan, 0.f);
		out.Origin = EdgePolicy::Vec{ result.Origin.x, result.Origin.y, result.Origin.z };
		out.Velocity = EdgePolicy::Vec{ result.Velocity.x, result.Velocity.y, result.Velocity.z };
		out.Remainder = result.Remainder;

		// no place to be
		if (!result.Ok || result.Landed || result.JumpTick != rail.JumpTick)
		{
			out.Origin = rail.Input.Origin;
			out.Origin.z -= 1000.f;
			out.Velocity = EdgePolicy::Vec{ 0.f, 0.f, -2000.f };
		}
		return true;
	}

	// the next command's move from where this one ends (the probe's call, all put back after)
	bool EvaluateRailNext(void* pContext, const EdgePolicy::Move& move, const EdgePolicy::Outcome& start, EdgePolicy::Outcome& out)
	{
		RailSearch& rail = *static_cast<RailSearch*>(pContext);
		Search& search = *rail.pSearch;
		if (!rail.pCall || (HeadSearchDeadline<1e29&&AirModel::Clock()>=HeadSearchDeadline) || ElapsedMs(search) >= (std::min)(rail.Until,HeadSearchLimit))
			return false;
		const HeadPlan plan = RailPlan(search, move);
		const float origin[3] = { start.Origin.x, start.Origin.y, start.Origin.z };
		const float velocity[3] = { start.Velocity.x, start.Velocity.y, start.Velocity.z };
		AirProbe::Result result;
		rail.pCall->RunFrom(origin, velocity, static_cast<float>(start.Remainder), plan.Yaw, plan.Left, result);
		out.Origin = EdgePolicy::Vec{ result.Origin[0], result.Origin[1], result.Origin[2] };
		out.Velocity = EdgePolicy::Vec{ result.Velocity[0], result.Velocity[1], result.Velocity[2] };
		out.Remainder = result.Remainder;
		return true;
	}

	EdgePolicy::Met TraceRail(void* pContext, const EdgePolicy::Vec& start, const EdgePolicy::Vec& end, EdgePolicy::Vec& normal, float& fraction)
	{
		RailSearch& rail = *static_cast<RailSearch*>(pContext);
		if ((HeadSearchDeadline<1e29&&AirModel::Clock()>=HeadSearchDeadline)||ElapsedMs(*rail.pSearch) >= (std::min)(rail.Until,HeadSearchLimit))
			return EdgePolicy::Met::Stuck;

		CGameTrace trace{};
		TraceHull("head surf ahead", Vector3D(start.x, start.y, start.z), Vector3D(end.x, end.y, end.z), rail.pSearch->Mins, rail.pSearch->Maxs, trace);
		if (StartSolid(trace))
			return EdgePolicy::Met::Stuck;
		if (!(trace.Fraction < 1.f))
			return EdgePolicy::Met::Nothing;

		normal = EdgePolicy::Vec{ trace.Normal.x, trace.Normal.y, trace.Normal.z };
		fraction = trace.Fraction;
		return EdgePolicy::Met::Plane;
	}

	// in the air move of a trial of the command: the decision
	void RailHandler(AirProbe::Call& call, void* pContext)
	{
		RailSearch& rail = *static_cast<RailSearch*>(pContext);
		Search& search = *rail.pSearch;
		const float* origin = call.Origin();
		const float* velocity = call.Velocity();

		if (std::fabs(call.FrameTime() - TICK_F) > 1e-6f)
		{
			rail.Refused = "(the tick is cut in pieces) ";
			return;
		}

		if (std::fabs(call.Forward()) > std::fabs(call.Side()) * 1e-4f || call.Side() == 0.f || std::fabs(WrapYaw(call.Yaw() - rail.Base.Yaw)) > 0.001f)
		{
			rail.Refused = "(the move is not the plan's) ";
			return;
		}

		const Vector3D off(origin[0] - search.Origin.x, origin[1] - search.Origin.y, origin[2] - search.Origin.z);
		const Vector3D turned(velocity[0] - search.Velocity.x, velocity[1] - search.Velocity.y, velocity[2] - search.Velocity.z);
		if (off.x * off.x + off.y * off.y + off.z * off.z > 0.0025f || turned.x * turned.x + turned.y * turned.y + turned.z * turned.z > 1.f)
		{
			rail.Refused = "(the command starts elsewhere) ";
			return;
		}

		// exactly from there
		EdgePolicy::Input& in = rail.Input;
		in.Origin = EdgePolicy::Vec{ origin[0], origin[1], origin[2] };
		in.Velocity = EdgePolicy::Vec{ velocity[0], velocity[1], velocity[2] };
		in.Gap = in.NormalX * origin[0] + in.NormalY * origin[1] - in.Face;
		in.Remainder = call.Remainder();
		for (EdgePolicy::Rail& entry : in.Rails)
		{
			entry.Inside -= static_cast<double>(off.x) * entry.Out.x + static_cast<double>(off.y) * entry.Out.y + static_cast<double>(off.z) * entry.Out.z;
			entry.Position += static_cast<double>(off.x) * entry.Dir.x + static_cast<double>(off.y) * entry.Dir.y + static_cast<double>(off.z) * entry.Dir.z;
		}

		rail.pCall = &call;
		rail.Output = EdgePolicy::Decide(in, EvaluateRail, &rail);
		rail.pCall = nullptr;

		if (rail.Output.What != EdgePolicy::Kind::None)
		{
			const HeadPlan plan = RailPlan(search, rail.Output.Move);
			call.Choose(plan.Yaw, plan.Left);
		}
	}

	bool SameResult(const TrialResult& a, const TrialResult& b)
	{
		return a.Ok && b.Ok && std::fabs(a.Origin.x - b.Origin.x) < 0.004f && std::fabs(a.Origin.y - b.Origin.y) < 0.004f && std::fabs(a.Origin.z - b.Origin.z) < 0.004f &&
			std::fabs(a.Velocity.x - b.Velocity.x) < 0.2f && std::fabs(a.Velocity.y - b.Velocity.y) < 0.2f && std::fabs(a.Velocity.z - b.Velocity.z) < 0.2f;
	}

	// air_model.cpp Accelerate with a full key
	Vector3D PieceAccel(const AirModel::Rules& air, AirModel::Player& player, float x, float y, float time)
	{
		Vector3D late(0.f, 0.f, 0.f);
		const float add = (std::min)(air.AirWishSpeed, air.MaxSpeed) - (x * player.Velocity.x + y * player.Velocity.y);
		if (add > 0.f)
		{
			const float full = air.MaxSpeed * air.AirAccelerate * player.Friction * time;
			const float half = full * 0.5f;
			float now = add;
			if (half <= add)
			{
				now = half;
				const float rest = full <= add ? half : add - half;
				late = Vector3D(x * rest, y * rest, 0.f);
			}
			player.Velocity.x += x * now;
			player.Velocity.y += y * now;
		}
		return late;
	}

	// Cuts that end a level lip's catch at another height. A catch keeps z, so the height it ends at is the first piece's fall, known
	// before any trace: only cuts whose height the next `phase` commands catch from are run, the approach of the second piece bracketed
	// to the window that can catch. AirModel::FindCuts draws cut and direction blind (lab: 1 search in 10 found a height).
	void HeightCuts(AirModel::Rules& air, AirModel::CutSearch& cuts, double halfFall, double accel, int phase, bool brake, const std::function<bool(const AirModel::Player&)>& accept,
		std::vector<AirModel::Cut>& out)
	{
		constexpr double NUDGE = 0.031;
		constexpr int COARSE = 64;
		constexpr int DRAWS = 24;
		constexpr double SPAN = 1.9;
		const AirModel::Player& start = cuts.Start;
		const double alongX = -cuts.NormalY, alongY = cuts.NormalX;

		// A key pressed against the way along takes speed off (no catch: head_policy::progress). With the way, the air's wish speed cap
		// leaves a push only up to asin(cap / speed) off the wall's normal, and all of the approaches are in there.
		const double travel = alongX * start.Velocity.x + alongY * start.Velocity.y;
		const double way = travel < 0.0 ? -1.0 : 1.0;
		const double low = brake || std::fabs(travel) < 5.0 ? -SPAN : -0.01;
		const double high = std::fabs(travel) > air.AirWishSpeed ? (std::min)(SPAN, std::asin(air.AirWishSpeed / std::fabs(travel)) + 0.02) : SPAN;

		struct Height
		{
			int At;
			double Fall, Rest, Off;
		};
		std::vector<Height> heights;
		for (int at = 2; at < 63; ++at)
		{
			double rest;
			const double fall = head_policy::cut_fall(start.Velocity.z, air.Gravity, at, start.Remainder, &rest);
			const double inside = cuts.Inside - fall;
			int commands = 0;
			if (fall <= 0.0 || inside < 0.004 || !EdgePolicy::LevelPhase(inside, -halfFall, halfFall, accel, commands) || commands > phase)
				continue;
			// the second piece has to pass the lip early enough itself; the command after a cut starts with that piece's gravity only (a
			// shorter fall than the ones after it)
			const double across = head_policy::cut_fall(start.Velocity.z - air.Gravity * at / 4096.0, air.Gravity, 64 - at, rest);
			const double second = across > 0.0 ? inside / across : 9.0;
			const double next = head_policy::next_part(inside, -halfFall * (64 - at) / 64.0, halfFall), steady = head_policy::next_part(inside, -halfFall, halfFall);
			heights.push_back({ at, fall, rest, (commands > 1 ? 4.0 + commands : std::fabs(next - head_policy::PART_BEST) + std::fabs(steady - head_policy::PART_BEST) +
				(head_policy::holds_forward(next) && head_policy::holds_forward(steady) ? 0.0 : 2.0)) + (second <= head_policy::PART_HIGH || brake ? 0.0 : 8.0) });
		}

		std::sort(heights.begin(), heights.end(), [](const Height& a, const Height& b) { return a.Off < b.Off; });
		if (heights.size() > 10)
			heights.resize(10);

		struct Try
		{
			float X, Y;
		};
		std::vector<std::vector<Try>> tries(heights.size());
		for (size_t h = 0; h < heights.size(); ++h)
		{
			const Height& height = heights[h];
			const float first = static_cast<float>(height.At) / 64.f * TICK_F, second = TICK_F - first;
			const double inside = cuts.Inside - height.Fall;

			// the second piece's approach less the longest that still passes the lip. False: the first piece is at the face, or the
			// second does not pass the lip.
			const auto margin = [&](double angle, Try& with, double& over, bool& fits) -> bool
				{
					const double c = std::cos(angle), s = std::sin(angle);
					with.X = static_cast<float>(-c * cuts.NormalX + s * alongX);
					with.Y = static_cast<float>(-c * cuts.NormalY + s * alongY);
					AirModel::Player p = start;
					const Vector3D late = PieceAccel(air, p, with.X, with.Y, first);
					const double gap = cuts.Gap + (p.Velocity.x * cuts.NormalX + p.Velocity.y * cuts.NormalY) * first;
					if (gap < 0.0004 || gap > 0.0312)
						return false;

					p.Velocity.x += late.x;
					p.Velocity.y += late.y;
					p.Velocity.z -= air.Gravity * first;
					p.Friction = p.Velocity.z > 0.f && p.Velocity.z <= 140.f ? 0.25f : 1.f;
					PieceAccel(air, p, with.X, with.Y, second);
					const double across = head_policy::cut_fall(p.Velocity.z, air.Gravity, 64 - height.At, height.Rest);
					if (!(across > inside * 1.006))
						return false;

					const double approach = -(p.Velocity.x * cuts.NormalX + p.Velocity.y * cuts.NormalY) * second;
					const double longest = gap * across / inside;
					over = approach - longest;
					fits = approach > gap * 1.0005 && approach < longest * 0.998 && approach > longest - NUDGE;
					return true;
				};

			double angles[COARSE + 1], overs[COARSE + 1];
			bool valid[COARSE + 1];
			for (int i = 0; i <= COARSE; ++i)
			{
				Try with;
				bool fits = false;
				angles[i] = way * (low + (high - low) * i / COARSE);
				overs[i] = 0.0;
				valid[i] = margin(angles[i], with, overs[i], fits);
				if (valid[i] && fits)
					tries[h].push_back(with);
			}

			const double seed = (cuts.Seed + height.At) * 0.7548776662466927;
			for (int i = 0; i < COARSE; ++i)
			{
				const double a = overs[i] + NUDGE * 0.5, b = overs[i + 1] + NUDGE * 0.5;
				if (!valid[i] || !valid[i + 1] || a * b > 0.0 || a == b)
					continue;

				// the window's middle, and how wide it is in the angle
				const double step = angles[i + 1] - angles[i];
				const double middle = angles[i] + step * (a / (a - b));
				const double width = (std::min)(std::fabs(step / (b - a)) * NUDGE * 0.48, std::fabs(step));
				for (int k = 0; k < DRAWS; ++k)
				{
					Try with;
					double over;
					bool fits = false;
					const double draw = std::fmod(seed + k * 0.6180339887498949, 1.0) * 2.0 - 1.0;
					if (margin(middle + width * draw, with, over, fits) && fits)
						tries[h].push_back(with);
				}
			}
		}

		for (size_t round = 0; out.size() < cuts.Wanted; ++round)
		{
			bool any = false;
			for (size_t h = 0; h < heights.size() && out.size() < cuts.Wanted; ++h)
			{
				if (round >= tries[h].size())
					continue;
				if (AirModel::Clock() >= cuts.UntilMs)
					return;

				any = true;
				++cuts.Tried;
				const Try& with = tries[h][round];
				const float first = static_cast<float>(heights[h].At) / 64.f * TICK_F;
				AirModel::Player end = start;
				AirModel::Tick(air, end, with.X, with.Y, 1.f, first);
				if (end.OnGround)
					continue;
				AirModel::Tick(air, end, with.X, with.Y, 1.f, TICK_F - first);
				if (end.OnGround || !accept(end))
					continue;

				AirModel::Cut found;
				found.X = with.X;
				found.Y = with.Y;
				found.At = static_cast<float>(heights[h].At) / 64.f;
				found.End = end;
				out.push_back(found);
			}

			if (!any)
				break;
		}
	}

	// The edge can be passed in this command and no approach took: the tick in two pieces, every cut is another draw of the bits
	// it hangs on. Whole trials, so only then.
	// `phase`: 0 any height, else one the next crossing can catch from within that many commands.
	bool RescueRail(Search& search, RailSearch& rail, const EdgePolicy::Rail& entry, int phase, HeadPlan& plan, float& cut, TrialResult& result, double least = 0.0003)
	{
		const EdgePolicy::Input& in = rail.Input;
		AirModel::Rules air;
		AirModel::Build(reinterpret_cast<uintptr_t>(search.Pawn), search.Services, air);

		AirModel::CutSearch cuts;
		cuts.Start.Origin = Vector3D(in.Origin.x, in.Origin.y, in.Origin.z);
		cuts.Start.Velocity = Vector3D(in.Velocity.x, in.Velocity.y, in.Velocity.z);
		cuts.Start.Remainder = static_cast<float>(in.Remainder);
		cuts.Start.Friction = in.AccelFull > 0.0 ? static_cast<float>(in.Accel / in.AccelFull) : 1.f;
		cuts.Start.Ducked = search.Maxs.z < 63.f;
		if (rail.Crop)
			air.MaxSpeed *= AIR_DUCK;
		cuts.NormalX = in.NormalX;
		cuts.NormalY = in.NormalY;
		cuts.Gap = in.Gap;
		cuts.OutX = entry.Out.x;
		cuts.OutY = entry.Out.y;
		cuts.OutZ = entry.Out.z;
		cuts.Inside = entry.Inside;
		cuts.Level = std::fabs(entry.Dir.z) < 0.01f;
		cuts.Seed = in.Seed;
		cuts.UntilMs = (std::min)(HeadSearchDeadline,AirModel::Clock() + (std::min)(RAIL_RESCUE_MS,(std::max)(0.,HeadSearchLimit-ElapsedMs(search))));

		const float before = Length2D(search.Velocity);
		std::vector<AirModel::Cut> found;
		const auto accept = [&](const AirModel::Player& end) -> bool
			{
				if (end.Velocity.z < search.HalfFall * -1.3f)
					return false;
                if(!rail.Output.EndpointBraking&&!head_policy::progress(in.AlongX*in.Velocity.x+in.AlongY*in.Velocity.y,in.AlongX*end.Velocity.x+in.AlongY*end.Velocity.y))return false;
				const double gap = in.NormalX * end.Origin.x + in.NormalY * end.Origin.y - in.Face;
				const double inside = entry.Inside + (end.Origin.z - in.Origin.z);
				if (inside < 0.004 || gap < least || gap >= EdgePolicy::WINDOW)
					return false;

				int commands;
				return (EdgePolicy::LevelPhase(inside, end.Velocity.z, search.HalfFall, in.AccelFull, commands) && commands <= phase) || !phase;
			};

		if (cuts.Level)
			HeightCuts(air, cuts, search.HalfFall, in.AccelFull, phase ? phase : 1, rail.Output.EndpointBraking, accept, found);
		if (found.empty())
			AirModel::FindCuts(air, cuts, AirModel::Clock, accept, found);

		// those the next command can go on from first (with a push that keeps the speed), then those that keep the speed
		std::stable_sort(found.begin(), found.end(), [&](const AirModel::Cut& a, const AirModel::Cut& b)
			{
				int commandsA, commandsB;
				const double insideA = entry.Inside + (a.End.Origin.z - in.Origin.z), insideB = entry.Inside + (b.End.Origin.z - in.Origin.z);
				const bool goodA = EdgePolicy::LevelPhase(insideA, a.End.Velocity.z, search.HalfFall, in.AccelFull, commandsA);
				const bool goodB = EdgePolicy::LevelPhase(insideB, b.End.Velocity.z, search.HalfFall, in.AccelFull, commandsB);
				if (goodA != goodB)
					return goodA;
				const bool forwardA = head_policy::holds_forward(head_policy::next_part(insideA, a.End.Velocity.z, search.HalfFall)) && head_policy::holds_forward(head_policy::next_part(insideA, -search.HalfFall, search.HalfFall));
				const bool forwardB = head_policy::holds_forward(head_policy::next_part(insideB, b.End.Velocity.z, search.HalfFall)) && head_policy::holds_forward(head_policy::next_part(insideB, -search.HalfFall, search.HalfFall));
				if (forwardA != forwardB)
					return forwardA;
				const bool inA = in.NormalX * a.End.Origin.x + in.NormalY * a.End.Origin.y - in.Face <= head_policy::HOLD_CEIL;
				const bool inB = in.NormalX * b.End.Origin.x + in.NormalY * b.End.Origin.y - in.Face <= head_policy::HOLD_CEIL;
				if (inA != inB)
					return inA;
				return Length2D(a.End.Velocity) > Length2D(b.End.Velocity);
			});

		for (const AirModel::Cut& candidate : found)
		{
			HeadPlan tryPlan;
			static_cast<MovePlan&>(tryPlan) = MakePlan(candidate.X, candidate.Y, search.RefYaw, 1.f);
			if (SILENT)
				tryPlan.Yaw = ReachableYaw(State.ViewYaw, tryPlan.Yaw);

			const TrialResult tried = RunTrial(search, tryPlan, candidate.At);
			if (!tried.Ok || tried.Landed || tried.JumpTick != rail.JumpTick || tried.Velocity.z < search.HalfFall * -1.3f)
				continue;

            if(!rail.Output.EndpointBraking&&!head_policy::progress(in.AlongX*in.Velocity.x+in.AlongY*in.Velocity.y,in.AlongX*tried.Velocity.x+in.AlongY*tried.Velocity.y))continue;
			const double inside = entry.Inside + (tried.Origin.z - search.Origin.z);
			const double gap = in.NormalX * tried.Origin.x + in.NormalY * tried.Origin.y - in.Face;
			if (inside < 0.004 || gap < least || gap >= EdgePolicy::WINDOW)
				continue;

			plan = tryPlan;
			cut = candidate.At;
			result = tried;
			return true;
		}

		static ULONGLONG lastTold = 0;
		if (!phase && Every(lastTold, 250))
			MESSAGE_INFO("[headsurf] no cut of the tick holds the lip: %.4f inside, gap %.5f, vz %.2f, %d tried, %d caught in the model (%.0f u/s before)", entry.Inside, in.Gap, search.Velocity.z, cuts.Tried,
				static_cast<int>(found.size()), before);
		return false;
	}

	// ---- band entry ----
	// the tick cut (n/64 no key, then a push) so the catch lands 1..6/64 over the lip where holds chain; push windows are 0.001 deg
	constexpr double ENTRY_MS = 2.5;
	constexpr double ENTRY_LATEST = 7.0;       // ms into the search: keeps the slowest cmds where they were
	constexpr int ENTRY_CUTS = 4;
	constexpr int ENTRY_PUSHES = 96;           // per cut
	constexpr int ENTRY_HITS = 3;

	struct EntryHit
	{
		HeadPlan Plan;
		int At = 0;
		int Band = -1;                           // 0: 1..4/64, 1: 5..6/64, 2 / 3: the same one free tick lower
		double Inside = 0.0, Gap = 0.0, Add = 0.0, Score = 1e9;
		TrialResult Result;
	};

	struct EntryCount
	{
		int Cuts = 0, Pushes = 0, Holds = 0, Checks = 0;
		const char* Refused = nullptr;
		double Ms = 0.0;
	};

	int EntryBand(double inside, double next)
	{
		const double e = 1e-6;
		if (inside >= head_policy::BAND_LOW - e && inside <= head_policy::BAND_EDGE + e)
			return inside <= head_policy::BAND_HIGH + e ? 0 : 1;
		const double lower = inside - next;
		if (lower >= head_policy::BAND_LOW - e && lower <= head_policy::BAND_EDGE + e)
			return lower <= head_policy::BAND_HIGH + e ? 2 : 3;
		return -1;
	}

	struct EntryProbe
	{
		Search* pSearch = nullptr;
		const EdgePolicy::Input* pIn = nullptr;
		double Inside = 0.0, StartZ = 0.0, Below = 0.0, Along = 0.0, Gravity = 800.0, Phase = 0.0, Until = 0.0;
		float Piece = 0.f;
		int Pushes = 0, Holds = 0;
		EntryHit Best;
		const char* Refused = nullptr;
	};

	// in the air move of the second piece of a trial of the cut plan
	void EntryHandler(AirProbe::Call& call, void* pContext)
	{
		EntryProbe& p = *static_cast<EntryProbe*>(pContext);
		const EdgePolicy::Input& in = *p.pIn;
		if (std::fabs(call.FrameTime() - p.Piece) > 1e-6f)
		{
			p.Refused = "piece";
			return;
		}
		if (std::fabs(call.Forward()) > std::fabs(call.Side()) * 1e-4f || call.Side() == 0.f)
		{
			p.Refused = "move";
			return;
		}

		const float* o = call.Origin();
		const float* v = call.Velocity();
		const double inside = p.Inside + (static_cast<double>(o[2]) - p.StartZ);
		const double gap0 = in.NormalX * o[0] + in.NormalY * o[1] - in.Face;
		if (!(inside < p.Below) || gap0 < head_policy::GAP_FLOOR || gap0 >= EdgePolicy::WINDOW)
		{
			p.Refused = "cut";
			return;
		}

		// the yaw of a push that adds `add` along it, toward the wall on the way along
		const double closing = -(in.NormalX * v[0] + in.NormalY * v[1]);
		const double travel = in.AlongX * v[0] + in.AlongY * v[1];
		const double reach = std::hypot(closing, travel), toward = std::atan2(travel, closing);
		const double piece = static_cast<double>(p.Piece) / TICK_F;
		const double low = 0.25 / piece, high = (std::min)(12.0 / piece, in.WishSpeed - 1.0);
		const double fall = v[2] - p.Gravity * p.Piece;
		const double centre = (head_policy::BAND_LOW + head_policy::BAND_HIGH) * 0.5;
		int found = 0;
		for (int i = 0; i < ENTRY_PUSHES && found < ENTRY_HITS; ++i)
		{
			if ((i & 7) == 0 && (ElapsedMs(*p.pSearch) >= p.Until || (HeadSearchDeadline < 1e29 && AirModel::Clock() >= HeadSearchDeadline)))
				break;
			const double add = low * std::pow(high / low, std::fmod(p.Phase + i * 0.6180339887498949, 1.0));
			const double c = (in.WishSpeed - add) / reach;
			if (!(c > -1.0 && c < 1.0))
				continue;
			const double angle = toward - std::acos(c);
			const double x = -std::cos(angle) * in.NormalX + std::sin(angle) * in.AlongX, y = -std::cos(angle) * in.NormalY + std::sin(angle) * in.AlongY;
			const double direction = std::atan2(y, x) * 57.29577951308232;
			{
				const int key = i & 1;
				const float left = key ? -1.f : 1.f;
				const float yaw = ReachableYaw(State.ViewYaw, WrapYaw(static_cast<float>(direction + (key ? 90.0 : -90.0))));
				AirProbe::Result r;
				call.Run(yaw, left, r);
				++p.Pushes;

				const double gap = in.NormalX * r.Origin[0] + in.NormalY * r.Origin[1] - in.Face;
				if (r.Origin[2] != o[2] || !(r.Velocity[2] > fall + 0.5) || gap < head_policy::GAP_FLOOR || gap >= EdgePolicy::WINDOW ||
					!head_policy::progress(p.Along, in.AlongX * r.Velocity[0] + in.AlongY * r.Velocity[1]))
					continue;
				const double next = head_policy::cut_fall(r.Velocity[2], p.Gravity, 64, r.Remainder);
				const int band = EntryBand(inside, next);
				if (band < 0)
					continue;

				++p.Holds;
				++found;
				const double score = band * 10.0 + std::fabs((band < 2 ? inside : inside - next) - centre) * 64.0 +
					(gap < 0.015 ? (0.015 - gap) * 200.0 : gap > head_policy::HOLD_CEIL ? (gap - head_policy::HOLD_CEIL) * 200.0 : 0.0);
				if (score < p.Best.Score)
				{
					p.Best.Plan = HeadPlan{};
					p.Best.Plan.Yaw = yaw;
					p.Best.Plan.Left = left;
					p.Best.Plan.Coast = true;
					p.Best.Band = band;
					p.Best.Inside = inside;
					p.Best.Gap = gap;
					p.Best.Add = add;
					p.Best.Score = score;
				}
			}
		}

		if (p.Best.Band >= 0)
			call.Choose(p.Best.Plan.Yaw, p.Best.Plan.Left);
	}

	// From the command's start (the rail's input): the best cut catch that lands in the band, checked by a trial of the plan as written.
	bool EntrySearch(Search& search, const RailSearch& rail, const EdgePolicy::Rail& entry, EntryHit& out, EntryCount& count)
	{
		const double began = ElapsedMs(search);
		const EdgePolicy::Input& in = rail.Input;
		if (!AirProbe::Ready() || rise_acquisition_active() || std::fabs(entry.Dir.z) >= 0.01f)
			return false;

		const double until = (std::min)((std::min)(began + ENTRY_MS, ENTRY_LATEST), HeadSearchLimit);
		if (began >= until - 0.5)
			return false;
		const double g = search.Gravity;
		const double along = in.AlongX * in.Velocity.x + in.AlongY * in.Velocity.y;
		const double inside = entry.Inside;

		struct Height
		{
			int At, Band;
			double Off;
		};
		std::vector<Height> heights;
		const double centre = (head_policy::BAND_LOW + head_policy::BAND_HIGH) * 0.5;
		for (int at = 1; at < 64; ++at)
		{
			double rest;
			const double cutInside = inside - head_policy::cut_fall(in.Velocity.z, g, at, in.Remainder, &rest);
			if (cutInside < head_policy::BAND_LOW - 1e-6)
				break;
			// the second piece has to fall more than that height, else nothing gives the edge
			const double across = head_policy::cut_fall(in.Velocity.z - g * at / 4096.0, g, 64 - at, rest);
			const double next = head_policy::cut_fall(-g * (64 - at) / 8192.0, g, 64, 0.0);
			const int band = EntryBand(cutInside, next);
			if (band < 0 || !(across > cutInside * 1.006))
				continue;
			heights.push_back({ at, band, std::fabs((band < 2 ? cutInside : cutInside - next) - centre) });
		}
		std::stable_sort(heights.begin(), heights.end(), [](const Height& a, const Height& b) { return a.Band != b.Band ? a.Band < b.Band : a.Off < b.Off; });

		for (const Height& height : heights)
		{
			if (count.Cuts >= ENTRY_CUTS || ElapsedMs(search) >= until || (HeadSearchDeadline < 1e29 && AirModel::Clock() >= HeadSearchDeadline))
				break;
			++count.Cuts;

			const float cut = static_cast<float>(height.At) / 64.f;
			EntryProbe probe;
			probe.pSearch = &search;
			probe.pIn = &in;
			probe.Inside = inside;
			probe.StartZ = in.Origin.z;
			probe.Below = inside;
			probe.Along = along;
			probe.Gravity = g;
			probe.Phase = (in.Seed + height.At) * 0.7548776662466927;
			probe.Until = until;
			probe.Piece = static_cast<float>(64 - height.At) / 64.f * TICK_F;

			// any push of the band for the trial to start the second piece with: the handler turns it
			HeadPlan seed;
			static_cast<MovePlan&>(seed) = MakePlan(-in.NormalX * 0.995 + in.AlongX * 0.0998, -in.NormalY * 0.995 + in.AlongY * 0.0998, search.RefYaw, 1.f);
			seed.Yaw = ReachableYaw(State.ViewYaw, seed.Yaw);
			seed.Coast = true;

			AirProbe::Arm(EntryHandler, &probe, 1);
			RunTrial(search, seed, cut);
			const bool called = AirProbe::Disarm();
			count.Pushes += probe.Pushes;
			count.Holds += probe.Holds;
			if (!called)
				count.Refused = "no second piece";
			else if (probe.Refused)
				count.Refused = probe.Refused;
			if (!called || probe.Best.Band < 0)
				continue;

			// the plan as it goes out
			const TrialResult check = RunTrial(search, probe.Best.Plan, cut);
			++count.Checks;
			const double gap = in.NormalX * check.Origin.x + in.NormalY * check.Origin.y - in.Face;
			if (!check.Ok || check.Landed || check.JumpTick != rail.JumpTick || std::fabs(inside + (check.Origin.z - in.Origin.z) - probe.Best.Inside) > 1e-4 ||
				gap < head_policy::GAP_FLOOR || gap >= EdgePolicy::WINDOW || !head_policy::progress(along, in.AlongX * check.Velocity.x + in.AlongY * check.Velocity.y))
			{
				count.Refused = "written plan differs";
				continue;
			}

			out = probe.Best;
			out.At = height.At;
			out.Gap = gap;
			out.Result = check;
			count.Ms = ElapsedMs(search) - began;
			return true;
		}
		count.Ms = ElapsedMs(search) - began;
		return false;
	}

	// ---- phase cut ----
	// A catch leaves the top where it was, and the falls after it are fixed: from some heights the next crossing starts at the lip or
	// in the part of the fall that never holds (live 12-15: 162, 388, 449 /64 over it). Caught in the first piece of the tick and let
	// go for the rest, the fall starts earlier and every later crossing moves: the cut with the best odds of all of them.
	constexpr double PHASE_MS = 2.5;
	constexpr double PHASE_LATEST = 8.0;       // ms into the search
	constexpr int PHASE_CUTS = 5;
	constexpr int PHASE_TRIES = 96;            // per cut
	constexpr int PHASE_HITS = 4;
	constexpr double PHASE_GOOD = 0.95;         // a catch with better odds stays
	constexpr double PHASE_GAIN = 0.05;

	struct PhaseProbe
	{
		Search* pSearch = nullptr;
		EdgePolicy::Input Piece;
		double Part = 1.0, Reach = 0.0, Along = 0.0, Until = 0.0;
		int Tries = 0, Hits = 0;
		double Score = 1e9;
		HeadPlan Plan;
	};

	// in the air move of the first piece
	void PhaseHandler(AirProbe::Call& call, void* pContext)
	{
		PhaseProbe& p = *static_cast<PhaseProbe*>(pContext);
		EdgePolicy::Input& in = p.Piece;
		if (std::fabs(call.FrameTime() - p.Part * TICK_F) > 1e-6f || std::fabs(call.Forward()) > std::fabs(call.Side()) * 1e-4f || call.Side() == 0.f)
			return;

		const float* o = call.Origin();
		const float* v = call.Velocity();
		for (int i = 0; i < PHASE_TRIES && p.Hits < PHASE_HITS; ++i)
		{
			if ((i & 7) == 0 && (ElapsedMs(*p.pSearch) >= p.Until || (HeadSearchDeadline < 1e29 && AirModel::Clock() >= HeadSearchDeadline)))
				break;
			EdgePolicy::Move move;
			if (!EdgePolicy::PieceApproach(in, p.Part, p.Reach, i, move))
				continue;
			const HeadPlan plan = RailPlan(*p.pSearch, move);
			AirProbe::Result r;
			call.Run(plan.Yaw, plan.Left, r);
			++p.Tries;

			const double gap = in.NormalX * r.Origin[0] + in.NormalY * r.Origin[1] - in.Face;
			if (std::fabs(r.Origin[2] - o[2]) > 0.03f || !(r.Velocity[2] > v[2] - p.pSearch->Gravity * p.Part * TICK_F + 0.5f) || gap < 0.0003 || gap >= EdgePolicy::WINDOW ||
				!head_policy::progress(p.Along, in.AlongX * r.Velocity[0] + in.AlongY * r.Velocity[1]))
				continue;
			// where the rest of the tick takes it
			const double end = gap + (in.NormalX * r.Velocity[0] + in.NormalY * r.Velocity[1]) * (1.0 - p.Part) * TICK_F;
			if (end < head_policy::GAP_FLOOR || end >= EdgePolicy::WINDOW)
				continue;
			++p.Hits;
			const double score = std::fabs(end - 0.022) + (end > head_policy::HOLD_CEIL ? 0.01 : 0.0);
			if (score < p.Score)
			{
				p.Score = score;
				p.Plan = plan;
				p.Plan.Drop = true;
			}
		}
		if (p.Hits)
			call.Choose(p.Plan.Yaw, p.Plan.Left);
	}

	// `odds`: of the catch there is, then of the one found
	bool PhaseSearch(Search& search, const RailSearch& rail, const EdgePolicy::Rail& entry, double& odds, HeadPlan& plan, float& cut, TrialResult& result)
	{
		const EdgePolicy::Input& in = rail.Input;
		if (!AirProbe::Ready() || rise_acquisition_active())
			return false;
		const double g = search.Gravity;
		const double until = (std::min)((std::min)(ElapsedMs(search) + PHASE_MS, PHASE_LATEST), HeadSearchLimit);

		struct Choice
		{
			int At;
			double Reach, Odds;
		};
		std::vector<Choice> choices;
		for (int at = 63; at > 7; --at)
		{
			double rest;
			const double fall = head_policy::cut_fall(in.Velocity.z, g, at, in.Remainder, &rest);
			if (!(fall > entry.Inside * 1.02))
				break;
			const double vz = -g * at / 8192.0;
			const double after = entry.Inside - head_policy::cut_fall(vz, g, 64 - at, rest, &rest);
			const double chance = head_policy::chain_odds(after, vz - g * (64 - at) / 4096.0, g, rest) * (entry.Inside > fall * 0.95 ? 0.8 : 1.0);
			if (chance > odds + PHASE_GAIN)
				choices.push_back({ at, fall / entry.Inside, chance });
		}
		std::stable_sort(choices.begin(), choices.end(), [](const Choice& a, const Choice& b) { return a.Odds > b.Odds; });

		for (size_t i = 0; i < choices.size() && i < PHASE_CUTS && ElapsedMs(search) < until; ++i)
		{
			const Choice& choice = choices[i];
			PhaseProbe probe;
			probe.pSearch = &search;
			probe.Piece = in;
			probe.Piece.Rails.clear();
			probe.Part = choice.At / 64.0;
			probe.Piece.Accel = in.Accel * probe.Part;
			probe.Reach = choice.Reach;
			probe.Along = in.AlongX * in.Velocity.x + in.AlongY * in.Velocity.y;
			probe.Until = until;

			HeadPlan seed = rail.Base;
			seed.Drop = true;
			const float at = static_cast<float>(choice.At) / 64.f;
			AirProbe::Arm(PhaseHandler, &probe);
			RunTrial(search, seed, at);
			if (!AirProbe::Disarm() || !probe.Hits)
				continue;

			// the plan as it goes out
			const TrialResult check = RunTrial(search, probe.Plan, at);
			const double gap = in.NormalX * check.Origin.x + in.NormalY * check.Origin.y - in.Face;
			if (!check.Ok || check.Landed || check.JumpTick != rail.JumpTick || check.Velocity.z < -4.f * search.HalfFall || gap < head_policy::GAP_FLOOR || gap >= EdgePolicy::WINDOW ||
				!head_policy::progress(probe.Along, in.AlongX * check.Velocity.x + in.AlongY * check.Velocity.y))
				continue;
			const double real = head_policy::chain_odds(entry.Inside + (check.Origin.z - in.Origin.z), check.Velocity.z, g, check.Remainder);
			if (!(real > odds + PHASE_GAIN))
				continue;

			odds = real;
			plan = probe.Plan;
			cut = at;
			result = check;
			return true;
		}
		return false;
	}

	// ---- surf glue: onto the speed flip ----
	// A push takes the same off the speed every command, so a hull that missed the flip speed misses it for good. The first n/64 of the
	// command pushed the other way (a bit off the wall too: a piece that touches it without a catch throws the hull out of the 1/32)
	// makes up for it.
	constexpr int FLIP_TRIES = 50;
	constexpr int FLIP_CUTS = 1;
	constexpr double FLIP_MISS = 1.0;           // u/s off the flip speed that are left alone
	constexpr int FLIP_FIRST = 12;
	constexpr double FLIP_ROOM = 2.4 / 64.0;

	struct FlipProbe
	{
		Search* pSearch = nullptr;
		const EdgePolicy::Input* pIn = nullptr;
		EdgePolicy::Input Piece;
		double Part = 1.0, Inside = 0.0;
		HeadPlan First;
		AirProbe::Call* pCall = nullptr;
		bool Found = false;
		EdgePolicy::Move Move;
	};

	// the first piece's key, turned at the cut
	HeadPlan FlipPlan(const FlipProbe& p, const EdgePolicy::Move& move)
	{
		HeadPlan plan = RailPlan(*p.pSearch, move);
		const float yaw = plan.Left == p.First.Left ? plan.Yaw : plan.Yaw + 180.f;
		plan = p.First;
		plan.CutTurn = WrapYaw(yaw - plan.Yaw);
		return plan;
	}

	bool EvaluateFlip(void* pContext, const EdgePolicy::Move& move, EdgePolicy::Outcome& out)
	{
		FlipProbe& p = *static_cast<FlipProbe*>(pContext);
		const HeadPlan plan = FlipPlan(p, move);
		AirProbe::Result r;
		p.pCall->Run(plan.Yaw + plan.CutTurn, plan.Left, r);
		out.Origin = EdgePolicy::Vec{ r.Origin[0], r.Origin[1], r.Origin[2] };
		out.Velocity = EdgePolicy::Vec{ r.Velocity[0], r.Velocity[1], r.Velocity[2] };
		out.Remainder = r.Remainder;
		return true;
	}

	void FlipHandler(AirProbe::Call& call, void* pContext)
	{
		FlipProbe& p = *static_cast<FlipProbe*>(pContext);
		if (std::fabs(call.FrameTime() - p.Part * TICK_F) > 1e-6f || std::fabs(call.Forward()) > std::fabs(call.Side()) * 1e-4f || call.Side() == 0.f)
			return;
		const float* o = call.Origin();
		const float* v = call.Velocity();
		EdgePolicy::Input& in = p.Piece;
		const double inside = p.Inside + (static_cast<double>(o[2]) - in.Origin.z);
		in.Origin = EdgePolicy::Vec{ o[0], o[1], o[2] };
		in.Velocity = EdgePolicy::Vec{ v[0], v[1], v[2] };
		in.Gap = in.NormalX * o[0] + in.NormalY * o[1] - in.Face;
		in.Remainder = call.Remainder();
		p.pCall = &call;
		EdgePolicy::Outcome end;
		p.Found = inside > 0.012 && EdgePolicy::FlipPiece(*p.pIn, in, p.Part, inside, FLIP_TRIES, EvaluateFlip, &p, p.Move, end);
		p.pCall = nullptr;
		if (p.Found)
		{
			const HeadPlan plan = FlipPlan(p, p.Move);
			call.Choose(plan.Yaw + plan.CutTurn, plan.Left);
		}
	}

	bool FlipSearch(Search& search, const RailSearch& rail, const EdgePolicy::Rail& entry, double miss, HeadPlan& plan, float& cut, TrialResult& result)
	{
		const EdgePolicy::Input& in = rail.Input;
		const int wanted = (std::min)(FLIP_FIRST, static_cast<int>(std::lround(EdgePolicy::FlipFirst(in))));
		if (wanted < 1 || miss < FLIP_MISS || !AirProbe::Ready() || rise_acquisition_active() || !InBudget(search))
			return false;

		// as much off the wall as the hull goes toward it
		const double off = (std::max)(-(in.NormalX * in.Velocity.x + in.NormalY * in.Velocity.y) + 0.1, 0.0);
		const double along = in.AlongX * in.Velocity.x + in.AlongY * in.Velocity.y;
		int most = FLIP_FIRST + 2;
		const int least = static_cast<int>(std::ceil(64.0 * off / in.AccelFull)) + 1;
		// The first piece should not fall a step of z. Where the rounding is about to, any does: one step then, if the top stays well over the
		// lip, and the rounding is far from the next
		const auto falls = [&](int at) { return head_policy::cut_fall(in.Velocity.z, search.Gravity, at, in.Remainder); };
		while (most > 0 && falls(most) > 0.001)
			--most;
		double drop = 0.001;
		if (most < (std::min)(least, 2) && entry.Inside > FLIP_ROOM)
		{
			drop = 0.016;
			for (most = FLIP_FIRST + 2; most > 0 && falls(most) > drop;)
				--most;
		}
		int cuts = 0;
		for (int at = (std::min)((std::max)(wanted, least), most); at > 0 && cuts < FLIP_CUTS; --at)
		{
			EdgePolicy::Input first = in;
			first.Rails.clear();
			first.Accel = in.AccelFull * at / 64.0;
			EdgePolicy::Move away;
			if (!EdgePolicy::PushFor(first, along > 0.0 ? 1.0 : -1.0, -off, away))
				break;
			++cuts;
			FlipProbe probe;
			probe.pSearch = &search;
			probe.pIn = &in;
			probe.Piece = in;
			probe.Piece.Rails.clear();
			probe.Part = (64 - at) / 64.0;
			probe.Piece.Accel = in.AccelFull * probe.Part;
			probe.Piece.HalfFall = in.HalfFall * probe.Part;
			probe.Inside = entry.Inside;

			probe.First = RailPlan(search, away);
			HeadPlan seed = probe.First;
			seed.CutTurn = 90.f;
			const float cutAt = static_cast<float>(at) / 64.f;
			AirProbe::Arm(FlipHandler, &probe, 1);
			RunTrial(search, seed, cutAt);
			if (!AirProbe::Disarm() || !probe.Found)
				continue;

			const HeadPlan written = FlipPlan(probe, probe.Move);
			const TrialResult check = RunTrial(search, written, cutAt);
			const double gap = in.NormalX * check.Origin.x + in.NormalY * check.Origin.y - in.Face;
			if (!check.Ok || check.Landed || check.JumpTick != rail.JumpTick || in.Origin.z - check.Origin.z > drop || check.Origin.z > in.Origin.z || check.Velocity.z < -2.f * search.HalfFall || gap < head_policy::GAP_FLOOR || gap >= EdgePolicy::WINDOW)
				continue;
			// only for a better one than the whole push has
			const EdgePolicy::Outcome end{ { check.Origin.x, check.Origin.y, check.Origin.z }, { check.Velocity.x, check.Velocity.y, check.Velocity.z }, 0.0 };
			if (EdgePolicy::FlipMiss(in, end) > miss - 0.5)
				continue;
			plan = written;
			cut = cutAt;
			result = check;
			return true;
		}
		return false;
	}

	// why a command of a run was not the rail's
	bool NoRail(const char* why)
	{
		if (Surf.Active)
		{
			Surf.Why = why;
			++Surf.Left;
		}
		return false;
	}

	// one wall the command is tried at
	struct RailTry
	{
		RailSearch Rail;
		HeadLips::Side Side;
		double Gap = 0.0;
		std::vector<float> Heights;
		TrialResult Result;
		HeadPlan Plan;
		float Cut = 0.f;
		bool Caught = false;
		bool Probed = false;
		bool Mismatch = false;
		double Ms = 0.0;

		const EdgePolicy::Rail* Edge() const
		{
			const int rail = Rail.Output.Rail;
			return rail >= 0 && rail < static_cast<int>(Rail.Input.Rails.size()) ? &Rail.Input.Rails[rail] : nullptr;
		}

		float LipZ() const { return Edge() ? Heights[Edge()->Id] : 0.f; }
	};

	// where the hull touches the wall, as SurfLip measures it (NAN: no face there)
	double MeasureRailFace(Search& search, float nx, float ny)
	{
		const float closing = (std::max)((nx * search.ProbeVelocity.x + ny * search.ProbeVelocity.y) * -TICK_F, 0.f);
		const float length = closing + 4.125f;
		const Vector3D start(nx * 0.125f + search.Origin.x, ny * 0.125f + search.Origin.y, search.Origin.z);
		const Vector3D end(start.x - length * nx, start.y - length * ny, search.Origin.z);
		CGameTrace trace{};
		TraceHull("head surf rail", start, end, search.Mins, search.Maxs, trace);
		if (!ValidHit(trace) || !(trace.Fraction > 0.f) || !(trace.Normal.x * nx + trace.Normal.y * ny > 0.999f) || !(std::fabs(trace.Normal.z) < 0.01f))
			return NAN;

		HeadLips::See(trace, start, end, search.Origin);

		const double fraction = static_cast<double>(trace.Fraction);
		const double y = (static_cast<double>(end.y) - static_cast<double>(start.y)) * fraction + static_cast<double>(start.y);
		const double x = (static_cast<double>(end.x) - static_cast<double>(start.x)) * fraction + static_cast<double>(start.x);
		return static_cast<double>(ny) * y + static_cast<double>(nx) * x - 0.03125;
	}

	// a move key held within 60 deg of straight back along the ride
	bool TurnWanted(const MovementInternal::PreState& pre)
	{
		const RunState& run = State.Run;
		const float x = run.HaveHeading ? run.HeadingX : pre.Velocity.x, y = run.HaveHeading ? run.HeadingY : pre.Velocity.y;
		const float size = std::hypot(x, y), keys = std::hypot(pre.BaseForward, pre.BaseLeft);
		if (!Variables::Misc::HeadSurfTurn || SurfGlueVars::Held() || !Surf.Active || size < 0.5f || keys < 0.1f)
			return false;
		const float c = std::cos(pre.ViewAngles.y * DEG_TO_RAD), s = std::sin(pre.ViewAngles.y * DEG_TO_RAD);
		TurnX = c * pre.BaseForward - s * pre.BaseLeft;
		TurnY = s * pre.BaseForward + c * pre.BaseLeft;
		return TurnX * x + TurnY * y < -0.5f * size * keys;
	}

	// what the command can do at a wall. False: nothing (why).
	bool TryRail(Search& search, const HeadLips::Side& side, RailTry& out, const char*& why)
	{
		const float nx = side.NormalX, ny = side.NormalY;
		out.Side = side;
		out.Gap = (static_cast<double>(ny) * static_cast<double>(search.Origin.y) + static_cast<double>(nx) * static_cast<double>(search.Origin.x)) - side.Face;
		// A hair into the face is float error, the hull is at it: from there the next command goes on (runs of 455 and 800 commands ended
		// "in the face").
		// A face leaning back (de_nuke A playerclip): the hull's top passes the edge's line by its lean times the top over the edge
		// (a 26-hold chain there ended "in the face" at -0.0067).
		if (out.Gap < 0.0004 && out.Gap > -0.004 - 0.25 * static_cast<double>(side.Lean))
		{
			out.Side.Face -= 0.0004 - out.Gap;
			out.Gap = 0.0004;
		}

		if (out.Gap > EdgePolicy::REACH + 4.0 || out.Gap < 0.0003)
		{
			if (out.Gap < 0.0003 && Surf.Active && Every(FaceLog, 250))
				MESSAGE_INFO("[headsurf] in the face: gap %.5f (face %.4f, the run's %.4f, wall %.3f %.3f), z %.3f, vz %.1f, %.0f u/s", out.Gap, side.Face, Surf.Face, nx, ny,
					search.Origin.z, search.Velocity.z, Length2D(search.Velocity));
			why = out.Gap < 0.0003 ? "in the face" : "away from the face";
			return false;
		}

		const double support = static_cast<double>(std::fabs(nx) + std::fabs(ny)) * 16.0;
		std::vector<HeadLips::Rail> rails;
		HeadLips::Find(nx, ny, side.Face - support, search.Origin, search.Maxs.z, rails);

		// the way the run goes
		const bool heading = search.HeadingSquared > 1e-06f;
		const float wayX = heading ? search.HeadingX : search.Velocity.x;
		const float wayY = heading ? search.HeadingY : search.Velocity.y;
		const float way = wayY * nx - wayX * ny < 0.f ? -1.f : 1.f;

		RailSearch& rail = out.Rail;
		rail.pSearch = &search;
		rail.JumpTick = Read<int>(search.Services, Field("CCSPlayer_MovementServices", "m_nLastJumpTick"), 0);

		EdgePolicy::Input& in = rail.Input;
		AirMove(search.Services, in.WishSpeed, in.Accel);
		const float friction = PositiveOr(Read<float>(search.Services, Field("CPlayer_MovementServices_Humanoid", "m_flSurfaceFriction"), 1.f), 1.f);
		in.AccelFull = in.Accel / static_cast<double>((std::max)(friction, 0.01f));
		in.Origin = EdgePolicy::Vec{ search.Origin.x, search.Origin.y, search.Origin.z };
		in.Velocity = EdgePolicy::Vec{ search.Velocity.x, search.Velocity.y, search.Velocity.z };
		in.NormalX = nx;
		in.NormalY = ny;
		in.AlongX = -ny * way;
		in.AlongY = nx * way;
		in.Face = out.Side.Face;
		in.Gap = out.Gap;
		in.HalfFall = search.HalfFall;
		in.Remainder = Read<float>(search.Services, Field("CCSPlayer_MovementServices", "m_flAccumulatedJumpError"), 0.f);
		in.Seed = search.Command->CommandNumber;
		in.MaxTries = RAIL_TRIES;
		in.Trace = TraceRail;
		in.NextAt = EvaluateRailNext;
		in.KeepSpeed = 0.6;
		// surf glue on a lip ride (csgo tb steer: the into-wall part of the push stays exact, the rest of it goes along the wall)
		const bool glue = SurfGlueVars::Held() && !rise_acquisition_active();
		// a brake needs the whole push right (live 12-15: 7 of 7 ducked stops lost; lab 1 -> 79 % stay). Plain rides push nearly across
		// the travel, where the cap decides, and are tuned without it
		const bool turn = TurnNow && Surf.Active && !glue && !rise_acquisition_active() && TurnX * in.AlongX + TurnY * in.AlongY < 0.0;
		// slow, the cap no longer decides: ducked, key let go mid turn, fell 24 % (lab; 4 % with the right push)
		const bool slow = Variables::Misc::HeadSurfTurn && Surf.Active && Length2D(search.Velocity) < 35.f;
		rail.Crop = (glue || turn || slow) && search.Maxs.z < 63.f;
		if (rail.Crop)
		{
			in.Accel *= AIR_DUCK;
			in.AccelFull *= AIR_DUCK;
		}
		in.Brake = (Surf.Active && glue) || turn;
		in.Rest = glue ? &GlueRest : nullptr;
        in.PreserveProgress=true;in.AllowEndBrake=Variables::Misc::HeadSurfReverseBrake||in.Brake;
		if (!in.Brake || turn)
		{
			Surf.GlueHas = false;
			Surf.GlueCommands = 0;
			in.Offset = turn ? 1.0 : 0.0; // a unit "past the stop": wants the full air speed back
			if (turn && Every(TurnLog, 250))
				MESSAGE_INFO("[headsurf] change direction: %.1f u/s against the key, z %.3f", in.AlongX * in.Velocity.x + in.AlongY * in.Velocity.y, search.Origin.z);
		}
		else
		{
			const float speed = Length2D(search.Velocity);
			const double place = static_cast<double>(nx) * search.Origin.y - static_cast<double>(ny) * search.Origin.x;
			if (!Surf.GlueCommands++)
				Surf.GlueFrom = speed;
			if (!Surf.GlueHas && speed < 35.f)
			{
				Surf.GlueHas = true;
				Surf.GluePlace = place;
				MESSAGE_INFO("[headsurf] surf glue: stopped, %.0f -> %.1f u/s in %d cmds at z %.3f", Surf.GlueFrom, speed, Surf.GlueCommands, search.Origin.z);
			}
			// at rest for good: this is the place now
			if (speed == 0.f && GlueRest.Known == 1)
				Surf.GluePlace = place;
			in.Offset = Surf.GlueHas ? (place - Surf.GluePlace) * way : 0.0;
			if (Every(GlueLog, 1000))
				MESSAGE_INFO("[headsurf] surf glue: cmd %d, %.1f u/s, %.2f u off the stop, %d cmds since the last catch, z %.3f, rest %d (%d pushes), flips %d / %d", Surf.GlueCommands, speed, in.Offset, Surf.SinceCatch, search.Origin.z,
					GlueRest.Known, GlueRest.Count, GlueRest.FlipCount[0], GlueRest.FlipCount[1]);
		}
		in.HoldCeil = head_policy::HOLD_CEIL;
		in.Head = true;

		const bool ducked = search.Maxs.z < 63.f;
		const double jump = search.Velocity.z > 0.f ? static_cast<double>(search.Velocity.z) * search.Velocity.z / (search.HalfFall * 256.0) : 0.0;
		for (const HeadLips::Rail& found : rails)
		{
			// the top is under it and does not come back over it
			if (found.Inside < -0.03 && found.Inside + jump < 0.05)
				continue;

			EdgePolicy::Rail entry;
			const double turn = static_cast<double>(found.pLip->Dir.x) * in.AlongX + static_cast<double>(found.pLip->Dir.y) * in.AlongY < 0.0 ? -1.0 : 1.0;
			entry.Dir = EdgePolicy::Vec{ static_cast<float>(found.pLip->Dir.x * turn), static_cast<float>(found.pLip->Dir.y * turn), 0.f };
			entry.Out = EdgePolicy::Vec{ 0.f, 0.f, -1.f };
			entry.Length = found.pLip->Length;
			entry.Inside = found.Inside;
			entry.Position = turn > 0.0 ? found.Position : static_cast<double>(found.pLip->Length) - found.Position;
			entry.Id = static_cast<int>(out.Heights.size());

			double from, to;
            const auto travel=head_continuation::travel(*found.pLip,found.Position,ducked);
            if(!travel.valid)continue;
            from=travel.from;to=travel.to;
			entry.From = turn > 0.0 ? from : static_cast<double>(found.pLip->Length) - to;
			entry.To = turn > 0.0 ? to : static_cast<double>(found.pLip->Length) - from;
			if (!(entry.To > entry.From))
			{
				entry.From = 0.0;
				entry.To = entry.Length;
			}

			out.Heights.push_back(found.pLip->A.z);
			in.Rails.push_back(entry);
		}

		if (in.Rails.empty())
		{
			why = rails.empty() ? "no lip there" : "under the lip";
			return false;
		}

		search.Budget = HEAD_LIP_BUDGET_MS;
		const double started = ElapsedMs(search);
		static_cast<MovePlan&>(rail.Base) = MakePlan(in.AlongX, in.AlongY, search.RefYaw, 1.f);
		if (SILENT)
			rail.Base.Yaw = ReachableYaw(State.ViewYaw, rail.Base.Yaw);

		if (AirProbe::Ready() && !rise_acquisition_active())
		{
			rail.Until = (std::min)(started + RAIL_BUDGET_MS,HeadSearchLimit);
			AirProbe::Arm(RailHandler, &rail);
			out.Result = RunTrial(search, rail.Base, 0.f);
			out.Probed = AirProbe::Disarm() && !rail.Refused;
		}

		if (out.Probed && rail.Output.What != EdgePolicy::Kind::None)
		{
			// the command itself, the way it goes out
			const TrialResult check = RunTrial(search, RailPlan(search, rail.Output.Move), 0.f);
			out.Mismatch = !SameResult(check, out.Result);
			out.Result = check;
		}

		if (!out.Probed || (out.Mismatch && rail.Output.What == EdgePolicy::Kind::Catch))
		{
			rail.Until = (std::min)(ElapsedMs(search) + RAIL_TRIAL_BUDGET_MS,HeadSearchLimit);
			rail.Output = EdgePolicy::Decide(in, EvaluateRail, &rail);
			if (rail.Output.What != EdgePolicy::Kind::None)
				out.Result = RunTrial(search, RailPlan(search, rail.Output.Move), 0.f);
		}

        if(rail.Output.EndpointStop){why="Endpoint intervention disabled";return false;}
		out.Ms = ElapsedMs(search) - started;
		if (rail.Output.Next != 0 && rail.Output.Next != 1 && Every(NextGapLog, 250))
			MESSAGE_INFO("[headsurf] approach for the next command's catch: %s, gap %.5f -> %.5f, inside %.4f, vz %.1f, %d next tries",
				rail.Output.Next == 2 ? "aimed at another gap" : "no gap found, kept", out.Gap, rail.Output.NextGap,
				in.Rails.empty() ? 0.0 : in.Rails[0].Inside, search.Velocity.z, rail.Output.NextTries);
		// a whole trial for a log line
		if (NextPredict.Have && NextPredict.Command == search.Command->CommandNumber && Every(NextCheckLog, 1000))
		{
			NextPredict.Have = false;
			const EdgePolicy::Outcome& p = NextPredict.Start;
			const TrialResult again = RunTrial(search, RailPlan(search, NextPredict.Move), 0.f);
			const bool holds = again.Ok && !again.Landed && again.Velocity.z > -2.f * search.HalfFall;
			MESSAGE_INFO("[headsurf] next check (%s): start off %.5f %.5f %.5f v %.3f %.3f %.3f rem %+.6f, gap %.5f predicted %.5f, inside %.4f; this search %s (%d tries); the predicted catch from here %s (vz %.2f, predicted %.2f, end off %.4f %.4f %.4f)",
				NextPredict.Next == 2 ? "aimed" : "kept", search.Origin.x - p.Origin.x, search.Origin.y - p.Origin.y, search.Origin.z - p.Origin.z,
				search.Velocity.x - p.Velocity.x, search.Velocity.y - p.Velocity.y, search.Velocity.z - p.Velocity.z, in.Remainder - p.Remainder,
				out.Gap, NextPredict.Gap, in.Rails.empty() ? 0.0 : in.Rails[0].Inside,
				rail.Output.What == EdgePolicy::Kind::Catch ? "caught" : "did not catch", rail.Output.Tries, holds ? "holds" : "falls",
				again.Velocity.z, NextPredict.End.Velocity.z, again.Origin.x - NextPredict.End.Origin.x, again.Origin.y - NextPredict.End.Origin.y,
				again.Origin.z - NextPredict.End.Origin.z);
		}
		if ((rail.Output.Next == 1 || rail.Output.Next == 2) && rail.Output.What != EdgePolicy::Kind::None)
			NextPredict = { true, search.Command->CommandNumber + 1, rail.Output.Result, rail.Output.NextMove, rail.Output.NextEnd, rail.Output.NextGap, rail.Output.Next };
		if (rail.Output.What == EdgePolicy::Kind::None || !out.Result.Ok || out.Result.Landed)
		{
			const bool late = rail.Output.What == EdgePolicy::Kind::None && rail.TimedOut;
			why = rail.Output.What == EdgePolicy::Kind::None ? (late ? "out of time at the lip" : "nothing to do at the lip") : "the move lands";
			if (late)
			{
				search.BudgetCut = true;
				if (Surf.Active && Every(RailTimeLog, 250))
					MESSAGE_INFO("[headsurf] rail out of time: %.2f ms in (rail until %.2f, head allowance %.2f, %.2f ms gone before this search), %d tries, inside %.4f, gap %.5f, vz %.1f",
						ElapsedMs(search), rail.Until, HeadSearchLimit < 1e29 ? HeadSearchLimit : -1.0,
						HeadSearchDeadline < 1e29 ? AirModel::Clock() - (HeadSearchDeadline - HeadSearchLimit) - ElapsedMs(search) : 0.0,
						rail.Output.Tries, in.Rails.empty() ? 0.0 : in.Rails[0].Inside, out.Gap, search.Velocity.z);
			}
			return false;
		}

		out.Caught = rail.Output.What == EdgePolicy::Kind::Catch;
        if(in.PreserveProgress&&!rail.Output.EndpointBraking&&!head_policy::progress(in.AlongX*in.Velocity.x+in.AlongY*in.Velocity.y,in.AlongX*out.Result.Velocity.x+in.AlongY*out.Result.Velocity.y))rail.Output.ProgressLost=true;
		out.Plan = RailPlan(search, rail.Output.Move);
		return true;
	}

	// true: the command is the rail's
	bool SearchRail(Search& search)
	{
		RunState& run = State.Run;
		if (!InBudget(search))
			return NoRail("no time");

		// ---- the walls ----
		std::vector<HeadLips::Side> sides;
		const bool falling = search.ProbeVelocity.z < 0.f;
		if (falling && Surf.Active)
		{
			HeadLips::Side side;
			side.NormalX = Surf.NormalX;
			side.NormalY = Surf.NormalY;
			side.Lean = Surf.Lean;
			side.Face = MeasureRailFace(search, Surf.NormalX, Surf.NormalY);

			// the lip's own plane came back, or nothing: the wall is where it was
			if (!std::isfinite(side.Face) || std::fabs(side.Face - Surf.Face) > 0.1)
				side.Face = Surf.Face;
			sides.push_back(side);
		}
		else if (falling)
		{
			for (int i = 0; i < search.PlaneCount; ++i)
			{
				if (search.Planes[i].Kind != 0)
					continue;

				HeadLips::Side side;
				const float flat = Length2D(search.Planes[i].Normal);
				side.NormalX = flat > 0.f ? search.Planes[i].Normal.x / flat : search.Planes[i].Normal.x;
				side.NormalY = flat > 0.f ? search.Planes[i].Normal.y / flat : search.Planes[i].Normal.y;
				SnapAxis(side.NormalX, side.NormalY);
				side.Face = MeasureRailFace(search, side.NormalX, side.NormalY);
				if (std::isfinite(side.Face))
					sides.push_back(side);
				break;
			}
		}

		const auto add = [&](const HeadLips::Side& side)
			{
				for (const HeadLips::Side& other : sides)
					if (other.NormalX * side.NormalX + other.NormalY * side.NormalY > 0.999999f && std::fabs(other.Face - side.Face) < 0.004)
						return;
				sides.push_back(side);
			};

		// the next sides of a bent wall, a corner
		if (falling)
		{
			std::vector<HeadLips::Side> near_;
			HeadLips::Near(search.Origin, search.Maxs.z, near_);
			for (const HeadLips::Side& side : near_)
				add(side);
		}

		// one that is still away: the fall comes onto its lip
		HeadLips::Side coming;
		const bool comes = !Surf.Active && GetTickCount64() >= ComingOff && HeadLips::Coming(search.Origin, search.Velocity, search.Maxs.z, search.Gravity, coming);

		// ---- the command ----
		const char* why = "no wall";
		RailTry best;
		bool have = false;
		for (const HeadLips::Side& side : sides)
		{
			if (have && ElapsedMs(search) > RAIL_ALL_MS)
				break;

			RailTry attempt;
			if (!TryRail(search, side, attempt, why)){
                if(attempt.Rail.Output.EndpointStop){EndRun("endpoint intervention disabled");return true;}
                continue;
            }

			// A later wall may catch the lip when the first only approaches it.
			if (head_policy::prefer_rail(have, best.Caught, best.Rail.Output.Missed,
				attempt.Caught, attempt.Rail.Output.Missed))
			{
				best = attempt;
				have = true;
			}
			if (best.Caught)
				break;
		}

		// what it has at the wall is far from the top: the one that comes first
		if (comes && (!have || (!best.Caught && best.Edge() && best.Edge()->Inside > 24.0)))
		{
			RailTry attempt;
			if (TryRail(search, coming, attempt, why))
			{
				best = attempt;
				have = true;
			}
            else if(attempt.Rail.Output.EndpointStop){
                search.ReleaseForTravel=true;EndRun("incoming endpoint intervention disabled");
                return true;
            }
		}

		// steered to a lip and past it without a catch: the movement is yours again for a while
		if (Steered && !Surf.Active && !have)
			ComingOff = GetTickCount64() + 400;
		Steered = false;

		if (!have)
			return NoRail(falling ? why : "rising");

		// The fall passes the lip in a command that cannot catch it (right at its begin or its end, one fall in ten): nothing is steered
		// then, the movement stays yours.
		if (!Surf.Active && !best.Caught && best.Edge() && std::fabs(best.Edge()->Dir.z) < 0.01f &&
			EdgePolicy::HopelessPhase(best.Edge()->Inside, search.Velocity.z, search.HalfFall, best.Rail.Input.AccelFull))
		{
			if (Every(PhaseLog, 250))
				MESSAGE_INFO("[headsurf] lip at z %.3f skipped, its height does not fit the fall: %.4f inside, gap %.5f, vz %.1f, %.0f u/s", best.LipZ(), best.Edge()->Inside, best.Gap,
					search.Velocity.z, Length2D(search.Velocity));
			return NoRail("its height does not fit the fall");
		}

		RailSearch& rail = best.Rail;
		rail.pSearch = &search;
		EdgePolicy::Input& in = rail.Input;
		const EdgePolicy::Output& out = rail.Output;
		const EdgePolicy::Rail* pRail = best.Edge();
		const bool ducked = search.Maxs.z < 63.f;
		const float nx = best.Side.NormalX, ny = best.Side.NormalY;
		bool& caught = best.Caught;
		TrialResult& result = best.Result;
		HeadPlan& plan = best.Plan;
		float& cut = best.Cut;

		bool moveAsked = false, moved = false;
		// a catch over the band never chains: a cut catch into it first
		const bool level = pRail && std::fabs(pRail->Dir.z) < 0.01f;
		const bool deep = caught && out.What == EdgePolicy::Kind::Catch && out.InsideAfter > head_policy::BAND_EDGE;
		const bool lost = out.ProgressLost && !out.EndpointBraking;
		// no approach of the next cmd holds from this catch (lab: next kept 25 %)
		const bool doomed = caught && out.What == EdgePolicy::Kind::Catch && out.Ahead == 0;
		// from a faster fall cut catches are mostly full stops: the old descent cut gets the time
		const bool flipped = in.Brake && in.Rest && !out.Rest && level && (nx == 0.f || ny == 0.f) && std::fabs(in.AlongX * in.Velocity.x + in.AlongY * in.Velocity.y) < in.AccelFull &&
			FlipSearch(search, rail, *pRail, caught ? EdgePolicy::FlipMiss(in, out.Result) : 1e9, plan, cut, result);
		if (flipped)
			caught = true;
		const bool settled = out.Rest || flipped;
		const bool entry = !settled && level && (deep || lost || (out.Missed && !caught) || doomed) && search.Velocity.z > -20.f;
		EntryHit entered;
		EntryCount entering;
		const bool enteredBand = entry && InBudget(search) && EntrySearch(search, rail, *pRail, entered, entering);
		if (entry && Every(EntryLog, 100))
			MESSAGE_INFO("[headsurf] band entry %s: %s at %.4f over the lip, vz %.1f, gap %.5f -> cut %d/64, top %.4f (band %d), gap %.5f, add %.2f; %d cuts %d pushes %d holds %d checks in %.2f ms%s%s",
				enteredBand ? "taken" : "none", deep ? "deep catch" : lost ? "progress lost" : doomed ? "dead lookahead" : "pass without a catch", pRail->Inside, search.Velocity.z, in.Gap,
				entered.At, entered.Inside, entered.Band, entered.Gap, entered.Add, entering.Cuts, entering.Pushes, entering.Holds, entering.Checks, entering.Ms,
				entering.Refused ? ", last refusal: " : "", entering.Refused ? entering.Refused : "");
		bool phased = false, phaseTried = false;
		const bool kept = caught && !lost && out.What == EdgePolicy::Kind::Catch;
		if (!enteredBand && !settled && level && !out.EndpointBraking && (kept || lost || (out.Missed && !caught && out.InsideAfter < 0.004)))
		{
			const double flat = kept ? head_policy::chain_odds(out.InsideAfter, result.Velocity.z, search.Gravity, result.Remainder) : 0.0;
			double odds = flat;
			if (flat < PHASE_GOOD && InBudget(search))
			{
				const double began = ElapsedMs(search);
				phased = PhaseSearch(search, rail, *pRail, odds, plan, cut, result);
				phaseTried = true;
				if (Every(PhaseCutLog, 100))
					MESSAGE_INFO("[headsurf] phase cut %s: %.4f over the lip, vz %.1f, odds %.2f -> %.2f, cut %.0f/64, %.4f over the lip after, vz %.1f, %.2f ms", phased ? "taken" : "none",
						pRail->Inside, search.Velocity.z, flat, odds, cut * 64.f, pRail->Inside + (result.Origin.z - search.Origin.z), result.Velocity.z, ElapsedMs(search) - began);
			}
		}
		if (enteredBand)
		{
			plan = entered.Plan;
			cut = static_cast<float>(entered.At) / 64.f;
			result = entered.Result;
			Surf.Rescued += !deep;
			caught = moved = true;
		}
		else if (phased)
			caught = moved = true;
		else if (flipped)
			moved = true;
        else if(lost){
            const bool rescued=pRail&&(InBudget(search)||entering.Cuts||phaseTried)&&RescueRail(search,rail,*pRail,1,plan,cut,result);
            if(!rescued){
                static constexpr const char* KINDS[]={"none","creep","catch","hold"};
                const double before=in.AlongX*in.Velocity.x+in.AlongY*in.Velocity.y,after=in.AlongX*result.Velocity.x+in.AlongY*result.Velocity.y;
                MESSAGE_INFO("[headsurf] progress guard: %s, along %.2f -> %.2f (floor %.2f), closing %.2f, gap %.5f, inside %.4f -> %.4f, move %.3f %.3f%s, %d tries %d caught, view yaw %.1f, travel yaw %.1f, lip %.1f of %.1f..%.1f",
                    KINDS[int(out.What)&3],before,after,before-(std::max)(.5,std::fabs(before)*.01),-(in.NormalX*in.Velocity.x+in.NormalY*in.Velocity.y),best.Gap,
                    pRail?pRail->Inside:0.,out.InsideAfter,out.Move.X,out.Move.Y,out.Move.Push?" push":"",out.Tries,out.Catches,Pre.ViewAngles.y,
                    std::atan2(search.Velocity.y,search.Velocity.x)*57.29578f,pRail?pRail->Position:0.,pRail?pRail->From:0.,pRail?pRail->To:0.);
                head_audit::selected(plan,cut,result,"No safe forward continuation; input released");
                EndRun("native rail result would brake/reverse away from an endpoint");return true;
            }
            caught=true;++Surf.Rescued;
        }
        else if (out.Missed && !caught && pRail && out.InsideAfter < 0.004)
		{
			caught = RescueRail(search, rail, *pRail, 0, plan, cut, result);
			Surf.Rescued += caught;
		}
		else if (caught && !settled && pRail && std::fabs(pRail->Dir.z) < 0.01f)
		{
			// It ends at a height the next crossing cannot catch from, or some commands from it: a cut of the tick that ends at
			// another one, the next command's if there is one.
			int commands;
			const bool good = EdgePolicy::LevelPhase(out.InsideAfter, result.Velocity.z, search.HalfFall, in.AccelFull, commands);
			const double gap = in.NormalX * result.Origin.x + in.NormalY * result.Origin.y - in.Face;
			// the next command passes the lip late in its fall: only a braking push catches there, and that one is not taken
			const bool late = in.PreserveProgress && !out.EndpointBraking && head_policy::next_part(out.InsideAfter, result.Velocity.z, search.HalfFall) > head_policy::PART_HIGH;
			if (gap < head_policy::GAP_FLOOR && RescueRail(search, rail, *pRail, 1, plan, cut, result, head_policy::GAP_FLOOR))
				moved = true;
			else if (!good || commands > 1 || late)
			{
				moveAsked = true;
				// a height some commands away is only worth a second search out of a fall (lab: 17 found there, 0 of 364 in a steady hold)
				moved = RescueRail(search, rail, *pRail, 1, plan, cut, result, head_policy::GAP_FLOOR) ||
					(!good && search.Velocity.z < search.HalfFall * -3.f && RescueRail(search, rail, *pRail, 64, plan, cut, result, head_policy::GAP_FLOOR));
			}
		}

		// the catch EdgePolicy picked goes out as it is (no rescue cut replaced it)
		const int picked = caught && out.What == EdgePolicy::Kind::Catch && !moved && !(out.ProgressLost && !out.EndpointBraking) ? out.FragileMask : -1;

		if (caught && !Surf.Active)
		{
			Surf = RailRun{};
			Surf.Active = true;
			Surf.Started = GetTickCount64();
			Surf.StartZ = search.Origin.z;
			run.HitLogged = false;
			MESSAGE_INFO("[headsurf] holding at z %.3f on a lip at %.3f (%s, %.4f inside of %.4f a command, wall normal %.3f %.3f): gap %.5f, %.0f -> %.0f u/s, vz %.1f -> %.1f, at %.1f of %.0f..%.0f, %d tries in %.2f ms (%s)",
				search.Origin.z, best.LipZ(), ducked ? "ducked" : "standing", pRail ? pRail->Inside : 0.0, out.Step, nx, ny, in.Gap, Length2D(search.Velocity), Length2D(result.Velocity),
				search.Velocity.z, result.Velocity.z, pRail ? pRail->Position : 0.0, pRail ? pRail->From : 0.0, pRail ? pRail->To : 0.0, out.Tries, best.Ms,
				best.Probed ? "probe" : rail.Refused ? rail.Refused : "trials");
		}

		if (entry && Surf.Active)
		{
			++Surf.EntryTries;
			if (enteredBand)
			{
				++Surf.Entered;
				++Surf.EntryBands[(std::max)(entered.Band, 0)];
			}
			else if (deep)
				++Surf.DeepKept;
		}

		if (Surf.Active)
		{
			Surf.NormalX = nx;
			Surf.NormalY = ny;
			Surf.Face = best.Side.Face;
			Surf.Lean = best.Side.Lean;
			++Surf.Commands;
			Surf.LastZ = search.Origin.z;
			if (pRail)
				Surf.LipZ = best.LipZ();
			Surf.MostTries = (std::max)(Surf.MostTries, out.Tries);
			Surf.MostMs = (std::max)(Surf.MostMs, best.Ms);
			Surf.Mismatches += best.Mismatch;
			Surf.Refused += rail.Refused != nullptr;
			Surf.Misses += out.Missed;
			Surf.SinceCatch = caught ? 0 : Surf.SinceCatch + 1;
			Surf.Catches += caught;
			Surf.Moved += moved;
			Surf.MoveAsked += moveAsked;
			Surf.TriedRobust += out.Robust;
			Surf.TriedFragile += out.Fragile;
			if (picked >= 0)
				++(picked ? Surf.PickFragile : Surf.PickRobust);
			if (caught && pRail)
			{
				const double gapAfter = in.NormalX * result.Origin.x + in.NormalY * result.Origin.y - in.Face;
				const double insideAfter = pRail->Inside + (result.Origin.z - search.Origin.z);
				Surf.GapLow = (std::min)(Surf.GapLow, gapAfter);
				Surf.GapHigh = (std::max)(Surf.GapHigh, gapAfter);
				Surf.InsideLow = (std::min)(Surf.InsideLow, insideAfter);
				Surf.InsideHigh = (std::max)(Surf.InsideHigh, insideAfter);
				Surf.LastAhead = cut == 0.f ? out.Ahead : -2;
				Surf.LastAheadTried = cut == 0.f ? out.AheadTried : 0;
				Surf.DeadAhead += cut == 0.f && out.Ahead == 0;
				Surf.LastCatches = out.Catches;
				Surf.LastTries = out.Tries;
				Surf.LastMs = best.Ms;
			}
		}

		if (out.Missed && !caught && Every(RailLog, 150))
			MESSAGE_INFO("[headsurf] the lip at z %.3f did not take: %.4f inside, step %.4f, gap %.5f, at %.1f of %.0f..%.0f, velocity %.2f %.2f %.2f, %d tries (%d caught) in %.2f ms (%s), %d walls -> held, %.4f inside; the catch before knew %d of %d approaches of this command to hold (-1: none passes the lip, -2: a cut, not looked at)",
				best.LipZ(), pRail ? pRail->Inside : 0.0, out.Step, in.Gap, pRail ? pRail->Position : 0.0, pRail ? pRail->From : 0.0, pRail ? pRail->To : 0.0,
				search.Velocity.x, search.Velocity.y, search.Velocity.z, out.Tries, out.Catches, best.Ms,
				best.Probed ? "probe" : rail.Refused ? rail.Refused : "trials", static_cast<int>(sides.size()), out.InsideAfter, Surf.Active ? Surf.LastAhead : -2, Surf.Active ? Surf.LastAheadTried : 0);

		if (caught)
		{
			++run.Held;
			run.Holding = true;
			run.Recovering = false;
			KeepHeading(result.Velocity);
		}
		else if (!Surf.Active)
		{
			run.Holding = false;
			run.Recovering = false;
		}
		else if (Surf.SinceCatch > RAIL_LOST)
			EndRun("the lip no longer catches");

        if(pRail){
            auto& contact=run.Contact;contact={};contact.valid=true;contact.finite_span=true;
            contact.nx=nx;contact.ny=ny;contact.face=best.Side.Face;contact.height=best.LipZ();
            contact.along_x=in.AlongX;contact.along_y=in.AlongY;
            const double offset=in.AlongX*in.Origin.x+in.AlongY*in.Origin.y-pRail->Position;
            contact.from=pRail->From+offset;contact.to=pRail->To+offset;
        }
        HeadPlanCatch=caught;HeadPlanFragile=picked;
        head_audit::selected(plan,cut,result,out.EndpointBraking?"Verified endpoint braking":caught?"Native rail catch with forward progress":"Rail approach / hold");
		Steered = !Surf.Active;
		LastLipCaught = false;
		Plane shown;
		shown.Normal = Vector3D(nx, ny, 0.f);
		shown.Point = search.Origin;
		Picture(search, shown, result.Velocity);
		Write(search, plan, cut);
		return true;
	}

	// ---- slopes, wall seams, something over the head ----

	struct CandidateList
	{
		std::vector<Candidate> Items;
		float RefYaw = 0.f;

		void Add(double x, double y, float magnitude, float cut, int group)
		{
			const double squared = x * x + y * y;
			const double length = std::sqrt(squared);
			if (magnitude > 0.f && length <= 0.0)
				return;

			Candidate candidate;
			static_cast<MovePlan&>(candidate.Move) = MakePlan(squared > 0.0 ? x / length : 0.0, squared > 0.0 ? y / length : 0.0, RefYaw, magnitude);
			candidate.Cut = cut;
			candidate.Group = group;
			Items.push_back(candidate);
		}
	};

	const char* GroupName(int group)
	{
		switch (group)
		{
		case 1: return "push into the plane";
		case 2: return "ring";
		case 3: return "intent";
		case 4: return "last";
		case 5: return "tick cut";
		case 6: return "duck at the ceiling";
		}
		return "released";
	}

	// a unit vector into the wall
	void IntoWall(const Vector3D& normal, float& x, float& y)
	{
		x = -normal.x;
		y = -normal.y;
		const float length = std::sqrt(x * x + y * y);
		if (length > 0.f)
		{
			x /= length;
			y /= length;
		}
	}

	void BuildCandidates(Search& search, CandidateList& list, bool lastReleased)
	{
		const bool heading = search.HeadingSquared > 1e-06f;

		if (search.Engaged)
		{
			Candidate last;
			last.Move = State.Move;
			last.Move.Release = State.Move.Release || State.Move.Press;
			last.Move.Press = false;
			last.Cut = 0.f;
			last.Group = 4;
			list.Items.push_back(last);
		}

		if (heading)
		{
			list.Add(search.HeadingX, search.HeadingY, 1.f, 0.f, 3);
			for (int i = 0; i < search.WallCount; ++i)
			{
				float wx, wy;
				IntoWall(search.Walls[i], wx, wy);
				list.Add(static_cast<double>(search.HeadingX + wx), static_cast<double>(search.HeadingY + wy), 1.f, 0.f, 3);
				list.Add(static_cast<double>(wx) + static_cast<double>(wx) + static_cast<double>(search.HeadingX),
					static_cast<double>(wy) + static_cast<double>(wy) + static_cast<double>(search.HeadingY), 1.f, 0.f, 3);
				list.Add(static_cast<double>(search.HeadingX) + static_cast<double>(search.HeadingX) + static_cast<double>(wx),
					static_cast<double>(search.HeadingY) + static_cast<double>(search.HeadingY) + static_cast<double>(wy), 1.f, 0.f, 3);
			}
		}

		static constexpr float STRENGTHS[] = { 1.f, 0.3f, 0.1f, 0.03f, 0.01f, 0.003f, 0.001f, 0.0003f, 0.0001f, 3e-05f, 1e-05f, 3e-06f };
		for (int i = 0; i < search.WallCount; ++i)
		{
			float wx, wy;
			IntoWall(search.Walls[i], wx, wy);
			for (float strength : STRENGTHS)
				list.Add(wx, wy, strength, 0.f, 1);
		}

		for (int i = 0; i < 16; ++i)
		{
			const float angle = static_cast<float>(i) * 22.5f * DEG_TO_RAD;
			list.Add(static_cast<double>(cosf(angle)), static_cast<double>(sinf(angle)), 1.f, 0.f, 2);
		}

		list.Add(0.0, 0.0, 0.f, 0.f, 0);

		// ducked: every one with the duck let go too
		if (!lastReleased && search.Ducked)
		{
			std::vector<Candidate> both;
			both.reserve(list.Items.size() * 2);
			for (const Candidate& candidate : list.Items)
			{
				both.push_back(candidate);
				if (!candidate.Move.Release)
				{
					Candidate released = candidate;
					released.Move.Release = true;
					both.push_back(released);
				}
			}
			list.Items.swap(both);
		}

		const int kind = search.pPlane->Kind;
		bool seams = true;
		if (kind == 2 && !search.Ducked)
		{
			seams = false;
			// under a ceiling: the duck pressed now and let go in the next command
			if (!(State.Move.Press && search.Engaged) && !list.Items.empty())
			{
				const size_t count = list.Items.size();
				for (size_t i = 0; i < count; ++i)
				{
					const Candidate candidate = list.Items[i];
					if (candidate.Cut == 0.f && !candidate.Move.Release && !candidate.Move.Press)
					{
						Candidate pressed = candidate;
						pressed.Move.Press = true;
						pressed.Group = 6;
						list.Items.push_back(pressed);
					}
				}
				seams = true;
			}
		}

		// a seam between walls: the tick in two pieces
		if (seams && search.WallCount > 0 && kind == 0)
		{
			static constexpr float SEAM_STRENGTHS[] = { 0.1f, 0.001f, 1e-05f };
			static constexpr float CUTS[] = { 0.382f, 0.618f, 0.236f, 0.764f, 0.146f, 0.854f, 0.5f, 0.09f, 0.91f };
			for (int i = 0; i < search.WallCount; ++i)
			{
				float wx, wy;
				IntoWall(search.Walls[i], wx, wy);
				for (float strength : SEAM_STRENGTHS)
				{
					for (float cut : CUTS)
						list.Add(wx, wy, strength, cut, 5);
				}
			}
		}

		if (lastReleased)
		{
			for (Candidate& candidate : list.Items)
				candidate.Move.Release = true;
		}
	}

	void SurfPlane(Search& search)
	{
		RunState& run = State.Run;
		const Plane& plane = *search.pPlane;
		const bool lastReleased = search.Engaged && State.Move.Release;

		CandidateList list;
		list.RefYaw = search.RefYaw;
		list.Items.reserve(64);
		BuildCandidates(search, list, lastReleased);

		const float startSpeed = Length2D(search.Velocity);
		const float startCentre = HullCentre(search.Origin.z, search.Ducked);
		const float freeFall = (search.Velocity.z - search.HalfFall) * TICK_F;
		const float ratioBase = (std::max)(startSpeed, 30.f);
		const bool heading = search.HeadingSquared > 1e-06f;

		Best hold, recover;
		Candidate fallback;
        TrialResult fallbackResult;
		bool haveFallback = false;
		float fallbackScore = -1e9f;
		float bestLift = -1e9f;
		float sinkAtBest = 0.f;
		int tried = 0, notHeld = 0, landed = 0, stops = 0, presses = 0;

		for (const Candidate& candidate : list.Items)
		{
			if (!InBudget(search))
				break;

			const TrialResult result = RunTrial(search, candidate.Move, candidate.Cut);
            if(candidate.Group==4){search.LastChecked=true;search.LastPlan=candidate.Move;search.LastResult=result;}
			++tried;
			if (candidate.Move.Press)
				++presses;
			if (!result.Ok)
				continue;

			if (result.Landed || head_policy::jumped(plane.Kind == 1, search.Velocity.z, result.Velocity.z))
			{
				++landed;
				continue;
			}

			const float expected = candidate.Move.Press ? (search.Velocity.z + search.HalfFall * -3.f) * TICK_F + freeFall : freeFall;
			const float dz = HullCentre(result.Origin.z, result.Ducked) - startCentre;
			const float lift = dz - expected;
			if (lift > bestLift)
			{
				bestLift = lift;
				sinkAtBest = dz;
			}

			const float speed = Length2D(result.Velocity);
			float deepest = -0.2f;
			if (!candidate.Move.Press)
			{
				deepest = -0.1f;

				// the next best thing when nothing holds
				float score = lift;
				if (plane.Kind != 2)
				{
					score = (startSpeed >= 60.f && !(startSpeed * 0.8f <= speed)) ? -100.f : 0.f;
					const float away = (result.Origin.x - plane.Point.x) * plane.Normal.x + (result.Origin.y - plane.Point.y) * plane.Normal.y;
					score = std::clamp(lift, -1.f, 1.f) * 0.1f + (score - (std::max)(away, 0.f));
				}

				if (SafeRecovery(search,result,candidate.Group==4?&State.PlaneNormal:nullptr) && score > fallbackScore)
				{
					fallbackScore = score;
					fallback = candidate;
                    fallbackResult=result;
					haveFallback = true;
				}
			}

			if (!(lift >= 0.06f) || !(dz >= deepest || (plane.Kind == 1 && dz >= -1.2f)))
			{
				++notHeld;
				continue;
			}

			if (plane.Kind != 2 && startSpeed > 60.f && !(startSpeed * 0.5f <= speed))
			{
				++stops;
				continue;
			}

            if(!SafeProgress(search,result,.5))continue;
			float steer = 0.f;
			if (heading && speed > 1.f)
				steer = (result.Velocity.x * search.HeadingX + result.Velocity.y * search.HeadingY) / speed;

			const bool holds = dz >= deepest;
			const float ratio = speed / ratioBase;
			const float height = dz > 0.1f ? (holds ? 3.f : 1.f) : (std::max)(dz, holds ? -0.1f : -1.2f) * (holds ? 30.f : 10.f);
			const float score = height + steer * 6.f + (ratio > 1.25f ? 2.5f : ratio + ratio) + (candidate.Group == 4 ? 0.5f : 0.f);

			Best& best = holds ? hold : recover;
			if (score > best.Score)
			{
				best.Ok = true;
				best.Choice = candidate;
				best.Score = score;
				best.Steer = steer;
				best.Velocity = result.Velocity;
                best.Result=result;
			}
		}

		const Best& chosen = hold.Ok ? hold : recover;
		const bool steersAway = chosen.Ok && heading && chosen.Steer < -0.25f;

		if (!chosen.Ok || steersAway)
		{
			if (MovementLock(search, "no command holds this tick"))
				return;

			if (!search.Engaged)
			{
				if (Every(NothingLog, 1000))
				{
					const char* what = plane.Kind == 2 ? (search.Stuck > 0 ? "hull inside geometry" : "surface over the head") : plane.Kind == 1 ? "slope in reach" : "wall in reach";
					MESSAGE_INFO("[headsurf] %s at z %.3f (normal %.3f %.3f %.3f, %.0f u/s, vz %.1f) but no command holds: %d trials, %d not held (best lift %.3f u over the free fall, at sink %.3f), %d landed, %d would stop, %d duck-at-the-ceiling%s",
						what, search.Origin.z, plane.Normal.x, plane.Normal.y, plane.Normal.z, startSpeed, search.Velocity.z, tried, notHeld, bestLift, sinkAtBest, landed, stops, presses,
						search.BudgetCut ? ", time budget cut" : "");
				}
			}
			else
			{
				MESSAGE_INFO("[headsurf] %s at z %.3f (normal %.3f %.3f %.3f, %.0f u/s, vz %.1f): %d trials, %d not held (best lift %.3f u over the free fall, at sink %.3f), %d landed, %d would stop, %d duck-at-the-ceiling%s",
					steersAway ? "released, the player steers away" : "hold lost", search.Origin.z, plane.Normal.x, plane.Normal.y, plane.Normal.z, startSpeed, search.Velocity.z,
					tried, notHeld, bestLift, sinkAtBest, landed, stops, presses, search.BudgetCut ? ", time budget cut" : "");
				EndRun(steersAway ? "the player steers away" : "no command holds any more");
			}

			run.Holding = false;
			run.Recovering = false;

			if (haveFallback)
			{
                if(!RecoveryFaceContinues(search,fallbackResult,fallback.Group==4?&State.PlaneNormal:nullptr)){
                    search.ReleaseForTravel=true;EndRun("fallback wall ended");
                    return;
                }
				HeadPlan plan = fallback.Move;
				plan.Press = false;
                head_audit::selected(plan,fallback.Cut,fallbackResult,steersAway?"Backward hold rejected; fallback emitted":"No hold; fallback emitted");
				Write(search, plan, fallback.Cut);
			}
			return;
		}

		const HeadPlan& plan = chosen.Choice.Move;
		char wish[96];
		snprintf(wish, sizeof(wish), "%s%s", GroupName(chosen.Choice.Group), plan.Press ? ", duck pressed now, released next command" : plan.Release ? ", duck released" : "");
		char key[32];
		if (std::fabs(plan.Left) >= 1.f)
			snprintf(key, sizeof(key), "full key");
		else
			snprintf(key, sizeof(key), "%.6f of a key", std::fabs(plan.Left));

		if (hold.Ok)
		{
			if (!run.Holding)
			{
				run.HitLogged = false;
				MESSAGE_INFO("[headsurf] holding at z %.3f on a %s (normal %.3f %.3f %.3f): %.0f -> %.0f u/s, wish %s (%s), %d trials",
					search.Origin.z, plane.Kind == 2 ? "surface over the head" : plane.Kind == 1 ? "slope" : "wall seam", plane.Normal.x, plane.Normal.y, plane.Normal.z,
					startSpeed, Length2D(chosen.Velocity), wish, key, tried);
			}

			++run.Held;
			run.Holding = true;
			run.Recovering = false;
		}
		else
		{
			if (!run.Recovering && !run.Holding)
				MESSAGE_INFO("[headsurf] recovering at z %.3f on a slope (normal %.3f %.3f %.3f): %.0f u/s, vz %.1f -> %.1f, wish %s (%s), %d trials",
					search.Origin.z, plane.Normal.x, plane.Normal.y, plane.Normal.z, startSpeed, search.Velocity.z, chosen.Velocity.z, wish, key, tried);
			run.Holding = false;
			run.Recovering = true;
		}

        HeadPlanCatch=hold.Ok;
        head_audit::selected(plan,chosen.Choice.Cut,chosen.Result,hold.Ok?"Native plane hold":"Native plane recovery");
		KeepHeading(chosen.Velocity);
		run.Contact={}; // a fresh native plane result supersedes the old lip
		Picture(search, plane, chosen.Velocity);
		Write(search, plan, chosen.Choice.Cut);
	}
}

namespace
{
	// the walls around the player and their lips, once a command, also without the key (the lines)
	void ScanLips(CUserCmd* pCommand)
	{
		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		if (!pPawn || !pPawn->IsEntityAlive())
		{
			HeadLips::Reset();
			return;
		}

		if (ScannedCommand == pCommand->CommandNumber)
			return;

		const bool head_work = Variables::Misc::HeadSurf || SurfGlueVars::Enabled;
		const bool pixel_wanted = Variables::Misc::PixelSurf && Variables::Misc::PixelSurfLines;
		if (pixel_wanted)
			HeadLips::EnsureMapCache();
		ScannedCommand = pCommand->CommandNumber;
		const bool pixel_live = pixel_wanted && !(Variables::Misc::PixelSurfMap && HeadLips::PixelMapActive());
		if (!head_work && !pixel_live)
			return;

		float origin[3];
		if (!RunCommandTrial::PredictedOrigin(pPawn, origin))
			return;

		const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
		const uintptr_t services = Read<uintptr_t>(pawn, Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
		const uint32_t flags = Read<uint32_t>(pawn, Field("C_BaseEntity", "m_fFlags"), 0);
		Vector3D mins, maxs;
		PlayerHull(pawn, services, mins, maxs);
		HeadLips::Update(Vector3D(origin[0], origin[1], origin[2]), (flags & FL_ONGROUND) != 0, maxs.z, head_work);
	}
}

namespace MovementInternal
{
	bool HeadSurfActive = false;

	// the surf glue bind rides head lips by itself (Interium Air Stuck: "whatever Leg Surf and Head Surf are set to"). Live 12-15: hs key
	// let go with glue down dropped the hull; lab: 78 -> 0 % there, glue alone 38 -> 79 % with this rider
	static bool HeadSurfKeyHeld()
	{
		return Variables::Misc::HeadSurf && Variables::Misc::HeadSurfKey.IsActive();
	}

	static bool HeadSurfWanted()
	{
		return HeadSurfKeyHeld() || SurfGlueVars::Held();
	}

	void HeadSurfSearch(CUserCmd* pCommand, const PreState& pre)
	{
		// later CreateMove pass of the same cmd: Prediction::Run already moved the pawn part way into this tick, so a new
		// search would plan from the wrong start. Keep the first pass's plan
		if (pCommand && static_cast<int64_t>(pCommand->CommandNumber) == RootCommand && HeadSurfWanted() &&
			!EdgeBugActive && !EdgeSkipActive && !PixelSurfActive && !RiseBugActive && !TextureBugActive)
		{
			HeadSurfActive = State.Active && State.Command == pCommand->CommandNumber;
			return;
		}
		RootCommand = pCommand ? static_cast<int64_t>(pCommand->CommandNumber) : -1;

        ObservedHeadCatch=false;HeadPlanCatch=false;
        head_audit::picked_ok=false;
		HeadSurfActive = false;
		State.Active = false;

		if (pCommand && (Variables::Misc::HeadSurf || SurfGlueVars::Enabled || (Variables::Misc::PixelSurf && Variables::Misc::PixelSurfLines)))
			ScanLips(pCommand);

		// the search's time begins after the look around (it ended runs with "no time")
		Search search;
		QueryPerformanceCounter(&search.Started);

		if (!pCommand || !HeadSurfWanted())
		{
			Announced = false;
			Abort("Head Surf off");
			return;
		}

		if (!Announced)
		{
			Announced = true;
			MESSAGE_INFO("[headsurf] on: airborne commands near a slope, or a wall while falling, are searched with RunCommand; a line is printed every second while airborne and every hold / recovery / hit");
			CConVar* pAngles = Interfaces::pConVar ? Interfaces::pConVar->GetConVar("sv_subtick_movement_view_angles") : nullptr;
			MESSAGE_INFO("[headsurf] net: ping %d ms, sv_subtick_movement_view_angles %s (value %d, flags 0x%X, type %u)", Ping(Globals::LocalPlayerController),
				pAngles ? "found" : "MISSING (silent yaw assumed on)", pAngles ? static_cast<int>(pAngles->value.i1) : -1, pAngles ? pAngles->nFlags : 0u, pAngles ? pAngles->nType : 0u);
		}

		// texturebug / airstuck owning the command ends head surf (stuck::yield, run never called)
		if (EdgeBugActive || EdgeSkipActive || PixelSurfActive || RiseBugActive || TextureBugActive)
		{
			Abort("another movement assist took the command");
			return;
		}

		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		CCSPlayerController* pController = Globals::LocalPlayerController;
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		if (!pPawn || !pController || !pBase || !pPawn->IsEntityAlive())
		{
			Abort("no player");
			return;
		}

		// the same cmd once more: from where its first pass started
		const int64_t number = static_cast<int64_t>(pCommand->CommandNumber);
		if (number == State.CopyCommand)
			State.Run = State.Copy;
		else
		{
			State.Copy = State.Run;
			State.CopyCommand = number;
		}
        BeginRailCommand(pCommand->CommandNumber);

		State.ViewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.ViewAngles.y;
		State.ViewPitch = pBase->ViewAngles ? pBase->ViewAngles->Angle.x : pre.ViewAngles.x;
		State.FirstButtons[0] = pCommand->ButtonState.Value;
		State.FirstButtons[1] = pCommand->ButtonState.ValueChanged;
		State.FirstButtons[2] = pCommand->ButtonState.ValueScroll;

		const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
		const uint32_t flags = Read<uint32_t>(pawn, Field("C_BaseEntity", "m_fFlags"), 0);
		const uint8_t moveType = Read<uint8_t>(pawn, Field("C_BaseEntity", "m_nActualMoveType"), 2);
		if (moveType == MOVETYPE_LADDER || moveType == MOVETYPE_NOCLIP)
		{
			Abort("ladder or noclip");
			return;
		}

		search.Command = pCommand;
		search.Pawn = pPawn;
		search.Controller = pController;
		search.Services = Read<uintptr_t>(pawn, Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
		const uintptr_t node = Read<uintptr_t>(pawn, Field("C_BaseEntity", "m_pGameSceneNode"), 0);
		if (!search.Services || !node)
		{
			Abort("no movement services");
			return;
		}

		float predicted[3];
		const Vector3D velocity = Read<Vector3D>(pawn, Field("C_BaseEntity", "m_vecAbsVelocity"), Vector3D(NAN, NAN, NAN));
		if (!RunCommandTrial::PredictedOrigin(pPawn, predicted) || !Finite(velocity))
		{
			Abort("no state");
			return;
		}

		const Vector3D origin(predicted[0], predicted[1], predicted[2]);

		if (flags & FL_ONGROUND)
		{
			Abort("landed");
			return;
		}

		if (!AirStuckCore::Ready())
		{
			Abort("no trace context");
			return;
		}

		float gravity = Read<float>(pawn, Field("C_BaseEntity", "m_flGravityScale"), 1.f) * Gravity();
		if (!Finite(gravity) || gravity < 1.f)
			gravity = 800.f;

		search.Standable = StandableNormal();
		if (!Finite(search.Standable) || search.Standable < 0.1f || search.Standable > 1.f)
			search.Standable = 0.7f;

		search.HalfFall = gravity * 0.5f * TICK_F;

		const uint32_t processed = Read<uint32_t>(search.Services, Field("CPlayer_MovementServices", "m_nLastCommandNumberProcessed"), 0);
		const bool duckedNow = Read<bool>(search.Services, Field("CCSPlayer_MovementServices", "m_bDucked"), false);
		const bool kick = FollowLive(processed, origin, velocity, duckedNow, search.HalfFall, State.ViewYaw, pBase->SideMove);

		// the player where the command starts
		search.Origin = origin;
		search.Velocity = velocity;
		uint32_t startFlags = flags;
		float startForward = 0.f, startLeft = 0.f;
		bool startDucked = false, duckHeld = false;

		const bool started = RunCommandTrial::CommandStart(pController, pPawn, pCommand, [&]()
			{
				float start[3];
				if (RunCommandTrial::PredictedOrigin(pPawn, start))
					search.Origin = Vector3D(start[0], start[1], start[2]);
				else
					search.Origin = Vector3D(NAN, NAN, NAN);
				search.Velocity = Read<Vector3D>(pawn, Field("C_BaseEntity", "m_vecAbsVelocity"), Vector3D(NAN, NAN, NAN));
				startFlags = Read<uint32_t>(pawn, Field("C_BaseEntity", "m_fFlags"), 0);

				const float forward = Read<float>(search.Services, Field("CPlayer_MovementServices", "m_flCmdForwardMove"), 0.f);
				const float left = Read<float>(search.Services, Field("CPlayer_MovementServices", "m_flCmdLeftMove"), 0.f);
				startForward = Finite(forward) ? forward : 0.f;
				startLeft = Finite(left) ? left : 0.f;
				startDucked = Read<bool>(search.Services, Field("CCSPlayer_MovementServices", "m_bDucked"), false);

				if (const uint32_t buttons = Field("CPlayer_MovementServices", "m_nButtons"))
					duckHeld = (Read<uint64_t>(search.Services, buttons + 8, 0) & IN_DUCK) != 0;

				BoundaryRow& row = ClientStarts[pCommand->CommandNumber % 16];
				row.Command = pCommand->CommandNumber;
				const Vector3D base = Read<Vector3D>(pawn, Field("C_BaseEntity", "m_vecBaseVelocity"), Vector3D(0.f, 0.f, 0.f));
				const float values[11] = { search.Origin.x, search.Origin.y, search.Origin.z, search.Velocity.x, search.Velocity.y, search.Velocity.z, base.x, base.y, base.z,
					Read<float>(search.Services, Field("CCSPlayer_MovementServices", "m_flAccumulatedJumpError"), 0.f),
					Read<float>(search.Services, Field("CCSPlayer_MovementServices", "m_flDuckAmount"), 0.f) };
				std::memcpy(row.Words, values, sizeof(values));
				row.Words[11] = startFlags;
				DiffRow& diff = Diffs[pCommand->CommandNumber % 16];
				diff.Command = pCommand->CommandNumber;
				diff.Count = Prediction::ServerDiff(pPawn, diff.Server, diff.Text, sizeof(diff.Text));
			});
		NoteServer(pPawn, pCommand->CommandNumber);

		if (!started || !Finite(search.Origin) || !Finite(search.Velocity) || !RunCommandTrial::Unpredicted(pController, pPawn, pCommand, search.Before))
		{
			Abort("command start unavailable");
			return;
		}

		// 0 = the game ran the written cmd as the trial did; a hold lost with a non-zero difference = the root moved between plan and run
		if (Planned.Ok && Planned.Command + 1 == pCommand->CommandNumber)
		{
			Planned.Ok = false;
			const Vector3D d(search.Origin.x - Planned.Origin.x, search.Origin.y - Planned.Origin.y, search.Origin.z - Planned.Origin.z);
			const Vector3D dv(search.Velocity.x - Planned.Velocity.x, search.Velocity.y - Planned.Velocity.y, search.Velocity.z - Planned.Velocity.z);
			const float off = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
			char fragile[24];
			if (Planned.Catch || (off > 0.002f && Every(PlanLog, 100)))
				MESSAGE_INFO("[headsurf] plan check: cmd %u starts %.5f u from cmd %u's trial end (%.5f %.5f %.5f), velocity off %.3f %.3f %.3f, %s, fragile %s, ping %d ms",
					pCommand->CommandNumber, off, Planned.Command, d.x, d.y, d.z, dv.x, dv.y, dv.z, Planned.Catch ? "that cmd was a catch" : "approach",
					FragileText(Planned.Fragile, fragile), Ping(pController));
			if (Planned.Catch && Planned.Fragile >= 0)
				++FragileSeen[(off > 0.002f ? 2 : 0) + (Planned.Fragile ? 1 : 0)];
			// 12-10 log11: same place, fall speed (vz -18.7 for the trial's -6.25): the drop shows one cmd later
			if (Planned.Catch && off <= 0.002f && std::fabs(dv.x) + std::fabs(dv.y) + std::fabs(dv.z) > 0.05f)
			{
				MESSAGE_INFO("[headsurf] catch kept its place, not its speed: velocity off %.4f %.4f %.4f", dv.x, dv.y, dv.z);
				BoundaryPending = Planned.Command;
			}

			// A dropped catch at 0 corrections (12-09 nuke clip: 19 of 1937): the game's run of the pass-1 cmd (Prediction::TrialEndOf,
			// same start) against the trial tells a sent cmd unlike the trial from a start / run the game had otherwise.
			if (Planned.Catch && off > 0.002f)
			{
				const bool post = Planned.SentRerunValid;
				const Vector3D p = post ? Planned.SentRerun - Planned.Origin : Vector3D(NAN, NAN, NAN);
				MESSAGE_INFO("[headsurf] catch dropped: trial start %.6f %.6f %.6f v %.4f %.4f %.4f -> end %.6f %.6f %.6f; our pass-1 rerun ends %.6f %.6f %.6f off (%s), the game's next start %.6f %.6f %.6f v %.4f %.4f %.4f",
					Planned.Start.x, Planned.Start.y, Planned.Start.z, Planned.StartVelocity.x, Planned.StartVelocity.y, Planned.StartVelocity.z,
					Planned.Origin.x, Planned.Origin.y, Planned.Origin.z, p.x, p.y, p.z, post ? "same cmd" : "no rerun of that cmd",
					search.Origin.x, search.Origin.y, search.Origin.z, search.Velocity.x, search.Velocity.y, search.Velocity.z);
				BoundaryPending = Planned.Command;
				if (strcmp(Planned.Exact, Planned.Sent) != 0)
					MESSAGE_INFO("[headsurf] catch dropped, cmd unlike its trial:\n  trial %s\n  sent  %s", Planned.Exact, Planned.Sent[0] ? Planned.Sent : "(never seen leaving)");
				else
					MESSAGE_INFO("[headsurf] catch dropped, cmd sent bit for bit as its trial ran it");

				// 12-13: the velocity off is n ticks of free fall, so the server's first unheld cmd is n back (online 2692 / 9712 / 15343)
				const int fell = static_cast<int>(std::lround(-dv.z / (2.f * search.HalfFall)));
				if (fell >= 1 && fell < 32)
				{
					const uint32_t first = Planned.Command + 1 - static_cast<uint32_t>(fell);
					const PlanCheck& row = PlanRing[first % 32];
					const int substitute = Prediction::RanAsSubstitute(first);
					if (row.Command == first)
						MESSAGE_INFO("[headsurf] server fell at cmd %u (%d before this one saw it): %s, trial start %.6f %.6f %.6f v %.4f %.4f %.4f -> end %.6f %.6f %.6f, fragile %s, sent %s, the server ran %s\n  steps %s",
							first, fell, row.Catch ? "a catch" : "an approach", row.Start.x, row.Start.y, row.Start.z, row.StartVelocity.x, row.StartVelocity.y, row.StartVelocity.z,
							row.Origin.x, row.Origin.y, row.Origin.z, FragileText(row.Fragile, fragile),
							!row.Sent[0] ? "never seen leaving" : strcmp(row.Exact, row.Sent) ? "UNLIKE its trial" : "bit for bit as its trial ran it",
							substitute > 0 ? "a SUBSTITUTE (late: our steps never ran)" : substitute == 0 ? "our cmd" : "(not acked yet)", row.Steps);
					else
						MESSAGE_INFO("[headsurf] server fell at cmd %u (%d before this one saw it): hs planned no cmd there", first, fell);
				}
			}
		}
		SearchStart = search.Origin;
		SearchStartVelocity = search.Velocity;

		State.StartForward = startForward;
		State.StartLeft = startLeft;
		search.Ducked = startDucked;
		search.DuckHeld = duckHeld;

		if (startFlags & FL_ONGROUND)
		{
			Abort("landed");
			return;
		}

		PlayerHull(pawn, search.Services, search.Mins, search.Maxs);
		search.ProbeVelocity = Vector3D(search.Velocity.x, search.Velocity.y, search.Velocity.z - search.HalfFall);

		search.Gravity = search.HalfFall * 128.f;

		// ---- what is around the hull ----
		ProbeAround(search);

		RunState& run = State.Run;
		search.Engaged = run.Holding || run.Recovering;

		bool walls = true;
		if (!kick && !search.Engaged && run.Live < 1)
			walls = TextureBugHitAt != 0 && GetTickCount64() - TextureBugHitAt < 300;

		if (search.PlaneCount == 0 && search.Stuck > 0)
		{
			Plane& plane = search.Planes[search.PlaneCount++];
			plane.Normal = Vector3D(0.f, 0.f, -1.f);
			plane.Point = search.Origin;
			plane.Kind = 2;
		}

		for (int i = 0; i < search.PlaneCount; ++i)
		{
			const Plane& plane = search.Planes[i];
			if (plane.Kind == 0 && !walls && !(search.ProbeVelocity.z < search.HalfFall * -1.3f))
				continue;

			if (!search.pPlane || (search.pPlane->Kind != 2 && (plane.Kind == 2 || (plane.Kind == 1 && search.pPlane->Kind != 1))))
				search.pPlane = &plane;

			const float flat = std::hypot(plane.Normal.x, plane.Normal.y);
			if (flat < 0.001f)
				continue;

			bool known = false;
			for (int j = 0; j < search.WallCount; ++j)
			{
				const float other = std::hypot(search.Walls[j].x, search.Walls[j].y);
				known = known || flat * other * 0.99f < plane.Normal.x * search.Walls[j].x + plane.Normal.y * search.Walls[j].y;
			}

			if (search.WallCount < 2 && !known)
				search.Walls[search.WallCount++] = plane.Normal;
		}

		// where the run goes
		if (run.HaveHeading)
		{
			search.HeadingX = run.HeadingX;
			search.HeadingY = run.HeadingY;
		}
		else if (Length2D(search.Velocity) > 20.f)
		{
			search.HeadingX = search.Velocity.x;
			search.HeadingY = search.Velocity.y;
		}

		search.HeadingSquared = search.HeadingX * search.HeadingX + search.HeadingY * search.HeadingY;
		if (search.HeadingSquared > 1e-06f)
		{
			const float length = std::sqrt(search.HeadingSquared);
			search.HeadingX /= length;
			search.HeadingY /= length;
		}

		search.RefYaw = (search.Engaged && Finite(State.Move.Yaw)) ? State.Move.Yaw : pre.ViewAngles.y;

		// the lips need no plane next to the hull: the wall is known from its mesh
		if (!search.pPlane)
		{
			if (!search.Save.Save(pCommand, pre.ViewAngles.y))
				return;

			if (SearchRail(search))
			{
				HeadSurfActive = State.Active;
				return;
			}
		}

		if (!search.pPlane)
		{
			if(wallbug_acquisition_work)wallbug_acquisition_work->acquisition_reason=
                wallbug_acquisition_work->probe_failures?"HeadSurf acquisition probe queries failed":
                search.PlaneCount?"HeadSurf probed geometry; no eligible contact plane or rail":"HeadSurf found no nearby contact plane or verified rail";
			if (Every(NoPlaneLog, 1000))
				MESSAGE_INFO("[headsurf] airborne at z %.1f, vz %.1f, %.0f u/s, %s: %d plane(s) probed within reach, none usable (%s)",
					search.Origin.z, search.Velocity.z, Length2D(search.Velocity), search.Ducked ? "ducked" : "standing", search.PlaneCount,
					search.PlaneCount == 0 ? "nothing within 1.5 below / 0.75 beside / 1.5 above the hull (+9 when ducked)" : "walls only while falling or holding");

			if (search.Engaged || run.Live > 0)
			{
				for (int i = 0; i < search.NormalCount; ++i)
					MESSAGE_INFO("[headsurf] live hold, plane met by the probes: normal %.4f %.4f %.4f", search.Normals[i].x, search.Normals[i].y, search.Normals[i].z);
			}

			if (!search.Save.Save(pCommand, pre.ViewAngles.y))
				return;

			if (!MovementLock(search, "no plane in reach this tick"))
				EndRun(search.Engaged ? "no plane left to lean on" : "no plane in reach");

			HeadSurfActive = State.Active;
			return;
		}

		if (!search.Save.Save(pCommand, pre.ViewAngles.y))
			return;

		if (!SearchRail(search) && !SurfLip(search) && !search.ReleaseForTravel)
		{
			// slopes / ceilings / wall seams are the hs key's: glue alone would surf them and never brake
			if (HeadSurfKeyHeld())
				SurfPlane(search);
			else
				EndRun("no lip, surf glue alone");
		}

		HeadSurfActive = State.Active;
	}

	// checkpoint: an unselected advanced search leaves no trace in the head surf
	struct HeadCheckpoint
	{
		HeadSurfState state; RailRun surf; decltype(RailCommand) rail;
		bool steered{}, observed{}, caught{}, active{}, last_caught{};
		ULONGLONG coming_off{}; int64_t root_command{}; double approach{}; int surf_caught{}, surf_commands{};
		PlanCheck planned;
	} HeadBefore;
	bool HeadStaged = false;
	void stage_head()
	{
		HeadBefore = { State, Surf, RailCommand, Steered, ObservedHeadCatch, HeadPlanCatch, HeadSurfActive, LastLipCaught, ComingOff,
			RootCommand, LastLipApproach, SurfCaught, SurfCommands, Planned };
		HeadStaged = true;
		RunEndedSinceStage = false;
	}
	void resolve_head(bool selected)
	{
		if (!HeadStaged)
			return;
		HeadStaged = false;
		if (selected)
			return;
		// what the player really did (FollowLive) and what was already logged stay: rolling them back replayed the hit
		// sound / detection and the "on" lines every cmd the seam owned
		const RunState seen = State.Run;
		const RailRun ended = Surf;
		State = HeadBefore.state; Surf = HeadBefore.surf; RailCommand = HeadBefore.rail; Steered = HeadBefore.steered;
		ObservedHeadCatch = HeadBefore.observed; HeadPlanCatch = HeadBefore.caught; HeadSurfActive = HeadBefore.active; LastLipCaught = HeadBefore.last_caught;
		ComingOff = HeadBefore.coming_off; RootCommand = HeadBefore.root_command; LastLipApproach = HeadBefore.approach;
		SurfCaught = HeadBefore.surf_caught; SurfCommands = HeadBefore.surf_commands; Planned = HeadBefore.planned;
		RunState& run = State.Run;
		run.Live = seen.Live; run.HaveLast = seen.HaveLast; run.LastProcessed = seen.LastProcessed; run.LastOrigin = seen.LastOrigin;
		run.LastVelocity = seen.LastVelocity; run.LastDucked = seen.LastDucked; run.HitLogged = seen.HitLogged;
		run.LiveHeld = seen.LiveHeld; run.LiveMost = seen.LiveMost;
		// a run the search ended stays ended: rolled back, it ended again every cmd the seam owned (log 19:12 "game held 0" x157)
		if (RunEndedSinceStage)
		{
			run = seen;
			Surf = ended;
		}
	}

	// advanced head surf = the head surf and a texturebug seam solver both search the cmd
	// inside one cpu allowance, the better validated result (catch / continuation) is published
	struct AdvancedState
	{
		edgesurf_search::Budget budget;
		int64_t command = -1;
		edgesurf_search::Controller owner = edgesurf_search::Controller::none, logged = edgesurf_search::Controller::none;
		int64_t preferred_command = -1;
		edgesurf_search::Controller preferred = edgesurf_search::Controller::none;
		int preferred_quality = 0;
		ULONGLONG log = 0;
		bool active = false;
	} Advanced;
	int64_t SeamCommand = -1;   // the seam solver's cmd: WriteHeadSurf replays it

	void ResetAdvanced()
	{
		SeamCommand = -1;
		if (!Advanced.active)
			return;
		Advanced = {};
		movement::texturebug::reset_edgesurf();
	}

	void HeadSurf(CUserCmd* pCommand, const PreState& pre)
	{
		struct NoteRide { uint32_t Command; ~NoteRide() { if (HeadSurfActive && Surf.Active) SurfGlueVars::HeadRideCommand = Command; } } noteRide{ pCommand ? pCommand->CommandNumber : 0 };
		using edgesurf_search::Controller;
		namespace tb = movement::texturebug;
		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		CCSPlayerController* pController = Globals::LocalPlayerController;
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
		const uintptr_t services = pPawn ? Read<uintptr_t>(pawn, Field("C_BasePlayerPawn", "m_pMovementServices"), 0) : 0;
		// later passes of the cmd keep the first one's answer (its plan already turned the heading)
		if (const int64_t command = pCommand ? static_cast<int64_t>(pCommand->CommandNumber) : -1; command != TurnCommand)
		{
			TurnCommand = command;
			TurnNow = TurnWanted(pre);
		}
		// not under surf glue / a change of direction: the seam solver does not brake
		const bool advanced = Variables::Misc::HeadSurfAdvanced && Variables::Misc::HeadSurf && Variables::Misc::HeadSurfKey.IsActive() && !SurfGlueVars::Held() && !TurnNow && pCommand &&
			pCommand->CSGOUserCmd.BaseUserCmd && pController && services && pPawn->IsEntityAlive() && !EdgeBugActive && !EdgeSkipActive && !PixelSurfActive && !RiseBugActive && !TextureBugActive;
		if (!advanced)
		{
			ResetAdvanced();
			HeadSurfSearch(pCommand, pre);
			return;
		}

		Advanced.active = true;
		const int64_t number = static_cast<int64_t>(pCommand->CommandNumber);

		// later CreateMove pass of the same cmd: the first pass's pick again, no new search
		if (number == Advanced.command)
		{
			if (Advanced.owner == Controller::head)
				HeadSurfSearch(pCommand, pre);
			else if (Advanced.owner == Controller::texture)
				HeadSurfActive = tb::replay_edgesurf(pCommand);
			return;
		}

		Advanced.command = number;
		Advanced.owner = Controller::none;
		SeamCommand = -1;
		const unsigned actor = static_cast<unsigned>(pawn ^ (pawn >> 32));
		const unsigned sequence = pCommand->CommandNumber;
		Advanced.budget.begin(actor, sequence, std::clamp(static_cast<double>(Variables::Misc::HeadSurfAdvancedMs), 1.0, 50.0));

		// head first unless the seam rides: the seam burns its whole allowance, so seam-first (odd) cmds left the head ~1 ms
		// (log 21:28: 24 head misses "time budget cut", class A runs lost the hold cmd after the catch)
		Controller warm = Controller::head;
		if (Advanced.preferred_command + 1 == number && Advanced.preferred_quality >= 2 && Advanced.preferred == Controller::texture &&
			tb::edgesurf_continuation(actor, sequence))
			warm = Controller::texture;

		CommandSave original, headCommand;
		if (!original.Save(pCommand, pre.ViewAngles.y))
		{
			ResetAdvanced();
			HeadSurfSearch(pCommand, pre);
			return;
		}

		edgesurf_search::Candidate head{}, seam{};
		bool headSearched = false, seamSearched = false, seamHit = false;
		double headMs = 0.0, seamMs = 0.0;
		const auto searchHead = [&](double allowance)
		{
			headSearched = true;
			// the look around first: HeadSurfSearch starts its own clock after it, the allowance did not (12-10 log: rides ended
			// "rail out of time ... 0 tries" with 2.5..5 ms of it gone before the search)
			if (Variables::Misc::HeadSurf)
				ScanLips(pCommand);
			const double began = AirModel::Clock();
			stage_head();
			HeadSearchLimit = allowance;
			HeadSearchDeadline = allowance < 1e29 ? began + allowance : 1e30;
			original.Restore(pCommand);
			HeadSurfSearch(pCommand, pre);
			HeadSearchLimit = HeadSearchDeadline = 1e30;
			const bool owns = HeadSurfActive && State.Active && State.Command == pCommand->CommandNumber;
			if (owns)
				headCommand.Save(pCommand, pre.ViewAngles.y);
			original.Restore(pCommand);
			head = { owns, HeadPlanCatch && ObservedHeadCatch ? 3 : HeadPlanCatch ? 2 : 1, HeadPlanCatch ? 0 : (std::numeric_limits<int>::max)() };
			headMs = AirModel::Clock() - began;
			return head;
		};
		const auto searchSeam = [&](double allowance)
		{
			seamSearched = true;
			const double began = AirModel::Clock();
			tb::stage_edgesurf();
			original.Restore(pCommand);
			const auto found = tb::solve_edgesurf(pCommand, pPawn, reinterpret_cast<void*>(services), pController, actor, sequence, allowance, Variables::Misc::HeadSurfReverseBrake);
			original.Restore(pCommand);
			seamHit = found.hit;
			seam = { found.owns && !found.fault, found.holding && found.quality >= 2 ? 3 : found.quality >= 2 ? 2 : 1,
				found.quality >= 2 ? found.catch_in : (std::numeric_limits<int>::max)() };
			seamMs = AirModel::Clock() - began;
			return seam;
		};

		Controller owner = edgesurf_search::choose(true, Advanced.budget, warm, searchHead, searchSeam, [] { return AirModel::Clock(); });
		original.Restore(pCommand);
		if (owner == Controller::head)
			headCommand.Restore(pCommand);
		else if (owner == Controller::texture && !tb::replay_edgesurf(pCommand))
			owner = Controller::none;
		resolve_head(owner == Controller::head);
		tb::resolve_edgesurf(owner == Controller::texture);
		if (owner == Controller::texture)
		{
			HeadSurfActive = true;
			SeamCommand = number;
			if (seamHit)
				TextureBugHitAt = GetTickCount64();
		}
		else if (owner == Controller::none)
			HeadSurfActive = false;

		Advanced.owner = owner;
		if (owner != Controller::none)
		{
			Advanced.preferred_command = number;
			Advanced.preferred = owner;
			Advanced.preferred_quality = owner == Controller::head ? head.quality : seam.quality;
		}

		const auto name = [](Controller c) { return c == Controller::head ? "head surf" : c == Controller::texture ? "seam" : "none"; };
		if (owner != Advanced.logged || (owner != Controller::none && Every(Advanced.log, 1000)))
		{
			Advanced.logged = owner;
			MESSAGE_INFO("[headsurf] advanced: head %s q%d %.2f ms, seam %s q%d %.2f ms, %.1f of %.1f ms used, warm %s -> %s", headSearched ? (head.owns ? "owns" : "no") : "-",
				head.quality, headMs, seamSearched ? (seam.owns ? "owns" : "no") : "-", seam.quality, seamMs, Advanced.budget.used, Advanced.budget.limit, name(warm), name(owner));
		}
	}

	// the plan once more, as the last thing that touches the cmd (see WriteRiseBug). True: this cmd is the head surf's.
	bool WriteHeadSurf(CUserCmd* pCommand)
	{
		if (SeamCommand >= 0 && SeamCommand == static_cast<int64_t>(pCommand->CommandNumber) && HeadSurfActive && Variables::Misc::HeadSurf)
		{
			// a failed replay restores the cmd to the first pass's seam write: keep it whole, nothing else writes over it
			movement::texturebug::replay_edgesurf(pCommand);
			MoveRebuiltCommand = pCommand->CommandNumber;
			return true;
		}

		if (!HeadSurfActive || !State.Active || State.Command != pCommand->CommandNumber)
			return false;

		// A later pass carries the mouse and keys moved since the first: the view, walk and jump go out as the trial ran them (the
		// pitch too: the wish direction is cut from the full angles, a float apart = a catch apart). Freelook drops lived here.
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		if (pBase->ViewAngles && Finite(State.ViewPitch))
		{
			*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pBase->ViewAngles) + 0x10) |= 1;
			pBase->ViewAngles->Angle.x = State.ViewPitch;
		}
		Apply(pCommand, State.StartForward, State.StartLeft, State.ViewYaw, State.Written, State.WrittenCut, State.WrittenDuckHeld);
		constexpr uint64_t FIRST = IN_JUMP | IN_SPRINT;
		pCommand->ButtonState.Value = (pCommand->ButtonState.Value & ~FIRST) | (State.FirstButtons[0] & FIRST);
		pCommand->ButtonState.ValueChanged = (pCommand->ButtonState.ValueChanged & ~FIRST) | (State.FirstButtons[1] & FIRST);
		pCommand->ButtonState.ValueScroll = (pCommand->ButtonState.ValueScroll & ~FIRST) | (State.FirstButtons[2] & FIRST);
		SyncButtons(pCommand);
		MoveRebuiltCommand = pCommand->CommandNumber;

		if (Planned.Command == pCommand->CommandNumber && Planned.DiffLogged != pCommand->CommandNumber)
		{
			char out[sizeof(Planned.Steps)];
			StepSignature(pCommand, out, sizeof(out));
			if (strcmp(out, Planned.Steps) != 0)
			{
				Planned.DiffLogged = pCommand->CommandNumber;
				MESSAGE_INFO("[headsurf] cmd %u goes out unlike its trial (%s):\n  trial %s\n  sent  %s", pCommand->CommandNumber, Planned.Catch ? "catch" : "approach", Planned.Steps, out);
			}
		}
		return true;
	}

	// A weapon switch changes the max speed, so the air accel, under a cmd whose trial ran with the old one (the server takes the
	// switch, the trial only the move): the catch is lost. It waits for the first cmd the head surf does not own.
	void HeadSurfWeapon(CUserCmd* pCommand)
	{
		static int waiting = 0;
		CBaseUserCmdPB* pBase = pCommand ? pCommand->CSGOUserCmd.BaseUserCmd : nullptr;
		if (!pBase)
			return;

		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		const bool owned = HeadSurfActive && pPawn && pPawn->IsEntityAlive();
		if (owned && pBase->WeaponSelect)
		{
			if (pBase->WeaponSelect != waiting)
				MESSAGE_INFO("[headsurf] weapon switch (%d) waits for the run to end", pBase->WeaponSelect);
			waiting = pBase->WeaponSelect;
			pBase->WeaponSelect = 0;
		}
		else if (!owned && waiting)
		{
			if (!pBase->WeaponSelect && pPawn && pPawn->IsEntityAlive())
			{
				pBase->SetBits(BASE_BITS_WEAPONSELECT);
				pBase->WeaponSelect = waiting;
			}
			waiting = 0;
		}
	}

	// Movement::NoteSent: the head surf's planned cmd as it leaves (after lua, prediction, grenade aim)
	void HeadSurfNoteSent(CUserCmd* pCommand)
	{
		if (!pCommand || Planned.Command != pCommand->CommandNumber)
			return;
		ExactSignature(pCommand, Planned.Sent, sizeof(Planned.Sent));
		Planned.SentRerunValid = Prediction::TrialEndOf(pCommand->CommandNumber, Planned.SentRerun);
		PlanRing[Planned.Command % 32] = Planned;
	}

	void DrawHeadSurf()
	{
		if (!Variables::Misc::HeadSurf)
			return;

		if (Variables::Misc::HeadSurfLines)
			HeadLips::Draw();

		// the simple picture is the lines alone
		if (!Variables::Misc::HeadSurfVisualise || Variables::Misc::HeadSurfSimple || GetTickCount64() >= State.DrawUntil)
			return;

		const Colors color = State.ShownHit ? Colors(255, 210, 60, 255) : Colors(91, 214, 128, 255);

		const float feetZ = State.Feet.z + 0.1f;
		const float x = State.Feet.x, y = State.Feet.y;
		const Vector3D corners[4] = {
			Vector3D(x - State.HalfX, y - State.HalfY, feetZ), Vector3D(x + State.HalfX, y - State.HalfY, feetZ),
			Vector3D(x + State.HalfX, y + State.HalfY, feetZ), Vector3D(x - State.HalfX, y + State.HalfY, feetZ) };
		for (int i = 0; i < 4; ++i)
			DrawWorldLine(corners[i], corners[(i + 1) & 3], color, 1.5f);

		const Vector3D& n = State.PlaneNormal;
		const float squared = n.x * n.x + n.y * n.y + n.z * n.z;
		if (squared > 1e-06f)
		{
			const float scale = 12.f / std::sqrt(squared);
			const Vector3D& p = State.PlanePoint;
			DrawWorldLine(p, Vector3D(p.x + n.x * scale, p.y + n.y * scale, p.z + n.z * scale), color, 1.5f);
		}

		const float speed = Length2D(State.Velocity);
		if (speed > 5.f)
			DrawWorldArrow(Vector3D(x, y, feetZ + 0.4f), Vector3D(State.Velocity.x / speed, State.Velocity.y / speed, 0.f), std::clamp(speed * 0.08f, 16.f, 64.f), color);
	}
}

// the AirStuck head surf wallbug (acquisition through HeadSurf, braking continuation trials)
namespace
{
head_wallbug::Controller wallbug_controller;
Vector3D wallbug_normal;
head_wallbug::Input wallbug_written;
float wallbug_forward{},wallbug_left{};
unsigned wallbug_written_command{};
bool wallbug_written_valid{};

head_wallbug::Frame WallbugFrame(C_CSPlayerPawn* pawn,uintptr_t services)
{
    head_wallbug::Frame frame;
    TrialResult state;
    frame.valid=ReadAfter(pawn,services,state);
    frame.origin={state.Origin.x,state.Origin.y,state.Origin.z};
    frame.velocity={state.Velocity.x,state.Velocity.y,state.Velocity.z};
    frame.ground=state.Landed;frame.jump=state.JumpTick;
    frame.duck=Read<float>(services,Field("CCSPlayer_MovementServices","m_flDuckAmount"),NAN);
    const auto collision_offset=Field("C_BaseModelEntity","m_Collision");
    const auto collision=collision_offset?reinterpret_cast<uintptr_t>(pawn)+collision_offset:0;
    const auto raw_mins=Read<Vector3D>(collision,Field("CCollisionProperty","m_vecMins"),Vector3D(NAN,NAN,NAN));
    const auto raw_maxs=Read<Vector3D>(collision,Field("CCollisionProperty","m_vecMaxs"),Vector3D(NAN,NAN,NAN));
    frame.valid&=collision!=0&&Finite(raw_mins)&&Finite(raw_maxs)&&Field("CCSPlayer_MovementServices","m_bDucked")!=0;
    Vector3D mins,maxs;PlayerHull(reinterpret_cast<uintptr_t>(pawn),services,mins,maxs);
    frame.mins={mins.x,mins.y,mins.z};frame.maxs={maxs.x,maxs.y,maxs.z};
    return frame;
}
HeadPlan WallbugPlan(const head_wallbug::Input& input)
{
    HeadPlan plan;plan.Yaw=input.yaw;plan.Left=input.left;plan.CutTurn=input.turn;
    plan.Press=input.press;plan.Release=input.release;return plan;
}
head_wallbug::Input WallbugInput(const HeadPlan& plan,float cut,bool duck)
{return {plan.Yaw,plan.Left,plan.CutTurn,cut,plan.Press,plan.Release,duck};}
head_wallbug::ContactCheck WallbugContacts(const head_wallbug::Frame& frame,const Vector3D& normal)
{
    head_wallbug::ContactCheck out;
    if(!head_wallbug::finite(frame))return out;
    const Vector3D at(frame.origin[0],frame.origin[1],frame.origin[2]);
    const Vector3D mins(frame.mins[0],frame.mins[1],frame.mins[2]);
    const Vector3D maxs(frame.maxs[0],frame.maxs[1],frame.maxs[2]);
    const Vector3D sole_max(maxs.x,maxs.y,(std::min)(maxs.z,mins.z+.125f));
    CGameTrace floor,contact;
    out.floor_query=TraceHull("wallbug sole",at,Vector3D(at.x,at.y,at.z-.125f),mins,sole_max,floor);
    const Vector3D outside(at.x+normal.x*.25f,at.y+normal.y*.25f,at.z+normal.z*.25f);
    const Vector3D inside(at.x-normal.x*.125f,at.y-normal.y*.125f,at.z-normal.z*.125f);
    out.contact_query=TraceHull("wallbug contact",outside,inside,mins,maxs,contact);
    out.floor_start=StartSolid(floor);out.contact_start=StartSolid(contact);
    out.normal_alignment=contact.Normal.x*normal.x+contact.Normal.y*normal.y+contact.Normal.z*normal.z;
    out.clear=out.floor_query&&!out.floor_start&&!(floor.Fraction<1&&floor.Normal.z>=StandableNormal());
    out.contact=out.contact_query&&!out.contact_start&&contact.Fraction<1&&out.normal_alignment>.5f;
    return out;
}
}
namespace AirStuckCore
{
void reset_air_stuck_head(){wallbug_controller.reset();wallbug_normal={};wallbug_written_valid=false;}
void scan_air_stuck_lips(CUserCmd* cmd)
{
    if(!cmd)return;
    const bool lines=Variables::Misc::HeadSurfLines;
    if(!Variables::Misc::HeadSurf)Variables::Misc::HeadSurfLines=false;
    ScanLips(cmd);
    Variables::Misc::HeadSurfLines=lines;
}
bool write_air_stuck_head(CUserCmd* cmd)
{
    auto* base=cmd?cmd->CSGOUserCmd.BaseUserCmd:nullptr;
    if(!wallbug_written_valid||!cmd||cmd->CommandNumber!=wallbug_written_command||!base||!base->ViewAngles)return false;
    Apply(cmd,wallbug_forward,wallbug_left,base->ViewAngles->Angle.y,WallbugPlan(wallbug_written),wallbug_written.cut,wallbug_written.duck_held);return true;
}
void plan_air_stuck_head(CUserCmd* cmd,const MovementInternal::PreState& pre,unsigned actor,head_wallbug::Work& work)
{
    using namespace MovementInternal;
    auto* pawn=Globals::LocalPlayerPawn;auto* controller=Globals::LocalPlayerController;
    const auto services=Read<uintptr_t>(reinterpret_cast<uintptr_t>(pawn),Field("C_BasePlayerPawn","m_pMovementServices"),0);
    if(!cmd||!pawn||!controller||!services){work.reason="HeadSurf Wallbug native context missing";return;}
    struct StateScope {
        HeadSurfState state=State;RailRun surf=Surf;
        bool plan_catch=HeadPlanCatch;
        decltype(RailCommand) rail=RailCommand;
        bool steered=Steered,announced=Announced,observed=ObservedHeadCatch;
        bool head=HeadSurfActive,rise=RiseBugActive,edge=EdgeBugActive,pixel=PixelSurfActive,texture=TextureBugActive;
        ULONGLONG coming=ComingOff,texture_hit=TextureBugHitAt,rail_log=RailLog,no_plane=NoPlaneLog,lip_log=LipLog,surf_log=SurfLog,nothing=NothingLog;
        ULONGLONG face_log=FaceLog,phase_log=PhaseLog;int64_t root_command=RootCommand;
        head_wallbug::Work* acquisition=wallbug_acquisition_work;
        uint32_t scanned=ScannedCommand;int64_t ended=EndLoggedCommand;
        double approach=LastLipApproach;bool caught=LastLipCaught;int catches=SurfCaught,commands=SurfCommands;
        ~StateScope(){State=state;Surf=surf;RailCommand=rail;HeadPlanCatch=plan_catch;Steered=steered;Announced=announced;ObservedHeadCatch=observed;
            HeadSurfActive=head;RiseBugActive=rise;EdgeBugActive=edge;PixelSurfActive=pixel;TextureBugActive=texture;
            ComingOff=coming;TextureBugHitAt=texture_hit;wallbug_acquisition_work=acquisition;
            RailLog=rail_log;NoPlaneLog=no_plane;LipLog=lip_log;SurfLog=surf_log;NothingLog=nothing;
            FaceLog=face_log;PhaseLog=phase_log;RootCommand=root_command;
            ScannedCommand=scanned;EndLoggedCommand=ended;LastLipApproach=approach;LastLipCaught=caught;SurfCaught=catches;SurfCommands=commands;}
    } scope;
    CommandSave original;if(!original.Save(cmd,pre.ViewAngles.y)){work.reason="HeadSurf Wallbug command unavailable";return;}
    // the native root is the command start (CommandStart) after the commands the game has not predicted yet
    std::vector<CUserCmd*> before;head_wallbug::Frame root;
    if(!RunCommandTrial::Unpredicted(controller,pawn,cmd,before)||
       !RunCommandTrial::CommandStart(controller,pawn,cmd,[&]{root=WallbugFrame(pawn,services);})){work.reason="HeadSurf Wallbug command start unavailable";return;}
    const auto number=cmd->CommandNumber;
    const float gravity=Gravity()*Read<float>(reinterpret_cast<uintptr_t>(pawn),Field("C_BaseEntity","m_flActualGravityScale"),1.f);
    if(!std::isfinite(gravity)||gravity<=0){work.reason="HeadSurf Wallbug gravity unavailable";return;}
    auto acquire=[&](head_wallbug::Input& input) {
        if(!rise_acquisition_budget())return false;
        work.acquisition_reason="HeadSurf acquisition produced no command";wallbug_acquisition_work=&work;
        State={};Surf={};RailCommand.reset();EndLoggedCommand=-1;Announced=true;RootCommand=-1;
        ComingOff=TextureBugHitAt=0;
        HeadSurfActive=RiseBugActive=EdgeBugActive=PixelSurfActive=TextureBugActive=false;
        {
            struct AcquisitionPhase {AcquisitionPhase(){head_acquisition_phase(true);}~AcquisitionPhase(){head_acquisition_phase(false);}} phase;
            original.Restore(cmd);HeadSurfSearch(cmd,pre);
        }
        wallbug_acquisition_work=scope.acquisition;
        if(!State.Active)return false;
        if(!Finite(State.PlaneNormal)||std::hypot(State.PlaneNormal.x,State.PlaneNormal.y,State.PlaneNormal.z)<.5f){work.acquisition_reason="HeadSurf proposal has no usable contact normal";return false;}
        work.source_holding=State.Run.Holding;work.source_contact=State.Run.Contact.valid;
        work.acquisition_reason=work.source_holding?"Source native hold proposed":work.source_contact?
            "Source approach to known lip proposed":"Source HeadSurf movement command proposed";
        input=WallbugInput(State.Written,State.WrittenCut,State.WrittenDuckHeld);
        wallbug_normal=State.PlaneNormal;
        return true;
    };
    auto evaluate=[&](const head_wallbug::Input& first,unsigned prefix,float pressure,head_wallbug::Path& path) {
        if(!rise_acquisition_budget()||!AirStuckCore::Ready())return false;
        const auto normal_length=std::hypot(wallbug_normal.x,wallbug_normal.y,wallbug_normal.z);
        if(!Finite(normal_length)||normal_length<.5f)return false;
        const Vector3D normal(wallbug_normal.x/normal_length,wallbug_normal.y/normal_length,wallbug_normal.z/normal_length);
        const unsigned count=path.acquisition_only?prefix:prefix==2?5:4;
        auto previous=root;bool valid=true;
        auto input=first;
        auto apply=[&](unsigned tick) {
            if(!rise_acquisition_budget())return false;
            original.Restore(cmd);cmd->CommandNumber=number+tick;
            if(tick==0&&prefix)input=first;
            else if(tick==1&&prefix==2){input=first;input.press=false;input.release=true;input.cut=0;}
            else {
                double wish,half_accel;AirMove(services,wish,half_accel);
                const double acceleration=half_accel*2;
                if(!std::isfinite(acceleration)||acceleration<=0)return false;
                const double flat=std::hypot(normal.x,normal.y);
                double nx=flat>1e-6?normal.x/flat:0.,ny=flat>1e-6?normal.y/flat:0.;
                const double into=-(previous.velocity[0]*nx+previous.velocity[1]*ny);
                const double along=-previous.velocity[0]*ny+previous.velocity[1]*nx;
                const double inward=flat>1e-6?std::clamp(-into/acceleration+pressure,-1.,1.):0.;
                const double tangent=std::clamp(-along/acceleration,-std::sqrt((std::max)(0.,1.-inward*inward)),std::sqrt((std::max)(0.,1.-inward*inward)));
                double x=-nx*inward-ny*tangent,y=-ny*inward+nx*tangent;
                if(flat<=1e-6){x=-previous.velocity[0]/acceleration;y=-previous.velocity[1]/acceleration;}
                const auto plan=MakePlan(x,y,pre.ViewAngles.y,float((std::min)(std::hypot(x,y),1.)));
                input=WallbugInput(HeadPlan{},0,previous.duck>.5f);
                input.yaw=plan.Yaw;input.left=plan.Left;input.release=previous.duck<=.5f;
            }
            const float forward=Read<float>(services,Field("CPlayer_MovementServices","m_flCmdForwardMove"),NAN);
            const float left=Read<float>(services,Field("CPlayer_MovementServices","m_flCmdLeftMove"),NAN);
            if(!Finite(forward)||!Finite(left))return false;
            Apply(cmd,forward,left,pre.ViewAngles.y,WallbugPlan(input),input.cut,input.duck_held);
            path.inputs[tick]=input;return true;
        };
        if(!apply(0))return false;
        const auto ran=AirStuckCore::Run(controller,pawn,cmd,before,int(count),[&](int tick) {
            const unsigned index=unsigned(tick-1);
            auto frame=WallbugFrame(pawn,services);path.frames[index]=frame;
            const auto geometry=WallbugContacts(frame,normal);
            path.clear[index]=geometry.clear;path.contact[index]=geometry.contact;
            path.supported[index]=head_wallbug::vertical_support(previous,frame,gravity);
            const unsigned mask=unsigned(!head_wallbug::finite(frame))|unsigned(frame.ground)<<1|unsigned(frame.jump!=root.jump)<<2|
                unsigned(!geometry.floor_query)<<3|unsigned(!geometry.clear)<<4|unsigned(!geometry.contact_query)<<5|unsigned(!rise_acquisition_budget())<<6;
            path.count=index+1;previous=frame;
            valid=mask==0;
            if(!valid||tick==int(count))return true;
            if(!apply(unsigned(tick))){valid=false;return true;}
            return false;
        },true);
        cmd->CommandNumber=number;original.Restore(cmd);
        return valid&&ran==int(count)&&path.count==count;
    };
    wallbug_written_valid=false;
    const bool owns=wallbug_controller.run(actor,number,root,work,acquire,evaluate);
    work.normal={wallbug_normal.x,wallbug_normal.y,wallbug_normal.z};
    cmd->CommandNumber=number;original.Restore(cmd);
    if(owns) {
        const auto& first=wallbug_controller.route().inputs[0];
        const float forward=Read<float>(services,Field("CPlayer_MovementServices","m_flCmdForwardMove"),NAN);
        const float left=Read<float>(services,Field("CPlayer_MovementServices","m_flCmdLeftMove"),NAN);
        if(!Finite(forward)||!Finite(left)){work.owns=false;work.reason="HeadSurf Wallbug publication opening unavailable";return;}
        Apply(cmd,forward,left,pre.ViewAngles.y,WallbugPlan(first),first.cut,first.duck_held);
        wallbug_written=first;wallbug_forward=forward;wallbug_left=left;wallbug_written_command=number;wallbug_written_valid=true;
    }
}
}
