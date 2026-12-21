#include "edge_policy.h"
#include "../../prediction/exact_start.h"
#include "../head_surf/head_policy.h"

#include <algorithm>
#include <cmath>


namespace
{
	using namespace EdgePolicy;

	constexpr double HALF_PI = 1.5707963267948966;
	constexpr double SAME_ACROSS = 0.03;     // a command that went along the edge moved less than this across it
	// With a level edge's plane the move goes on 1/32 further into the wall (TryPlayerMove's nudge) and has to meet the face
	// there before it passes the edge, else it falls through: the approach has to be within a 1/32 of the longest one.
	constexpr double NUDGE = 0.031;

	constexpr double LEVEL = 0.01;
	constexpr double NEARLY = 0.2;

	// the longest approach of a command is what a key gives; the corner passes a level edge for as long as the hull needs to the
	// face, which is gap / approach of the command at most (less the nudge)
	double LeastPart(double accel)
	{
		return HOLD_GAP / (accel * 0.97 * TICK + NUDGE);
	}

	constexpr int AHEAD_TRIES = 48;          // approaches of the next command that are traced
	constexpr int AHEAD_ENOUGH = 2;          // of them that have to give the edge
	constexpr int AHEAD_SAFE = 6;            // ... and looked at for one that does not hang on the server's z rest
	constexpr int AHEAD_PLACES = 14;         // other places to hold at
	constexpr double THIN = 0.2;             // ... hardly any
	constexpr double DEAD = 6.0;             // what a place costs none of them does from

	double Dot(const Vec& a, const Vec& b)
	{
		return static_cast<double>(a.x) * b.x + static_cast<double>(a.y) * b.y + static_cast<double>(a.z) * b.z;
	}

	double Frac(double value)
	{
		return value - std::floor(value);
	}

	double Along(const Input& in, const Vec& v)
	{
		return in.AlongX * v.x + in.AlongY * v.y;
	}

	double Closing(const Input& in, const Vec& v)
	{
		return -(in.NormalX * v.x + in.NormalY * v.y);
	}

	double GapOf(const Input& in, const Vec& origin)
	{
		return in.NormalX * origin.x + in.NormalY * origin.y - in.Face;
	}

	// ---- the air's acceleration ----

	double Added(const Input& in, double x, double y)
	{
		const double add = in.WishSpeed - (x * in.Velocity.x + y * in.Velocity.y);
		return (std::min)((std::max)(add, 0.0), in.Accel);
	}

	void WishAt(const Input& in, double side, double angle, bool toward, double& x, double& y)
	{
		const double c = std::cos(angle) * (toward ? -1.0 : 1.0);
		const double s = std::sin(angle) * side;
		x = c * in.NormalX + s * in.AlongX;
		y = c * in.NormalY + s * in.AlongY;
	}

	double GainAt(const Input& in, double side, double angle, bool toward)
	{
		double x, y;
		WishAt(in, side, angle, toward, x, y);
		return std::cos(angle) * Added(in, x, y);
	}

	// the direction that changes the speed across the wall by `target` (> 0: toward it) and pushes along by side
	bool MoveFor(const Input& in, double side, double target, Move& move)
	{
		move.Push = true;

		const double wanted = std::fabs(target);
		if (wanted < 1e-5)
		{
			move.X = in.AlongX * side;
			move.Y = in.AlongY * side;
			return true;
		}

		const bool toward = target > 0.0;
		if (GainAt(in, side, 0.0, toward) < wanted || GainAt(in, side, HALF_PI, toward) > wanted)
			return false;

		// surf glue (thousands a command): the same bisection on the sine
		if (in.Rest)
		{
			const double into = Closing(in, in.Velocity) * (toward ? 1.0 : -1.0), along = Along(in, in.Velocity) * side;
			double less = 0.0, more = 1.0;
			for (int i = 0; i < 40; ++i)
			{
				const double s = 0.5 * (less + more), c = std::sqrt(1.0 - s * s);
				if (c * (std::min)((std::max)(in.WishSpeed - c * into - s * along, 0.0), in.Accel) > wanted)
					less = s;
				else
					more = s;
			}
			const double c = std::sqrt(1.0 - more * more) * (toward ? -1.0 : 1.0), s = more * side;
			move.X = c * in.NormalX + s * in.AlongX;
			move.Y = c * in.NormalY + s * in.AlongY;
			return true;
		}

		double low = 0.0, high = HALF_PI;
		for (int i = 0; i < 40; ++i)
		{
			const double middle = 0.5 * (low + high);
			if (GainAt(in, side, middle, toward) > wanted)
				low = middle;
			else
				high = middle;
		}

		WishAt(in, side, high, toward, move.X, move.Y);
		return true;
	}

	// the velocity a move has when the trace starts (the acceleration's and gravity's first half)
	Vec Moving(const Input& in, const Move& move)
	{
		Vec v = in.Velocity;
		if (move.Push)
		{
			const double add = Added(in, move.X, move.Y);
			v.x = static_cast<float>(v.x + move.X * add);
			v.y = static_cast<float>(v.y + move.Y * add);
		}
		v.z = static_cast<float>(v.z - in.HalfFall);
		return v;
	}

	// ---- the edge ----

	// ---- looking ahead ----
	//
	// A few commands on the edge as the game does them, without the trace: a caught one goes along the edge, the others fall
	// past it. z is rounded to 1/64 in every try of the move and the rest goes into a remainder that the two tries that only
	// hit the planes use up too, so the corner gets off the edge's line by up to 1/128 a command. The plan knows that
	// remainder and picks, of the speeds it can have, those that keep the corner where the next commands catch.

	struct Flight
	{
		double Inside = 0.0;
		double Along = 0.0;
		double Up = 0.0;
		double Remainder = 0.0;
		double Position = 0.0;
	};

	constexpr double GRID = 1.0 / 64.0;
	constexpr double LOST = -20.0;

	double Rounded(double value)
	{
		return std::nearbyint(value / GRID) * GRID;
	}

	struct Plan
	{
		double C = 0.0, S = 0.0;       // the edge: level and up
		double OutAlong = 0.0, OutUp = 0.0;
		double From = 0.0, To = 0.0;
		double WishSpeed = 30.0, AccelFull = 0.0, HalfFall = 6.25;
		double Least = 0.0;            // a level edge: the part of a command's step the corner may be inside at least

		Plan(const Input& in, const Rail& rail)
		{
			C = std::sqrt(static_cast<double>(rail.Dir.x) * rail.Dir.x + static_cast<double>(rail.Dir.y) * rail.Dir.y);
			S = rail.Dir.z;
			OutAlong = std::sqrt(static_cast<double>(rail.Out.x) * rail.Out.x + static_cast<double>(rail.Out.y) * rail.Out.y);
			OutUp = rail.Out.z;
			From = rail.From;
			To = rail.To;
			WishSpeed = in.WishSpeed;
			AccelFull = in.AccelFull;
			HalfFall = in.HalfFall;
			if (std::fabs(rail.Dir.z) < LEVEL)
				Least = LeastPart(in.AccelFull);
		}

		// the speed along a push (-1 .. 1) adds now and after the move
		void Push(const Flight& f, double push, double& now, double& late) const
		{
			now = late = 0.0;
			if (push == 0.0)
				return;

			const double most = AccelFull * (f.Up > 0.0 && f.Up <= 140.0 ? 0.25 : 1.0);
			const double add = WishSpeed - f.Along * push;
			if (add <= 0.0)
				return;

			now = (std::min)(add, most) * push;
			late = (std::min)((std::max)(add - most, 0.0), most) * push;
		}

		// what the trace of the command goes across the edge (its z is rounded already)
		double Across(const Flight& f, double now) const
		{
			return (f.Along + now) * OutAlong * TICK + Rounded((f.Up - HalfFall) * TICK + f.Remainder) * OutUp;
		}

		Flight Caught(const Flight& f, double push, double& rise) const
		{
			double now, late;
			Push(f, push, now, late);
			const double up = f.Up - HalfFall;
			const double speed = (f.Along + now) * C + up * S;
			const double climb = speed * S * TICK;
			const double rest = f.Remainder + 2.0 * up * TICK;
			const double left = rest - Rounded(rest);

			rise = Rounded(climb + left);
			Flight out;
			out.Inside = f.Inside + (rise - climb) * -OutUp;
			out.Along = speed * C + late;
			out.Up = speed * S - HalfFall;
			out.Remainder = climb + left - rise;
			out.Position = f.Position + speed * TICK;
			return out;
		}

		Flight Fallen(const Flight& f, double push, double& rise) const
		{
			double now, late;
			Push(f, push, now, late);
			const double up = f.Up - HalfFall;
			rise = Rounded(up * TICK + f.Remainder);
			Flight out;
			out.Inside = f.Inside - ((f.Along + now) * OutAlong * TICK + rise * OutUp);
			out.Along = f.Along + now + late;
			out.Up = up - HalfFall;
			out.Remainder = up * TICK + f.Remainder - rise;
			out.Position = f.Position + (f.Along + now) * TICK * C + rise * S;
			return out;
		}

		// what a place of the corner costs (in units of height): too near and it is rounded over the edge, past where the
		// edge carries it falls (while it is slow enough to stop before that, see Best)
		double Risk(const Flight& f) const
		{
			double cost = 0.0;
			if (f.Inside < 0.08)
				cost += (0.08 - f.Inside) * 4.0;
			if (f.Inside < 0.02)
				cost += (0.02 - f.Inside) * 40.0;

			const double speed = f.Along * C + f.Up * S;
			// along a level edge a key stops in a few commands, before the end at any speed
			if (Least > 0.0)
			{
				const double brake = 3.0 + speed * speed / (AccelFull * 2.0 * 64.0 * 1.6);
				if (speed > 0.0 && f.Position > To - brake)
					cost += (std::min)(f.Position - (To - brake), 24.0) * 0.6;
				if (speed < 0.0 && f.Position < From + brake)
					cost += (std::min)(From + brake - f.Position, 24.0) * 0.6;
				if (f.Position > To + 0.5 || f.Position < From - 0.5)
					cost += 6.0;
				return cost;
			}

			const double stop = std::fabs(speed) < 60.0 ? (std::min)(12.0, 0.5 + (To - From) * 0.08) + speed * speed / 2500.0 : 0.0;
			if (stop > 0.0 && speed > 0.0 && f.Position > To - stop)
				cost += (std::min)(f.Position - (To - stop), 4.0) * 1.5;
			if (stop > 0.0 && speed < 0.0 && f.Position < From + stop)
				cost += (std::min)(From + stop - f.Position, 4.0) * 1.5;
			return cost;
		}

		// the first try of the move goes a whole number of 1/64 up or down; with none of it the trace has nothing to round and
		// hardly ever gives the edge
		bool Level(const Flight& f) const
		{
			return Rounded((f.Up - HalfFall) * TICK + f.Remainder) == 0.0;
		}

		// how much of a catching command's push goes along the wall: the rest of it has to bring the hull to the face
		double CatchPush(const Flight& f) const
		{
			const double most = AccelFull * (f.Up > 0.0 && f.Up <= 140.0 ? 0.25 : 1.0);
			const double across = (std::min)(1.25 * HOLD_GAP / TICK / most, 0.95);
			return std::sqrt(1.0 - across * across);
		}

		// the best the next `depth` commands can do from here. pBack: the first of them catches with the push back
		double Best(const Flight& f, int depth, bool* pBack = nullptr) const
		{
			if (f.Inside <= 0.001)
				return LOST;

			if (depth == 0)
				return (f.Along * C + f.Up * S) * 0.02;

			double best = LOST;
			const bool level = Level(f);
			const double most = CatchPush(f);
			for (double side : { 1.0, -1.0 })
			{
				if (f.Inside < 0.004)
					break;

				const double push = most * side;
				double now, late, rise;
				Push(f, push, now, late);
				const double across = Across(f, now);
				const double part = across > 0.0 ? f.Inside / across : 9.0;
				if (part > 0.95 || part < Least)
					continue;

				const Flight next = Caught(f, push, rise);
				const double value = rise - Risk(next) - (part > 0.5 ? (part - 0.5) * 5.0 : 0.0) - (level ? 1.5 : 0.0) + Best(next, depth - 1);
				if (value > best)
				{
					best = value;
					if (pBack)
						*pBack = side < 0.0;
				}
			}

			for (double push : { 1.0, 0.0, -1.0 })
			{
				double rise;
				const Flight next = Fallen(f, push, rise);
				const double value = rise - Risk(next) + Best(next, depth - 1);
				if (value > best)
					best = value;
			}

			return best;
		}
	};

	constexpr int DEPTH = 5;

	Flight FlightOf(const Input& in, const Rail& rail, const Vec& origin, const Vec& velocity, double remainder)
	{
		const Vec moved{ origin.x - in.Origin.x, origin.y - in.Origin.y, origin.z - in.Origin.z };
		Flight f;
		f.Inside = rail.Inside - Dot(moved, rail.Out);
		f.Position = rail.Position + Dot(moved, rail.Dir);
		f.Along = Along(in, velocity);
		f.Up = velocity.z;
		f.Remainder = remainder;
		return f;
	}

	// The speed across the wall a move leaves has to fit the next command: to get to the face again it takes the push that is
	// left after taking that speed away, and that is a quarter while rising.
	// A next command that does not pass the edge has to stop in front of the face.
	double ClosingCost(const Input& in, const Plan& plan, const Flight& next, const Vec& velocity)
	{
		const double closing = Closing(in, velocity);
		const double most = in.AccelFull * (velocity.z > 0.f && velocity.z <= 140.f ? 0.25 : 1.0);

		bool passes = false;
		for (double side : { 1.0, -1.0 })
		{
			double now, late;
			plan.Push(next, plan.CatchPush(next) * side, now, late);
			passes = passes || plan.Across(next, now) > next.Inside * 1.006;
		}

		const double need = std::fabs((passes ? 1.1 * in.Gap * 64.0 : 0.0) - closing) / most;
		return 0.003 * std::fabs(closing) + (need > 0.6 ? (need - 0.6) * 1.0 : 0.0) + (need > 0.95 ? 5.0 : 0.0);
	}

	// The approaches (of the gap) a command that passes the edge can catch with. A nearly level edge catches mostly as a level one
	// does (the nudge), a slanted one anywhere; in between every other try is of each.
	// head surf level lip: holds also sit at reach (g..g+2 u/s into the face), which the nudge band misses when it starts over g
	void Approaches(const Rail& rail, int index, double longest, double gap, double& lowest, double& highest, bool head = false)
	{
		const double slope = std::fabs(rail.Dir.z);
		if (head && slope < LEVEL && (index & 1) && longest - NUDGE / gap > 1.0005)
		{
			lowest = 1.0005;
			highest = (std::min)(longest, 1.0005 + NUDGE / gap);
			return;
		}
		if (slope < LEVEL || (slope < NEARLY && (index & 1)))
		{
			highest = longest;
			lowest = (std::max)(1.0005, highest - NUDGE / gap);
			return;
		}

		highest = (std::min)(6.0, longest);
		lowest = 1.0005;
	}

	// ---- the command after this one ----
	//
	// Whether an approach gives the edge hangs on the last bits of where the hull is, and far from the middle of the map a float
	// is only every half a thousandth: from some places none of the approaches does. So the places a command ends at are looked
	// at first: the next command's move is run for a number of its approaches. The plane the trace gives on an edge is made of the
	// way the hull goes (it is across both), so one hit takes nothing away: the move catches when a second trace of it gives
	// another plane, the face's or the edge's again, and the velocity is left with what goes along both.

	Vec Clip(const Vec& v, const Vec& normal)
	{
		float into = -(v.x * normal.x + v.y * normal.y + v.z * normal.z);
		if (into <= 0.f)
			into = 0.f;
		into += 0.03125f;
		return Vec{ v.x + normal.x * into, v.y + normal.y * into, v.z + normal.z * into };
	}

	float DotF(const Vec& a, const Vec& b)
	{
		return a.x * b.x + a.y * b.y + a.z * b.z;
	}

	float LengthF(const Vec& a)
	{
		return std::sqrt(DotF(a, a));
	}

	// to 1/64
	float Grid(float value)
	{
		volatile float big = value + 196608.f;
		return big - 196608.f;
	}

	// the game's TryPlayerMove for a whole command (air_model.cpp's, with the caller's trace). False: stuck, or no time.
	bool RunMove(const Input& in, const Vec& start, const Vec& with, double remainder, Vec& o, Vec& v, void* pContext)
	{
		constexpr float CLIP = 0.03125f;
		o = start;
		v = with;
		Vec planes[5];
		int count = 0;
		float left = 0.015625f;
		float all = 0.f;
		float rest = static_cast<float>(remainder);
		const Vec primal = v;
		Vec original = v;
		const float size = (std::max)(1.f, LengthF(v));

		for (int bump = 0; bump < 4; ++bump)
		{
			const float speed = LengthF(v);
			if (speed == 0.f)
				break;

			const float rise = v.z * left + rest;
			const float grid = Grid(v.z * left);
			Vec end{ v.x * left + o.x, v.y * left + o.y, 0.f };
			volatile float z = (rise - grid) + grid;
			z = z + 196608.f;
			z = z + o.z;
			end.z = z - 196608.f;
			rest = rise - (end.z - o.z);

			if (count == 1)
				end = Vec{ planes[0].x * CLIP + end.x, planes[0].y * CLIP + end.y, planes[0].z * CLIP + end.z };

			Vec normal;
			float fraction = 1.f;
			const Met hit = in.Trace(pContext, o, end, normal, fraction);
			if (hit == Met::Stuck)
				return false;
			if (hit == Met::Nothing)
				fraction = 1.f;

			float counted = fraction;
			if (all == 0.f && counted < 1.f && CLIP <= speed * left && counted * speed * left < CLIP)
				counted = 0.f;

			if (CLIP < counted * size)
			{
				original = v;
				o = fraction >= 1.f ? end : Vec{ o.x + (end.x - o.x) * fraction, o.y + (end.y - o.y) * fraction, o.z + (end.z - o.z) * fraction };
				count = 0;
			}

			all += counted;
			if (counted == 1.f)
				break;

			left -= left * fraction;
			if (count > 4)
			{
				v = Vec{};
				break;
			}

			planes[count++] = normal;
			if (count == 1)
			{
				original = Clip(original, normal);
				v = original;
				continue;
			}

			int i = 0;
			for (; i < count; ++i)
			{
				v = Clip(original, planes[i]);
				int j = 0;
				for (; j < count; ++j)
					if (j != i && DotF(v, planes[j]) < 0.f)
						break;
				if (j == count)
					break;
			}

			if (i == count)
			{
				if (count != 2)
				{
					v = Vec{};
					break;
				}

				Vec crease{ planes[0].y * planes[1].z - planes[0].z * planes[1].y, planes[0].z * planes[1].x - planes[0].x * planes[1].z,
					planes[0].x * planes[1].y - planes[0].y * planes[1].x };
				const float length = LengthF(crease);
				if (length > 0.f)
					crease = Vec{ crease.x / length, crease.y / length, crease.z / length };
				const float along = DotF(v, crease);
				v = Vec{ crease.x * along, crease.y * along, crease.z * along };
			}

			if (DotF(v, primal) <= 0.f)
			{
				v = Vec{};
				break;
			}
		}

		if (all == 0.f && count > 0)
			v = Vec{};
		return true;
	}

	struct Ahead
	{
		bool Crosses = false;
		int Rails = 0;
		int Tried = 0;
		bool Safe = false; // one of them gives it whatever the server's z rest is (in.RestAt)
	};

	Ahead LookAhead(const Input& in, const Rail& rail, const Plan& plan, const Flight& next, const Outcome& outcome, int tries, int enough, void* pContext)
	{
		Ahead out;
		if (!in.Trace || next.Inside <= 0.0003)
			return out;

		Input then;
		then.Origin = outcome.Origin;
		then.Velocity = outcome.Velocity;
		then.NormalX = in.NormalX;
		then.NormalY = in.NormalY;
		then.AlongX = in.AlongX;
		then.AlongY = in.AlongY;
		then.WishSpeed = in.WishSpeed;
		then.Accel = in.AccelFull * (outcome.Velocity.z > 0.f && outcome.Velocity.z <= 140.f ? 0.25 : 1.0);
		then.AccelFull = in.AccelFull;
		then.HalfFall = in.HalfFall;
		then.Rest = in.Rest;
		then.Gap = GapOf(in, outcome.Origin);
		if (then.Gap < 0.0003 || then.Gap >= WINDOW)
			return out;

		const double closing = Closing(then, then.Velocity);
		double sides[2], steps[2];
		int count = 0;
		for (double side : { 1.0, -1.0 })
		{
			Move probe;
			if (!MoveFor(then, side, then.Gap * 1.2 * 64.0 - closing, probe))
				continue;

			const Vec moving = Moving(then, probe);
			const double step = (static_cast<double>(moving.x) * rail.Out.x + static_cast<double>(moving.y) * rail.Out.y) * TICK +
				Rounded(moving.z * TICK + outcome.Remainder) * rail.Out.z;
			if (step > next.Inside * 1.006)
			{
				sides[count] = side;
				steps[count] = step;
				++count;
			}
		}

		if (!count)
			return out;

		out.Crosses = true;
		const double phase = (in.Seed + 1) * 0.7548776662;
		for (int i = 0; i < tries * 2 && out.Tried < tries && (out.Rails < enough || (in.RestAt && !out.Safe && out.Rails < AHEAD_SAFE)); ++i)
		{
			const int which = count < 2 ? 0 : i % 2;
			double lowest, highest;
			Approaches(rail, i / (std::max)(count, 1), 0.997 * steps[which] / next.Inside, then.Gap, lowest, highest, in.Head);

			Move move;
			const double factor = lowest + (highest - lowest) * Frac(phase + i * 0.61803398875);
			if (!MoveFor(then, sides[which], then.Gap * factor * 64.0 - closing, move))
				continue;

			++out.Tried;
			Vec origin, velocity;
			if (!RunMove(in, then.Origin, Moving(then, move), outcome.Remainder, origin, velocity, pContext))
				continue;

			// as OnEdge tells a catch
			const Vec moved{ origin.x - then.Origin.x, origin.y - then.Origin.y, origin.z - then.Origin.z };
			const double gap = GapOf(in, origin);
			if (std::fabs(Dot(moved, rail.Out)) <= SAME_ACROSS && velocity.z - in.HalfFall >= then.Velocity.z - 2.0 * in.HalfFall + 0.5 && gap >= 0.0003 && gap < WINDOW)
			{
				++out.Rails;
				if (in.RestAt && !out.Safe)
				{
					Vec low, high;
					out.Safe = RunMove(in, then.Origin, Moving(then, move), outcome.Remainder + in.RestLow, low, velocity, pContext) && !std::memcmp(&low, &origin, sizeof(Vec)) &&
						RunMove(in, then.Origin, Moving(then, move), outcome.Remainder + in.RestHigh, high, velocity, pContext) && !std::memcmp(&high, &origin, sizeof(Vec));
				}
			}
		}

		return out;
	}

	double InsideAfter(const Input& in, const Rail& rail, const Vec& origin)
	{
		const Vec moved{ origin.x - in.Origin.x, origin.y - in.Origin.y, origin.z - in.Origin.z };
		return rail.Inside - Dot(moved, rail.Out);
	}

	// head surf 12-05: every lost ride ended at gap ~0.0292 of the 0.0312 window after holds that only cancelled the closing speed
	// (0.0222 -> 0.0292 in 1..5 cmds), and from there no cut catches. Past HoldCeil the place costs, so a move back in wins
	double DriftCost(const Input& in, double gap)
	{
		return in.HoldCeil > 0.0 && gap > in.HoldCeil ? (gap - in.HoldCeil) * 400.0 : 0.0;
	}

	constexpr double BRAKE_COST = 1.5 / 23.4375; // a u/s; 1.5 a full standing push: over FRAGILE
	constexpr int BRAKE_TRIES = 150;    // of the side that brakes, then mostly the other one until a catch lives
	constexpr double BRAKE_BACK = 60.0; // u/s back a unit off the stop

	// head surf: nearer the face than the floor holds are full stops, the chain breaks
	constexpr double FLOOR = 6.0;
	double FloorCost(const Input& in, double gap)
	{
		return in.Head && gap < head_policy::GAP_FLOOR ? FLOOR : 0.0;
	}

	// the speed along a braked ride wants: 0, or back to where it stopped
	double BrakeTo(const Input& in)
	{
		return std::clamp(-in.Offset * BRAKE_BACK, -in.WishSpeed, in.WishSpeed);
	}

	constexpr double FLIP_RANGE = 1.0;      // units off the stop; farther the ride is steered back the old way
	constexpr double FLIP_BACK = 8.0;       // u/s back a unit off it ...
	constexpr double FLIP_BACK_MOST = 2.0;
	constexpr double FLIP_NEAR = 0.1;       // what costs: the last 3 u/s off the flip speed, again
	constexpr double FLIP_EVEN = 0.03;      // a u/s of uneven push into the wall
	constexpr double FLIP_HARD = 0.3;       // a u/s of it that forbids the next command's first piece
	constexpr double FLIP_MOVED = 2.0;      // a unit moved
	constexpr double FLIP_OFF = 1.0;        // the square of the way off the stop
	constexpr double FLIP_GOOD = 0.1;       // cheap enough to end the search
	constexpr int FLIP_ENOUGH = 120;        // tries, with one that lives (lab: 50 = 10 % faster, half again the jitter)

	// slow enough for the flip (below) and near the stop; others brake / are steered back
	bool Flips(const Input& in)
	{
		return in.Brake && in.Rest && std::fabs(Along(in, in.Velocity)) <= in.WishSpeed + 2.0 && std::fabs(in.Offset) < FLIP_RANGE;
	}

	// Surf glue. Half of a push is added before the command's move, half after it: a hull that ends a command at half a push stands
	// still in the next one's move when that one pushes the other way. So the speed flips and the hull stays.
	// the end speed that stands still next, a bit of it back to where the hull stopped
	double FlipSpeed(const Input& in, double side, double off)
	{
		return side * 0.995 * in.AccelFull - std::clamp(off * FLIP_BACK, -FLIP_BACK_MOST, FLIP_BACK_MOST);
	}

	double FlipOff(const Input& in, const Outcome& outcome)
	{
		const double along = Along(in, outcome.Velocity);
		const double off = in.Offset + in.AlongX * (static_cast<double>(outcome.Origin.x) - in.Origin.x) + in.AlongY * (static_cast<double>(outcome.Origin.y) - in.Origin.y);
		const double wanted = FlipSpeed(in, along > 0.0 ? 1.0 : -1.0, off);
		return std::fabs(along - wanted);
	}

	double FlipCost(const Input& in, const Outcome& outcome)
	{
		const double miss = FlipOff(in, outcome);
		// half of what goes into the wall is still there for the next command: the same both ways, or one way along gets the longer push
		const double uneven = std::fabs(Closing(in, outcome.Velocity) - 48.0 * in.Gap);
		// slower than the flip: the next command has to make up for it with a first piece off the wall, which a hard press forbids
		const double hard = miss > 1.0 && std::fabs(Along(in, outcome.Velocity)) < in.AccelFull ? (std::max)(Closing(in, outcome.Velocity) - 0.6, 0.0) : 0.0;
		const double step = in.AlongX * (static_cast<double>(outcome.Origin.x) - in.Origin.x) + in.AlongY * (static_cast<double>(outcome.Origin.y) - in.Origin.y);
		const double after = in.Offset + step;
		return BRAKE_COST * miss + FLIP_NEAR * (std::min)(miss, 3.0) + FLIP_EVEN * uneven + FLIP_HARD * hard + FLIP_MOVED * std::fabs(step) +
			FLIP_OFF * (after * after - in.Offset * in.Offset);
	}

	double SpeedCost(const Input& in, const Vec& velocity)
	{
		return in.Brake ? BRAKE_COST * std::fabs(Along(in, velocity) - BrakeTo(in)) : 0.0;
	}

	// a hold: what it is worth, by the game's own answer
	bool TryHold(const Input& in, const Rail& rail, const Plan& plan, const Move& move, EvaluateFn evaluate, void* pContext, Outcome& outcome, double& value, double& inside)
	{
		if (!evaluate(pContext, move, outcome))
			return false;

		const Flight next = FlightOf(in, rail, outcome.Origin, outcome.Velocity, outcome.Remainder);
		inside = next.Inside;
		value = (outcome.Origin.z - in.Origin.z) - plan.Risk(next) + plan.Best(next, DEPTH - 1) - ClosingCost(in, plan, next, outcome.Velocity);

		// a move that bumps the wall loses the place in front of it
		const double gap = GapOf(in, outcome.Origin);
		if (gap < 0.0003 || gap >= WINDOW)
			value -= 10.0;
		value -= DriftCost(in, gap) + FloorCost(in, gap) + (Flips(in) ? FlipCost(in, outcome) : SpeedCost(in, outcome.Velocity));
		return true;
	}

	// Up along an edge the corner can pass in this command, or past it while the corner stays inside, whichever the next
	// commands get more of. To catch, the hull has to reach the face within the command and the corner has to be over the
	// edge before that: between one gap and gap / (the part of the command the corner needs). Which of those gives the edge
	// hangs on the last bits (about one in ten), so they are run until one does and is as good as the plan's best.
    double LevelSide(const Input& in,const Rail& rail);

	// Live 12-07: rides end where the server drops a catch the trial made (31 in a row, then a 0.19 u correction), and which approach
	// catches hangs on the last bits. A catch that also holds from starts 1 ulp off is worth more than one that does not.
	constexpr double FRAGILE = 1.0;
	int FragileMask(const Input& in, const Rail& rail, const Move& move, void* pContext)
	{
		const auto nudge = [](Vec v, float to) { return Vec{ std::nextafter(v.x, to), std::nextafter(v.y, to), std::nextafter(v.z, to) }; };
		int mask = 0;
		for (int k = 0; k < 6; ++k)
		{
			const float to = (k & 1) ? HUGE_VALF : -HUGE_VALF;
			Outcome start{ in.Origin, in.Velocity, in.Remainder };
			if (k < 2)
				start.Origin = nudge(in.Origin, to);
			else if (k < 4)
				start.Velocity = nudge(in.Velocity, to);
			else
				start.Remainder += (k & 1) ? 0x1p-26 : -0x1p-26;

			Outcome outcome;
			if (!in.EvaluateAt(pContext, move, start, outcome))
				return -1;
			const Vec moved{ outcome.Origin.x - start.Origin.x, outcome.Origin.y - start.Origin.y, outcome.Origin.z - start.Origin.z };
			const double gap = GapOf(in, outcome.Origin);
			if (std::fabs(Dot(moved, rail.Out)) > SAME_ACROSS || outcome.Velocity.z < start.Velocity.z - 2.0 * in.HalfFall + 0.5 || gap < 0.0003 || gap >= WINDOW)
				mask |= 1 << k;
		}
		return mask;
	}

	// Online after a split the server's z rest (never sent) is only known to a range. z is rounded with it several times a command: a
	// place where that range straddles a rounding is a coin toss, and one lost catch ends the climb (lab 12-21: 82 -> 240 commands)
	constexpr double REST_OPEN = 3.0;
	// the next command's first z rounding comes out the same for every rest the server can have
	bool RestSettled(const Input& in, const Outcome& end)
	{
		// the game puts the speed on the net's grid first
		const double rise = (exact_start::NetVelocity(end.Velocity.z) - in.HalfFall) * TICK + end.Remainder;
		return std::nearbyint((rise + in.RestLow) * 64.0) == std::nearbyint((rise + in.RestHigh) * 64.0);
	}

	// ... and this command's end does
	bool RestSafe(const Input& in, const Move& move, const Outcome& end, void* pContext)
	{
		for (const double off : { in.RestLow, in.RestHigh })
		{
			Outcome other;
			if (off == 0.0 || !in.RestAt(pContext, move, Outcome{ in.Origin, in.Velocity, in.Remainder + off }, other))
				continue;
			if (std::memcmp(&other.Origin, &end.Origin, sizeof(Vec)) || std::memcmp(&other.Velocity, &end.Velocity, sizeof(Vec)) ||
				std::fabs(other.Remainder - end.Remainder - off) > 0.001)
				return false;
		}
		return RestSettled(in, end);
	}

	bool RestOpen(const Input& in, const Move& move, const Outcome& end, const Ahead& ahead, void* pContext)
	{
		return in.RestAt && ((ahead.Crosses && ahead.Rails > 0 && !ahead.Safe) || !RestSafe(in, move, end, pContext));
	}

	// ---- dead still (surf glue) ----

	constexpr int REST_TRIES = 100;     // a fall step (lab: 2..10 % of the pushes of a place that has any)
	constexpr int STOP_TRIES = 200;     // the stop itself, at a place known to keep it
	constexpr double REST_DEEP = 2.5;   // gaps into the face, hardly any deeper

	bool Still(const Outcome& from, const Outcome& to)
	{
		return to.Origin.x == from.Origin.x && to.Origin.y == from.Origin.y && to.Origin.z == from.Origin.z && to.Velocity.x == 0.f && to.Velocity.y == 0.f &&
			std::fabs(to.Velocity.z) < 0.01f;
	}

	// a push that ends the command from `from` in a full stop. evaluate null: not this command's start, NextAt runs it
	bool FindStill(const Input& in, const Rail& rail, const Outcome& from, int tries, EvaluateFn evaluate, void* pContext, Move& move, Outcome& end, int& used)
	{
		const double fall = -Rounded((from.Velocity.z - in.HalfFall) * TICK + from.Remainder);
		const double deep = (std::min)(REST_DEEP, 0.997 * fall / rail.Inside);
		if (deep <= 1.0005)
			return false;

		Input at = in;
		at.Velocity = from.Velocity;
		if (!evaluate)
			at.Accel = in.AccelFull;
		const double closing = Closing(at, at.Velocity);
		const double phase = in.Seed * 0.7548776662;
		for (int i = 0; i < tries; ++i)
		{
			const double factor = 1.0005 + (deep - 1.0005) * Frac(phase + i * 0.61803398875);
			if (!MoveFor(at, (i & 1) ? -1.0 : 1.0, in.Gap * factor * 64.0 - closing, move))
				continue;
			++used;
			if (!(evaluate ? evaluate(pContext, move, end) : in.NextAt(pContext, move, from, end)))
				return false;
			if (Still(from, end))
				return true;
		}
		return false;
	}

	bool RestStop(const Input& in, const Rail& rail, EvaluateFn evaluate, void* pContext, Output& out)
	{
		// a wall square to the axes: after the catch the hull goes exactly along it, nothing more is met and no full stop can be kept
		// (lab: 0 of 222 places, others 298 of 585)
		if (!in.Rest || !in.NextAt || in.NormalX == 0.0 || in.NormalY == 0.0 || std::fabs(rail.Dir.z) >= LEVEL || rail.Inside <= 0.0003)
			return false;

		RestPlans& known = *in.Rest;
		if (known.Origin.x != in.Origin.x || known.Origin.y != in.Origin.y || known.Origin.z != in.Origin.z)
		{
			known.Count = 0;
			known.Known = -1;
			known.Origin = in.Origin;
		}
		const auto add = [&](const Move& move) { if (known.Count < 6) known.Moves[known.Count++] = move; };
		const auto take = [&](const Move& move, const Outcome& end)
		{
			out.Rest = true;
			out.What = Kind::Catch;
			out.Move = move;
			out.Result = end;
			out.Catches = 1;
			out.InsideAfter = rail.Inside;
			return true;
		};

		Move move;
		Outcome end;
		const bool resting = in.Velocity.x == 0.f && in.Velocity.y == 0.f;
		for (int i = 0; resting && i < known.Count; ++i)
		{
			++out.Tries;
			if (!evaluate(pContext, known.Moves[i], end))
				return false;
			if (Still(Outcome{ in.Origin, in.Velocity, in.Remainder }, end))
				return take(known.Moves[i], end);
		}

		if (known.Known < 0)
		{
			// z is rounded to 1/64: a stopped hull falls one of two whole steps, by what the rounding left over. Both have to hold
			known.Known = 1;
			const double fall = in.HalfFall * TICK / GRID;
			const double edge = fall - std::nearbyint(fall - 0.5) - 0.5;
			for (double rest : { 0.5 * (edge - 0.5), 0.5 * (edge + 0.5) })
			{
				const Outcome from{ in.Origin, Vec{}, rest * GRID };
				bool holds = false;
				for (int i = 0; i < known.Count && !holds; ++i)
					holds = in.NextAt(pContext, known.Moves[i], from, end) && Still(from, end);
				if (holds)
					continue;
				if (!FindStill(in, rail, from, REST_TRIES, nullptr, pContext, move, end, out.Tries))
				{
					known.Known = 0;
					break;
				}
				add(move);
			}
		}
		if (!known.Known)
			return false;

		if (!FindStill(in, rail, Outcome{ in.Origin, in.Velocity, in.Remainder }, STOP_TRIES, evaluate, pContext, move, end, out.Tries))
			return false;
		if (resting)
			add(move);
		return take(move, end);
	}

	bool OnEdge(const Input& in, const Rail& rail, EvaluateFn evaluate, void* pContext, Output& out)
	{
		const double closing = Closing(in, in.Velocity);
		const Plan plan(in, rail);
		const Flight now = FlightOf(in, rail, in.Origin, in.Velocity, in.Remainder);

        const int endpointSide=in.PreserveProgress&&std::fabs(rail.Dir.z)<LEVEL?int(LevelSide(in,rail)):0;
        // A correction away from the starting boundary can point WITH travel.
        // Only opposing travel is endpoint braking; otherwise keep the normal
        // progress safeguard and do not disable ordinary inward alignment.
        const bool endpointBrake=endpointSide*Along(in,in.Velocity)<-.5;
        out.EndpointBraking=in.Brake||(endpointBrake&&in.AllowEndBrake);
        if(endpointBrake&&!in.AllowEndBrake){out.EndpointStop=true;return true;}
		if (RestStop(in, rail, evaluate, pContext, out))
			return true;
		out.Tries = 0;
        const bool protect=in.PreserveProgress&&!out.EndpointBraking;
        const auto preserves=[&](const Outcome& o){return !protect||head_policy::progress(Along(in,in.Velocity),Along(in,o.Velocity));};
		// the holds first: three moves
		bool haveHold = false;
        bool holdProgress=false;
		double holdValue = -1e9;
		Move holdMove;
		Outcome holdOutcome;
		double holdInside = 0.0;
		Ahead holdAhead;
		// the flip wants catches: these only when there was none (below)
		const bool flips = Flips(in);
		for (double side : { 1.0, 0.0, -1.0 })
		{
			if (flips)
				break;
			Move move;
			if (side == 0.0)
			{
				if (std::fabs(closing) * TICK >= 0.0003)
					continue;
			}
			else if (!MoveFor(in, side, -closing, move))
			{
				// faster than a key can take off: what it can
				const double can = in.Accel * 0.97;
				if (std::fabs(closing) <= can || !MoveFor(in, side, closing > 0.0 ? -can : can, move))
					continue;
			}

			Outcome outcome;
			double value, inside;
			if (!TryHold(in, rail, plan, move, evaluate, pContext, outcome, value, inside))
				break;

			const Flight next = FlightOf(in, rail, outcome.Origin, outcome.Velocity, outcome.Remainder);
			const Ahead ahead = LookAhead(in, rail, plan, next, outcome, AHEAD_TRIES, AHEAD_ENOUGH, pContext);
			if (ahead.Crosses && ahead.Rails == 0)
				value -= DEAD;
			if (RestOpen(in, move, outcome, ahead, pContext))
				value -= REST_OPEN;

			const bool goodProgress=preserves(outcome);
			if (!haveHold || (goodProgress!=holdProgress?goodProgress:value>holdValue))
			{
				haveHold = true;
                holdProgress=goodProgress;
				holdValue = value;
				holdMove = move;
				holdOutcome = outcome;
				holdInside = inside;
				holdAhead = ahead;
			}
		}

		// a place the next command cannot catch from, or (head surf) one drifting out of the 1/32: others in it
		const bool drifting = haveHold && DriftCost(in, GapOf(in, holdOutcome.Origin)) + FloorCost(in, GapOf(in, holdOutcome.Origin)) > 0.0;
		if (haveHold && ((holdAhead.Crosses && holdAhead.Rails == 0) || drifting))
		{
			const double top = in.HoldCeil > 0.0 ? (std::min)(in.HoldCeil, WINDOW - 0.0003) : WINDOW - 0.0003;
			for (int i = 0; i < AHEAD_PLACES; ++i)
			{
				const double wanted = in.HoldCeil > 0.0 && in.HoldCeil < 0.0274 ? head_policy::hold_target(i) : 0.0274 + (top - 0.0274) * Frac(0.5 + i * 0.61803398875);
				Move move;
				if (!MoveFor(in, (i & 1) ? -1.0 : 1.0, (in.Gap - wanted) * 64.0 - closing, move))
					continue;

				Outcome outcome;
				double value, inside;
				if (!TryHold(in, rail, plan, move, evaluate, pContext, outcome, value, inside))
					break;

				const Flight next = FlightOf(in, rail, outcome.Origin, outcome.Velocity, outcome.Remainder);
				const Ahead ahead = LookAhead(in, rail, plan, next, outcome, AHEAD_TRIES, AHEAD_ENOUGH, pContext);
				if (ahead.Crosses && ahead.Rails == 0)
					value -= DEAD;
				if (RestOpen(in, move, outcome, ahead, pContext))
					value -= REST_OPEN;

				const bool goodProgress=preserves(outcome);
				if (goodProgress!=holdProgress?goodProgress:value>holdValue)
				{
					holdValue = value;
                    holdProgress=goodProgress;
					holdMove = move;
					holdOutcome = outcome;
					holdInside = inside;
					holdAhead = ahead;
					if (ahead.Rails > 0)
						break;
				}
			}
		}

		// the pushes along whose command passes the edge
		double sides[2];
		double steps[2];
		int count = 0;
		if (rail.Inside > 0.0003 && rail.Position >= -1.0 && rail.Position <= rail.Length + 1.0)
		{
			for (double side : { 1.0, -1.0 })
			{
				Move probe;
				if (!MoveFor(in, side, in.Gap * 1.2 * 64.0 - closing, probe))
					continue;

				// z is rounded before it is traced
				const Vec moving = Moving(in, probe);
				const double step = (static_cast<double>(moving.x) * rail.Out.x + static_cast<double>(moving.y) * rail.Out.y) * TICK +
					Rounded(moving.z * TICK + in.Remainder) * rail.Out.z;
				if (step > rail.Inside * 1.006)
				{
					sides[count] = side;
					steps[count] = step;
					++count;
				}
			}
		}

		bool have = false;
        bool bestProgress=false;
		double best = -1e9, bestScore = -1e9;
		bool bestRobust = true;
		bool bestAlive = false;
		bool back = false;
		out.Ideal = plan.Best(now, DEPTH, &back);
        if(protect)back=false;
		if (in.Brake)
			back = Along(in, in.Velocity) > (Flips(in) ? 0.0 : BrakeTo(in));

		if (count)
		{
			out.Step = steps[0];
			const double phase = in.Seed * 0.7548776662;

			RestPlans* const known = Flips(in) ? in.Rest : nullptr;
			const int way = Along(in, in.Velocity) > 0.0 ? 1 : 0, again = known ? (std::min)(known->FlipCount[way], 4) : 0;
			for (int i = -again; i < in.MaxTries * 3 && out.Tries < in.MaxTries; ++i)
			{
				if (known && have && bestAlive && (out.Tries >= FLIP_ENOUGH || FlipCost(in, out.Result) < FLIP_GOOD))
					break;

				// mostly the push the plan wants; head surf: a catch with the push back is never taken, so none is tried
				const bool turn = in.Brake && !bestAlive && out.Tries >= BRAKE_TRIES;
				const int which = count < 2 || i < 0 ? 0 : protect ? 0 : (i % 4 == 3) != (back != turn) ? 1 : 0;
				double lowest, highest;
				Approaches(rail, (std::max)(i, 0), 0.997 * steps[which] / rail.Inside, in.Gap, lowest, highest, in.Head);

				Move move;
				const double factor = lowest + (highest - lowest) * Frac(phase + i * 0.61803398875);
				if (i < 0)
					move = known->Flips[way][-1 - i];
				else if (!MoveFor(in, sides[which], in.Gap * factor * 64.0 - closing, move))
					continue;

				Outcome outcome;
				if (!evaluate(pContext, move, outcome))
					break;
				++out.Tries;

				// it went along the edge instead of falling past it
				const Vec moved{ outcome.Origin.x - in.Origin.x, outcome.Origin.y - in.Origin.y, outcome.Origin.z - in.Origin.z };
				if (std::fabs(Dot(moved, rail.Out)) > SAME_ACROSS || outcome.Velocity.z < in.Velocity.z - 2.0 * in.HalfFall + 0.5)
					continue;

				const double gap = GapOf(in, outcome.Origin);
				if (gap < 0.0003 || gap >= WINDOW)
					continue;

				++out.Catches;

				const Flight next = FlightOf(in, rail, outcome.Origin, outcome.Velocity, outcome.Remainder);
				const double inside = next.Inside;
				double value = (outcome.Origin.z - in.Origin.z) - plan.Risk(next) + plan.Best(next, DEPTH - 1) - ClosingCost(in, plan, next, outcome.Velocity) -
					DriftCost(in, gap);

				// stuck between planes: caught, and all of the speed gone
				const double before = std::fabs(Dot(Moving(in, move), rail.Dir));
				if (in.Brake)
					value -= Flips(in) ? FlipCost(in, outcome) : SpeedCost(in, outcome.Velocity);
				else if (in.KeepSpeed > 0.0 && before > 12.0)
					value -= in.KeepSpeed * (std::max)(1.0 - std::fabs(Dot(outcome.Velocity, rail.Dir)) / before, 0.0);

				// all that follows only takes away
				if (Flips(in) && have && bestAlive && value <= bestScore)
					continue;

				// the next command has to be able to as well
				const Ahead ahead = LookAhead(in, rail, plan, next, outcome, AHEAD_TRIES, AHEAD_ENOUGH, pContext);
				if (ahead.Crosses && ahead.Rails == 0)
					value -= DEAD;
				else if (ahead.Crosses && ahead.Rails < AHEAD_ENOUGH)
					value -= THIN;

				// catch against catch only: against a hold the catch keeps its value
				const bool open = RestOpen(in, move, outcome, ahead, pContext);
				const int fragile = open ? 1 : in.EvaluateAt ? FragileMask(in, rail, move, pContext) : -1;
				out.Fragile += fragile > 0;
				out.Robust += fragile == 0;
				const double score = value - (open ? REST_OPEN : fragile > 0 ? FRAGILE : 0.0) - FloorCost(in, gap);

				const bool goodProgress=preserves(outcome);
				// braking: a full stop the next command cannot leave (live 12-15: 104 -> 0 u/s, 0 of 48 ahead, off) never beats a catch it can
				const bool alive = !in.Brake || !ahead.Crosses || ahead.Rails > 0;
				if (!have || (goodProgress!=bestProgress?goodProgress:alive!=bestAlive?alive:score>bestScore))
				{
					have = true;
                    bestProgress=goodProgress;
					bestAlive = alive;
					best = value;
					bestScore = score;
					bestRobust = fragile <= 0 && FloorCost(in, gap) == 0.0;
					out.Ahead = ahead.Crosses ? ahead.Rails : -1;
					out.AheadTried = ahead.Tried;
					out.Move = move;
					out.Result = outcome;
					out.Step = steps[which];
					out.InsideAfter = inside;
					out.FragileMask = fragile;
				}

				// as good as the plan's best, or a few to choose from
				if ((bestProgress&&bestRobust&&best >= out.Ideal - 0.08) || out.Catches >= (in.Trace ? 24 : 10))
					break;
				if (known)
					continue;
				if (in.Brake && bestRobust && out.Ahead != 0 && (Along(in, out.Result.Velocity) < Along(in, in.Velocity)) == back)
					break;

				// a hold is better than this, and nothing much better is to be had
				if (haveHold && holdProgress && (!bestProgress||holdValue > best) && out.Catches >= 4 && holdValue >= out.Ideal - 0.08 && !(holdAhead.Crosses && holdAhead.Rails == 0))
					break;
			}

			if (!have)
				out.Missed = true;
		}

		if (have && (!haveHold || (bestProgress!=holdProgress?bestProgress:best>=holdValue)))
		{
			out.ProgressLost=!bestProgress;
			out.What = Kind::Catch;
			out.Value = best;
			if (Flips(in))
			{
				RestPlans& known = *in.Rest;
				const int way = Along(in, in.Velocity) > 0.0 ? 1 : 0;
				bool there = false;
				for (int i = 0; i < (std::min)(known.FlipCount[way], 4); ++i)
					there = there || (known.Flips[way][i].X == out.Move.X && known.Flips[way][i].Y == out.Move.Y);
				if (!there)
					known.Flips[way][known.FlipCount[way]++ % 4] = out.Move;
			}
			return true;
		}

		if (flips)
		{
			Input plain = in;
			plain.Rest = nullptr;
			out.Missed = false;
			return OnEdge(plain, rail, evaluate, pContext, out);
		}
		if (!haveHold)
			return false;

		// only catches that stop the travel, and the hold falls past the edge: as good as none
		if (in.Head && have && holdInside < 0.004)
			out.Missed = true;
		out.ProgressLost=!holdProgress;
		out.What = Kind::Hold;
		out.FragileMask = -1;
		out.Ahead = holdAhead.Crosses ? holdAhead.Rails : -1;
		out.AheadTried = holdAhead.Tried;
		out.Move = holdMove;
		out.Result = holdOutcome;
		out.InsideAfter = holdInside;
		out.Value = holdValue;
		return true;
	}

	// how far inside the jump still brings the corner (its way across the edge is a parabola)
	double Peak(const Input& in, const Rail& rail)
	{
		const double across = Dot(in.Velocity, rail.Out);
		const double fall = in.HalfFall * 128.0 * -static_cast<double>(rail.Out.z);
		return across < 0.0 && fall > 1.0 ? rail.Inside + across * across / (2.0 * fall) : rail.Inside;
	}

	// A level edge: the way along it that brings the player onto its carrying part where the top comes to it. 0: as it is.
	double LevelSide(const Input& in, const Rail& rail)
	{
		const double gravity = in.HalfFall * 128.0;
		const double up = in.Velocity.z;
		const double root = up * up + 2.0 * gravity * rail.Inside;
		const double time = root > 0.0 ? (up + std::sqrt(root)) / gravity : 0.0;
		const double along = Along(in, in.Velocity);
		const double position = rail.Position + along * time;
		const double brake = along * along / (in.AccelFull * 2.0 * 64.0 * 1.6);
        const int correction=(along>0.0&&position+brake>rail.To-4.0)?-1:(along<0.0&&position-brake<rail.From+4.0)?1:position<rail.From+4.0?1:position>rail.To-4.0?-1:0;
		// head surf with Reverse & brake off: no braking for the rail's end, the hold goes on to it (releasing the run
		// there ended rides on a 455u lip after 1..20 holds mid-lip, 12-05 log)
		if (in.PreserveProgress && !in.AllowEndBrake && correction * along < -0.5)
			return 0.0;
		return static_cast<double>(correction);
	}

	// At the wall while the edge is still away. Under it the edge comes down to the player when the player goes back along it: a
	// jump that hardly comes over it goes back.
	constexpr double SAFE_PEAK = 1.0;

	bool Glide(const Input& in, const Rail& rail, EvaluateFn evaluate, void* pContext, Output& out)
	{
		const double closing = Closing(in, in.Velocity);

		// under the edge still (a jump that comes over it): no faster under it
		const bool coming = rail.Inside < 0.0;
		const bool back = coming && Peak(in, rail) < SAFE_PEAK;
		double order[3] = { back ? -1.0 : coming ? 0.0 : 1.0, back ? 0.0 : coming ? -1.0 : 0.0, coming ? 1.0 : -1.0 };
		if (std::fabs(rail.Dir.z) < LEVEL)
		{
			const double side = LevelSide(in, rail);
			order[0] = side;
			order[1] = side == 0.0 ? 1.0 : 0.0;
			order[2] = side == 0.0 ? -1.0 : -side;
		}

		bool have = false;
		for (double side : order)
		{
			Move move;
			if (side == 0.0)
			{
				if (std::fabs(closing) * TICK >= 0.0003)
					continue;
			}
			else if (!MoveFor(in, side, -closing, move))
				continue;

			Outcome outcome;
			if (!evaluate(pContext, move, outcome))
				break;

			const double gap = GapOf(in, outcome.Origin);
			const bool ok = gap >= 0.0003 && gap < WINDOW;
			if (!have || ok)
			{
				have = true;
				out.What = Kind::Hold;
				out.Move = move;
				out.Result = outcome;
				out.InsideAfter = InsideAfter(in, rail, outcome.Origin);
			}

			if (ok)
				break;
		}

		return have;
	}

	// what the next command's key takes off the speed across the wall (a quarter of it while rising)
	double Braking(const Input& in, const Outcome& outcome)
	{
		return in.AccelFull * 0.97 * (outcome.Velocity.z > 0.f && outcome.Velocity.z <= 140.f ? 0.25 : 1.0);
	}

	// To the wall from further away, as fast as can still be stopped in front of it: a key changes the speed by AccelFull before a
	// command's move (and as much after it, up to the cap).
	bool Reach(const Input& in, const Rail& rail, EvaluateFn evaluate, void* pContext, Output& out)
	{
		const double closing = Closing(in, in.Velocity);
		const double room = in.Gap - HOLD_GAP;
		const bool coming = rail.Inside < 0.0;
		double first = coming && Peak(in, rail) < SAFE_PEAK * 4.0 ? -1.0 : 1.0;
		if (std::fabs(rail.Dir.z) < LEVEL && LevelSide(in, rail) != 0.0)
			first = LevelSide(in, rail);

		bool have = false;
		double best = -1e9;
		for (double side : { first, -first })
		{
			for (double part : { 1.0, 0.85, 0.7, 0.55, 0.4, 0.3, 0.2, 0.1, 0.0, -0.1 })
			{
				// what this command goes toward the wall
				const double approach = (std::min)(room, (closing + in.Accel * 0.97) * TICK) * part;
				Move move;
				if (!MoveFor(in, side, approach * 64.0 - closing, move))
					continue;

				Outcome outcome;
				if (!evaluate(pContext, move, outcome))
					return have;

				const double gap = GapOf(in, outcome.Origin);
				const double after = Closing(in, outcome.Velocity);

				// not into the wall, and the next command can stop in front of it
				if (gap < HOLD_GAP - 0.0004 || (after - Braking(in, outcome)) * TICK > gap - HOLD_GAP)
					continue;

				const Vec moved{ outcome.Velocity.x - in.Velocity.x, outcome.Velocity.y - in.Velocity.y, 0.f };
				const double along = Along(in, moved) * first;
				const double value = -gap * 10.0 - std::fabs(after) * 0.001 + (std::max)((std::min)(along, 30.0), -30.0) * 0.01;
				if (value > best)
				{
					best = value;
					have = true;
					out.What = Kind::Creep;
					out.Move = move;
					out.Result = outcome;
				}
				break;
			}
		}

		return have;
	}

	bool CreepTo(const Input& in, const Rail& rail, EvaluateFn evaluate, void* pContext, Output& out)
	{
		const double closing = Closing(in, in.Velocity);
		double side = rail.Inside < 0.0 && Peak(in, rail) < SAFE_PEAK * 4.0 ? -1.0 : 1.0;
		if (std::fabs(rail.Dir.z) < LEVEL && LevelSide(in, rail) != 0.0)
			side = LevelSide(in, rail);
		for (double factor : { 1.0, 0.97, 0.9, 0.75, 0.5, 0.25 })
		{
			const double approach = (in.Gap - HOLD_GAP) * factor;
			Move move;
			if (!MoveFor(in, side, approach * 64.0 - closing, move))
				continue;

			Outcome outcome;
			if (!evaluate(pContext, move, outcome))
				return false;

			const double gap = GapOf(in, outcome.Origin);
			if (std::fabs(gap - (in.Gap - approach)) > std::fabs(in.Face) * 1e-6 + 0.001)
				continue;

			// the half of the key that comes after the move must not be more than the next one stops
			if (factor > 0.3 && (Closing(in, outcome.Velocity) - Braking(in, outcome)) * TICK > gap - HOLD_GAP + 0.0005)
				continue;

			out.What = Kind::Creep;
			out.Move = move;
			out.Result = outcome;
			return true;
		}

		return false;
	}

	// ---- the command before a level edge's crossing (12-10 lab, de_nuke A clip, falls at -480): whether the crossing catches hangs
	// on the gap it starts at (0.028 / 0.0305 / 0.024 / 0.001 work for other falls, 0.004..0.016 and > 1/32 hardly ever) ----
	constexpr int NEXT_TRIES = 48;
	// every 1/500 of the window: which of them the crossing catches from is all but random per fall (lab: 4 targets 117 -> 121 of 139
	// first arrivals held, these 128)
	constexpr double NEXT_GAPS[] = { 0.0305, 0.0285, 0.0265, 0.0245, 0.0225, 0.0205, 0.0185, 0.0165, 0.0145, 0.0125, 0.0105, 0.0085, 0.0065, 0.0045, 0.0025, 0.0015 };

	struct NextStart
	{
		const Input* In;
		const Outcome* Start;
		void* Context;
		int Left;
		bool Ran;
	};

	bool EvaluateNext(void* pContext, const Move& move, Outcome& out)
	{
		NextStart& next = *static_cast<NextStart*>(pContext);
		if (next.Left <= 0 || !next.In->NextAt(next.Context, move, *next.Start, out))
			return false;
		--next.Left;
		next.Ran = true;
		return true;
	}

	// the fall of this command and of the next one on a level edge (rail.Out 0 0 -1)
	double FallOf(const Input& in, const Rail& rail, double extraHalves)
	{
		return Dot(Moving(in, Move{}), rail.Out) * TICK + extraHalves * in.HalfFall * TICK;
	}

	// 1: the command after this move catches the edge, 0: no try of it did, -1: nothing ran
	int NextCatches(const Input& in, const Rail& rail, const Outcome& end, void* pContext, int& tries, Move* catchMove = nullptr, Outcome* catchEnd = nullptr)
	{
		Input next = in;
		next.Origin = end.Origin;
		next.Velocity = end.Velocity;
		next.Remainder = end.Remainder;
		next.Gap = GapOf(in, end.Origin);
		if (next.Gap < 0.0004 || next.Gap >= WINDOW)
			return 0;
		next.Trace = nullptr;
		next.EvaluateAt = nullptr;
		next.RestAt = nullptr;
		next.NextAt = nullptr;
		next.MaxTries = NEXT_TRIES;
		next.Seed = in.Seed + 1;

		const Vec moved{ end.Origin.x - in.Origin.x, end.Origin.y - in.Origin.y, end.Origin.z - in.Origin.z };
		Rail shifted = rail;
		shifted.Inside = rail.Inside - Dot(moved, rail.Out);
		shifted.Position = rail.Position + Dot(moved, rail.Dir);
		if (shifted.Inside <= 0.0 || FallOf(next, shifted, 0.0) <= shifted.Inside)
			return 0;
		next.Rails.assign(1, shifted);

		NextStart start{ &in, &end, pContext, NEXT_TRIES, false };
		Output out;
		OnEdge(next, next.Rails[0], EvaluateNext, &start, out);
		tries += NEXT_TRIES - start.Left;
		if (!start.Ran)
			return -1;
		if (out.What != Kind::Catch)
			return 0;
		if (catchMove)
			*catchMove = out.Move;
		if (catchEnd)
			*catchEnd = out.Result;
		return 1;
	}

	// this command does not pass the level edge and the next one does: a move whose end the next one catches from
	void PlanNext(const Input& in, const Rail& rail, EvaluateFn evaluate, void* pContext, Output& out)
	{
		// the falls between two catches of a ride too: without it they crossed at gap 0.0272 only (lab 12-15: hits 381 -> 395 of 600)
		if (!in.NextAt || out.What == Kind::Catch || std::fabs(rail.Dir.z) >= LEVEL || rail.Inside <= 0.0 || in.Velocity.z > 0.f)
			return;
		const double now = FallOf(in, rail, 0.0);
		if (now >= rail.Inside || rail.Inside - now >= FallOf(in, rail, 2.0))
			return;

		if (out.What != Kind::None)
		{
			const int known = NextCatches(in, rail, out.Result, pContext, out.NextTries, &out.NextMove, &out.NextEnd);
			if (known < 0)
				return;
			out.NextGap = GapOf(in, out.Result.Origin);
			if (known > 0)
			{
				out.Next = 1;
				return;
			}
		}

		out.Next = -1;
		const double closing = Closing(in, in.Velocity);
		double side = LevelSide(in, rail);
		if (side == 0.0)
			side = 1.0;
		for (double gap : NEXT_GAPS)
		{
			Move move;
			if (!MoveFor(in, side, (in.Gap - gap) * 64.0 - closing, move))
				continue;

			Outcome outcome;
			if (!evaluate(pContext, move, outcome))
				return;

			const double reached = GapOf(in, outcome.Origin);
			if (in.PreserveProgress && !head_policy::progress(Along(in, in.Velocity), Along(in, outcome.Velocity)))
				continue;
			if (NextCatches(in, rail, outcome, pContext, out.NextTries, &out.NextMove, &out.NextEnd) <= 0)
				continue;

			out.Next = 2;
			out.NextGap = reached;
			out.What = Kind::Creep;
			out.ProgressLost = false;
			out.Move = move;
			out.Result = outcome;
			out.InsideAfter = InsideAfter(in, rail, outcome.Origin);
			return;
		}
	}
}

namespace EdgePolicy
{
	// Falling from here onto a level edge: whether the command that passes it can catch, and in how many commands that is.
	bool LevelPhase(double inside, double velocityZ, double halfFall, double accel, int& commands)
	{
		commands = 0;
		if (inside <= 0.0)
			return false;

		for (commands = 1; commands < 64; ++commands)
		{
			const double step = (halfFall - velocityZ) * TICK;
			if (step > inside)
			{
				const double part = inside / step;
				return part >= LeastPart(accel) * 1.15 && part <= 0.94;
			}
			inside -= step;
			velocityZ -= 2.0 * halfFall;
		}

		return true;
	}

	bool PieceApproach(const Input& piece, double part, double reach, int index, Move& move)
	{
		double lowest, highest;
		Approaches(Rail{}, index, 0.997 * reach, piece.Gap, lowest, highest, true);
		const double factor = lowest + (highest - lowest) * Frac(piece.Seed * 0.7548776662 + index * 0.61803398875);
		return MoveFor(piece, 1.0, piece.Gap * factor * 64.0 / part - Closing(piece, piece.Velocity), move);
	}

	double FlipMiss(const Input& in, const Outcome& outcome) { return FlipOff(in, outcome); }

	bool PushFor(const Input& in, double side, double target, Move& move) { return MoveFor(in, side, target, move); }

	double FlipFirst(const Input& in)
	{
		const double along = Along(in, in.Velocity);
		return 32.0 - 16.0 * std::fabs(FlipSpeed(in, along > 0.0 ? -1.0 : 1.0, in.Offset) - along) / in.AccelFull;
	}

	bool FlipPiece(const Input& in, const Input& piece, double part, double inside, int tries, EvaluateFn evaluate, void* pContext, Move& move, Outcome& end)
	{
		const double fall = -Rounded((piece.Velocity.z - piece.HalfFall) * TICK * part + piece.Remainder);
		const double deep = (std::min)(REST_DEEP, 0.997 * fall / inside);
		if (deep <= 1.0005 || piece.Gap < 0.0003 || piece.Gap >= WINDOW)
			return false;

		const double closing = Closing(piece, piece.Velocity);
		const double side = Along(piece, piece.Velocity) > 0.0 ? -1.0 : 1.0;
		const double phase = in.Seed * 0.7548776662;
		double best = 1e9;
		for (int i = 0; i < tries && best > 0.5; ++i)
		{
			Move at;
			if (!MoveFor(piece, side, piece.Gap * (1.0005 + (deep - 1.0005) * Frac(phase + i * 0.61803398875)) * 64.0 / part - closing, at))
				continue;
			Outcome out;
			if (!evaluate(pContext, at, out))
				break;
			const double gap = GapOf(in, out.Origin);
			if (out.Origin.z != piece.Origin.z || out.Velocity.z < piece.Velocity.z - 2.0 * piece.HalfFall + 0.5 || gap < head_policy::GAP_FLOOR || gap >= WINDOW)
				continue;
			const double miss = FlipOff(in, out);
			if (miss < best)
			{
				best = miss;
				move = at;
				end = out;
			}
		}
		return best < 1e8;
	}

	bool HopelessPhase(double inside, double velocityZ, double halfFall, double accel)
	{
		if (inside <= 0.0)
			return false;

		for (int i = 0; i < 64; ++i)
		{
			const double step = (halfFall - velocityZ) * TICK;
			if (step > inside)
			{
				const double part = inside / step;
				return part < LeastPart(accel) * 0.4 || part > 0.995;
			}
			inside -= step;
			velocityZ -= 2.0 * halfFall;
		}

		return false;
	}

	static Output DecideNow(const Input& in, EvaluateFn evaluate, void* pContext)
	{
		Output out;

		// the edge it is about: the nearest the corner is inside of and not past an end of, else one the jump brings
		int near = -1;
		for (size_t i = 0; i < in.Rails.size() && near < 0; ++i)
		{
			const Rail& rail = in.Rails[i];
			if (rail.Inside >= -0.03 && (rail.Inside >= 3.0 || (rail.Position > -2.0 && rail.Position < rail.Length + 2.0)))
				near = static_cast<int>(i);
		}

		for (size_t i = 0; i < in.Rails.size() && near < 0; ++i)
			if (in.Rails[i].Inside < -0.03)
				near = static_cast<int>(i);

		if (near < 0 || in.Gap > REACH + 4.0 || in.Gap < 0.0003)
			return out;

		out.Rail = near;
        if(in.PreserveProgress&&std::fabs(in.Rails[near].Dir.z)<LEVEL){
            const int side=int(LevelSide(in,in.Rails[near]));
            const bool braking=side*Along(in,in.Velocity)<-.5;
            out.EndpointBraking=in.Brake||(braking&&in.AllowEndBrake);
            if(braking&&!in.AllowEndBrake){out.EndpointStop=true;return out;}}

		if (in.Gap >= WINDOW)
		{
			// the last bit of it exactly, what is further away at full speed
			if (in.Gap > 0.25 || !CreepTo(in, in.Rails[near], evaluate, pContext, out))
				Reach(in, in.Rails[near], evaluate, pContext, out);
			return out;
		}

		const Rail& rail = in.Rails[near];
		if (rail.Inside >= 0.0 && rail.Inside < 3.0)
			OnEdge(in, rail, evaluate, pContext, out);
		else
		{
			// not at this one yet: another it passes right now?
			for (size_t i = near + 1; i < in.Rails.size(); ++i)
			{
				const Rail& other = in.Rails[i];
				const double step = Dot(Moving(in, Move{}), other.Out) * TICK;
				if (other.Inside > 0.0 && step > other.Inside && other.Position > -1.0 && other.Position < other.Length + 1.0)
				{
					out.Rail = static_cast<int>(i);
					if (OnEdge(in, other, evaluate, pContext, out))
						return out;
				}
			}

			out.Rail = near;
			const double step = Dot(Moving(in, Move{}), rail.Out) * TICK;
			if (rail.Inside >= 3.0 && step > rail.Inside * 0.6 && OnEdge(in, rail, evaluate, pContext, out))
				return out;

			Glide(in, rail, evaluate, pContext, out);
		}

		return out;
	}

	Output Decide(const Input& in, EvaluateFn evaluate, void* pContext)
	{
		Output out = DecideNow(in, evaluate, pContext);
		if (out.Rail >= 0 && out.Rail < static_cast<int>(in.Rails.size()) && !out.EndpointStop)
			PlanNext(in, in.Rails[out.Rail], evaluate, pContext, out);
		return out;
	}
}
