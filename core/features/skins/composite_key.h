#pragma once
#include <cstdint>

namespace n_skins_paint
{
	// game key of a finished skin material ( client 0x1814d0e50 ) = kit + wear + seed + quality, no weapon model: another knife with the same
	// kit gets the old knife's materials, they fit nothing on it = default skin, update button asks with the same key. 0 = not cached
	constexpr const char* k_composite_hash_sig = "40 55 57 48 8D 6C 24 98 48 81 EC 68 01 00 00 80 79 78 00 48 8B F9 74 ? 80 3D ? ? ? ? 00 74";

	// in-game weapon build, the one regen( ) calls. BuildModernWeaponSkinMaterial is menu / preview panels only
	constexpr const char* k_create_composite_sig =
		"48 85 C9 0F 84 ? ? ? ? 55 56 57 41 56 41 57 48 8D AC 24 ? ? ? ? 48 81 EC ? ? ? ? 48 8B 05 ? ? ? ? 45 0F B6 F9 45 0F B6 F0";
	// CUtlVector AddToTail, same code but the element size: loose variable 0x288, input container 0x138
	constexpr const char* k_add_loose_var_sig =
		"48 89 6C 24 18 48 89 7C 24 20 41 56 48 83 EC 20 48 63 29 4C 8B F2 48 8B F9 3B 69 10 0F 85 ? ? ? ? F7 41 14 00 00 00 40 0F "
		"85 ? ? ? ? 8B 49 10 48 89 5C 24 30 48 89 74 24 38 81 F9 FE FF FF 7F 7E 0B BA 01 00 00 00 FF 15 ? ? ? ? 8B 4F 10 41 B9 88 "
		"02 00 00";
	constexpr const char* k_add_container_sig =
		"48 89 6C 24 18 48 89 7C 24 20 41 56 48 83 EC 20 48 63 29 4C 8B F2 48 8B F9 3B 69 10 0F 85 ? ? ? ? F7 41 14 00 00 00 40 0F "
		"85 ? ? ? ? 8B 49 10 48 89 5C 24 30 48 89 74 24 38 81 F9 FE FF FF 7F 7E 0B BA 01 00 00 00 FF 15 ? ? ? ? 8B 4F 10 41 B9 38 "
		"01 00 00";

	inline std::uint32_t composite_key( std::uint32_t hash, std::uint64_t model )
	{
		if ( !hash || !model )
			return hash;
		const std::uint64_t mixed = ( model >> 3 ) * 0x9E3779B97F4A7C15ull;
		const std::uint32_t key   = hash ^ static_cast< std::uint32_t >( mixed >> 32 );
		return key ? key : hash;
	}
}
