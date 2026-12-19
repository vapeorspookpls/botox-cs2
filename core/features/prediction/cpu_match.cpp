#include "cpu_match.h"

#include "../../../ext/minhook/minhook.h"
#include "../../utils/utils.h"

#include <atomic>
#include <initializer_list>
#include <windows.h>
#include <xmmintrin.h>

namespace
{
	cpu_match::Table Foreign;   // the other maker's answers
	cpu_match::Maker Own = cpu_match::AMD;
	std::atomic<bool> Swap{ false };
	std::atomic<DWORD> TestThread{ 0 };
	bool Hooked = false;

	// this cpu's own answers = the table's
	bool Like(const cpu_match::Table& table)
	{
		for (int i = 0; i < 2 * cpu_match::CELLS; ++i)
		{
			const uint32_t x = (127u + i / cpu_match::CELLS) << 23 | static_cast<uint32_t>(i % cpu_match::CELLS) << 11;
			float f;
			std::memcpy(&f, &x, 4);
			f = _mm_cvtss_f32(_mm_rsqrt_ss(_mm_set_ss(f)));
			if (std::memcmp(&f, &table.Bits[i / cpu_match::CELLS][i % cpu_match::CELLS], 4))
				return false;
		}
		return true;
	}

	void __fastcall Answer(const float* in, float* out)
	{
		uint32_t x[4];
		std::memcpy(x, in, 16);
		_mm_storeu_ps(out, _mm_rsqrt_ps(_mm_loadu_ps(in)));
		const DWORD test = TestThread.load(std::memory_order_relaxed);
		if (Swap.load(std::memory_order_relaxed) == (test && test == GetCurrentThreadId()))
			return;
		for (int i = 0; i < 4; ++i)
			if (cpu_match::Answers(x[i]))
			{
				const uint32_t y = cpu_match::Rsqrt(Foreign, x[i]);
				std::memcpy(&out[i], &y, 4);
			}
	}

	// rsqrtps xmmR, xmm2 + the movaps after it, in the middle of the cast: nothing but xmmR and the movaps' register may change
	struct Site
	{
		const char* Pattern;
		int Register;
	};
	constexpr Site SITES[] = { { "0F 52 CA 0F 28 C1 0F 59 C1 0F 59 D0 0F 28 05 ? ? ? ? 0F 5C C2 0F 59 C8 41 0F 28 C6", 1 },
		{ "0F 52 DA 0F 28 CB 0F 59 CB 0F 59 CA 0F 5C C1 0F 59 D8 41 0F 28 C6", 3 } };
	constexpr int SITE_BYTES = 6;

	void Emit(uint8_t* p, const uint8_t* site, int reg)
	{
		const auto put = [&p](std::initializer_list<int> bytes)
		{
			for (const int b : bytes)
				*p++ = static_cast<uint8_t>(b);
		};
		const auto address = [&p](const void* a)
		{
			std::memcpy(p, &a, 8);
			p += 8;
		};
		// pushfq, rax rcx rdx r8 r9 r10 r11, sub rsp 0x80: the body's rsp is 16 aligned and stays so
		put({ 0x9c, 0x50, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53, 0x48, 0x81, 0xec, 0x80, 0, 0, 0 });
		for (int x = 0; x < 6; ++x)
			put({ 0x0f, 0x11, 0x44 | x << 3, 0x24, 0x20 + 16 * x });   // movups [rsp + 0x20 + 16 x], xmmx
		put({ 0x48, 0x8d, 0x4c, 0x24, 0x40, 0x48, 0x8d, 0x54, 0x24, 0x20 + 16 * reg, 0x48, 0xb8 });   // rcx = &xmm2, rdx = &xmmR, rax =
		address(reinterpret_cast<const void*>(&Answer));
		put({ 0xff, 0xd0 });
		for (int x = 0; x < 6; ++x)
			put({ 0x0f, 0x10, 0x44 | x << 3, 0x24, 0x20 + 16 * x });
		put({ 0x48, 0x81, 0xc4, 0x80, 0, 0, 0, 0x41, 0x5b, 0x41, 0x5a, 0x41, 0x59, 0x41, 0x58, 0x5a, 0x59, 0x58, 0x9d });
		put({ site[3], site[4], site[5], 0xff, 0x25, 0, 0, 0, 0 });
		address(site + SITE_BYTES);
	}
}

void CpuMatch::Setup()
{
	static cpu_match::Table amd, intel;
	cpu_match::Fill(amd, cpu_match::AMD);
	cpu_match::Fill(intel, cpu_match::INTEL);
	const bool isAmd = Like(amd), isIntel = Like(intel);
	// not read off a real Intel: one that answers like neither still is no Ryzen
	Own = isAmd ? cpu_match::AMD : cpu_match::INTEL;
	Foreign = isAmd ? intel : amd;

	uint8_t* sites[2] = {};
	for (int k = 0; k < 2; ++k)
		if (!(sites[k] = Utils::Memory::SignatureScan("vphysics2.dll", SITES[k].Pattern)))
		{
			MESSAGE_ERROR("[cpu match] rsqrtps %d of the mesh cast not found (game update): off", k);
			return;
		}
	uint8_t* const stubs = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
	if (!stubs)
		return;
	void* unused[2] = {};
	for (int k = 0; k < 2; ++k)
	{
		Emit(stubs + 0x200 * k, sites[k], SITES[k].Register);
		if (MH_CreateHook(sites[k], stubs + 0x200 * k, &unused[k]) != MH_OK)
		{
			MESSAGE_ERROR("[cpu match] hook %d failed: off", k);
			return;
		}
	}
	// both or none
	if (MH_EnableHook(sites[0]) != MH_OK || MH_EnableHook(sites[1]) != MH_OK)
	{
		MH_DisableHook(sites[0]);
		MESSAGE_ERROR("[cpu match] hook not enabled: off");
		return;
	}
	Hooked = true;
	// every online server voted AMD (182 of 182, 12-18): an Intel client starts as AMD, else its first rides fall until 3 votes are in
	Swap = Own != cpu_match::AMD;
	MESSAGE_INFO("[cpu match] ready: this cpu answers rsqrtps like %s, wall casts start as %s", isAmd ? "AMD" : isIntel ? "Intel" : "neither table (taken for an Intel)", Now());
}

bool CpuMatch::Ready() { return Hooked; }
const char* CpuMatch::Now() { return cpu_match::NAMES[Swap ? 1 - Own : Own]; }
const char* CpuMatch::Other() { return cpu_match::NAMES[Swap ? Own : 1 - Own]; }
void CpuMatch::Switch() { Swap = !Swap; }
CpuMatch::Swapped::Swapped() { TestThread = GetCurrentThreadId(); }
CpuMatch::Swapped::~Swapped() { TestThread = 0; }
