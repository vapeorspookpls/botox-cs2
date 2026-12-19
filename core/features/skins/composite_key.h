#pragma once
#include <cstdint>

namespace n_skins_paint
{
	// game key of a finished skin material ( client 0x1814d0e50 ) = kit + wear + seed + quality, no weapon model: another knife with the same
	// kit gets the old knife's materials, they fit nothing on it = default skin, update button asks with the same key. 0 = not cached
	constexpr const char* k_composite_hash_sig = "40 55 57 48 8D 6C 24 98 48 81 EC 68 01 00 00 80 79 78 00 48 8B F9 74 ? 80 3D ? ? ? ? 00 74";

	inline std::uint32_t composite_key( std::uint32_t hash, std::uint64_t model )
	{
		if ( !hash || !model )
			return hash;
		const std::uint64_t mixed = ( model >> 3 ) * 0x9E3779B97F4A7C15ull;
		const std::uint32_t key   = hash ^ static_cast< std::uint32_t >( mixed >> 32 );
		return key ? key : hash;
	}
}
