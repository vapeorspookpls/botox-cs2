#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

// Online any prediction error (any field, any predicted entity) makes client PostNetworkDataReceived (0x180be3450) drop every
// predicted slot and run the cmds again from the snapshot, which is rounded: velocity to 1/32 u/s (server.dll 0x180685b20: 20
// bits, -16384 .. 16384), origin = Snap() of the exact one. The server goes on from its exact state, and a surf catch hangs on far less than
// that. So each movement piece's first start is kept, and a later run of it that starts within the rounding gets it back.
namespace exact_start
{
	constexpr float ORIGIN_STEP = 1.23e-4f;   // one grid step
	constexpr float VELOCITY_STEP = 0.0168f;  // half a step + the encoder's own float error (0.0166 over -600 .. 600)
	constexpr float REST_STEP = 1.f / 64.f;   // m_flAccumulatedJumpError: anything z rounding leaves
	constexpr int COMMANDS = 128, PIECES = 24;

	struct Start
	{
		float Origin[3] = {}, Velocity[3] = {};
		float Rest = 0.f;
	};

	enum class Seen
	{
		First,    // never run from here: kept
		Same,
		PutBack,  // start = the exact one again
		Elsewhere,// the cmd ran before, from nowhere near: a real misprediction
		WentOn    // goes on bit for bit from the last piece's end: left alone
	};

	inline float Off(const float a[3], const float b[3])
	{
		return std::fmax(std::fabs(a[0] - b[0]), std::fmax(std::fabs(a[1] - b[1]), std::fabs(a[2] - b[2])));
	}

	// tier0 0x15c640 on the server's velocity parameters
	inline float NetVelocity(float v)
	{
		return v == 0.f ? 0.f : static_cast<float>(-16384.0 + std::floor((v + 16384.0) * 31.99996948242 + 0.5) * (32768.0 / 1048575.0));
	}

	// client 0x1809f24e0 = server 0x180c09620: the node's networked m_vecOrigin made of the exact abs one, per axis (cell 1024,
	// max coord 16384; float ops in the game's order). Changes (-512, 0) onto 2^-14 and the top 1/32 of every cell.
	inline float Snap(float x)
	{
		if (!(std::fabs(x) < 1e9f))
			return x;
		int cell = x < 0.f ? static_cast<int>(16384.f + x) / 1024 : 16 + static_cast<int>(x) / 1024;
		cell = cell < 0 ? 0 : cell > 31 ? 31 : cell;
		const int base = 1024 * cell - 16384;
		const float whole = static_cast<float>(base < 0 ? -base : base);
		float off = x >= 0.f ? x - whole : whole + x;
		off = 0.f > off ? 0.f : off;
		off = 1024.f < off ? 1024.f : off;
		off = 1023.96875f < off ? 1023.96875f : off;
		return static_cast<float>(base) + off;
	}

	enum class Link { None, Exact, PutBack, Broken };

	// A tick's first start against the end it goes on from. The client hands over the node's snapped copy of that end, the
	// server its exact abs: each axis that is Snap(end) gets the end back. Per axis: an air duck moves z 9 between ticks, x / y
	// still go on. Origin only (SetupMove puts velocity on the net lattice on both sides). Broken = some axis went elsewhere.
	inline Link Continue(const float end[3], float origin[3])
	{
		if (!std::memcmp(end, origin, 12))
			return Link::Exact;
		bool broken = false;
		for (int k = 0; k < 3; ++k)
		{
			const float snapped = Snap(end[k]);
			if (!std::memcmp(&end[k], &origin[k], 4))
				continue;
			if (std::memcmp(&snapped, &origin[k], 4))
				broken = true;
			else
				origin[k] = end[k];
		}
		return broken ? Link::Broken : Link::PutBack;
	}

	// the newest piece end; only the next label goes on from it (a run from a snapshot starts at an older one: the Book's)
	struct Chain
	{
		float End[3] = {};
		uint32_t Label = 0;
		int Pieces = 0;
		bool Have = false;

		Link Start(uint32_t label, float origin[3]) const
		{
			return Have && label == Label + 1 ? Continue(End, origin) : Link::None;
		}

		// pieces: of this run so far; a shorter run of the same label (a later pass, mid-tick) never replaces the full one
		void Ended(uint32_t label, const float end[3], int pieces = 1 << 30)
		{
			if (Have && label == Label && pieces < Pieces)
				return;
			Pieces = pieces;
			Label = label;
			std::memcpy(End, end, 12);
			Have = true;
		}
	};

	enum : int { NOT_ORIGIN_X = 1, NOT_ORIGIN_Y = 2, NOT_ORIGIN_Z = 4, NOT_VELOCITY = 8, NOT_REST = 16 };

	// what the net's rounding alone can NOT have made of `known` (0 = all of it can): origin = Snap(known) or kept,
	// velocity onto its encoded value or kept (12-13 log: a run again keeps the client's own velocity), rest (never sent) kept
	inline int NetRounding(const Start& known, const Start& got)
	{
		int mask = 0;
		for (int k = 0; k < 3; ++k)
		{
			if (got.Origin[k] != known.Origin[k] && got.Origin[k] != Snap(known.Origin[k]))
				mask |= NOT_ORIGIN_X << k;
			if (got.Velocity[k] != known.Velocity[k] && std::fabs(got.Velocity[k] - NetVelocity(known.Velocity[k])) > 1e-4f)
				mask |= NOT_VELOCITY;
		}
		return got.Rest == known.Rest ? mask : mask | NOT_REST;
	}

	class Book
	{
	public:
		// nearest: the kept start a put back / misprediction is measured against
		Seen Check(uint32_t command, Start& start, Start* nearest = nullptr)
		{
			Page& page = Pages[command % COMMANDS];
			const bool nextPiece = command == Last;
			Last = command;
			if (page.Command != command)
			{
				page.Command = command;
				page.Count = 0;
			}
			for (int i = 0; i < page.Count; ++i)
				if (!std::memcmp(&page.Starts[i], &start, sizeof(Start)))
					return Seen::Same;
			// newest first: after a real misprediction the older ones are wrong
			int closest = -1;
			float closestOff = INFINITY;
			for (int i = page.Count - 1; i >= 0; --i)
			{
				const Start& known = page.Starts[i];
				const float origin = Off(known.Origin, start.Origin), velocity = Off(known.Velocity, start.Velocity);
				// Only what the net's rounding makes of it. A hair off (1e-4 u) is another start, the server's or a later version of the cmd
				// before: taken for rounding, ours came back each snapshot for seconds, and a lip holds on 1e-4 u of gap (log 12-19)
				if (!(NetRounding(known, start) & ~NOT_REST) && std::fabs(known.Rest - start.Rest) <= REST_STEP)
				{
					if (nearest)
						*nearest = known;
					start = known;
					return Seen::PutBack;
				}
				if (origin + velocity * (1.f / 64.f) < closestOff)
				{
					closestOff = origin + velocity * (1.f / 64.f);
					closest = i;
				}
			}
			if (nearest)
				*nearest = closest >= 0 ? page.Starts[closest] : start;
			if (page.Count >= PIECES)
				return Seen::Same;
			page.Starts[page.Count++] = start;
			return page.Count == 1 || nextPiece ? Seen::First : Seen::Elsewhere;
		}

		// Every piece the engine runs. One that goes on bit for bit from the end of the last one of the same cmd had nothing
		// rounding it in between: a start kept from another run of the cmd (a version its later passes changed) is not it.
		Seen Piece(uint32_t command, Start& start, Start* nearest = nullptr)
		{
			if (HaveEnd && command == EndCommand && !std::memcmp(&start, &End, sizeof(Start)))
				return Seen::WentOn;
			return Check(command, start, nearest);
		}

		// the starts of this cmd and later ones were run on a wrong rest
		void Forget(uint32_t command)
		{
			for (Page& page : Pages)
				if (static_cast<int32_t>(page.Command - command) >= 0)
					page.Count = 0;
		}

		void Ended(uint32_t command, const Start& end)
		{
			EndCommand = command;
			End = end;
			HaveEnd = true;
		}

	private:
		struct Page
		{
			uint32_t Command = 0;
			int Count = 0;
			Start Starts[PIECES];
		};
		Page Pages[COMMANDS];
		uint32_t Last = 0;
		Start End;
		uint32_t EndCommand = 0;
		bool HaveEnd = false;
	};

	// z is rounded to 1/64 and what that leaves (m_flAccumulatedJumpError) goes into the next move. It is never sent: after a misprediction the
	// client keeps its own wrong one, z flips 1/64 off the server's now and then, and a lip holds on one side only (lab 12-17, online twin:
	// 381 -> 40 of 540 falls caught). The server's z + rest is a fixed amount off ours for a whole air phase, and every height it agreed on
	// or flipped from says how far that can be: the middle of what is left is the fix
	class Rests
	{
	public:
		static constexpr float STEP = 1.f / 64.f, HALF = STEP * 0.5f;

		// how far the server's z + rest can be off ours at the start of the cmd (0, 0: no split since the last jump)
		void Doubt(uint32_t command, float& low, float& high) const
		{
			low = high = 0.f;
			// its own start came from the split: the rows before are of another rest
			if (Split && command == Marked && Find(command))
			{
				low = MarkLow;
				high = MarkHigh;
				return;
			}
			const Row* const last = Split ? Find(command - 1) : nullptr;
			if (!last || !last->Air)
				return;
			low = -STEP;
			high = STEP;
			Narrow(command, nullptr, low, high);
			if (low > high)
				low = high = 0.f;
		}

		// a cmd's first start, as it runs now (newest version counts)
		void Ran(uint32_t command, const Start& start, bool air)
		{
			if (const Row* const last = Find(command - 1); last && Jumped(*last, start))
				Split = false;
			Row& row = Rows[command % COMMANDS];
			row.Command = command;
			row.Have = true;
			row.Air = air;
			row.At = start;
		}

		// the first cmd of a run from a snapshot. true: start = ours at the server's z, with the rest the server must have
		bool Correct(uint32_t command, Start& start)
		{
			const Row* const ours = Find(command);
			if (!ours || !ours->Air)
				return false;
			const float off = start.Origin[2] - ours->At.Origin[2];
			const bool speed = std::fabs(start.Velocity[2] - ours->At.Velocity[2]) <= VELOCITY_STEP;
			// the node's copy of a cell top (z -1/64) is 1/64 off by itself
			if (speed && (std::fabs(off) <= ORIGIN_STEP || start.Origin[2] == Snap(ours->At.Origin[2])))
				return false;
			if (!speed || std::fabs(std::fabs(off) - STEP) > ORIGIN_STEP)
			{
				// a real split: our rest says nothing about the server's. Its last cmd often still does
				Start followed = start;
				float low = 0.f, high = 0.f;
				if (Followed(command, followed, low, high))
					start = followed;
				else
				{
					low = -HALF - start.Rest;
					high = HALF - start.Rest;
				}
				Mark(command, low, high);
				return false;
			}
			const Start was = start;
			Start followed = start;
			float low = 0.f, high = 0.f;
			if (Followed(command, followed, low, high))
			{
				Put(start, ours->At, was);
				start.Rest = followed.Rest;
				Mark(command, low, high);
				return true;
			}
			// the server's z + rest minus ours
			const float here[2] = { off - HALF - ours->At.Rest, off + HALF - ours->At.Rest };
			low = here[0];
			high = here[1];
			if (command == Marked)
			{
				low = std::fmax(low, MarkLow);
				high = std::fmin(high, MarkHigh);
			}
			if (command != Marked)
				Narrow(command, ours, low, high);
			if (low > high)
			{
				low = here[0];
				high = here[1];
			}
			const float fix = (low + high) * 0.5f;
			Put(start, ours->At, was);
			start.Rest = std::fmin(std::fmax(ours->At.Rest + fix - off, -HALF), HALF);
			Mark(command, low - fix, high - fix);
			return true;
		}

	private:
		struct Row
		{
			uint32_t Command = 0;
			bool Have = false, Air = false;
			Start At;
		};

		const Row* Find(uint32_t command) const
		{
			const Row& row = Rows[command % COMMANDS];
			return row.Have && row.Command == command ? &row : nullptr;
		}

		// ours at the server's height, and its x / y / speed where those are not the net's copy of ours
		static void Put(Start& start, const Start& ours, const Start& was)
		{
			start = ours;
			start.Origin[2] = was.Origin[2];
			for (int k = 0; k < 2; ++k)
			{
				if (was.Origin[k] != Snap(ours.Origin[k]))
					start.Origin[k] = was.Origin[k];
				if (std::fabs(was.Velocity[k] - ours.Velocity[k]) > VELOCITY_STEP)
					start.Velocity[k] = was.Velocity[k];
			}
		}

		// a jump sets a new rest, the same on both sides (a catch lifts too, but never this fast)
		static bool Jumped(const Row& from, const Start& to)
		{
			return to.Velocity[2] > 140.f && to.Velocity[2] > from.At.Velocity[2];
		}

		// what the heights before the cmd leave of it
		void Narrow(uint32_t command, const Row* next, float& low, float& high) const
		{
			for (uint32_t k = 1; k < COMMANDS; ++k)
			{
				const Row* const row = Find(command - k);
				if (!row || !row->Air || (next && Jumped(*row, next->At)))
					return;
				const bool marked = row->Command == Marked;
				low = std::fmax(low, marked ? MarkLow : -HALF - row->At.Rest);
				high = std::fmin(high, marked ? MarkHigh : HALF - row->At.Rest);
				if (marked)
					return;
				next = row;
			}
		}

		// The server's start is off ours, the one before was not: when it fell free in between (our catch missed, or a substitute) or
		// did not run at all, its rest goes on from there. start.Rest = that one, low / high = how far off it can still be
		bool Followed(uint32_t command, Start& start, float& low, float& high) const
		{
			constexpr float TICK = 1.f / 64.f, FALL = 800.f * TICK, SLACK = 1e-4f;
			const Row* const last = Find(command - 1);
			if (!last || !last->Air)
				return false;
			low = -HALF - last->At.Rest;
			high = HALF - last->At.Rest;
			if (last->Command == Marked)
			{
				low = MarkLow;
				high = MarkHigh;
			}
			else if (Split)
				Narrow(last->Command, last, low, high);
			else
				low = high = 0.f;
			if (low > high)
				return false;
			const float middle = (low + high) * 0.5f, rest = last->At.Rest + middle, rise = start.Origin[2] - last->At.Origin[2];
			const float speed = NetVelocity(last->At.Velocity[2]);
			float now;
			if (std::fabs(rise) <= ORIGIN_STEP && std::fabs(start.Velocity[2] - speed) <= VELOCITY_STEP)
			{
				// the very place: its x / y are ours too, not the net's copy of them
				now = rest;
				for (int k = 0; k < 2; ++k)
					if (start.Origin[k] == Snap(last->At.Origin[k]))
						start.Origin[k] = last->At.Origin[k];
			}
			else if (std::fabs(start.Velocity[2] - (speed - FALL)) <= VELOCITY_STEP)
			{
				const float moved = (speed - FALL * 0.5f) * TICK;
				now = moved + rest;
				// it met the wall first and stayed there: that try's rounding is in the rest as well
				if (!FreeMove(last->At, start))
					now = moved + (now - std::nearbyint(now * 64.f) * TICK);
				now -= rise;
			}
			else
				return false;
			// what of the range fits the height it is at
			low = std::fmax(low - middle, -HALF - now);
			high = std::fmin(high - middle, HALF - now);
			if (low > high + SLACK)
				return false;
			const float shift = (low + high) * 0.5f;
			start.Rest = std::fmin(std::fmax(now + shift, -HALF), HALF);
			low = std::fmin(low - shift, 0.f);
			high = std::fmax(high - shift, 0.f);
			return true;
		}

		// A tick in the air without a wall: it moves at the speed the accel's first part left, the second part (as much or less) comes after.
		// A wall's push (1/32 u) is far off that
		static bool FreeMove(const Start& from, const Start& to)
		{
			float across[2], gained[2], dot = 0.f, size = 0.f;
			for (int k = 0; k < 2; ++k)
			{
				const float speed = NetVelocity(from.Velocity[k]);
				across[k] = (to.Origin[k] - from.Origin[k]) * 64.f - speed;
				gained[k] = to.Velocity[k] - speed;
				dot += across[k] * gained[k];
				size += gained[k] * gained[k];
			}
			const float part = size > 0.01f ? std::fmin(std::fmax(dot / size, 0.5f), 1.f) : 0.f;
			return std::fabs(across[0] - part * gained[0]) + std::fabs(across[1] - part * gained[1]) < 0.15f;
		}

		// what the server's z + rest can be off ours from this cmd on
		void Mark(uint32_t command, float low, float high)
		{
			Marked = command;
			MarkLow = low;
			MarkHigh = high;
			Split = true;
		}

		Row Rows[COMMANDS];
		uint32_t Marked = 0;
		float MarkLow = 0.f, MarkHigh = 0.f;
		bool Split = false;
	};
}
