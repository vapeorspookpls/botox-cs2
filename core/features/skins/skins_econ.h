#pragma once
#include "../../menu/menu_deps.h"
#include "../features.h"

#include <cstdint>
#include <vector>

namespace n_skins_econ
{
	inline bool valid_ptr( const void* p )
	{
		const auto a = reinterpret_cast< std::uintptr_t >( p );
		return a >= 0x10000 && a < 0x7FFFFFFF0000ull;
	}

	inline bool is_knife_def( std::uint16_t def ) { return def == 41 || def == 42 || def == 59 || ( def >= 500 && def <= 526 ); }

	// "weapon_knife_karambit" for 507, null = no knife we know. huds: our knives keep the stock vdata, its m_szName is the stock knife
	const char* knife_class( std::uint16_t def );

	// raw paint / sticker kit fields, copied out under SEH
	struct kit_raw_t {
		int m_id;
		int m_rarity;
		bool m_legacy;
		char m_name[ 96 ];
		char m_token[ 128 ];
	};

	// CEconItemSchema, null until client built it
	void* item_schema( );

	// CPaintKit* for id, null if unknown
	void* find_paint_kit( int id );
	bool paint_kit_legacy( int id );

	// fill out[ ] from the schema maps, returns count ( 0 = schema not ready )
	int read_paint_kits( kit_raw_t* out, int max );
	int read_sticker_kits( kit_raw_t* out, int max );

	// ILocalize::Find, null on miss
	const char* localize( const char* token );

	void* create_interface( const char* module, const char* name );
}

// custom paint colours: g_vColor0..3 loose variables added to the weapon composite build ( skins_paint.cpp )
namespace n_skins_paint
{
	constexpr std::uint16_t k_any_knife = 0xFFFF;

	struct rule_t {
		std::uint16_t m_def;
		int m_kit;
		std::uint32_t m_colors[ 4 ]; // r | g << 8 | b << 16 | a << 24
		bool operator==( const rule_t& ) const = default;
	};

	bool setup( );
	// game thread, replaces the rule set the build hook matches against ( item def + paint kit attribute )
	void publish( const std::vector< rule_t >& rules );
}
