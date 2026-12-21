#include "../shared/air_model.h"
#include "../leg_surf/knobs.h"
#include "../leg_surf/leg_surf_internal.h"
#include "../../prediction/prediction.h"

#include <algorithm>
#include <cstring>

// ---- pixelsurf ----
//
// Falling along the side of a ledge with the hull 1/32 off it, the bottom of the hull catches on the ledge's top edge every tick: the
// speed falls to the -6.25 of half a tick's gravity and stays there. Near a ledge (its side within 8 units of the hull, its top at most
// 128 below the feet) the way along the wall is tried with the game's own movement on a copy of the player, up to 32 ticks ahead:
// one number s (-1 .. 1) says how much of the air acceleration goes off the wall or into it, the one in the middle of those that hold
// goes into the command; while nothing holds yet the hull is brought to the 1/32.

using namespace TrickCore;

namespace
{
	constexpr float SKIN = 0.03125f;
	constexpr int TRIAL_TICKS = 32;
	constexpr int MAX_SIM_TICKS = 320;
	constexpr double BUDGET_MS = 3.0;
	constexpr double HOLD_BUDGET_MS = 5.0;
	constexpr double NATIVE_ROOM_MS = 1.5;      // of the hold budget kept for the wall search after the native fallback (4 trials)
	constexpr double SEAM_MS = 2.0;             // past the hold budget: the wide native set at a joint of a flush wall
	constexpr int OWN_TRACES = 160;             // of a command, the far ring of directions has 112 more
	constexpr int FAR_TRACES = 112;
	constexpr int TRACE_BUDGET = 900 - 24;      // traces a command (the last 24 are not for the assists)
	// per ride cmd diag (12-10..12-14 hull hunt: server end, tick compare + ps-context trials, steered / native / yaw lines): ~7 trials a cmd
	constexpr bool RIDE_DIAG = false;

	// what a way along the wall came to
	enum Kind : uint8_t
	{
		Nothing = 0, // the ticks ran out
		Holds = 1,
		Falls = 2,   // past the ledge, or off it
		Lands = 3    // on it, or pushed up
	};

	struct Trial
	{
		float S = 0.f;
		uint8_t What = Nothing;
		int Slips = 0;      // ticks on the edge in a row
		int FirstSlip = 0;
		int FirstTouch = 0; // the first tick next to the ledge, near its height
		int LastTick = 0;
	};

	struct PressStep
	{
		uint64_t Buttons = 0;
		bool Pressed = false;
		float When = 0.f;
		bool operator==(const PressStep&) const = default;
	};

	struct PixelState
	{
		bool Locked = false;
		bool Far = false;
		float ViewYaw = 0.f;
		bool HitLogged = false;
		int Slips = 0;
		float LastVz = 0.f;
		float PlanYaw = 0.f;        // the move's yaw; forward / left in its frame
		float PlanForward = 0.f;
		float PlanLeft = 0.f;
		float PlanCut = 0.f;
		float PlanTurn = 0.f;
		bool Hold = false;          // the plan held in its trial
		float S = 0.f;
		bool Bracket = false;
		float Low = 0.f;
		float High = 0.f;
		float NormalX = 0.f;
		float NormalY = 0.f;
		Vector3D Point;
		float LedgeZ = 0.f;
		float GradX = 0.f;          // a ramp's top, LedgeZ is its height where the origin was then
		float GradY = 0.f;
		float AnchorX = 0.f;
		float AnchorY = 0.f;

		// the cmd the plan is in, written again on every later pass, and the surf's numbers for the log
		uint32_t Command = 0;
		bool WriteAgain = false;
		float StartForward = 0.f;
		float StartLeft = 0.f;
		int Held = 0;
		int Backs = 0;
		int Boosts = 0;             // boosted commands of the surf, and what they gained along
		float Gain = 0.f;
		int Seconds = 0;            // commands taken on a 2nd+ pick after the game's movement refused the first
		int Natives = 0;            // commands the model said fall, the game's movement held
		StrafePhases Phases;       // zigzag boost of the plan
		float HeldSpeed = 0.f;
		float HeldZ = 0.f;
		float ViewPitch = NAN;
		uint64_t FirstButtons[3] = {};  // value / changed / scroll as the first pass's trial ran them
		PressStep FirstPresses[16];     // jump / duck steps as the first pass's trial ran them
		int FirstPressCount = 0;
	};

	PixelState State;
	int TracesLeft = 0;
	ULONGLONG SlowLog = 0;
	ULONGLONG WhyLog = 0;
	ULONGLONG AccelLog = 0;
	ULONGLONG CutLog = 0;
	ULONGLONG KeptLog = 0;
	ULONGLONG CrossLog = 0;
	ULONGLONG KickLog = 0;
	const char* SteerWhy = "";          // why the last command was not steered
	float LiveOff[5] = {};              // last SameLive: live - model x y z vz, landed live
	int NativeTried = 0;                // native fallback trials of this command
	MovePlan CrossCatch;                // crossing cmd: a game trial's catch, sent only when the wall search holds none
	bool HaveCrossCatch = false;
	bool HeldAbove = false;             // this cmd: perched on a higher top than the measured ledge (kerb step)
	MovePlan AbovePushes[4];            // pushes off the wall for HeldAbove, tried when the wall search's pick lands
	char NativeDiag[640] = {};          // diag 12-11: each native trial's end this command
	int NativeDiagLen = 0;
	char WayDiag[900] = {};             // diag 12-11: FindWay trials this command
	int WayDiagLen = 0;
	void NoteWayTrial(const char* tag, float s, uint8_t what, int slips, int firstSlip, int lastTick)
	{
		static const char* WHAT[4] = { "none", "HOLD", "fall", "land" };
		if (WayDiagLen < static_cast<int>(sizeof(WayDiag)) - 60)
			WayDiagLen += std::snprintf(WayDiag + WayDiagLen, sizeof(WayDiag) - WayDiagLen, " %s%+.3f:%s %d/%d-%d", tag, s, WHAT[what & 3], slips, firstSlip, lastTick);
	}
	bool OnRidge = false;               // the last measured top tilts across the side

	// a plan: forward / left in the frame of a yaw
	struct Way
	{
		float Yaw = 0.f;
		float Forward = 0.f;
		float Left = 0.f;
		float Cut = 0.f;  // the tick in two pieces, the second one into another direction
		float Turn = 0.f;
		StrafePhases Phases; // zigzag boost
	};

	// The same direction with one whole key: the server rounds forward / left to whole keys, so the wall search's part keys (it
	// uses them while slower than the air's 30) would go out as one of eight directions.
	MovePlan PlanOf(const Way& way)
	{
		MovePlan plan;
		plan.Yaw = way.Yaw;
		plan.Left = way.Left;
		plan.CutTurn = way.Turn;
		if (way.Forward != 0.f || (way.Left != 1.f && way.Left != -1.f && way.Left != 0.f))
		{
			const float direction = way.Yaw + std::atan2(way.Left, way.Forward) * 57.295776f;
			plan.Left = way.Left >= 0.f ? 1.f : -1.f;
			plan.Yaw = WrapYaw(direction - plan.Left * 90.f);
		}
		return plan;
	}

	struct Search
	{
		CUserCmd* Command = nullptr;
		C_CSPlayerPawn* Pawn = nullptr;
		CCSPlayerController* Controller = nullptr;
		uintptr_t Services = 0;
		std::vector<CUserCmd*> Before;
		CommandSave Save;
		LARGE_INTEGER Started{};

		Vector3D Origin;
		Vector3D Velocity;
		Vector3D Mins, Maxs;
		float Standable = 0.7f;
		float Reach = 0.f;  // rising: how far over the feet the apex goes (ledges up to there are found)
		float Turn = 0.f;   // the mouse this cmd, deg (+ = left)
		bool NoLock = false;    // NextFace: a fresh search, not the locked ledge
		float SkipX = 0.f;      // NextFace: the face that ended, not taken again
		float SkipY = 0.f;
		Vector3D SkipPoint;
		float AheadX = 0.f;     // NextFace: the face is measured this far ahead, where the hull crosses the ledge's height
		float AheadY = 0.f;

		// the traces
		int Used = 0;
		int Limit = OWN_TRACES;
		bool OutOfTraces = false;
		bool Far = false;       // over 8 u off: only the fly-in may use it
		float MaxGap = 8.f;

		// the ledge
		bool Found = false;
		float Score = 10000.f;
		float NormalX = 0.f;
		float NormalY = 0.f;
		Vector3D Point;
		float LedgeZ = 0.f;
		float Gap = 0.f;
		float GradX = 0.f;  // a ramp's top: its rise per unit, 0 0 level
		float GradY = 0.f;

		// the trials
		int SimTicks = 0;
		bool OutOfBudget = false;
		bool Slipping = false;
		int Needed = 4;
		float WallYaw = 0.f;
		float WishSpeed = 30.f;
		float Along = 0.f;
		float MaxAngle = 90.f;
		float MinAngle = 0.f;
		float Side = 1.f;
		std::vector<Trial> Trials;
		Trial Best;
		bool HaveBest = false;

		float GapOf(const Vector3D& origin, float nx, float ny, const Vector3D& point) const
		{
			const float halfX = (std::max)(std::fabs(Mins.x), std::fabs(Maxs.x));
			const float halfY = (std::max)(std::fabs(Mins.y), std::fabs(Maxs.y));
			return ((origin.x - point.x) * nx + (origin.y - point.y) * ny) - (std::fabs(nx) * halfX + std::fabs(ny) * halfY);
		}
	};

	// ---- ramps: a walkable top tilted along the wall, the side square to it. In the frame sheared by
	// the slope the ride is a level one: heights under the hull's uphill corner (a box rests on a slope by it), vz less the slope's.
	// Level: both gradients 0, every value below exactly the level one. ----

	float SlopeVz(float gradX, float gradY, const Vector3D& velocity)
	{
		return velocity.z - (gradX * velocity.x + gradY * velocity.y);
	}

	// how much higher the top is under the uphill corner than under the origin
	float CornerLift(float gradX, float gradY)
	{
		return (std::fabs(gradX) + std::fabs(gradY)) * 16.f;
	}

	// the ledge's height (LedgeZ: under the origin) where the origin is now, as the locked one goes on
	float StateLedgeAt(const Vector3D& origin)
	{
		return State.LedgeZ + State.GradX * (origin.x - State.AnchorX) + State.GradY * (origin.y - State.AnchorY);
	}

	void ReportHeld(const char* why)
	{
		if (State.Held > 0)
			MESSAGE_INFO("[ps] surf over: %d commands on the edge (z %.2f, %.0f u/s), the gap taken back %d times, %d boosted (%+.1f u/s), %d on a 2nd pick, %d native only: %s", State.Held, State.HeldZ,
				State.HeldSpeed, State.Backs, State.Boosts, State.Gain, State.Seconds, State.Natives, why);
		State.Held = 0;
		State.Backs = 0;
		State.Boosts = 0;
		State.Gain = 0.f;
		State.Seconds = 0;
		State.Natives = 0;
	}

	void Reset(const char* why)
	{
		ReportHeld(why);
		State.Locked = false;
		State.Hold = false;
		State.Bracket = false;
		State.Slips = 0;
		State.HitLogged = false;
		State.LastVz = 0.f;
		State.WriteAgain = false;
	}

	double ElapsedMs(const Search& search)
	{
		LARGE_INTEGER now, frequency;
		QueryPerformanceCounter(&now);
		QueryPerformanceFrequency(&frequency);
		return static_cast<double>(now.QuadPart - search.Started.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
	}

	bool InBudget(Search& search)
	{
		if (search.SimTicks < MAX_SIM_TICKS && ElapsedMs(search) < (State.Held > 0 ? HOLD_BUDGET_MS : BUDGET_MS))
			return true;
		search.OutOfBudget = true;
		return false;
	}

	// ---- the ledge ----

	bool SmallBox(Search& search, const char* caller, const Vector3D& start, const Vector3D& end, CGameTrace& trace)
	{
		if (search.Used >= search.Limit || TracesLeft < 1)
		{
			search.OutOfTraces = true;
			return false;
		}

		++search.Used;
		--TracesLeft;
		TraceHull(caller, start, end, Vector3D(-0.125f, -0.125f, 0.f), Vector3D(0.125f, 0.125f, 0.125f), trace);
		return true;
	}

	struct Floor
	{
		bool Ok = false; // something to stand on
		float Z = 0.f;
	};

	// what is under a point, from 12 over the feet to 128 under them
	Floor FloorAt(Search& search, float x, float y)
	{
		Floor out;
		CGameTrace trace{};
		const Vector3D start(x, y, search.Origin.z + 12.f + search.Reach), end(x, y, search.Origin.z - 128.f);
		if (!SmallBox(search, "pixelsurf floor", start, end, trace) || !ValidHit(trace))
			return out;

		out.Ok = trace.Normal.z >= search.Standable;
		out.Z = start.z + (end.z - start.z) * trace.Fraction;
		return out;
	}

	// the ledge begins between the two
	bool Begins(const Floor& far_, const Floor& near_)
	{
		return far_.Ok && (!near_.Ok || near_.Z + 3.f < far_.Z);
	}

	// the side of a ledge that begins between two distances of a direction. False: no traces left.
	bool LookAtSide(Search& search, float dirX, float dirY, float ledgeZ, float dz, float nearBy, float farOff, const float* heights, int count)
	{
		for (int i = 0; i < 7; ++i)
		{
			if (TracesLeft < 1 || search.Used >= search.Limit)
				break;

			const float middle = (nearBy + farOff) * 0.5f;
			const Floor floor = FloorAt(search, search.Origin.x + dirX * middle, search.Origin.y + dirY * middle);
			if (floor.Ok && std::fabs(floor.Z - ledgeZ) <= 2.f)
				farOff = middle;
			else
				nearBy = middle;
		}

		for (int i = 0; i < count; ++i)
		{
			const Vector3D start(search.Origin.x, search.Origin.y, ledgeZ - heights[i]);
			const Vector3D end(search.Origin.x + dirX * (farOff + 2.f), search.Origin.y + dirY * (farOff + 2.f), start.z);
			CGameTrace trace{};
			if (!SmallBox(search, "pixelsurf side", start, end, trace))
				return false;

			if (!ValidHit(trace) || !(std::fabs(trace.Normal.z) < 0.2f))
				continue;

			float nx = trace.Normal.x, ny = trace.Normal.y;
			const float squared = nx * nx + ny * ny;
			if (!(squared > 0.25f))
				continue;

			const float scale = 1.f / std::sqrt(squared);
			nx *= scale;
			ny *= scale;
			SnapAxis(nx, ny);
			if (!(-dirX * nx - dirY * ny >= 0.75f))
				continue;

			const float support = (std::fabs(nx) + std::fabs(ny)) * 0.125f;
			const Vector3D point(start.x + (end.x - start.x) * trace.Fraction - support * nx, start.y + (end.y - start.y) * trace.Fraction - support * ny, ledgeZ);
			// NextFace: the plane that ended (a joint a degree off is another plane, taken)
			if ((search.SkipX != 0.f || search.SkipY != 0.f) && nx * search.SkipX + ny * search.SkipY > 0.99998f &&
				std::fabs((point.x - search.SkipPoint.x) * nx + (point.y - search.SkipPoint.y) * ny) < 0.1f)
				break;
			const float gap = search.GapOf(search.Origin, nx, ny, point);
			if (std::fabs(gap) <= search.MaxGap)
			{
				const float score = (std::max)(dz, 0.f) * 0.005f + std::fabs(gap - SKIN);
				if (score < search.Score)
				{
					search.Score = score;
					search.NormalX = nx;
					search.NormalY = ny;
					search.Point = point;
					search.LedgeZ = ledgeZ;
					search.Gap = gap;
					search.Found = true;
				}
			}
			break;
		}

		return true;
	}

	void FindLedge(Search& search)
	{
		static const float HEIGHTS[2] = { 1.f, 0.25f };

		// jumping from a floor under it (de_nuke railings, 50 over the floor): its top is over feet + 12, the floor probes started
		// in it and locked on a ledge that is not there
		search.Reach = 0.f;
		if (search.Velocity.z > 0.f && State.Held < 1)
		{
			const float gravity = Read<float>(reinterpret_cast<uintptr_t>(search.Pawn), Field("C_BaseEntity", "m_flGravityScale"), 1.f) * Gravity();
			if (Finite(gravity) && gravity >= 1.f)
				search.Reach = (std::min)(search.Velocity.z * search.Velocity.z / (2.f * gravity), 80.f);
		}

		// the one it is at
		if (State.Locked && search.Reach <= 0.f && !search.NoLock)
		{
			const float gap = search.GapOf(search.Origin, State.NormalX, State.NormalY, State.Point);
			const float ledgeZ = StateLedgeAt(search.Origin);
			const float dz = search.Origin.z - ledgeZ;
			if (std::fabs(gap) <= (State.Far ? 32.f : 8.f) && dz <= 128.f && dz >= -8.f)
			{
				search.Far = std::fabs(gap) > 8.f;
				search.NormalX = State.NormalX;
				search.NormalY = State.NormalY;
				search.Point = State.Point;
				search.LedgeZ = ledgeZ;
				search.GradX = State.GradX;
				search.GradY = State.GradY;
				search.Gap = gap;
				search.Found = true;
				return;
			}
		}

		// 16 directions, 12 and 20 units out
		for (int i = 0; i < 16; ++i)
		{
			if (TracesLeft < 2 || search.Limit - 2 < search.Used)
				break;

			const float angle = static_cast<float>(i) * 360.f * 0.0625f * 0.017453292f;
			const float c = cosf(angle), s = sinf(angle);
			const Floor nearBy = FloorAt(search, search.Origin.x + c * 12.f, search.Origin.y + s * 12.f);
			const Floor farOff = FloorAt(search, search.Origin.x + c * 20.f, search.Origin.y + s * 20.f);
			if (!Begins(farOff, nearBy))
				continue;

			const float dz = search.Origin.z - farOff.Z;
			if (!(dz >= -8.f - search.Reach && dz <= 128.f))
				continue;

			if (!LookAtSide(search, c, s, farOff.Z, dz, 12.f, 20.f, HEIGHTS, 1))
				break;
		}

		if (search.Found || search.OutOfTraces)
			return;

		// a narrow one: right at the hull
		search.Limit += FAR_TRACES;
		const float halfX = (std::max)(std::fabs(search.Mins.x), std::fabs(search.Maxs.x));
		const float halfY = (std::max)(std::fabs(search.Mins.y), std::fabs(search.Maxs.y));
		for (int i = 0; i < 16; ++i)
		{
			if (TracesLeft < FAR_TRACES || search.Limit - 2 < search.Used)
				break;

			const float angle = static_cast<float>(i) * 360.f * 0.0625f * 0.017453292f;
			const float c = cosf(angle), s = sinf(angle);
			const float support = std::fabs(c) * halfX + std::fabs(s) * halfY;
			const Floor base = FloorAt(search, search.Origin.x + (support - 4.f) * c, search.Origin.y + (support - 4.f) * s);

			float before = support - 4.f;
			for (float step : { -2.f, 0.f, 2.f, 4.f })
			{
				const float at = support + step;
				const Floor floor = FloorAt(search, search.Origin.x + at * c, search.Origin.y + at * s);
				if (!Begins(floor, base))
				{
					before = at;
					continue;
				}

				const float dz = search.Origin.z - floor.Z;
				if (dz >= -8.f - search.Reach && dz <= 128.f && !LookAtSide(search, c, s, floor.Z, dz, before, at, HEIGHTS, 2))
					return;
				break;
			}
		}
	}

	constexpr float FAR_GAP = 24.f;

	// none at the hull: rings further out, for the fly-in. The nearest side
	void FarLedge(Search& search)
	{
		static const float HEIGHTS[1] = { 1.f };
		search.Limit = search.Used + 160;
		search.MaxGap = FAR_GAP;
		search.OutOfTraces = false;
		for (int i = 0; i < 16; ++i)
		{
			const float angle = static_cast<float>(i) * 360.f * 0.0625f * 0.017453292f;
			const float c = cosf(angle), s = sinf(angle);
			// (behind the flight)
			if (c * search.Velocity.x + s * search.Velocity.y < -0.4f * Length2D(search.Velocity))
				continue;
			float before = 18.f;
			Floor base = FloorAt(search, search.Origin.x + c * before, search.Origin.y + s * before);
			for (float at = 26.f; at < FAR_GAP + 24.f && TracesLeft > 24 && search.Limit - 12 > search.Used; at += 8.f)
			{
				const Floor floor = FloorAt(search, search.Origin.x + c * at, search.Origin.y + s * at);
				if (Begins(floor, base))
				{
					const float dz = search.Origin.z - floor.Z;
					if (dz >= 4.f && dz <= 128.f)
						LookAtSide(search, c, s, floor.Z, dz, before, at, HEIGHTS, 1);
					break;
				}
				base = floor;
				before = at;
			}
		}
		search.Far = search.Found;
	}

	// A ledge of faces a degree or two apart (nuke's roofs, the silo): the face under the hull's leading corner once the wall turns
	// toward it. Lab 12-06: every draw of the crossing "lands" there, the leading corner is over the next face's top by then.
	// (a wall that turns away stays on the old face until the hull is past it, as before)
	void FollowTurn(Search& search)
	{
		const float nx = search.NormalX, ny = search.NormalY;
		const float along = search.Velocity.x * -ny + search.Velocity.y * nx;
		if (std::fabs(along) < 30.f || search.GradX != 0.f || search.GradY != 0.f || TracesLeft < 1)
			return;

		const float tx = along > 0.f ? -ny : ny, ty = along > 0.f ? nx : -nx;
		const float cx = std::fabs(nx) > 0.3f ? (nx > 0.f ? -16.f : 16.f) : (tx > 0.f ? 16.f : -16.f);
		const float cy = std::fabs(ny) > 0.3f ? (ny > 0.f ? -16.f : 16.f) : (ty > 0.f ? 16.f : -16.f);
		const float box = (std::fabs(nx) + std::fabs(ny)) * 0.125f;
		const float out = 2.f + box + (std::max)(-search.Gap, 0.f), in = search.Gap + 2.f;
		const Vector3D start(search.Origin.x + cx + nx * out, search.Origin.y + cy + ny * out, search.LedgeZ - 0.75f);
		const Vector3D end(search.Origin.x + cx - nx * in, search.Origin.y + cy - ny * in, start.z);
		CGameTrace trace{};
		--TracesLeft;
		TraceHull("pixelsurf turn", start, end, Vector3D(-0.125f, -0.125f, 0.f), Vector3D(0.125f, 0.125f, 0.125f), trace);
		if (!ValidHit(trace) || std::fabs(trace.Normal.z) >= 0.2f)
			return;

		float hx = trace.Normal.x, hy = trace.Normal.y;
		const float length = std::sqrt(hx * hx + hy * hy);
		if (!(length > 0.5f))
			return;
		hx /= length;
		hy /= length;
		SnapAxis(hx, hy);
		const float same = hx * nx + hy * ny;
		// 0.4 to 3 degrees, and leaning against the way the hull goes: nearer ahead. (the silo's 6 a face: lab falls 133 -> 128 with those)
		if (same < 0.9986f || same > 0.99998f || hx * tx + hy * ty >= 0.f)
			return;

		// not while the hull still rides the old face by its other corner (lab: taken 1.16 off the new one, the ride ended 27 units early)
		const float support = (std::fabs(hx) + std::fabs(hy)) * 0.125f;
		const Vector3D point(start.x + (end.x - start.x) * trace.Fraction - support * hx, start.y + (end.y - start.y) * trace.Fraction - support * hy, search.LedgeZ);
		const float gap = search.GapOf(search.Origin, hx, hy, point);
		if (gap > search.Gap + 0.01f)
			return;

		search.NormalX = hx;
		search.NormalY = hy;
		search.Point = point;
		search.Gap = gap;
		static ULONGLONG turnLog = 0;
		if (Every(turnLog, 250))
			MESSAGE_INFO("[ps] the wall turns %.2f degrees toward the hull: its next face taken (gap %.4f)", std::acos((std::min)(same, 1.f)) * 57.295776f, search.Gap);
	}

	// ---- the way along the wall ----

	Way WayFor(const Search& search, float s)
	{
		Way out;
		float angle = search.MaxAngle - (search.MaxAngle - search.MinAngle) * std::fabs(s);
		const float sign = s >= 0.f ? -search.Side : search.Side;
		if (search.Along <= search.WishSpeed)
		{
			angle = (90.f - angle) * sign * 0.017453292f;
			out.Forward = cosf(angle);
			out.Left = sinf(angle);
			out.Yaw = search.WallYaw;
			if (std::fabs(out.Forward) < 1e-5f)
				out.Forward = 0.f;
			if (std::fabs(out.Left) < 1e-5f)
				out.Left = 0.f;
		}
		else
		{
			out.Yaw = WrapYaw((s >= 0.f ? search.Side : -search.Side) * angle + search.WallYaw);
			out.Left = sign;
		}
		return out;
	}

	void Put(Search& search, const Way& way, float startForward, float startLeft)
	{
		const MovePlan plan = PlanOf(way);
		ApplyMove(search.Command, startForward, startLeft, State.ViewYaw, plan, way.Cut, true);
		if (way.Phases.Count > 0)
			ApplyPhases(search.Command, plan.Yaw, way.Phases);
		DropEmptySteps(search.Command);
		SyncButtons(search.Command);
	}

	constexpr uint64_t PRESS_KEYS = IN_JUMP | IN_DUCK;

	int PressSteps(CUserCmd* pCommand, PressStep* out, int max)
	{
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		int n = 0;
		for (int i = 0; pBase->SubtickMoves.pRep && i < StepCount(pCommand) && i < pBase->SubtickMoves.pRep->nAllocatedSize; ++i)
		{
			const CSubtickMoveStep* pStep = pBase->SubtickMoves.pRep->tElements[i];
			if (!pStep || !(pStep->CachedBits & MOVESTEP_BITS_BUTTON) || !(pStep->Buttons & PRESS_KEYS))
				continue;
			if (n < max)
				out[n] = { pStep->Buttons & PRESS_KEYS, pStep->Pressed, pStep->When };
			++n;
		}
		return n;
	}

	// one tick thrown off the side while still "on the edge" (live 12-11 nuke hull kerbs: real holds vz -5.6..-6.9; this tick
	// +0.067 out, vz -7.1..-8.0, free fall next; or +0.02 out and 0.11..0.13 down, z holds within 1/64): the death tick, never a hold
	constexpr float KICK_OUT = 0.045f;
	constexpr float KICK_DROP = 0.05f;
	constexpr float KICK_VZ = -7.f;
	// picks, drop only: live 12-14 vz -7.00 + 0.11 down died; +0.047 out at -6.8..-7.0 is the hull sawtooth (12 of 16 survived)
	constexpr float KICK_VZ_PICK = -6.75f;
	bool Kicked(const Search& search, const Vector3D& after, const Vector3D& velocity, bool landed, float dropVz = KICK_VZ)
	{
		const float vz = SlopeVz(search.GradX, search.GradY, velocity);
		// level tops only (lab: ramp 84 -> 83 with ramps in)
		if (landed || search.GradX != 0.f || search.GradY != 0.f || vz >= dropVz)
			return false;
		const float before = search.GapOf(search.Origin, search.NormalX, search.NormalY, search.Point);
		return (vz < KICK_VZ && search.GapOf(after, search.NormalX, search.NormalY, search.Point) - before > KICK_OUT) ||
			(search.Velocity.z > KICK_VZ && after.z < search.Origin.z - KICK_DROP);
	}

	// a joint between two blocks over a level ledge: the next block's end stops the box dead while it is inside the skin
	bool Stopped(const Search& search, const Vector3D& velocity)
	{
		const float before = hypotf(search.Velocity.x, search.Velocity.y);
		return !OnRidge && search.GradX == 0.f && search.GradY == 0.f && before > 30.f && hypotf(velocity.x, velocity.y) < 0.4f * before;
	}

	Trial RunTrial(Search& search, const Way& way, int ticks)
	{
		Trial out;
		if (!InBudget(search))
			return out;

		search.Save.Restore(search.Command);
		Put(search, way, State.StartForward, State.StartLeft);

		float beforeVz = search.Velocity.z;
		float beforeZ = search.Origin.z;
		bool slipping = search.Slipping;

		RunCommandTrial::Run(search.Controller, search.Pawn, search.Command, search.Before, ticks, [&](int tick) -> bool
			{
				++search.SimTicks;

				TrialResult after;
				if (!ReadAfter(search.Pawn, search.Services, after))
					return true;

				out.LastTick = tick;
				if (tick == 1 && Kicked(search, after.Origin, after.Velocity, after.Landed))
				{
					out.What = Falls;
					return true;
				}
				const float dz = after.Origin.z - search.LedgeZ;
				if (after.Landed)
				{
					out.What = dz >= -2.f ? Lands : Falls;
					return true;
				}
				if (dz < -8.f)
				{
					out.What = Falls;
					return true;
				}

				const float vz = after.Velocity.z;
				bool slip = false;
				if (dz <= 2.f && std::fabs(search.GapOf(after.Origin, search.NormalX, search.NormalY, search.Point)) <= 2.f)
				{
					if (out.FirstTouch == 0)
						out.FirstTouch = tick;

					slip = vz <= 0.5f && vz >= -8.f && (beforeVz <= -15.f || (slipping && std::fabs(after.Origin.z - beforeZ) <= 1.f));
				}

				if (slip)
				{
					slipping = true;
					++out.Slips;
					if (out.FirstSlip == 0)
						out.FirstSlip = tick;
					if (out.Slips >= search.Needed)
					{
						out.What = Holds;
						return true;
					}
				}
				else if (out.Slips > 0)
				{
					out.What = (vz > 0.5f || dz > 2.f) ? Lands : Falls;
					return true;
				}
				else
				{
					slipping = false;
				}

				beforeVz = vz;
				beforeZ = after.Origin.z;

				if (!InBudget(search))
					return true;

				// the tick after it is the same command again
				static const uint32_t forward = Field("CPlayer_MovementServices", "m_flCmdForwardMove");
				static const uint32_t left = Field("CPlayer_MovementServices", "m_flCmdLeftMove");
				Put(search, way, Read<float>(search.Services, forward, 0.f), Read<float>(search.Services, left, 0.f));
				return false;
			}, false);

		if (!search.Slipping && out.What == Nothing && out.Slips > 1 && out.LastTick >= ticks)
			out.What = Holds;

		search.Save.Restore(search.Command);
		return out;
	}

	// a trial that counts
	Trial Try(Search& search, float s, int ticks)
	{
		Trial out = RunTrial(search, WayFor(search, s), ticks);
		out.S = s;
		search.Trials.push_back(out);
		NoteWayTrial("", s, out.What, out.Slips, out.FirstSlip, out.LastTick);

		bool better = !search.HaveBest;
		if (!better)
		{
			const bool holds = out.What == Holds, bestHolds = search.Best.What == Holds;
			if (holds != bestHolds)
				better = holds;
			else if (out.Slips != search.Best.Slips)
				better = out.Slips > search.Best.Slips;
			else
				better = out.Slips >= 1 && out.FirstSlip < search.Best.FirstSlip;
		}

		if (better)
		{
			search.Best = out;
			search.HaveBest = true;
		}
		return out;
	}

	std::vector<Trial> Sorted(const Search& search)
	{
		std::vector<Trial> out = search.Trials;
		std::stable_sort(out.begin(), out.end(), [](const Trial& a, const Trial& b) { return a.S < b.S; });
		return out;
	}

	// between one that falls and one that lands there is one that holds
	bool Between(const std::vector<Trial>& sorted, float& a, float& b, uint8_t& what)
	{
		for (size_t i = 1; i < sorted.size(); ++i)
		{
			const uint8_t one = sorted[i - 1].What, two = sorted[i].What;
			if ((one == Falls && two == Lands) || (one == Lands && two == Falls))
			{
				a = sorted[i - 1].S;
				b = sorted[i].S;
				what = one;
				return true;
			}
		}
		return false;
	}

	// the last one that holds on the way from one that does to one that does not
	float Edge(Search& search, float good, float bad, int ticks)
	{
		for (int i = 0; i < 6 && InBudget(search); ++i)
		{
			const float middle = (good + bad) * 0.5f;
			const Trial trial = Try(search, middle, ticks);
			if (trial.What == Nothing)
				break;
			if (trial.What == Holds)
				good = middle;
			else
				bad = middle;
		}
		return good;
	}

	float Middle(Search& search, float low, float high, float below, float above, int ticks, float& outLow, float& outHigh)
	{
		outLow = below < low ? Edge(search, low, below, ticks) : low;
		outHigh = high < above ? Edge(search, high, above, ticks) : high;
		return (outLow + outHigh) * 0.5f;
	}

	// the speed off the wall after one tick
	float AwayAfter(Search& search, float s)
	{
		float out = NAN;
		search.Save.Restore(search.Command);
		Put(search, WayFor(search, s), State.StartForward, State.StartLeft);
		RunCommandTrial::Run(search.Controller, search.Pawn, search.Command, search.Before, 1, [&](int) -> bool
			{
				++search.SimTicks;
				TrialResult after;
				if (ReadAfter(search.Pawn, search.Services, after))
					out = after.Velocity.x * search.NormalX + after.Velocity.y * search.NormalY;
				return true;
			}, false);
		search.Save.Restore(search.Command);
		return out;
	}

	// to 1/32 off the wall
	float Approach(Search& search, float s)
	{
		if (!InBudget(search))
			return s;

		const float still = AwayAfter(search, 0.f);
		if (!Finite(still))
			return 0.f;

		const float target = std::clamp((SKIN - search.Gap) * 16.f, -16.f, 16.f);
		const float off = still - target;
		if (!(std::fabs(off) > 0.05f))
			return 0.f;

		// s 1 goes into the wall, -1 off it
		const bool into = target < still;
		float low = into ? 0.f : -1.f;
		float high = into ? 1.f : 0.f;
		if (!InBudget(search))
			return (low + high) * 0.5f;

		const float end = into ? 1.f : -1.f;
		const float there = AwayAfter(search, end);
		if (!Finite(there))
			return (low + high) * 0.5f;

		const float left = there - target;
		float atLow = into ? off : left;
		float atHigh = into ? left : off;
		if (std::fabs(left) <= 0.05f || !(atLow > 0.f) || !(atHigh < 0.f))
			return end;

		int side = 0;
		float middle = end;
		for (int i = 0; i < 12; ++i)
		{
			if (!(high - low > 0.000244140625f) || !InBudget(search))
				break;

			middle = (low * atHigh - high * atLow) / (atHigh - atLow);
			if (!Finite(middle) || middle <= low || high <= middle)
				middle = (low + high) * 0.5f;

			const float away = AwayAfter(search, middle);
			if (!Finite(away))
				break;

			const float now = away - target;
			if (std::fabs(now) <= 0.05f)
				return middle;

			if (now > 0.f)
			{
				low = middle;
				atLow = now;
				if (side < 0)
					atHigh *= 0.5f;
				side = -1;
			}
			else
			{
				high = middle;
				atHigh = now;
				if (side > 0)
					atLow *= 0.5f;
				side = 1;
			}
		}

		return middle;
	}

	// ---- the search ----

	// what goes into the command, and whether it holds
	Way FindWay(Search& search, bool same)
	{
		const float before = same ? State.S : 0.f;
		const auto choose = [&](float s, bool hold) -> Way
			{
				State.Hold = hold;
				State.S = s;
				return WayFor(search, s);
			};
		const auto approach = [&]() -> Way
			{
				const float s = Approach(search, before);
				if (!search.OutOfBudget)
					State.Bracket = false;
				return choose(s, false);
			};

		// the plan it has still holds
		if (same && State.Hold)
		{
			Way kept;
			kept.Yaw = State.PlanYaw;
			kept.Forward = State.PlanForward;
			kept.Left = State.PlanLeft;
			const Trial trial = RunTrial(search, kept, TRIAL_TICKS);
			NoteWayTrial("kept", State.S, trial.What, trial.Slips, trial.FirstSlip, trial.LastTick);
			if (trial.What == Holds || (trial.What == Nothing && search.OutOfBudget))
			{
				State.Hold = true;
				return kept;
			}
		}

		if (!InBudget(search))
			return choose(before, false);

		// half a second away at most
		const float gravity = Read<float>(reinterpret_cast<uintptr_t>(search.Pawn), Field("C_BaseEntity", "m_flGravityScale"), 1.f) * Gravity();
		const float fall = (Finite(gravity) && gravity >= 1.f) ? gravity * 0.5f * 0.5f * -0.5f : -100.f;
		if ((std::min)(search.Velocity.z * 0.5f + fall, 0.f) + search.Origin.z - search.LedgeZ > 26.f)
			return approach();

		// straight along
		const Trial first = Try(search, 0.f, TRIAL_TICKS);
		if (first.What == Holds)
		{
			State.Bracket = true;
			State.Low = 0.f;
			State.High = 0.f;
			return choose(0.f, true);
		}
		if (first.What == Nothing && first.FirstTouch < 1 && first.Slips < 1)
			return approach();

		const int reach = first.LastTick + search.Needed;
		const int ticks = reach < 27 ? (std::max)(reach, 6) + 6 : TRIAL_TICKS;

		float a = 0.f, b = 0.f;
		uint8_t what = Nothing;
		bool scan = true;
		if (same && State.Bracket)
		{
			const float low = State.Low, high = State.High;
			if (InBudget(search))
				Try(search, std::clamp((low + high) * 0.5f, -1.f, 1.f), ticks);
			const float width = (std::max)(high - low, 0.03f);
			if (InBudget(search))
				Try(search, std::clamp(low - width, -1.f, 1.f), ticks);
			if (InBudget(search))
				Try(search, std::clamp(high + width, -1.f, 1.f), ticks);
			scan = search.Best.What != Holds && !Between(Sorted(search), a, b, what);
		}

		if (scan)
		{
			for (float s : { -0.875f, -0.625f, -0.375f, -0.125f, 0.125f, 0.375f, 0.625f, 0.875f })
			{
				if (!InBudget(search))
					break;
				Try(search, s, ticks);
			}
		}

		const std::vector<Trial> sorted = Sorted(search);
		const float best = search.Best.S;

		if (search.Best.What == Holds)
		{
			float low = best, high = best, s = best;
			int at = -1;
			for (size_t i = 0; i < sorted.size() && at < 0; ++i)
			{
				if (sorted[i].S == best)
					at = static_cast<int>(i);
			}

			if (at >= 0)
			{
				// all of those next to it that hold too, then how far it goes on both sides
				int from = at, to = at;
				while (from > 0 && sorted[from - 1].What == Holds)
					--from;
				while (to + 1 < static_cast<int>(sorted.size()) && sorted[to + 1].What == Holds)
					++to;

				const float below = from > 0 ? sorted[from - 1].S : sorted[from].S;
				const float above = to + 1 < static_cast<int>(sorted.size()) ? sorted[to + 1].S : sorted[to].S;
				const float middle = Middle(search, sorted[from].S, sorted[to].S, below, above, ticks, low, high);
				if (InBudget(search) && Try(search, middle, ticks).What == Holds)
					s = middle;
			}

			State.Bracket = true;
			State.Low = (std::min)(low, high);
			State.High = (std::max)(low, high);
			return choose(s, true);
		}

		if (!Between(sorted, a, b, what))
		{
			if (search.Best.Slips < 1)
				return approach();

			State.Bracket = true;
			State.Low = best;
			State.High = best;
			return choose(best, false);
		}

		// between one that falls and one that lands
		for (int i = 0; i < 12 && InBudget(search); ++i)
		{
			const float s = (a + b) * 0.5f;
			const Trial trial = Try(search, s, ticks);
			if (trial.What == Holds)
			{
				float low, high;
				const float middle = Middle(search, s, s, (std::min)(a, b), (std::max)(a, b), ticks, low, high);
				float out = s;
				if (InBudget(search) && Try(search, middle, ticks).What == Holds)
					out = middle;

				State.Bracket = true;
				State.Low = (std::min)(low, high);
				State.High = (std::max)(low, high);
				return choose(out, true);
			}

			if (trial.What == what)
				a = s;
			else if (trial.What == Falls || trial.What == Lands)
				b = s;
			else
				break;
		}

		State.Bracket = true;
		State.Low = (std::min)(a, b);
		State.High = (std::max)(a, b);
		return choose(search.Best.Slips < 1 ? (a + b) * 0.5f : search.Best.S, false);
	}

	// ---- the crossing of the ledge's height, steered exactly ----
	//
	// A command that takes the hull past the ledge's top is caught on it while the hull is beside its side within the trace's 1/32 and
	// goes a hair into it; it stays there for as long as every command goes into it by at least a float's step and the way to the
	// side is not used up. The speed across the wall can be set to any value with one key, so the hull is
	// brought to the middle of the 1/32 while it falls and the crossing is picked with the movement's model. The wall search (above)
	// is for everything this does not find.

	constexpr float ENTRY_GAP = 0.021f;
	constexpr float HOVER_GAP = 0.0276f;
	constexpr float RISE_FAR = 8.f, RISE_PART = 0.1f, RISE_OFF = 2.f; // rising under the top: standoff = part of the height left, at most off
	constexpr double DRAW_MS = 1.4;
	constexpr double BACK_MS = 1.6;
	constexpr double LOOK_MS = 1.2;     // the approach's look into the command that crosses the ledge
	constexpr float ON_EDGE_SPEED = -8.f;

	struct Rim
	{
		AirModel::Rules Air;
		AirModel::Player Start;
		float Face = 0.f;    // normal . point of the ledge's side
		float Top = 0.f;
		float Support = 16.f;
		float AlongX = 0.f;
		float AlongY = 0.f;
		float Accel = 11.71875f;
		float Least = 0.02f; // u/s into the wall that still moves the hull at all (a float's step at these coordinates)
		float GradX = 0.f;   // a ramp's top: Top is its height at TopX TopY, rising by these per unit
		float GradY = 0.f;
		float TopX = 0.f;
		float TopY = 0.f;
		float WallX = 0.f;   // out of the side, for the gradient along it
		float WallY = 0.f;
		bool Ridge = false;  // the top tilts across the side (a roof): Top is the edge's own height
	};

	float GapTo(const Search& search, const Rim& edge, const Vector3D& origin)
	{
		return origin.x * search.NormalX + origin.y * search.NormalY - edge.Support - edge.Face;
	}

	// the gradient along the side only: the edge is where the side meets the top, a tilt across the wall does not move it
	void AlongGrad(const Rim& edge, float& gx, float& gy)
	{
		const float across = edge.GradX * edge.WallX + edge.GradY * edge.WallY;
		gx = edge.GradX - across * edge.WallX;
		gy = edge.GradY - across * edge.WallY;
	}

	// the top under the hull's uphill corner (level: Top)
	float TopAt(const Rim& edge, const Vector3D& origin)
	{
		float gx, gy;
		AlongGrad(edge, gx, gy);
		const float ux = gx > 0.f ? 16.f : gx < 0.f ? -16.f : 0.f;
		const float uy = gy > 0.f ? 16.f : gy < 0.f ? -16.f : 0.f;
		return edge.Top + gx * (origin.x + ux - edge.TopX) + gy * (origin.y + uy - edge.TopY);
	}

	float EdgeVz(const Rim& edge, const AirModel::Player& player)
	{
		return SlopeVz(edge.GradX, edge.GradY, player.Velocity);
	}

	// the ledge's side and top without the 1/32 the traces keep
	bool Measure(Search& search, Rim& edge)
	{
		const float nx = search.NormalX, ny = search.NormalY;
		const float box = (std::fabs(nx) + std::fabs(ny)) * 0.125f;
		edge.Support = std::fabs(nx) * 16.f + std::fabs(ny) * 16.f;
		edge.WallX = nx;
		edge.WallY = ny;

		// where the hull is nearest to it: a corner, or the middle of a side
		const float cx = (std::fabs(nx) > 0.001f ? (nx > 0.f ? -16.f : 16.f) : 0.f) + search.AheadX;
		const float cy = (std::fabs(ny) > 0.001f ? (ny > 0.f ? -16.f : 16.f) : 0.f) + search.AheadY;
		const float out = 2.f + box + (std::max)(-search.Gap, 0.f);
		const float in = search.Gap + 2.f;

		// (a side of the hull: its middle, else its ends - the ledge may begin or end there)
		const bool flat = std::fabs(nx) <= 0.001f || std::fabs(ny) <= 0.001f;
		const int places = flat ? 3 : 1;
		float sx = cx, sy = cy;
		const auto findFace = [&](float lift) -> bool
			{
				for (int i = 0; i < places * 2; ++i)
				{
					const float down = i < places ? 0.75f : 0.3f;
					const float shift = i % places == 0 ? 0.f : i % places == 1 ? 14.f : -14.f;
					sx = cx + (std::fabs(nx) <= 0.001f ? shift : 0.f);
					sy = cy + (std::fabs(ny) <= 0.001f ? shift : 0.f);
					const Vector3D start(search.Origin.x + sx + nx * out, search.Origin.y + sy + ny * out, search.LedgeZ + search.GradX * sx + search.GradY * sy - down + lift);
					const Vector3D end(search.Origin.x + sx - nx * in, search.Origin.y + sy - ny * in, start.z);
					CGameTrace trace{};
					--TracesLeft;
					TraceHull("pixelsurf face", start, end, Vector3D(-0.125f, -0.125f, 0.f), Vector3D(0.125f, 0.125f, 0.125f), trace);
					if (!ValidHit(trace) || trace.Normal.x * nx + trace.Normal.y * ny < 0.99f)
						continue;

					const float x = start.x + (end.x - start.x) * trace.Fraction, y = start.y + (end.y - start.y) * trace.Fraction;
					edge.Face = x * nx + y * ny - box - SKIN;
					return true;
				}
				return false;
			};

		// A ramp not measured yet: LedgeZ came from a floor probe off to a side, on a slope units off the edge under the hull (lab
		// 12-05: 1481 face and 930 top misses on 60 nuke ramps). Lower faces and a wide top only when the level way found nothing, and
		// only a sloped top is taken from them.
		// (not on a ride: a level one's seam keeps its last measure, a floor tilted beside it must not take over)
		const bool unknown = search.GradX == 0.f && search.GradY == 0.f && State.Held < 1;
		bool searched = false;
		if (!findFace(0.f))
		{
			if (!unknown || !(findFace(-4.f) || findFace(-8.f) || findFace(-12.f)))
				return false;
			searched = true;
		}

		const Vector3D corner(search.Origin.x + sx, search.Origin.y + sy, 0.f);
		const float inside = corner.x * nx + corner.y * ny - edge.Face + 1.f;
		const float ledgeZ = search.LedgeZ + search.GradX * sx + search.GradY * sy;
		const float window = 4.f + CornerLift(search.GradX, search.GradY) * 2.f;
		Vector3D over(corner.x - nx * inside, corner.y - ny * inside, ledgeZ + window);
		Vector3D under(over.x, over.y, ledgeZ - window);
		CGameTrace trace{};
		--TracesLeft;
		TraceHull("pixelsurf top", over, under, Vector3D(-0.125f, -0.125f, 0.f), Vector3D(0.125f, 0.125f, 0.125f), trace);
		if (!ValidHit(trace) || (searched && trace.Normal.z >= 0.9999f))
		{
			if (!unknown)
				return false;
			over.z = ledgeZ + 16.f;
			under.z = ledgeZ - 28.f;
			trace = CGameTrace{};
			--TracesLeft;
			TraceHull("pixelsurf ramp top", over, under, Vector3D(-0.125f, -0.125f, 0.f), Vector3D(0.125f, 0.125f, 0.125f), trace);
			if (!ValidHit(trace) || trace.Normal.z >= 0.9999f)
				return false;
		}

		const float hit = over.z + (under.z - over.z) * trace.Fraction;
		edge.GradX = edge.GradY = 0.f;
		if (trace.Normal.z >= 0.9999f)
		{
			edge.Top = hit - SKIN;
			return true;
		}

		if (trace.Normal.z < search.Standable)
			return false;
		// a roof's ridge or eave: the top tilted across the side only. The edge itself is level, 1 unit out of where the trace came down
		// (nuke roofs, lab 12-06: 32 of 191 falls caught, every miss "no side or no level top")
		if (std::fabs(trace.Normal.x * nx + trace.Normal.y * ny) > 0.02f)
		{
			const float gx = -trace.Normal.x / trace.Normal.z, gy = -trace.Normal.y / trace.Normal.z;
			const float outward = gx * nx + gy * ny;
			if (std::fabs(gx - outward * nx) + std::fabs(gy - outward * ny) > 0.02f)
				return false;
			const float top = hit - (std::fabs(gx) + std::fabs(gy)) * 0.125f - SKIN / trace.Normal.z + outward;
			// mid-ride: a tilted thing lying on a level ledge is not the ledge
			if (State.Held > 0 && std::fabs(top + SKIN - search.LedgeZ) > 0.2f)
				return false;
			edge.Top = top;
			edge.Ridge = true;
			return true;
		}
		// a ramp: walkable and tilted along the side
		edge.GradX = -trace.Normal.x / trace.Normal.z;
		edge.GradY = -trace.Normal.y / trace.Normal.z;
		// the small box sat on the slope by its uphill corner, the trace 1/32 off the plane
		edge.Top = hit - CornerLift(edge.GradX, edge.GradY) * 0.125f / 16.f - SKIN / trace.Normal.z;
		edge.TopX = over.x;
		edge.TopY = over.y;
		return true;
	}

	// the key that changes the speed across the wall by this much (> 0: into it), as the game will have its direction
	MovePlan KeyFor(const Search& search, const Rim& edge, const AirModel::Player& player, float target, float& x, float& y, float part = 1.f)
	{
		MovePlan plan;
		x = y = 0.f;
		plan.Yaw = State.ViewYaw;
		if (std::fabs(target) < 0.0002f)
			return plan;

		AirPlanner planner;
		planner.NormalX = search.NormalX;
		planner.NormalY = search.NormalY;
		planner.AlongX = edge.AlongX;
		planner.AlongY = edge.AlongY;
		planner.Velocity = player.Velocity;
		planner.WishSpeed = search.WishSpeed;
		planner.Accel = edge.Accel * player.Friction * part;
		planner.RefYaw = State.ViewYaw;
		planner.NothingForZero = true;
		if (!planner.For(target, plan))
			plan = MakePlan(target > 0.f ? -search.NormalX : search.NormalX, target > 0.f ? -search.NormalY : search.NormalY, State.ViewYaw, 1.f);

		plan.Yaw = ReachableYaw(State.ViewYaw, plan.Yaw);
		const float radians = plan.Yaw * 0.017453292f;
		x = -sinf(radians) * plan.Left;
		y = cosf(radians) * plan.Left;
		const float length = std::sqrt(x * x + y * y);
		if (length > 0.f)
		{
			x /= length;
			y /= length;
		}
		return plan;
	}

	// the speed off the wall that brings the hull to the gap wanted and still can be stopped there
	float SpeedTo(float off, float brake = 0.f, bool soft = false)
	{
		// the offset in one tick, at most 45 (lab 12-05 nuke: the old 11 + half, at most 27, came too late 41 times; 643 vs 629 of 756 caught)
		float speed = (std::min)(std::fabs(off) * 64.f, 45.f);
		// soft: the last tick no faster than the next can stop: 45 there ran into the wall and shook out and in for 3 ticks (lab 12-21: 716 -> 70 flips)
		if (soft && speed > 22.f)
			speed = (std::min)((std::max)(std::fabs(off) * 32.f, 22.f), 45.f);
		// rising (air friction 0.25) only brake u/s a tick: no faster than still stops in the offset, else over the top and landed
		if (brake > 0.f)
			speed = (std::min)(speed, std::sqrt(2.25f * brake * brake + 128.f * brake * std::fabs(off)) - 1.5f * brake);
		return off > 0.f ? -speed : speed;
	}

	struct Ahead
	{
		int Held = 0;        // commands caught in a row
		bool Lands = false;
		float Gap = 0.f;
		MovePlan First;
		float Cut = 0.f;
		AirModel::Player After; // the first command's end
	};

	bool OnEdge(const Rim& edge, const AirModel::Player& player)
	{
		const float height = player.Origin.z - TopAt(edge, player.Origin);
		const float vz = EdgeVz(edge, player);
		return vz > ON_EDGE_SPEED && vz <= 2.f && height > -0.2f && height < 0.2f;
	}

	// from a command that begins at the edge or crosses its height: `into` in the first, `then` in the ones after it
	Ahead Look(Search& search, Rim& edge, const AirModel::Player& start, float into, float then, int ticks)
	{
		Ahead out;
		AirModel::Player player = start;
		for (int i = 0; i < ticks; ++i)
		{
			const float away = player.Velocity.x * search.NormalX + player.Velocity.y * search.NormalY;
			float x, y;
			const MovePlan plan = KeyFor(search, edge, player, away + (i == 0 ? into : then), x, y);
			AirModel::Tick(edge.Air, player, x, y, plan.Left != 0.f ? 1.f : 0.f);
			if (i == 0)
			{
				out.First = plan;
				out.After = player;
			}

			if (player.OnGround)
			{
				out.Lands = true;
				break;
			}
			if (!OnEdge(edge, player))
				break;
			++out.Held;
			out.Gap = GapTo(search, edge, player.Origin);
		}
		return out;
	}

	// The way to the side is used up: a tick in two pieces, the first off the wall (it falls a little meanwhile), the second back at it,
	// so that the hull ends on the edge with the gap back.
	bool Back(Search& search, Rim& edge, const AirModel::Player& start, double until, Ahead& out)
	{
		const float now = GapTo(search, edge, start.Origin);
		bool found = false;
		for (int k = 0; k < 400 && ElapsedMs(search) < until; ++k)
		{
			const float a = std::fmod(0.5f + static_cast<float>(k) * 0.6180340f, 1.f);
			const float b = std::fmod(0.25f + static_cast<float>(k) * 0.7548777f, 1.f);
			const float c = std::fmod(0.75f + static_cast<float>(k) * 0.5698403f, 1.f);
			const float part = static_cast<float>(10 + static_cast<int>(a * 22.f)) / 64.f;
			const float wide = 0.006f + 0.02f * b;
			if (now + wide > 0.0268f)
				continue;

			AirModel::Player player = start;
			float away = player.Velocity.x * search.NormalX + player.Velocity.y * search.NormalY;
			float x, y;
			const MovePlan first = KeyFor(search, edge, player, away - wide / (part * 0.015625f), x, y, part);
			if (first.Left == 0.f)
				continue;
			AirModel::Tick(edge.Air, player, x, y, 1.f, part * 0.015625f);
			if (player.OnGround || player.Touched || player.Origin.z - TopAt(edge, player.Origin) < -0.16f)
				continue;

			away = player.Velocity.x * search.NormalX + player.Velocity.y * search.NormalY;
			MovePlan second = KeyFor(search, edge, player, away + edge.Least * (1.f + 14.f * c * c), x, y, 1.f - part);
			if (second.Left == 0.f)
				continue;

			// with the key of the first piece
			const float yaw = second.Left * first.Left > 0.f ? second.Yaw : WrapYaw(second.Yaw + 180.f);
			const float turn = WrapYaw(yaw - first.Yaw);
			const float radians = yaw * 0.017453292f;
			x = -sinf(radians) * first.Left;
			y = cosf(radians) * first.Left;
			const float length = std::sqrt(x * x + y * y);
			AirModel::Tick(edge.Air, player, x / length, y / length, 1.f, (1.f - part) * 0.015625f);
			if (player.OnGround || !OnEdge(edge, player))
				continue;

			const float gap = GapTo(search, edge, player.Origin);
			if (gap < now + 0.004f)
				continue;

			const Ahead then = Look(search, edge, player, edge.Least, edge.Least, 4);
			if (then.Held < 2)
				continue;

			const float worth = gap + (player.Origin.z - TopAt(edge, player.Origin)) * 0.25f;
			if (!found || then.Held > out.Held || (then.Held == out.Held && worth > out.Gap))
			{
				found = true;
				out.Held = then.Held;
				out.Gap = worth;
				out.First = first;
				out.First.CutTurn = turn;
				out.Cut = part;
				out.After = player;
			}
			if (out.Held >= 4 && k > 60)
				break;
		}
		return found;
	}

	// "acceleration": the tick cut at k/16 (4/64 steps), the first piece leaning along the ride for the air's
	// speed-up (into the wall or off it), the second back onto the edge. Kept where the ride still holds, faster along it than `base`.
	constexpr double ACCEL_MS = 1.0;
	// boost spends spare gap only: Back fires under 0.003, boosted rides fell there (log 12-04)
	constexpr float BOOST_FLOOR = 0.006f;
	constexpr int BOOST_HELD = 4;

	// side != 0 (legit): only a key on that side (+ = left), the mouse's
	bool Accelerate(Search& search, Rim& edge, const AirModel::Player& start, const Ahead& base, double until, Ahead& out, float& lean, float side = 0.f)
	{
		const auto along = [&](const AirModel::Player& player) { return player.Velocity.x * edge.AlongX + player.Velocity.y * edge.AlongY; };
		const float baseGap = GapTo(search, edge, base.After.Origin);
		const int needed = BOOST_HELD;
		// speed boost: gain >= 0.1 u/s, gap drift <= 0.015 from this cmd's plain hold
		float fastest = along(base.After) + 0.1f;
		bool found = false;

		for (float push : { 12.f, -12.f, 6.f, -6.f, 24.f, -24.f, 3.f, -3.f })
		{
			for (int k : { 8, 4, 12, 2, 6, 10, 14 })
			{
				if (ElapsedMs(search) >= until)
					return found;

				const float part = static_cast<float>(k) / 16.f;
				AirModel::Player player = start;
				float x, y;
				const MovePlan first = KeyFor(search, edge, player, push, x, y, part);
				if (first.Left == 0.f || first.Left * side < 0.f)
					continue;
				AirModel::Tick(edge.Air, player, x, y, 1.f, part * 0.015625f);
				if (player.OnGround || player.Touched || player.Origin.z - TopAt(edge, player.Origin) < -0.16f)
					continue;

				const float away = player.Velocity.x * search.NormalX + player.Velocity.y * search.NormalY;
				const MovePlan second = KeyFor(search, edge, player, away + edge.Least, x, y, 1.f - part);
				if (second.Left == 0.f)
					continue;

				// with the key of the first piece (as Back)
				const float yaw = second.Left * first.Left > 0.f ? second.Yaw : WrapYaw(second.Yaw + 180.f);
				const float turn = WrapYaw(yaw - first.Yaw);
				const float radians = yaw * 0.017453292f;
				x = -sinf(radians) * first.Left;
				y = cosf(radians) * first.Left;
				const float length = std::sqrt(x * x + y * y);
				AirModel::Tick(edge.Air, player, x / length, y / length, 1.f, (1.f - part) * 0.015625f);
				if (player.OnGround || !OnEdge(edge, player))
					continue;

				const float gap = GapTo(search, edge, player.Origin);
				const float speed = along(player);
				if (gap < baseGap - 0.015f || gap < BOOST_FLOOR || speed <= fastest)
					continue;

				const Ahead then = Look(search, edge, player, edge.Least, edge.Least, 4);
				if (then.Held < needed)
					continue;

				found = true;
				fastest = speed;
				lean = push;
				out.Held = then.Held + 1;
				out.Gap = gap;
				out.First = first;
				out.First.CutTurn = turn;
				out.Cut = part;
				out.After = player;
			}
		}
		return found;
	}

	// the command the game's own movement ends as the model said
	bool SameLive(Search& search, const MovePlan& plan, const AirModel::Player& expected, float cut = 0.f, const StrafePhases* phases = nullptr)
	{
		TrialResult after;
		search.Save.Restore(search.Command);
		ApplyMove(search.Command, State.StartForward, State.StartLeft, State.ViewYaw, plan, cut, true);
		if (phases && !ApplyPhases(search.Command, plan.Yaw, *phases))
		{
			search.Save.Restore(search.Command);
			return false;
		}
		DropEmptySteps(search.Command);
		SyncButtons(search.Command);
		RunCommandTrial::Run(search.Controller, search.Pawn, search.Command, search.Before, 1, [&](int) -> bool
			{
				++search.SimTicks;
				after.Ok = ReadAfter(search.Pawn, search.Services, after);
				return true;
			}, true);
		search.Save.Restore(search.Command);
		if (after.Ok)
		{
			LiveOff[0] = after.Origin.x - expected.Origin.x;
			LiveOff[1] = after.Origin.y - expected.Origin.y;
			LiveOff[2] = after.Origin.z - expected.Origin.z;
			LiveOff[3] = after.Velocity.z - expected.Velocity.z;
			LiveOff[4] = after.Landed ? 1.f : 0.f;
		}
		bool same = after.Ok && after.Landed == expected.OnGround && std::fabs(after.Velocity.z - expected.Velocity.z) < 1.f && std::fabs(after.Origin.z - expected.Origin.z) < 0.02f &&
			std::fabs(after.Origin.x - expected.Origin.x) < 0.004f && std::fabs(after.Origin.y - expected.Origin.y) < 0.004f;

		// both on the edge: the same distance off the wall and height is all the next cmd needs, it plans again from the game's answer.
		// 12-05 log: 4 of 6 ride drops were "ends elsewhere" with the native on the edge (vz 0 vs the model's -6.25 at the same spot,
		// or 0.015 along the wall)
		if (!same && after.Ok && !after.Landed && !expected.OnGround)
		{
			const float across = (after.Origin.x - expected.Origin.x) * search.NormalX + (after.Origin.y - expected.Origin.y) * search.NormalY;
			const auto onEdge = [&](const Vector3D& velocity)
				{
					const float vz = SlopeVz(search.GradX, search.GradY, velocity);
					return vz > ON_EDGE_SPEED && vz <= 2.f;
				};
			same = onEdge(expected.Velocity) && onEdge(after.Velocity) && std::fabs(across) < 0.004f && std::fabs(after.Origin.z - expected.Origin.z) < 0.02f;
		}
		if (same && Kicked(search, after.Origin, after.Velocity, after.Landed, KICK_VZ_PICK))
		{
			same = false;
			if (Every(KickLog, 250))
				MESSAGE_INFO("[ps] pick refused: the game's movement throws it off the side (gap %+.4f in one tick, vz %.2f), ride cmd %d",
					search.GapOf(after.Origin, search.NormalX, search.NormalY, search.Point) - search.GapOf(search.Origin, search.NormalX, search.NormalY, search.Point),
					after.Velocity.z, State.Held);
		}
		if (same && Stopped(search, after.Velocity))
			same = false;
		if (cut > 0.f && after.Ok && Every(CutLog, 1000))
			MESSAGE_INFO("[ps] cut %d/64 turn %.1f %s: live - model d %.4f %.4f %.4f, vz %.2f, landed %d/%d", static_cast<int>(cut * 64.f + 0.5f), plan.CutTurn,
				same ? "matches" : "OFF", after.Origin.x - expected.Origin.x, after.Origin.y - expected.Origin.y, after.Origin.z - expected.Origin.z,
				after.Velocity.z - expected.Velocity.z, after.Landed ? 1 : 0, expected.OnGround ? 1 : 0);
		return same;
	}

	// candidates verified on the game's movement, not a model. Log 12-06 07:35: model
	// "no command stays" 29 cmds in a row while the game held the hull on that lip. One native tick: still on the edge, `room` = gap left.
	bool NativeKeeps(Search& search, const Rim& edge, const MovePlan& plan, float& room, TrialResult* end = nullptr)
	{
		TrialResult after;
		search.Save.Restore(search.Command);
		ApplyMove(search.Command, State.StartForward, State.StartLeft, State.ViewYaw, plan, 0.f, true);
		DropEmptySteps(search.Command);
		SyncButtons(search.Command);
		RunCommandTrial::Run(search.Controller, search.Pawn, search.Command, search.Before, 1, [&](int) -> bool
			{
				++search.SimTicks;
				after.Ok = ReadAfter(search.Pawn, search.Services, after);
				return true;
			}, true);
		search.Save.Restore(search.Command);
		if (end)
			*end = after;
		if (after.Ok && NativeDiagLen < static_cast<int>(sizeof(NativeDiag)) - 120)
			NativeDiagLen += std::snprintf(NativeDiag + NativeDiagLen, sizeof(NativeDiag) - NativeDiagLen, " [yaw %+.1f f %.0f l %.0f: land %d gap %.4f vz %.2f slope vz %.2f h %.3f top %.3f]",
				WrapYaw(plan.Yaw - State.ViewYaw), plan.Forward, plan.Left, after.Landed ? 1 : 0, GapTo(search, edge, after.Origin), after.Velocity.z,
				SlopeVz(search.GradX, search.GradY, after.Velocity), after.Origin.z - TopAt(edge, after.Origin), TopAt(edge, after.Origin));
		if (!after.Ok || after.Landed)
			return false;
		const float vz = SlopeVz(search.GradX, search.GradY, after.Velocity);
		const float height = after.Origin.z - TopAt(edge, after.Origin);
		if (!(vz > ON_EDGE_SPEED && vz <= 2.f && height > -0.2f && height < 0.2f) || Kicked(search, after.Origin, after.Velocity, after.Landed, KICK_VZ_PICK) ||
			Stopped(search, after.Velocity))
			return false;
		room = GapTo(search, edge, after.Origin);
		return true;
	}

	// live 12-14 15:28 nuke kerbs: standing jumps cross 0.08..0.25 over a hull's top at vz -276, the box meets it ~2% into the tick and
	// no aim of that cmd gets across in time (all 16 off). So the approach sets the crossing's start: two ticks on the game's movement,
	// `first`, then the crossing at `aim` (a crossing cmd aim, KeyFor as nativeCatch). Lab: no speed across = lands at gap <= 0, off
	// over it, never perched; the perch needs the box moving in as it meets the edge. 'L' landed, 'C' on the edge and <= CATCH_AWAY
	// off the wall, 'O' off, '?' no read. Game path refuses a cmd twice: run-cmd path, as RunTrial
	constexpr float CATCH_AWAY = 5.f;
	constexpr float CROSS_AIM = -0.5f;   // the approach's two-tick trials: the crossing's push in, one of nativeCatch's aims
	constexpr float PUSH_IN = 23.5f;     // u/s across that push gives (lab), for the first aim
	constexpr float EDGE_TOL = 0.0001f;  // band edges found to this
	char NativeCross(Search& search, const Rim& edge, const MovePlan& first, float aim, float& crossGap, float& crossOver, TrialResult* last = nullptr)
	{
		TrialResult mid, end;
		search.Save.Restore(search.Command);
		ApplyMove(search.Command, State.StartForward, State.StartLeft, State.ViewYaw, first, 0.f, true);
		DropEmptySteps(search.Command);
		SyncButtons(search.Command);
		RunCommandTrial::Run(search.Controller, search.Pawn, search.Command, search.Before, 2, [&](int tick) -> bool
			{
				++search.SimTicks;
				if (tick > 1)
				{
					end.Ok = ReadAfter(search.Pawn, search.Services, end);
					return true;
				}
				mid.Ok = ReadAfter(search.Pawn, search.Services, mid);
				if (!mid.Ok || mid.Landed)
					return true;
				AirModel::Player player;
				player.Origin = mid.Origin;
				player.Velocity = mid.Velocity;
				float x, y;
				const MovePlan cross = KeyFor(search, edge, player, mid.Velocity.x * search.NormalX + mid.Velocity.y * search.NormalY - SpeedTo(GapTo(search, edge, mid.Origin) - aim), x, y);
				static const uint32_t forward = Field("CPlayer_MovementServices", "m_flCmdForwardMove");
				static const uint32_t left = Field("CPlayer_MovementServices", "m_flCmdLeftMove");
				ApplyMove(search.Command, Read<float>(search.Services, forward, 0.f), Read<float>(search.Services, left, 0.f), State.ViewYaw, cross, 0.f, true);
				DropEmptySteps(search.Command);
				SyncButtons(search.Command);
				return false;
			}, false);
		search.Save.Restore(search.Command);
		if (last)
			*last = end;
		crossGap = mid.Ok ? GapTo(search, edge, mid.Origin) : NAN;
		crossOver = mid.Ok ? mid.Origin.z - TopAt(edge, mid.Origin) : NAN;
		if (!mid.Ok)
			return '?';
		if (mid.Landed)
			return 'L';
		if (!end.Ok)
			return '?';
		if (end.Landed)
			return 'L';
		const float vz = SlopeVz(search.GradX, search.GradY, end.Velocity);
		const float height = end.Origin.z - TopAt(edge, end.Origin);
		const float away = end.Velocity.x * search.NormalX + end.Velocity.y * search.NormalY;
		const bool kicked = vz < KICK_VZ && GapTo(search, edge, end.Origin) - crossGap > KICK_OUT;
		return vz > ON_EDGE_SPEED && vz <= 2.f && height > -0.2f && height < 0.2f && away <= CATCH_AWAY && !kicked ? 'C' : 'O';
	}

	// a joint of a wall flush over the ledge just ahead: a vertical edge of a face in the ledge side's plane, over the top, from 4 u behind the
	// hull's front to a tick and a bit on. Log 12-08 21:15 (de_nuke_2016 x -116): the sweep meets the next block's face first, its
	// 1/32 push takes the hull off; the model never sees it
	bool SeamAhead(const Search& search, const Rim& edge, const AirModel::Player& start, Vector3D& at)
	{
		const float ax = edge.AlongX, ay = edge.AlongY, nx = search.NormalX, ny = search.NormalY;
		const float along = start.Origin.x * ax + start.Origin.y * ay;
		const float front = along + 16.f * (std::fabs(ax) + std::fabs(ay));
		const float reach = std::fabs(start.Velocity.x * ax + start.Velocity.y * ay) * 0.015625f + 2.f;
		const float top = TopAt(edge, start.Origin);
		const auto onPlane = [&](float s) { return Vector3D(nx * edge.Face + ax * s, ny * edge.Face + ay * s, top); };
		const Vector3D p0 = onPlane(front - 4.f), p1 = onPlane(front + reach);
		const Vector3D lo((std::min)(p0.x, p1.x) - 1.f, (std::min)(p0.y, p1.y) - 1.f, top - 0.5f);
		const Vector3D hi((std::max)(p0.x, p1.x) + 1.f, (std::max)(p0.y, p1.y) + 1.f, top + 72.f);
		std::vector<std::array<Vector3D, 3>> tris;
		bool nonMesh = false;
		if (!LegSurf::QueryTris(LegSurf::World{}, lo, hi, tris, nonMesh))
			return false;

		float best = FLT_MAX;
		for (const auto& t : tris)
		{
			bool flush = true;
			float minZ = FLT_MAX, maxZ = -FLT_MAX;
			for (const Vector3D& v : t)
			{
				flush = flush && std::fabs(v.x * nx + v.y * ny - edge.Face) < 0.05f;
				minZ = (std::min)(minZ, v.z);
				maxZ = (std::max)(maxZ, v.z);
			}
			if (!flush || minZ < top - 0.5f || maxZ < top + 1.f)
				continue;
			for (int i = 0; i < 3; ++i)
			{
				const Vector3D& a = t[i];
				const Vector3D& b = t[(i + 1) % 3];
				if (std::fabs(a.x - b.x) > 0.01f || std::fabs(a.y - b.y) > 0.01f || std::fabs(a.z - b.z) < 1.f)
					continue;
				const float s = a.x * ax + a.y * ay;
				if (s >= front - 4.f && s <= front + reach && std::fabs(s - front) < best)
				{
					best = std::fabs(s - front);
					at = a;
				}
			}
		}
		return best < FLT_MAX;
	}

	// The best few by commands held, earlier first among equals: a native mismatch (SameLive) only drops that one
	constexpr int PICKS = 4;

	struct Picks
	{
		Ahead Items[PICKS];
		int Count = 0;

		int Held() const { return Count > 0 ? Items[0].Held : 0; }

		void Add(const Ahead& ahead)
		{
			if (ahead.Held < 1)
				return;
			for (int i = 0; i < Count; ++i)
			{
				if (Items[i].First.Yaw == ahead.First.Yaw && Items[i].First.Left == ahead.First.Left && Items[i].Cut == ahead.Cut)
					return;
			}
			int at = Count;
			while (at > 0 && Items[at - 1].Held < ahead.Held)
				--at;
			if (at >= PICKS)
				return;
			for (int i = (std::min)(Count, PICKS - 1); i > at; --i)
				Items[i] = Items[i - 1];
			Items[at] = ahead;
			Count = (std::min)(Count + 1, PICKS);
		}
	};

	// index of the first pick the game's movement agrees with, -1: none
	int FirstLive(Search& search, const Picks& picks)
	{
		for (int i = 0; i < picks.Count; ++i)
		{
			if (i > 0 && ElapsedMs(search) > (State.Held > 0 ? HOLD_BUDGET_MS : BUDGET_MS))
				break;
			if (SameLive(search, picks.Items[i].First, picks.Items[i].After))
				return i;
		}
		return -1;
	}

	// speed boost: after a split of the tick at k/8 the hold's
	// key turns phase by phase into the face and off it (+ - - +, or centered + - + - with half phases at both ends), each phase's wish
	// at the air optimum v . w = cap - budget, so the across cancels inside the tick while every phase adds speed along.
	struct Shape
	{
		int Phases;
		int Split;
		float Side;
		bool Centered;
	};

	constexpr Shape SHAPES[] = {
		{ 16, 0, -1.f, false }, { 17, 0, 1.f, true }, { 17, 0, -1.f, true }, { 16, 0, 1.f, false },
		{ 13, 2, 1.f, true }, { 13, 2, -1.f, true }, { 9, 4, 1.f, true }, { 9, 4, -1.f, true },
		{ 16, 4, 1.f, false }, { 16, 4, -1.f, false }, { 8, 6, 1.f, false }, { 8, 6, -1.f, false }, { 1, 7, 1.f, false },
	};
	constexpr int SHAPE_COUNT = static_cast<int>(sizeof(SHAPES) / sizeof(SHAPES[0]));
	constexpr float STRAFE_ORDER[4] = { 1.f, -1.f, -1.f, 1.f };
	constexpr double ZIG_MS = 0.8;

	int LastShape = -1; // the shape of the last boosted command, tried first
	int NextShape = 0;  // the others go on from here across commands

	float SnapWhen(float when)
	{
		return (when + 131072.f) - 131072.f; // on the 1/64
	}

	void KeyDirection(float yaw, float left, float& x, float& y)
	{
		const float radians = yaw * 0.017453292f;
		x = -sinf(radians) * left;
		y = cosf(radians) * left;
		const float length = std::sqrt(x * x + y * y);
		if (length > 0.f)
		{
			x /= length;
			y /= length;
		}
	}

	// one shape in the model from the command's start: false when it lands, leaves the edge or does not hold `needed` after it
	// side != 0 (legit): the key is the mouse's side (same push: the yaw turns with it); a split shape keeps the hold's key, so only on that side
	bool RunShape(Search& search, Rim& edge, const AirModel::Player& start, const Ahead& base, int index, int needed, float baseGap, Ahead& out, StrafePhases& phases, float side = 0.f)
	{
		const Shape& shape = SHAPES[index];
		// a whole key: SameLive publishes the plan as it is
		const float left = shape.Split == 0 ? (side != 0.f ? side : 1.f) : base.First.Left > 0.f ? 1.f : base.First.Left < 0.f ? -1.f : 0.f;
		if (left == 0.f || left * side < 0.f)
			return false;

		const float bearing = left > 0.f ? 90.f : -90.f;
		const float wishSpeed = edge.Air.MaxSpeed;
		const float cap = (std::min)(edge.Air.AirWishSpeed, wishSpeed);
		const float tickBudget = edge.Air.AirAccelerate * wishSpeed * start.Friction * TICK_F;
		const float begin = static_cast<float>(shape.Split) / 8.f;
		const float rest = 1.f - begin;

		AirModel::Player player = start;
		float x, y;
		if (shape.Split > 0)
		{
			KeyDirection(base.First.Yaw, left, x, y);
			AirModel::Tick(edge.Air, player, x, y, 1.f, begin * TICK_F);
			if (player.OnGround)
				return false;
		}

		const auto bound = [&](int n) -> float
			{
				if (!shape.Centered || shape.Phases < 2)
					return static_cast<float>(n) / static_cast<float>(shape.Phases);
				const float units = n <= 0 ? 0.f : n >= shape.Phases ? static_cast<float>(shape.Phases - 1) : static_cast<float>(n) - 0.5f;
				return units / static_cast<float>(shape.Phases - 1);
			};

		phases.Count = 0;
		for (int i = 0; i < shape.Phases; ++i)
		{
			const float from = SnapWhen(begin + rest * bound(i));
			const float to = i + 1 == shape.Phases ? 1.f : SnapWhen(begin + rest * bound(i + 1));
			if (!(to > from))
				continue;

			const float speed = std::hypot(player.Velocity.x, player.Velocity.y);
			if (!(speed >= 1.f) || phases.Count >= StrafePhases::MAX)
				return false;

			const float unitX = player.Velocity.x / speed, unitY = player.Velocity.y / speed;
			float acrossX = -unitY, acrossY = unitX;
			if (acrossX * search.NormalX + acrossY * search.NormalY > 0.f)
			{
				acrossX = -acrossX;
				acrossY = -acrossY;
			}

			const float order = shape.Phases < 2 ? 1.f : shape.Centered ? (i % 2 == 0 ? 1.f : -1.f) : STRAFE_ORDER[i % 4];
			const float budget = tickBudget * (to - from);
			const float cosine = std::clamp((std::max)(cap - budget, 0.f) / speed, 0.f, 1.f);
			const float sine = std::sqrt((std::max)(1.f - cosine * cosine, 0.f)) * shape.Side * order;
			const float wishX = unitX * cosine + acrossX * sine, wishY = unitY * cosine + acrossY * sine;
			const float yaw = WrapYaw(std::atan2(wishY, wishX) * 57.295776f - bearing);
			if (!Finite(yaw))
				return false;

			phases.When[phases.Count] = from;
			phases.Yaw[phases.Count] = yaw;
			++phases.Count;

			KeyDirection(yaw, left, x, y);
			AirModel::Tick(edge.Air, player, x, y, 1.f, (to - from) * TICK_F);
			if (player.OnGround)
				return false;
		}

		if (phases.Count < 1 || !OnEdge(edge, player))
			return false;
		const float gap = GapTo(search, edge, player.Origin);
		if (gap < baseGap - 0.015f || gap < BOOST_FLOOR)
			return false;

		const Ahead then = Look(search, edge, player, edge.Least, edge.Least, 4);
		if (then.Held < needed)
			return false;

		out = Ahead{};
		out.Held = then.Held + 1;
		out.Gap = gap;
		out.First.Yaw = shape.Split > 0 ? base.First.Yaw : phases.Yaw[0];
		out.First.Left = left;
		out.After = player;
		return true;
	}

	// the shape with the most speed along over the plain hold: the last one while it gains, else all of them as time allows
	bool Zigzag(Search& search, Rim& edge, const AirModel::Player& start, const Ahead& base, double until, Ahead& out, StrafePhases& phases, int& shape, float side = 0.f)
	{
		const auto along = [&](const AirModel::Player& player) { return player.Velocity.x * edge.AlongX + player.Velocity.y * edge.AlongY; };
		const float baseGap = GapTo(search, edge, base.After.Origin);
		const int needed = BOOST_HELD;
		float fastest = along(base.After) + 0.1f;
		bool found = false;

		const auto attempt = [&](int index)
			{
				Ahead ahead;
				StrafePhases tape;
				if (!RunShape(search, edge, start, base, index, needed, baseGap, ahead, tape, side) || along(ahead.After) <= fastest)
					return;
				fastest = along(ahead.After);
				out = ahead;
				phases = tape;
				shape = index;
				found = true;
			};

		if (LastShape >= 0)
		{
			attempt(LastShape);
			if (found)
				return true;
		}

		int tried = 0;
		for (; tried < SHAPE_COUNT && ElapsedMs(search) < until; ++tried)
		{
			const int index = (NextShape + tried) % SHAPE_COUNT;
			if (index != LastShape)
				attempt(index);
		}
		NextShape = (NextShape + tried) % SHAPE_COUNT;
		return found;
	}

	// The command that crosses the ledge's height. A ledge flush with the wall over it: it hangs on the last bits whether a command
	// is caught (one in ten to twenty), so many of them, each a little different.
	void CrossDraws(Search& search, Rim& edge, const AirModel::Player& player, float gap, double until, int draws, Picks& picks)
	{
		for (float into : { 0.08f, 0.1f, 0.06f, 0.12f, 0.05f, 0.15f, 0.04f, 0.19f, 0.03f, 0.24f, 0.02f, 0.32f, 0.45f, 0.65f, 0.9f, 1.2f })
		{
			picks.Add(Look(search, edge, player, into, edge.Least, 6));
			if (picks.Count >= PICKS && picks.Items[PICKS - 1].Held >= 6)
				return;
		}

		for (int k = 0; k < draws && (picks.Held() < 4 || picks.Count < 2) && ElapsedMs(search) < until; ++k)
		{
			const float u = std::fmod(0.5f + static_cast<float>(k) * 0.6180340f, 1.f);
			if ((k & 1) != 0)
			{
				edge.AlongX = -edge.AlongX;
				edge.AlongY = -edge.AlongY;
			}
			const Ahead ahead = Look(search, edge, player, gap * (1.f + 7.f * u), edge.Least, 6);
			if ((k & 1) != 0)
			{
				edge.AlongX = -edge.AlongX;
				edge.AlongY = -edge.AlongY;
			}
			picks.Add(ahead);
		}
	}

	constexpr float FLY_GAP = 1.f;     // nearer than this the approach has it
	constexpr float FLY_KEEP = 0.7f;   // of the speed, along the wall
	constexpr float FLY_SLOW = 45.f;   // u/s across the approach can take over
	constexpr int FLY_EARLY = 2;       // ticks next to the wall before the feet cross
	constexpr int FLY_TURNS = 10;

	enum class Brake { Turn, Straight, Wall };

	// one tick of the fly-in: turn toward the wall, coast, brake as late as still stops, the last unit as the approach does it
	void FlyTick(const Search& search, const Rim& edge, const AirModel::Player& p, bool turn, Brake kind, float& x, float& y, MovePlan& plan)
	{
		const float nx = search.NormalX, ny = search.NormalY;
		const auto square = [&](const AirModel::Player& at, bool in, float& sx, float& sy)
			{
				const float s = (std::max)(Length2D(at.Velocity), 1.f);
				sx = -at.Velocity.y / s;
				sy = at.Velocity.x / s;
				if ((sx * nx + sy * ny > 0.f) == in)
				{
					sx = -sx;
					sy = -sy;
				}
			};
		const auto slow = [&](const AirModel::Player& at) { return -(at.Velocity.x * nx + at.Velocity.y * ny) <= (std::min)(GapTo(search, edge, at.Origin) * 64.f, FLY_SLOW); };
		const auto stops = [&](AirModel::Player at) -> bool
			{
				for (int k = 0; k < 12; ++k)
				{
					if (GapTo(search, edge, at.Origin) < 0.02f)
						return false;
					if (slow(at))
						return true;
					float sx = nx, sy = ny;
					if (kind == Brake::Turn)
						square(at, false, sx, sy);
					AirModel::Free(edge.Air, at, sx, sy, 1.f);
				}
				return false;
			};

		x = y = 0.f;
		plan = MovePlan{};
		plan.Yaw = State.ViewYaw;
		if (turn)
			square(p, true, x, y);
		else
		{
			const float gap = GapTo(search, edge, p.Origin);
			const float away = p.Velocity.x * nx + p.Velocity.y * ny;
			if (kind == Brake::Wall ? -away * 0.015625f < gap && -away < 30.f : slow(p) && (gap < 1.f || -away < 30.f))
			{
				plan = KeyFor(search, edge, p, away - SpeedTo(gap - ENTRY_GAP, 0.f, true), x, y);
				return;
			}
			if (kind == Brake::Wall)
				return;
			AirModel::Player coast = p;
			AirModel::Free(edge.Air, coast, 0.f, 0.f, 0.f);
			if (stops(coast))
				return;
			x = nx;
			y = ny;
			if (kind == Brake::Turn)
				square(p, false, x, y);
		}
		plan = MakePlan(x, y, State.ViewYaw, 1.f);
	}

	// Too far out for a press straight in (30 u/s at most): the flight turned toward the wall, 30 u/s square to it a tick, next to the wall
	// FLY_EARLY ticks before the crossing (on that tick itself it only lands). Braked by turning back (keeps the speed, the fastest such plan),
	// else straight off the wall, else by the wall where it goes on over the ledge
	bool FlyIn(Search& search, Rim& edge, const AirModel::Player& start, int crossing, Way& way)
	{
		const float nx = search.NormalX, ny = search.NormalY, speed = Length2D(start.Velocity);
		if (LegSurfVars::AssistFov <= 0.f || crossing > LegSurfVars::AssistTicks || speed < 30.f)
			return false;

		const auto wallOver = [&](const Vector3D& at) -> bool
			{
				const float in = GapTo(search, edge, at) + 2.f, z = TopAt(edge, at) + 4.f;
				CGameTrace over{};
				--TracesLeft;
				TraceHull("pixelsurf fly wall", Vector3D(at.x, at.y, z), Vector3D(at.x - nx * in, at.y - ny * in, z), Vector3D(-16.f, -16.f, 0.f), Vector3D(16.f, 16.f, 8.f), over);
				return ValidHit(over);
			};

		bool found = false;
		float along = 0.f;
		MovePlan best;
		int bestTurns = 0, bestAt = 0;
		const char* how = "";
		for (int early = FLY_EARLY; early >= 1 && !found; --early)
		{
			for (Brake kind : { Brake::Turn, Brake::Straight, Brake::Wall })
			{
				if (found)
					break;
				for (int turns = 0; turns <= (std::min)(crossing - early, FLY_TURNS); ++turns)
				{
					AirModel::Player p = start;
					MovePlan first, plan;
					int there = -1;
					bool over = false;
					for (int i = 0; i <= crossing - early && !over; ++i)
					{
						if (GapTo(search, edge, p.Origin) < 0.1f)
						{
							over = kind != Brake::Wall && -(p.Velocity.x * nx + p.Velocity.y * ny) > FLY_SLOW + 1.f;
							there = i;
							break;
						}
						float x, y;
						FlyTick(search, edge, p, i < turns, kind, x, y, plan);
						if (i == 0)
							first = plan;
						AirModel::Free(edge.Air, p, x, y, x != 0.f || y != 0.f ? 1.f : 0.f);
						const float in = SKIN - GapTo(search, edge, p.Origin);
						if (in <= 0.f)
							continue;
						if (kind != Brake::Wall)
						{
							over = in > SKIN;
							continue;
						}
						const float into = (std::min)(p.Velocity.x * nx + p.Velocity.y * ny, 0.f);
						p.Origin.x += nx * in;
						p.Origin.y += ny * in;
						p.Velocity.x -= nx * into;
						p.Velocity.y -= ny * into;
					}
					const float got = p.Velocity.x * edge.AlongX + p.Velocity.y * edge.AlongY;
					if (over || there < 0 || (found && got <= along + 0.5f))
						continue;
					if (got < speed * FLY_KEEP || (kind == Brake::Wall && !wallOver(p.Origin)))
						break;
					// the ledge still there where the feet cross
					const float left = static_cast<float>(crossing - there) * 0.015625f, in = GapTo(search, edge, p.Origin) + edge.Support + 1.f, top = TopAt(edge, p.Origin);
					const Vector3D at(p.Origin.x + p.Velocity.x * left - nx * in, p.Origin.y + p.Velocity.y * left - ny * in, top + 2.f);
					CGameTrace under{};
					--TracesLeft;
					TraceHull("pixelsurf fly top", at, Vector3D(at.x, at.y, top - 2.f), Vector3D(-0.125f, -0.125f, 0.f), Vector3D(0.125f, 0.125f, 0.125f), under);
					if (!ValidHit(under) || under.Normal.z < search.Standable)
						break;
					found = true;
					along = got;
					best = first;
					bestTurns = turns;
					bestAt = there;
					how = kind == Brake::Turn ? "turned back" : kind == Brake::Straight ? "braked" : "the wall stops it";
					if (kind != Brake::Turn)
						break;
				}
			}
		}
		if (!found)
			return false;
		way = Way{};
		way.Yaw = best.Yaw;
		way.Left = best.Left;
		static ULONGLONG flyLog = 0;
		if (Every(flyLog, 250))
			MESSAGE_INFO("[ps] fly in: gap %.2f, %d ticks to the ledge, next to it in %d (%d turned, %s), %.0f u/s -> %.0f along", GapTo(search, edge, start.Origin), crossing, bestAt, bestTurns, how, speed, along);
		return true;
	}

	bool Steer(Search& search, Way& way)
	{
		const auto no = [](const char* why) -> bool
			{
				SteerWhy = why;
				return false;
			};

		SteerWhy = "";
		Rim edge;

		// mid-ride a missed measure (seam, notch, a face trace off by a hair: 7 ride drops 12-05) keeps the last one of this wall
		// for a few cmds; the native check of the picks still says whether the ledge goes on
		constexpr int KEEP_MEASURE = 8;
		static Rim lastEdge;
		static uint32_t lastEdgeCommand = 0;
		static int kept = 0;
		static float lastNx = 0.f, lastNy = 0.f;
		const uint32_t command = search.Command->CommandNumber;
		if (Measure(search, edge))
			kept = 0;
		else if (State.Held > 0 && kept < KEEP_MEASURE && (lastEdgeCommand == command || lastEdgeCommand + 1 == command) && lastNx == search.NormalX && lastNy == search.NormalY &&
			std::fabs(StateLedgeAt(search.Origin) - search.LedgeZ) < 0.01f)
		{
			edge.Face = lastEdge.Face;
			edge.Top = lastEdge.Top;
			edge.Support = lastEdge.Support;
			edge.GradX = lastEdge.GradX;
			edge.GradY = lastEdge.GradY;
			edge.TopX = lastEdge.TopX;
			edge.TopY = lastEdge.TopY;
			edge.WallX = lastEdge.WallX;
			edge.WallY = lastEdge.WallY;
			edge.Ridge = lastEdge.Ridge;
			++kept;
			if (Every(KeptLog, 250))
				MESSAGE_INFO("[ps] ride cmd %d: side / top not measured, the last one kept (%d in a row, gap %.4f)", State.Held, kept, search.Gap);
		}
		else
			return no("no side or no level top");
		lastEdge = edge;
		lastEdgeCommand = command;
		lastNx = search.NormalX;
		lastNy = search.NormalY;
		search.GradX = edge.GradX;
		search.GradY = edge.GradY;
		// a ramp's LedgeZ from its measured edge from now on (the floor probe's is units off on a slope)
		if (edge.GradX != 0.f || edge.GradY != 0.f)
		{
			float gx, gy;
			AlongGrad(edge, gx, gy);
			search.LedgeZ = TopAt(edge, search.Origin) - CornerLift(gx, gy) + SKIN;
		}
		// a ridge's too: the floor probe's is the roof units in from the edge
		else if (edge.Ridge)
			search.LedgeZ = edge.Top + SKIN;
		OnRidge = edge.Ridge;

		const uintptr_t pawn = reinterpret_cast<uintptr_t>(search.Pawn);
		AirModel::Build(pawn, search.Services, edge.Air);
		AirModel::Player& start = edge.Start;
		start.Origin = search.Origin;
		start.Velocity = search.Velocity;
		start.Remainder = Read<float>(search.Services, Field("CCSPlayer_MovementServices", "m_flAccumulatedJumpError"), 0.f);
		if (!Finite(start.Remainder))
			start.Remainder = 0.f;
		start.Friction = PositiveOr(Read<float>(search.Services, Field("CPlayer_MovementServices_Humanoid", "m_flSurfaceFriction"), 1.f), 1.f);
		start.Ducked = Read<bool>(search.Services, Field("CCSPlayer_MovementServices", "m_bDucked"), false);

		const float radians = search.WallYaw * 0.017453292f;
		edge.AlongX = cosf(radians);
		edge.AlongY = sinf(radians);
		edge.Accel = edge.Air.AirAccelerate * edge.Air.MaxSpeed * 0.015625f * 0.5f;

		const float far_ = (std::max)(std::fabs(search.NormalX) > 0.001f ? std::fabs(start.Origin.x) : 0.f, std::fabs(search.NormalY) > 0.001f ? std::fabs(start.Origin.y) : 0.f);
		edge.Least = (std::max)((std::nextafterf(far_, FLT_MAX) - far_) * 0.65f * 64.f, 0.003f);

		const auto take = [&](const Ahead& ahead) -> bool
			{
				way.Yaw = ahead.First.Yaw;
				way.Forward = 0.f;
				way.Left = ahead.First.Left;
				way.Cut = ahead.Cut;
				way.Turn = ahead.First.CutTurn;
				return true;
			};

		// on it
		if (OnEdge(edge, start))
		{
			Picks picks;
			// tried[0] = no key, then the first cmds of the 3 smallest pushes: the native fallback's candidates
			MovePlan tried[16];
			int triedCount = 1;
			tried[0].Yaw = State.ViewYaw;
			for (float more : { 1.f, 1.3f, 1.7f, 2.3f, 3.2f, 5.f, 8.f, 14.f, 24.f, 45.f })
			{
				const Ahead ahead = Look(search, edge, start, edge.Least * more, edge.Least, 8);
				if (triedCount < 4)
					tried[triedCount++] = ahead.First;
				picks.Add(ahead);
				if (picks.Count >= PICKS && picks.Items[PICKS - 1].Held >= 8)
					break;
			}
			// mid-ride, none the model holds / the game refuses them: the plan the game's own movement keeps on the edge, most gap left.
			// Lab 12-06: 4 candidates (11 starved FindWay: a lower ledge missed), not on the first cmd (apex1 -3). Room NATIVE_ROOM_MS: 2.5 never fired live
			const auto native = [&](const char* why) -> bool
				{
					if (State.Held < 1)
						return no(why);
					int at = -1;
					float most = -FLT_MAX;
					for (int i = 0; i < triedCount; ++i)
					{
						if (ElapsedMs(search) > HOLD_BUDGET_MS - NATIVE_ROOM_MS)
							break;
						float room = 0.f;
						++NativeTried;
						if (NativeKeeps(search, edge, tried[i], room) && room > most)
						{
							most = room;
							at = i;
						}
					}
					// test build: at a joint of a flush wall the game drops every near pick; full W around the wall's way on the game's
					// movement, the log says which (if any) the game keeps
					Vector3D seam;
					if (at < 0 && SeamAhead(search, edge, start, seam))
					{
						char trace[160];
						int len = 0;
						for (float off : { 0.f, 8.f, -8.f, 20.f, -20.f, 45.f, -45.f, 90.f, -90.f, 135.f, -135.f, 180.f })
						{
							if (ElapsedMs(search) > HOLD_BUDGET_MS + SEAM_MS || triedCount >= 16)
								break;
							MovePlan plan;
							plan.Yaw = WrapYaw(search.WallYaw - search.Side * off);
							plan.Forward = 1.f;
							float room = 0.f;
							++NativeTried;
							const bool keeps = NativeKeeps(search, edge, plan, room);
							if (len < 140)
								len += std::snprintf(trace + len, sizeof(trace) - len, keeps ? " %+.0f:%.4f" : " %+.0f:-", off, room);
							tried[triedCount] = plan;
							if (keeps && room > most)
							{
								most = room;
								at = triedCount;
							}
							++triedCount;
						}
						const float ahead = (seam.x - start.Origin.x) * edge.AlongX + (seam.y - start.Origin.y) * edge.AlongY - 16.f * (std::fabs(edge.AlongX) + std::fabs(edge.AlongY));
						MESSAGE_INFO("[ps] seam test: ride cmd %d, joint at %.1f %.1f (%+.2f u past the hull's front), gap %.4f, %.0f u/s, model %s; game keeps (yaw off the wall's way : gap left)%s -> %s",
							State.Held, seam.x, seam.y, -ahead, GapTo(search, edge, start.Origin), Length2D(start.Velocity), why, trace, at < 0 ? "none" : "taken");
						if (at >= 0)
						{
							++State.Natives;
							way.Yaw = tried[at].Yaw;
							way.Forward = tried[at].Forward;
							way.Left = tried[at].Left;
							way.Cut = 0.f;
							way.Turn = 0.f;
							return true;
						}
					}
					if (at < 0)
						return no(why);
					++State.Natives;
					if (Every(KeptLog, 250))
						MESSAGE_INFO("[ps] ride cmd %d: model says %s, the game's movement keeps plan %d of %d (gap left %.4f, top %.3f)", State.Held, why, at, triedCount, most, TopAt(edge, start.Origin));
					way.Yaw = tried[at].Yaw;
					way.Forward = 0.f;
					way.Left = tried[at].Left;
					way.Cut = 0.f;
					way.Turn = 0.f;
					return true;
				};
			const Ahead best = picks.Count > 0 ? picks.Items[0] : Ahead{};
			// the gap is nearly used up
			if (best.Held < 4 || GapTo(search, edge, start.Origin) < 0.003f)
			{
				Ahead back;
				if (Back(search, edge, start, ElapsedMs(search) + BACK_MS, back) && SameLive(search, back.First, back.After, back.Cut))
				{
					++State.Backs;
					return take(back);
				}
			}

			// "acceleration" menu knob: a faster cut that still holds, else the plain hold.
			// legit: only while the mouse turns, the key on its side (12-09: zigzag off = +0.7 u/s in 188 cmds live, it is the gain)
			const bool legit = LegSurfVars::AccelLegit;
			const float side = !legit ? 0.f : search.Turn > 0.01f ? 1.f : search.Turn < -0.01f ? -1.f : 0.f;
			if (LegSurfVars::Accel && legit && side == 0.f && best.Held >= 4 && Every(AccelLog, 1000))
				MESSAGE_INFO("[ps] boost: legit, mouse still (turn %.3f deg)", search.Turn);
			if (LegSurfVars::Accel && best.Held >= 4 && (!legit || side != 0.f))
			{
				Ahead fast;
				float lean = 0.f;
				const auto speedAlong = [&](const AirModel::Player& player) { return player.Velocity.x * edge.AlongX + player.Velocity.y * edge.AlongY; };
				const char* legitWhy = side > 0.f ? ", legit left" : side < 0.f ? ", legit right" : "";

				// zigzag first, the single cut below when no shape is taken
				StrafePhases phases;
				int shape = -1;
				if (Zigzag(search, edge, start, best, ElapsedMs(search) + ZIG_MS, fast, phases, shape, side))
				{
					const float gain = speedAlong(fast.After) - speedAlong(best.After);
					const bool live = SameLive(search, fast.First, fast.After, 0.f, &phases);
					if (Every(AccelLog, 250))
						MESSAGE_INFO("[ps] boost: zigzag shape %d (%d phases from %d/8): %+.3f u/s along (%.1f), %d held ahead, gap %.4f -> %.4f%s: %s", shape, phases.Count, SHAPES[shape].Split, gain,
							speedAlong(fast.After), fast.Held, GapTo(search, edge, start.Origin), fast.Gap, legitWhy, live ? "taken" : "the game's movement ends elsewhere");
					if (live)
					{
						LastShape = shape;
						++State.Boosts;
						State.Gain += gain;
						take(fast);
						way.Phases = phases;
						return true;
					}
				}
				LastShape = -1;

				if (Accelerate(search, edge, start, best, ElapsedMs(search) + ACCEL_MS, fast, lean, side))
				{
					const bool live = SameLive(search, fast.First, fast.After, fast.Cut);
					if (Every(AccelLog, 250))
						MESSAGE_INFO("[ps] boost: %+.3f u/s along (%.1f), cut %d/64, lean %.0f, %d held ahead%s: %s", speedAlong(fast.After) - speedAlong(best.After),
							speedAlong(fast.After), static_cast<int>(fast.Cut * 64.f + 0.5f), lean, fast.Held, legitWhy, live ? "taken" : "the game's movement ends elsewhere");
					if (live)
					{
						++State.Boosts;
						State.Gain += speedAlong(fast.After) - speedAlong(best.After);
						return take(fast);
					}
				}
				else if (Every(AccelLog, 1000))
					MESSAGE_INFO("[ps] boost: no cut holds faster (%.1f u/s along, %d held ahead)", speedAlong(best.After), best.Held);
			}

			if (best.Held < 1)
				return native("no command stays on the edge");
			const int live = FirstLive(search, picks);
			if (live < 0)
				return native("the game's movement ends elsewhere (on the edge)");
			State.Seconds += live > 0;
			return take(picks.Items[live]);
		}

		// live 12-14 nuke kerbs 0.5 step down: Measure found the lower kerb while the hull still perched on the upper one, the approach push pulled it off
		// online 12-14: a catch right inside the step (ride not counted yet, Held 0) was pushed off the same way: a top just under the box counts too
		const auto perched = [&]() -> bool
			{
				if (State.Held > 0)
					return true;
				CGameTrace under{};
				--TracesLeft;
				TraceHull("pixelsurf perch", start.Origin, Vector3D(start.Origin.x, start.Origin.y, start.Origin.z - 0.125f), Vector3D(-16.f, -16.f, 0.f), Vector3D(16.f, 16.f, 1.f), under);
				return ValidHit(under) && under.Normal.z > 0.3f;
			};
		if (start.Velocity.z > ON_EDGE_SPEED && start.Velocity.z <= 2.f && start.Origin.z - TopAt(edge, start.Origin) > 0.2f && perched())
		{
			HeldAbove = true;
			const float away = start.Velocity.x * search.NormalX + start.Velocity.y * search.NormalY;
			int k = 0;
			for (float more : { 0.02f, 0.04f, 0.06f, 0.1f })
			{
				float x, y;
				AbovePushes[k++] = KeyFor(search, edge, start, away - SpeedTo(-more), x, y);
			}
			return no("held over a higher top");
		}

		// hulls / props (no readable mesh under the top 1 u inside the face): on mesh the game trials only cost the wall search its budget (lab 12-13)
		const auto onHull = [&](const Vector3D& origin) -> bool
			{
				const float in = origin.x * search.NormalX + origin.y * search.NormalY - edge.Face + 1.f;
				const float topZ = TopAt(edge, origin);
				CGameTrace hull{};
				--TracesLeft;
				TraceHull("pixelsurf cross top", Vector3D(origin.x - search.NormalX * in, origin.y - search.NormalY * in, topZ + 4.f),
					Vector3D(origin.x - search.NormalX * in, origin.y - search.NormalY * in, topZ - 4.f), Vector3D(-0.125f, -0.125f, 0.f), Vector3D(0.125f, 0.125f, 0.125f), hull);
				return ValidHit(hull) && !PhysicsMesh::MeshOf(hull);
			};

		// down to the command that crosses its height
		AirModel::Player player = start;
		MovePlan first;
		bool haveFirst = false;
		int arrived = 64;
		const bool fly = GapTo(search, edge, start.Origin) > FLY_GAP && start.Velocity.z < 0.f;
		const bool fast = -(start.Velocity.x * search.NormalX + start.Velocity.y * search.NormalY) > FLY_SLOW + 1.f;
		for (int i = 0; i < 64; ++i)
		{
			const float half = edge.Air.Gravity * 0.5f * 0.015625f;
			const float gap = GapTo(search, edge, player.Origin);
			const float top = TopAt(edge, player.Origin);
			if (gap < 0.1f)
				arrived = (std::min)(arrived, i);
			const float end = player.Origin.z + (EdgeVz(edge, player) - half) * 0.015625f + player.Remainder;
			// still rising to it: the apex may clear the top (was "under it" every rising cmd = no approach until ~2 ticks before the apex)
			const bool below = player.Origin.z - top < 0.f;
			if (below && EdgeVz(edge, player) <= 0.f)
				return no("under it");

			if (!below && end < top + 0.04f)
			{
				// nothing to be done about it any more
				if (i > 0)
				{
					if (fly && (gap > 0.1f || gap < -0.05f || fast || i - arrived < FLY_EARLY) && FlyIn(search, edge, start, i, way))
						return true;
					if (gap > 0.1f || gap < -0.05f)
						return no("cannot be next to it in time");
					break;
				}
				// hull kerbs (nuke 12-13): model draws blind there, standing jumps crossing 0.03..0.17 over the top all fell. Kept for PixelSurfClassic
				const auto nativeCatch = [&](const char* why) -> bool
					{
						if (!onHull(player.Origin))
							return no(why);

						// live 12-14: rounded hull edge, perch = thin band between "off" and "landed" aims; a perch-height kick (vz -6.3, 85 u/s out) is no catch
						const float away = player.Velocity.x * search.NormalX + player.Velocity.y * search.NormalY;
						MovePlan best;
						TrialResult bestEnd{};
						float calmest = FLT_MAX, outAim = FLT_MAX, landAim = -FLT_MAX;
						int tried = 0, halved = 0;
						char ends[300];
						int endsLen = 0;
						ends[0] = 0;
						// 1 = no key
						const auto tryAim = [&](float aim) -> char
							{
								float x, y, room = 0.f;
								const MovePlan plan = aim == 1.f ? MovePlan{ .Yaw = State.ViewYaw } : KeyFor(search, edge, player, away - SpeedTo(gap - aim), x, y);
								++tried;
								++NativeTried;
								TrialResult end{};
								const bool keeps = NativeKeeps(search, edge, plan, room, &end);
								const float endAway = end.Velocity.x * search.NormalX + end.Velocity.y * search.NormalY;
								char what = !end.Ok ? '?' : end.Landed ? 'L' : keeps && endAway <= CATCH_AWAY ? 'C' : 'O';
								if (what == 'C' && endAway < calmest)
								{
									calmest = endAway;
									best = plan;
									bestEnd = end;
								}
								if (aim != 1.f && what == 'L')
									landAim = (std::max)(landAim, aim);
								else if (aim != 1.f && (what == 'O' || what == 'C'))
									outAim = (std::min)(outAim, aim);
								if (endsLen < static_cast<int>(sizeof(ends)) - 16)
									endsLen += std::snprintf(ends + endsLen, sizeof(ends) - endsLen, " %+.4f%c", aim == 1.f ? 0.f : aim, aim == 1.f ? 'n' : what);
								return what;
							};
						for (float aim : { 1.f, 0.021f, 0.008f, -0.015f, -0.08f, -0.5f, 0.0276f, 0.014f, 0.002f, -0.005f, -0.03f, -0.2f, 0.034f, 0.045f, 0.06f, 0.08f })
						{
							if (ElapsedMs(search) > HOLD_BUDGET_MS - NATIVE_ROOM_MS)
								break;
							tryAim(aim);
						}
						for (int k = 0; k < 8 && calmest == FLT_MAX && landAim > -FLT_MAX && outAim < FLT_MAX && landAim < outAim && outAim - landAim > 0.0004f &&
							ElapsedMs(search) <= HOLD_BUDGET_MS; ++k)
						{
							++halved;
							tryAim((landAim + outAim) * 0.5f);
						}
						static ULONGLONG nativeCatchLog = 0;
						if (Every(nativeCatchLog, 50))
						{
							char caught[96] = " none";
							if (calmest < FLT_MAX)
								std::snprintf(caught, sizeof(caught), " gap %.4f, %.2f off the wall, vz %.2f, h %.3f", GapTo(search, edge, bestEnd.Origin), calmest, bestEnd.Velocity.z,
									bestEnd.Origin.z - TopAt(edge, bestEnd.Origin));
							MESSAGE_INFO("[ps] crossing cmd (%s): %s of %d game trials, %d halving (%.2f over the top, vz %.0f, gap %.4f), land/out bracket %.4f %.4f, caught:%s | aims (n no key, C caught, O off, L landed):%s",
								why, calmest < FLT_MAX ? "caught by one" : "caught by none", tried, halved, player.Origin.z - TopAt(edge, player.Origin), player.Velocity.z, gap,
								landAim > -FLT_MAX ? landAim : 0.f, outAim < FLT_MAX ? outAim : 0.f, caught, ends);
						}
						CrossCatch = best;
						HaveCrossCatch = calmest < FLT_MAX;
						return no(why);
					};
				// live 12-14 kerb step: the drop's corner contact left gap 0.0001, too near for the model, the game trials still catch there
				if (gap < 0.0005f || gap > 0.0315f)
					return gap > -0.05f && gap < 0.1f ? nativeCatch("not next to it") : no("not next to it");

				Picks picks;
				CrossDraws(search, edge, player, gap, ElapsedMs(search) + DRAW_MS, 240, picks);
				if (picks.Count > 0)
				{
					const int live = FirstLive(search, picks);
					if (live < 0)
						return nativeCatch("the game's movement ends elsewhere");
					State.Seconds += live > 0;
					return take(picks.Items[live]);
				}

				// z ends on the 1/64: the estimate said this cmd crosses, a plain tick still ends over the top untouched (lab 12-06: 6 of
				// 71 "no command is caught"), so the crossing is the next cmd's and this one approaches it
				AirModel::Player plain = player;
				AirModel::Tick(edge.Air, plain, 0.f, 0.f, 0.f);
				if (plain.Touched || plain.OnGround || plain.Origin.z - TopAt(edge, plain.Origin) <= 0.f)
					return nativeCatch("no command is caught");
			}

			const float away = player.Velocity.x * search.NormalX + player.Velocity.y * search.NormalY;
			// rising ticks ahead brake at air friction 0.25 (air_model FrictionOf), also when this one still has 1
			const float brake = player.Velocity.z > 0.f ? 2.f * edge.Accel * 0.25f : 0.f;
			float x, y;
			// rising far under the top (jump / jb up to it): no nearer than a part of the height left, never pushed off. Lab 12-09 a3: hugging a
			// polygon wall from 26 under hit the next face's joint (206 -> 0 u/s); 220 -> 244 caught, other rows same or better
			const float under = top - player.Origin.z;
			const float rest = below && under > RISE_FAR ? (std::min)(under * RISE_PART, RISE_OFF) : 0.f;
			const float aim = (std::max)(ENTRY_GAP, (std::min)(gap, rest));
			MovePlan plan = KeyFor(search, edge, player, away - SpeedTo(gap - aim, brake, true), x, y);
			if (!haveFirst)
			{
				first = plan;
				haveFirst = true;

				// The wall goes on over the ledge: the trace lets nothing that goes straight at it nearer than 7/8 of its 1/32. So to there,
				// and further in only by a small part of the fall (the texturebug hovers the same way).
				if (gap < 1.f && aim <= ENTRY_GAP)
				{
					const float fall = (std::max)(std::fabs(EdgeVz(edge, player) - half) * 0.015625f, 0.5f);
					float aims[10];
					int count = 0;
					aims[count++] = ENTRY_GAP;
					if (gap > 0.0285f)
					{
						for (float aim : { 0.02745f, HOVER_GAP, 0.028f, 0.0295f, 0.034f, 0.05f })
							aims[count++] = aim;
					}
					else
					{
						for (float part : { 25.f, 35.f, 45.f, 60.f, 80.f, 120.f, 250.f })
							aims[count++] = (std::max)(gap - gap * fall / part, 0.016f);
						aims[count++] = gap;
					}

					// The next command crosses the ledge's height: whether it can catch is decided here (lab 12-05: 40 of 131 missed falls
					// were "no command is caught" there, and 4x the draws in that command caught none more). So the aim whose crossing has
					// a catch, else the first that does not touch as before.
					const double lookUntil = ElapsedMs(search) + LOOK_MS;
					const auto aimAt = [&](float aim, AirModel::Player& after)
						{
							float ax, ay;
							const MovePlan p = KeyFor(search, edge, player, away - SpeedTo(gap - aim, brake, true), ax, ay);
							after = player;
							AirModel::Tick(edge.Air, after, ax, ay, p.Left != 0.f ? 1.f : 0.f);
						};
					const auto crossesNext = [&](const AirModel::Player& after) -> bool
						{
							const float afterTop = TopAt(edge, after.Origin);
							return after.Origin.z >= afterTop && after.Origin.z + (EdgeVz(edge, after) - half) * 0.015625f + after.Remainder < afterTop + 0.04f;
						};
					const auto crossCatches = [&](const AirModel::Player& after) -> bool
						{
							const float nextGap = GapTo(search, edge, after.Origin);
							if (after.Origin.z - TopAt(edge, after.Origin) < 0.f || !crossesNext(after) || nextGap < 0.0005f || nextGap > 0.0315f)
								return false;
							Picks ahead;
							CrossDraws(search, edge, after, nextGap, (std::min)(ElapsedMs(search) + 0.25, lookUntil), 40, ahead);
							return ahead.Count > 0;
						};
					AirModel::Player after;
					float chosen = aims[count - 1];
					bool picked = false, crossingNext = false, caught = false, hull = false;
					float guess = 0.f;
					for (int k = 0; k < count && !caught; ++k)
					{
						aimAt(aims[k], after);
						if (after.Touched)
							continue;
						if (!picked)
						{
							picked = true;
							chosen = aims[k];
							crossingNext = crossesNext(after);
							// lab 12-14: the perch band sits where the crossing's push in meets the face as the box reaches the top (0.08 over:
							// 0.0068, 0.25: 0.0203). Under the start this aim leaves the crossing's own trials cannot get there (lab: none caught
							// 0.03..0.23 over, all from 0.27), so the approach puts it there. Elsewhere the model look as before
							guess = (after.Origin.z - TopAt(edge, after.Origin)) * PUSH_IN / (std::max)(half - EdgeVz(edge, after), 1.f);
							hull = crossingNext && guess < chosen && onHull(player.Origin);
							if (!crossingNext || hull)
								break;
						}
						if (crossCatches(after))
						{
							chosen = aims[k];
							caught = true;
						}
						else if (ElapsedMs(search) > lookUntil)
							break;
					}

					// none of those: the band the crossing can hold in, drawn
					for (int k = 0; crossingNext && !hull && !caught && k < 48 && ElapsedMs(search) < lookUntil; ++k)
					{
						const float aim = 0.0015f + 0.0295f * std::fmod(0.5f + static_cast<float>(k) * 0.6180340f, 1.f);
						aimAt(aim, after);
						if (!after.Touched && crossCatches(after))
						{
							chosen = aim;
							caught = true;
						}
					}

					// hull kerbs: the model draws blind there (12-13). The game's two ticks, the crossing pushed in at CROSS_AIM: near starts
					// land, far ones go off, the perch is a thin band between (lab 0.0007 wide). Its middle: lab catches near either edge
					// died 1..3 cmds on, inside ones rode 44..48
					if (hull)
					{
						float landAim = -FLT_MAX, outAim = FLT_MAX, inLo = FLT_MAX, inHi = -FLT_MAX, crossOver = NAN;
						char ends[300];
						int endsLen = 0, tried = 0;
						ends[0] = 0;
						const auto room = [&]() { return ElapsedMs(search) <= HOLD_BUDGET_MS - NATIVE_ROOM_MS; };
						const auto tryAim = [&](float aim)
							{
								float ax, ay, crossGap;
								const char what = NativeCross(search, edge, KeyFor(search, edge, player, away - SpeedTo(gap - aim, brake), ax, ay), CROSS_AIM, crossGap, crossOver);
								++tried;
								if (what == 'L')
									landAim = (std::max)(landAim, aim);
								else if (what == 'O')
									outAim = (std::min)(outAim, aim);
								else if (what == 'C')
								{
									inLo = (std::min)(inLo, aim);
									inHi = (std::max)(inHi, aim);
								}
								if (endsLen < static_cast<int>(sizeof(ends)) - 24)
									endsLen += std::snprintf(ends + endsLen, sizeof(ends) - endsLen, " %+.5f>%.4f%c", aim, crossGap, what);
							};
						const auto found = [&]() { return inLo <= inHi; };
						const auto bracket = [&]() { return landAim > -FLT_MAX && outAim < FLT_MAX && landAim < outAim; };
						for (float part : { 1.f, 0.96f, 1.04f, 0.85f, 1.2f })
						{
							if (found() || bracket() || !room())
								break;
							tryAim(guess * part);
						}
						for (int k = 0; k < 10 && !found() && bracket() && outAim - landAim > EDGE_TOL && room(); ++k)
							tryAim((landAim + outAim) * 0.5f);
						// its edges: halve the wider unknown side, step out of a side not seen yet
						const float probe = (std::max)(guess * 0.04f, 0.0004f);
						for (int k = 0; k < 8 && found() && room(); ++k)
						{
							// not one band (an L over a C, an O under one): keep what is known
							if ((landAim > -FLT_MAX && landAim > inLo) || (outAim < FLT_MAX && outAim < inHi))
								break;
							const bool lowSeen = landAim > -FLT_MAX && landAim < inLo, highSeen = outAim < FLT_MAX && outAim > inHi;
							const float low = lowSeen ? inLo - landAim : FLT_MAX, high = highSeen ? outAim - inHi : FLT_MAX;
							if ((std::max)(low, high) <= EDGE_TOL)
								break;
							if (low >= high)
								tryAim(lowSeen ? (landAim + inLo) * 0.5f : inLo - probe);
							else
								tryAim(highSeen ? (inHi + outAim) * 0.5f : inHi + probe);
						}
						caught = found();
						if (caught)
							chosen = (inLo + inHi) * 0.5f;
						static ULONGLONG hullLog = 0;
						if (Every(hullLog, 50))
							MESSAGE_INFO("[ps] approach on a hull: %s of %d two-tick game trials (%.2f over the top at the crossing, vz %.0f, gap %.4f, first aim %.5f), band %.5f..%.5f, land/out %.5f %.5f | aims (aim>crossing gap, C caught, O off, L landed):%s",
								caught ? "caught" : "caught by none", tried, crossOver, player.Velocity.z, gap, guess, caught ? inLo : 0.f, caught ? inHi : 0.f,
								landAim > -FLT_MAX ? landAim : 0.f, outAim < FLT_MAX ? outAim : 0.f, ends);
					}
					plan = KeyFor(search, edge, player, away - SpeedTo(gap - chosen, brake, !hull), x, y);
					first = plan;
					if (crossingNext && Every(CrossLog, 250))
						MESSAGE_INFO("[ps] approach: the next command crosses the ledge, %s (gap %.4f, top %.3f%s, at %.1f %.1f)", caught ? "aimed where it catches" : "no aim catches there", gap, top,
							edge.Ridge ? " of a roof's edge" : "", player.Origin.x, player.Origin.y);
				}
			}
			AirModel::Free(edge.Air, player, x, y, plan.Left != 0.f ? 1.f : 0.f);
		}

		if (!haveFirst)
			return no("nothing to do");

		way.Yaw = first.Yaw;
		way.Forward = 0.f;
		way.Left = first.Left;
		return true;
	}

	// A polygon ledge (nuke faces 11.4 degrees apart, turning away): the hull crosses the ledge's height over the face it moves onto,
	// not over the one beside it now. Out of that face's plane = out of the whole ledge, so the approach aims at it from here on.
	constexpr float AHEAD_S = 0.15f;
	bool Ahead(Search& search, Rim& probe)
	{
		const float g = Read<float>(reinterpret_cast<uintptr_t>(search.Pawn), Field("C_BaseEntity", "m_flGravityScale"), 1.f) * Gravity();
		const float over = search.Origin.z - search.LedgeZ, vz = search.Velocity.z, root = vz * vz + 2.f * g * over;
		if (!Finite(g) || g < 1.f || root < 0.f || search.GradX != 0.f || search.GradY != 0.f)
			return false;
		const float t = (vz + std::sqrt(root)) / g;
		if (!(t > 0.f && t <= AHEAD_S))
			return false;
		search.AheadX = search.Velocity.x * t;
		search.AheadY = search.Velocity.y * t;
		if (Measure(search, probe))
			return true;

		const float oldX = search.NormalX, oldY = search.NormalY, oldZ = search.LedgeZ, oldGap = search.Gap, oldScore = search.Score;
		const Vector3D oldPoint = search.Point, origin = search.Origin;
		search.Found = false;
		search.Score = 10000.f;
		search.NoLock = true;
		search.SkipX = oldX;
		search.SkipY = oldY;
		search.SkipPoint = oldPoint;
		search.Origin.x += search.AheadX;
		search.Origin.y += search.AheadY;
		const float aheadX = search.AheadX, aheadY = search.AheadY;
		search.AheadX = search.AheadY = 0.f;
		FindLedge(search);
		search.Origin = origin;
		search.NoLock = false;
		search.SkipX = search.SkipY = 0.f;
		search.AheadX = aheadX;
		search.AheadY = aheadY;
		if (search.Found && search.GradX == 0.f && search.GradY == 0.f && search.NormalX * oldX + search.NormalY * oldY >= 0.7f && std::fabs(search.LedgeZ - oldZ) <= 2.f && Measure(search, probe))
		{
			search.Gap = search.GapOf(search.Origin, search.NormalX, search.NormalY, search.Point);
			static ULONGLONG nextLog = 0;
			if (Every(nextLog, 250))
				MESSAGE_INFO("[ps] crosses the ledge over its next face: %.1f degrees off, %.1f u ahead (gap %.4f -> %.4f)", std::acos((std::min)(search.NormalX * oldX + search.NormalY * oldY, 1.f)) * 57.295776f,
					std::sqrt(aheadX * aheadX + aheadY * aheadY), oldGap, search.Gap);
			return true;
		}
		search.Found = true;
		search.Score = oldScore;
		search.NormalX = oldX;
		search.NormalY = oldY;
		search.LedgeZ = oldZ;
		search.Gap = oldGap;
		search.Point = oldPoint;
		search.GradX = search.GradY = 0.f;
		search.AheadX = search.AheadY = 0.f;
		return false;
	}

	// The face the ledge was found by is not under the hull's near corner any more (a wall turning away at a joint, a polygon ledge): the
	// lock kept it, its plane stays near, Measure failed every cmd and the hull drifted onto the top. The next face of the same ledge.
	void NextFace(Search& search)
	{
		Rim probe;
		if (!search.Found)
			return;
		const bool here = Measure(search, probe);
		// (a ramp: its top slopes away along the side, measured ahead it is somewhere else)
		if (here && (probe.GradX != 0.f || probe.GradY != 0.f))
			return;
		if (Ahead(search, probe) || here)
			return;
		const float oldX = search.NormalX, oldY = search.NormalY, oldZ = search.LedgeZ, oldGap = search.Gap, oldScore = search.Score, oldGx = search.GradX, oldGy = search.GradY;
		const Vector3D oldPoint = search.Point;
		search.Found = false;
		search.Score = 10000.f;
		search.NoLock = true;
		search.SkipX = oldX;
		search.SkipY = oldY;
		search.SkipPoint = oldPoint;
		search.GradX = search.GradY = 0.f;
		FindLedge(search);
		search.NoLock = false;
		search.SkipX = search.SkipY = 0.f;
		if (search.Found && search.NormalX * oldX + search.NormalY * oldY >= 0.7f && std::fabs(search.LedgeZ - oldZ) <= 2.f)
		{
			FollowTurn(search);
			if (Measure(search, probe))
			{
				static ULONGLONG nextLog = 0;
				if (Every(nextLog, 250))
					MESSAGE_INFO("[ps] the face ends under the hull: next face %.1f degrees off (gap %.4f -> %.4f)", std::acos((std::min)(search.NormalX * oldX + search.NormalY * oldY, 1.f)) * 57.295776f, oldGap, search.Gap);
				return;
			}
		}
		search.Found = true;
		search.Score = oldScore;
		search.NormalX = oldX;
		search.NormalY = oldY;
		search.LedgeZ = oldZ;
		search.Gap = oldGap;
		search.GradX = oldGx;
		search.GradY = oldGy;
		search.Point = oldPoint;
	}

	float AsinDegrees(float part)
	{
		return std::asin(part) * 57.295776f + 0.25f;
	}

	// the yaw along the wall that is nearer to where the player goes
	float YawAlong(float nx, float ny, float refYaw)
	{
		float yaw = std::atan2(ny, nx) * 57.295776f + 90.f;
		if (std::fabs(WrapYaw((yaw + 180.f) - refYaw)) < std::fabs(WrapYaw(yaw - refYaw)))
			yaw += 180.f;
		return WrapYaw(yaw);
	}
}

namespace MovementInternal
{
	bool ClassicBindHeld();
	extern uint32_t TextureBugEngineCommand; // texturebug_entry.cpp: last cmd the tb slot's engine owned
	uint32_t ClassicHeldCommand = 0; // indicators: last cmd this ride sat on the edge
	uint32_t ClassicLostCommand = 0;  // pixelsurf.cpp: last cmd on a (mesh) ledge that found no way to stay there, and the wall:
	float ClassicLostWall[3] = {};    // normal, the box's gap to it
	uint32_t ClassicUnderCommand = 0; // pixelsurf.cpp: last cmd with no ride and the ledge over the falling feet ("under it")
	bool SurfLetGo(uint32_t command, const PreState& pre); // pixelsurf.cpp
	bool SurfPinned(uint32_t command);

	void PixelSurfClassic(CUserCmd* pCommand, const PreState& pre)
	{
		State.WriteAgain = false;
		std::fill(LiveOff, LiveOff + 5, NAN);
		NativeTried = 0;
		HaveCrossCatch = false;
		HeldAbove = false;
		NativeDiag[0] = 0;
		NativeDiagLen = 0;
		WayDiag[0] = 0;
		WayDiagLen = 0;
		OnRidge = false;

		Search search;
		QueryPerformanceCounter(&search.Started);
		TracesLeft = TRACE_BUDGET;
		// every cmd, before any return: MouseTurn compares with the cmd before
		search.Turn = MouseTurn(pCommand ? pCommand->CommandNumber : 0, pre.ViewAngles.y);

		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		CCSPlayerController* pController = Globals::LocalPlayerController;
		CBaseUserCmdPB* pBase = pCommand ? pCommand->CSGOUserCmd.BaseUserCmd : nullptr;
		if (!pBase || !ClassicBindHeld() || !pPawn || !pController || !pPawn->IsEntityAlive())
			return Reset("switched off");
		if (SurfLetGo(pCommand->CommandNumber, pre))
			return Reset("let go after a pin");
		// RunHeld from the tb slot's engine ride does not lock the ride out (the ps bind's engine ride does not either)
		const bool runHeld = RunHeld && TextureBugEngineCommand + 1 != pCommand->CommandNumber;
		if (EdgeBugActive || PixelSurfActive || runHeld || EdgeAssistMoves(pCommand->CommandNumber))
		{
			static ULONGLONG ownerLog = 0;
			if (Every(ownerLog, 500))
				MESSAGE_INFO("[ps] another one has the movement: eb %d ps %d run %d assist %d", EdgeBugActive ? 1 : 0, PixelSurfActive ? 1 : 0, RunHeld ? 1 : 0, EdgeAssistMoves(pCommand->CommandNumber) ? 1 : 0);
			return Reset("another one has the movement");
		}

		search.Command = pCommand;
		search.Pawn = pPawn;
		search.Controller = pController;
		State.ViewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.ViewAngles.y;
		State.ViewPitch = pBase->ViewAngles ? pBase->ViewAngles->Angle.x : pre.ViewAngles.x;

		const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
		const uint8_t moveType = Read<uint8_t>(pawn, Field("C_BaseEntity", "m_nActualMoveType"), 2);
		search.Services = Read<uintptr_t>(pawn, Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
		if (moveType == MOVETYPE_LADDER || moveType == MOVETYPE_NOCLIP || !search.Services || !Read<uintptr_t>(pawn, Field("C_BaseEntity", "m_pGameSceneNode"), 0) || !RunCommandTrial::Ready())
			return Reset("no player");

		// ---- the player where the command starts ----

		uint32_t flags = 0;
		const bool started = RunCommandTrial::CommandStart(pController, pPawn, pCommand, [&]()
			{
				float start[3];
				if (RunCommandTrial::PredictedOrigin(pPawn, start))
					search.Origin = Vector3D(start[0], start[1], start[2]);
				else
					search.Origin = Vector3D(NAN, NAN, NAN);

				search.Velocity = Read<Vector3D>(pawn, Field("C_BaseEntity", "m_vecAbsVelocity"), Vector3D(NAN, NAN, NAN));
				flags = Read<uint32_t>(pawn, Field("C_BaseEntity", "m_fFlags"), 0);
				const float forward = Read<float>(search.Services, Field("CPlayer_MovementServices", "m_flCmdForwardMove"), 0.f);
				const float left = Read<float>(search.Services, Field("CPlayer_MovementServices", "m_flCmdLeftMove"), 0.f);
				State.StartForward = Finite(forward) ? forward : 0.f;
				State.StartLeft = Finite(left) ? left : 0.f;
			});

		if (!started || !Finite(search.Origin) || !Finite(search.Velocity) || !RunCommandTrial::Unpredicted(pController, pPawn, pCommand, search.Before))
			return Reset("no start");
		if (flags & FL_ONGROUND)
			return Reset("on the ground");

		PlayerHull(pawn, search.Services, search.Mins, search.Maxs);
		search.Standable = StandableNormal();
		if (!Finite(search.Standable) || search.Standable < 0.1f || search.Standable > 1.f)
			search.Standable = 0.7f;

		// ---- the ledge ----

		FindLedge(search);
		if (!search.Found && search.Velocity.z < 0.f && LegSurfVars::AssistFov > 0.f)
			FarLedge(search);
		if (!search.Found)
		{
			static ULONGLONG noLedgeLog = 0;
			if (search.Velocity.z > -40.f && search.Velocity.z < 140.f && Every(noLedgeLog, 250))
				MESSAGE_INFO("[ps] near the apex, no ledge: z %.2f vz %.1f, traces %d%s", search.Origin.z, search.Velocity.z, search.Used, search.OutOfTraces ? " (out of traces)" : "");
			return Reset("no ledge");
		}
		if (!search.Far)
		{
			FollowTurn(search);
			NextFace(search);
		}
		// (up a ramp being ridden the rise is the slope's: its gradient is only there on the locked one)
		const bool rising = SlopeVz(search.GradX, search.GradY, search.Velocity) > 0.f;

		const bool same = State.Locked && search.NormalX * State.NormalX + search.NormalY * State.NormalY > 0.96f && std::fabs(search.LedgeZ - StateLedgeAt(search.Origin)) <= 2.f;
		if (!same)
			State.Slips = 0;

		// ---- on the edge right now? ----

		const float speed = Length2D(search.Velocity);
		const float vz = SlopeVz(search.GradX, search.GradY, search.Velocity);
		const float height = search.Origin.z - (search.LedgeZ + CornerLift(search.GradX, search.GradY));
		const bool beside = std::fabs(search.Gap - SKIN) <= 1.f && height >= -8.f && height <= 2.f;
		if (!beside)
			State.Slips = 0;
		else if (State.LastVz <= -40.f && vz >= State.LastVz + 20.f && vz >= -15.f && vz <= 2.f)
			State.Slips = 1;
		else if (speed >= 5.f && (State.Slips < 1 ? (vz >= -7.f && vz <= -6.f) : (vz >= -15.f && vz <= 2.f)))
			State.Slips = (std::min)(State.Slips, 2) + 1;
		else
			State.Slips = 0;

		State.LastVz = vz;
		if (!same)
		{
			State.Locked = false;
			State.Hold = false;
			State.Bracket = false;
		}

		// ---- the directions ----

		float refYaw = pre.ViewAngles.y;
		if (speed >= 5.f)
			refYaw = std::atan2(search.Velocity.y, search.Velocity.x) * 57.295776f;

		search.WallYaw = YawAlong(search.NormalX, search.NormalY, refYaw);
		const float intoYaw = std::atan2(-search.NormalY, -search.NormalX) * 57.295776f;
		search.Side = WrapYaw(search.WallYaw - intoYaw) >= 0.f ? 1.f : -1.f;

		search.Slipping = beside && vz <= 0.5f && vz >= -8.f;
		search.Needed = search.Slipping ? 12 : 4;

		search.WishSpeed = PositiveOr(ConVarFloat("sv_air_max_wishspeed", 30.f), 30.f);
		const float airAccelerate = PositiveOr(ConVarFloat("sv_airaccelerate", 12.f), 12.f);
		const float maxSpeed = PositiveOr(Read<float>(search.Services, Field("CPlayer_MovementServices", "m_flMaxspeed"), 250.f), 250.f);
		const float friction = PositiveOr(Read<float>(search.Services, Field("CPlayer_MovementServices_Humanoid", "m_flSurfaceFriction"), 1.f), 1.f);

		const float radians = search.WallYaw * 0.017453292f;
		search.Along = std::fabs(cosf(radians) * search.Velocity.x + sinf(radians) * search.Velocity.y);
		search.MaxAngle = search.Along <= search.WishSpeed ? 90.f : (std::min)(AsinDegrees(search.WishSpeed / search.Along), 90.f);
		search.MinAngle = 0.f;
		if (search.WishSpeed < search.Along)
		{
			const float over = (std::max)(airAccelerate * maxSpeed * 0.015625f * friction - search.WishSpeed, 0.f);
			const float angle = search.Along <= over ? 90.25f : AsinDegrees(over / search.Along);
			search.MinAngle = -(std::min)(angle, 90.f);
		}

		if (!search.Save.Save(pCommand, pre.ViewAngles.y))
			return Reset("no command");

		// diag 12-10 (hull props: client trials say every cmd falls, the client is corrected while surfing them): the server's end of
		// the last cmd it ran next to the client's start of that cmd and of the one after. Listen server only, rides + 3 cmds after
		if (RIDE_DIAG)
		{
			struct Start { uint32_t Command = 0; Vector3D Origin, Velocity; };
			static Start starts[64];
			static uint32_t lastRide = 0;
			const uint32_t command = pCommand->CommandNumber;
			starts[command & 63] = { command, search.Origin, search.Velocity };
			// slips too: online (12-13) hull rides left the server at the catch or held tick 4 / 7, before ride cmd 1
			if (State.Held > 0 || State.Slips > 0)
				lastRide = command;
			if (lastRide && command - lastRide <= 3)
				Prediction::WatchTick(command, State.Held);
			uint32_t serverCommand = 0, words[12] = {};
			if (lastRide && command - lastRide <= 3 && Prediction::ServerPlayerOf(pPawn, serverCommand, words))
			{
				float w[12];
				memcpy(w, words, sizeof(w));
				const Start& k = starts[serverCommand & 63];
				const Start& next = starts[(serverCommand + 1) & 63];
				char after[160] = "not seen yet";
				if (next.Command == serverCommand + 1)
					std::snprintf(after, sizeof(after), "z %.4f vz %.2f at %.4f %.4f, minus server end %.4f %.4f %.4f", next.Origin.z, next.Velocity.z, next.Origin.x, next.Origin.y,
						next.Origin.x - w[0], next.Origin.y - w[1], next.Origin.z - w[2]);
				if (k.Command == serverCommand)
				{
					MESSAGE_INFO("[ps] server ran cmd %u (now %u, ride cmd %d): client start z %.4f vz %.2f at %.4f %.4f -> server end z %.4f vz %.2f at %.4f %.4f%s (dz %.4f); client start of %u: %s",
						serverCommand, command, State.Held, k.Origin.z, k.Velocity.z, k.Origin.x, k.Origin.y, w[2], w[5], w[0], w[1], (words[11] & FL_ONGROUND) ? " ON GROUND" : "",
						w[2] - k.Origin.z, serverCommand + 1, after);
				}
				else
				{
					MESSAGE_INFO("[ps] server ran cmd %u (now %u): its client start is not kept", serverCommand, command);
				}
			}
		}

		// ---- the plan ----

		Way way;
		if (SurfPinned(pCommand->CommandNumber))
		{
			// hung at a wall across the ledge: one move straight off the ledge's side, SurfLetGo keeps the ride off after it
			MESSAGE_INFO("[ps] pinned: %.1f u/s, z %.3f (ledge %.3f), wall (%.3f,%.3f), at %.1f %.1f: moved off the wall", speed, search.Origin.z, search.LedgeZ, search.NormalX, search.NormalY,
				search.Origin.x, search.Origin.y);
			way.Yaw = std::atan2(search.NormalY, search.NormalX) * 57.295776f;
			way.Forward = 1.f;
			State.Hold = false;
			State.Bracket = false;
			State.S = 0.f;
		}
		else if (Steer(search, way))
		{
			static ULONGLONG risingSteerLog = 0;
			if (rising && Every(risingSteerLog, 100))
				MESSAGE_INFO("[ps] rising, steered: gap %.4f, %.2f over it, vz %.0f", search.Gap, search.Origin.z - search.LedgeZ, search.Velocity.z);
			if (RIDE_DIAG && State.Held > 0)
				MESSAGE_INFO("[ps] steered diag ride cmd %d: gap %.4f, way yaw %+.1f f %.0f l %.0f cut %.3f turn %.1f, live - model d %.4f %.4f %.4f vz %.2f landed %.0f, natives %d backs %d seconds %d", State.Held,
					search.Gap, WrapYaw(way.Yaw - State.ViewYaw), way.Forward, way.Left, way.Cut, way.Turn, LiveOff[0], LiveOff[1], LiveOff[2], LiveOff[3], LiveOff[4], State.Natives, State.Backs, State.Seconds);
			State.Hold = false;
			State.Bracket = false;
			State.S = 0.f;
		}
		// the wall search only shoves the flight about out there (lab 12-21), the engine gets the cmd
		else if (search.Far || (State.Held == 0 && !rising && search.Gap > 1.5f && !HaveCrossCatch && !HeldAbove))
			return Reset("no way to the ledge");
		else if (rising)
		{
			static ULONGLONG risingLog = 0;
			if (Every(risingLog, 100))
				MESSAGE_INFO("[ps] rising, not steered: %s (gap %.4f, %.2f over it, vz %.0f, ducked %d)", SteerWhy, search.Gap, search.Origin.z - search.LedgeZ, search.Velocity.z,
					Read<bool>(search.Services, Field("CCSPlayer_MovementServices", "m_bDucked"), false) ? 1 : 0);
			return Reset("going up");
		}
		else
		{
			// every cmd on a ride: the drop's cmd was hidden by the throttle (12-04)
			if (State.Held > 0)
			{
				MESSAGE_INFO("[ps] ride cmd %d not steered: %s (gap %.4f, %.3f over it, vz %.2f, at %.1f %.1f), last native - model d %.4f %.4f %.4f vz %.2f landed %.0f, %d native fallback trials", State.Held, SteerWhy, search.Gap,
					search.Origin.z - search.LedgeZ, search.Velocity.z, search.Origin.x, search.Origin.y, LiveOff[0], LiveOff[1], LiveOff[2], LiveOff[3], LiveOff[4], NativeTried);
			}
			else if (Every(WhyLog, 250))
			{
				MESSAGE_INFO("[ps] not steered: %s (gap %.4f, %.2f over it, vz %.0f, at %.1f %.1f, wall %.3f %.3f)", SteerWhy, search.Gap, search.Origin.z - search.LedgeZ, search.Velocity.z,
					search.Origin.x, search.Origin.y, search.NormalX, search.NormalY);
			}
			// too far out or too late for a press straight in (30 u/s at most): the engine's assist turns in faster (lab 12-18: far falls caught +7 %)
			const bool onEdge = State.Held > 0 || (search.Velocity.z > ON_EDGE_SPEED && search.Velocity.z < 0.f && std::fabs(search.Origin.z - search.LedgeZ) < 0.2f);
			if (State.Held == 0 && (std::strcmp(SteerWhy, "under it") == 0 ||
				(!onEdge && !HaveCrossCatch && (std::strcmp(SteerWhy, "cannot be next to it in time") == 0 || std::strcmp(SteerWhy, "not next to it") == 0))))
				ClassicUnderCommand = pCommand->CommandNumber;
			way = FindWay(search, same);
			if (onEdge && !State.Hold && !HeldAbove && !HaveCrossCatch)
			{
				// 1 u inside the face, down on the top: a prop's hull keeps the wall search (its holds show in no model)
				const float off = 1.f + search.Gap + 16.f * (std::fabs(search.NormalX) + std::fabs(search.NormalY));
				const Vector3D in(search.Origin.x - search.NormalX * off, search.Origin.y - search.NormalY * off, search.LedgeZ + 0.25f);
				CGameTrace top;
				if (TraceHull("ps lost", in, Vector3D(in.x, in.y, in.z - 1.f), Vector3D(-0.5f, -0.5f, 0.f), Vector3D(0.5f, 0.5f, 0.1f), top) && PhysicsMesh::MeshOf(top))
				{
					ClassicLostCommand = pCommand->CommandNumber;
					ClassicLostWall[0] = search.NormalX;
					ClassicLostWall[1] = search.NormalY;
					ClassicLostWall[2] = search.Gap + 1.f / 32.f;
				}
			}
			// lab 12-13: flush ledges hold on the wall search's pick, the 1-tick catch drops them a tick later
			if (HaveCrossCatch && !State.Hold)
			{
				MESSAGE_INFO("[ps] crossing cmd: the wall search holds none, the game trial's catch sent");
				way = Way{};
				way.Yaw = CrossCatch.Yaw;
				way.Left = CrossCatch.Left;
			}
			// live 12-14 kerb step: 3 rides landed on the higher kerb's end corner as the box's back edge passed it; held 0.06 out they dropped and were caught
			if (HeldAbove)
			{
				const auto lands = [&](const Way& w) -> bool
					{
						TrialResult after;
						search.Save.Restore(search.Command);
						Put(search, w, State.StartForward, State.StartLeft);
						RunCommandTrial::Run(search.Controller, search.Pawn, search.Command, search.Before, 1, [&](int) -> bool
							{
								++search.SimTicks;
								after.Ok = ReadAfter(search.Pawn, search.Services, after);
								return true;
							}, true);
						search.Save.Restore(search.Command);
						// online 12-14: the drop off the corner pulled the hull to gap -0.0311 twice, too far in for any catch
						const bool pulledIn = after.Ok && after.Origin.z < search.Origin.z - 0.1f &&
							search.GapOf(after.Origin, search.NormalX, search.NormalY, search.Point) < 0.0005f;
						return !after.Ok || after.Landed || pulledIn;
					};
				if (lands(way))
				{
					int pick = -1;
					for (int k = 0; k < 4 && pick < 0; ++k)
					{
						Way w{};
						w.Yaw = AbovePushes[k].Yaw;
						w.Left = AbovePushes[k].Left;
						if (!lands(w))
						{
							pick = k;
							way = w;
						}
					}
					MESSAGE_INFO("[ps] ride cmd %d held over a higher top: the wall search's pick lands or drops too far in, %s", State.Held, pick < 0 ? "every push off too" : pick == 0 ? "pushed off 0.02" :
						pick == 1 ? "pushed off 0.04" : pick == 2 ? "pushed off 0.06" : "pushed off 0.1");
				}
			}
			if (RIDE_DIAG && State.Held > 0)
				MESSAGE_INFO("[ps] native diag ride cmd %d: grad %.4f %.4f, wall search yaw %+.1f f %.0f l %.0f cut %.3f s %+.3f hold %d | wall search trials (s:what slips/first-last):%s | native ends (yaw off view):%s", State.Held, search.GradX, search.GradY,
					WrapYaw(way.Yaw - State.ViewYaw), way.Forward, way.Left, way.Cut, State.S, State.Hold ? 1 : 0, WayDiagLen > 0 ? WayDiag : " none", NativeDiagLen > 0 ? NativeDiag : " none");
		}

		// online drop hunt 12-14: the exact yaw (hex) to test offline against the CRT / glibc sin/cos split
		if (RIDE_DIAG && State.Held > 0)
			MESSAGE_INFO("[ps] ride cmd %d sent yaw %a (view %a), left %.0f cut %.3f", State.Held, way.Yaw, State.ViewYaw, way.Left, way.Cut);
		State.PlanYaw = way.Yaw;
		State.PlanForward = way.Forward;
		State.PlanLeft = way.Left;
		State.PlanCut = way.Cut;
		State.PlanTurn = way.Turn;
		State.Phases = way.Phases;
		State.NormalX = search.NormalX;
		State.NormalY = search.NormalY;
		State.Point = search.Point;
		State.LedgeZ = search.LedgeZ;
		State.GradX = search.GradX;
		State.GradY = search.GradY;
		State.AnchorX = search.Origin.x;
		State.AnchorY = search.Origin.y;
		State.Locked = true;
		State.Far = search.Far;
		State.Command = pCommand->CommandNumber;
		State.WriteAgain = true;

		search.Save.Restore(pCommand);
		Put(search, way, State.StartForward, State.StartLeft);
		State.FirstButtons[0] = pCommand->ButtonState.Value;
		State.FirstButtons[1] = pCommand->ButtonState.ValueChanged;
		State.FirstButtons[2] = pCommand->ButtonState.ValueScroll;
		State.FirstPressCount = PressSteps(pCommand, State.FirstPresses, 16);
		// diag 12-11: the cmd as put, trialed here (ps context) vs `trial vs real` (end of pass 1)
		if (RIDE_DIAG && (State.Held > 0 || State.Slips > 0))
		{
			char ends[320];
			int len = 0;
			for (int v = 0; v < 3; ++v)
			{
				TrialResult after;
				RunCommandTrial::Run(search.Controller, search.Pawn, pCommand, search.Before, 1, [&](int) -> bool
					{
						after.Ok = ReadAfter(search.Pawn, search.Services, after);
						return true;
					}, v < 2);
				len += std::snprintf(ends + len, sizeof(ends) - len, after.Ok ? " | %s %.4f %.4f %.4f vz %.2f land %d" : " | %s none", v < 2 ? "game" : "run-cmd",
					after.Origin.x, after.Origin.y, after.Origin.z, after.Velocity.z, after.Landed ? 1 : 0);
			}
			MESSAGE_INFO("[ps] ps-context trial cmd %u (ride cmd %d, slips %d, %zu unpredicted before): start %.6f %.6f %.6f v %.5f %.5f %.5f%s", pCommand->CommandNumber, State.Held, State.Slips,
				search.Before.size(), search.Origin.x, search.Origin.y, search.Origin.z, search.Velocity.x, search.Velocity.y, search.Velocity.z, ends);
		}
		PixelRecodeActive = true;
		PixelSurfActive = true;

		const double took = ElapsedMs(search);
		if ((took > 4.0 || search.OutOfBudget) && Every(SlowLog, 1000))
			MESSAGE_INFO("[ps] slow command: %.2f ms, %d ticks simulated, %d traces%s", took, search.SimTicks, search.Used, search.OutOfBudget ? ", budget reached" : "");

		if (State.Slips < 3)
		{
			if (State.Held > 0 && State.Slips == 0)
				ReportHeld("off the edge");
			return;
		}

		++State.Held;
		ClassicHeldCommand = pCommand->CommandNumber;
		State.HeldSpeed = speed;
		State.HeldZ = search.Origin.z;
		if (!State.HitLogged)
		{
			State.HitLogged = true;
			MESSAGE_INFO("[ps] on the edge: z %.3f (ledge %.3f), gap %.5f, wall (%.3f,%.3f), %.0f u/s, at %.1f %.1f%s", search.Origin.z, search.LedgeZ, search.Gap, search.NormalX, search.NormalY, speed,
				search.Origin.x, search.Origin.y, search.GradX != 0.f || search.GradY != 0.f ? ", on a ramp" : OnRidge ? ", on a roof's edge" : "");
		}
	}

	// the plan once more, as the last thing that touches the cmd (see WriteRiseBug). True: this cmd is the pixelsurf's.
	bool WritePixelSurfClassic(CUserCmd* pCommand)
	{
		if (!PixelRecodeActive || !State.WriteAgain || State.Command != pCommand->CommandNumber || !(Variables::Misc::PixelSurf || Variables::Misc::TextureBug))
			return false;

		// a later pass carries mouse / keys moved since pass 1: view, pitch, jump / duck / sprint go out as pass 1's trial ran them
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		if (pBase->ViewAngles && Finite(State.ViewPitch))
		{
			*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pBase->ViewAngles) + 0x10) |= 1;
			pBase->ViewAngles->Angle.x = State.ViewPitch;
		}

		// press steps back before ApplyMove / ApplyPhases: phases give every step its yaw delta, as on pass 1
		PressStep now[16];
		const int nowCount = PressSteps(pCommand, now, 16);
		const int kept = (std::min)(State.FirstPressCount, 16);
		if (nowCount != State.FirstPressCount || !std::equal(now, now + kept, State.FirstPresses))
		{
			static ULONGLONG pressLog = 0;
			if (Every(pressLog, 1000))
				MESSAGE_INFO("[ps] cmd %u later pass: %d jump / duck steps, first pass had %d: put back", pCommand->CommandNumber, nowCount, State.FirstPressCount);
			RemoveMovementSteps(pCommand, PRESS_KEYS, false);
			for (int i = 0; i < kept; ++i)
				AddStep(pCommand, State.FirstPresses[i].Buttons, State.FirstPresses[i].Pressed, State.FirstPresses[i].When, 0.f, 0.f, true, false, false);
			SortSubtickSteps(pCommand);
		}

		Way way;
		way.Yaw = State.PlanYaw;
		way.Forward = State.PlanForward;
		way.Left = State.PlanLeft;
		way.Cut = State.PlanCut;
		way.Turn = State.PlanTurn;
		const MovePlan plan = PlanOf(way);
		ApplyMove(pCommand, State.StartForward, State.StartLeft, State.ViewYaw, plan, way.Cut, true);
		if (State.Phases.Count > 0)
			ApplyPhases(pCommand, plan.Yaw, State.Phases);
		DropEmptySteps(pCommand);

		constexpr uint64_t FIRST = IN_JUMP | IN_DUCK | IN_SPRINT;
		pCommand->ButtonState.Value = (pCommand->ButtonState.Value & ~FIRST) | (State.FirstButtons[0] & FIRST);
		pCommand->ButtonState.ValueChanged = (pCommand->ButtonState.ValueChanged & ~FIRST) | (State.FirstButtons[1] & FIRST);
		pCommand->ButtonState.ValueScroll = (pCommand->ButtonState.ValueScroll & ~FIRST) | (State.FirstButtons[2] & FIRST);
		SyncButtons(pCommand);
		MoveRebuiltCommand = pCommand->CommandNumber;
		return true;
	}
}
