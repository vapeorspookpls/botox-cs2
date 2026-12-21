#pragma once
#include "../shared/trick_plan.h"

namespace RiseBugCore
{
	// what is taken back when a later pass goes over the same cmd
	struct RunState
	{
		bool Locked = false;
		float NormalX = 0.f;
		float NormalY = 0.f;
		float Side = 1.f;                 // which way along the wall
		float StartZ = 0.f;
		bool Rising = false;              // the last command rose
		bool Holding = false;             // the last command held on the face
		int Commands = 0;                 // locked commands
		int Planned = 0;                  // planned rises
		int Idle = 0;
		bool HaveApproach = false;        // the last rise had an approach (not the push into a leaning face)
		double Approach = 0.0;
		float Cut = 0.f;
		int LiveTicks = 0;                // ticks the player really rises
		float LiveSum = 0.f;
		bool LivePlanned = false;
		float Peak = 0.f;
		bool Hit = false;
		bool HaveLast = false;
		uint32_t LastProcessed = 0;
		Vector3D LastOrigin;
		Vector3D LastVelocity;
		bool LastDucked = false;
		bool PlannedCommand = false;
		int EdgeTicks = 0;                // commands in a row an edge carried
		double Face = NAN;                // and the wall's, where the hull's middle touches it
	};

	struct RiseBugState
	{
		bool Active = false;
		RunState Run;
		RunState Copy;
		int64_t CopyCommand = -1;
		TrickCore::MovePlan Move;
		float Cut = 0.f;
		float ViewYaw = 0.f;              // the cmd's own yaw
		float StartForward = 0.f;
		float StartLeft = 0.f;
		uint32_t Command = 0;             // the cmd the plan is in (written again on every later pass)
		uint32_t SentCommand = 0;         // the first pass wrote it, with this view and these buttons (value / changed / scroll)
		Vector3D SentView;
		uint64_t SentButtons[3] = {};

		// what the plan was tried with and what came out
		TrickCore::TrialResult Tested;
		float TestedYaw = 0.f;
		uint64_t TestedButtons = 0;
		int TestedSteps = 0;
		uint32_t ExpectedCommand = 0;
		bool OnRail = false;              // an edge's command: the last bits of it matter
		bool Rechecking = false;

		// the picture
		Vector3D Feet;
		float CentreZ = 0.f;
		float WallX = 0.f;
		float WallY = 0.f;
		float NormalX = 0.f;
		float NormalY = 0.f;
		Vector3D Velocity;
		float HalfX = 16.f;
		float HalfY = 16.f;
		float StartFeetZ = 0.f;
		bool ShownPlanned = false;
		bool ShownHit = false;
		ULONGLONG DrawUntil = 0;
	};

	// one climb along edges, told when it is over
	struct EdgeClimb
	{
		bool Active = false;
		float StartZ = 0.f;
		float HighestZ = 0.f;
		int Commands = 0;
		int Catches = 0;
		int Holds = 0;
		int Misses = 0;
		int SinceCatch = 0;
		int Tries = 0;
		int MostTries = 0;
		double Ms = 0.0;
		double MostMs = 0.0;
		int Mismatches = 0;               // the command did not do what the probe said
		int Refused = 0;                  // the probe could not be used
		const char* RefusedWhy = "";
		bool Standing = true;
		// the last command on it
		float LastZ = 0.f;
		double Inside = 0.0;
		double Step = 0.0;
		double Position = 0.0;
		double From = 0.0;
		double To = 0.0;
		float Length = 0.f;
		float Slope = 0.f;
		int Triangle = 0;
		bool LastMissed = false;
		int LastTries = 0;
		double Face = NAN;
		int Ahead = -1;                   // what the last command's look ahead found
		int AheadTried = 0;
		int AheadKind = 0;
		int Rescued = 0;                  // misses a cut tick took
		int OtherPlanes = 0;              // the trace next to the wall gave another plane than its face
		int Rechecked = 0;                // the cmd went out with another view than it was tried with: tried again ...
		int Replanned = 0;                // ... and searched again, it no longer did the same
		int Differed = 0;                 // the player ended elsewhere than tried
	};

	extern EdgeClimb Climb;
	extern RiseBugState State;
	extern bool Announced;
}
