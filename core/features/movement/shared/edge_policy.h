#pragma once

// What the risebug does on a wall edge, one command at a time. Nothing of the
// game in here: the caller says where the player is, which edges there are and runs a move for it, so the same code can be
// (and was) tried offline against the game's trace on a whole map.

#include <cstdint>
#include <vector>

namespace EdgePolicy
{
	struct Vec
	{
		float x = 0.f, y = 0.f, z = 0.f;
	};

	// a slanted edge with the triangle above it
	struct Rail
	{
		Vec Dir;               // up along the edge
		Vec Out;               // in the wall, out of the triangle (down and forward)
		float Length = 0.f;
		double Inside = 0.0;   // how far the hull's corner is inside the triangle (below 0: not there yet, the jump brings it)
		double Position = 0.0; // the corner along the edge
		double From = 0.0;     // where around there the edge carries (along it)
		double To = 0.0;
		int Id = 0;            // the caller's
	};

	// a direction to accelerate into (unit, flat), or none
	struct Move
	{
		double X = 0.0, Y = 0.0;
		bool Push = false;
	};

	// where a move ends
	struct Outcome
	{
		Vec Origin;
		Vec Velocity;
		double Remainder = 0.0; // what the rounding of z left over (m_flAccumulatedJumpError)
	};

	// runs a move of this command. False: no more of them (out of time).
	using EvaluateFn = bool (*)(void* pContext, const Move& move, Outcome& out);
	// the same move from another start (start.Origin / Velocity / Remainder). False: cannot (no probe, no time).
	using EvaluateAtFn = bool (*)(void* pContext, const Move& move, const Outcome& start, Outcome& out);

	// The trace of a move: the hull from start to end.
	enum class Met
	{
		Nothing,
		Plane,
		Stuck  // it starts in something, or there is no time left
	};

	using TraceFn = Met (*)(void* pContext, const Vec& start, const Vec& end, Vec& normal, float& fraction);

	// surf glue: the pushes that keep a stopped hull dead still on a level lip. They hang on the last bits of the origin, and a
	// full stop does not move it: what held once holds again. Kept by the caller from command to command.
	struct RestPlans
	{
		Vec Origin;
		Move Moves[6];
		int Count = 0;
		int Known = -1;          // can a hull rest here: -1 not looked at, 0 no, 1 yes
		Move Flips[2][4];        // speed flip: the last pushes that held, by the way the hull went. Mostly they hold again
		int FlipCount[2]{};
	};

	struct Input
	{
		Vec Origin;
		Vec Velocity;
		double NormalX = 0.0, NormalY = 0.0; // out of the wall
		double AlongX = 0.0, AlongY = 0.0;   // the way along it
		double Face = 0.0;                   // normal . origin when the hull touches
		double Gap = 0.0;                    // normal . origin - Face
		double WishSpeed = 30.0;             // the air's wish speed cap
		double Accel = 0.0;                  // the most a half of the command adds now ...
		double AccelFull = 0.0;              // ... and with a surface friction of 1
		double HalfFall = 6.25;              // gravity of half a command
		double Remainder = 0.0;              // the rounding of z so far (m_flAccumulatedJumpError)
		uint32_t Seed = 0;                   // the command's number
		int MaxTries = 400;
		TraceFn Trace = nullptr;             // looks whether the command after this one can catch
		double KeepSpeed = 0.0;              // a catch that leaves less than this part of the speed along is none
		bool PreserveProgress = false; // head surf opts in, the risebug keeps its policy
		bool AllowEndBrake = true;
		bool Brake = false;                  // surf glue (head surf): the push against the travel first, the slowest end wins
		RestPlans* Rest = nullptr;           // set (surf glue): full stops the next commands can keep come first
		double Offset = 0.0;                 // Brake: how far along the stop the hull is, steered back to 0
		double HoldCeil = 0.0;               // > 0 (head surf): a hold / catch ending farther off the wall than this costs, and is pulled back
		EvaluateAtFn EvaluateAt = nullptr;   // set (head surf): a catch is run again from starts 1 ulp off, one that drops there costs
		bool Head = false;                   // head surf: catches / holds nearer the face than head_policy::GAP_FLOOR lose
		EvaluateAtFn NextAt = nullptr;       // set (head surf): the next command's move from another start; a level edge the next
		                                     // command passes is approached at a gap from which that command catches
		EvaluateAtFn RestAt = nullptr;       // set with a range (risebug): the server's z rest is Remainder + RestLow .. RestHigh. A catch that
		double RestLow = 0.0, RestHigh = 0.0; // ends elsewhere for some of it, or leaves the next command's z rounding open, costs
		std::vector<Rail> Rails;            // those that go up the Along way, by Inside
	};

	enum class Kind
	{
		None,  // nothing to do with an edge
		Creep, // closer to the wall
		Catch, // up along an edge
		Hold   // at the wall, for the next command
	};

	struct Output
	{
		Kind What = Kind::None;
		bool ProgressLost = false, EndpointStop = false, EndpointBraking = false;
		bool Rest = false;      // a full stop that can be kept
		EdgePolicy::Move Move;
		Outcome Result;
		int Rail = -1;          // index in Input::Rails
		int Tries = 0;
		int Catches = 0;        // tries that caught
		double Step = 0.0;      // what a command goes across the edge
		double InsideAfter = 0.0;
		double Value = 0.0;     // what the plan expects of the next commands, and of the best it knows of
		double Ideal = 0.0;
		bool Missed = false;    // could pass the edge, no try caught
		int Ahead = -1;         // of the next command's approaches, how many give the edge (-1: it does not pass it)
		int AheadTried = 0;
		int Fragile = 0;        // catches that dropped from a start 1 ulp off
		int Robust = 0;         // catches checked that held from all of them
		int FragileMask = -1;   // the picked catch: bit 0/1 origin -/+, 2/3 velocity -/+, 4/5 remainder -/+ dropped (-1: not checked)
		int Next = 0;           // the next command passes a level edge: 1 its catch known from this move, 2 the move aimed at another gap
		                        // for it, -1 none found (the move kept), 0 not looked at
		double NextGap = 0.0;   // the gap the next command starts at
		int NextTries = 0;
		EdgePolicy::Move NextMove; // Next 1 / 2: the next command's catch and where it ends
		Outcome NextEnd;
	};

	Output Decide(const Input& in, EvaluateFn evaluate, void* pContext);

	// Falling from here onto a level edge: whether the command that passes it can catch, and in how many commands that is.
	bool LevelPhase(double inside, double velocityZ, double halfFall, double accel, int& commands);

	// Surf glue, speed flip: how far along the wall speed of an end is from where the next move stands still (in.Rest set)
	double FlipMiss(const Input& in, const Outcome& outcome);

	// 64ths of the command to push the other way first for it to end there (below 1: none)
	double FlipFirst(const Input& in);

	// the push that changes the speed across the wall by `target` (> 0 toward it) and goes along by `side`
	bool PushFor(const Input& in, double side, double target, Move& move);

	// The last piece (`part` of the tick, `piece` = the input at its start, its acceleration and fall) after a first piece the other way:
	// the push back along the wall that keeps the lip and ends nearest the flip speed
	bool FlipPiece(const Input& in, const Input& piece, double part, double inside, int tries, EvaluateFn evaluate, void* pContext, Move& move, Outcome& end);

	// the same far off: no command catches there at all
	bool HopelessPhase(double inside, double velocityZ, double halfFall, double accel);

	// Head surf: approach `index` of a command's first piece (`part` of the tick, `piece` = the input with that part's acceleration)
	// that falls `reach` times the corner's height over a level edge.
	bool PieceApproach(const Input& piece, double part, double reach, int index, Move& move);

	constexpr double HOLD_GAP = 0.0279;  // a straight approach does not come nearer than 0.02734 (7/8 of the trace's 1/32)
	constexpr double WINDOW = 0.0312;    // inside the trace's 1/32
	constexpr double TICK = 0.015625;
	constexpr double REACH = 8.0;        // from farther away the edges are not for this command
}
