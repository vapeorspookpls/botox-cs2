#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

// The mesh box cast (client vphysics2.dll = Linux server's, bit for bit) normalizes its axes with rsqrtps + one newton step, and Intel and
// AMD answer rsqrtps with other bits. A lip hold hangs on those bits: client and server on cpus of other makers = half the rides lost (lab
// 12-17: 95 % to the wall end on the same maker, 47..55 % on the other). The client can answer like either (cpu_match.cpp), and a hold tick
// both makers end apart says which one the server has.
namespace cpu_match
{
	enum Maker { AMD, INTEL };
	inline const char* const NAMES[] = { "AMD", "Intel" };
	constexpr int CELLS = 4096;

	// rsqrt of 1 .. 2 and of 2 .. 4 by the top 12 bits of the fraction, as float bits
	struct Table
	{
		uint32_t Bits[2][CELLS];
	};

	// AMD (Ryzen 5600, every input read 12-17): steps of 2^-13 off the rounded 1 / sqrt(cell middle), -1 .. 1, three to a char
	inline constexpr char AMD_STEPS[] =
		"AABNNJAANNMAAENNNNOaaWNNZNMAAENNNNOWNNNNaaZJAENNNNBNNNNNNNNNNNNNNNKNNNNJNNNMAENMNNOZNNOZNRZJNNNNNRWNaVBNMENNNNONNRNNZNOZ"
		"NRWNaWOaNRWNaNOZNRNNZNONNNNMNNBNJENNZNONNNNJNNOZNQNNNQNQNZOZOVEMNMNKNNNNNNONNNQNWNWONQNNNWONNNNNNMNKNEMEWaOZOWQNWNNNNEME"
		"WZOWNNNNNJNOWQNNMNWQONQROWYBKMNEJNNNNNENNNNKNNNNMNNNNNENNNNKNNNNJMNEKQQROWZNONWQMNNNKQRROWWNONNNWZZROKKJMMNNNNNQQROOOTKM"
		"MMNNNENNNQNNOOONWWWWZQQQQROOOOOWWWWWWQQQQQNNNOONNNNNNEEERROOOOONNNNEEENNOOORRNNNOONQQQZZNNNNNNWWXXNEEENMNNNQNNWWXOORQQZZ"
		"KKKNEENMNNKNNNNNNNNNNNNNNNNNNNNNQQXXXOOQZWWWOQQQNNONNNKNNMNWXRRQQNXONNKNNMNWXRQQNNONNOOQZWWNNQNEQQXXNNKNNMKWOQNNRQXXONNW"
		"NQNXQQXOQXXQZTNMNNENNNNKNNNNNNNWNNNNQNONNONNNNNWNNNNNNNKNNKNMKNMKEEXRQXNQXNQWNNWNNFQXQaaNNOQXMNNNNOQXQXRNNNNXQXQXaZNNNOQ"
		"XQXQaWNNNNXQXQXQKNNNNNNNOQXQXQXQKENNNNNNNNNNXQXQNNNNNNNNNNNOQXQXQXQXQXQXQXQXQXQXQXQXQXQXQXQXQXQXQXQXQXQXNNNNNNNNNNNNNRaa"
		"ZXQXQXQXQXQWNNNNXQWNNNNNQXRaaNNNXQWNDNNNQXOQXNNNWNNXQaXQNNOQNOQXaQWNNNNNQXOQXNMKNNNNNQXNQXRZXNNKNNNDNNMNNONNOQNXQWXQaXQa"
		"KENNENNNNNNNQNNQNOQWOQNXQNXQQXQQXRQXOQXXQXXQZXQZXRQXOQXXQWXQQXNQNNNWNNENNNMKNENKQZXaQXOQZXNNWOQNNNNWNKEMNNEWXRQXNQNXNNEN"
		"NNEXXRQXNQNXNNEMNNEWXOQWNNNNNOQQWXWNNNNQQWXORWNNNNWXOQQZNKNENOQQWXWNEMNNQNWOORQQWXWNEMNNQNWOORQQWXWNEMNNNNNNOOQQNWWKNEDM"
		"NNNNENONQNNWXONQQZWXORRQZWXXaRQZNNKNEENMNKNNNNMNNNNNENNNNNNNWNNNNNNNENNNNKNNNNMNOONQQNWWNONNQNNNNNNNNKNNEENZaXXXRRQQZWWX"
		"OONNQNNNNNMNNOXXRRQQZWWWOONNNNNNEENZZWWXOONNNMNNNNWNQQQROOOXXSJMMMMEEEEEOXXXXWWZZZZQQQQQOOOOONNNNNORRRRROOOOONNMMMNQQQQQ"
		"NKKKKNWWNNNNONNNQQWWWXORRQPMNKKKNENMMNKNNEEMNNKKNENMMNKNEEEZXXXOQQWWWONQNNEMNKKBRQZWWONNNEEZXXONQNXNQTKEMKNNNQNOQQXOQTKE"
		"MKNMNNNNQNONNXNQWOQWXQQXQQXOQXOQWXQWXQNXQQXNQXNQWNNWNNNNNENKENKDNNNWOQXQQNNNONKDKNNWNQXQNDNNNONNXQWMKENNQNNNORXQXQWMNNNN"
		"QNNNNOXQXQWMKDKDNDKNNONNNNNXQXQXQXQXQXQXQXQXQXQXQXQXQXQXQXQXQWNNNNNNNNNNNNNKDKDKQXQXQWNNNNNNNKDKQXQXNNNNNNNXQXQXKNNNOQQX"
		"QXZENNNQNXQXOMNNMKNOQNNQWXQXRMNNMKNONNNNNXQNOQZXQWWEMKDNKNNKENNNNKNNNNMNNWNNNOQQXRQXOQWXQWXQQXNQWOQWOQNXNNWNQNNNNNNNEMKN"
		"QXXQZXNQWOQNNNNNNKNDNOQQXOQNONNNMKNDMONQWONNENNNQWXOQNNNNNNXOQQWNKNENOQQWXNNEMNKQNWONOQQWXNNEMNKQNWNNOQQWXNKEDMKNNNEMONQ"
		"NNNXONQNNMNNNNNNONNQNNWOONQQNWWOOQQQWWXOOQQQWWXOOQQQWWXOONQQNWWOONNQNNWNNNNNNNNENMMNKKKERQQZWWOOOOQNNNNWMMMNNOORRRQNWWWW"
		"MNNNNKEEEEENWWWWMMNNNOOOORQNNNNNMMMMMNNNOONKKKKKNNQQQNEEEEENNNNNZZZZZWNNNNNWWWWWMMMMMNNNNNNWWWWWMMMMMNNNNNNWWWWWMMMMMNNN"
		"NNNWWWNNQQQQQRRRRRQKKKKKKKKKNMMMMNNNNNENNNNNQQNNNOOONNNWWWWNQQQQQOOOOONWWWWWQQQQQOOOONNWWWWNQQQNNOONNNNWNNNNNKKJMMNZQRRO"
		"OOOWWWWNQQNNNNNNNEENKKKJMMNQQROOONNWNNNKNNMMMEEEOONWWWNNNNNMMNEEOOOWWWNNNNMMMNEEOONWWNNKNMNZQROONNNNNKKJMMEQNONNNEEKKNWW"
		"QNNMMNEEOONWNNKKMMNQNONNNEBKJNWNNNNZQROOMNENNNNWQONJMNEKNNNNQONWQRNJMNEKNNNNQONWQRNJMNEKMNNNNNNWQONWZROWMNEKMNENNNNNNONW"
		"QONWZNBJMEEKMNEKMNNNNNNNNNNWQONWQONWZROWZRNJMEBJMNEKMNEKMNEKMNEKMNNNNNNNNNNNNNNNNNNNNNNNNNM";

	// Intel: 1024 cells, 1 / sqrt(cell middle) rounded to 2^-13 (= Bochs' tables; not read off a real one)
	inline void Fill(Table& table, Maker maker)
	{
		const int wide = maker == INTEL ? 4 : 1;
		for (int i = 0; i < 2 * CELLS; ++i)
		{
			const int side = i / CELLS, cell = i % CELLS / wide;
			const double middle = (1.0 + (cell + 0.5) * wide / CELLS) * (side + 1);
			int steps = static_cast<int>(std::floor(8192.0 / std::sqrt(middle) + 0.5));
			if (maker == AMD)
			{
				const int three = AMD_STEPS[i / 3] == 'a' ? 26 : AMD_STEPS[i / 3] - 'A';
				steps += (i % 3 == 0 ? three / 9 : i % 3 == 1 ? three / 3 % 3 : three % 3) - 1;
			}
			const float answer = static_cast<float>(steps) / 8192.f;
			std::memcpy(&table.Bits[side][i % CELLS], &answer, 4);
		}
	}

	// x: bits of a normal float over 0
	inline bool Answers(uint32_t x) { return x - 0x00800000u < 0x7f000000u; }
	inline uint32_t Rsqrt(const Table& table, uint32_t x)
	{
		const int exponent = static_cast<int>(x >> 23), side = exponent & 1 ? 0 : 1;
		return table.Bits[side][x >> 11 & 4095] - static_cast<uint32_t>((exponent - 127 - side) / 2 * (1 << 23));
	}

	inline float Off(const float a[3], const float b[3])
	{
		return std::fmax(std::fabs(a[0] - b[0]), std::fmax(std::fabs(a[1] - b[1]), std::fabs(a[2] - b[2])));
	}

	// Which maker's end of a cmd the server had. Votes: +1 the one we answer like, -1 the other
	class Judge
	{
	public:
		static constexpr float SPLIT = 4e-3f;   // ends this far apart count (lab: a split is over 0.01 u or nothing)
		static constexpr float NEAR_BY = 2.5e-4f;   // two net grid steps
		static constexpr int SETTLED = 8;       // cmds after an acked one until no correction is coming any more
		static constexpr int SWITCH = -3, MOST = 4;

		// trial ends of the cmd as sent
		void Trials(uint32_t cmd, const float mine[3], const float other[3])
		{
			if (Off(mine, other) < SPLIT)
				return;
			Page& p = Pages[cmd % PAGES];
			p = Page{};
			p.Cmd = cmd;
			std::memcpy(p.Mine, mine, 12);
			std::memcpy(p.Other, other, 12);
			p.Open = true;
		}

		// where the game's own prediction ended the cmd: not where our trial did = another cmd went out, no test
		void Real(uint32_t cmd, const float end[3])
		{
			Ends[cmd % PAGES].Cmd = cmd;
			std::memcpy(Ends[cmd % PAGES].At, end, 12);
			Page& p = Pages[cmd % PAGES];
			if (p.Open && p.Cmd == cmd)
				p.Ran = Off(p.Mine, end) <= NEAR_BY;
		}

		// a prediction run from a snapshot: the server's end of cmd. ran: the server acked it and ran ours, no substitute
		int Snapshot(uint32_t cmd, const float server[3], bool ran)
		{
			// most runs are other fields' errors: only one that moves us may hide what an older cmd ended like
			const End& ours = Ends[cmd % PAGES];
			const bool moved = ours.Cmd != cmd || Off(ours.At, server) > SPLIT;
			int vote = 0;
			for (Page& p : Pages)
			{
				if (!p.Open || static_cast<int32_t>(p.Cmd - cmd) > 0)
					continue;
				if (p.Cmd == cmd)
				{
					if (ran && p.Ran)
						vote = Off(p.Other, server) <= NEAR_BY ? -1 : Off(p.Mine, server) <= NEAR_BY ? 1 : 0;
					p.Open = false;
				}
				else if (moved)
					p.Open = false;
			}
			return vote;
		}

		// executed: the newest cmd the server acked. One it ran (substitute: late, it ran another) and never corrected ended like ours
		template <typename Substitute>
		int Acked(uint32_t executed, Substitute substitute)
		{
			int votes = 0;
			for (Page& p : Pages)
				if (p.Open && static_cast<int32_t>(executed - p.Cmd) >= SETTLED)
				{
					votes += p.Ran && substitute(p.Cmd) == 0;
					p.Open = false;
				}
			return votes;
		}

		// true: answer like the other maker from now on
		bool Add(int vote)
		{
			Lead = (std::min)(MOST, Lead + vote);
			if (Lead > SWITCH)
				return false;
			Reset();
			return true;
		}

		void Reset()
		{
			Lead = 0;
			for (Page& p : Pages)
				p = Page{};
			for (End& e : Ends)
				e = End{};
		}

		int Lead = 0;

	private:
		static constexpr int PAGES = 128;
		struct Page
		{
			uint32_t Cmd = 0;
			float Mine[3] = {}, Other[3] = {};
			bool Open = false, Ran = false;
		};
		struct End
		{
			uint32_t Cmd = 0;
			float At[3] = {};
		};
		Page Pages[PAGES];
		End Ends[PAGES];
	};
}

// cpu_match.cpp: the two rsqrtps of vphysics2's mesh cast
namespace CpuMatch
{
	void Setup();
	bool Ready();
	// the maker the casts answer like now (AMD until votes say otherwise)
	const char* Now();
	const char* Other();
	void Switch();
	// casts of this thread answer like the other maker while it lives
	struct Swapped
	{
		Swapped();
		~Swapped();
	};
}
