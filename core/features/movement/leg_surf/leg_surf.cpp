#include "leg_surf.h"
#include "../shared/trick_plan.h"
#include "../shared/step_yaw.h"
#include "../texturebug/knobs.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <xmmintrin.h>

namespace MovementInternal
{
	bool LegSurfActive = false;
	uint32_t LegSurfHitCommand = 0;
	int LegSurfHitType = 0;
	bool LegSurfLastHead = false;
	int LegSurfRideCmds = 0;
	uint32_t LegSurfRideCommand = 0; // pixelsurf.cpp: last cmd the engine rode (commit or hold)
}

namespace LegSurf
{
	namespace
	{
		using TrickCore::Field;
		using TrickCore::Read;

		struct Kept
		{
			bool Valid = false;
			uint32_t Command = 0;
			Kind Type = Kind::None;
			bool Head = false;
			bool Forced = false;    // a surf kept while its line's own bind was off: the surf glue bind's (top L128-139)
			Plan P;
			float Forward = 0.f, Left = 0.f, ViewYaw = 0.f, ViewPitch = NAN;
			uint64_t FirstButtons[3] = {};  // value / changed / scroll as the kept check's trial ran them
			TickRec Pred;
		} Last;

		void KeepView(CBaseUserCmdPB* pBase, CUserCmd* pCommand, float viewYaw)
		{
			Last.ViewYaw = viewYaw;
			Last.ViewPitch = pBase->ViewAngles ? pBase->ViewAngles->Angle.x : NAN;
			Last.FirstButtons[0] = pCommand->ButtonState.Value;
			Last.FirstButtons[1] = pCommand->ButtonState.ValueChanged;
			Last.FirstButtons[2] = pCommand->ButtonState.ValueScroll;
		}

		// a kept catch / hold: the next cmds logged against it (does the hold go on in the game, what the coast does)
		struct Follow
		{
			int Left = 0, K = 0;
			float Nx = 0.f, Ny = 0.f, Gap = 0.f;
			Vector3D From;
		} follow;

		// "[leg surf] head" = the head surf bind's own engine call
		const char* Tag = "[leg surf]";

		const char* HeadPart(int heads)
		{
			static char text[32];
			if (heads <= 0)
				return "";
			std::snprintf(text, sizeof(text), ", %d head", heads);
			return text;
		}

		// per-cmd cost split for the slow cmd line
		double trialMs = 0.0;
		int trials = 0;

		struct Stopwatch
		{
			std::chrono::steady_clock::time_point At = std::chrono::steady_clock::now();
			double Ms() const { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - At).count(); }
		};

		struct Ride
		{
			bool On = false;
			int Cmds = 0, Held = 0, Solved = 0, Commits = 0, Bounces = 0, Assists = 0, Loose = 0, Heads = 0;
			float Z0 = 0.f, Z1 = 0.f, S0 = 0.f, S1 = 0.f, Low = 0.f;
			// commit cmds: why the solve found no catch, the wall and leg lines it saw
			int Count = 0, Walls = 0, Meshes = 0, Lines = 0;
			const char* Reason[6] = {};
			int Times[6] = {};
			bool HasNear = false;
			float Near = 0.f;
		} ride;

		// the kept cmds from the first kept type 5 on, while the ride lasts
		struct Hang
		{
			bool On = false;
			int Cmds = 0, Hangs = 0, Commits = 0, Surfs = 0, Held = 0, Stopped = 0;
			float Z0 = 0.f, Z1 = 0.f, S0 = 0.f, S1 = 0.f;
			ULONGLONG Log = 0;
		} hang;

		struct Misses
		{
			ULONGLONG Last = 0;
			int Total = 0, Count = 0;
			const char* Reason[8] = {};
			int Times[8] = {};
		} miss;

		struct After
		{
			bool Ok = false;
			Vector3D Origin, Velocity;
			bool Ground = false, Walk = true, Ducked = false, Apex = false;
		};

		struct Check
		{
			bool Stable = true, WantAlt = false, Transition = false;
		};

		void RideEnd(const char* why)
		{
			if (hang.On)
			{
				MESSAGE_INFO("[surf glue] engine hang over: %d cmds (%d type 5, %d commit, %d surf, %d held z, %d stopped), z %.3f -> %.3f, %.1f -> %.1f u/s: %s", hang.Cmds, hang.Hangs,
					hang.Commits, hang.Surfs, hang.Held, hang.Stopped, hang.Z0, hang.Z1, hang.S0, hang.S1, why);
			}
			hang = Hang{};
			if (ride.On && ride.Commits > 0)
			{
				std::string reasons;
				for (int i = 0; i < ride.Count; ++i)
					reasons += (i ? "; " : "") + std::string(ride.Reason[i]) + " x" + std::to_string(ride.Times[i]);
				char nearText[32] = "none";
				if (ride.HasNear)
					std::snprintf(nearText, sizeof(nearText), "%+.3f", ride.Near);
				MESSAGE_INFO("%s ride misses: %d commit cmds, solve said: %s | wall %d (mesh %d), leg line %d, nearest feet - line %s", Tag, ride.Commits, reasons.c_str(),
					ride.Walls, ride.Meshes, ride.Lines, nearText);
			}
			if (ride.On)
			{
				MESSAGE_INFO("%s ride over: %d cmds (%d held z, %d solved, %d commit, %d bounce, %d assist, %d kept on tolerance%s), z %.3f -> %.3f, %.1f -> %.1f u/s (lowest %.1f): %s",
					Tag, ride.Cmds, ride.Held, ride.Solved, ride.Commits, ride.Bounces, ride.Assists, ride.Loose, HeadPart(ride.Heads), ride.Z0, ride.Z1, ride.S0, ride.S1, ride.Low, why);
			}
			ride = Ride{};
		}

		void RideAdd(const Result& r, const Body& body, const After& a, bool exact, double ms, const char* why)
		{
			const float speed = hypotf(a.Velocity.x, a.Velocity.y);
			if (!ride.On)
			{
				ride.On = true;
				ride.Z0 = body.P.Origin.z;
				ride.S0 = ride.Low = hypotf(body.P.Velocity.x, body.P.Velocity.y);
				MESSAGE_INFO("%s ride start: type %d%s (%s), at %.2f %.2f, z %.3f, %.1f u/s, vz %.2f, gap %.5f, wall %.3f %.3f, %d cands %d lookaheads %d queued, score %.3f, ref %.1f, work %d, %.2f ms",
					Tag, static_cast<int>(r.Type), r.Head ? " head" : "", r.Why, body.P.Origin.x, body.P.Origin.y, body.P.Origin.z, ride.S0, body.P.Velocity.z, r.Gap, r.Nx, r.Ny, LastSolve.Cands, LastSolve.Evals, LastSolve.Queued, LastSolve.Score,
					LastSolve.RefSpeed, r.Work, ms);
			}
			++ride.Cmds;
			ride.Held += a.Origin.z == body.P.Origin.z;
			ride.Solved += r.Type == Kind::Surf && std::strcmp(r.Why, "commit") != 0;
			const bool commit = r.Type == Kind::Surf && std::strcmp(r.Why, "commit") == 0;
			ride.Commits += commit;
			if (commit)
			{
				const char* k = why && *why ? why : "commit only";
				int at = 0;
				while (at < ride.Count && std::strcmp(ride.Reason[at], k) != 0)
					++at;
				if (at < ride.Count)
					++ride.Times[at];
				else if (ride.Count < 6)
				{
					ride.Reason[ride.Count] = k;
					ride.Times[ride.Count++] = 1;
				}
				ride.Walls += LastLine.Wall;
				ride.Meshes += LastLine.Mesh;
				ride.Lines += LastLine.HasLeg;
				if (LastLine.HasLeg && (!ride.HasNear || std::fabs(LastLine.LegDz) < std::fabs(ride.Near)))
				{
					ride.HasNear = true;
					ride.Near = LastLine.LegDz;
				}
			}
			ride.Bounces += r.Type == Kind::Bounce;
			ride.Assists += r.Type == Kind::Assist;
			ride.Loose += !exact;
			ride.Heads += r.Head;
			ride.Z1 = a.Origin.z;
			ride.S1 = speed;
			ride.Low = (std::min)(ride.Low, speed);
		}

		void HangAdd(const Result& r, const Body& body, const After& a, double ms)
		{
			const bool parked = r.Type == Kind::SurfGlue && r.Parked;
			if (!hang.On && !parked)
				return;
			const float speed = hypotf(a.Velocity.x, a.Velocity.y);
			if (!hang.On)
			{
				hang.On = true;
				hang.Z0 = body.P.Origin.z;
				hang.S0 = hypotf(body.P.Velocity.x, body.P.Velocity.y);
				hang.Log = GetTickCount64();
				MESSAGE_INFO("[surf glue] engine hang start: %s%s, z %.3f, %.1f -> %.1f u/s predicted, vz %.2f -> %.2f, gap %.5f, wall %.3f %.3f", r.Why, r.Head ? " head" : "", body.P.Origin.z,
					hang.S0, hypotf(r.Pred.Vx, r.Pred.Vy), body.P.Velocity.z, r.Pred.Vz, r.Gap, r.Nx, r.Ny);
			}
			const bool commit = r.Type == Kind::Surf && std::strcmp(r.Why, "commit") == 0;
			++hang.Cmds;
			hang.Hangs += parked;
			hang.Commits += commit;
			hang.Surfs += r.Type == Kind::Surf && !commit;
			hang.Held += a.Origin.z == body.P.Origin.z;
			hang.Stopped += speed < 1.f;
			hang.Z1 = a.Origin.z;
			hang.S1 = speed;
			if (TrickCore::Every(hang.Log, 1000))
				MESSAGE_INFO("[surf glue] engine hang: cmd %d, held z %d, stopped %d (live 2D < 1), live 2D %.3f, z %.4f, kept by type 5 %d / commit %d / surf %d, %.2f ms", hang.Cmds,
					hang.Held, hang.Stopped, speed, a.Origin.z, hang.Hangs, hang.Commits, hang.Surfs, ms);
		}

		// one airborne stretch with the surf glue bind: why the hang search said no at the apex and where the feet came nearest a leg line
		struct GlueJump
		{
			bool On = false;
			uint32_t Last = 0;
			int Cmds = 0, Picks = 0, Kept = 0, Refused = 0, Count = 0;
			const char* Reason[10] = {};
			int Times[10] = {};
			const char* Refusal = "";
			float PrevVz = 0.f;
			int ApexAt = -1, NearAt = -1;
			float ApexZ = 0.f, ApexSpeed = 0.f, ApexGap = 0.f, ApexDz = NAN;
			float NearDz = NAN, NearZ = 0.f, NearVz = 0.f, NearSpeed = 0.f, NearGap = 0.f;
			const char *ApexWhy = "", *NearWhy = "";
		} glueJump;

		void GlueJumpEnd(const char* why)
		{
			GlueJump& j = glueJump;
			if (j.On && j.Cmds > 0)
			{
				std::string reasons;
				for (int i = 0; i < j.Count; ++i)
					reasons += (i ? "; " : "") + std::string(j.Reason[i]) + " x" + std::to_string(j.Times[i]);
				MESSAGE_INFO("[surf glue] engine jump over (%s): %d cmds, type 5 picked %d / kept %d / refused %d%s%s | apex at cmd %d: z %.3f, %.1f u/s, gap %.4f, feet - leg line %+.3f, %s | nearest leg line at cmd %d: feet %+.3f, z %.3f, vz %.1f, %.1f u/s, gap %.4f, %s | %s",
					why, j.Cmds, j.Picks, j.Kept, j.Refused, j.Refused ? ", last " : "", j.Refused ? j.Refusal : "", j.ApexAt, j.ApexZ, j.ApexSpeed, j.ApexGap, j.ApexDz, j.ApexWhy,
					j.NearAt, j.NearDz, j.NearZ, j.NearVz, j.NearSpeed, j.NearGap, j.NearWhy, reasons.c_str());
			}
			j = GlueJump{};
		}

		void GlueJumpAdd(uint32_t command, const Body& body, const char* why)
		{
			GlueJump& j = glueJump;
			if (j.On && j.Last + 1 != command)
				GlueJumpEnd("cmds skipped");
			const SurfGlueStats& s = LastSurfGlue;
			const float speed = hypotf(body.P.Velocity.x, body.P.Velocity.y), vz = body.P.Velocity.z;
			if (!j.On)
			{
				j.On = true;
				j.PrevVz = vz;
			}
			const int at = j.Cmds++;
			j.Last = command;
			int k = 0;
			while (k < j.Count && std::strcmp(j.Reason[k], why) != 0)
				++k;
			if (k < j.Count)
				++j.Times[k];
			else if (j.Count < 10)
			{
				j.Reason[j.Count] = why;
				j.Times[j.Count++] = 1;
			}
			j.Picks += s.Pick >= 0;
			const float dz = s.HasLeg ? s.FeetZ - s.LegZ : NAN;
			if (j.ApexAt < 0 && j.PrevVz > 0.f && vz <= 0.f)
			{
				j.ApexAt = at;
				j.ApexZ = body.P.Origin.z;
				j.ApexSpeed = speed;
				j.ApexGap = s.Gap;
				j.ApexDz = dz;
				j.ApexWhy = why;
			}
			if (std::isfinite(dz) && !(std::fabs(dz) >= std::fabs(j.NearDz)))
			{
				j.NearAt = at;
				j.NearDz = dz;
				j.NearZ = body.P.Origin.z;
				j.NearVz = vz;
				j.NearSpeed = speed;
				j.NearGap = s.Gap;
				j.NearWhy = why;
			}
			j.PrevVz = vz;
		}

		// why an airborne cmd was not taken, once a second
		void Miss(const char* why)
		{
			++miss.Total;
			int at = 0;
			while (at < miss.Count && std::strcmp(miss.Reason[at], why) != 0)
				++at;
			if (at < miss.Count)
				++miss.Times[at];
			else if (miss.Count < 8)
			{
				miss.Reason[miss.Count] = why;
				miss.Times[miss.Count++] = 1;
			}
			if (!TrickCore::Every(miss.Last, 1000))
				return;
			std::string text;
			for (int i = 0; i < miss.Count; ++i)
				text += (i ? "; " : "") + std::string(miss.Reason[i]) + " x" + std::to_string(miss.Times[i]);
			MESSAGE_INFO("%s not caught (%d airborne cmds): %s", Tag, miss.Total, text.c_str());
			const ULONGLONG last = miss.Last;
			miss = Misses{};
			miss.Last = last;
		}

		void ReadPlayer(C_CSPlayerPawn* pPawn, After& out, float* remainder)
		{
			const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
			const uintptr_t services = Read<uintptr_t>(pawn, Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
			float origin[3];
			out.Ok = RunCommandTrial::NodeOrigin(pPawn, origin);
			out.Origin = Vector3D(origin[0], origin[1], origin[2]);
			out.Velocity = Read<Vector3D>(pawn, Field("C_BaseEntity", "m_vecAbsVelocity"), Vector3D(NAN, NAN, NAN));
			out.Ground = (Read<uint32_t>(pawn, Field("C_BaseEntity", "m_fFlags"), 0) & FL_ONGROUND) != 0;
			out.Walk = Read<uint8_t>(pawn, Field("C_BaseEntity", "m_nActualMoveType"), MovementInternal::MOVETYPE_WALK) == MovementInternal::MOVETYPE_WALK;
			out.Ducked = Read<bool>(services, Field("CCSPlayer_MovementServices", "m_bDucked"), false);
			out.Apex = Read<bool>(services, Field("CCSPlayer_MovementServices", "m_bJumpApexPending"), false);
			out.Ok = out.Ok && TrickCore::Finite(out.Origin) && TrickCore::Finite(out.Velocity);
			if (remainder)
				*remainder = Read<float>(services, Field("CCSPlayer_MovementServices", "m_flAccumulatedJumpError"), 0.f);
		}

		uint32_t startedFor = 0;
		After startState;
		float startRemainder = 0.f;
		GameTimes startTimes;

		// the player at the start of the cmd's tick as prediction has it (the pre-state origin can be the drawn one, a fraction
		// of a tick behind: every plan then lands v * that fraction off the game's own run)
		bool Start(CUserCmd* pCommand, After& out, float& remainder)
		{
			C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
			CCSPlayerController* pController = Globals::LocalPlayerController;
			if (!pCommand || !pPawn || !pController || !RunCommandTrial::Ready() || RunCommandTrial::Running())
				return false;
			if (startedFor != pCommand->CommandNumber)
			{
				startState = After{};
				const auto read = [&]()
					{
						ReadPlayer(pPawn, startState, &startRemainder);
						ReadGameTimes(Read<uintptr_t>(reinterpret_cast<uintptr_t>(pPawn), Field("C_BasePlayerPawn", "m_pMovementServices"), 0),
							Read<int>(reinterpret_cast<uintptr_t>(pController), Field("CBasePlayerController", "m_nTickBase"), 0), startTimes);
					};
				if (!RunCommandTrial::CommandStart(pController, pPawn, pCommand, read))
					return false;
				startedFor = pCommand->CommandNumber;
			}
			out = startState;
			remainder = startRemainder;
			return out.Ok;
		}

		// `ticks` ticks of the cmd as it is now (the same cmd again each tick) through the game's movement; tick() sees each end, true stops
		int TrialRun(CUserCmd* pCommand, int ticks, const std::function<bool(int, const After&)>& tick)
		{
			C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
			CCSPlayerController* pController = Globals::LocalPlayerController;
			After at;
			float remainder = 0.f;
			if (!Start(pCommand, at, remainder))
				return 0;

			std::vector<CUserCmd*> before;
			if (!RunCommandTrial::Unpredicted(pController, pPawn, pCommand, before))
				return 0;

			const Stopwatch sw;
			const int ran = RunCommandTrial::Run(pController, pPawn, pCommand, before, ticks, [&](int t) -> bool
				{
					After a;
					ReadPlayer(pPawn, a, nullptr);
					return tick(t, a);
				}, false);
			trialMs += sw.Ms();
			++trials;
			return ran;
		}

		// one tick of the cmd as it is now through the game's movement
		bool Trial(CUserCmd* pCommand, After& out)
		{
			out = After{};
			TrialRun(pCommand, 1, [&](int, const After& a) { out = a; return true; });
			return out.Ok;
		}

		// the game's duck / unduck in the air (client 0xb00bd0, done before the air move): at once, the origin moves by half the
		// height change (0xb008c0, 9 u: feet up, top down); unduck only when the standing hull sweeps down that far clear (0xb009d0)
		bool Toggle(const World& w, const Body& body, Body& alt)
		{
			constexpr float SHIFT = (72.f - 54.f) * 0.5f;
			alt = body;
			if (!body.P.Ducked)
			{
				alt.P.Ducked = true;
				alt.P.Origin.z = SHIFT + alt.P.Origin.z;
				return true;
			}

			alt.P.Ducked = false;
			alt.P.Origin.z = alt.P.Origin.z - SHIFT;
			CGameTrace tr{};
			return TraceHull(w, body.P.Origin, alt.P.Origin, w.Rules.Mins, w.Rules.Maxs, tr) && !TrickCore::StartSolid(tr) && tr.Fraction == 1.f;
		}

		// pre-check a1a30: does the duck state flip this tick
		Check PreCheck(CUserCmd* pCommand, const World& w, const Body& body, bool inDuck, bool duckPose, int& work)
		{
			const bool before = body.P.Ducked;
			bool after = before;
			// ducked with duck held stays ducked (no trial: the raw cmd lacks a keepDuck hold and would unduck)
			if (inDuck && before)
				after = true;
			else if (inDuck || before)
			{
				After t;
				Body twin;
				if (pCommand && Trial(pCommand, t))
					after = t.Ducked;
				else if (inDuck != before)
					after = inDuck || !Toggle(w, body, twin);   // SimPlan never changes the duck: Toggle's air rule
				++work;
			}

			const bool dp = !inDuck && duckPose;
			Check c;
			c.Transition = after != before;
			c.Stable = !c.Transition || (dp && before);
			c.WantAlt = (!before && dp) || c.Transition;
			return c;
		}

		void SetLine(Result& r, const Sit& s)
		{
			r.LineValid = true;
			r.Nx = s.Nx;
			r.Ny = s.Ny;
			r.Gap = s.Gap;
		}

		// the commit hold of a sit into r (search L1170 / L1350)
		bool CommitInto(const World& w, const Sit& s, const Body& pose, Result& r)
		{
			r.Duck = pose.P.Ducked;
			SetLine(r, s);
			Cand io;
			if (!Commit(w, s, io))
				return false;
			r.Type = Kind::Surf;
			r.P = io.P;
			r.Pred = io.R;
			r.Head = false;
			r.Why = "commit";
			return true;
		}

		// search 3.7, leg only: normal pose (or the post-transition one), commit fallback, then the duck pose alternative
		const char* SurfPath(CUserCmd* pCommand, const World& w, const Body& body, const Switches& sw, bool inDuck, Result& r)
		{
			const Check pc = PreCheck(pCommand, w, body, inDuck, sw.DuckPose, r.Work);
			Body alt;
			const Body* prim = &body;
			const Body* sec = nullptr;
			if (!pc.Stable)
			{
				if (!Toggle(w, body, alt))
					return "no room to stand";
				prim = &alt;
				sec = &body;
			}

			Sit so;
			if (Solve(w, *prim, sec, sw, r, &so, false))
				return nullptr;
			const char* why = r.Why;
			if (so.S && so.SlideOk)
				CommitInto(w, so, *prim, r);

			if (!pc.Stable || !pc.WantAlt)
				return why;

			Body twin;
			if (!Toggle(w, body, twin))
				return why;
			Sit ap;
			ap.S = &twin;
			ap.Base = &body;
			ap.Tick = body.Tick;
			r.Work += 2;
			if (!Acquire(w, ap) || !(pc.Transition || (sw.Leg && ap.HasLeg)))
				return why;
			if (GateKeep(w, r, so, sw, r.Work))
				return nullptr;
			const char* keptWhy = r.Why;
			Switches alt2 = sw;
			alt2.Head = sw.Head && pc.Transition;
			if (Solve(w, twin, &body, alt2, r, &ap, !pc.Transition))
				return nullptr;
			r.Why = keptWhy;
			if (!pc.Transition)
				return r.Type != Kind::None ? nullptr : why;

			Result r2;
			if (!ap.S || !CommitInto(w, ap, twin, r2))
				return r.Type != Kind::None ? nullptr : why;
			r2.Work = r.Work;
			r = r2;
			return nullptr;
		}

		const char* BouncePath(CUserCmd* pCommand, const World& w, const Body& body, const Switches& sw, bool inDuck, Result& r)
		{
			int work = 0;
			const Check pc = PreCheck(pCommand, w, body, inDuck, sw.DuckPose, work);
			Body alt;
			const Body* prim = &body;
			const Body* sec = nullptr;
			// d440 L154-186: the duck change of this tick picks the hull; a released duck the duck pose keeps is the alternative
			if (pc.Transition)
			{
				if (!Toggle(w, body, alt))
					return "no room to stand";
				prim = &alt;
				sec = &body;
			}
			if (!Bounce(w, *prim, sec, sw, r, pc.Transition ? pc.Stable : pc.WantAlt))
				return "rising, no bounce";
			r.Work += work;
			return nullptr;
		}

		// search 0x1807c425730 Air Stuck entry, any vz (null = type 5): a duck change this tick searches from the toggled hull
		// (prim = twin, sec = live). Its twin exits: unduck without room = fail; the twin-on-ground exit (J1 fa83) cannot fire here,
		// Toggle never lands the twin (vt 0x208 before the toggle not modelled)
		const char* SurfGluePath(CUserCmd* pCommand, const World& w, const Body& body, const Switches& sw, bool inDuck, Result& r)
		{
			const Check pc = PreCheck(pCommand, w, body, inDuck, sw.DuckPose, r.Work);
			Body alt;
			const Body* prim = &body;
			const Body* sec = nullptr;
			if (!pc.Stable)
			{
				if (!Toggle(w, body, alt))
				{
					LastSurfGlue = SurfGlueStats{};
					return LastSurfGlue.Why = "sg: no room to stand";
				}
				prim = &alt;
				sec = &body;
			}
			if (SurfGlue(w, *prim, sec, sw.Head, r))
				return nullptr;
			return LastSurfGlue.Why && *LastSurfGlue.Why ? LastSurfGlue.Why : "sg: nothing found";
		}

		// top 2: bit-exact, else still in the air, same duck and (hold types) z / vz near the prediction. vz: the top de-quantizes
		// the live vz (371d70) like its predictions; here both sides are raw. Deviation: the poseDuck duck tolerance below
		const char* KeepRule(const Result& r, const After& a, bool& exact, bool poseDuck)
		{
			const TickRec& q = r.Pred;
			const bool airWalk = !a.Ground && a.Walk;
			exact = airWalk == !q.Ended && a.Origin.x == q.Origin.x && a.Origin.y == q.Origin.y && a.Origin.z == q.Origin.z && a.Velocity.x == q.Vx && a.Velocity.y == q.Vy &&
				a.Velocity.z == q.Vz;
			if (exact)
				return nullptr;
			if (!airWalk)
				return "kept check: landed";
			// approach holds nothing: duck held while the game still ducks in (sim hull is instant) is fine. Other types: the held
			// button alone (game mid duck, pose the sim ran unducked) is no mismatch, z / vz below judge the hull
			if (a.Ducked != r.Duck && a.Ducked != poseDuck && r.Type != Kind::Approach)
				return "kept check: duck differs";
			const bool holdType = r.Type == Kind::Surf || r.Type == Kind::Bounce || r.Type == Kind::SurfGlue;
			if (holdType && !(std::fabs(a.Velocity.z - q.Vz) < 1.f && std::fabs(a.Origin.z - q.Origin.z) < 0.02f))
				return "kept check: z / vz off";
			// top L446-449
			if (r.Type == Kind::SurfGlue && !(hypotf(q.Vx, q.Vy) + 1.f > hypotf(a.Velocity.x, a.Velocity.y)))
				return "kept check: faster than the hang";
			return nullptr;
		}

		// bounce candidates of the live tick through the game's movement (BounceGameCheck), a few trials a cmd
		struct LiveCheck
		{
			CUserCmd* Cmd = nullptr;
			float ViewYaw = 0.f, Fwd = 0.f, Left = 0.f;
			bool InDuck = false;
			int Budget = 0, Checked = 0, Refused = 0, GameJudged = 0;
			bool Out = false;
			const char* FirstWhy = nullptr;
			const World* W = nullptr;
			const Body* B = nullptr;
			Vector3D FirstD;
			float FirstVz = 0.f, FirstPredVz = 0.f;
		} live;

		constexpr int BOUNCE_TRIALS = 20;
		constexpr double BOUNCE_TRIAL_MS = 2.5;

		// surf glue: the last cmd ended stopped on the line (game's own tick: 2D < 1, z kept or stop dead)
		struct GlueHold
		{
			uint32_t Command = 0;
			float Nx = 0.f, Ny = 0.f, Gap = 0.f;
			bool Head = false;
			ULONGLONG Log = 0;
			// the last glue bind cmds kept with z held on a line, any speed (lab head hangs cycle: stop, ~30 u/s push, stop)
			struct Rec
			{
				Plan P;
				float End = 0.f, Nx = 0.f, Ny = 0.f, Gap = 0.f;
				bool Head = false;
			} Ring[4];
			int Count = 0, Next = 0, Replayed = 0;
			uint32_t RingCommand = 0;
		} glueHold;

		bool SamePlan(const Plan& a, const Plan& b)
		{
			return a.Count == 0 && b.Count == 0 && a.Type == b.Type && a.N == b.N && a.Fwd0 == b.Fwd0 && a.Fwd1 == b.Fwd1 && a.Yaw0 == b.Yaw0 && a.Yaw1 == b.Yaw1;
		}

		// deviation (user 12-14 "stop mid surf and stay stuck, never fall off"): while hung, the keeper press is the one the game's own
		// movement holds (live keep checks refused model holds 1/32 off the wall). First the last kept z-held plans again, ending no faster
		// than they did (one trial each instead of the engine search, 2..7 ms a lab head hang tick); then from rest k/64 into the wall and
		// coast. Cmd restored
		bool GlueKeep(CUserCmd* pCommand, CBaseUserCmdPB* pBase, const Body& body, bool inDuck, Result& r)
		{
			const uint32_t command = pCommand->CommandNumber;
			const bool ring = glueHold.RingCommand + 1 == command && glueHold.Count > 0;
			const bool rest = glueHold.Command + 1 == command && hypotf(body.P.Velocity.x, body.P.Velocity.y) < 1.f;
			if (!ring && !rest)
				return false;
			const float viewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : body.ViewYaw;
			struct Try
			{
				Plan P;
				float Limit = 1.f;
				const GlueHold::Rec* From = nullptr;
			} list[14];
			int count = 0;
			for (int j = 0; ring && j < glueHold.Count; ++j)
			{
				const GlueHold::Rec& e = glueHold.Ring[(glueHold.Next + 3 - j) % 4];
				list[count++] = { e.P, (std::max)(e.End + 1.f, 1.f), &e };
			}
			const float into = atan2f(-glueHold.Ny, -glueHold.Nx) * 57.29578f;
			for (const int k : { 1, 2 })
				for (const float lean : { 0.f, 30.f, -30.f, 60.f, -60.f })
					if (rest)
					{
						Plan& p = list[count++].P;
						p.Type = 2;
						p.N = k;
						p.Fwd0 = true;
						p.Fwd1 = false;
						p.Yaw0 = p.Yaw1 = Norm180(into + lean);
					}
			int tries = 0;
			for (int i = 0; i < count; ++i)
			{
				Plan p = list[i].P;
				p.Duck = body.P.Ducked || inDuck;
				TrickCore::CommandSave save;
				if (!save.Save(pCommand, viewYaw))
					return false;
				const CommandRecord record = Record;
				After a;
				++tries;
				const bool held = WritePlan(pCommand, p, viewYaw, body.FwdNow, body.LeftNow) && Trial(pCommand, a) && !a.Ground && a.Walk &&
					a.Origin.z == body.P.Origin.z && hypotf(a.Velocity.x, a.Velocity.y) < list[i].Limit;
				save.Restore(pCommand);
				Record = record;
				if (!held)
					continue;
				const GlueHold::Rec* e = list[i].From;
				const int work = r.Work;
				r = Result{};
				r.Type = Kind::SurfGlue;
				r.P = p;
				r.Pred.Ok = true;
				r.Pred.Ended = false;
				r.Pred.Origin = a.Origin;
				r.Pred.Vx = a.Velocity.x;
				r.Pred.Vy = a.Velocity.y;
				r.Pred.Vz = a.Velocity.z;
				r.Head = e ? e->Head : glueHold.Head;
				r.Duck = body.P.Ducked;
				r.LineValid = true;
				r.Nx = e ? e->Nx : glueHold.Nx;
				r.Ny = e ? e->Ny : glueHold.Ny;
				r.Gap = e ? e->Gap : glueHold.Gap;
				r.Parked = hypotf(a.Velocity.x, a.Velocity.y) < 1.f;
				r.Work = work + tries;
				r.Why = "surf glue keeper";
				glueHold.Replayed += e != nullptr;
				return true;
			}
			if (TrickCore::Every(glueHold.Log, 1000))
				MESSAGE_INFO("[surf glue] keeper: the game held none of %d presses (z %.3f, %.2f u/s, vz %.2f, wall %.3f %.3f, gap %.5f, %d kept plans, %d replayed), back to the search",
					tries, body.P.Origin.z, hypotf(body.P.Velocity.x, body.P.Velocity.y), body.P.Velocity.z, glueHold.Nx, glueHold.Ny, glueHold.Gap, ring ? glueHold.Count : 0,
					glueHold.Replayed);
			return false;
		}

		// a surf the game held last cmd (z kept or vz reset on this wall)
		struct SurfHold
		{
			uint32_t Command = 0;
			float Nx = 0.f, Ny = 0.f, D = 0.f;   // the wall plane: gap = D + n . origin
			float Line = FLT_MAX;                // its leg line (none seen: FLT_MAX)
			bool Head = false;
			bool Thin = false;                   // the last cmd was held by a Thin plan
			bool Flat = false;                   // a Flat one (Thin set too)
			int Cut = 0;                         // its cut
			float ThinLine = FLT_MAX;            // the line's height
			int Kept = 0;
			ULONGLONG Log = 0, MissLog = 0;
		} surfHold;

		// lab 12-14 (tb engine rows): 6 ms lost 5-60 rides to the end, 10 ms up to 3, 14 ms none; worst cmd 31-40 -> 18 ms
		constexpr double SEARCH_MS = 14.0;
		// leg lines from a fall: DRY_WORK ends the dry ones, more time finds no more (lab 12-16: rides to the end 4400 -> 4392, cmds over 8 ms
		// halved). Head lines alone need the long one (ducked 90 -> 82 of 200)
		constexpr double LEG_SEARCH_MS = 7.0;
		// while a surf is held (user 12-14 "every surf on it lags"): held ticks searched the full 14 ms. Lab 5 ms: avg cmd about half,
		// ps rows same, tb engine rows -6..9 % to the end (3 ms: -13..15 %)
		constexpr double HOLD_SEARCH_MS = 5.0;
		const char* const KEEPER_WHY = "surf keeper";

		// deviation (user 12-14 "surf longer", 12-15 "surfs but falls off", nuke clip lip): keeps a surf the game held last cmd. Live = lab 12-15:
		// a whole-tick press whose speed into the wall is ~2.6 u/s holds the lip (forward or back side of the wall normal, any speed); each
		// held tick leaves the box 1/32 u/s off the wall, so the gap creeps to ~0.0215 in ~40 ticks and nothing holds there. Late in the creep
		// some presses make the game snap the box back in (gap ~0.004, speed into the wall); then only a press out, then in, holds, and the
		// creep starts over. So: presses by the into-speed wanted, run in the model with the ticks after, longest life first.
		namespace Keep
		{
			constexpr float CREEP = 1.f / 2048.f;   // gap a held tick adds
			constexpr float GAP_END = 0.0215f;      // no hold past it
			constexpr float SNAP_GAP = 0.012f;      // from here on snaps are looked for (lab 12-15: found in 70 % of the ticks here, 90 % at 0.0145)
			constexpr float KICKED = 0.3f;          // speed into the wall after a snap
			constexpr int TICKS = 8, TRIALS = 4;
			constexpr int FRESH = 32;               // a life like this = the creep started over
			constexpr int LIFE_OK = 16;             // an engine plan with this life is left alone
			constexpr double MS = 2.0;
			constexpr float SLOW = 40.f;            // no press brakes the ride under this

			struct Pick
			{
				Plan P;
				int Ticks = 0, Life = 0;
				float Z = 0.f, Along = 0.f, Score = -FLT_MAX;   // Z = the lowest of the first and the last tick
				// no height or speed is worth a dead end
				bool Dead() const { return Ticks < 3; }
				bool Over(const Pick& o) const { return Dead() != o.Dead() ? !Dead() : Score > o.Score; }
			};

			struct Frame
			{
				float Nx, Ny, D;      // wall plane: gap = D + n . origin
				float Low;            // feet under this have no snap: the lip - 1/64 (no line: none)
				float Into, Sign;     // yaw straight into the wall; + leans = the way it slides
				float Accel;          // one tick's air accel
				bool Duck;
				Frame(const World& w, const Body& b, bool duck) : Frame(w, b, duck, surfHold.Nx, surfHold.Ny, surfHold.D, surfHold.Line - 0.02f) {}
				// d = the plane: gap - n . origin
				Frame(const World& w, const Body& b, bool duck, float nx, float ny, float d, float low) : Nx(nx), Ny(ny), D(d), Low(low), Duck(duck)
				{
					Into = atan2f(-Ny, -Nx) * 57.29578f;
					// the tangent (-ny, nx) is into - 90
					Sign = -Ny * b.P.Velocity.x + Nx * b.P.Velocity.y >= 0.f ? -1.f : 1.f;
					Accel = (b.P.Ducked ? w.Rules.MaxSpeed * DUCK_WISH : w.Rules.MaxSpeed) * w.Rules.AirAccelerate * b.P.Friction / 64.f;
				}
				float Gap(const Body& b) const { return D + Nx * b.P.Origin.x + Ny * b.P.Origin.y; }
				float In(const Body& b) const { return -(Nx * b.P.Velocity.x + Ny * b.P.Velocity.y); }
				float Along(const Body& b) const { return -Sign * (-Ny * b.P.Velocity.x + Nx * b.P.Velocity.y); }

				// lean of a `part` tick press that moves the box at `want` u/s into the wall (the accel's first half goes in before the move);
				// side + = forward. in / along = its speed, in = what the whole press leaves
				float Lean(float want, float side, float part, float& in, float& along) const { return LeanFor(Accel, want, side, part, in, along); }
				// coast n/64, then press
				Plan Press(const Body& b, int n, float want, float side) const
				{
					float in = In(b), along = Along(b);
					Plan p;
					p.Duck = Duck;
					p.Yaw0 = p.Yaw1 = Norm180(Into + Sign * Lean(want, side, (64 - n) / 64.f, in, along));
					p.Fwd0 = n == 0;
					p.Fwd1 = n > 0;
					p.Type = n > 0 ? 2 : 1;
					p.N = n;
					return p;
				}
				// n/64 at want0 (out of the wall), the rest at want1
				Plan OutIn(const Body& b, int n, float want0, float side0, float want1, float side1) const
				{
					float in = In(b), along = Along(b);
					Plan p;
					p.Duck = Duck;
					p.Type = 2;
					p.N = n;
					p.Fwd0 = p.Fwd1 = true;
					p.Yaw0 = Norm180(Into + Sign * Lean(want0, side0, n / 64.f, in, along));
					p.Yaw1 = Norm180(Into + Sign * Lean(want1, side1, (64 - n) / 64.f, in, along));
					return p;
				}
			};

			// not a stop: a tick that takes most of the way off is the game's stop-dead, the ride is over
			bool Holds(const Frame& f, const Body& from, const TickRec& t, const Body& end)
			{
				return t.Ok && !t.Ended && t.Vz > -9.5f && t.Vz <= RISE_VZ && t.Origin.z > from.P.Origin.z - 0.1f && hypotf(t.Vx, t.Vy) >= 1.f &&
					f.Along(end) > (f.Along(end) < f.Along(from) - 1.f ? (std::max)(SLOW, 0.6f * f.Along(from)) : 1.f);
			}

			// fn(plan) for the presses worth a try from `b`, likely ones first; fn true = enough. wide = the whole list; back = the ones that
			// brake, for when nothing else holds
			template <typename Fn>
			void Presses(const Frame& f, const Body& b, bool wide, bool back, Fn&& fn)
			{
				const float side = back ? -1.f : 1.f;
				if (f.In(b) > KICKED)
				{
					// lab 12-15, 98 snapped states: these keep 91 of them at the height a later snap needs
					struct Pair { int N; float Want0, Side0, Want1; };
					static constexpr Pair HIGH[] = { { 8, 0.f, -1.f, 5.5f }, { 12, -0.3f, 1.f, 1.5f }, { 16, -2.1f, 1.f, 1.5f }, { 8, 0.f, -1.f, 4.f }, { 8, -2.1f, -1.f, 4.f },
						{ 8, 0.f, -1.f, 2.f }, { 48, 1.2f, 1.f, -0.5f }, { 56, 0.9f, 1.f, -0.5f }, { 44, 0.3f, -1.f, 2.5f } };
					if (!back)
						for (const Pair& h : HIGH)
							if (fn(f.OutIn(b, h.N, h.Want0, h.Side0, h.Want1, 1.f)))
								return;
					for (const int n : { 8, 16, 32 })
						for (const float out : { 1.f, -1.f })
							if (fn(f.OutIn(b, n, 0.5f * f.In(b), out, 0.f, side)))
								return;
					for (const float out : { 1.f, -1.f })
						for (const int n : { 20, 12, 16, 24, 8 })
							for (const float want : { 0.f, -0.3f, 0.3f })
								for (const float in : { 2.6f, 2.f, 3.2f })
									if ((wide || (n != 24 && n != 8 && want == 0.f)) && fn(f.OutIn(b, n, want, out, in, side)))
										return;
				}
				// on the lip's top edge only a coast holds and it drifts in to gap 0: coast a part, then off the wall = down to the usual height
				else if (wide && !back && f.In(b) > 0.f)
				{
					for (const int n : { 32, 40, 48, 24, 16, 56, 8 })
						for (const float want : { -0.1f, -0.5f, -1.5f })
							for (const float out : { 1.f, -1.f })
								if (fn(f.Press(b, n, want, out)))
									return;
				}
				// late in the creep: the snaps sit in a thin band
				else if (wide && !back && f.Gap(b) >= SNAP_GAP && b.P.Origin.z >= f.Low)
					for (const int n : { 0, 1, 2, 3, 4, 6, 8 })
						for (int k = 0; k < 22; ++k)
							if (fn(f.Press(b, n, 1.4f + 0.05f * k, side)))
								return;
				for (const float want : { 2.6f, 2.f, 3.2f, 4.2f })
					if (fn(f.Press(b, 0, want, side)))
						return;
				if (!wide && back)
					return;
				for (const int n : { 2, 8, 1, 4, 16, 32 })
					for (const float want : { 2.4f, 2.f, 3.f, 4.f })
						if ((wide || want == 2.4f) && fn(f.Press(b, n, want, side)))
							return;
				if (wide)
					for (const float want : { 1.f, 1.5f, 5.5f, 7.f })
						if (fn(f.Press(b, 0, want, side)))
							return;
			}

			// ticks (up to max) the model keeps holding from `at` without a brake, the first press that holds each tick; at = the last one's end
			int Chain(const World& w, const Frame& f, Body& at, int max, int& sims, double until)
			{
				int ticks = 0;
				for (bool more = true; more && ticks < max && AirModel::Clock() < until;)
				{
					more = false;
					Presses(f, at, false, false, [&](const Plan& p)
						{
							Body next;
							++sims;
							if (!Holds(f, at, SimPlan(w, at, p, &next), next))
								return false;
							at = next;
							++ticks;
							return more = true;
						});
				}
				return ticks;
			}

			// a press that held, rated: the ticks the hull may go on (the chain, at its full length the creep that is left too), a lip the snap
			// still reaches, less the speed it cost
			Pick Rate(const World& w, const Frame& f, const Plan& p, const Body& from, Body at, int& sims, double until)
			{
				const float first = at.P.Origin.z;
				Pick k;
				k.P = p;
				k.Ticks = 1 + Chain(w, f, at, TICKS - 1, sims, until);
				// the gap left to creep; drifting in (a ride on the lip's top edge) it ends at 0
				const float in = f.In(at), gap = f.Gap(at);
				const float left = in > 0.004f ? (std::min)(gap * 64.f / in, (GAP_END - gap) / CREEP) : (GAP_END - gap) / CREEP;
				k.Life = k.Ticks < TICKS ? k.Ticks : TICKS + static_cast<int>(std::clamp(left, 0.f, 200.f));
				k.Z = at.P.Origin.z;
				const bool high = first >= f.Low;
				k.Z = (std::min)(k.Z, first);
				k.Along = f.Along(at);
				k.Score = k.Life + (k.Ticks >= TICKS && at.P.Origin.z >= f.Low ? high ? 15.f : 5.f : 0.f) - 0.4f * (std::max)(0.f, f.Along(from) - k.Along);
				// lip height not seen yet (the first ticks after a catch): every 1/64 step down counts
				if (f.Low > 1e6f)
					k.Score -= 8.f * 64.f * (std::max)(0.f, from.P.Origin.z - k.Z);
				return k;
			}
		}

		const char* const THIN_WHY = "thin line keeper";

		// A line flush in the wall (a brush's top or bottom right behind its face, live 12-15 "1 tick" seams). Inside the 7/256 skin the cast
		// answers with the floor there for a sweep whose speed into the wall is about gap / hull height of its fall speed; a bit more and it is
		// the wall. Where the upper brush is lower than the box, a whole tick at that speed also grazes its top edge on the 1/32 push up: the
		// wall clip leaves the box 1/2048 u further off each tick and past 7/256 nothing holds. A tick cut in two falls less a piece: floor, no
		// graze, and the box drifts in. Lab 12-15: 98 % of the held states have such a tick, at any speed along
		// std::nearbyint = CRT call without /arch:AVX, was most of the search time
		inline int Near(float v) { return _mm_cvtss_si32(_mm_set_ss(v)); }

		namespace Thin
		{
			constexpr double MS = 2.0;
			constexpr float GAP_MIN = 0.003f;
			constexpr int FALLS = 16, STEPS = 40, LOOK = 4, TRIALS = 5, NODES = 6000, HIGH = 4, CUTS = 9, SIMS = 40;

			// held state in the units the contacts are decided in: height over the line and fall carried over in 1/64 u
			struct At
			{
				int H = 2;
				float Vz = 0.f, Rest = 0.f;
				float Out = 0.f;                 // u the gap grew
				float Mid = 0.f;                 // u/s into the wall at the cut
			};

			struct Way
			{
				Plan P;
				int Cut = 0;
				float Want = 0.f, Out = 0.f;
			};

			// what the cast answers h/64 over the line for a fall of d/64 and k float steps into the wall in n/64 of a tick, asked once each (n in eighths)
			struct Table
			{
				const World& W;
				const Body& B;
				const Keep::Frame& F;
				Vector3D O, Maxs;
				float Step = 0.f, Gap = 0.f, Tall = 72.f, G = 800.f;
				int H = 0, Casts = 0, Nodes = 0;
				double Until = 0.0;
				int8_t Got[HIGH][CUTS][FALLS + 2][STEPS + 1];

				Table(const World& w, const Body& b, const Keep::Frame& f, double until) : W(w), B(b), F(f), O(b.P.Origin), Maxs(w.Rules.Maxs), G(w.Rules.Gravity), Until(until)
				{
					Maxs.z = Tall = b.P.Ducked ? 54.f : w.Rules.Maxs.z;
					Gap = f.Gap(b);
					const float at = (std::max)(std::fabs(f.Nx * O.x), std::fabs(f.Ny * O.y));
					// near the map's middle a float step is finer than the windows need
					Step = (std::max)(std::nextafter(at, FLT_MAX) - at, 1.f / 131072.f);
					std::memset(Got, -1, sizeof(Got));
				}
				// 0 nothing, 1 the wall, 2 the floor; d 0 = the 1/32 push up after a floor, FALLS + 1 = the same with a 1/64 of carried rest
				int Cast(int h, int n, int d, int k)
				{
					int8_t& got = Got[(std::min)(h - 2, HIGH - 1)][(n + 4) / 8][d][k];
					if (got < 0)
						got = static_cast<int8_t>(Sweep(k * Step, n / 64.f, (!d ? 2.f : d > FALLS ? 3.f : -d) / 64.f, h - H));
					return got;
				}
				// a sweep of `part` of a tick's way along, `move` into the wall and `up`, from `over`/64 over the box
				int Sweep(float move, float part, float up, int over = 0, float* fraction = nullptr)
				{
					++Casts;
					const float in = F.In(B) / 64.f;
					const Vector3D to(O.x + part * (B.P.Velocity.x / 64.f + F.Nx * in) - F.Nx * move, O.y + part * (B.P.Velocity.y / 64.f + F.Ny * in) - F.Ny * move, O.z + over / 64.f + up);
					const Vector3D from(O.x, O.y, O.z + over / 64.f);
					CGameTrace tr;
					if (!TraceHull(W, from, to, W.Rules.Mins, Maxs, tr) || TrickCore::StartSolid(tr))
						return 1;
					if (fraction)
						*fraction = tr.Fraction;
					return !(tr.Fraction < 1.f) ? 0 : tr.Normal.z >= W.Rules.Standable ? 2 : 1;
				}
				// the box's height over the line, from a fall that meets it
				bool FindLine(float known = FLT_MAX)
				{
					const float over = (O.z - known) * 64.f;
					if (over > 1.5f && over < HIGH + 1.5f)
					{
						H = static_cast<int>(std::lround(over));
						return true;
					}
					const int first = (std::max)(1, static_cast<int>(0.9f * Gap * 14.f / 64.f / Tall / Step));
					for (int k = first, i = 0; k <= STEPS && i < 24; ++i, k += 1 + i / 8)
					{
						float fraction = 1.f;
						if (Sweep(k * Step, 1.f, -14.f / 64.f, 0, &fraction) != 2)
							continue;
						H = 2 + static_cast<int>(std::lround(fraction * 14.f));
						return H - 2 < HIGH;
					}
					return false;
				}
				// n/64 of a tick from s at v into the wall; false = the box is lost
				bool Piece(At& s, int n, float& v)
				{
					const float half = 0.5f * G * n / 4096.f, down = -(s.Vz - half) * n / 64.f - s.Rest;
					const int d = Near(down);
					const float rest = d - down;
					const int k = Near((std::max)(v, 0.f) * n / 4096.f / Step);
					if (d > FALLS || d < 0)
						return false;
					if (v < 0.f || s.H - d >= 2)
					{
						if (s.H - d < 2 || (k > 0 && k <= STEPS && d > 0 && Cast(s.H, n, d, k) == 1) || k > STEPS)
							return false;
						s.H -= d;
						s.Vz -= 2.f * half;
						s.Rest = rest;
						s.Out -= v * n / 4096.f;
						return true;
					}
					// out of the skin there is nothing to stand on
					if (k < 1 || k > STEPS || Gap + s.Out - k * Step >= HOLD_GAP || Cast(s.H, n, d, k) != 2)
						return false;
					s.Vz = 1.f / 32.f - half;
					// what is left of the piece moves on at 1/32 u/s up
					const float more = rest + n * (1.f - (s.H - 2.f) / d) / 2048.f;
					const int up = Near(more);
					s.Rest = more - up;
					if (up >= 0 && up < 2 && Cast(2, n, up ? FALLS + 1 : 0, k) == 0)
					{
						s.H = 4 + up;
						s.Out -= v * n / 4096.f;
					}
					else
					{
						s.H = 2 + up;
						v = -1.f / 32.f;
						s.Out += n / 4096.f / 32.f;
					}
					return s.H >= 2;
				}
				// ways to hold a tick from s, those that go on for `look` more ticks; take(cut, want, want of the rest (NAN: coast), end) true = enough
				bool Ways(const At& s, int last, int look, const std::function<bool(int, float, float, const At&)>& take)
				{
					const int from = last ? last : 28;
					for (int i = 0; i < 2 * 57; ++i)
					{
						const int n = from + (i & 1 ? (i + 1) / 2 : -i / 2);
						if (n < 8 || n > 64)
							continue;
						const float unit = Step * 4096.f / n, base = Gap / Tall * (0.5f * G * n / 4096.f - s.Vz);
						const int lo = (std::max)(1, static_cast<int>(0.7f * base / unit)), hi = (std::min)(STEPS, lo + 10);
						for (int k = lo; k <= hi; ++k)
							for (const float off : { 0.f, 0.35f, -0.35f })
							{
								if (++Nodes > NODES || (Nodes % 64 == 0 && AirModel::Clock() > Until))
									return false;
								At m = s;
								const float want = (k + off) * unit;
								float v = want;
								if (!Piece(m, n, v))
									continue;
								// the rest of the tick: coast, a step out, or down on the line again
								const float unit2 = n < 64 ? Step * 4096.f / (64 - n) : 0.f;
								const int down2 = n < 64 ? static_cast<int>((0.5f * G * (64 - n) / 4096.f - m.Vz) * (64 - n) / 64.f) : 0, k2 = static_cast<int>(0.85f * k * down2 / (std::max)(1.f, (0.5f * G * n / 4096.f - s.Vz) * n / 64.f));
								const float rests[4] = { NAN, -unit2, (std::max)(1, k2) * unit2, (k2 + 1) * unit2 };
								for (int j = 0; j < (n < 64 ? 4 : 1); ++j)
								{
									At e = m;
									float v2 = std::isnan(rests[j]) ? v : rests[j];
									e.Mid = v;
									if ((n < 64 && !Piece(e, 64 - n, v2)) || Gap + e.Out >= HOLD_GAP + (look ? -1e-5f : 5e-4f) || e.Vz < -9.5f)
										continue;
									if (look > 0 && !Ways(e, n, look - 1, [](int, float, float, const At&) { return true; }))
										continue;
									if (take(n, want, rests[j], e))
										return true;
								}
							}
					}
					return false;
				}
			};
		}

		// Line flush in wall, no level face behind (two stacked brushes, user 12-15 "surf it entirely", de_nuke clip y -1537 z -224). Game builds
		// mesh wings (gameinfo BuildMeshWings): floor answer there = wall, unless box's own axis wins a rounding tie. Tie hangs only on feet
		// height + fall in 1/64 u, mostly line + 1/64 with fall 1/64. So: tick cut in 3..5 presses, each falls 1/64 -> stands. Each leaves box
		// 1/32 u/s out; past 7/256 a 1/64 coast brings it back, so no end. LAB.md "Flat lines"
		namespace Flat
		{
			constexpr double MS = 3.0;
			constexpr float FREE = 7.f / 256.f + 2e-5f, EDGE = 0.0308f, SPARE = 3e-4f, CARRY = 0.49f, GOOD = -0.1f;
			constexpr int ABOVE = 1, DEEP = 7, FALLS = 14, PIECES = 12, FILLS = 3000, NODES = 300, LOOK = 2, TRIES = 24, ENDS = 512, KICK = 2, PLACES = 4096;

			struct State
			{
				int Off = 0;                       // feet under start, 1/64 u
				float Vz = 0.f, Rest = 0.f;        // Rest = rise carried over, 1/64 u
				float In = 0.f, Along = 0.f, Gap = 0.f;
			};

			struct Piece
			{
				int N = 0;
				bool Press = false;
				float Lean = 0.f;                  // degrees off straight in, + = forward, 180 = off the wall
			};

			struct End
			{
				float Cost = 0.f;
				State S;
				Piece Way[PIECES];
				int Count = 0;
			};


			// how deep a tick end sits in states that ride for ever: last press length (from vz) + carry, borders from lab kernel.cpp
			float Depth(const State& s)
			{
				const float n = (1.f / 32.f - s.Vz) / 0.09765625f, carry = -s.Rest;
				const float low = -0.05f - 0.0386f * (n - 10.f), high = 0.39f - 0.0265f * (n - 10.f), top = 0.47f - 0.0135f * (n - 27.f);
				return (std::max)(low - carry, (std::min)(carry - high, top - carry));
			}

			struct Search
			{
				Thin::Table T;
				float Full = 0.f, Wish = 30.f;
				bool Soft = false;
				int Softs = 1, Tries = TRIES, Takes = 0;    // Softs: soft presses never (0), second (1), only (2)
				int Nodes = 0, Fills = 0, Top = 0, Count = 0, Best = 0;
				double Until = 0.0;
				Piece Way[PIECES], Head[PIECES];
				std::vector<End> Ends;
				int8_t Stand[ABOVE + DEEP + 1][FALLS + 1], Far[ABOVE + DEEP + 1];
				std::vector<uint64_t> Dead, Seen;  // states with no way on / filled already, last one per place; heap: searches nest

				Search(const World& w, const Body& b, const Keep::Frame& f, double until, int top = 0) : T(w, b, f, until), Top(top), Until(until)
				{
					Full = f.Accel;
					Wish = (std::min)(30.f, (b.P.Ducked ? DUCK_WISH : 1.f) * w.Rules.MaxSpeed);
					std::memset(Stand, -1, sizeof(Stand));
					std::memset(Far, -1, sizeof(Far));
					Dead.assign(PLACES, 0);
					Seen.assign(PLACES, 0);
					Ends.reserve(ENDS);
					Best = Lowest();
				}
				// floor for a press past the plane, fall d/64 from off/64 under start
				bool Floor(int off, int d) { return T.Sweep(T.Gap + 0.012f, 0.25f, -d / 64.f, -off) == 2; }
				bool Stands(int off, int d)
				{
					const int row = off - Top + ABOVE;
					if (row < 0 || row > ABOVE + DEEP || d < 1 || d > FALLS)
						return false;
					int8_t& got = Stand[row][d];
					if (got < 0)
						got = Floor(off, d) ? 1 : 0;
					return got > 0;
				}
				int Deepest(int off)
				{
					const int row = off - Top + ABOVE;
					if (row < 0 || row > ABOVE + DEEP)
						return 0;
					if (Far[row] < 0)
						for (Far[row] = FALLS; Far[row] > 0 && !Stands(off, Far[row]); --Far[row]) {}
					return Far[row];
				}
				int Longest(const State& s, int left, bool press)
				{
					const float fall = (std::max)(Best - s.Off, press ? Deepest(s.Off) : 0) + CARRY + s.Rest, g = T.G / 128.f;
					return (std::min)(left, static_cast<int>(64.f * (s.Vz + std::sqrt((std::max)(0.f, s.Vz * s.Vz + 4.f * g * fall))) / (2.f * g)) + 1);
				}
				// lowest height with a short fall that stands, -1000 = none
				int Lowest()
				{
					for (int off = Top + DEEP; off >= Top - ABOVE; --off)
						for (int d = 1; d <= 2; ++d)
							if (Stands(off, d))
								return off;
					return -1000;
				}
				// n/64 tick: press in (1), off (-1), none (0), soft (2 = leaned forward till air speed cap eats accel's late half, box can coast after)
				bool Step(State& s, int n, int press, bool& held, float* lean = nullptr)
				{
					const float part = n / 64.f, half = 0.5f * T.G * part / 64.f, down = (half - s.Vz) * part - s.Rest;
					const int d = Near(down);
					held = false;
					float in = s.In, late = 0.f;
					if (press == 2)
					{
						const float add = 0.49f * Full * part, at = (Wish - add) / hypotf(s.Along, s.In);
						if (!(at < 0.9f))
							return false;
						const float turn = std::asin(at) - std::atan2(s.In, s.Along);
						if (lean)
							*lean = turn * 57.29578f;
						in += add * std::cos(turn);
						s.Along += add * std::sin(turn);
					}
					else if (const float add = Wish - press * s.In; press && add > 0.f)
					{
						const float first = 0.5f * Full * part;
						in += press * (std::min)(first, add);
						late = first > add ? 0.f : press * (std::min)(first, add - first);
					}
					const float move = in * part / 64.f;
					if (move > s.Gap + SPARE)
					{
						if (d < 1 || std::fabs(d - down) > CARRY || !Stands(s.Off, d))
							return false;
						held = true;
						s.Vz = 1.f / 32.f - half;
						s.Rest = d - down + n / 1024.f;
						s.In = late - 1.f / 32.f;
						s.Gap += Grid(part / 2048.f);
						// carry rounds feet up off the line
						return s.Gap < EDGE && s.Rest + n / 1024.f < CARRY;
					}
					if (s.Off + d > Best || std::fabs(d - down) > CARRY)
						return false;
					// in the skin a step in = wall, unless fall is steep enough
					const float steep = d / 64.f * s.Gap / (T.Tall + 9.f);
					s.Gap -= Grid(move);
					if (s.Gap > EDGE || (move > (std::max)(0.4f * T.Step, steep) && s.Gap < FREE))
						return false;
					s.Off += d;
					s.Vz -= 2.f * half;
					s.Rest = d - down;
					s.In = in + late;
					return true;
				}
				// small speed into wall stops every coast in the skin: press off it first
				static bool Kick(const State& s) { return s.In > 0.f && s.In < 1.f; }
				// origin is float: far out on the map creep = nothing or a whole step
				float Grid(float way) const { return Near(way / T.Step) * T.Step; }
				static uint64_t Key(const State& s, int left, int ticks, bool coasted)
				{
					const auto q = [](float v, float step) { return static_cast<uint64_t>(Near(v / step) & 0x3ff); };
					return static_cast<uint64_t>(left) | static_cast<uint64_t>(ticks) << 7 | static_cast<uint64_t>((s.Off + 8) & 0x1f) << 10 | q(s.Vz, 0.02f) << 15 | q(s.Rest, 0.005f) << 25 |
						q(s.In, 0.05f) << 35 | q(s.Gap, 5e-5f) << 45 | static_cast<uint64_t>(coasted) << 55;
				}
				bool Go(const State& s, int left, int ticks, int depth, bool coasted)
				{
					if (left == 0)
						return s.Vz > -9.f && (ticks == 0 || Go(s, 64, ticks - 1, 0, false));
					if (depth >= PIECES || ++Nodes > NODES)
						return false;
					const uint64_t key = Key(s, left, ticks + 1, coasted);
					uint64_t& dead = Dead[(key * 0x9e3779b97f4a7c15ull) >> 52];
					if (dead == key)
						return false;
					// long pieces first; near the edge the way in first
					const bool edge = s.Gap > 0.0288f;
					for (int back = edge ? 1 : 0; back >= 0; --back)
						for (const int press : { 1, 0, -1 })
						{
							if ((coasted && !press) || (press < 0 && !Kick(s)))
								continue;
							// short of the plane a press moves only past 7/256
							const int first = press > 0 && s.Gap <= FREE ? Shortest(s) : 1;
							for (int n = press < 0 ? (std::min)(left, KICK) : Longest(s, left, press > 0); n >= first; --n)
							{
								State e = s;
								bool held = false;
								if (!Step(e, n, press, held) || (edge && e.Gap < s.Gap - 4e-4f) != (back != 0))
									continue;
								if (Go(e, left - n, ticks, depth + 1, press == 0))
									return true;
							}
						}
					// out of nodes: not known to be dead
					if (Nodes <= NODES)
						dead = key;
					return false;
				}
				// true = deep end with `look` more ticks is in Way, others go to Ends
				bool Fill(const State& s, int left, int depth, bool coasted, int look)
				{
					if (left == 0)
					{
						if (!(s.Vz > -9.f))
							return false;
						End e;
						e.Cost = -(std::min)(Depth(s), 0.18f) + (s.Gap > 0.0285f ? (s.Gap - 0.0285f) * 150.f : 0.f) + 0.004f * depth;
						e.S = s;
						std::copy(Way, Way + depth, e.Way);
						e.Count = depth;
						// Depth is known for a straight press on the line only
						if (s.Off != Best || !Way[depth - 1].Press || Way[depth - 1].Lean != 0.f)
							e.Cost += 0.1f;
						if (e.Cost < GOOD && Take(e, look))
							return true;
						if (Ends.size() < ENDS)
							Ends.push_back(e);
						return false;
					}
					if (depth >= PIECES || ++Fills > FILLS)
						return false;
					const uint64_t key = Key(s, left, 0, coasted);
					uint64_t& seen = Seen[(key * 0x9e3779b97f4a7c15ull) >> 52];
					if (seen == key)
						return false;
					seen = key;
					for (const int press : { 1, 2, 0, -1 })
					{
						if ((press == 2 && !Soft) || (press == 0 && coasted) || (press < 0 && !Kick(s)))
							continue;
						const int last = press < 0 ? (std::min)(left, KICK) : Longest(s, left, press > 0);
						for (int n = press > 0 ? Shortest(s) : 1; n <= last; ++n)
						{
							State e = s;
							bool held = false;
							float lean = press < 0 ? 180.f : 0.f;
							if (!Step(e, n, press, held, &lean) || (press > 0 && !held))
								continue;
							Way[depth] = { n, press != 0, lean };
							if (Fill(e, left - n, depth + 1, press == 0, look))
								return true;
						}
					}
					return false;
				}
				// shortest straight press past the plane
				int Shortest(const State& s) const
				{
					const float a = Full / 128.f;
					return (std::max)(1, static_cast<int>((std::sqrt((std::max)(0.f, s.In * s.In + 4.f * a * 4096.f * s.Gap)) - s.In) / (2.f * a)));
				}
				bool Take(const End& e, int look)
				{
					if (++Takes > Tries)
						return false;
					Nodes = 0;
					if (look > 0 && !Go(e.S, 64, look - 1, 0, false))
						return false;
					std::copy(e.Way, e.Way + e.Count, Way);
					Count = e.Count;
					Looked = look;
					return true;
				}
				// rest of this tick (depth pieces already in Way): deepest end with `look` more ticks
				bool Find(const State& s, int left, int depth, int look, int least = 0)
				{
					for (const bool soft : { false, true })
					{
						if (soft ? Softs < 1 : Softs > 1)
							continue;
						Soft = soft;
						Takes = 0;
						Ends.clear();
						Fills = 0;
						std::fill(Seen.begin(), Seen.end(), 0);
						std::copy(Way, Way + depth, Head);
						if (Best != -1000 && Fill(s, left, depth, depth > 0 && !Way[depth - 1].Press, look))
							return true;
						std::sort(Ends.begin(), Ends.end(), [](const End& a, const End& b) { return a.Cost < b.Cost; });
						if (Pick(look, soft ? least : (std::max)(1, least)))
							return true;
						std::copy(Head, Head + depth, Way);
					}
					return false;
				}
				bool Pick(int look, int least = 0)
				{
					for (; look >= least; --look)
						for (int i = 0; i < static_cast<int>(Ends.size()) && i < TRIES && AirModel::Clock() < Until; ++i)
						{
							if (!Take(Ends[i], look))
								continue;
							Ends.erase(Ends.begin() + i);
							return true;
						}
					return false;
				}
				int Looked = 0;
				Plan Make(float viewYaw) const
				{
					Plan p;
					p.Duck = T.F.Duck;
					p.Type = 2;
					p.Count = Count;
					int at = 0;
					for (int i = 0; i < Count; ++i)
					{
						at += Way[i].N;
						p.Cut[i] = static_cast<uint8_t>(at);
						p.Yaw[i] = StepYaw::Reachable(viewYaw, Norm180(T.F.Into + T.F.Sign * Way[i].Lean));
						p.Fwd[i] = Way[i].Press ? 1 : 0;
					}
					p.N = p.Cut[0];
					p.Yaw0 = p.Yaw[0];
					p.Yaw1 = p.Yaw[Count > 1 ? 1 : 0];
					p.Fwd0 = p.Fwd[0] != 0;
					p.Fwd1 = p.Fwd[Count > 1 ? 1 : 0] != 0;
					return p;
				}
			};

			State StateOf(const Keep::Frame& f, const Body& b)
			{
				State s;
				s.Vz = b.P.Velocity.z;
				s.Rest = b.P.Remainder * 64.f;
				s.In = f.In(b);
				s.Along = f.Along(b);
				s.Gap = f.Gap(b);
				return s;
			}

			// next tick from a held body, checked with real casts
			bool Onward(const World& w, const Body& body, const Keep::Frame& f, float viewYaw, double until, Plan& out, TickRec& end, int& looked, int& casts)
			{
				const State s = StateOf(f, body);
				if (f.Duck != body.P.Ducked || !(s.Gap > Thin::GAP_MIN) || s.Gap >= EDGE || !(s.Vz > -9.5f) || s.Vz > RISE_VZ)
					return false;
				Search g(w, body, f, until);
				bool found = g.Find(s, 64, 0, LOOK), fine = false;
				for (int i = 0; i < 6 && found && !fine; ++i)
				{
					out = g.Make(viewYaw);
					looked = g.Looked;
					Body at;
					end = SimPlan(w, body, out, &at);
					fine = end.Ok && !end.Ended && end.Vz > -9.5f && f.Gap(at) < EDGE + 5e-4f && at.P.Origin.z > body.P.Origin.z - (g.Best + 0.5f) / 64.f;
					found = fine || g.Pick(looked);
				}
				casts += g.T.Casts;
				return fine;
			}
		}

		const char* const THIN_CATCH_WHY = "thin line catch";
		float thinCatchLine = FLT_MAX; // the line of the last one
		bool thinCatchFlat = false;    // it was FlatCatch's
		bool thinCatchAhead = false;   // the tick after it holds too
		double thinCatchUntil = 0.0;   // set = asked ahead of its tick (GapAhead): ends then, no log

		// crossing tick of a fall: fast fall that stands at line + 1/64, or a sweep that meets the line, then pieces that ride on
		bool FlatCatch(const World& w, const Body& body, const Keep::Frame& f, float viewYaw, Result& r)
		{
			using namespace Flat;
			const State s0 = StateOf(f, body);
			const float fall = -s0.Vz;
			if (f.Duck != body.P.Ducked || !(s0.Gap > Thin::GAP_MIN) || s0.Gap >= EDGE || !(fall > 9.5f))
				return false;
			const Stopwatch clock;
			const double until = thinCatchUntil > 0.0 ? thinCatchUntil : AirModel::Clock() + 1.5 * MS;
			Thin::Table t(w, body, f, until);
			// line = level edge in wall plane this tick falls past, from map triangles (a sweep finds it only by rounding luck)
			const float reach = (fall + 0.5f * t.G / 64.f) / 64.f, plane = -f.D - 16.f * (std::fabs(f.Nx) + std::fabs(f.Ny));
			const Vector3D& o = body.P.Origin;
			std::vector<std::array<Vector3D, 3>> tris;
			bool nonMesh = false;
			if (!QueryTris(w, Vector3D(o.x - 17.f, o.y - 17.f, o.z - reach - 0.1f), Vector3D(o.x + 17.f, o.y + 17.f, o.z + 0.1f), tris, nonMesh))
				return false;
			int line = -1000;
			for (const auto& tri : tris)
				for (int i = 0; i < 3; ++i)
				{
					const Vector3D &p = tri[i], &q = tri[(i + 1) % 3];
					if (std::fabs(p.z - q.z) > 1e-3f || std::fabs(f.Nx * p.x + f.Ny * p.y - plane) > 0.01f || std::fabs(f.Nx * q.x + f.Ny * q.y - plane) > 0.01f)
						continue;
					const int at = static_cast<int>(std::lround((o.z - p.z) * 64.f));
					if (at >= 0 && at <= static_cast<int>(reach * 64.f) + 2 && (line == -1000 || at < line))
						line = at;
				}
			if (line == -1000)
				return false;
			Search g(w, body, f, until, line - 2);
			if (g.Best == -1000)
				return false;
			int sims = 0, casts = 0;
			const char* how = "";
			const auto take = [&](const Plan& p, const char* name)
				{
					++sims;
					Body at;
					const TickRec q = SimPlan(w, body, p, &at);
					if (!q.Ok || q.Ended || !(q.Vz > -9.5f) || q.Vz > RISE_VZ || f.Gap(at) >= EDGE || !(f.Along(at) > 0.6f * f.Along(body)))
						return false;
					Plan next;
					TickRec end;
					int looked = 0;
					if (!Onward(w, at, f, viewYaw, until, next, end, looked, casts) || looked < 1)
						return false;
					r.P = p;
					r.Duck = p.Duck;
					r.Pred = q;
					r.Why = THIN_CATCH_WHY;
					how = name;
					return true;
				};
			bool done = false;
			int tried = 0, asks = 0;
			struct Pair { float Cost; int Used, N; };
			std::vector<Pair> pairs;
			AirModel::Rules rules = w.Rules;
			if (body.P.Ducked)
				rules.MaxSpeed = DUCK_WISH * rules.MaxSpeed;
			const auto run = [&](Body& at, const Piece& p)
				{
					const float yaw = StepYaw::Reachable(viewYaw, Norm180(f.Into + f.Sign * p.Lean)) * 0.017453292f;
					AirModel::Tick(rules, at.P, p.Press ? std::cos(yaw) : 1.f, p.Press ? std::sin(yaw) : 0.f, p.Press ? 1.f : 0.f, p.N * TICK / 64.f);
				};
			const auto go = [&](const State& e, int used, int depth, const char* name)
				{
					++tried;
					return g.Find(e, 64 - used, depth, 3, 2) && take(g.Make(viewYaw), name);
				};
			// cheap round first, soft presses only when it found nothing
			for (int round = 0; round < 2 && !done; ++round)
			{
				g.Softs = 2 * round;
				g.Tries = 8;
				// fast fall from line + 1/64
				for (int n1 = 0; n1 <= 56 && !done && AirModel::Clock() < until; ++n1)
				{
					State s = s0;
					bool held = false;
					if (n1 > 0 && !g.Step(s, n1, 0, held))
						continue;
					if (s.Off > g.Best)
						break;
					if (!g.Stands(s.Off, 1))
						continue;
					for (int n = g.Shortest(s); n <= 64 - n1 && !done && AirModel::Clock() < until; ++n)
					{
						const float part = n / 64.f, half = 0.5f * t.G * part / 64.f, down = (half - s.Vz) * part - s.Rest, first = 0.5f * g.Full * part, push = (std::min)(first, g.Wish - s.In);
						const int d = Near(down);
						if (std::fabs(d - down) > CARRY || !((s.In + push) * part / 64.f > s.Gap + SPARE) || !g.Floor(s.Off, d))
							continue;
						State e = s;
						e.Vz = 1.f / 32.f - half;
						e.Rest = d - down + n / 1024.f;
						e.In = (std::max)(0.f, (std::min)(first, g.Wish - s.In - push)) - 1.f / 32.f;
						e.Gap += part / 2048.f;
						g.Way[0] = { n1, false, 0.f };
						const int depth = n1 > 0 ? 1 : 0;
						g.Way[depth] = { n, true, 0.f };
						done = go(e, n1 + n, depth + 1, "stands");
					}
				}
				// sweep that meets the line: start + length of its piece say alone if a ride goes on, so pairs that do by arithmetic first (short
				// ones first), then kicks off the wall before it till cast says floor. Floor needs whole float steps of move inside
				// fall * gap / (hull + 9) .. fall * gap / hull
				pairs.clear();
				const float g2 = t.G / 128.f, need = line - 2.f + s0.Rest, meet = 64.f * (s0.Vz + std::sqrt(s0.Vz * s0.Vz + 4.f * g2 * need)) / (2.f * g2);
				for (int used = 0; used < static_cast<int>(meet); ++used)
					for (int n = static_cast<int>((meet - used) / 0.9f) + 1; n <= 64 - used; ++n)
					{
						const int left = 64 - used - n;
						// 16..44 left rides on rarely (lab)
						pairs.push_back({ n + (left > 16 && left < 44 ? 12.f : 0.f), used, n });
					}
				std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return a.Cost < b.Cost; });
				for (const Pair& p : pairs)
				{
					if (done || AirModel::Clock() > until)
						break;
					State s = s0;
					bool held = false;
					if (p.Used > 0 && !g.Step(s, p.Used, 0, held))
						continue;
					const float part = p.N / 64.f, half = 0.5f * t.G * part / 64.f, down = (half - s.Vz) * part - s.Rest;
					const int d = Near(down);
					const float fraction = static_cast<float>(line - 2 - s.Off) / d;
					if (s.Off >= line - 2 || std::fabs(d - down) > CARRY || fraction > 0.9f)
						continue;
					State e = s;
					e.Off = line - 2;
					e.Vz = 1.f / 32.f - half;
					e.Rest = d - down + p.N / 1024.f;
					e.In = -1.f / 32.f;
					bool asked = false, rides = false;
					// -1 = press in: sweep works only inside 7/256
					for (int kick = s0.Gap < HOLD_GAP - 1e-4f ? 0 : -1; kick <= 6 && !done && !(asked && !rides); ++kick)
						for (int drift = 0; drift <= (kick ? 40 : 0) && !done && AirModel::Clock() < until; drift += 4)
						{
							const int length = std::abs(kick), before = p.Used - length - drift;
							if (before < 0)
								break;
							State k = s0;
							int depth = 0;
							if (before > 0)
							{
								if (!g.Step(k, before, 0, held))
									continue;
								g.Way[depth++] = { before, false, 0.f };
							}
							if (kick != 0)
							{
								if (!g.Step(k, length, kick > 0 ? -1 : 1, held) || held)
									continue;
								g.Way[depth++] = { length, true, kick > 0 ? 180.f : 0.f };
							}
							if (drift > 0)
							{
								if (!g.Step(k, drift, 0, held))
									continue;
								g.Way[depth++] = { drift, false, 0.f };
							}
							if (k.Gap >= HOLD_GAP || k.Off != s.Off)
								continue;
							const float most = d / 64.f * k.Gap / t.Tall, least = d / 64.f * k.Gap / (t.Tall + 8.5f);
							const int steps = static_cast<int>(most / t.Step);
							// rest of piece must touch wall, else push off floor sets box 2/64 too high
							if (steps < 1 || steps * t.Step < least || steps * (1.f - fraction) < 0.5f)
								continue;
							if (!asked)
							{
								asked = true;
								Piece keep[PIECES];
								std::copy(g.Way, g.Way + depth, keep);
								e.Gap = k.Gap;
								g.Way[depth] = { p.N, true, 0.f };
								rides = g.Find(e, 64 - p.Used - p.N, depth + 1, 2, 2);
								std::copy(keep, keep + depth, g.Way);
								++asks;
								if (!rides)
									break;
							}
							t.O.x = o.x + f.Nx * (k.Gap - s0.Gap);
							t.O.y = o.y + f.Ny * (k.Gap - s0.Gap);
							if (t.Sweep(steps * t.Step, part, -d / 64.f, -k.Off) != 2)
								continue;
							Body at = body;
							for (int i = 0; i < depth; ++i)
								run(at, g.Way[i]);
							float in = f.In(at), along = f.Along(at);
							g.Way[depth] = { p.N, true, f.Lean(steps * t.Step * 64.f / part, 1.f, part, in, along) };
							run(at, g.Way[depth]);
							if (at.P.OnGround || !(at.P.Velocity.z > -9.5f) || at.P.Velocity.z > RISE_VZ)
								continue;
							State real = StateOf(f, at);
							real.Off = static_cast<int>(std::lround((body.P.Origin.z - at.P.Origin.z) * 64.f));
							done = go(real, p.Used + p.N, depth + 1, "met");
						}
				}
			}
			static ULONGLONG log = 0;
			if (!(thinCatchUntil > 0.0) && TrickCore::Every(log, 250))
				MESSAGE_INFO("[leg surf] flat line %s%s: %d pieces, feet %.4f -> line %.4f, stands at + %d/64, vz %.2f -> %.2f, gap %.5f, %.1f u/s, %d asked %d tried %d sims %d casts %.2f ms", done ? "caught, rides on, " : "in this tick, no way to ride it",
					how, done ? r.P.Count : 0, body.P.Origin.z, body.P.Origin.z - line / 64.f, line - g.Best, body.P.Velocity.z, done ? r.Pred.Vz : 0.f, s0.Gap, hypotf(body.P.Velocity.x, body.P.Velocity.y), asks, tried, sims,
					casts + t.Casts + g.T.Casts, clock.Ms());
			return done;
		}

		// the commit tick of a fall inside the skin that crosses such a line: pressed so the sweep meets the floor (into the wall = the fall *
		// gap / (hull height - x)). Asked from the cast first, about 10 a tick. The engine's own families find every other one (lab 12-15)
		bool ThinCatch(const World& w, const Body& body, float viewYaw, bool inDuck, Result& r)
		{
			const float fall = -body.P.Velocity.z;
			thinCatchFlat = thinCatchAhead = false;
			if (r.Type == Kind::Surf && !r.Head && r.LineValid && r.Pred.Vz > -9.5f && fall > 9.5f && (body.P.Ducked || inDuck) == body.P.Ducked && r.Duck == body.P.Ducked)
			{
				// engine's own catch stays when anything holds the tick after
				const Keep::Frame f(w, body, body.P.Ducked, r.Nx, r.Ny, r.Gap - (r.Nx * body.P.Origin.x + r.Ny * body.P.Origin.y), FLT_MAX);
				Body at;
				int sims = 0;
				Plan own = r.P;
				own.Duck = r.Duck;
				const TickRec q = SimPlan(w, body, own, &at);
				if (!q.Ok || q.Ended || Keep::Chain(w, f, at, 1, sims, AirModel::Clock() + 1.0) > 0)
					return false;
				Thin::Table next(w, at, f, AirModel::Clock() + 1.0);
				Thin::At s;
				if (f.Gap(at) < HOLD_GAP && next.FindLine())
				{
					s.H = next.H;
					s.Vz = at.P.Velocity.z;
					s.Rest = at.P.Remainder * 64.f;
					if (next.Ways(s, 0, 0, [](int, float, float, const Thin::At&) { return true; }))
						return false;
				}
				thinCatchLine = FLT_MAX;
				return thinCatchFlat = FlatCatch(w, body, f, viewYaw, r);
			}
			if (r.Type != Kind::Surf || r.Head || !r.LineValid || r.Pred.Vz > -9.5f || !(fall > 9.5f) || (body.P.Ducked || inDuck) != body.P.Ducked)
				return false;
			const Keep::Frame f(w, body, body.P.Ducked, r.Nx, r.Ny, r.Gap - (r.Nx * body.P.Origin.x + r.Ny * body.P.Origin.y), FLT_MAX);
			const float gap = f.Gap(body);
			if (!(gap > Thin::GAP_MIN) || gap >= Flat::EDGE)
				return false;
			const Stopwatch clock;
			Thin::Table t(w, body, f, thinCatchUntil > 0.0 ? thinCatchUntil : AirModel::Clock() + Thin::MS);
			const float speed = fall + 0.5f * w.Rules.Gravity / 64.f;
			Result best;
			bool ahead = false;
			float line = FLT_MAX;
			int sims = 0;
			for (const float x : { -6.f, 8.f, -14.f, 14.f, -1.5f, 4.f, -24.f, 20.f, 28.f, -36.f, 36.f, 44.f })
			{
				const float want = speed * gap / (t.Tall - x);
				if (t.Sweep(want / 64.f, 1.f, -speed / 64.f) != 2)
					continue;
				for (const int n : { 64, 56, 48, 40, 32, 24, 16 })
				{
					float in = f.In(body), along = f.Along(body);
					Plan p;
					p.Duck = f.Duck;
					p.Yaw0 = p.Yaw1 = StepYaw::Reachable(viewYaw, Norm180(f.Into + f.Sign * f.Lean(want, 1.f, n / 64.f, in, along)));
					p.Fwd0 = true;
					p.Type = n < 64 ? 2 : 1;
					p.N = n < 64 ? n : 0;
					++sims;
					Body at;
					const TickRec q = SimPlan(w, body, p, &at);
					if (!q.Ok || q.Ended || !(q.Vz > -9.5f) || q.Vz > RISE_VZ || f.Gap(at) >= HOLD_GAP || !(f.Along(at) > 0.6f * f.Along(body)))
						continue;
					Thin::Table next(w, at, f, t.Until);
					Thin::At s;
					const bool found = next.FindLine();
					s.H = next.H;
					s.Vz = at.P.Velocity.z;
					s.Rest = at.P.Remainder * 64.f;
					const bool on = found && next.Ways(s, 0, 2, [](int, float, float, const Thin::At&) { return true; });
					if (best.Type == Kind::None || on)
					{
						best = r;
						best.P = p;
						best.Duck = p.Duck;
						best.Pred = q;
						best.Why = THIN_CATCH_WHY;
						ahead = on;
						line = next.H ? at.P.Origin.z - next.H / 64.f : FLT_MAX;
					}
					if (on || AirModel::Clock() > t.Until)
						break;
				}
				if (ahead || AirModel::Clock() > t.Until)
					break;
			}
			if (!ahead && FlatCatch(w, body, f, viewYaw, r))
			{
				thinCatchLine = line;
				return thinCatchFlat = true;
			}
			if (best.Type == Kind::None)
				return false;
			static ULONGLONG log = 0;
			if (!(thinCatchUntil > 0.0) && TrickCore::Every(log, 250))
				MESSAGE_INFO("[leg surf] thin line caught: cut %d/64, z %.4f -> %.4f, vz %.2f -> %.2f, gap %.5f, %.1f u/s, %s, %d sims %.2f ms", best.P.N, body.P.Origin.z, best.Pred.Origin.z, body.P.Velocity.z,
					best.Pred.Vz, gap, hypotf(body.P.Velocity.x, body.P.Velocity.y), ahead ? "rides on" : "no next tick found", sims, clock.Ms());
			r = best;
			thinCatchLine = line;
			thinCatchAhead = ahead;
			return true;
		}

		// Whether a fall rides on from such a line hangs on the gap it crosses with and the speed left into the wall: Deepen's last 0.125 u/s
		// killed every way on (log 12-19, the lab drops it the same). The crossing tick can hardly change either, so the ticks before try
		// side speeds and keep the first whose crossing the model rides on from. The own plan stays when it does already
		bool GapAhead(const World& w, const Body& body, float viewYaw, bool inDuck, double spent, Result& r)
		{
			constexpr int TICKS = 3;
			constexpr double MS = 2.5, CMD_MS = 7.5; // spent = what this cmd took so far
			if (!(spent < CMD_MS - 0.5) || r.Type != Kind::Surf || r.Head || !r.LineValid || r.Pred.Vz > -9.5f || !(body.P.Velocity.z < -9.5f) || (body.P.Ducked || inDuck) != body.P.Ducked || r.Duck != body.P.Ducked)
				return false;
			const Keep::Frame f(w, body, body.P.Ducked, r.Nx, r.Ny, r.Gap - (r.Nx * body.P.Origin.x + r.Ny * body.P.Origin.y), FLT_MAX);
			const float gap = f.Gap(body);
			if (!(gap > Thin::GAP_MIN) || gap >= Flat::EDGE)
				return false;
			const Stopwatch clock;
			Plan coast;
			coast.Type = 3;
			coast.Duck = f.Duck;
			// feet after each tick of the fall: nothing in the way, the first tick that passes a level edge in the wall plane
			Body at = body;
			float feet[TICKS + 2] = { body.P.Origin.z };
			int ticks = 0;
			for (; ticks <= TICKS; ++ticks)
			{
				const Body from = at;
				const TickRec q = SimPlan(w, from, coast, &at);
				if (!q.Ok || q.Ended || q.Vz > from.P.Velocity.z - 9.f)
					break;
				feet[ticks + 1] = q.Origin.z;
			}
			const Vector3D& o = body.P.Origin;
			const float plane = -f.D - 16.f * (std::fabs(f.Nx) + std::fabs(f.Ny)), low = feet[ticks] - 10.f;
			std::vector<std::array<Vector3D, 3>> tris;
			bool nonMesh = false;
			if (ticks < 1 || !QueryTris(w, Vector3D(o.x - 17.f, o.y - 17.f, low), Vector3D(o.x + 17.f, o.y + 17.f, o.z + 0.1f), tris, nonMesh))
				return false;
			float line = -FLT_MAX;
			for (const auto& tri : tris)
				for (int i = 0; i < 3; ++i)
				{
					const Vector3D &p = tri[i], &q = tri[(i + 1) % 3];
					if (std::fabs(p.z - q.z) < 1e-3f && std::fabs(f.Nx * p.x + f.Ny * p.y - plane) < 0.01f && std::fabs(f.Nx * q.x + f.Ny * q.y - plane) < 0.01f && p.z <= feet[1] - 1.f / 64.f)
						line = (std::max)(line, p.z);
				}
			int before = 1;   // ticks of fall before the crossing one, this one too
			while (before < ticks && feet[before + 1] > line + 1.5f / 64.f)
				++before;
			if (line == -FLT_MAX || before > TICKS)
				return false;
			const float keepLine = thinCatchLine;
			const bool keepFlat = thinCatchFlat, keepAhead = thinCatchAhead;
			const double until = AirModel::Clock() + (std::min)(MS, CMD_MS - spent);
			thinCatchUntil = until;
			int tried = 0;
			float met = 0.f;
			TickRec first;
			const auto rides = [&](const Plan& p)
				{
					Body b = body;
					for (int k = 0; k < before; ++k)
					{
						const Body from = b;
						const TickRec q = SimPlan(w, from, k ? coast : p, &b);
						if (!q.Ok || q.Ended || q.Vz > from.P.Velocity.z - 9.f || !(f.Gap(b) > Thin::GAP_MIN) || f.Gap(b) >= Flat::EDGE)
							return false;
						if (!k)
							first = q;
					}
					++tried;
					b.ViewYaw = viewYaw;
					met = f.Gap(b);
					Result next = r;
					next.Gap = met;
					next.P = coast;
					next.Pred = SimPlan(w, b, coast);
					return RidesOn(w, b, next, 2, until);
				};
			Plan own = r.P;
			own.Duck = f.Duck;
			bool done = rides(own);
			const bool ownRides = done;
			for (const float into : { 0.f, 0.06f, -0.06f, 0.12f, -0.12f, 0.2f, -0.2f, 0.3f, -0.3f, 0.45f, -0.45f, 0.03f, -0.03f, 0.09f, -0.09f, 0.16f, -0.16f, -0.6f, -0.8f })
			{
				if (done || AirModel::Clock() > until)
					break;
				Plan p = coast;
				if (into != 0.f)
				{
					float in = f.In(body), along = f.Along(body);
					p.Type = 1;
					p.Fwd0 = true;
					p.Yaw0 = p.Yaw1 = StepYaw::Reachable(viewYaw, Norm180(f.Into + f.Sign * f.Lean(into, 1.f, 1.f, in, along)));
				}
				if (!(done = rides(p)))
					continue;
				r.P = p;
				r.Pred = first;
				r.Why = "gap for the line ahead";
			}
			thinCatchUntil = 0.0;
			thinCatchLine = keepLine;
			thinCatchFlat = keepFlat;
			thinCatchAhead = keepAhead;
			static ULONGLONG log = 0;
			if (TrickCore::Every(log, 250))
				MESSAGE_INFO("[leg surf] line %.4f in %d ticks: %s, gap %.5f -> %.5f, %d gaps tried, %.2f ms", line, before, ownRides ? "own gap rides on" : done ? "another gap rides on, taken" : "no gap found that rides on",
					gap, met, tried, clock.Ms());
			return done && !ownRides;
		}

		// such a line within 24 u under a box falling along the wall: the glue's glide stays on the wall for it
		bool ThinAhead(const World& w, const Body& body, const Result& r)
		{
			if (!r.LineValid || !(body.P.Velocity.z < 0.f))
				return false;
			// asked at the skin's inside, wherever the box is on its way in
			const float gap = 0.02f, off = r.Gap - gap;
			Body close = body;
			close.P.Origin.x -= r.Nx * off;
			close.P.Origin.y -= r.Ny * off;
			const Keep::Frame f(w, close, body.P.Ducked, r.Nx, r.Ny, gap - (r.Nx * close.P.Origin.x + r.Ny * close.P.Origin.y), FLT_MAX);
			Thin::Table t(w, close, f, 0.0);
			for (const float x : { -6.f, 8.f, -14.f, 20.f, 36.f })
				if (t.Sweep(24.f * gap / (t.Tall - x), 1.f, -24.f) == 2)
					return true;
			return false;
		}

		const char* const THIN_GLUE_WHY = "thin line glue";
		float thinGlueLine = FLT_MAX;

		// the surf glue bind on such a line (user 12-15 "make this also affect surf glue"): whole ticks back along the wall at the same tiny
		// speed into it until the box stands; from rest 1/64 of a tick, leaned almost along the wall, and the game's stop-dead hangs it there
		bool ThinGlue(CUserCmd* pCommand, CBaseUserCmdPB* pBase, const World& w, const Body& body, bool inDuck, Result& r)
		{
			if (surfHold.Command + 1 != pCommand->CommandNumber || surfHold.Head || (body.P.Ducked || inDuck) != body.P.Ducked || body.P.Velocity.z > 0.f)
				return false;
			const float viewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : body.ViewYaw;
			const Keep::Frame f(w, body, body.P.Ducked);
			const float gap = f.Gap(body), speed = f.Along(body), in0 = f.In(body);
			if (!(gap > Thin::GAP_MIN) || gap >= HOLD_GAP)
				return false;
			const Stopwatch clock;
			const double until = AirModel::Clock() + Thin::MS;
			Thin::Table t(w, body, f, until);
			if (!t.FindLine(surfHold.Thin ? surfHold.ThinLine : FLT_MAX))
				return false;
			const float line = body.P.Origin.z - t.H / 64.f;
			struct Stop { Plan P; float End = FLT_MAX; };
			Stop best[4];
			int count = 0, sims = 0;
			bool loose = false;
			const auto look = [&](Plan p) -> bool
				{
					p.Duck = f.Duck;
					++sims;
					Body at;
					const TickRec q = SimPlan(w, body, p, &at);
					if (!q.Ok || q.Ended || !(q.Vz > -9.5f) || q.Vz > 0.1f || !(q.Origin.z > line + 1.5f / 64.f) || f.Gap(at) >= HOLD_GAP || f.Gap(at) < Thin::GAP_MIN)
						return false;
					float end = hypotf(q.Vx, q.Vy);
					// faster than it came in = no brake; on the move the next tick has to find the line again
					if (end >= 1.f)
					{
						if (end > (loose ? 50.f : speed - 2.f))
							return false;
						Thin::Table next(w, at, f, until);
						Thin::At s;
						s.Vz = at.P.Velocity.z;
						s.Rest = at.P.Remainder * 64.f;
						if (!next.FindLine(line))
							return false;
						s.H = next.H;
						if (!next.Ways(s, 0, 0, [](int, float, float, const Thin::At&) { return true; }))
							return false;
						// each grazing tick takes 1/2048 u of the skin: not enough left to stop in = the hard brakes last
						if ((HOLD_GAP - next.Gap) * 2048.f < end / f.Accel + 1.f)
							end += 300.f;
					}
					else
					{
						// a stand falls 6 or 7/64 a tick: a spot where the floor answers both hangs on, any other one goes last
						Body stand = at;
						stand.P.Velocity = Vector3D(0.f, 0.f, 0.f);
						Thin::Table next(w, stand, f, until);
						next.FindLine(line);
						const int lo = (std::max)(1, static_cast<int>(0.7f * next.Gap * 6.f / 64.f / next.Tall / next.Step));
						for (const int d : { 6, 7 })
						{
							bool floor = false;
							for (int k = lo; k < lo + 8 && k <= Thin::STEPS && !floor; ++k)
								floor = next.Cast((std::max)(2, next.H), 64, d, k) == 2;
							end += floor ? 0.f : 1.f;
						}
					}
					int j = count < 4 ? count++ : 4;
					for (; j > 0 && end < best[j - 1].End; --j)
						if (j < 4)
							best[j] = best[j - 1];
					if (j < 4)
						best[j] = { p, end };
					return loose || (count >= 3 && best[0].End < 1.f);
				};
			const auto done = [&]() { return sims >= 60 || AirModel::Clock() > until; };
			const auto lean = [](float c) { return acosf(std::clamp(c, -1.f, 1.f)) * 57.29578f; };
			const auto yaw = [&](float off) { return StepYaw::Reachable(viewYaw, Norm180(f.Into + f.Sign * off)); };
			// the same box standing: what meets the floor once the speed along is gone
			Body still = body;
			still.P.Velocity.x = -f.Nx * in0;
			still.P.Velocity.y = -f.Ny * in0;
			Thin::Table t0(w, still, f, until);
			t0.H = t.H;
			// speeds into the wall at which n/64 of a tick from s stands on the line (or falls onto nothing yet): fn(speed), true = enough
			const auto floors = [&](Thin::Table& tab, const Thin::At& s, int n, const std::function<bool(float)>& fn) -> bool
				{
					const float part = 0.5f * w.Rules.Gravity * n / 4096.f, unit = t.Step * 4096.f / n;
					const int d = Near((part - s.Vz) * n / 64.f - s.Rest);
					if (s.H - d >= 2)
						return fn(0.2f * unit) || fn(-0.6f * unit);
					if (d > Thin::FALLS)
						return false;
					const int lo = (std::max)(1, static_cast<int>(0.7f * gap / t.Tall * (part - s.Vz) / unit));
					for (int k = lo; k <= (std::min)(Thin::STEPS, lo + 10) && !done(); ++k)
						if (tab.Cast(s.H, n, d, k) == 2)
							for (const float off : { 0.f, 0.35f, -0.35f })
								if (fn((k + off) * unit))
									return true;
					return false;
				};
			Thin::At s;
			s.H = t.H;
			s.Vz = body.P.Velocity.z;
			s.Rest = body.P.Remainder * 64.f;
			if (hypotf(body.P.Velocity.x, body.P.Velocity.y) < 1.f)
			{
				// the press leaves `want` into the wall (both accel halves), the coast after it carries the sweep that meets the floor
				for (const int n : { 1, 2, 3 })
				{
					const float full = f.Accel * n / 64.f;
					if (full >= 0.98f || done())
						break;
					if (floors(t0, s, 64 - n, [&](float want)
							{
								Plan p;
								p.Fwd0 = true;
								p.Type = 2;
								p.N = n;
								for (const float side : { 1.f, -1.f })
								{
									p.Yaw0 = p.Yaw1 = yaw(side * lean((want - in0) / full));
									if (look(p))
										return true;
								}
								return false;
							}))
						break;
				}
			}
			else
			{
				// back along the wall: the accel's first half before the move, the rest after it
				const float stop = speed * 64.f / f.Accel;
				const int whole = static_cast<int>(std::lround(stop));
				const int cuts[9] = { whole, whole + 1, whole - 1, whole + 2, whole - 2, whole * 3 / 4, whole / 2, whole / 3, whole / 5 };
				for (int c = 0; c < 9 && stop < 63.f && !done(); ++c)
				{
					// the last of it: to a stand, 1/64 of a tick that sets the speed into the wall, coast. A part of the brake when the whole one
					// meets nothing: the next tick starts from other bits
					const int n = cuts[c];
					if (n < 1 || n > 60)
						continue;
					const float full = f.Accel * n / 64.f, tiny = f.Accel / 64.f;
					if (floors(t, s, n, [&](float want)
							{
								Thin::At m = s;
								float v = want;
								if (done() || !t.Piece(m, n, v))
									return done();
								const float in1 = v + want - in0;
								const bool stands = std::fabs(speed - full) < 1.f;
								return floors(stands ? t0 : t, m, 64 - n, [&](float want2)
									{
										Plan p;
										p.Type = 2;
										p.Count = 3;
										p.Cut[0] = static_cast<uint8_t>(n);
										p.Cut[1] = static_cast<uint8_t>(n + 1);
										p.Cut[2] = 64;
										p.Fwd[0] = p.Fwd[1] = 1;
										p.Yaw[0] = yaw(-lean((want - in0) / (0.5f * full)));
										p.Yaw[1] = p.Yaw[2] = yaw((n > stop ? 1.f : -1.f) * lean((want2 - in1) / tiny));
										return look(p) || done();
									});
							}))
						break;
				}
				for (const int n : { 64, 56, 48, 40, 32, 24 })
				{
					if (stop < 63.f || done())
						break;
					const float full = f.Accel * n / 64.f, rest = f.Accel * (64 - n) / 64.f;
					if (floors(t, s, n, [&](float want)
							{
								Plan p;
								p.Fwd0 = true;
								p.Type = n < 64 ? 2 : 1;
								p.N = n < 64 ? n : 0;
								p.Yaw0 = p.Yaw1 = yaw(-lean((want - in0) / (0.5f * full)));
								if (look(p) || done())
									return true;
								// the rest pressed back in: no drift from the accel's late half
								if (n < 64)
								{
									p.Fwd1 = true;
									p.Yaw1 = yaw(-lean((-0.25f * t.Step * 4096.f / n - (2.f * want - in0)) / (0.5f * rest)));
									return look(p);
								}
								return false;
							}))
						break;
				}
			}
			// no stand here (far from the map's middle a float step is too coarse for it): a nudge along the wall, braked again next tick from
			// other bits
			loose = count == 0 && speed < 40.f;
			for (const int n : { 64, 48, 32, 16, 56, 40, 24 })
			{
				if (!loose || count || done())
					break;
				const float full = f.Accel * n / 64.f;
				for (const float side : { 1.f, -1.f })
					if (count == 0)
						floors(speed < 5.f ? t0 : t, s, n, [&](float want)
							{
								Plan p;
								p.Fwd0 = true;
								p.Type = n < 64 ? 2 : 1;
								p.N = n < 64 ? n : 0;
								p.Yaw0 = p.Yaw1 = yaw(side * lean((want - in0) / (0.5f * full)));
								return look(p) || done();
							});
			}
			const double searchMs = clock.Ms();
			for (int i = 0; i < count; ++i)
			{
				TrickCore::CommandSave save;
				if (!save.Save(pCommand, viewYaw))
					return false;
				const CommandRecord record = Record;
				After a;
				const bool held = WritePlan(pCommand, best[i].P, viewYaw, body.FwdNow, body.LeftNow) && Trial(pCommand, a) && !a.Ground && a.Walk && a.Velocity.z > -9.5f && a.Velocity.z <= 0.1f &&
					a.Origin.z > line + 1.5f / 64.f && hypotf(a.Velocity.x, a.Velocity.y) < (loose ? 50.f : (std::max)(1.f, speed));
				save.Restore(pCommand);
				Record = record;
				if (!held)
					continue;
				const float end = hypotf(a.Velocity.x, a.Velocity.y);
				static ULONGLONG log = 0;
				if (TrickCore::Every(log, 500))
					MESSAGE_INFO("[surf glue] thin line: %.1f -> %.1f u/s, cut %d/64, gap %.5f -> %.5f, z %.4f (line + %.0f/64), try %d of %d, %d sims %.2f ms, all %.2f ms", hypotf(body.P.Velocity.x, body.P.Velocity.y), end,
						best[i].P.N, gap, f.D + f.Nx * a.Origin.x + f.Ny * a.Origin.y, a.Origin.z, (a.Origin.z - line) * 64.f, i + 1, count, sims, searchMs, clock.Ms());
				const int work = r.Work;
				r = Result{};
				r.Type = Kind::SurfGlue;
				r.P = best[i].P;
				r.Pred.Ok = true;
				r.Pred.Ended = false;
				r.Pred.Origin = a.Origin;
				r.Pred.Vx = a.Velocity.x;
				r.Pred.Vy = a.Velocity.y;
				r.Pred.Vz = a.Velocity.z;
				r.Duck = body.P.Ducked;
				r.LineValid = true;
				r.Nx = surfHold.Nx;
				r.Ny = surfHold.Ny;
				r.Gap = gap;
				r.Parked = end < 1.f;
				r.Work = work + sims;
				r.Why = THIN_GLUE_WHY;
				thinGlueLine = line;
				return true;
			}
			static ULONGLONG missLog = 0;
			if (TrickCore::Every(missLog, 500))
				MESSAGE_INFO("[surf glue] thin line: nothing holds, %d model holds the game dropped (%.1f u/s, vz %.2f, gap %.5f, z %.4f = line + %.0f/64, into %.4f, %d sims %.2f ms)", count,
					hypotf(body.P.Velocity.x, body.P.Velocity.y), body.P.Velocity.z, gap, body.P.Origin.z, (body.P.Origin.z - line) * 64.f, in0, sims, clock.Ms());
			return false;
		}

		bool FlatKeep(CUserCmd* pCommand, CBaseUserCmdPB* pBase, const World& w, const Body& body, bool inDuck, Result& r)
		{
			const float viewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : body.ViewYaw;
			const Keep::Frame f(w, body, body.P.Ducked || inDuck);
			static uint32_t failed = 0;
			if (failed == pCommand->CommandNumber)
				return false;
			failed = pCommand->CommandNumber;
			const Stopwatch clock;
			Plan p;
			TickRec end;
			int looked = 0, casts = 0;
			if (!Flat::Onward(w, body, f, viewYaw, AirModel::Clock() + Flat::MS, p, end, looked, casts))
			{
				static ULONGLONG missLog = 0;
				if (surfHold.Flat && TrickCore::Every(missLog, 250))
					MESSAGE_INFO("[leg surf] flat line lost: no pieces hold (gap %.5f, into %.3f, z %.4f, vz %.3f, rest %.5f, at %.4f %.4f, %.1f u/s, %d ahead %d casts %.2f ms, %d kept this ride)", f.Gap(body), f.In(body),
						body.P.Origin.z, body.P.Velocity.z, body.P.Remainder, body.P.Origin.x, body.P.Origin.y, hypotf(body.P.Velocity.x, body.P.Velocity.y), looked, casts, clock.Ms(), surfHold.Kept);
				return false;
			}
			const double modelMs = clock.Ms();
			TrickCore::CommandSave save;
			if (!save.Save(pCommand, viewYaw))
				return false;
			const CommandRecord record = Record;
			After a;
			const bool keeps = WritePlan(pCommand, p, viewYaw, body.FwdNow, body.LeftNow) && Trial(pCommand, a) && !a.Ground && a.Walk && a.Velocity.z > -9.5f && a.Velocity.z <= RISE_VZ &&
				std::fabs(a.Origin.z - end.Origin.z) < 0.02f && hypotf(a.Velocity.x, a.Velocity.y) >= 1.f;
			save.Restore(pCommand);
			Record = record;
			static ULONGLONG log = 0, dropLog = 0;
			if (!keeps)
			{
				if (TrickCore::Every(dropLog, 250))
					MESSAGE_INFO("[leg surf] flat line: the game drops the model's %d pieces (z %.4f -> %.4f, model %.4f, vz %.3f, model %.3f, gap %.5f, at %.4f %.4f)", p.Count, body.P.Origin.z, a.Origin.z, end.Origin.z,
						a.Velocity.z, end.Vz, f.Gap(body), body.P.Origin.x, body.P.Origin.y);
				return false;
			}
			if (TrickCore::Every(log, 500))
				MESSAGE_INFO("[leg surf] flat line: %d pieces, gap %.5f -> %.5f, z %.4f -> %.4f, vz %.3f, %.1f u/s, %d ahead %d casts %.2f ms, all %.2f ms, %d kept this ride", p.Count, f.Gap(body),
					f.D + f.Nx * a.Origin.x + f.Ny * a.Origin.y, body.P.Origin.z, a.Origin.z, a.Velocity.z, hypotf(a.Velocity.x, a.Velocity.y), looked, casts, modelMs, clock.Ms(), surfHold.Kept);
			const int work = r.Work;
			r = Result{};
			r.Type = Kind::Surf;
			r.P = p;
			r.Pred.Ok = true;
			r.Pred.Origin = a.Origin;
			r.Pred.Vx = a.Velocity.x;
			r.Pred.Vy = a.Velocity.y;
			r.Pred.Vz = a.Velocity.z;
			r.Duck = p.Duck;
			r.LineValid = true;
			r.Nx = surfHold.Nx;
			r.Ny = surfHold.Ny;
			r.Gap = f.Gap(body);
			r.Work = work + casts;
			r.Why = THIN_WHY;
			++surfHold.Kept;
			surfHold.Thin = surfHold.Flat = true;
			surfHold.ThinLine = FLT_MAX;
			return true;
		}

		bool ThinKeep(CUserCmd* pCommand, CBaseUserCmdPB* pBase, const World& w, const Body& body, bool inDuck, Result& r)
		{
			if (surfHold.Flat && FlatKeep(pCommand, pBase, w, body, inDuck, r))
				return true;
			const float viewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : body.ViewYaw;
			const Keep::Frame f(w, body, body.P.Ducked || inDuck);
			const float gap = f.Gap(body);
			if (f.Duck != body.P.Ducked || !(gap > Thin::GAP_MIN) || gap >= HOLD_GAP || !(body.P.Velocity.z < 0.f))
				return !surfHold.Flat && FlatKeep(pCommand, pBase, w, body, inDuck, r);
			static uint32_t failed = 0;
			if (failed == pCommand->CommandNumber)
				return false;
			failed = pCommand->CommandNumber;
			const Stopwatch clock;
			Thin::Table t(w, body, f, AirModel::Clock() + Thin::MS);
			Thin::Way best[Thin::TRIALS];
			int count = 0, sims = 0, look = Thin::LOOK;
			if (t.FindLine(surfHold.Thin ? surfHold.ThinLine : FLT_MAX))
			{
				const float line = body.P.Origin.z - t.H / 64.f;
				Thin::At s;
				s.H = t.H;
				s.Vz = body.P.Velocity.z;
				s.Rest = body.P.Remainder * 64.f;
				for (; look >= 0 && count == 0 && AirModel::Clock() < t.Until; look -= 2, t.Nodes = 0)
					t.Ways(s, surfHold.Thin ? surfHold.Cut : 0, look, [&](int n, float want, float want2, const Thin::At& e)
						{
							if (sims >= Thin::SIMS || AirModel::Clock() > t.Until)
								return true;
							// the press in the model: the yaw as the cmd can say it
							float in = f.In(body), along = f.Along(body);
							Plan p;
							p.Duck = f.Duck;
							p.Yaw0 = p.Yaw1 = StepYaw::Reachable(viewYaw, Norm180(f.Into + f.Sign * f.Lean(want, 1.f, n / 64.f, in, along)));
							p.Fwd0 = true;
							p.Type = n < 64 ? 2 : 1;
							p.N = n < 64 ? n : 0;
							if (!std::isnan(want2))
							{
								p.Fwd1 = true;
								in = e.Mid;
								p.Yaw1 = StepYaw::Reachable(viewYaw, Norm180(f.Into + f.Sign * f.Lean(want2, 1.f, 1.f - n / 64.f, in, along)));
							}
							++sims;
							Body at;
							const TickRec q = SimPlan(w, body, p, &at);
							if (!Keep::Holds(f, body, q, at) || q.Origin.z < line + 1.5f / 64.f || f.Gap(at) >= HOLD_GAP + 5e-4f || f.Gap(at) < Thin::GAP_MIN)
								return false;
							const float out = f.Gap(at) - gap;
							int j = count < Thin::TRIALS ? count++ : Thin::TRIALS;
							for (; j > 0 && out < best[j - 1].Out; --j)
								if (j < Thin::TRIALS)
									best[j] = best[j - 1];
							if (j < Thin::TRIALS)
								best[j] = { p, n, want, out };
							return out < 1e-5f;
						});
			}
			const double modelMs = clock.Ms();
			static ULONGLONG log = 0, missLog = 0;
			for (int i = 0; i < count; ++i)
			{
				TrickCore::CommandSave save;
				if (!save.Save(pCommand, viewYaw))
					return false;
				const CommandRecord record = Record;
				After a;
				const bool keeps = WritePlan(pCommand, best[i].P, viewYaw, body.FwdNow, body.LeftNow) && Trial(pCommand, a) && !a.Ground && a.Walk && a.Velocity.z > -9.5f &&
					a.Velocity.z <= RISE_VZ && a.Origin.z > body.P.Origin.z - (t.H - 1.5f) / 64.f && hypotf(a.Velocity.x, a.Velocity.y) >= 1.f;
				save.Restore(pCommand);
				Record = record;
				if (!keeps)
					continue;
				if (TrickCore::Every(log, 500))
					MESSAGE_INFO("[leg surf] thin line: cut %d/64 at %.5f u/s in, gap %.5f -> %.5f, z %.4f -> %.4f (line + %d/64), vz %.3f, %.1f u/s, looked %d ahead, try %d of %d, %d casts %d nodes %d sims %.2f ms, all %.2f ms, %d kept this ride",
						best[i].Cut, best[i].Want, gap, f.D + f.Nx * a.Origin.x + f.Ny * a.Origin.y, body.P.Origin.z, a.Origin.z, t.H, a.Velocity.z, hypotf(a.Velocity.x, a.Velocity.y), look + 2, i + 1, count,
						t.Casts, t.Nodes, sims, modelMs, clock.Ms(), surfHold.Kept);
				const int work = r.Work;
				r = Result{};
				r.Type = Kind::Surf;
				r.P = best[i].P;
				r.Pred.Ok = true;
				r.Pred.Ended = false;
				r.Pred.Origin = a.Origin;
				r.Pred.Vx = a.Velocity.x;
				r.Pred.Vy = a.Velocity.y;
				r.Pred.Vz = a.Velocity.z;
				r.Duck = best[i].P.Duck;
				r.LineValid = true;
				r.Nx = surfHold.Nx;
				r.Ny = surfHold.Ny;
				r.Gap = gap;
				r.Work = work + sims;
				r.Why = THIN_WHY;
				++surfHold.Kept;
				surfHold.Thin = true;
				surfHold.Flat = false;
				surfHold.Cut = best[i].Cut;
				surfHold.ThinLine = body.P.Origin.z - t.H / 64.f;
				return true;
			}
			if (!surfHold.Flat && FlatKeep(pCommand, pBase, w, body, inDuck, r))
				return true;
			if (TrickCore::Every(missLog, 500))
				MESSAGE_INFO("[leg surf] thin line: nothing holds, %d model holds the game dropped (gap %.5f, z %.4f, line + %d/64, vz %.3f, at %.4f %.4f, %.1f u/s, %d casts %d nodes %d sims %.2f ms)", count, gap,
					body.P.Origin.z, t.H, body.P.Velocity.z, body.P.Origin.x, body.P.Origin.y, hypotf(body.P.Velocity.x, body.P.Velocity.y), t.Casts, t.Nodes, sims, clock.Ms());
			return false;
		}

		bool SurfKeep(CUserCmd* pCommand, CBaseUserCmdPB* pBase, const World& w, const Body& body, bool inDuck, Result& r, const char* after, float beat = -FLT_MAX, bool calm = false)
		{
			const float viewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : body.ViewYaw;
			const Keep::Frame f(w, body, body.P.Ducked || inDuck);
			// a press standing where the duck key ducks this cmd: the model would run the wrong hull
			if (f.Duck != body.P.Ducked)
				return false;
			const Stopwatch clock;
			const double until = AirModel::Clock() + Keep::MS;
			Keep::Pick best[Keep::TRIALS];
			int count = 0, sims = 0, held = 0;
			// early in the creep the first press that rides on is as good as any
			const float gap = f.Gap(body);
			const bool kicked = f.In(body) > Keep::KICKED, early = gap < Keep::SNAP_GAP && !kicked;
			// calm: only a press that rides on at full height and speed, before the creep's late part (no engine search that cmd)
			if (calm && (!early || gap < 0.f || body.P.Origin.z < f.Low))
				return false;
			std::vector<Body> ends;
			const auto look = [&](const Plan& p)
				{
					Body at;
					++sims;
					if (!Keep::Holds(f, body, SimPlan(w, body, p, &at), at))
						return clock.Ms() > Keep::MS;
					++held;
					// presses that end on the same spot ride on alike
					for (const Body& e : ends)
						if (e.P.Origin.z == at.P.Origin.z && std::fabs(f.Gap(e) - f.Gap(at)) < 2e-5f && std::fabs(f.In(e) - f.In(at)) < 0.05f && std::fabs(f.Along(e) - f.Along(at)) < 2.f)
							return false;
					ends.push_back(at);
					const Keep::Pick pick = Keep::Rate(w, f, p, body, at, sims, until);
					if (pick.Score > beat && (beat == -FLT_MAX || !pick.Dead()))
					{
						int j = count < Keep::TRIALS ? count++ : Keep::TRIALS;
						for (; j > 0 && pick.Over(best[j - 1]); --j)
							if (j < Keep::TRIALS)
								best[j] = best[j - 1];
						if (j < Keep::TRIALS)
							best[j] = pick;
					}
					const bool good = pick.Ticks >= Keep::TICKS && pick.Along > f.Along(body) - 3.f;
					return (early && good && pick.Z >= body.P.Origin.z) || (!early && good && pick.Life >= Keep::FRESH && (!kicked || pick.Z >= f.Low)) || clock.Ms() > Keep::MS;
				};
			Keep::Presses(f, body, !calm, false, look);
			if (calm && !(count > 0 && best[0].Ticks >= Keep::TICKS && best[0].Z >= body.P.Origin.z && best[0].Along > f.Along(body) - 3.f))
				return false;
			if (count == 0)
				Keep::Presses(f, body, true, true, look);
			const double modelMs = clock.Ms();
			if ((count == 0 || best[0].Dead()) && !kicked && ThinKeep(pCommand, pBase, w, body, inDuck, r))
				return true;
			for (int i = 0; i < count; ++i)
			{
				const Plan& p = best[i].P;
				TrickCore::CommandSave save;
				if (!save.Save(pCommand, viewYaw))
					return false;
				const CommandRecord record = Record;
				After a;
				const bool keeps = WritePlan(pCommand, p, viewYaw, body.FwdNow, body.LeftNow) && Trial(pCommand, a) && !a.Ground && a.Walk &&
					a.Velocity.z > -9.5f && a.Velocity.z <= RISE_VZ && a.Origin.z > body.P.Origin.z - 0.1f && hypotf(a.Velocity.x, a.Velocity.y) >= 1.f;
				save.Restore(pCommand);
				Record = record;
				if (!keeps)
					continue;
				const int work = r.Work;
				r = Result{};
				r.Type = Kind::Surf;
				r.P = p;
				r.Pred.Ok = true;
				r.Pred.Ended = false;
				r.Pred.Origin = a.Origin;
				r.Pred.Vx = a.Velocity.x;
				r.Pred.Vy = a.Velocity.y;
				r.Pred.Vz = a.Velocity.z;
				r.Head = surfHold.Head;
				r.Duck = p.Duck;
				r.LineValid = true;
				r.Nx = surfHold.Nx;
				r.Ny = surfHold.Ny;
				r.Gap = gap;
				r.Work = work + sims;
				r.Why = KEEPER_WHY;
				++surfHold.Kept;
				surfHold.Thin = surfHold.Flat = false;
				if (TrickCore::Every(surfHold.Log, 500))
					MESSAGE_INFO("[leg surf] surf keeper: held after \"%s\", life %d score %.1f (%d ticks in the model), try %d of %d, %d presses hold, %d sims %.2f ms, all %.2f ms, gap %.5f -> %.5f, z %.4f -> %.4f, vz %.3f, %.1f u/s, %d kept this ride, lip %.3f", after,
						best[i].Life, best[i].Score, best[i].Ticks, i + 1, count, held, sims, modelMs, clock.Ms(), gap, f.D + f.Nx * a.Origin.x + f.Ny * a.Origin.y, body.P.Origin.z, a.Origin.z, a.Velocity.z,
						hypotf(a.Velocity.x, a.Velocity.y), surfHold.Kept, surfHold.Line < 1e6f ? surfHold.Line : 0.f);
				return true;
			}
			if (beat == -FLT_MAX && TrickCore::Every(surfHold.MissLog, 500))
				MESSAGE_INFO("[leg surf] surf keeper: none after \"%s\", %d presses hold in the model, %d tried in the game, %d sims %.2f ms (z %.4f, v %.3f %.3f %.3f, at %.4f %.4f, wall %.3f %.3f, gap %.5f, into %.3f)", after, held, count, sims,
					modelMs, body.P.Origin.z, body.P.Velocity.x, body.P.Velocity.y, body.P.Velocity.z, body.P.Origin.x, body.P.Origin.y, f.Nx, f.Ny, gap, f.In(body));
			return false;
		}

		// deviation (user 12-14 "stop you mid surf"; lab: mid-ride the ported families emit no catch at all, the ride is commit ticks, so the
		// glue search has nothing to brake with): flush on a wall, whole-tick pushes back along the wall (+ into it) through the game's own
		// movement; the one that ends slowest while the game still catches the hull (vz reset, no fall, no landing) takes the tick
		struct GlueBrakeLog
		{
			ULONGLONG Log = 0;
			int Ticks = 0, Fails = 0;
			float From = 0.f, To = 0.f;
		} glueBrake;

		const char* const GLUE_BRAKE_WHY = "surf glue brake";
		// last cmd kept with a glue brake: the next one brakes first, the engine search only behind it
		uint32_t glueBrakeCommand = 0;

		// the wall stands beside the hull at the feet: no top under it to hang on, only a head lip can come
		bool WallBeside(const World& w, const Body& body)
		{
			Sit k;
			k.S = &body;
			k.Tick = body.Tick;
			if (!Acquire(w, k) || !k.Hit)
				return false;
			const float h = body.P.Ducked ? 54.f : 72.f;
			for (const float in : { k.Gap + 0.03125f, k.Gap + 0.00390625f })
			{
				const Vector3D from(body.P.Origin.x - in * k.Nx, body.P.Origin.y - in * k.Ny, body.P.Origin.z);
				CGameTrace tr{};
				if (!TraceHull(w, from, Vector3D(from.x, from.y, from.z - 0.125f), Vector3D(-16.f, -16.f, 0.f), Vector3D(16.f, 16.f, h), tr) || !TrickCore::StartSolid(tr))
					return false;
			}
			return true;
		}

		bool GlueBrake(CUserCmd* pCommand, CBaseUserCmdPB* pBase, const World& w, const Body& body, bool inDuck, Result& r, float beat = FLT_MAX)
		{
			const float s0 = hypotf(body.P.Velocity.x, body.P.Velocity.y);
			if (!(s0 >= 1.f) || body.P.Velocity.z > RISE_VZ)
				return false;
			Sit k;
			k.S = &body;
			k.Tick = body.Tick;
			r.Work += 2;
			if (!Acquire(w, k) || !k.Hit || !(k.Gap < 0.25f) || !k.HasLeg)
				return false;
			const float viewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : body.ViewYaw;
			// frame: d = travel along the wall, i = into the wall
			float tx = -k.Ny, ty = k.Nx;
			if (tx * body.P.Velocity.x + ty * body.P.Velocity.y < 0.f)
				tx = -tx, ty = -ty;
			const float ix = -k.Nx, iy = -k.Ny;
			// botox csgo tb steer's probe (surf_steer::look_ticks, user 12-14 "glue on head surfs"): each push held look ticks, out on the first
			// tick the game drops the hull, a stop ends it early; slowest end wins. Lab airhead 46.6 -> 50.0 %; csgo headings / part-tick pushes lost
			const int look = k.AccelTick > 0.f ? static_cast<int>((std::min)(32.f, (std::max)(3.f, 2.f + ceilf(0.5f * s0 / k.AccelTick)))) : 3;
			const float fall = w.Rules.Gravity * (1.f / 64.f), cap = (std::min)(s0 - 1.f, beat);
			Plan best;
			After bestA;
			float bestS = FLT_MAX, bestEnd = FLT_MAX;
			int tries = 0;
			for (const float theta : { 180.f, 170.f, 160.f, 150.f, 135.f, 120.f, 105.f })
			{
				const float c = cosf(theta * 0.0174532924f), sn = sinf(theta * 0.0174532924f);
				Plan p;
				p.Fwd0 = true;
				p.Yaw0 = p.Yaw1 = atan2f(ty * c + iy * sn, tx * c + ix * sn) * 57.29578f;
				p.Duck = body.P.Ducked || inDuck;
				TrickCore::CommandSave save;
				if (!save.Save(pCommand, viewYaw))
					return false;
				const CommandRecord record = Record;
				++tries;
				After first;
				Vector3D o = body.P.Origin, v = body.P.Velocity;
				bool held = false;
				float end = FLT_MAX;
				if (WritePlan(pCommand, p, viewYaw, body.FwdNow, body.LeftNow))
					TrialRun(pCommand, look, [&](int t, const After& a) -> bool
						{
							held = a.Ok && !a.Ground && a.Walk && a.Velocity.z > v.z - fall + 3.f && a.Velocity.z <= RISE_VZ && o.z - a.Origin.z < 2.f;
							if (t == 1)
								first = a;
							o = a.Origin;
							v = a.Velocity;
							end = hypotf(a.Velocity.x, a.Velocity.y);
							return !held || end < 1.f;
						});
				save.Restore(pCommand);
				Record = record;
				const float s = hypotf(first.Velocity.x, first.Velocity.y);
				if (!held || !(s < cap))
					continue;
				if (end < bestEnd || (end == bestEnd && s < bestS))
				{
					bestEnd = end;
					bestS = s;
					best = p;
					bestA = first;
				}
			}
			r.Work += tries;
			if (!bestA.Ok)
			{
				++glueBrake.Fails;
				static ULONGLONG failLog = 0;
				if (TrickCore::Every(failLog, 1000))
					MESSAGE_INFO("[surf glue] brake: the game held none of %d pushes back along the wall for %d ticks (%.1f u/s, vz %.2f, z %.3f, gap %.5f, wall %.3f %.3f, head %d leg %d)",
						tries, look, s0, body.P.Velocity.z, body.P.Origin.z, k.Gap, k.Nx, k.Ny, k.HasHead ? 1 : 0, k.HasLeg ? 1 : 0);
				return false;
			}
			const int work = r.Work;
			r = Result{};
			r.Type = Kind::SurfGlue;
			r.P = best;
			r.Pred.Ok = true;
			r.Pred.Ended = false;
			r.Pred.Origin = bestA.Origin;
			r.Pred.Vx = bestA.Velocity.x;
			r.Pred.Vy = bestA.Velocity.y;
			r.Pred.Vz = bestA.Velocity.z;
			r.Duck = body.P.Ducked;
			r.LineValid = true;
			r.Nx = k.Nx;
			r.Ny = k.Ny;
			r.Gap = k.Gap;
			r.Parked = bestS < 1.f;
			r.Work = work;
			r.Why = GLUE_BRAKE_WHY;
			if (!glueBrake.Ticks)
				glueBrake.From = s0;
			++glueBrake.Ticks;
			glueBrake.To = bestS;
			if (TrickCore::Every(glueBrake.Log, 1000))
			{
				MESSAGE_INFO("[surf glue] brake: %d ticks %.1f -> %.1f u/s held by the game (%d found nothing), last %.1f -> %.1f, z %.3f -> %.3f, vz %.2f, gap %.5f, head %d leg %d",
					glueBrake.Ticks, glueBrake.From, glueBrake.To, glueBrake.Fails, s0, bestS, body.P.Origin.z, bestA.Origin.z, bestA.Velocity.z, k.Gap, k.HasHead ? 1 : 0,
					k.HasLeg ? 1 : 0);
				glueBrake = GlueBrakeLog{ glueBrake.Log };
			}
			return true;
		}

		int GameKeepsBounce(Result& r)
		{
			if (!live.Cmd || live.Budget <= 0 || trialMs > BOUNCE_TRIAL_MS)
			{
				live.Out = true;
				return -1;
			}
			--live.Budget;
			TrickCore::CommandSave save;
			if (!save.Save(live.Cmd, live.ViewYaw))
				return -1;
			const CommandRecord record = Record;
			Result q = r;
			q.Duck = r.Duck || live.InDuck;
			Plan plan = q.P;
			plan.Duck = q.Duck;
			After a;
			bool exact = false;
			const char* why = nullptr;
			TrickCore::GameSweepLog gameSweeps;
			gameSweeps.Thread = GetCurrentThreadId();
			bool ran = false;
			// the written cmd's sub-tick steps (each one cuts the game's tick into pieces)
			struct StepNote
			{
				float When, Fwd, Left, Yaw;
				uint64_t Buttons;
				bool Pressed;
			} steps[12];
			int stepCount = 0;
			if (WritePlan(live.Cmd, plan, live.ViewYaw, live.Fwd, live.Left))
			{
				CBaseUserCmdPB* pBase = live.Cmd->CSGOUserCmd.BaseUserCmd;
				for (int i = 0; pBase && pBase->SubtickMoves.pRep && i < TrickCore::StepCount(live.Cmd) && stepCount < 12; i++)
					if (const CSubtickMoveStep* pStep = pBase->SubtickMoves.pRep->tElements[i])
						steps[stepCount++] = { pStep->When, pStep->AnalogForwardDelta, pStep->AnalogLeftDelta, pStep->AnalogYawDelta, pStep->Buttons, pStep->Pressed };
				TrickCore::GameSweeps = &gameSweeps;
				ran = Trial(live.Cmd, a);
				TrickCore::GameSweeps = nullptr;
			}
			else
				why = "not writable";
			if (!why && !ran)
				why = "no trial";
			else if (!why)
			{
				why = KeepRule(q, a, exact, r.Duck);
				// the game's tick itself: in the air, vz reset past one gravity tick, same duck rule as the keep check
				const float coastVz = live.B && live.W ? live.B->P.Velocity.z - live.W->Rules.Gravity * (1.f / 64.f) : NAN;
				const bool gameBounce = !a.Ground && a.Walk && a.Velocity.z <= RISE_VZ && coastVz - a.Velocity.z > 3.f && !(a.Ducked != q.Duck && a.Ducked != r.Duck);
				if (why && gameBounce)
				{
					why = nullptr;
					++live.GameJudged;
				}
				// a near miss (no bounce in the model) matches the game exactly when nothing happens: that is no bounce
				else if (!why && !gameBounce)
					why = "no bounce";
				if (!why && !exact)
				{
					r.Pred.Ok = true;
					r.Pred.Ended = false;
					r.Pred.Origin = a.Origin;
					r.Pred.Vx = a.Velocity.x;
					r.Pred.Vy = a.Velocity.y;
					r.Pred.Vz = a.Velocity.z;
				}
			}
			save.Restore(live.Cmd);
			Record = record;
			++live.Checked;
			if (why && !live.FirstWhy)
			{
				live.FirstWhy = why;
				live.FirstD = a.Origin - q.Pred.Origin;
				live.FirstVz = a.Velocity.z;
				live.FirstPredVz = q.Pred.Vz;
				// the model's sweeps for a bounce the game refused (a near miss has none to show)
				static ULONGLONG bumpLog = 0;
				if (live.W && live.B && q.Pred.Vz <= RISE_VZ && TrickCore::Every(bumpLog, 300))
				{
					AirModel::BumpLog dbg;
					AirModel::Debug = &dbg;
					const TickRec re = SimPlan(*live.W, *live.B, plan);
					AirModel::Debug = nullptr;
					const Body& s = *live.B;
					const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
					const uint32_t flags = TrickCore::Read<uint32_t>(pawn, TrickCore::Field("C_BaseEntity", "m_fFlags"), 0);
					// one line each (the log cuts a line at 1024): the model's sweeps, then the game's own traces of that trial
					MESSAGE_INFO("[bounce] refused sweeps: start %.9g %.9g %.9g v %.9g %.9g %.9g ducked %d held duck %d, rerun z %.4f vz %.3f (cand z %.4f vz %.3f), game z %.4f v %.3f %.3f %.3f ducked %d, model %d, game traces %d (flags 0x%x)",
						s.P.Origin.x, s.P.Origin.y, s.P.Origin.z, s.P.Velocity.x, s.P.Velocity.y, s.P.Velocity.z, s.P.Ducked ? 1 : 0, (s.Held & IN_DUCK) ? 1 : 0, re.Origin.z, re.Vz,
						q.Pred.Origin.z, q.Pred.Vz, a.Origin.z, a.Velocity.x, a.Velocity.y, a.Velocity.z, a.Ducked ? 1 : 0, dbg.Count, gameSweeps.Count, flags);
					char line[900];
					int n = snprintf(line, sizeof(line), "[bounce]   cmd steps %d:", stepCount);
					for (int i = 0; i < stepCount && n > 0 && n < static_cast<int>(sizeof(line)); i++)
						n += snprintf(line + n, sizeof(line) - n, " | %.6f btn 0x%llx %d fwd %.3g left %.3g yaw %.6g", steps[i].When, static_cast<unsigned long long>(steps[i].Buttons),
							steps[i].Pressed ? 1 : 0, steps[i].Fwd, steps[i].Left, steps[i].Yaw);
					float own[6];
					const int tick = s.Tick + live.W->Times.Shift, ownCount = GameCuts(*live.W, tick, s.P, own);
					if (n > 0 && n < static_cast<int>(sizeof(line)))
						n += snprintf(line + n, sizeof(line) - n, " | game's own cuts in the model %d:", ownCount);
					for (int i = 0; i < ownCount && n > 0 && n < static_cast<int>(sizeof(line)); i++)
						n += snprintf(line + n, sizeof(line) - n, " %.6f", own[i]);
					if (n > 0 && n < static_cast<int>(sizeof(line)))
						snprintf(line + n, sizeof(line) - n, " (tick %d, landed %d + %.6f at vz %.1f, jump %d + %.6f vz %.4f)", tick, live.W->Times.LandTick, live.W->Times.LandFrac,
							live.W->Times.LandVz, live.W->Times.JumpTick, live.W->Times.JumpFrac, live.W->Times.JumpVz);
					MESSAGE_INFO("%s", line);
					for (int i = 0; i < dbg.Count; i++)
					{
						const AirModel::Bump& b = dbg.B[i];
						MESSAGE_INFO("[bounce]   model #%d %.9g %.9g %.9g -> %.9g %.9g %.9g f %.5f c %.5f n %.4f %.4f %.4f solid %d duck %d v %.9g %.9g %.9g", i, b.From.x, b.From.y, b.From.z, b.To.x,
							b.To.y, b.To.z, b.Fraction, b.Counted, b.Normal.x, b.Normal.y, b.Normal.z, b.Solid ? 1 : 0, b.Ducked ? 1 : 0, b.V.x, b.V.y, b.V.z);
					}
					for (int i = 0; i < gameSweeps.Count; i++)
					{
						const TrickCore::GameSweep& g = gameSweeps.S[i];
						if (g.Kind == 'M')
						{
							MESSAGE_INFO("[bounce]   game g%d move at %.9g %.9g %.9g v %.9g %.9g %.9g", i, g.From.x, g.From.y, g.From.z, g.V.x, g.V.y, g.V.z);
						}
						else
						{
							MESSAGE_INFO("[bounce]   game g%d %.9g %.9g %.9g -> %.9g %.9g %.9g f %.5f n %.4f %.4f %.4f solid %d hull %.0f %.0f %.0f .. %.0f %.0f %.0f", i, g.From.x, g.From.y, g.From.z,
								g.To.x, g.To.y, g.To.z, g.Fraction, g.Normal.x, g.Normal.y, g.Normal.z, g.Solid ? 1 : 0, g.Mins.x, g.Mins.y, g.Mins.z, g.Maxs.x, g.Maxs.y, g.Maxs.z);
						}
					}
				}
			}
			live.Refused += why != nullptr;
			return why ? 0 : 1;
		}
	}

	bool DuckTwin(const World& w, const Body& body, Body& alt)
	{
		return Toggle(w, body, alt);
	}

	bool RidesOn(const World& w, const Body& body, Result& r, int ticks, double until)
	{
		const float line = thinCatchLine;
		const bool flat = thinCatchFlat;
		const bool rides = ThinCatch(w, body, body.ViewYaw, (body.Held & IN_DUCK) != 0, r) && (thinCatchFlat || thinCatchAhead);
		thinCatchLine = line;
		thinCatchFlat = flat;
		if (rides)
			return true;
		if (r.Type != Kind::Surf || r.Head || !r.LineValid || !(r.Pred.Vz > -9.5f))
			return false;
		const Keep::Frame f(w, body, body.P.Ducked, r.Nx, r.Ny, r.Gap - (r.Nx * body.P.Origin.x + r.Ny * body.P.Origin.y), FLT_MAX);
		Body at;
		int sims = 0;
		const TickRec q = SimPlan(w, body, r.P, &at);
		if (!q.Ok || q.Ended)
			return false;
		Body on = at;
		if (Keep::Chain(w, f, on, ticks, sims, until) >= ticks)
			return true;
		// the thin line keeper's next ticks, as ThinCatch asks for them
		Thin::Table next(w, at, f, until);
		if (!(f.Gap(at) < HOLD_GAP) || !next.FindLine())
			return false;
		Thin::At s;
		s.H = next.H;
		s.Vz = at.P.Velocity.z;
		s.Rest = at.P.Remainder * 64.f;
		return next.Ways(s, 0, 2, [](int, float, float, const Thin::At&) { return true; });
	}

	const char* SearchTick(CUserCmd* cmd, const World& w, const Body& body, const Switches& in, Result& r)
	{
		const bool inDuck = (body.Held & IN_DUCK) != 0;
		Switches sw = in;
		// the assist's nested Search runs the Air Stuck block too (any vz, type 5 ends it), then surf / bounce on leg | head
		if (sw.SurfGlue)
		{
			sw.Leg = true;
			sw.Head = false;
			if (!SurfGluePath(cmd, w, body, sw, inDuck, r))
				return nullptr;
			const int work = r.Work;
			const bool duck = r.Duck;
			r = Result{};
			r.Work = work;
			r.Duck = duck;
			SurfGluePrevOff();
		}
		if (body.P.Velocity.z > RISE_VZ)
			return sw.AnyBounce() ? BouncePath(cmd, w, body, sw, inDuck, r) : "rising";
		return (sw.Leg || sw.Head) ? SurfPath(cmd, w, body, sw, inDuck, r) : "falling, leg surf off";
	}
}

namespace MovementInternal
{
	static uint32_t TakeOverCommand = 0;
	void LegSurfTakeOver(uint32_t command, float nx, float ny, float gap, const Vector3D& origin)
	{
		using namespace LegSurf;
		TakeOverCommand = command;
		const ULONGLONG log = surfHold.Log, missLog = surfHold.MissLog;
		surfHold = SurfHold{};
		surfHold.Log = log;
		surfHold.MissLog = missLog;
		surfHold.Command = command - 1;
		surfHold.Nx = nx;
		surfHold.Ny = ny;
		surfHold.D = gap - (nx * origin.x + ny * origin.y);
		surfHold.Thin = true;
	}

	void LegSurfRun(CUserCmd* pCommand, const PreState& pre, const LegSurf::Switches& sw, bool& owns)
	{
		using namespace LegSurf;
		owns = false;
		LegSurfActive = false;
		CBaseUserCmdPB* pBase = pCommand ? pCommand->CSGOUserCmd.BaseUserCmd : nullptr;
		if (!pBase)
			return;
		const uint32_t command = pCommand->CommandNumber;

		// a later pass over the cmd the first pass decided: the same plan (LegSurfWrite), no new search
		if (Last.Valid && Last.Command == command)
		{
			owns = LegSurfActive = true;
			return;
		}

		const bool ownedLast = Last.Valid && Last.Command + 1 == command;
		if (ownedLast && (Last.Type == Kind::Surf || Last.Type == Kind::Bounce || Last.Type == Kind::SurfGlue))
		{
			LegSurfHitCommand = Last.Command;
			LegSurfHitType = static_cast<int>(Last.Forced ? Kind::SurfGlue : Last.Type);
			LegSurfLastHead = Last.Head;
			LegSurfRideCmds = ride.Cmds;
		}
		Last.Valid = false;

		// search L973-974: the surf glue bind searches both lines; the binds themselves name the hits
		Switches eff = sw;
		eff.Leg = sw.Leg || sw.SurfGlue;
		// head lips are the head surf's under glue, it stops on them itself (user 12-15; lab 89 % stay, the engine's glue 50 %)
		eff.Head = sw.Head && !sw.SurfGlue;
		SteerHold = !sw.SurfGlue;
		if (!sw.SurfGlue)
			GlueJumpEnd("bind released");

		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		Tag = sw.Head && !sw.Leg ? "[leg surf] head" : "[leg surf]";
		if (!(sw.Leg || sw.Head || sw.AnyBounce() || sw.SurfGlue) || !pPawn || !Globals::LocalPlayerController || !pPawn->IsEntityAlive())
			return RideEnd("switched off");

		// a rise / head surf ride had the last cmd: the surf glue bind still searches (glue mid-ride, user 12-14), takes only its own ticks
		const bool otherRide = RunHeld && !ownedLast && (eff.Leg || sw.AnyBounce());
		if (EdgeBugActive || PixelSurfActive || PixelRecodeActive || TextureBugActive || EdgeAssistMoves(command) || (otherRide && (!sw.SurfGlue || SurfGlueVars::HeadRideCommand + 1 == command)))
		{
			static ULONGLONG ownerLog = 0;
			if (TrickCore::Every(ownerLog, 1000))
				MESSAGE_INFO("[leg surf] another one has the movement: eb %d ps %d tb %d run %d assist %d", EdgeBugActive ? 1 : 0, (PixelSurfActive || PixelRecodeActive) ? 1 : 0,
					TextureBugActive ? 1 : 0, RunHeld ? 1 : 0, EdgeAssistMoves(command) ? 1 : 0);
			GlueJumpEnd("another one has the movement");
			return RideEnd("another one has the movement");
		}

		if (sw.Leg && !sw.SurfGlue && SurfLetGo(command, pre))
		{
			Miss("let go after a pin");
			return RideEnd("let go after a pin");
		}

		const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
		const uintptr_t services = Read<uintptr_t>(pawn, Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
		World w;
		Body body;
		if (!services || !BuildWorld(pawn, services, w) || !BodyFromPre(pre, static_cast<int>(pre.TickBase), body))
			return RideEnd("no player");
		trialMs = 0.0;
		trials = 0;
		QueryMs = 0.0;
		Queries = 0;
		const Stopwatch startClock;
		{
			After at;
			float remainder = 0.f;
			if (Start(pCommand, at, remainder))
			{
				static ULONGLONG startLog = 0;
				const float off = (at.Origin - body.P.Origin).Length();
				if (off > 0.01f && TrickCore::Every(startLog, 2000))
					MESSAGE_INFO("[leg surf] tick start: pre-state origin off by %.3f from prediction's, %.3f u/s off", off, (at.Velocity - body.P.Velocity).Length());
				body.P.Origin = at.Origin;
				body.P.Velocity = at.Velocity;
				body.P.OnGround = at.Ground;
				body.P.Ducked = at.Ducked;
				body.P.ApexPending = at.Apex;
				w.Times = startTimes;
				w.Times.Shift = startTimes.LiveTick - body.Tick;
				body.Walk = at.Walk;
				if (std::isfinite(remainder))
					body.P.Remainder = remainder;
			}
			// the game moves this tick from the net lattice velocity; ours rode the raw one 1/64 .. 1/32 u/s off, and at a lip that
			// flips the contact the sweep finds (live 12-14: model rail at f 0, game wall face, ends 1-2 ulps apart)
			body.P.Velocity = NetVelocity(w, body.P.Velocity);
		}
		const double startMs = startClock.Ms();
		if (body.P.OnGround || !body.Walk)
		{
			follow = Follow{};
			GlueJumpEnd(body.P.OnGround ? "landed" : "not walking");
			return RideEnd(body.P.OnGround ? "on the ground" : "not walking");
		}

		const auto started = std::chrono::steady_clock::now();
		// deviation (user 12-14 nuke clip lip "falls off" uncrouched): a ride the duck pose ducked keeps the duck like a held one
		// (lab: the next plan unducked and fell, 2 held; duck held from the catch rides 56)
		const bool keepDuck = sw.DuckPose && ride.On && body.P.Ducked && Last.Command + 1 == command && Last.P.Duck;
		const bool inDuck = (pre.Buttons & IN_DUCK) != 0 || keepDuck;
		// a held surf last cmd: a cmd the search or the game refuses gets the keeper presses (SurfKeep) before the ride ends
		const bool keepable = surfHold.Command + 1 == command && body.P.Velocity.z <= RISE_VZ && (eff.Head || (eff.Leg && !surfHold.Head)) && !sw.SurfGlue;
		// the surf glue bind's cmds: Interium's unit budgets only, no clock (it cut head line verifies mid-way: live 12-14 19:15 "none
		// verified" with 1370 units left at 7.5 ms; lab 14 ms clock vs none: airhead 1.0 vs 47.1 %, air 30.9 vs 36.9 %, airslow 57.6 vs 65.7 %)
		struct SearchTime
		{
			explicit SearchTime(double ms) { SearchUntilMs = ms > 0.0 ? AirModel::Clock() + ms : 0.0; }
			~SearchTime() { SearchUntilMs = 0.0; }
		} searchTime(sw.SurfGlue ? 0.0 : keepable ? HOLD_SEARCH_MS : eff.Leg && body.P.Velocity.z <= RISE_VZ ? LEG_SEARCH_MS : SEARCH_MS);
		Result r;
		r.Duck = body.P.Ducked;
		const char* why = nullptr;
		LastSolve = SolveStats{};
		LastLine = SolveLine{};
		const int runs0 = CandRuns;
		const char* glueWhy = nullptr;
		if (sw.SurfGlue)
		{
			const Stopwatch glueClock;
			const bool thin = surfHold.Thin && ThinGlue(pCommand, pBase, w, body, inDuck, r);
			const bool keep = thin || GlueKeep(pCommand, pBase, body, inDuck, r);
			// another ride's cmd (hs / risebug) or the glue's own brake last cmd: the game-judged brake first. Mid-ride the engine search is
			// skipped (lab: no catch mid-ride; live 12-14 19:15 hs ride: 4..10 ms a cmd, never verified = the lag)
			const bool brakeFirst = !keep && (otherRide || glueBrakeCommand + 1 == command);
			bool brake = brakeFirst && GlueBrake(pCommand, pBase, w, body, inDuck, r);
			if (!keep && !brake && otherRide)
			{
				LastSurfGlue = SurfGlueStats{};
				glueWhy = LastSurfGlue.Why = "sg: another ride, brake caught nothing";
			}
			else if (!keep && !brake)
			{
				glueWhy = SurfGluePath(pCommand, w, body, eff, inDuck, r);
				// the engine's pick brakes under 20 u/s this tick (lab: ~4 u/s a tick, the hang came only at the surf's end): the game-judged
				// brake competes, the slower end wins
				const float engineEnd = hypotf(r.Pred.Vx, r.Pred.Vy), s0 = hypotf(body.P.Velocity.x, body.P.Velocity.y);
				if (glueWhy && !brakeFirst)
					brake = GlueBrake(pCommand, pBase, w, body, inDuck, r);
				else if (!glueWhy && !brakeFirst && r.Type == Kind::SurfGlue && r.Parked && engineEnd >= 1.f && engineEnd > s0 - 20.f)
				{
					Result alt = r;
					if (GlueBrake(pCommand, pBase, w, body, inDuck, alt, engineEnd))
					{
						r = alt;
						brake = true;
					}
					else
						r.Work = alt.Work;
				}
			}
			// a line flush in the wall the ride is on: none of the others can stand on it
			const bool late = !keep && !brake && glueWhy && !otherRide && !surfHold.Thin && ThinGlue(pCommand, pBase, w, body, inDuck, r);
			if (brake || late)
				glueWhy = nullptr;
			if (keep || brake || late)
			{
				LastSurfGlue = SurfGlueStats{};
				LastSurfGlue.Why = r.Why;
				LastSurfGlue.Pick = 0;
			}
			GlueJumpAdd(command, body, glueWhy ? glueWhy : (r.Parked ? "type 5" : r.Why));
			const double glueMs = glueClock.Ms();
			const SurfGlueStats& s = LastSurfGlue;
			static ULONGLONG searchLog = 0;
			if (TrickCore::Every(searchLog, 1000))
				MESSAGE_INFO("[surf glue] engine search: %s (rising %d leg %d head %d, gap %.5f, prev %d), %.1f u/s in, %d cands %d kept %d tried, pick %d at %.1f u/s, verify budget left %d, work %d, %.2f ms",
					glueWhy ? glueWhy : "type 5", s.Rising ? 1 : 0, s.Leg ? 1 : 0, s.Head ? 1 : 0, s.Gap, s.Prev ? 1 : 0, s.Speed0, s.Cands, s.Kept, s.Tried, s.Pick, s.PickSpeed, s.BudgetLeft,
					r.Work, glueMs);
		}
		// type 5 ends the search (srch L947-949): no bounce, surf or assist this cmd
		const bool hung = r.Type == Kind::SurfGlue;
		const int glueWork = hung ? 0 : r.Work;
		if (!hung)
		{
			SurfGluePrevOff();
			r = Result{};
			r.Duck = body.P.Ducked;
			if (sw.SurfGlue)
				SearchUntilMs = AirModel::Clock() + HOLD_SEARCH_MS;
		}
		if (otherRide && !hung)
			return RideEnd("another ride kept the cmd");
		if (hung)
			why = nullptr;
		else if (body.P.Velocity.z > RISE_VZ)
		{
			if (eff.AnyBounce())
			{
				live = LiveCheck{};
				live.Cmd = pCommand;
				live.ViewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.ViewAngles.y;
				live.Fwd = body.FwdNow;
				live.Left = body.LeftNow;
				live.InDuck = inDuck;
				live.Budget = BOUNCE_TRIALS;
				live.W = &w;
				live.B = &body;
				BounceGameCheck = GameKeepsBounce;
				why = BouncePath(pCommand, w, body, eff, inDuck, r);
				BounceGameCheck = nullptr;
				live.Cmd = nullptr;
				static ULONGLONG checkLog = 0;
				if (live.Checked && TrickCore::Every(checkLog, 300))
					MESSAGE_INFO("[bounce] game check: %d candidates tried, %d the game does not bounce, %d kept on the game's own bounce%s, now type %d (%s)%s, %.2f ms trials; first refused: %s, game - predicted d %.4f %.4f %.4f, vz %.2f (predicted %.2f), gap %.5f",
						live.Checked, live.Refused, live.GameJudged, live.Out ? ", out of trials" : "", static_cast<int>(r.Type), r.Why ? r.Why : "", r.Head ? " head" : "", trialMs,
						live.FirstWhy ? live.FirstWhy : "none", live.FirstD.x, live.FirstD.y, live.FirstD.z, live.FirstVz, live.FirstPredVz, r.Gap);
			}
			else
				why = "rising";
		}
		// the glue too: a tick it finds no brake for rides on
		else if ((keepable || (sw.SurfGlue && surfHold.Command + 1 == command)) && !surfHold.Head && surfHold.Thin && ThinKeep(pCommand, pBase, w, body, inDuck, r))
			why = nullptr;
		else if (TakeOverCommand == command)
			return RideEnd("the ledge ride keeps its cmd");
		else if (keepable && !surfHold.Head && SurfKeep(pCommand, pBase, w, body, inDuck, r, "a calm hold", -FLT_MAX, true))
			why = nullptr;
		else if (eff.Leg || eff.Head)
		{
			why = SurfPath(pCommand, w, body, eff, inDuck, r);
			// a glide down a wall with no leg line kept the head surf from its lip. A top under the feet keeps it: that glide is what lands
			// the hull on the ledge (lab 12-15, ledge jumps 84 -> 0.8 % without it)
			if (sw.SurfGlue && r.Type == Kind::Surf && !LastLine.HasLeg && WallBeside(w, body) && !ThinAhead(w, body, r))
			{
				r = Result{};
				why = "no leg line, the head surf has the cmd";
			}
		}
		else
			why = "falling, leg surf off";
		r.Work += glueWork;
		const double searchMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		const double searchQueryMs = QueryMs, searchTrialMs = trialMs;
		const int searchQueries = Queries, searchTrials = trials;

		if (follow.Left > 0)
		{
			--follow.Left;
			++follow.K;
			const auto gapAt = [&](const Vector3D& p) { return follow.Gap + follow.Nx * (p.x - follow.From.x) + follow.Ny * (p.y - follow.From.y); };
			LegSurf::Plan coast;
			coast.Yaw0 = coast.Yaw1 = FLT_MIN;
			const TickRec c = SimPlan(w, body, coast);
			const Vector3D d = ownedLast ? body.P.Origin - Last.Pred.Origin : Vector3D(NAN, NAN, NAN);
			MESSAGE_INFO("[leg surf] after catch +%d: start - predicted d %.4f %.4f %.4f, vz %.3f (predicted %.3f), 2D %.3f, gap %.5f, coast dz %.4f gap %.5f vz %.3f, now type %d (%s) %s",
				follow.K, d.x, d.y, d.z, body.P.Velocity.z, ownedLast ? Last.Pred.Vz : NAN, hypotf(body.P.Velocity.x, body.P.Velocity.y), gapAt(body.P.Origin), body.P.Origin.z - c.Origin.z,
				gapAt(c.Origin), c.Vz, static_cast<int>(r.Type), r.Why ? r.Why : "", why ? why : "");
		}

		double assistMs = 0.0;
		// an approach aimed at a bounce the search already found ahead stays as it is
		const bool aimed = body.P.Velocity.z > RISE_VZ && r.Type == Kind::Approach && RiseGap > 0.0;
		if (!hung && !aimed && eff.AssistFov > 0.f && eff.MaxTicks > 0)
		{
			const Stopwatch assistClock;
			Result steer;
			Switches legOnly = eff;
			legOnly.Head = false;
			if (Assist(w, body, legOnly, r, CandRuns != runs0, steer))
				r = steer;
			assistMs = assistClock.Ms();
		}
		if (eff.Leg && !hung && ThinCatch(w, body, pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.ViewAngles.y, inDuck, r))
			why = nullptr;
		else if (eff.Leg && !hung)
			GapAhead(w, body, pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.ViewAngles.y, inDuck, startMs + std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(), r);
		if (r.Type == Kind::None && keepable && !hung)
		{
			const char* after = why ? why : (r.Why && *r.Why ? r.Why : "nothing found");
			if (SurfKeep(pCommand, pBase, w, body, inDuck, r, after))
				why = nullptr;
		}
		const auto seeLine = [&](float feet)
			{
				const float line = body.P.Origin.z - LastLine.LegDz;
				if (LastLine.HasLeg && std::fabs(feet - line) < 0.5f)
					surfHold.Line = line;
			};
		if (keepable)
			seeLine(body.P.Origin.z);
		const bool poseDuck = r.Duck;
		r.Duck = r.Duck || inDuck;

		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		static ULONGLONG slowLog = 0;
		if (ms > 4.0 && TrickCore::Every(slowLog, 1000))
			MESSAGE_INFO("[leg surf] slow cmd: %.2f ms (start %.2f, search %.2f with %d queries %.2f ms + %d trials %.2f ms, assist %.2f with %d queries %.2f ms), work %d, %d cands, %d lookaheads, %d queued, catch in %d",
				ms, startMs, searchMs, searchQueries, searchQueryMs, searchTrials, searchTrialMs, assistMs, Queries - searchQueries, QueryMs - searchQueryMs, r.Work, LastSolve.Cands,
				LastSolve.Evals, LastSolve.Queued, LastSolve.CatchIn);

		if (r.Type == Kind::None)
		{
			const char* reason = why ? why : (r.Why && *r.Why ? r.Why : "nothing found");
			// the surf glue bind: its own reason (the surf path behind it found nothing either)
			if (glueWhy)
				reason = glueWhy;
			Miss(reason);
			return RideEnd(reason);
		}

		// hung at a wall across the ledge: one move straight off the wall, then no ride until the player is clear (SurfLetGo)
		if (r.Type == Kind::Surf && sw.Leg && !sw.SurfGlue && r.LineValid && SurfPinned(command))
		{
			LegSurf::Plan off;
			off.Yaw0 = off.Yaw1 = atan2f(r.Ny, r.Nx) * 57.29578f;
			off.Fwd0 = off.Fwd1 = true;
			off.Duck = (pre.Buttons & IN_DUCK) != 0;
			const float viewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.ViewAngles.y;
			MESSAGE_INFO("%s pinned: %.1f u/s, z %.3f, wall %.3f %.3f, at %.1f %.1f: moved off the wall", Tag, hypotf(body.P.Velocity.x, body.P.Velocity.y), body.P.Origin.z, r.Nx, r.Ny,
				body.P.Origin.x, body.P.Origin.y);
			DropSeed();
			AssistReject();
			if (WritePlan(pCommand, off, viewYaw, body.FwdNow, body.LeftNow))
			{
				owns = LegSurfActive = true;
				Last.Valid = true;
				Last.Command = command;
				Last.Type = Kind::None;
				Last.Head = false;
				Last.Forced = false;
				Last.P = off;
				Last.Forward = body.FwdNow;
				Last.Left = body.LeftNow;
				KeepView(pBase, pCommand, viewYaw);
			}
			return RideEnd("pinned at a wall across the ledge");
		}

		// keep check: the plan in the cmd, one tick of the game's movement, compared with the prediction
		const float viewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.ViewAngles.y;
		TrickCore::CommandSave save;
		if (!save.Save(pCommand, viewYaw))
			return RideEnd("no command");
		const CommandRecord record = Record;

		LegSurf::Plan plan;
		After a;
		bool exact = false;
		const char* reject = nullptr;
		const auto check = [&]()
			{
				plan = r.P;
				plan.Duck = r.Duck;
				exact = false;
				a = After{};
				if (!WritePlan(pCommand, plan, viewYaw, body.FwdNow, body.LeftNow))
					reject = "kept check: plan not writable";
				else if (!Trial(pCommand, a))
					reject = "kept check: no trial";
				else if (a.Ground)
					reject = "kept check: plan lands (jumpbug / bhop get the cmd)"; // owning it skips jb + bhop in Movement::Run
				else
					reject = KeepRule(r, a, exact, poseDuck);
			};
		check();
		// held last cmd, and this plan is refused, falls a whole gravity tick or holds with a short life (the model): the keeper first, else the
		// plan as it was
		const bool falls = !reject && !(a.Velocity.z > -9.5f);
		Keep::Pick own;
		bool stops = false, drops = false;
		const bool sameWall = !surfHold.Head && !r.Head && (!r.LineValid || r.Nx * surfHold.Nx + r.Ny * surfHold.Ny > 0.999f);
		if (!reject && !falls && keepable && !hung && r.Why != KEEPER_WHY && r.Why != THIN_WHY && sameWall && plan.Duck == body.P.Ducked)
		{
			Body at;
			int sims = 0;
			SimPlan(w, body, plan, &at);
			const Keep::Frame f(w, body, plan.Duck);
			const double until = AirModel::Clock() + 1.0;
			own = Keep::Rate(w, f, plan, body, at, sims, until);
			// out of time: not known to be short
			if (AirModel::Clock() >= until)
				own.Life = Keep::LIFE_OK;
			drops = body.P.Origin.z >= f.Low && own.Z < f.Low;
			stops = f.Along(body) > Keep::SLOW && f.Along(at) < 0.6f * f.Along(body);
		}
		const bool shortPlan = own.Ticks > 0 && (stops || drops || own.Life < Keep::LIFE_OK);
		if ((reject || falls || shortPlan) && keepable && !hung && r.Why != KEEPER_WHY && r.Why != THIN_WHY)
		{
			const Result planned = r;
			const char* first = reject;
			save.Restore(pCommand);
			Record = record;
			Result kept = r;
			bool keeperTook = false;
			if (SurfKeep(pCommand, pBase, w, body, inDuck, kept, first ? first : falls ? "the plan falls" : stops ? "a plan that stops" : "a short plan", shortPlan && !stops ? own.Score + 4.f : -FLT_MAX))
			{
				r = kept;
				check();
				keeperTook = !reject;
			}
			// the keeper did not take the tick: the planned cmd goes back in (a refused one is refused again, the ride ends as before)
			if (!keeperTook)
			{
				save.Restore(pCommand);
				Record = record;
				r = planned;
				check();
			}
		}

		if (hung)
		{
			glueJump.Kept += !reject;
			glueJump.Refused += reject != nullptr;
			if (reject)
				glueJump.Refusal = reject;
		}
		if (reject)
		{
			save.Restore(pCommand);
			Record = record;
			// top RejectReset: u16 0x1b8 = 0 (seed and the surf glue prev)
			DropSeed();
			SurfGluePrevOff();
			AssistReject();
			static ULONGLONG rejectLog = 0, hangRejectLog = 0;
			if (TrickCore::Every(rejectLog, 250))
			{
				MESSAGE_INFO("[leg surf] %s: type %d (%s), live - predicted d %.4f %.4f %.4f, vz %.3f (predicted %.3f), ground %d/%d, ducked %d/%d, gap %.5f", reject,
					static_cast<int>(r.Type), r.Why, a.Origin.x - r.Pred.Origin.x, a.Origin.y - r.Pred.Origin.y, a.Origin.z - r.Pred.Origin.z, a.Velocity.z, r.Pred.Vz,
					a.Ground ? 1 : 0, r.Pred.Ended ? 1 : 0, a.Ducked ? 1 : 0, r.Duck ? 1 : 0, r.Gap);
			}
			if (hung && TrickCore::Every(hangRejectLog, 250))
			{
				MESSAGE_INFO("[surf glue] engine %s: live 2D %.3f predicted %.3f, live - predicted d %.4f %.4f %.4f, vz %.3f (predicted %.3f), z %.4f, gap %.5f", reject,
					hypotf(a.Velocity.x, a.Velocity.y), hypotf(r.Pred.Vx, r.Pred.Vy), a.Origin.x - r.Pred.Origin.x, a.Origin.y - r.Pred.Origin.y, a.Origin.z - r.Pred.Origin.z,
					a.Velocity.z, r.Pred.Vz, body.P.Origin.z, r.Gap);
			}
			Miss(reject);
			return RideEnd(reject);
		}

		owns = LegSurfActive = true;
		glueBrakeCommand = hung && r.Why == GLUE_BRAKE_WHY ? command : 0;
		// the game's own tick ended stopped on the glue's line: the next cmd starts with the keeper
		if (hung && r.Parked && r.LineValid && hypotf(a.Velocity.x, a.Velocity.y) < 1.f && (a.Velocity.z == 0.f || a.Origin.z == body.P.Origin.z))
		{
			glueHold.Command = command;
			glueHold.Nx = r.Nx;
			glueHold.Ny = r.Ny;
			glueHold.Gap = r.Gap;
			glueHold.Head = r.Head;
		}
		// a glue bind cmd of a hang that held z on a line: the keeper tries it first next cmd (before the hang: the search brakes)
		if (sw.SurfGlue && r.LineValid && a.Origin.z == body.P.Origin.z && (hang.On || (hung && r.Parked)))
		{
			if (glueHold.RingCommand + 1 != command)
				glueHold.Count = glueHold.Next = glueHold.Replayed = 0;
			glueHold.RingCommand = command;
			const float end = hypotf(a.Velocity.x, a.Velocity.y);
			int same = -1;
			for (int j = 0; j < glueHold.Count && same < 0; ++j)
				if (SamePlan(glueHold.Ring[j].P, plan))
					same = j;
			if (same >= 0)
				glueHold.Ring[same].End = (std::max)(glueHold.Ring[same].End, end);
			else
			{
				glueHold.Ring[glueHold.Next] = { plan, end, r.Nx, r.Ny, r.Gap, r.Head };
				glueHold.Next = (glueHold.Next + 1) % 4;
				glueHold.Count = (std::min)(glueHold.Count + 1, 4);
			}
		}
		Last.Valid = true;
		Last.Command = command;
		// the pre-lip brake is no hit (indicators / detections read LegSurfHitType)
		Last.Type = r.Type == Kind::SurfGlue && !r.Parked ? Kind::None : r.Type;
		// a hit = the game held z or reset vz this cmd; a commit / steer cmd just falls one gravity tick (-12.5), at the apex too
		if (Last.Type == Kind::Surf && !(a.Origin.z == body.P.Origin.z || a.Velocity.z > body.P.Velocity.z - 9.5f))
			Last.Type = Kind::None;
		if (hung && r.Why == THIN_GLUE_WHY)
		{
			if (!surfHold.Thin)
				surfHold.ThinLine = thinGlueLine;
			surfHold.Thin = true;
			surfHold.Command = command;
		}
		// the game held this cmd on a known wall: the next cmd may keep it with SurfKeep (the wall of the last hold when this plan has none)
		if (!hung && Last.Type == Kind::Surf && a.Velocity.z > -9.5f && (r.LineValid || keepable))
		{
			if (r.Why == THIN_CATCH_WHY)
			{
				surfHold.Thin = thinCatchLine < 1e6f || thinCatchFlat;
				surfHold.Flat = thinCatchFlat;
				surfHold.ThinLine = thinCatchLine;
				surfHold.Cut = 0;
			}
			else if (r.Why != THIN_WHY)
				surfHold.Thin = surfHold.Flat = false;
			if (!keepable)
			{
				surfHold.Kept = 0;
				surfHold.Line = FLT_MAX;
			}
			if (r.LineValid)
			{
				if (r.Nx * surfHold.Nx + r.Ny * surfHold.Ny < 0.999f)
					surfHold.Line = FLT_MAX;
				surfHold.Nx = r.Nx;
				surfHold.Ny = r.Ny;
				surfHold.D = r.Gap - (r.Nx * body.P.Origin.x + r.Ny * body.P.Origin.y);
				surfHold.Head = r.Head;
			}
			seeLine(a.Origin.z);
			surfHold.Command = command;
		}
		LegSurfRideCommand = command;
		Last.Head = r.Head;
		Last.P = plan;
		Last.Forward = body.FwdNow;
		Last.Left = body.LeftNow;
		KeepView(pBase, pCommand, viewYaw);
		Last.Pred = r.Pred;
		Last.Forced = r.Type == Kind::Surf && sw.SurfGlue && !(r.Head ? sw.Head : sw.Leg);
		RideAdd(r, body, a, exact, ms, why);
		const bool hangStart = hung && !hang.On;
		HangAdd(r, body, a, ms);

		static ULONGLONG looseLog = 0;
		if (!exact && TrickCore::Every(looseLog, 1000))
			MESSAGE_INFO("[leg surf] kept on tolerance: type %d (%s), live - predicted d %.5f %.5f %.5f, v %.4f %.4f %.4f, keep trial %d %.2f ms", static_cast<int>(r.Type), r.Why,
				a.Origin.x - r.Pred.Origin.x, a.Origin.y - r.Pred.Origin.y, a.Origin.z - r.Pred.Origin.z, a.Velocity.x - r.Pred.Vx, a.Velocity.y - r.Pred.Vy, a.Velocity.z - r.Pred.Vz,
				trials, trialMs);

		// a catch or hold this cmd (vz reset near the hold value) or a hang's first: the next 3 cmds tell whether the game keeps it
		const bool caught = r.Type == Kind::Surf && r.Pred.Vz > -9.5f && body.P.Velocity.z <= -9.5f + 3.f;
		if ((caught || hangStart) && r.LineValid)
		{
			follow = Follow{};
			follow.Left = 3;
			follow.Nx = r.Nx;
			follow.Ny = r.Ny;
			follow.Gap = r.Gap;
			follow.From = body.P.Origin;
			if (caught)
				MESSAGE_INFO("%s catch kept (%s%s): z %.4f -> %.4f predicted, vz %.3f -> %.3f, gap %.5f -> %.5f, live z %.4f vz %.3f", Tag, r.Why, r.Head ? ", head" : "", body.P.Origin.z, r.Pred.Origin.z,
					body.P.Velocity.z, r.Pred.Vz, r.Gap, r.Gap + r.Nx * (r.Pred.Origin.x - body.P.Origin.x) + r.Ny * (r.Pred.Origin.y - body.P.Origin.y), a.Origin.z, a.Velocity.z);
		}
	}

	// ---- speed guard: Interium drops every plan that halves the slide speed and looks ahead with the rest (E 2.4, 2.7). The ledge ride's
	// own picks and the fallbacks had no such rule: at a joint of two blocks flush in the wall (a step inside the 1/32 skin, a post) the box
	// stopped dead and hung there. So the cmd as written runs once in the game, then AHEAD ticks of coast: a stop on the way = step out of
	// the wall, as late as it still gets past. A wall nothing gets past (a real corner) changes nothing ----
	namespace
	{
		using namespace LegSurf;

		struct SeamGuard
		{
			static constexpr float MIN_SPEED = 60.f, LOST = 48.f, KEEP = 0.85f, PAST = 0.5f;
			static constexpr int AHEAD = 4;
			static constexpr double ESCAPE_MS = 1.5;

			const World& W;
			World Level;         // no gravity: a held ride stays at its height
			float X, Y, Speed;   // the way, flat
			Vector3D From;
			double Until = 0.0;
			int Sims = 0;

			SeamGuard(const World& w, const Body& b) : W(w), Level(w), From(b.P.Origin)
			{
				Level.Rules.Gravity = 0.f;
				Speed = hypotf(b.P.Velocity.x, b.P.Velocity.y);
				X = b.P.Velocity.x / Speed;
				Y = b.P.Velocity.y / Speed;
			}

			float Along(const Vector3D& o) const { return (o.x - From.x) * X + (o.y - From.y) * Y; }
			// vz: the fall it had. A slide up a ramp's edge trades flat speed for the climb, that is no stop
			bool Lost(const Vector3D& v, float vz) const
			{
				const float s = hypotf(v.x, v.y);
				return s < 0.65f * Speed && Speed - s > LOST && !(v.z - vz > 3.f && std::fabs(v.z) > 9.5f);
			}

			// ticks of coast until the box is stopped (1..AHEAD, 0 = none), where that is and the box a tick before
			int Stop(Body b, float& at, Body& before)
			{
				const float vz = b.P.Velocity.z;
				const bool held = b.P.Velocity.z > -9.5f && b.P.Velocity.z < 5.f;
				if (held)
					b.P.Velocity.z = 0.f;
				// one sweep first: nothing there, nothing to run
				CGameTrace tr{};
				const Vector3D to(b.P.Origin.x + b.P.Velocity.x * TICK * AHEAD, b.P.Origin.y + b.P.Velocity.y * TICK * AHEAD,
					b.P.Origin.z + (held ? 0.f : (b.P.Velocity.z - W.Rules.Gravity * TICK * AHEAD * 0.5f) * TICK * AHEAD));
				const Vector3D maxs(W.Rules.Maxs.x, W.Rules.Maxs.y, b.P.Ducked ? 54.f : W.Rules.Maxs.z);
				if (TraceHull(W, b.P.Origin, to, W.Rules.Mins, maxs, tr) && !TrickCore::StartSolid(tr) && tr.Fraction == 1.f)
					return 0;
				const LegSurf::Plan coast;
				for (int k = 1; k <= AHEAD; ++k)
				{
					Body end;
					++Sims;
					const TickRec r = SimPlan(held ? Level : W, b, coast, &end);
					if (!r.Ok || r.Ended)
						return 0;
					if (Lost(end.P.Velocity, b.P.Velocity.z))
					{
						at = Along(end.P.Origin);
						before = b;
						before.P.Velocity.z = held ? vz : b.P.Velocity.z;
						return k;
					}
					b = end;
				}
				return 0;
			}

			// the tick that meets the joint, cut in two: the second sweep starts past the touch the first one ends on, so it gets by AND still
			// holds where no whole tick does (lab 12-18: 14 % of random cuts, 0 of 40000 whole ticks). Best = one the next coast holds too
			bool Thread(const Body& b, LegSurf::Plan& out)
			{
				if (!(b.P.Velocity.z > -9.5f && b.P.Velocity.z < 5.f))
					return false;
				const float way = atan2f(b.P.Velocity.y, b.P.Velocity.x) * 57.29578f;
				const LegSurf::Plan coast;
				bool found = false;
				for (float yaw : { 0.f, 155.f, -155.f, 105.f, -105.f })
					for (int cut = 8; cut <= 60; cut += 4)
					{
						if (AirModel::Clock() > Until)
							return found;
						LegSurf::Plan p;
						p.Type = 2;
						p.N = cut;
						p.Yaw0 = p.Yaw1 = way + yaw;
						p.Fwd1 = true;
						Body end;
						++Sims;
						const TickRec r = SimPlan(W, b, p, &end);
						if (!r.Ok || r.Ended || !(r.Vz > -9.5f) || r.Vz > 5.f || hypotf(r.Vx, r.Vy) < KEEP * Speed)
							continue;
						++Sims;
						const TickRec q = SimPlan(W, end, coast);
						const bool on = q.Ok && !q.Ended && q.Vz > -9.5f && hypotf(q.Vx, q.Vy) >= KEEP * Speed;
						if (on || !found)
							out = p;
						found = true;
						if (on)
							return true;
					}
				return found;
			}

			// a first tick from which the box gets PAST `at` with its speed: the fewest ticks steered out, the latest start in the tick
			bool Escape(const Body& b, float at, LegSurf::Plan& out)
			{
				const int ticks = (std::max)(1, static_cast<int>(std::ceil((at + PAST - Along(b.P.Origin)) / (KEEP * Speed * TICK)))) + 1;
				for (int n = 0; n <= ticks; ++n)
					for (float side : { 1.f, -1.f })
						for (int cut : { 32, 0 })
						{
							if (n == 0 && (side < 0.f || cut == 0))
								continue;
							if (AirModel::Clock() > Until)
								return false;
							Body s = b;
							LegSurf::Plan first;
							for (int k = 0; k < ticks; ++k)
							{
								LegSurf::Plan p;
								if (k < n)
								{
									const float yaw = atan2f(s.P.Velocity.y, s.P.Velocity.x) * 57.29578f + 90.f * side;
									p.Type = k == 0 && cut > 0 ? 2 : 1;
									p.N = cut;
									p.Yaw0 = p.Yaw1 = yaw;
									p.Fwd0 = p.Type == 1;
									p.Fwd1 = true;
								}
								if (k == 0)
									first = p;
								Body end;
								++Sims;
								const TickRec r = SimPlan(W, s, p, &end);
								if (!r.Ok || hypotf(end.P.Velocity.x, end.P.Velocity.y) < KEEP * Speed)
									break;
								if (Along(end.P.Origin) > at + PAST)
								{
									out = first;
									return true;
								}
								if (r.Ended)
									break;
								s = end;
							}
						}
				return false;
			}
		};

		Vector3D guardCorner;        // where nothing got past
		uint32_t guardCornerAt = 0;
		uint32_t guardOutAt = 0;     // last cmd that stepped out of the wall
	}

	bool LegSurfSeamGuard(CUserCmd* pCommand, const PreState& pre, bool owned)
	{
		// a step out under way goes on, whoever has the cmd: the ride or the held keys moved the box straight back in front of the post
		// (lab 12-18: wall x -384, 237 -> 3 u/s, 3 ticks sooner)
		const bool goesOn = pCommand && guardOutAt != 0 && guardOutAt + 1 == pCommand->CommandNumber;
		if (!owned && !goesOn)
			return false;
		CBaseUserCmdPB* pBase = pCommand ? pCommand->CSGOUserCmd.BaseUserCmd : nullptr;
		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		const uintptr_t services = pPawn ? Read<uintptr_t>(reinterpret_cast<uintptr_t>(pPawn), Field("C_BasePlayerPawn", "m_pMovementServices"), 0) : 0;
		World w;
		Body body;
		After at, own;
		float remainder = 0.f;
		if (!pBase || !services || !BuildWorld(reinterpret_cast<uintptr_t>(pPawn), services, w) || !BodyFromPre(pre, static_cast<int>(pre.TickBase), body) || !Start(pCommand, at, remainder))
			return false;
		const uint32_t command = pCommand->CommandNumber;
		// a bounce the search took is judged by its own rules
		if (Last.Valid && Last.Command == command && Last.Type == Kind::Bounce)
			return false;
		const auto put = [&](const After& a)
			{
				body.P.Origin = a.Origin;
				body.P.Velocity = NetVelocity(w, a.Velocity);
				body.P.OnGround = a.Ground;
				body.P.Ducked = a.Ducked;
				body.P.ApexPending = a.Apex;
				body.Walk = a.Walk;
			};
		put(at);
		w.Times = startTimes;
		w.Times.Shift = startTimes.LiveTick - body.Tick;
		body.P.Remainder = std::isfinite(remainder) ? remainder : 0.f;
		if (at.Ground || !at.Walk || hypotf(at.Velocity.x, at.Velocity.y) < SeamGuard::MIN_SPEED || !Trial(pCommand, own) || own.Ground || own.Ducked != at.Ducked)
			return false;

		const Body from = body;
		SeamGuard g(w, from);
		const bool stopped = g.Lost(own.Velocity, from.P.Velocity.z);
		const bool holds = own.Velocity.z > -9.5f && own.Velocity.z < 5.f;
		// on the way down the next stop may be the catch (lab 12-18: ramp edges held 51 of 479 with it, 77 without)
		if (!stopped && !holds && !goesOn)
			return false;
		put(own);
		body.P.Remainder = 0.f;
		++body.Tick;
		float stop = 0.f;
		Body before = from;
		const int in = stopped ? 0 : g.Stop(body, stop, before);
		if (stopped)
			stop = g.Along(own.Origin);
		else if (in == 0)
			return false;
		if (guardCornerAt != 0 && command - guardCornerAt < 64 && hypotf(g.From.x + g.X * stop - guardCorner.x, g.From.y + g.Y * stop - guardCorner.y) < 2.f)
			return false;

		LegSurf::Plan plan;
		g.Until = AirModel::Clock() + SeamGuard::ESCAPE_MS;
		const bool threads = g.Thread(before, plan);
		bool late = AirModel::Clock() > g.Until;
		g.Until = AirModel::Clock() + SeamGuard::ESCAPE_MS;
		// a later cmd can still do it (or there was no time to tell): this one stays the ride's
		if (!stopped && !goesOn && (threads || late || g.Escape(body, stop, plan) || AirModel::Clock() > g.Until))
			return false;
		g.Until = AirModel::Clock() + SeamGuard::ESCAPE_MS;
		const bool found = threads || g.Escape(from, stop, plan);
		late = late || AirModel::Clock() > g.Until;
		if (!found && !late)
		{
			guardCorner = g.From + Vector3D(g.X * stop, g.Y * stop, 0.f);
			guardCornerAt = command;
		}
		if (!found)
			return false;

		const float viewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.ViewAngles.y;
		TrickCore::CommandSave save;
		if (!save.Save(pCommand, viewYaw))
			return false;
		const CommandRecord record = Record;
		plan.Duck = from.P.Ducked && (pCommand->ButtonState.Value & IN_DUCK) != 0;
		After a;
		const bool good = WritePlan(pCommand, plan, viewYaw, from.FwdNow, from.LeftNow) && Trial(pCommand, a) && (stopped || !a.Ground) && !g.Lost(a.Velocity, from.P.Velocity.z);
		static ULONGLONG guardLog = 0;
		if (TrickCore::Every(guardLog, 100))
			MESSAGE_INFO("[ps] speed guard: the box stops %s at %.2f %.2f (%.0f u/s, z %.3f), %s past it%s, %d sims", stopped ? "this cmd" : "ahead", g.From.x + g.X * stop, g.From.y + g.Y * stop,
				g.Speed, from.P.Origin.z, threads ? "a cut tick gets" : plan.Type == 2 ? "half a tick out gets" : plan.Fwd0 ? "a tick out gets" : "coast gets", good ? "" : ", not in the game", g.Sims);
		if (!good)
		{
			save.Restore(pCommand);
			Record = record;
			return false;
		}
		guardOutAt = threads ? 0 : command;
		DropSeed();
		AssistReject();
		if (!(a.Velocity.z > -9.5f))
			surfHold.Command = 0;
		Last.Valid = true;
		Last.Command = command;
		Last.Type = Kind::None;
		Last.Head = Last.Forced = false;
		Last.P = plan;
		Last.Forward = from.FwdNow;
		Last.Left = from.LeftNow;
		KeepView(pBase, pCommand, viewYaw);
		return true;
	}

	bool LegSurfWrite(CUserCmd* pCommand)
	{
		using namespace LegSurf;
		CBaseUserCmdPB* pBase = pCommand ? pCommand->CSGOUserCmd.BaseUserCmd : nullptr;
		if (!pBase || !Last.Valid || Last.Command != pCommand->CommandNumber)
			return false;
		// A later pass carries the mouse moved since the first: view, pitch and walk go out as the kept check's trial ran them, as
		// WriteHeadSurf does (12-13: the yaw seam flipped step yaws by 360, a pitch move turns the wish direction)
		if (pBase->ViewAngles && std::isfinite(Last.ViewPitch))
		{
			*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pBase->ViewAngles) + 0x10) |= 1;
			pBase->ViewAngles->Angle.x = Last.ViewPitch;
		}
		if (!WritePlan(pCommand, Last.P, Last.ViewYaw, Last.Forward, Last.Left))
			return false;
		constexpr uint64_t FIRST = IN_SPRINT;
		pCommand->ButtonState.Value = (pCommand->ButtonState.Value & ~FIRST) | (Last.FirstButtons[0] & FIRST);
		pCommand->ButtonState.ValueChanged = (pCommand->ButtonState.ValueChanged & ~FIRST) | (Last.FirstButtons[1] & FIRST);
		pCommand->ButtonState.ValueScroll = (pCommand->ButtonState.ValueScroll & ~FIRST) | (Last.FirstButtons[2] & FIRST);
		TrickCore::SyncButtons(pCommand);
		MoveRebuiltCommand = pCommand->CommandNumber;
		return true;
	}
}
