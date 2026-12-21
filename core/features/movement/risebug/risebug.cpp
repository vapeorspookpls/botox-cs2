#include "wall_edges.h"
#include "rise_state.h"
#include "../shared/edge_policy.h"
#include "../shared/air_model.h"
#include "../../prediction/air_probe.h"
#include "../../prediction/prediction.h"
#include "../../../config/variables.h"
#include "../air_stuck/air_stuck.h"

// Log says nothing while an AirStuck acquisition runs the planner
#undef MESSAGE_INFO
#define MESSAGE_INFO(...) do { if (!AirStuckCore::rise_acquisition_active()) Utils::Console::LogToConsole(ConsoleColor::Info, "[INFO] ", __FILE__, __LINE__, __VA_ARGS__); } while (0)
using AirStuckCore::rise_acquisition_active;
using AirStuckCore::rise_acquisition_budget;

// ---- risebug ----
//
// In the air at a wall: the hull is kept a fraction of a unit off the face and every command is searched for the one that
// lifts the player. A candidate is how far the command closes on the wall (the "approach"); a planner turns
// that into a yaw and an A / D push along the wall, and the game's own movement runs the command on a copy of the player
// (RunCommandTrial, the game's PlayerRunCommand). What comes out decides: a rise (upward boost of 4 u/s with the player
// going up, or the hull's centre higher by a hundredth and 0.06 over the free fall), else a command that holds on the face,
// else one that creeps toward it, else gliding along it. Commands that touched the wall at all are also run 8 commands
// ahead ("sequences"); one whose hull ends 0.5 or more over the free fall wins over everything.
//
// The edges (SearchEdge, wall_edges.h): what lifts is the corner of the hull passing over a slanted edge of
// the wall's triangles while the command goes through the face. Where such an edge is near, the commands are aimed at it
// instead of going through the fixed list, and the lines on the wall show where.

using namespace TrickCore;
using namespace RiseBugCore;

namespace RiseBugCore
{
	EdgeClimb Climb;
	RiseBugState State;
	bool Announced = false;
}

namespace
{
	constexpr float STANDABLE_DEFAULT = 0.7f;
	constexpr double RISE_BUDGET_MS = 3.0;
	constexpr double SEQUENCE_BUDGET_MS = 6.5;
	constexpr float LOCK_SPEED = 40.f;
	constexpr size_t MAX_CONTACTS = 64;         // 0x1000 bytes of 64
	constexpr int SEQUENCE_COMMANDS = 8;

	// the edges
	constexpr int EDGE_TRIES = 500;             // about 23 air moves are enough on average
	constexpr double EDGE_BUDGET_MS = 5.0;      // of one command, in the probe
	constexpr double EDGE_RESCUE_MS = 3.0;       // the tick in two pieces
	constexpr double EDGE_TRIAL_BUDGET_MS = 6.5; // with whole trials
	constexpr float EDGE_TURN_SPEED = 60.f;     // slower than this the way along the wall is the edge's
	constexpr int EDGE_LOST = 24;               // commands without a catch: the climb is over

	// ---- state ----

	void EndClimb(const char* reason)
	{
		if (!Climb.Active)
			return;

		Climb.Active = false;
		const double commands = (std::max)(1, Climb.Commands);
		MESSAGE_INFO("[risebug] climb over: %+.1f units in %d commands (%d on the edge, %d held, %d missed), %.1f tries a command (most %d), %.2f ms (most %.2f), %d mismatches, probe refused %d times %s, %d by a cut, %d other planes, %d tried again at the end (%d searched again), %d ended elsewhere | last z %.2f, corner %.4f inside, step %.4f, at %.1f of %.0f..%.0f (edge %.0f long, slope %.2f, triangle %d, %s)%s, %d tries: %s",
			Climb.HighestZ - Climb.StartZ, Climb.Commands, Climb.Catches, Climb.Holds, Climb.Misses, Climb.Tries / commands, Climb.MostTries, Climb.Ms / commands, Climb.MostMs,
			Climb.Mismatches, Climb.Refused, Climb.RefusedWhy, Climb.Rescued, Climb.OtherPlanes, Climb.Rechecked, Climb.Replanned, Climb.Differed, Climb.LastZ, Climb.Inside, Climb.Step, Climb.Position, Climb.From, Climb.To, Climb.Length, Climb.Slope, Climb.Triangle,
			Climb.Standing ? "standing" : "ducked", Climb.LastMissed ? ", missed" : "", Climb.LastTries, reason);
	}

	ULONGLONG NoWallLog = 0;
	ULONGLONG ClosingLog = 0;
	ULONGLONG SpeedLog = 0;
	ULONGLONG NothingLog = 0;
	ULONGLONG IdleLog = 0;
	ULONGLONG EdgeLog = 0;
	ULONGLONG DifferLog = 0;
	ULONGLONG RescueLog = 0;
	uint32_t ScannedCommand = 0;          // the command the walls were looked at for

	// the run is over, what the player really does is still followed
	void EndRun(const char* reason)
	{
		RunState& run = State.Run;
		if (run.Locked && run.Commands > 0)
			MESSAGE_INFO("[risebug] run over after %d locked commands (%d planned rises, peak %+.2f over the start): %s",
				run.Commands, run.Planned, run.Peak - run.StartZ, reason);

		run.Locked = false;
		run.Rising = false;
		run.Holding = false;
		run.Commands = 0;
		run.Planned = 0;
		run.Idle = 0;
		run.HaveApproach = false;
		run.EdgeTicks = 0;
		run.Face = NAN;
		EndClimb(reason);
	}

	void Abort(const char* reason)
	{
		EndRun(reason);
		State.Run.Hit = false;
		State.Run.HaveLast = false;
		State.Run.LiveTicks = 0;
		State.Run.LiveSum = 0.f;
		State.Run.LivePlanned = false;
	}

	// ---- the search of one command ----

	// a candidate that won its kind
	struct Entry
	{
		bool Ok = false;
		MovePlan Move;
		float Cut = 0.f;
		double Approach = 0.0;
		TrialResult Result;
		float Score = -1e9f;
		float CentreDz = 0.f;
	};

	// a trial that touched the wall
	struct Contact
	{
		MovePlan Move;
		float Cut = 0.f;
		double Approach = 0.0;
		TrialResult Result;
		double Score = 0.0;
	};

	// 8 commands of it
	struct Sequence
	{
		bool Ok = false;
		bool Landed = false;
		int Commands = 0;
		float Lift = 0.f;
		float EndVelocityZ = 0.f;
		float Lowest = 1e9f;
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

		// the command's start
		Vector3D Origin;
		Vector3D Velocity;
		bool Ducked = false;
		float Gravity = 800.f;
		float HalfFall = 6.25f;           // the gravity of half a tick
		Vector3D Mins, Maxs;

		// the wall
		float NormalX = 0.f;
		float NormalY = 0.f;
		float NormalZ = 0.f;
		double Face = 0.0;
		double Gap = 0.0;
		float AlongX = 0.f;
		float AlongY = 0.f;

		// the game's air acceleration
		AirPlanner Planner;
		double Closing = 0.0;
		float RefYaw = 0.f;

		float StartCentre = 0.f;
		float FreeFall = 0.f;             // this tick's fall without a wall
		float FreeVelocityZ = 0.f;        // and its end velocity

		int Trials = 0;
		int Landed = 0;
		int Rose = 0;
		int Held = 0;
		int Sequences = 0;
		float BestBoost = -1e9f;
		float BestDz = -1e9f;
		bool BudgetCut = false;

		Entry Rise;
		Entry Hold;
		Entry Creep;
		bool HaveCreep = false;
		std::vector<Contact> Contacts;
		Sequence BestSequence;
		Entry BestSequenceEntry;

		int JumpTick = 0;                 // m_nLastJumpTick at the start
		float Friction = 1.f;             // m_flSurfaceFriction there
		float Remainder = 0.f;            // m_flAccumulatedJumpError there
		std::vector<WallEdges::Rail> Rails;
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
		if (rise_acquisition_budget() && ElapsedMs(search) < RISE_BUDGET_MS)
			return true;
		search.BudgetCut = true;
		return false;
	}

	TrialResult RunTrial(Search& search, const MovePlan& plan, float cut)
	{
		TrialResult out;
		if (!rise_acquisition_budget()) return out;
		search.Save.Restore(search.Command);
		ApplyMove(search.Command, State.StartForward, State.StartLeft, State.ViewYaw, plan, cut, SILENT);
		DropEmptySteps(search.Command);
		++search.Trials;

		AirStuckCore::Run(search.Controller, search.Pawn, search.Command, search.Before, 1, [&](int) -> bool
			{
				out.Ok = ReadAfter(search.Pawn, search.Services, out);
				return true;
			}, true);

		search.Save.Restore(search.Command);
		return out;
	}

	// where the hull ends next to the face: touching is best, a hundredth off still fine
	float GapBonus(double gap)
	{
		if (gap > -0.0005 && gap < 0.012)
			return 2.f;
		if (gap < 0.0285)
			return 1.f;
		return gap < 0.1 ? 0.f : -0.5f;
	}

	// what a trial came out as
	void Note(Search& search, const MovePlan& plan, float cut, double approach, const TrialResult& result)
	{
		if (!result.Ok)
			return;

		// a jump (the bhop's) is no rise either
		if (result.Landed || result.JumpTick != search.JumpTick)
		{
			++search.Landed;
			return;
		}

		const float dz = HullCentre(result.Origin.z, result.Ducked) - search.StartCentre;
		const float boost = result.Velocity.z - search.FreeVelocityZ;
		search.BestBoost = (std::max)(search.BestBoost, boost);
		search.BestDz = (std::max)(search.BestDz, dz);

		const double gap = (static_cast<double>(search.NormalY) * static_cast<double>(result.Origin.y) +
			static_cast<double>(search.NormalX) * static_cast<double>(result.Origin.x)) - search.Face;
		const double pushed = gap - (approach < 0.0 ? search.Gap : search.Gap - approach);

		// the wall did something
		if (std::fabs(boost) > 0.05f || pushed > 0.002)
		{
			if (search.Contacts.size() < MAX_CONTACTS)
			{
				Contact contact;
				contact.Move = plan;
				contact.Cut = cut;
				contact.Approach = approach;
				contact.Result = result;
				contact.Score = (std::max)(pushed, 0.0) * 100.0 + static_cast<double>(std::fabs(boost));
				search.Contacts.push_back(contact);
			}
		}

		const float bonus = GapBonus(gap);
		const float uncut = cut == 0.f ? 0.1f : 0.f;

		Entry* pBest = nullptr;
		float score = 0.f;
		if ((boost >= 4.f && result.Velocity.z > 0.f) || (dz >= 0.01f && dz - search.FreeFall >= 0.06f))
		{
			++search.Rose;
			score = uncut + bonus + std::clamp(dz, -2.f, 4.f) * 4.f + std::clamp(result.Velocity.z, -20.f, 120.f) * 0.25f;
			pBest = &search.Rise;
		}
		else
		{
			if (dz - search.FreeFall < 0.06f || dz < -0.1f)
				return;

			++search.Held;
			score = uncut + Length2D(result.Velocity) * 0.01f + bonus;
			pBest = &search.Hold;
		}

		if (!(score > pBest->Score))
			return;

		pBest->Ok = true;
		pBest->Move = plan;
		pBest->Cut = cut;
		pBest->Approach = approach;
		pBest->Result = result;
		pBest->Score = score;
		pBest->CentreDz = dz;
	}

	void TryRise(Search& search, double approach, float cut)
	{
		if (!InBudget(search))
			return;

		MovePlan plan;
		if (!search.Planner.For(approach * 64.0 - search.Closing, plan))
			return;

		Note(search, plan, cut, approach, RunTrial(search, plan, cut));
	}

	// closer to the face without touching it
	bool TryCreep(Search& search, double approach)
	{
		MovePlan plan;
		if (!search.Planner.For(approach * 64.0 - search.Closing, plan))
			return false;

		const TrialResult result = RunTrial(search, plan, 0.f);
		if (!result.Ok || result.Landed)
			return false;

		Note(search, plan, 0.f, approach, result);

		const double gap = (static_cast<double>(search.NormalY) * static_cast<double>(result.Origin.y) +
			static_cast<double>(search.NormalX) * static_cast<double>(result.Origin.x)) - search.Face;
		if (!(std::fabs(gap - (search.Gap - approach)) <= std::fabs(search.Face) * 1e-06 + 0.001))
			return false;

		Entry& creep = search.Creep;
		creep.Ok = true;
		creep.Move = plan;
		creep.Cut = 0.f;
		creep.Approach = approach;
		creep.Result = result;
		creep.Score = 0.f;
		creep.CentreDz = HullCentre(result.Origin.z, result.Ducked) - search.StartCentre;
		search.HaveCreep = true;
		return true;
	}

	// the contact's command, then `follow` for the 7 after it
	Sequence RunSequence(Search& search, const Contact& contact, const MovePlan& follow)
	{
		Sequence out;
		search.Save.Restore(search.Command);
		ApplyMove(search.Command, State.StartForward, State.StartLeft, State.ViewYaw, contact.Move, contact.Cut, SILENT);
		++search.Trials;

		const uint32_t number = search.Command->CommandNumber;
		float left = contact.Move.Left;

		AirStuckCore::Run(search.Controller, search.Pawn, search.Command, search.Before, SEQUENCE_COMMANDS, [&](int tick) -> bool
			{
				TrialResult after;
				if (!ReadAfter(search.Pawn, search.Services, after))
					return true;

				if (after.Landed || after.JumpTick != search.JumpTick)
				{
					out.Landed = true;
					return true;
				}

				// against the free fall of as many ticks
				const float ticks = static_cast<float>(tick);
				const float fall = search.Velocity.z * ticks * TICK_F - TICK_F * search.Gravity * 0.5f * TICK_F * ticks * ticks;
				const float lift = (HullCentre(after.Origin.z, after.Ducked) - search.StartCentre) - fall;

				out.Ok = true;
				out.Commands = tick;
				out.Lift = lift;
				out.EndVelocityZ = after.Velocity.z;
				out.Lowest = (std::min)(out.Lowest, lift);

				if (tick >= SEQUENCE_COMMANDS)
					return true;

				// the next command
				search.Save.Restore(search.Command);
				ApplyMove(search.Command, 0.f, left, State.ViewYaw, follow, 0.f, SILENT);
				left = follow.Left;
				search.Command->CommandNumber = number + static_cast<uint32_t>(tick);
				++search.Trials;
				return false;
			}, true);

		search.Command->CommandNumber = number;
		search.Save.Restore(search.Command);
		return out;
	}

	float SequenceScore(const Sequence& sequence)
	{
		return static_cast<float>(sequence.Commands) * 0.05f + std::clamp(sequence.EndVelocityZ, -50.f, 100.f) * 0.02f + sequence.Lift;
	}

	void KeepSequence(Search& search, const Contact& contact, const Sequence& sequence)
	{
		++search.Sequences;
		if (!sequence.Ok || sequence.Landed)
			return;

		if (search.BestSequence.Ok && SequenceScore(sequence) <= SequenceScore(search.BestSequence))
			return;

		search.BestSequence = sequence;

		Entry& entry = search.BestSequenceEntry;
		entry.Ok = true;
		entry.Move = contact.Move;
		entry.Cut = contact.Cut;
		entry.Approach = contact.Approach;
		entry.Result = contact.Result;
		entry.Score = SequenceScore(sequence);
		entry.CentreDz = sequence.Lift;
	}

	// the wall in a direction
	// a wall one of the probes met
	struct Met
	{
		Vector3D Normal;
		float FlatX = 0.f;
		float FlatY = 0.f;
	};

	void Probe(const Search& search, float dirX, float dirY, float standable, float& nearest, Vector3D& normal, float& flatX, float& flatY, bool& found, std::vector<Met>* pAll = nullptr)
	{
		const float length = std::sqrt(dirX * dirX + dirY * dirY);
		if (!(length > 0.0001f))
			return;

		dirX /= length;
		dirY /= length;

		const bool locked = State.Run.Locked;
		const float reach = (std::max)((search.Velocity.x * dirX + search.Velocity.y * dirY) * TICK_F, 0.f) + (locked ? 16.f : 8.f);

		const Vector3D end(search.Origin.x + dirX * reach, search.Origin.y + dirY * reach, search.Origin.z);
		CGameTrace trace{};
		TraceHull("risebug probe", search.Origin, end, search.Mins, search.Maxs, trace);
		if (!ValidHit(trace) || !(std::fabs(trace.Normal.z) < standable))
			return;

		const float flat = std::hypot(trace.Normal.x, trace.Normal.y);
		if (flat < 0.3f)
			return;

		if (locked && trace.Normal.x * State.Run.NormalX + trace.Normal.y * State.Run.NormalY < 0.9f * flat)
			return;

		const float distance = reach * trace.Fraction;
		if (pAll)
		{
			Met met;
			met.Normal = trace.Normal;
			met.FlatX = trace.Normal.x / flat;
			met.FlatY = trace.Normal.y / flat;
			bool known = false;
			for (const Met& other : *pAll)
				known = known || other.FlatX * met.FlatX + other.FlatY * met.FlatY > 0.9999f;
			if (!known)
				pAll->push_back(met);
		}

		if (!(distance < nearest))
			return;

		nearest = distance;
		found = true;
		normal = trace.Normal;
		flatX = trace.Normal.x / flat;
		flatY = trace.Normal.y / flat;
	}

	// where the held keys push (zero: none)
	void HeldWish(uint64_t buttons, float yaw, float& x, float& y)
	{
		const float forward = ((buttons & IN_FORWARD) ? 1.f : 0.f) - ((buttons & IN_BACK) ? 1.f : 0.f);
		const float left = ((buttons & IN_MOVELEFT) ? 1.f : 0.f) - ((buttons & IN_MOVERIGHT) ? 1.f : 0.f);
		x = 0.f;
		y = 0.f;
		if (forward == 0.f && left == 0.f)
			return;

		const float radians = yaw * DEG_TO_RAD;
		const float c = cosf(radians);
		const float s = sinf(radians);
		x = forward * c - left * s;
		y = forward * s + left * c;
		const float length = std::hypot(x, y);
		if (length > 0.f)
		{
			x /= length;
			y /= length;
		}
	}

	// what the player really does between two commands
	void FollowLive(uint32_t processed, const Vector3D& origin, const Vector3D& velocity, bool ducked, float halfFall)
	{
		RunState& run = State.Run;
		bool counted = false;

		if (run.HaveLast && run.LastProcessed + 1 == processed && run.LastDucked == ducked)
		{
			const float dz = origin.z - run.LastOrigin.z;
			const float freeFall = (run.LastVelocity.z - halfFall) * TICK_F;
			const bool lifted = dz - freeFall >= 0.06f;
			const bool faster = (run.LastVelocity.z - (halfFall + halfFall)) + 2.f < velocity.z;
			const bool kick = lifted && faster;

			if (dz > 0.005f && (run.LiveTicks >= 1 || kick))
			{
				counted = true;
				++run.LiveTicks;
				run.LiveSum += dz;
				if (run.PlannedCommand && kick)
					run.LivePlanned = true;

				if (kick && (run.LiveTicks <= 3 || run.LiveTicks % 32 == 0))
				{
					const uint64_t buttons = HeldButtons();
					const char keys[7] = {
						(buttons & IN_FORWARD) ? 'W' : '-', (buttons & IN_MOVELEFT) ? 'A' : '-', (buttons & IN_BACK) ? 'S' : '-',
						(buttons & IN_MOVERIGHT) ? 'D' : '-', (buttons & IN_JUMP) ? 'J' : '-', (buttons & IN_DUCK) ? 'C' : '-', 0 };
					MESSAGE_INFO("[risebug] live rise #%d (%s): origin %.4f %.4f %.4f, dz %+.4f (free fall %+.4f), velocity %.2f %.2f %.2f (was %.2f %.2f %.2f), keys %s",
						run.LiveTicks, run.PlannedCommand ? "planned" : "not ours", origin.x, origin.y, origin.z, dz, freeFall,
						velocity.x, velocity.y, velocity.z, run.LastVelocity.x, run.LastVelocity.y, run.LastVelocity.z, keys);
				}
			}
		}

		if (!counted)
		{
			if (run.LiveTicks > 0 && run.LivePlanned)
				MESSAGE_INFO("[risebug] live rise ended after %d ticks, %+.2f units", run.LiveTicks, run.LiveSum);
			run.Hit = false;
			run.LivePlanned = false;
			run.LiveTicks = 0;
			run.LiveSum = 0.f;
		}

		run.HaveLast = true;
		run.LastProcessed = processed;
		run.LastOrigin = origin;
		run.LastVelocity = velocity;
		run.LastDucked = ducked;
		run.PlannedCommand = false;

		if (run.Locked)
			run.Peak = (std::max)(run.Peak, origin.z);

		if (!run.Hit && run.LivePlanned && run.LiveTicks > 2 && run.LiveSum >= 2.f)
		{
			run.Hit = true;
			MESSAGE_INFO("[risebug] hit: rose %+.2f units in %d ticks at z %.3f, %.0f u/s, vz %.2f", run.LiveSum, run.LiveTicks, origin.z, Length2D(velocity), velocity.z);
			if (!rise_acquisition_active())
			{
				++RiseBugFired;
				DetectionLine(detect_rb, "risebugged");
			}
		}
	}

	// the candidates, in order
	void SearchRises(Search& search)
	{
		const double gap = search.Gap;
		const bool window = -0.002 < gap && gap < 0.0285;
		const RunState& run = State.Run;

		// the last rise again
		if (run.HaveApproach && window)
		{
			static constexpr double FACTORS[] = { 1.0, 0.999, 1.001, 0.99, 1.01, 0.95, 1.05 };
			for (double factor : FACTORS)
			{
				TryRise(search, run.Approach * factor, run.Cut);
				if (search.Rise.Ok)
					break;
			}
		}

		// the gap itself
		if (!search.Rise.Ok && window && gap > 0.0)
		{
			static constexpr double FACTORS[] = { 1.0, 1.003, 0.997, 1.01, 1.03, 1.1, 1.5, 2.0, 3.0, 5.0 };
			for (double factor : FACTORS)
				TryRise(search, gap * factor, 0.f);
		}

		// fixed approaches
		if (!search.Rise.Ok && window)
		{
			static constexpr double APPROACHES[] = { 0.0, 0.0002, 0.0004, 0.0005, 0.0006, 0.0008, 0.001, 0.0015, 0.002, 0.003, 0.0045, 0.006,
				0.008, 0.01, 0.0125, 0.0156, 0.02 };
			for (double approach : APPROACHES)
				TryRise(search, approach, 0.f);
		}

		if (search.Rise.Ok)
			return;

		// closer to the face
		auto creepSteps = [&](double room, std::initializer_list<double> factors)
			{
				for (double factor : factors)
				{
					if (TryCreep(search, room * factor))
						return;
				}
			};

		if (gap >= 0.0285)
			creepSteps(gap - 0.025, { 1.0, 0.75, 0.5, 0.35, 0.25, 0.12, 0.06, 0.03 });
		else if (gap > 0.003)
			creepSteps(gap - 0.003, { 1.0, 0.5, 0.25, 0.12, 0.06 });
		else if (gap > 0.0008)
			TryCreep(search, (gap - 0.0008) * 0.25);

		if (!search.HaveCreep)
			TryCreep(search, 0.0);

		// the tick in two pieces
		if (!search.Rise.Ok && window)
		{
			static constexpr float CUTS[] = { 0.382f, 0.618f, 0.236f, 0.764f };
			for (float cut : CUTS)
			{
				if (gap > 0.0)
				{
					TryRise(search, gap, cut);
					TryRise(search, gap * 1.1, cut);
					TryRise(search, gap + gap, cut);
				}

				static constexpr double APPROACHES[] = { 0.0005, 0.001, 0.002, 0.004, 0.008, 0.0156 };
				for (double approach : APPROACHES)
					TryRise(search, approach, cut);

				if (search.Rise.Ok)
					break;
			}
		}

		// a face that leans back: pushes into it
		if (!search.Rise.Ok && search.NormalZ > 0.05f && gap < 1.0)
		{
			static constexpr float MAGNITUDES[] = { 1.f, 0.3f, 0.1f, 0.03f, 0.01f };
			static constexpr double ALONG[] = { 0.0, 0.5, 1.0 };
			for (float magnitude : MAGNITUDES)
			{
				if (!InBudget(search))
					break;

				for (double along : ALONG)
				{
					const MovePlan plan = MakePlan(static_cast<double>(search.AlongX) * along - static_cast<double>(search.NormalX),
						static_cast<double>(search.AlongY) * along - static_cast<double>(search.NormalY), search.RefYaw, magnitude);
					Note(search, plan, 0.f, -1.0, RunTrial(search, plan, 0.f));
				}
			}
		}

		// and a fine sweep of approaches
		if (!search.Rise.Ok && window)
		{
			static constexpr double FIRST[] = { 0.0005, 0.001, 0.0015, 0.002, 0.0025 };
			for (double approach : FIRST)
				TryRise(search, approach, 0.f);

			double approach = 0.003;
			for (int i = 0; i < 51; ++i)
			{
				TryRise(search, approach, 0.f);
				approach += 0.0005;
			}
		}
	}

	// the commands that touched the wall, 8 commands ahead
	void SearchSequences(Search& search)
	{
		std::sort(search.Contacts.begin(), search.Contacts.end(), [](const Contact& a, const Contact& b) { return a.Score > b.Score; });

		// the last plan once more goes first
		if (State.Run.Commands > 0 && Finite(State.Move.Yaw))
		{
			Contact last;
			last.Move = State.Move;
			last.Cut = 0.f;
			last.Approach = -1.0;
			last.Result.Ok = true;
			last.Result.Origin = search.Origin;
			last.Result.Velocity = search.Velocity;
			last.Result.Ducked = search.Ducked;
			search.Contacts.insert(search.Contacts.begin(), last);
		}

		const MovePlan along = MakePlan(search.AlongX, search.AlongY, search.RefYaw, 1.f);

		for (size_t i = 0; i < search.Contacts.size(); ++i)
		{
			if (!rise_acquisition_budget() || !(ElapsedMs(search) < SEQUENCE_BUDGET_MS))
			{
				search.BudgetCut = true;
				return;
			}

			const Contact& contact = search.Contacts[i];
			KeepSequence(search, contact, RunSequence(search, contact, contact.Move));

			if (i < 2)
			{
				if (rise_acquisition_budget() && ElapsedMs(search) < SEQUENCE_BUDGET_MS)
					KeepSequence(search, contact, RunSequence(search, contact, along));
			}
			else if (i > 7)
				return;
		}
	}

	void FormatApproach(char* text, size_t size, double approach, const char* negative)
	{
		if (approach >= 0.0)
			snprintf(text, size, "%.5f", approach);
		else
			snprintf(text, size, "%s", negative);
	}

	void FormatCut(char* text, size_t size, float cut)
	{
		text[0] = 0;
		if (cut > 0.f)
			snprintf(text, size, ", tick cut at %.3f", cut);
	}

	// the chosen command goes into the cmd
	void Take(Search& search, const Entry& entry, bool planned)
	{
		State.Move = entry.Move;
		State.Cut = entry.Cut;
		State.Active = true;
		State.Run.PlannedCommand = planned;
		State.Command = search.Command->CommandNumber;

		const float halfX = (std::max)(std::fabs(search.Mins.x), std::fabs(search.Maxs.x));
		const float halfY = (std::max)(std::fabs(search.Mins.y), std::fabs(search.Maxs.y));
		const float toWall = std::fabs(search.NormalX) * halfX + std::fabs(search.NormalY) * halfY + static_cast<float>(search.Gap);

		State.Feet = Vector3D(search.Origin.x, search.Origin.y, search.Mins.z + search.Origin.z);
		State.CentreZ = (search.Mins.z + search.Maxs.z) * 0.5f + search.Origin.z;
		State.WallX = search.Origin.x - toWall * search.NormalX;
		State.WallY = search.Origin.y - toWall * search.NormalY;
		State.NormalX = search.NormalX;
		State.NormalY = search.NormalY;
		State.Velocity = entry.Result.Velocity;
		State.HalfX = halfX;
		State.HalfY = halfY;
		State.StartFeetZ = State.Run.StartZ + search.Mins.z;
		State.ShownPlanned = planned;
		State.ShownHit = State.Run.Hit;
		State.DrawUntil = GetTickCount64() + 400;

		ApplyMove(search.Command, State.StartForward, State.StartLeft, State.ViewYaw, entry.Move, entry.Cut, SILENT);
		DropEmptySteps(search.Command);
		SyncButtons(search.Command);

		// what was tried, for the last pass and the next command
		State.Tested = entry.Result;
		State.TestedYaw = State.ViewYaw;
		State.TestedButtons = search.Command->ButtonState.Value;
		State.TestedSteps = StepCount(search.Command);
		State.OnRail = false;
		State.ExpectedCommand = search.Command->CommandNumber;
	}

	// ---- the edges ----

	double Across(const WallEdges::Edge& edge, const Vector3D& v)
	{
		return static_cast<double>(v.x) * edge.Out.x + static_cast<double>(v.y) * edge.Out.y + static_cast<double>(v.z) * edge.Out.z;
	}

	bool OnThisSide(const Search& search, const WallEdges::Rail& rail)
	{
		return rail.pEdge->Along.x * search.AlongX + rail.pEdge->Along.y * search.AlongY > 0.9f;
	}

	// below the edge: the jump still brings the corner over it (the corner's way across is a parabola), with a little push back
	// along it where the edge is lower
	bool ComesOver(const Search& search, const WallEdges::Rail& rail)
	{
		const WallEdges::Edge& edge = *rail.pEdge;
		const double along = edge.Along.x * search.Velocity.x + edge.Along.y * search.Velocity.y;
		const double slower = (std::min)((std::max)(along - 40.0, -20.0), static_cast<double>(along));
		const double flat = static_cast<double>(edge.Along.x) * edge.Out.x + static_cast<double>(edge.Along.y) * edge.Out.y;
		const double across = Across(edge, search.Velocity) + (slower - along) * flat;
		const double fall = static_cast<double>(search.Gravity) * -static_cast<double>(rail.pEdge->Out.z);
		return across < 0.0 && fall > 1.0 && rail.Inside + across * across / (2.0 * fall) > 0.05;
	}

	// one decision of the edge policy and how its moves are run
	struct EdgeRun
	{
		Search* pSearch = nullptr;
		EdgePolicy::Input Input;
		EdgePolicy::Output Output;
		AirProbe::Call* pCall = nullptr;  // null: whole trials
		MovePlan Base;
		double Until = 0.0;
		const char* Refused = nullptr;    // the probe cannot be used for this command
	};

	EdgePolicy::Vec ToVec(const Vector3D& v)
	{
		return EdgePolicy::Vec{ v.x, v.y, v.z };
	}

	MovePlan PlanOf(const Search& search, const EdgePolicy::Move& move)
	{
		MovePlan plan = move.Push ? MakePlan(move.X, move.Y, search.RefYaw, 1.f) : MakePlan(0.0, 0.0, search.RefYaw, 0.f);
		if (SILENT && plan.Left != 0.f)
			plan.Yaw = ReachableYaw(State.ViewYaw, plan.Yaw);
		return plan;
	}

	bool EvaluateMove(void* pContext, const EdgePolicy::Move& move, EdgePolicy::Outcome& out)
	{
		EdgeRun& run = *static_cast<EdgeRun*>(pContext);
		Search& search = *run.pSearch;
		if (!rise_acquisition_budget() || ElapsedMs(search) >= run.Until)
			return false;

		const MovePlan plan = PlanOf(search, move);
		if (run.pCall)
		{
			AirProbe::Result result;
			run.pCall->Run(plan.Yaw, plan.Left, result);
			out.Origin = EdgePolicy::Vec{ result.Origin[0], result.Origin[1], result.Origin[2] };
			out.Velocity = EdgePolicy::Vec{ result.Velocity[0], result.Velocity[1], result.Velocity[2] };
			out.Remainder = result.Remainder;
			return true;
		}

		const TrialResult result = RunTrial(search, plan, 0.f);
		out.Origin = ToVec(result.Origin);
		out.Velocity = ToVec(result.Velocity);
		out.Remainder = 0.0;

		// no place to be
		if (!result.Ok || result.Landed || result.JumpTick != search.JumpTick)
		{
			out.Origin = run.Input.Origin;
			out.Origin.z -= 1000.f;
			out.Velocity = EdgePolicy::Vec{ 0.f, 0.f, -2000.f };
		}
		return true;
	}

	// the move from another start (another z rest)
	bool EvaluateMoveAt(void* pContext, const EdgePolicy::Move& move, const EdgePolicy::Outcome& start, EdgePolicy::Outcome& out)
	{
		EdgeRun& run = *static_cast<EdgeRun*>(pContext);
		if (!run.pCall || ElapsedMs(*run.pSearch) >= run.Until)
			return false;

		const MovePlan plan = PlanOf(*run.pSearch, move);
		const float origin[3] = { start.Origin.x, start.Origin.y, start.Origin.z }, velocity[3] = { start.Velocity.x, start.Velocity.y, start.Velocity.z };
		AirProbe::Result result;
		run.pCall->RunFrom(origin, velocity, static_cast<float>(start.Remainder), plan.Yaw, plan.Left, result);
		out.Origin = EdgePolicy::Vec{ result.Origin[0], result.Origin[1], result.Origin[2] };
		out.Velocity = EdgePolicy::Vec{ result.Velocity[0], result.Velocity[1], result.Velocity[2] };
		out.Remainder = result.Remainder;
		return true;
	}

	// for the policy's look at the command after this one
	EdgePolicy::Met TraceEdge(void* pContext, const EdgePolicy::Vec& start, const EdgePolicy::Vec& end, EdgePolicy::Vec& normal, float& fraction)
	{
		EdgeRun& run = *static_cast<EdgeRun*>(pContext);
		if (!rise_acquisition_budget() || ElapsedMs(*run.pSearch) >= run.Until)
			return EdgePolicy::Met::Stuck;

		CGameTrace trace{};
		TraceHull("risebug ahead", Vector3D(start.x, start.y, start.z), Vector3D(end.x, end.y, end.z), run.pSearch->Mins, run.pSearch->Maxs, trace);
		if (StartSolid(trace))
			return EdgePolicy::Met::Stuck;
		if (!(trace.Fraction < 1.f))
			return EdgePolicy::Met::Nothing;

		normal = EdgePolicy::Vec{ trace.Normal.x, trace.Normal.y, trace.Normal.z };
		fraction = trace.Fraction;
		return EdgePolicy::Met::Plane;
	}

	// in the air move of a trial of the command: the decision
	void EdgeHandler(AirProbe::Call& call, void* pContext)
	{
		EdgeRun& run = *static_cast<EdgeRun*>(pContext);
		Search& search = *run.pSearch;
		const float* origin = call.Origin();
		const float* velocity = call.Velocity();

		if (std::fabs(call.FrameTime() - TICK_F) > 1e-6f)
		{
			run.Refused = "(the tick is cut in pieces) ";
			return;
		}

		if (std::fabs(call.Forward()) > std::fabs(call.Side()) * 1e-4f || call.Side() == 0.f)
		{
			run.Refused = "(the move is not the plan's) ";
			return;
		}

		if (std::fabs(WrapYaw(call.Yaw() - run.Base.Yaw)) > 0.001f)
		{
			run.Refused = "(the yaw is not the plan's) ";
			return;
		}

		const Vector3D off(origin[0] - search.Origin.x, origin[1] - search.Origin.y, origin[2] - search.Origin.z);
		const Vector3D turned(velocity[0] - search.Velocity.x, velocity[1] - search.Velocity.y, velocity[2] - search.Velocity.z);
		if (off.x * off.x + off.y * off.y + off.z * off.z > 0.0025f || turned.x * turned.x + turned.y * turned.y + turned.z * turned.z > 1.f)
		{
			run.Refused = "(the command starts elsewhere) ";
			return;
		}

		// exactly from there
		EdgePolicy::Input& in = run.Input;
		in.Origin = EdgePolicy::Vec{ origin[0], origin[1], origin[2] };
		in.Velocity = EdgePolicy::Vec{ velocity[0], velocity[1], velocity[2] };
		in.Gap = in.NormalX * origin[0] + in.NormalY * origin[1] - in.Face;
		in.Remainder = call.Remainder();
		for (EdgePolicy::Rail& rail : in.Rails)
		{
			rail.Inside -= static_cast<double>(off.x) * rail.Out.x + static_cast<double>(off.y) * rail.Out.y + static_cast<double>(off.z) * rail.Out.z;
			rail.Position += static_cast<double>(off.x) * rail.Dir.x + static_cast<double>(off.y) * rail.Dir.y + static_cast<double>(off.z) * rail.Dir.z;
		}

		run.pCall = &call;
		run.Output = EdgePolicy::Decide(in, EvaluateMove, &run);
		run.pCall = nullptr;

		if (run.Output.What != EdgePolicy::Kind::None)
		{
			const MovePlan plan = PlanOf(search, run.Output.Move);
			call.Choose(plan.Yaw, plan.Left);
		}
	}

	bool SameResult(const TrialResult& a, const TrialResult& b)
	{
		return a.Ok && b.Ok && std::fabs(a.Origin.x - b.Origin.x) < 0.004f && std::fabs(a.Origin.y - b.Origin.y) < 0.004f && std::fabs(a.Origin.z - b.Origin.z) < 0.004f &&
			std::fabs(a.Velocity.x - b.Velocity.x) < 0.2f && std::fabs(a.Velocity.y - b.Velocity.y) < 0.2f && std::fabs(a.Velocity.z - b.Velocity.z) < 0.2f;
	}

	// The edge can be passed in this command and no approach took: the tick in two pieces, every cut is another draw of the bits
	// it hangs on. Whole trials, so only then.
	bool RescueEdge(Search& search, const EdgePolicy::Input& in, const EdgePolicy::Rail& rail, MovePlan& plan, float& cut, TrialResult& result)
	{
		AirModel::Rules air;
		AirModel::Build(reinterpret_cast<uintptr_t>(search.Pawn), search.Services, air);

		AirModel::CutSearch cuts;
		cuts.Start.Origin = Vector3D(in.Origin.x, in.Origin.y, in.Origin.z);
		cuts.Start.Velocity = Vector3D(in.Velocity.x, in.Velocity.y, in.Velocity.z);
		cuts.Start.Remainder = static_cast<float>(in.Remainder);
		cuts.Start.Friction = search.Friction;
		cuts.Start.Ducked = search.Ducked;
		cuts.NormalX = in.NormalX;
		cuts.NormalY = in.NormalY;
		cuts.Gap = in.Gap;
		cuts.OutX = rail.Out.x;
		cuts.OutY = rail.Out.y;
		cuts.OutZ = rail.Out.z;
		cuts.Inside = rail.Inside;
		cuts.Level = std::fabs(rail.Dir.z) < 0.01f;
		cuts.Seed = in.Seed;
		cuts.UntilMs = AirModel::Clock() + EDGE_RESCUE_MS;

		const auto holds = [&](const Vector3D& origin, const Vector3D& velocity) -> bool
			{
				if (velocity.z < search.Velocity.z - search.HalfFall + 0.5f)
					return false;
				const double moved = (static_cast<double>(origin.x) - in.Origin.x) * rail.Out.x + (static_cast<double>(origin.y) - in.Origin.y) * rail.Out.y +
					(static_cast<double>(origin.z) - in.Origin.z) * rail.Out.z;
				const double gap = in.NormalX * origin.x + in.NormalY * origin.y - in.Face;
				return rail.Inside - moved >= 0.004 && std::fabs(moved) <= 0.06 && gap >= 0.0003 && gap < EdgePolicy::WINDOW;
			};

		std::vector<AirModel::Cut> found;
		AirModel::FindCuts(air, cuts, AirModel::Clock, [&](const AirModel::Player& end) { return holds(end.Origin, end.Velocity); }, found);

		// the one that is the fastest up after it
		std::stable_sort(found.begin(), found.end(), [](const AirModel::Cut& a, const AirModel::Cut& b)
			{
				return a.End.Velocity.z > b.End.Velocity.z;
			});

		for (const AirModel::Cut& candidate : found)
		{
			MovePlan tryPlan = MakePlan(candidate.X, candidate.Y, search.RefYaw, 1.f);
			if (SILENT)
				tryPlan.Yaw = ReachableYaw(State.ViewYaw, tryPlan.Yaw);

			const TrialResult tried = RunTrial(search, tryPlan, candidate.At);
			if (!tried.Ok || tried.Landed || tried.JumpTick != search.JumpTick || !holds(tried.Origin, tried.Velocity))
				continue;

			plan = tryPlan;
			cut = candidate.At;
			result = tried;
			return true;
		}

		if (Every(RescueLog, 250))
			MESSAGE_INFO("[risebug] no cut of the tick takes the edge: corner %.4f inside, gap %.5f, velocity %.1f along %.1f up, %d tried, %d caught in the model", rail.Inside, in.Gap,
				in.AlongX * in.Velocity.x + in.AlongY * in.Velocity.y, in.Velocity.z, cuts.Tried, static_cast<int>(found.size()));
		return false;
	}


	// The command with an edge of the wall near: up along it when the hull's corner can pass over it now, else the hull held
	// at the wall with the corner still on the inside for the next command (edge_policy.cpp decides). False: nothing of it,
	// the plain search goes on.
	bool SearchEdge(Search& search)
	{
		RunState& run = State.Run;

		EdgeRun edge;
		edge.pSearch = &search;
		edge.Base = MakePlan(search.AlongX, search.AlongY, search.RefYaw, 1.f);
		if (SILENT)
			edge.Base.Yaw = ReachableYaw(State.ViewYaw, edge.Base.Yaw);

		EdgePolicy::Input& in = edge.Input;
		in.Origin = ToVec(search.Origin);
		in.Velocity = ToVec(search.Velocity);
		in.NormalX = search.NormalX;
		in.NormalY = search.NormalY;
		in.AlongX = search.AlongX;
		in.AlongY = search.AlongY;
		in.Face = search.Face;
		in.Gap = search.Gap;
		in.WishSpeed = search.Planner.WishSpeed;
		in.Accel = search.Planner.Accel;
		in.AccelFull = search.Planner.Accel / static_cast<double>((std::max)(search.Friction, 0.01f));
		in.HalfFall = search.HalfFall;
		in.Remainder = search.Remainder;
		in.Seed = search.Command->CommandNumber;
		in.MaxTries = EDGE_TRIES;
		in.Trace = TraceEdge;
		in.KeepSpeed = 0.3;
		float restLow, restHigh;
		if (Prediction::RestDoubt(search.Command->CommandNumber, restLow, restHigh))
		{
			constexpr double MOST = 1.0 / 128.0;
			in.RestAt = EvaluateMoveAt;
			in.RestLow = (std::max)(static_cast<double>(restLow), -MOST - in.Remainder);
			in.RestHigh = (std::min)(static_cast<double>(restHigh), MOST - in.Remainder);
			if (in.RestLow > in.RestHigh)
				in.RestAt = nullptr;
		}

		const bool ducked = search.Maxs.z < 63.f;
		std::vector<const WallEdges::Edge*> edges;
		for (const WallEdges::Rail& rail : search.Rails)
		{
			if (!OnThisSide(search, rail))
				continue;

			EdgePolicy::Rail entry;
			entry.Dir = ToVec(rail.pEdge->Dir);
			entry.Out = ToVec(rail.pEdge->Out);
			entry.Length = rail.pEdge->Length;
			entry.Inside = rail.Inside;
			entry.Position = rail.Position;
			entry.Id = static_cast<int>(edges.size());
			rail.pEdge->Range(rail.Position, ducked, entry.From, entry.To);
			if (!(entry.To > entry.From))
			{
				entry.From = 0.0;
				entry.To = entry.Length;
			}
			edges.push_back(rail.pEdge);
			in.Rails.push_back(entry);
		}

		if (in.Rails.empty() || search.Gap > EdgePolicy::REACH || search.Gap < 0.0003)
		{
			run.EdgeTicks = 0;
			EndClimb(in.Rails.empty() ? "no edge ahead" : "away from the wall");
			return false;
		}

		const double started = ElapsedMs(search);
		TrialResult result;
		bool probed = false;
		if (AirProbe::Ready() && !rise_acquisition_active())
		{
			edge.Until = started + EDGE_BUDGET_MS;
			AirProbe::Arm(EdgeHandler, &edge);
			result = RunTrial(search, edge.Base, 0.f);
			probed = AirProbe::Disarm() && !edge.Refused;
		}

		bool mismatch = false;
		if (probed && edge.Output.What != EdgePolicy::Kind::None)
		{
			// the command itself, the way it goes out
			const TrialResult check = RunTrial(search, PlanOf(search, edge.Output.Move), 0.f);
			mismatch = !SameResult(check, result);
			result = check;
		}

		if (!probed || (mismatch && edge.Output.What == EdgePolicy::Kind::Catch))
		{
			edge.Until = ElapsedMs(search) + EDGE_TRIAL_BUDGET_MS;
			edge.Output = EdgePolicy::Decide(in, EvaluateMove, &edge);
			if (edge.Output.What != EdgePolicy::Kind::None)
				result = RunTrial(search, PlanOf(search, edge.Output.Move), 0.f);
		}

		const EdgePolicy::Output& out = edge.Output;
		const double ms = ElapsedMs(search) - started;
		if (out.What == EdgePolicy::Kind::None || !result.Ok || (result.Landed && !(HeldButtons() & IN_JUMP)))
		{
			run.EdgeTicks = 0;
			EndClimb(result.Ok && result.Landed ? "landing" : "nothing to do there");
			return false;
		}

		const EdgePolicy::Rail* pRail = out.Rail >= 0 && out.Rail < static_cast<int>(in.Rails.size()) ? &in.Rails[out.Rail] : nullptr;
		const WallEdges::Edge* pEdge = pRail ? edges[pRail->Id] : nullptr;

		// ---- the climb, for the log ----
		if (out.What == EdgePolicy::Kind::Catch && !Climb.Active)
		{
			Climb = EdgeClimb{};
			Climb.Active = true;
			Climb.StartZ = Climb.HighestZ = search.Origin.z;
			Climb.Standing = !ducked;

			MESSAGE_INFO("[risebug] on an edge at z %.3f (slope %.2f, %s, triangle %d): gap %.5f, corner %.4f inside of %.4f a command, %.0f -> %.0f u/s along, vz %.1f -> %.1f, at %.1f of %.0f..%.0f, %d tries in %.2f ms (%s), friction %.2f, %zu commands before",
				search.Origin.z, pEdge ? pEdge->Dir.z : 0.f, ducked ? "ducked" : "standing", pEdge ? pEdge->Triangle : 0, in.Gap, pRail ? pRail->Inside : 0.0, out.Step,
				search.AlongX * search.Velocity.x + search.AlongY * search.Velocity.y, search.AlongX * result.Velocity.x + search.AlongY * result.Velocity.y,
				search.Velocity.z, result.Velocity.z, pRail ? pRail->Position : 0.0, pRail ? pRail->From : 0.0, pRail ? pRail->To : 0.0, out.Tries, ms, probed ? "probe" : edge.Refused ? edge.Refused : "trials",
				search.Friction, search.Before.size());
		}

		if (Climb.Active)
		{
			++Climb.Commands;
			Climb.HighestZ = (std::max)(Climb.HighestZ, result.Origin.z);
			Climb.Tries += out.Tries;
			Climb.MostTries = (std::max)(Climb.MostTries, out.Tries);
			Climb.Ms += ms;
			Climb.MostMs = (std::max)(Climb.MostMs, ms);
			Climb.Mismatches += mismatch;
			if (edge.Refused)
			{
				++Climb.Refused;
				Climb.RefusedWhy = edge.Refused;
			}
			Climb.LastZ = search.Origin.z;
			Climb.Face = search.Face;
			Climb.LastMissed = out.Missed;
			Climb.LastTries = out.Tries;
			Climb.Step = out.Step;
			if (pRail)
			{
				Climb.Inside = pRail->Inside;
				Climb.Position = pRail->Position;
				Climb.From = pRail->From;
				Climb.To = pRail->To;
				Climb.Length = pRail->Length;
				Climb.Slope = pRail->Dir.z;
				Climb.Triangle = pEdge ? pEdge->Triangle : 0;
			}

			if (out.What == EdgePolicy::Kind::Catch)
			{
				++Climb.Catches;
				Climb.SinceCatch = 0;
			}
			else
			{
				++Climb.Holds;
				++Climb.SinceCatch;
			}
			Climb.Misses += out.Missed;
		}

		if (out.Missed && Every(EdgeLog, 150))
		{
			const double up = (search.Velocity.z - search.HalfFall) * TICK_F + in.Remainder;
			MESSAGE_INFO("[risebug] an edge at z %.3f did not take: gap %.5f, corner %.4f inside, step %.4f, at %.1f of %.0f..%.0f, velocity %.2f %.2f %.2f (closing %.2f), friction %.2f, z step %.0f/64, %d tries (%d caught) in %.2f ms (%s%s), %d commands on it before (looked ahead: %d of %d, kind %d) -> held, corner %.4f inside",
				search.Origin.z, in.Gap, pRail ? pRail->Inside : 0.0, out.Step, pRail ? pRail->Position : 0.0, pRail ? pRail->From : 0.0, pRail ? pRail->To : 0.0,
				search.Velocity.x, search.Velocity.y, search.Velocity.z, search.Closing, search.Friction, std::nearbyint(up * 64.0), out.Tries, out.Catches, ms,
				probed ? "probe" : edge.Refused ? edge.Refused : "trials", mismatch ? ", mismatch" : "", run.EdgeTicks, Climb.Ahead, Climb.AheadTried, Climb.AheadKind, out.InsideAfter);
		}
		Climb.Ahead = out.Ahead;
		Climb.AheadTried = out.AheadTried;
		Climb.AheadKind = static_cast<int>(out.What);

		bool caught = out.What == EdgePolicy::Kind::Catch;

		Entry entry;
		entry.Ok = true;
		entry.Move = PlanOf(search, out.Move);
		if (!caught && out.Missed && pRail && out.InsideAfter < 0.02 && RescueEdge(search, in, *pRail, entry.Move, entry.Cut, result))
		{
			caught = true;
			Climb.SinceCatch = 0;
			++Climb.Rescued;
		}
		entry.Approach = 0.0;
		entry.Result = result;
		entry.CentreDz = HullCentre(result.Origin.z, result.Ducked) - search.StartCentre;

		++run.Commands;
		run.Rising = caught;
		run.Holding = false;
		run.HaveApproach = false;
		run.Cut = 0.f;
		if (caught)
		{
			++run.EdgeTicks;
			++run.Planned;
			run.Idle = 0;
		}
		else
		{
			++run.Idle;
			if (Climb.SinceCatch > EDGE_LOST)
			{
				run.EdgeTicks = 0;
				EndClimb("lost");
			}
		}

		run.Cut = entry.Cut;
		Take(search, entry, caught);
		State.OnRail = true;
		return true;
	}

	// the way along the wall an edge goes up; search.Along is the wall's own way here, side 1
	float EdgeSide(const Search& search, float alongSpeed, float alongWish, float side)
	{
		for (const WallEdges::Rail& rail : search.Rails)
		{
			const float way = rail.pEdge->Along.x * search.AlongX + rail.pEdge->Along.y * search.AlongY > 0.f ? 1.f : -1.f;

			// on it: a command that went back along it does not end the climb
			if (Climb.Active && rail.Inside > -0.03 && rail.Inside < 3.0 && rail.pEdge->Triangle == Climb.Triangle)
				return way;
			if (alongSpeed * way >= -EDGE_TURN_SPEED && alongWish * way > -0.3f)
				return way;
		}
		return side;
	}

	// the walls around the player and their edges, once a command, also without the key (the lines)
	void ScanEdges(CUserCmd* pCommand)
	{
		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		if (!pPawn || !pPawn->IsEntityAlive())
		{
			WallEdges::Reset();
			return;
		}

		if (ScannedCommand == pCommand->CommandNumber)
			return;

		ScannedCommand = pCommand->CommandNumber;

		float origin[3];
		if (!RunCommandTrial::PredictedOrigin(pPawn, origin))
			return;

		const uint32_t flags = Read<uint32_t>(reinterpret_cast<uintptr_t>(pPawn), Field("C_BaseEntity", "m_fFlags"), 0);
		WallEdges::Update(Vector3D(origin[0], origin[1], origin[2]), (flags & FL_ONGROUND) != 0);
	}

	// the locked part: search, choose, write
	void SearchLocked(Search& search, float alongSpeed)
	{
		RunState& run = State.Run;

		search.RefYaw = (run.Commands >= 1 && Finite(State.Move.Yaw)) ? State.Move.Yaw : Pre.ViewAngles.y;
		if (!search.Save.Save(search.Command, Pre.ViewAngles.y))
			return;

		search.Planner.NormalX = search.NormalX;
		search.Planner.NormalY = search.NormalY;
		search.Planner.AlongX = search.AlongX;
		search.Planner.AlongY = search.AlongY;
		search.Planner.Velocity = search.Velocity;
		search.Planner.RefYaw = search.RefYaw;

		search.StartCentre = HullCentre(search.Origin.z, search.Ducked);
		search.FreeFall = (search.Velocity.z - search.HalfFall) * TICK_F;
		search.FreeVelocityZ = search.Velocity.z - (search.HalfFall + search.HalfFall);

		if (SearchEdge(search))
			return;

		SearchRises(search);
		SearchSequences(search);

		const bool sequence = search.BestSequenceEntry.Ok && search.BestSequence.Lift >= 0.5f;
		const float along = std::fabs(alongSpeed);

		// nothing at all: along the wall
		bool haveGlide = false;
		Entry glide;
		if (!sequence && !search.Rise.Ok && !search.Hold.Ok && !search.HaveCreep)
		{
			glide.Move = MakePlan(search.AlongX, search.AlongY, search.RefYaw, 1.f);
			TrialResult result = RunTrial(search, glide.Move, 0.f);
			if (!result.Ok)
			{
				result = TrialResult{};
				result.Ok = true;
				result.Origin = search.Origin;
				result.Velocity = search.Velocity;
				result.Ducked = search.Ducked;
				haveGlide = true;
			}
			else
				haveGlide = !result.Landed;

			if (haveGlide)
			{
				glide.Ok = true;
				glide.Cut = 0.f;
				glide.Approach = -1.0;
				glide.Result = result;
				glide.Score = 0.f;
				glide.CentreDz = HullCentre(result.Origin.z, result.Ducked) - search.StartCentre;
			}
		}

		if (sequence)
		{
			const Entry& entry = search.BestSequenceEntry;
			++run.Commands;

			char approach[40], cut[40];
			FormatApproach(approach, sizeof(approach), entry.Approach, "as sent last");
			FormatCut(cut, sizeof(cut), entry.Cut);
			const double gapAfter = (static_cast<double>(search.NormalY) * static_cast<double>(entry.Result.Origin.y) +
				static_cast<double>(search.NormalX) * static_cast<double>(entry.Result.Origin.x)) - search.Face;

			MESSAGE_INFO("[risebug] %s (sequence) at z %.3f: gap %.5f, approach %s%s, lift %+.2f over %d commands (lowest %+.2f - the push down first), vz at the end %.1f, first tick vz %.1f -> %.1f, gap -> %.5f; %zu contacts, %d sequences, %d trials%s",
				run.Rising ? "still rising" : "rising", search.Origin.z, search.Gap, approach, cut, search.BestSequence.Lift, search.BestSequence.Commands,
				search.BestSequence.Lowest, search.BestSequence.EndVelocityZ, search.Velocity.z, entry.Result.Velocity.z, gapAfter, search.Contacts.size(),
				search.Sequences, search.Trials, search.BudgetCut ? ", time budget cut" : "");

			++run.Planned;
			run.Idle = 0;
			run.Rising = true;
			run.Holding = false;
			run.HaveApproach = entry.Approach >= 0.0;
			run.Approach = entry.Approach;
			run.Cut = entry.Cut;
			Take(search, entry, true);
			return;
		}

		const Entry* pEntry = nullptr;
		if (search.Rise.Ok)
			pEntry = &search.Rise;
		else if (search.Hold.Ok)
			pEntry = &search.Hold;
		else if (search.HaveCreep)
			pEntry = &search.Creep;
		else if (haveGlide)
			pEntry = &glide;

		if (!pEntry || !pEntry->Ok)
		{
			if (Every(NothingLog, 1000))
				MESSAGE_INFO("[risebug] locked at z %.3f, gap %.5f, %.0f u/s along, vz %.1f: no command rises or stays on the face (%d trials, best boost %.2f u/s, best centre dz %.3f, %d landed%s)",
					search.Origin.z, search.Gap, along, search.Velocity.z, search.Trials, search.BestBoost, search.BestDz, search.Landed, search.BudgetCut ? ", time budget cut" : "");
			EndRun("no command stays on the face");
			return;
		}

		++run.Commands;

		if (search.Rise.Ok)
		{
			const Entry& entry = search.Rise;
			char approach[40], cut[40];
			FormatApproach(approach, sizeof(approach), entry.Approach, "push into a leaning face");
			FormatCut(cut, sizeof(cut), entry.Cut);
			const float alongAfter = std::fabs(search.AlongX * entry.Result.Velocity.x + search.AlongY * entry.Result.Velocity.y);

			MESSAGE_INFO("[risebug] %s at z %.3f (normal %.3f %.3f %.3f): gap %.5f, approach %s%s, %.0f -> %.0f u/s along, vz %.1f -> %.1f, centre %+.3f, %d of %d trials rose",
				run.Rising ? "still rising" : "rising", search.Origin.z, search.NormalX, search.NormalY, search.NormalZ, search.Gap, approach, cut, along, alongAfter,
				search.Velocity.z, entry.Result.Velocity.z, entry.CentreDz, search.Rose, search.Trials);

			++run.Planned;
			run.Idle = 0;
			run.Rising = true;
			run.Holding = false;
			run.HaveApproach = entry.Approach >= 0.0;
			run.Approach = entry.Approach;
			run.Cut = entry.Cut;
			Take(search, entry, true);
			return;
		}

		++run.Idle;

		const ULONGLONG now = GetTickCount64();
		if (now - IdleLog > 1000 || (run.Rising && search.Hold.Ok))
		{
			IdleLog = now;

			char doing[64];
			if (search.Hold.Ok)
				snprintf(doing, sizeof(doing), "holding on the face, %d trials held", search.Held);
			else if (pEntry->Approach >= 0.0)
				snprintf(doing, sizeof(doing), "creeping %.5f toward the face", pEntry->Approach);
			else
				snprintf(doing, sizeof(doing), "gliding along the wall (movement lock)");

			char lift[48];
			if (search.BestSequence.Ok)
				snprintf(lift, sizeof(lift), "%+.2f over %d commands", search.BestSequence.Lift, search.BestSequence.Commands);
			else
				snprintf(lift, sizeof(lift), "-");

			MESSAGE_INFO("[risebug] locked at z %.3f, gap %.5f, %.0f u/s along, vz %.1f: nothing rises (%d trials, best boost %.2f u/s, best centre dz %.3f; %zu contacts, %d sequences, best lift %s%s), %s (%d idle commands)",
				search.Origin.z, search.Gap, along, search.Velocity.z, search.Trials, search.BestBoost, search.BestDz, search.Contacts.size(), search.Sequences,
				lift, search.BudgetCut ? ", time budget cut" : "", doing, run.Idle);
		}

		run.Rising = false;
		run.Holding = search.Hold.Ok;
		Take(search, *pEntry, false);
	}
}

namespace MovementInternal
{
	int RiseBugFired = 0;

	bool RiseBugRising()
	{
		return RiseBugActive && (State.Run.Rising || Climb.Active);
	}

	void RiseBug(CUserCmd* pCommand, const PreState& pre)
	{
		RiseBugActive = false;
		State.Active = false;
		// a cmd's first pass (a reconnect starts the numbers over)
		if (!State.Rechecking)
			State.SentCommand = 0;

		if (pCommand && Variables::Misc::RiseBug)
			ScanEdges(pCommand);

		Search search;
		QueryPerformanceCounter(&search.Started);

		if (!pCommand || !Variables::Misc::RiseBug || !Variables::Misc::RiseBugKey.IsActive())
		{
			Announced = false;
			Abort("Risebug off");
			return;
		}

		if (!Announced)
		{
			Announced = true;
			MESSAGE_INFO("[risebug] on: airborne commands at a wall are searched with RunCommand for a rise; a line is printed when a run locks, every planned rise, every live rise and once a second while nothing rises");
		}

		if (EdgeBugActive || EdgeSkipActive || PixelSurfActive || TextureBugActive)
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

		State.ViewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.ViewAngles.y;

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

		// trace functions / context (the runner's as well)
		if (!AirStuckCore::Ready())
		{
			Abort("no trace context");
			return;
		}

		search.Gravity = Read<float>(pawn, Field("C_BaseEntity", "m_flGravityScale"), 1.f) * Gravity();
		if (!Finite(search.Gravity) || search.Gravity < 1.f)
			search.Gravity = 800.f;

		float standable = StandableNormal();
		if (!Finite(standable) || standable < 0.1f || standable > 1.f)
			standable = STANDABLE_DEFAULT;

		search.HalfFall = search.Gravity * 0.5f * TICK_F;

		const uint32_t processed = Read<uint32_t>(search.Services, Field("CPlayer_MovementServices", "m_nLastCommandNumberProcessed"), 0);

		// on an edge: did the last command do what it was tried to do
		if (State.OnRail && State.ExpectedCommand && State.ExpectedCommand == processed && !State.Rechecking)
		{
			State.ExpectedCommand = 0;
			const Vector3D& told = State.Tested.Origin;
			const float off = std::fabs(told.x - origin.x) + std::fabs(told.y - origin.y) + std::fabs(told.z - origin.z);
			const float turned = std::fabs(State.Tested.Velocity.x - velocity.x) + std::fabs(State.Tested.Velocity.y - velocity.y) + std::fabs(State.Tested.Velocity.z - velocity.z);
			if (off > 0.01f || turned > 0.5f)
			{
				++Climb.Differed;
				if (Every(DifferLog, 250))
					MESSAGE_INFO("[risebug] cmd %u ended elsewhere than tried: %.4f %.4f %.4f (%.2f %.2f %.2f) instead of %.4f %.4f %.4f (%.2f %.2f %.2f), tried with view yaw %.5f, %d steps, buttons 0x%llx%s",
						processed, origin.x, origin.y, origin.z, velocity.x, velocity.y, velocity.z, told.x, told.y, told.z, State.Tested.Velocity.x, State.Tested.Velocity.y, State.Tested.Velocity.z,
						State.TestedYaw, State.TestedSteps, static_cast<unsigned long long>(State.TestedButtons), (flags & FL_ONGROUND) ? ", on the ground" : "");
			}
		}
		const bool duckedNow = Read<bool>(search.Services, Field("CCSPlayer_MovementServices", "m_bDucked"), false);
		FollowLive(processed, origin, velocity, duckedNow, search.HalfFall);

		// the player where the command starts
		search.Origin = origin;
		search.Velocity = velocity;
		uint32_t startFlags = flags;
		float startForward = 0.f, startLeft = 0.f;
		bool startDucked = false;

		const bool started = RunCommandTrial::CommandStart(pController, pPawn, pCommand, [&]()
			{
				float start[3];
				if (RunCommandTrial::PredictedOrigin(pPawn, start))
					search.Origin = Vector3D(start[0], start[1], start[2]);
				else
					search.Origin = Vector3D(NAN, NAN, NAN);
				search.Velocity = Read<Vector3D>(pawn, Field("C_BaseEntity", "m_vecAbsVelocity"), Vector3D(NAN, NAN, NAN));
				startFlags = Read<uint32_t>(pawn, Field("C_BaseEntity", "m_fFlags"), 0);

				// not finite counts as no move
				const float forward = Read<float>(search.Services, Field("CPlayer_MovementServices", "m_flCmdForwardMove"), 0.f);
				const float left = Read<float>(search.Services, Field("CPlayer_MovementServices", "m_flCmdLeftMove"), 0.f);
				startForward = Finite(forward) ? forward : 0.f;
				startLeft = Finite(left) ? left : 0.f;
				startDucked = Read<bool>(search.Services, Field("CCSPlayer_MovementServices", "m_bDucked"), false);
				search.JumpTick = Read<int>(search.Services, Field("CCSPlayer_MovementServices", "m_nLastJumpTick"), 0);

				// of the command's start: with commands before it that are not predicted yet the services are still behind
				AirMove(search.Services, search.Planner.WishSpeed, search.Planner.Accel);
				search.Friction = PositiveOr(Read<float>(search.Services, Field("CPlayer_MovementServices_Humanoid", "m_flSurfaceFriction"), 1.f), 1.f);
				search.Remainder = Read<float>(search.Services, Field("CCSPlayer_MovementServices", "m_flAccumulatedJumpError"), 0.f);
			});

		if (!started || !Finite(search.Origin) || !Finite(search.Velocity) || !RunCommandTrial::Unpredicted(pController, pPawn, pCommand, search.Before))
		{
			Abort("command start unavailable");
			return;
		}

		State.StartForward = startForward;
		State.StartLeft = startLeft;
		search.Ducked = startDucked;

		PlayerHull(pawn, search.Services, search.Mins, search.Maxs);

		if (startFlags & FL_ONGROUND)
		{
			Abort("landed");
			return;
		}

		RunState& run = State.Run;

		// ---- the wall ----
		float nearest = 1e9f;
		bool found = false;
		Vector3D normal(0.f, 0.f, 0.f);
		float flatX = 0.f, flatY = 0.f;

		// the face of a wall, from an eighth of a unit in front
		const auto measure = [&](float nx, float ny) -> double
			{
				const float closing = (std::max)((search.Velocity.x * nx + search.Velocity.y * ny) * -TICK_F, 0.f);
				const float length = closing + (run.Locked ? 16.125f : 8.125f);
				const Vector3D start(nx * 0.125f + search.Origin.x, ny * 0.125f + search.Origin.y, search.Origin.z);
				const Vector3D end(start.x - nx * length, start.y - ny * length, search.Origin.z);

				CGameTrace trace{};
				TraceHull("risebug gap", start, end, search.Mins, search.Maxs, trace);
				if (ValidHit(trace) && trace.Fraction > 0.f)
				{
					const float flat = std::hypot(trace.Normal.x, trace.Normal.y);
					if (flat * 0.9f < nx * trace.Normal.x + ny * trace.Normal.y && std::fabs(trace.Normal.z) < standable)
					{
						const double fraction = static_cast<double>(trace.Fraction);
						const double y = (static_cast<double>(end.y) - static_cast<double>(start.y)) * fraction + static_cast<double>(start.y);
						const double x = (static_cast<double>(end.x) - static_cast<double>(start.x)) * fraction + static_cast<double>(start.x);
						WallEdges::See(trace, start, end, search.Origin);
						return static_cast<double>(ny) * y + static_cast<double>(nx) * x - 0.03125;
					}
				}
				return NAN;
			};

		// the edges of a wall that the player comes onto (`at`: where the hull's middle touches it)
		const auto railsOf = [&](float nx, float ny, double at, std::vector<WallEdges::Rail>& rails)
			{
				WallEdges::Find(nx, ny, at - 16.0 * (std::fabs(static_cast<double>(nx)) + std::fabs(static_cast<double>(ny))), search.Origin, search.Maxs.z, rails,
					Climb.Active || Variables::Misc::RiseBugMinLength <= 0);
				rails.erase(std::remove_if(rails.begin(), rails.end(), [&](const WallEdges::Rail& rail)
					{
						return rail.Inside < -0.03 && !ComesOver(search, rail);
					}), rails.end());
			};

		// of several walls the one with an edge that carries, the nearest edge first. Also when one is held that has none
		// (a corner, the next side of a pillar).
		const auto better = [&](const std::vector<Met>& walls, float& nx, float& ny, Vector3D& n) -> bool
			{
				double best = 64.0;
				bool any = false;
				for (const Met& met : walls)
				{
					if (std::fabs(met.Normal.z) >= 0.01f)
						continue;

					float x = met.FlatX, y = met.FlatY;
					SnapAxis(x, y);
					const double at = measure(x, y);
					if (!std::isfinite(at))
						continue;

					std::vector<WallEdges::Rail> rails;
					railsOf(x, y, at, rails);
					const double gap = static_cast<double>(y) * search.Origin.y + static_cast<double>(x) * search.Origin.x - at;
					for (const WallEdges::Rail& rail : rails)
					{
						const double cost = std::fabs(rail.Inside) + gap * 4.0 + (rail.Position < 0.0 ? -rail.Position * 0.25 : 0.0);
						if (cost < best)
						{
							best = cost;
							any = true;
							nx = x;
							ny = y;
							n = met.Normal;
						}
					}
				}
				return any;
			};

		if (!run.Locked)
		{
			std::vector<Met> walls;
			for (int i = 0; i < 8; ++i)
			{
				const float angle = static_cast<float>(i) * 45.f * DEG_TO_RAD;
				Probe(search, cosf(angle), sinf(angle), standable, nearest, normal, flatX, flatY, found, &walls);
			}

			if (Length2D(search.Velocity) > 1.f)
				Probe(search, search.Velocity.x, search.Velocity.y, standable, nearest, normal, flatX, flatY, found, &walls);

			if (walls.size() > 1)
				better(walls, flatX, flatY, normal);
		}
		else
			Probe(search, -run.NormalX, -run.NormalY, standable, nearest, normal, flatX, flatY, found);

		double face = NAN;
		if (found)
		{
			SnapAxis(flatX, flatY);

			if (run.Locked)
			{
				flatX = run.NormalX;
				flatY = run.NormalY;
			}

			face = measure(flatX, flatY);
		}

		// held at a wall without an edge, another one within reach has some
		if (run.Locked && !Climb.Active)
		{
			std::vector<WallEdges::Rail> rails;
			if (std::isfinite(face))
				railsOf(flatX, flatY, face, rails);

			if (rails.empty())
			{
				std::vector<Met> walls;
				const bool locked = run.Locked;
				run.Locked = false;
				float ignored = 1e9f, otherX = 0.f, otherY = 0.f;
				Vector3D otherNormal(0.f, 0.f, 0.f);
				bool any = false;
				for (int i = 0; i < 8; ++i)
				{
					const float angle = static_cast<float>(i) * 45.f * DEG_TO_RAD;
					Probe(search, cosf(angle), sinf(angle), standable, ignored, otherNormal, otherX, otherY, any, &walls);
				}

				if (better(walls, otherX, otherY, otherNormal) && otherX * run.NormalX + otherY * run.NormalY < 0.999f)
				{
					// locked on it below
					flatX = otherX;
					flatY = otherY;
					normal = otherNormal;
					found = true;
					face = measure(flatX, flatY);
					EndRun("another wall has an edge that carries");
				}
				else
					run.Locked = locked;
			}
		}

		if (!Climb.Active)
		{
			// the wall that is held has edges ahead, the trace gave something else or nothing: it is where it was
			std::vector<WallEdges::Rail> rails;
			if (run.Locked && std::isfinite(run.Face) && (!std::isfinite(face) || std::fabs(face - run.Face) > 0.02 || std::fabs(normal.z) >= 0.01f))
			{
				railsOf(run.NormalX, run.NormalY, run.Face, rails);
				if (!rails.empty())
				{
					flatX = run.NormalX;
					flatY = run.NormalY;
					face = run.Face;
					normal = Vector3D(flatX, flatY, 0.f);
					found = true;
				}
			}

			// no edge on what was found: one the fall comes onto, its wall may not be at the hull yet
			if (rails.empty() && std::isfinite(face) && std::fabs(normal.z) < 0.01f)
				railsOf(flatX, flatY, face, rails);
			if (rails.empty())
			{
				float comingX = 0.f, comingY = 0.f;
				double comingFace = NAN;
				if (WallEdges::Coming(search.Origin, search.Velocity, search.Maxs.z, search.Gravity, comingX, comingY, comingFace))
				{
					if (run.Locked && comingX * run.NormalX + comingY * run.NormalY < 0.99999f)
						EndRun("another wall has an edge that carries");
					else if (run.Locked)
					{
						run.NormalX = comingX;
						run.NormalY = comingY;
						run.Face = comingFace;
					}
					flatX = comingX;
					flatY = comingY;
					face = comingFace;
					normal = Vector3D(flatX, flatY, 0.f);
					found = true;
				}
			}
		}

		// climbing: the edge's own plane came back, or nothing: the wall is where it was
		if (Climb.Active && run.Locked && std::isfinite(Climb.Face) && (!std::isfinite(face) || std::fabs(face - Climb.Face) > 0.1 || std::fabs(normal.z) >= 0.01f))
		{
			flatX = run.NormalX;
			flatY = run.NormalY;
			face = Climb.Face;
			++Climb.OtherPlanes;
		}

		if (!std::isfinite(face))
		{
			if (Every(NoWallLog, 1000))
				MESSAGE_INFO("[risebug] airborne at z %.1f, vz %.1f, %.0f u/s: %s", search.Origin.z, search.Velocity.z, Length2D(search.Velocity),
					found ? "a wall was probed but its face could not be measured (start inside it or out of traces)" : "no wall within 8.0 units of the hull");
			EndRun(run.Locked ? "the wall is gone" : "no wall");
			return;
		}

		search.NormalX = flatX;
		search.NormalY = flatY;
		search.NormalZ = normal.z;
		search.Face = face;
		search.Gap = (static_cast<double>(flatY) * static_cast<double>(search.Origin.y) + static_cast<double>(flatX) * static_cast<double>(search.Origin.x)) - face;
		search.AlongX = -flatY;
		search.AlongY = flatX;

		search.Closing = -(static_cast<double>(flatY) * static_cast<double>(search.Velocity.y) + static_cast<double>(flatX) * static_cast<double>(search.Velocity.x));

		const float alongSpeed = search.AlongX * search.Velocity.x + search.AlongY * search.Velocity.y;

		// the edges of this wall that can carry (a wall that leans has none: the hull's corner is not at it)
		// `face` is where the hull's middle would touch, the wall itself is half a hull behind it.
		if (std::fabs(normal.z) < 0.01f || Climb.Active)
		{
			railsOf(flatX, flatY, face, search.Rails);
		}

		// nothing here that is long enough: the plain list would go up the short ones as well
		if (Variables::Misc::RiseBugMinLength > 0 && search.Rails.empty() && !Climb.Active)
		{
			EndRun("no edge of the minimum length");
			return;
		}

		float wishX, wishY;
		HeldWish(HeldButtons(), pre.ViewAngles.y, wishX, wishY);
		const float alongWish = search.AlongX * wishX + search.AlongY * wishY;

		if (!run.Locked)
		{

			if ((std::max)(search.Gap, 0.0) * 64.0 < search.Closing - search.Planner.Accel)
			{
				if (Every(ClosingLog, 1000))
					MESSAGE_INFO("[risebug] wall %.4f off the hull at z %.1f: closing on it at %.0f u/s, more than the key can take off in a tick - the wall's clip takes this one",
						search.Gap, search.Origin.z, search.Closing);
				return;
			}

			const float closing = (std::max)((search.Velocity.x * flatX + search.Velocity.y * flatY) * -TICK_F, 0.f);
			if (!(std::fabs(alongSpeed) >= (search.Rails.empty() ? LOCK_SPEED : 0.f)) || !(search.Gap <= static_cast<double>(closing + 8.f)))
			{
				if (Every(SpeedLog, 1000))
					MESSAGE_INFO("[risebug] wall (normal %.3f %.3f %.3f) %.4f off the hull at z %.1f, vz %.1f: %.0f u/s along it, a run needs %.0f (the rise is made of that speed)",
						normal.x, normal.y, normal.z, search.Gap, search.Origin.z, search.Velocity.z, std::fabs(alongSpeed), LOCK_SPEED);
				return;
			}

			const float side = std::fabs(alongWish) > 0.3f ? (alongWish >= 0.f ? 1.f : -1.f) : (alongSpeed >= 0.f ? 1.f : -1.f);

			run.Locked = true;
			run.NormalX = flatX;
			run.NormalY = flatY;
			run.Side = side;
			run.StartZ = search.Origin.z;
			run.Peak = search.Origin.z;
			run.Rising = false;
			run.Holding = false;
			run.Commands = 0;
			run.Planned = 0;
			run.Idle = 0;
			run.HaveApproach = false;
			run.Face = face;

			MESSAGE_INFO("[risebug] locked on the wall at z %.3f (normal %.3f %.3f %.3f): gap %.5f, %.0f u/s along it (%s), vz %.1f, %s, %zu edges that carry ahead",
				search.Origin.z, normal.x, normal.y, normal.z, search.Gap, std::fabs(alongSpeed),
				side * alongSpeed >= 0.f ? "the way it goes" : "against the velocity, the keys point back", search.Velocity.z, startDucked ? "ducked" : "standing", search.Rails.size());
		}

		// slow enough to be turned: the way the edge goes up
		if (!search.Rails.empty() && std::fabs(alongSpeed) < EDGE_TURN_SPEED)
			run.Side = EdgeSide(search, alongSpeed, alongWish, run.Side);

		if (run.Side < 0.f)
		{
			search.AlongX = -search.AlongX;
			search.AlongY = -search.AlongY;
		}

		SearchLocked(search, alongSpeed);

		RiseBugActive = State.Active;
	}

	// The plan once more, as the last thing that touches the cmd (everything after Movement::Run and every
	// later pass builds the movement again). True: this cmd is the risebug's.
	bool WriteRiseBug(CUserCmd* pCommand)
	{
		if (!RiseBugActive || !State.Active || State.Command != pCommand->CommandNumber || !Variables::Misc::RiseBug)
			return false;

		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;

		// A later pass carries the mouse and keys moved since the first, and the pawn is part way into the tick: a new trial starts from
		// the wrong place. The first pass's cmd goes out again (as WriteHeadSurf)
		const bool later = State.SentCommand == pCommand->CommandNumber;
		constexpr uint64_t FIRST = IN_JUMP | IN_SPRINT;
		if (later)
		{
			if (pBase->ViewAngles)
			{
				*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pBase->ViewAngles) + 0x10) |= 3;
				pBase->ViewAngles->Angle.x = State.SentView.x;
				pBase->ViewAngles->Angle.y = State.SentView.y;
			}
			pCommand->ButtonState.Value = (pCommand->ButtonState.Value & ~FIRST) | (State.SentButtons[0] & FIRST);
			pCommand->ButtonState.ValueChanged = (pCommand->ButtonState.ValueChanged & ~FIRST) | (State.SentButtons[1] & FIRST);
			pCommand->ButtonState.ValueScroll = (pCommand->ButtonState.ValueScroll & ~FIRST) | (State.SentButtons[2] & FIRST);
		}
		else
		{
			State.SentCommand = pCommand->CommandNumber;
			State.SentView = pBase->ViewAngles ? pBase->ViewAngles->Angle : Vector3D(Pre.ViewAngles.x, State.ViewYaw, 0.f);
			State.SentButtons[0] = pCommand->ButtonState.Value;
			State.SentButtons[1] = pCommand->ButtonState.ValueChanged;
			State.SentButtons[2] = pCommand->ButtonState.ValueScroll;
		}
		const float viewYaw = later ? State.SentView.y : pBase->ViewAngles ? pBase->ViewAngles->Angle.y : State.ViewYaw;
		ApplyMove(pCommand, State.StartForward, State.StartLeft, viewYaw, State.Move, State.Cut, SILENT);
		DropEmptySteps(pCommand);
		SyncButtons(pCommand);
		MoveRebuiltCommand = pCommand->CommandNumber;
		if (later)
			return true;

		// On an edge the last bits of the yaw decide. The view turned since the search, or the cmd got other steps: run what goes
		// out once more, and search with exactly this cmd when it no longer does the same.
		if (State.OnRail && !State.Rechecking && (viewYaw != State.TestedYaw || pCommand->ButtonState.Value != State.TestedButtons || StepCount(pCommand) != State.TestedSteps))
		{
			C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
			CCSPlayerController* pController = Globals::LocalPlayerController;
			std::vector<CUserCmd*> before;
			if (pPawn && pController && RunCommandTrial::Unpredicted(pController, pPawn, pCommand, before))
			{
				++Climb.Rechecked;
				const uintptr_t services = Read<uintptr_t>(reinterpret_cast<uintptr_t>(pPawn), Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
				TrialResult now;
				AirStuckCore::Run(pController, pPawn, pCommand, before, 1, [&](int) -> bool
					{
						now.Ok = ReadAfter(pPawn, services, now);
						return true;
					}, true);

				if (!SameResult(now, State.Tested))
				{
					++Climb.Replanned;
					State.Rechecking = true;
					RiseBug(pCommand, Pre);
					State.Rechecking = false;

					// nothing any more: what was planned is still the best there is
					if (!State.Active)
					{
						State.Active = true;
						RiseBugActive = true;
					}
				}
				else
				{
					State.TestedYaw = viewYaw;
					State.TestedButtons = pCommand->ButtonState.Value;
					State.TestedSteps = StepCount(pCommand);
				}
			}
		}

		return true;
	}

	void DrawRiseBug()
	{
		if (!Variables::Misc::RiseBug || !Variables::Misc::RiseBugVisualise)
			return;

		WallEdges::Draw();

		// the simple picture is the lines alone
		if (Variables::Misc::RiseBugSimple || GetTickCount64() >= State.DrawUntil)
			return;

		const Colors color = State.ShownHit ? Colors(255, 210, 60, 255) : State.ShownPlanned ? Colors(91, 214, 128, 255) : Colors(170, 180, 195, 220);

		// the hull's foot, a tenth up
		const float feetZ = State.Feet.z + 0.1f;
		const float x = State.Feet.x, y = State.Feet.y;
		const Vector3D corners[4] = {
			Vector3D(x - State.HalfX, y - State.HalfY, feetZ), Vector3D(x + State.HalfX, y - State.HalfY, feetZ),
			Vector3D(x + State.HalfX, y + State.HalfY, feetZ), Vector3D(x - State.HalfX, y + State.HalfY, feetZ) };
		for (int i = 0; i < 4; ++i)
			DrawWorldLine(corners[i], corners[(i + 1) & 3], color, 1.5f);

		// the wall's normal where the hull meets it
		const Vector3D wall(State.WallX, State.WallY, State.CentreZ);
		const float normalLength = std::sqrt(State.NormalX * State.NormalX + State.NormalY * State.NormalY);
		const float nx = normalLength > 0.f ? State.NormalX / normalLength : 0.f;
		const float ny = normalLength > 0.f ? State.NormalY / normalLength : 0.f;
		if (State.NormalX * State.NormalX + State.NormalY * State.NormalY > 1e-06f)
			DrawWorldLine(wall, Vector3D(wall.x + nx * 12.f, wall.y + ny * 12.f, wall.z), color, 1.5f);

		// how high it came
		const Vector3D bottom(State.WallX, State.WallY, State.StartFeetZ);
		const Vector3D top(State.WallX, State.WallY, feetZ);
		if (std::fabs(feetZ - State.StartFeetZ) > 0.25f)
		{
			DrawWorldLine(bottom, top, color, 2.f);
			const float tx = -State.NormalY * 4.f, ty = State.NormalX * 4.f;
			DrawWorldLine(Vector3D(bottom.x - tx, bottom.y - ty, bottom.z), Vector3D(bottom.x + tx, bottom.y + ty, bottom.z), color, 1.5f);
			DrawWorldLine(Vector3D(top.x - tx, top.y - ty, top.z), Vector3D(top.x + tx, top.y + ty, top.z), color, 1.5f);
		}

		const Vector3D& v = State.Velocity;
		const float speed = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
		if (speed > 2.f)
			DrawWorldArrow(Vector3D(x, y, State.CentreZ), Vector3D(v.x / speed, v.y / speed, v.z / speed), std::clamp(speed * 0.25f, 10.f, 48.f), color);
	}
}
