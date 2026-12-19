#include "chud.h"
#include "../view/view.h"
#include "../hud/hud.h"
#include "../skins/skins_econ.h"

#include <algorithm>
#include <cstring>

namespace
{
	struct event_key_t {
		std::uint32_t m_hash, m_pad;
		const char* m_name;
	};

	/* tier1 MurmurHash2LowerCase, GameEventKeySymbol_t seed ( same as hud.cpp ) */
	std::uint32_t murmur2_lower( const char* text, const std::uint32_t seed )
	{
		char lower[ 128 ]{ };
		std::uint32_t length = 0;
		for ( ; text[ length ] && length < sizeof( lower ) - 1; ++length ) {
			const char c    = text[ length ];
			lower[ length ] = c >= 'A' && c <= 'Z' ? static_cast< char >( c + 32 ) : c;
		}

		constexpr std::uint32_t m = 0x5bd1e995;
		std::uint32_t h           = seed ^ length;
		const auto* data          = reinterpret_cast< const unsigned char* >( lower );
		while ( length >= 4 ) {
			std::uint32_t k = 0;
			std::memcpy( &k, data, 4 );
			k *= m;
			k ^= k >> 24;
			k *= m;
			h *= m;
			h ^= k;
			data += 4;
			length -= 4;
		}
		switch ( length ) {
		case 3: h ^= static_cast< std::uint32_t >( data[ 2 ] ) << 16; [[fallthrough]];
		case 2: h ^= static_cast< std::uint32_t >( data[ 1 ] ) << 8; [[fallthrough]];
		case 1:
			h ^= data[ 0 ];
			h *= m;
		}
		h ^= h >> 13;
		h *= m;
		h ^= h >> 15;
		return h;
	}

	/* CGameEvent vtable[10] = GetString( key, default ): client 0x1809e8bb0 -> KV3 lookup 0x1819bd8d0, returns the default on miss */
	const char* seh_event_string( void* event, const event_key_t* key )
	{
		__try {
			return reinterpret_cast< const char* ( __fastcall* )( void*, const event_key_t*, const char* ) >( ( *static_cast< void*** >( event ) )[ 10 ] )(
				event, key, "" );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return "";
		}
	}

	std::string event_string( void* event, const char* key )
	{
		const event_key_t symbol{ murmur2_lower( key, 0x31415926 ), 0u, key };
		const char* value = event ? seh_event_string( event, &symbol ) : nullptr;
		if ( !value || IsBadStringPtrA( value, 128 ) )
			return { };
		return std::string( value, strnlen( value, 127 ) );
	}

	bool g_restore_done = false;
	bool g_logged_death = false;
}

/* ---- shared helpers ---- */

bool n_chud_impl::ejecting( ) { return g_ctx.m_unloading.load( ); }

bool n_chud_impl::in_game( ) { return Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( ) && EntitySystem::pEntitySystem; }

float n_chud_impl::real_time( ) { return static_cast< float >( static_cast< double >( GetTickCount64( ) ) / 1000.0 ); }

void n_chud_impl::run( const std::string& js ) { n_view::run_hud_script( js.c_str( ) ); }

void n_chud_impl::replace_all( std::string& s, const std::string& find, const std::string& sub )
{
	for ( size_t pos = 0;; pos += sub.length( ) ) {
		pos = s.find( find, pos );
		if ( pos == std::string::npos )
			break;
		s.erase( pos, find.length( ) );
		s.insert( pos, sub );
	}
}

std::string n_chud_impl::escape_js( const std::string& in )
{
	std::string out;
	out.reserve( in.length( ) + 8 );
	for ( char c : in ) {
		if ( c == '\'' || c == '\\' )
			out.push_back( '\\' );
		if ( c == '\n' || c == '\r' )
			continue;
		out.push_back( c );
	}
	return out;
}

/* C_BaseEntity m_nSubclassID + 8 = weapon vdata ptr ( client 0x1807cc5d0: mov rax,[rcx+388h], subclass id 0x380 ) */
void* n_chud_impl::weapon_vdata( C_BaseEntity* weapon )
{
	static const std::uint32_t subclass = SchemaManager::GetOffset( "C_BaseEntity", "m_nSubclassID" );
	static bool logged                  = false;
	if ( !logged ) {
		logged = true;
		MESSAGE_INFO( "[f_chud] weapon vdata at m_nSubclassID 0x%x + 8 ( expect 0x388 )", subclass );
	}
	if ( !weapon || !subclass )
		return nullptr;
	void* const vdata = *reinterpret_cast< void** >( reinterpret_cast< std::uintptr_t >( weapon ) + subclass + 8 );
	return vdata && !IsBadReadPtr( vdata, 0x800 ) ? vdata : nullptr;
}

/* CCSWeaponBaseVData m_szName ( CGlobalSymbol = const char* ) */
std::string n_chud_impl::weapon_short_name( C_BaseEntity* weapon, void* vdata )
{
	if ( const char* const knife = n_skins_econ::knife_class( static_cast< std::uint16_t >( weapon_def_index( weapon ) ) ) )
		return knife + 7;
	const char* const* name = field< const char* >( vdata, "CCSWeaponBaseVData", "m_szName" );
	if ( !name || !*name || IsBadStringPtrA( *name, 64 ) )
		return { };
	std::string text( *name, strnlen( *name, 63 ) );
	if ( text.rfind( "weapon_", 0 ) == 0 )
		text.erase( 0, 7 );
	return text;
}

int n_chud_impl::weapon_gear_slot( void* vdata )
{
	const int* slot = field< int >( vdata, "CCSWeaponBaseVData", "m_GearSlot" );
	return slot ? *slot : -1;
}

int n_chud_impl::weapon_max_clip( void* vdata )
{
	const int* clip = field< int >( vdata, "CBasePlayerWeaponVData", "m_iMaxClip1" );
	return clip ? *clip : 0;
}

int n_chud_impl::weapon_clip( C_BaseEntity* weapon )
{
	const int* clip = field< int >( weapon, "C_BasePlayerWeapon", "m_iClip1" );
	return clip ? *clip : -1;
}

int n_chud_impl::weapon_reserve( C_BaseEntity* weapon )
{
	const int* reserve = field< int >( weapon, "C_BasePlayerWeapon", "m_pReserveAmmo" );
	return reserve ? reserve[ 0 ] : 0;
}

int n_chud_impl::weapon_def_index( C_BaseEntity* weapon )
{
	return weapon ? static_cast< int >( weapon->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( ) ) : -1;
}

int n_chud_impl::weapon_handles( C_CSPlayerPawn* pawn, std::uint32_t* out, const int max )
{
	CPlayer_WeaponServices* const services = pawn ? pawn->GetWeaponServices( ) : nullptr;
	const auto* weapons                    = field< std::uint8_t >( services, "CPlayer_WeaponServices", "m_hMyWeapons" );
	if ( !weapons )
		return 0;
	const int count            = *reinterpret_cast< const int* >( weapons );
	const auto* const* handles = reinterpret_cast< const std::uint32_t* const* >( weapons + 8 );
	int n                      = 0;
	for ( int i = 0; *handles && i < count && i < 64 && n < max; ++i )
		out[ n++ ] = ( *handles )[ i ];
	return n;
}

std::uint32_t n_chud_impl::active_weapon_handle( C_CSPlayerPawn* pawn )
{
	CPlayer_WeaponServices* const services = pawn ? pawn->GetWeaponServices( ) : nullptr;
	const std::uint32_t* handle            = field< std::uint32_t >( services, "CPlayer_WeaponServices", "m_hActiveWeapon" );
	return handle ? *handle : 0xFFFFFFFFu;
}

std::string n_chud_impl::player_name( const int index )
{
	if ( index < 1 || index > 64 )
		return { };
	C_BaseEntity* const entity = EntitySystem::GetEntityByIndex( index );
	if ( !entity || !entity->IsEntityPlayerController( ) )
		return { };
	const char* name = reinterpret_cast< CCSPlayerController* >( entity )->GetName( );
	if ( !name || IsBadStringPtrA( name, 128 ) )
		return { };
	return std::string( name, strnlen( name, 127 ) );
}

/* ---- module ---- */

void f_chud::setup( ) { n_chud_impl::hud_font_setup( ); }

/* unload thread: the game thread runs every restore on its next OnPaint ( panorama + console are game thread only ) */
void f_chud::shutdown( )
{
	for ( int i = 0; i < 100 && !g_restore_done; ++i )
		Sleep( 10 );
	n_chud_impl::hud_font_shutdown( );
}

void f_chud::on_frame_stage( int ) { }

void f_chud::on_override_view( CViewSetup* ) { }

void f_chud::on_paint( )
{
	if ( g_ctx.m_unloading ) {
		if ( !g_restore_done ) {
			n_chud_impl::chud_frame( true );
			n_chud_impl::mc_paint( true );
			n_chud_impl::stock_hide_frame( false );
			n_chud_impl::hud_font_frame( true );
			g_restore_done = true;
		}
		return;
	}

	n_chud_impl::hud_font_frame( false );
	n_chud_impl::chud_frame( false );
	n_chud_impl::mc_paint( false );
	/* f_view drops queued js outside a game: hidden state only moves in game */
	if ( n_chud_impl::in_game( ) )
		n_chud_impl::stock_hide_frame( n_chud_impl::mc_enabled( ) );
}

void f_chud::on_render( ImDrawList* list )
{
	if ( g_ctx.m_unloading ) {
		n_chud_impl::mc_release( );
		return;
	}
	n_chud_impl::mc_render( list );
}

void f_chud::on_create_move( CUserCmd* ) { }

void f_chud::on_event( void* event, const char* name )
{
	if ( g_ctx.m_unloading || !event || !name )
		return;

	if ( !std::strcmp( name, "round_start" ) ) {
		n_chud_impl::chud_round_start( );
		return;
	}
	if ( std::strcmp( name, "player_death" ) )
		return;

	const bool chud = GET_VARIABLE( g_variables.m_chud_hud, bool );
	const bool mc   = n_chud_impl::mc_enabled( );
	if ( !chud && !mc )
		return;

	/* userid / attacker = player slot, controller entity = slot + 1 ( bullets.cpp ) */
	const int victim_id   = n_hud::event_int( event, "userid", -1 ) + 1;
	const int attacker_id = n_hud::event_int( event, "attacker", -1 ) + 1;
	const std::string weapon = event_string( event, "weapon" );

	CCSPlayerController* const local = CCSPlayerController::GetLocalPlayer( );
	const int local_id               = local ? EntitySystem::GetEntityIndex( reinterpret_cast< C_BaseEntity* >( local ) ) : -1;

	const std::string victim   = n_chud_impl::player_name( victim_id );
	const std::string attacker = n_chud_impl::player_name( attacker_id );
	const bool has_attacker    = !attacker.empty( ) && attacker_id != victim_id;
	const bool headshot        = n_hud::event_int( event, "headshot", 0 ) != 0;
	/* cs2 player_death carries the killer-airborne flag itself ( csgo traced it: n_air_wings::killer_in_air ) */
	const bool in_air = has_attacker && n_hud::event_int( event, "attackerinair", 0 ) != 0;

	if ( !g_logged_death ) {
		g_logged_death = true;
		MESSAGE_INFO( "[f_chud] player_death: victim %d \"%s\" attacker %d \"%s\" weapon \"%s\" hs %d air %d local %d", victim_id, victim.c_str( ),
		              attacker_id, attacker.c_str( ), weapon.c_str( ), headshot, in_air, local_id );
	}

	if ( chud && !victim.empty( ) )
		n_chud_impl::chud_on_death( has_attacker ? attacker : std::string( ), victim, weapon, headshot,
		                            attacker_id == local_id || victim_id == local_id, has_attacker && attacker_id == local_id, in_air );
	if ( mc )
		n_chud_impl::mc_on_death( attacker_id, victim_id, weapon.c_str( ) );
}

void f_chud::on_level_init( const char* ) { n_chud_impl::chud_level_init( ); }

void f_chud::on_level_shutdown( ) { n_chud_impl::chud_level_init( ); }
