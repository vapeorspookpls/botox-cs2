#include "skins_econ.h"
#include "composite_key.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

namespace
{
	using n_skins_econ::valid_ptr;
	using n_skins_paint::rule_t;

	struct kit_colors_t {
		int m_id;
		std::uint8_t m_rgb[ 12 ];
	};

	constexpr kit_colors_t k_kit_colors[] = {
#include "kit_colors.inc"
	};

	// CUtlVector< CompositeMaterialInputLooseVariable_t >::AddToTail element size ( imul 0x288, schema class size 0x288 )
	constexpr std::size_t k_loose_var_size = 0x288;
	constexpr std::size_t k_container_size = 0x138;
	// CBufferString empty inline state, the game's own constructors write it
	constexpr std::uint32_t k_buffer_string_flags = 0xC00000C8;
	// CompositeMaterialInputLooseVariableType_t LOOSE_VARIABLE_TYPE_COLOR4 ( schema enum )
	constexpr int k_loose_color4 = 9;
	constexpr std::size_t k_attr_size = 0x48;

	std::uint32_t o_var_type = 0, o_var_color = 0, o_def = 0, o_attr_list = 0, o_attr_vector = 0, o_attr_def = 0, o_attr_value = 0;

	using alloc_fn = void* ( * )( std::size_t );
	alloc_fn s_alloc = nullptr;

	std::mutex g_rules_mutex{ };
	std::vector< rule_t > g_rules{ };

	// owner thread of the build in progress; AddToTail runs inside that build on the same thread
	std::atomic< unsigned long > g_build_thread{ 0 };
	std::uint32_t g_build_colors[ 4 ]{ };
	int g_build_appended = 0;
	bool g_build_exposed = false;
	std::atomic< int > g_log_left{ 64 };

	bool item_def_kit( void* item, std::uint16_t& def, int& kit )
	{
		__try {
			auto* base = static_cast< std::uint8_t* >( item );
			def        = *reinterpret_cast< std::uint16_t* >( base + o_def );

			auto* vec       = base + o_attr_list + o_attr_vector;
			const int size  = *reinterpret_cast< int* >( vec );
			auto* const mem = *reinterpret_cast< std::uint8_t** >( vec + 8 );
			if ( size <= 0 || size > 64 || !valid_ptr( mem ) )
				return false;

			for ( int i = 0; i < size; i++ ) {
				auto* entry = mem + i * k_attr_size;
				if ( *reinterpret_cast< std::uint16_t* >( entry + o_attr_def ) == 6 ) {
					kit = static_cast< int >( *reinterpret_cast< float* >( entry + o_attr_value ) );
					return true;
				}
			}
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
		return false;
	}

	bool match_rule( void* item, rule_t& out, std::uint16_t& def, int& kit )
	{
		if ( !valid_ptr( item ) || !item_def_kit( item, def, kit ) || kit <= 0 )
			return false;

		const std::lock_guard lock( g_rules_mutex );
		for ( const auto& rule : g_rules ) {
			if ( rule.m_kit == kit && ( rule.m_def == def || ( rule.m_def == n_skins_paint::k_any_knife && n_skins_econ::is_knife_def( def ) ) ) ) {
				out = rule;
				return true;
			}
		}
		return false;
	}

	bool is_seed_var( const void* var )
	{
		__try {
			const char* name = *static_cast< const char* const* >( var );
			return valid_ptr( name ) && std::strcmp( name, "g_nRandomSeed" ) == 0;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	using add_fn = int( __fastcall* )( void*, void* );
	add_fn o_add           = nullptr;
	add_fn o_add_container = nullptr;

	// AddToTail moves the element ( name CUtlString ownership goes to the vector, tier0 heap ), source is never destructed
	void append_color( void* vector, int index, std::uint32_t color )
	{
		char* name = static_cast< char* >( s_alloc( 16 ) );
		if ( !name )
			return;
		std::memcpy( name, "g_vColor0", 10 );
		name[ 8 ] = static_cast< char >( '0' + index );

		alignas( 16 ) std::uint8_t entry[ k_loose_var_size ]{ };
		*reinterpret_cast< char** >( entry )                       = name;
		*reinterpret_cast< int* >( entry + o_var_type )             = k_loose_color4;
		*reinterpret_cast< std::uint32_t* >( entry + o_var_color ) = color;
		*reinterpret_cast< std::uint32_t* >( entry + 0x9C )        = k_buffer_string_flags;
		*reinterpret_cast< std::uint32_t* >( entry + 0x184 )       = k_buffer_string_flags;
		*reinterpret_cast< int* >( entry + 0x280 )                 = 0x200;
		o_add( vector, entry );
	}

	int __fastcall hk_add( void* vector, void* var )
	{
		const bool ours = !g_ctx.m_unloading && g_build_thread.load( ) == GetCurrentThreadId( ) && is_seed_var( var );
		const int index = o_add( vector, var );
		if ( !ours )
			return index;

		for ( int i = 0; i < 4; i++ )
			append_color( vector, i, g_build_colors[ i ] );
		g_build_appended++;
		return index;
	}

	// the request's first container is econ_instance ( holds the seed ). community kits copy exposed_params over it with their own
	// g_vColor0-3: same alias in the request replaces those by name, kits without it never read it
	int __fastcall hk_add_container( void* vector, void* container )
	{
		const bool ours = !g_ctx.m_unloading && g_build_thread.load( ) == GetCurrentThreadId( ) && g_build_appended > 0 && !g_build_exposed;
		const int index = o_add_container( vector, container );
		if ( !ours )
			return index;
		g_build_exposed = true;

		constexpr char k_alias[] = "exposed_params";
		char* alias = static_cast< char* >( s_alloc( sizeof( k_alias ) ) );
		if ( !alias )
			return index;
		std::memcpy( alias, k_alias, sizeof( k_alias ) );

		// +0 enabled, +4 source type ( 3 = loose variables ), +0xf0 alias, +0xf8 variable vector; moved into the request like the variables
		alignas( 16 ) std::uint8_t entry[ k_container_size ]{ };
		entry[ 0 ]                                         = 1;
		*reinterpret_cast< int* >( entry + 4 )             = 3;
		*reinterpret_cast< std::uint32_t* >( entry + 0xC ) = k_buffer_string_flags;
		*reinterpret_cast< char** >( entry + 0xF0 )        = alias;
		for ( int i = 0; i < 4; i++ )
			append_color( entry + 0xF8, i, g_build_colors[ i ] );
		o_add_container( vector, entry );
		return index;
	}

	// weapon, C_EconItemView* item, force, has custom visuals, null
	using build_fn = void( __fastcall* )( void*, void*, bool, bool, void* );
	build_fn o_build = nullptr;

	void __fastcall hk_build( void* weapon, void* item, bool force, bool custom, void* a5 )
	{
		rule_t rule{ };
		std::uint16_t def = 0;
		int kit           = 0;
		if ( g_ctx.m_unloading || !match_rule( item, rule, def, kit ) ) {
			o_build( weapon, item, force, custom, a5 );
			return;
		}

		unsigned long expected = 0;
		if ( !g_build_thread.compare_exchange_strong( expected, GetCurrentThreadId( ) ) ) {
			if ( g_log_left-- > 0 )
				MESSAGE_INFO( "[f_skins] paint build def %u kit %d skipped: other build in progress", def, kit );
			o_build( weapon, item, force, custom, a5 );
			return;
		}

		std::memcpy( g_build_colors, rule.m_colors, sizeof( g_build_colors ) );
		g_build_appended = 0;
		g_build_exposed  = false;
		o_build( weapon, item, force, custom, a5 );
		const int appended = g_build_appended;
		g_build_thread     = 0;

		if ( g_log_left-- > 0 )
			MESSAGE_INFO( "[f_skins] paint build item %p def %u kit %d: g_vColor0-3 appended %d time(s) exposed %d ( 0 = not seen, colours not applied )",
			              item, def, kit, appended, g_build_exposed ? 1 : 0 );
	}

	// composite request: +0 model handle
	using hash_fn = std::uint32_t( __fastcall* )( const std::uint64_t*, bool );
	hash_fn o_hash = nullptr;

	std::uint32_t __fastcall hk_hash( const std::uint64_t* request, bool force )
	{
		return n_skins_paint::composite_key( o_hash( request, force ), *request );
	}
}

bool n_skins_paint::setup( )
{
	// before the colour layout gates: skins need it with colours off too
	HooksManager::CreateHook( "CompositeMaterialHash", "client.dll", k_composite_hash_sig, false, &o_hash, reinterpret_cast< void* >( hk_hash ) );

	const auto get = []( const char* cls, const char* name, std::uint32_t& out ) {
		out = SchemaManager::GetOffset( cls, name );
		if ( !out )
			MESSAGE_ERROR( "[f_skins] schema %s::%s missing", cls, name );
		return out != 0;
	};

	bool ok = get( "CompositeMaterialInputLooseVariable_t", "m_nVariableType", o_var_type );
	ok &= get( "CompositeMaterialInputLooseVariable_t", "m_cValueColor4", o_var_color );
	ok &= get( "C_EconItemView", "m_iItemDefinitionIndex", o_def );
	ok &= get( "C_EconItemView", "m_AttributeList", o_attr_list );
	ok &= get( "CAttributeList", "m_Attributes", o_attr_vector );
	ok &= get( "CEconItemAttribute", "m_iAttributeDefinitionIndex", o_attr_def );
	ok &= get( "CEconItemAttribute", "m_flValue", o_attr_value );

	if ( const HMODULE tier0 = GetModuleHandleA( "tier0.dll" ) )
		s_alloc = reinterpret_cast< alloc_fn >( GetProcAddress( tier0, "MemAlloc_AllocFunc" ) );

	// layout the hooks rely on ( client 1.42 static schema: type +0x40, color4 +0x8c )
	if ( !ok || !s_alloc || o_var_type != 0x40 || o_var_color != 0x8C ) {
		MESSAGE_ERROR( "[f_skins] custom paint colours off: loose variable layout changed ( type +0x%x color4 +0x%x )", o_var_type, o_var_color );
		return false;
	}

	ok = HooksManager::CreateHook( "CompositeMaterialInput_AddToTail", "client.dll", k_add_loose_var_sig, false, &o_add, reinterpret_cast< void* >( hk_add ) );
	ok = ok && HooksManager::CreateHook( "CompositeMaterialContainer_AddToTail", "client.dll", k_add_container_sig, false, &o_add_container,
	                                     reinterpret_cast< void* >( hk_add_container ) );
	ok = ok && HooksManager::CreateHook( "CreateWeaponComposite", "client.dll", k_create_composite_sig, false, &o_build, reinterpret_cast< void* >( hk_build ) );
	return ok;
}

void n_skins_paint::publish( const std::vector< rule_t >& rules )
{
	const std::lock_guard lock( g_rules_mutex );
	if ( rules == g_rules )
		return;

	g_rules = rules;
	g_log_left = 64;

	// colour picker drags change the rules every frame
	static unsigned long long next_log = 0;
	if ( GetTickCount64( ) < next_log )
		return;
	next_log = GetTickCount64( ) + 1000;
	for ( const auto& rule : g_rules )
		MESSAGE_INFO( "[f_skins] paint rule def %u kit %d colours %08x %08x %08x %08x", rule.m_def, rule.m_kit, rule.m_colors[ 0 ], rule.m_colors[ 1 ],
		              rule.m_colors[ 2 ], rule.m_colors[ 3 ] );
}

// colours of the kit's paint vmat ( gen_kit_colors.py ); weapon kits only, glove palettes are not in the table
bool n_skins::get_actual_colors( int paint_kit, paint_colors_t& out )
{
	const auto it = std::lower_bound( std::begin( k_kit_colors ), std::end( k_kit_colors ), paint_kit,
	                                  []( const kit_colors_t& row, int key ) { return row.m_id < key; } );
	if ( it == std::end( k_kit_colors ) || it->m_id != paint_kit )
		return false;

	out = { };
	for ( int i = 0; i < 4; i++ )
		for ( int c = 0; c < 3; c++ )
			out.m_rgb[ i ][ c ] = static_cast< float >( it->m_rgb[ i * 3 + c ] );
	return true;
}

// cs2 stickers are compiled resources ( "stickers/%s.vmat" ): no runtime image -> sticker path, the picked sticker stays on
std::string n_sticker_import::status( const std::string& path )
{
	if ( path.empty( ) )
		return { };

	std::error_code ec{ };
	if ( !std::filesystem::exists( std::filesystem::path( path ), ec ) )
		return "file not found";
	return "not supported on cs2, picked sticker used";
}
