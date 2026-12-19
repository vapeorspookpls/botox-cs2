#include "chud.h"
#include "chud_hud_js.h"
#include "chud_gun_svg.h"
#include "../hud/spectator_shim.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <utility>
#include <vector>

/* botox csgo hacks/chud_hud 1:1 on cs2 panorama. chat column not ported ( no cs2 chat feed / key hook ): stock HudChat stays */
using namespace n_chud_impl;

namespace
{
	struct row_t {
		int m_id{ };
		float m_death_time{ };
		bool m_keep{ };
	};

	struct kill_t {
		std::string m_attacker{ }, m_victim{ }, m_weapon{ };
		bool m_headshot{ }, m_local_involved{ }, m_local_killer{ }, m_in_air{ };
	};

	struct state_t {
		bool m_inited = false, m_built = false;
		float m_ready_at = 0.f; /* in game since: the CSGOHud tree gets a moment before the install */

		int m_old_health = -1, m_old_clip = -1, m_old_reserve = -1, m_old_max_clip = -1;
		int m_old_layout = -1, m_pending_layout = -1;
		float m_style_settle_time = 0.f;
		unsigned int m_old_colors = 0u;
		std::string m_old_weapons{ }, m_old_active_row{ }, m_old_spectators{ };
		int m_old_killfeed_top = -1;
		unsigned long long m_next_killfeed_push = 0ull;

		std::deque< kill_t > m_pending_kills{ };
		int m_next_row_id = 0;
		std::deque< row_t > m_kill_rows{ };

		float m_next_hide_pass = 0.f, m_next_nuke_pass = 0.f;
		int m_old_team = -1;
	} g{ };

	/* stock hud nuke shared with the minecraft hud: one owner of the hidden state */
	bool g_stock_hidden_by_chud = false;
	bool g_stock_hidden_by_mc   = false;
	float g_mc_next_nuke        = 0.f;

	std::string hex( const c_color& color )
	{
		char buf[ 16 ]{ };
		sprintf_s( buf, "#%02x%02x%02x%02x", static_cast< unsigned int >( color[ 0 ] ), static_cast< unsigned int >( color[ 1 ] ),
		           static_cast< unsigned int >( color[ 2 ] ), static_cast< unsigned int >( color[ 3 ] ) );
		return std::string( buf );
	}

	const char* font_name( int index )
	{
		static const char* fonts[] = { "Stratum2",    "Stratum2 Bold", "Stratum2 Black", "Stratum2 Light",  "Stratum2 Medium", "Stratum2 Condensed",
			                           "Stratum2 Mono", "Stratum2 Bold Monodigit", "Arial", "Arial Black", "Verdana", "Tahoma", "Consolas",
			                           "Courier New", "Segoe UI", "Trebuchet MS", "Georgia", "Times New Roman", "Impact", "Comic Sans MS" };
		return fonts[ std::clamp( index, 0, static_cast< int >( std::size( fonts ) ) - 1 ) ];
	}

	std::string active_font_raw( )
	{
		const auto& custom = GET_VARIABLE( g_variables.m_chud_hud_font_custom, std::string );
		if ( !custom.empty( ) )
			return custom;
		return font_name( GET_VARIABLE( g_variables.m_chud_hud_font, int ) );
	}

	std::string g_live_css{ }; /* css family for the picked font, set by live_register_font( ) */

	std::string active_font( ) { return "\"" + escape_js( g_live_css.empty( ) ? active_font_raw( ) : g_live_css ) + "\""; }

	std::string font_nudge( )
	{
		const auto x = GET_VARIABLE( g_variables.m_chud_hud_font_nudge_x, float );
		const auto y = GET_VARIABLE( g_variables.m_chud_hud_font_nudge_y, float );
		if ( x == 0.f && y == 0.f )
			return "";
		char buf[ 96 ]{ };
		sprintf_s( buf, "transform: translate3d(%.0fpx, %.0fpx, 0px);", x, y );
		return buf;
	}

	std::string shadow_color( ) { return hex( GET_VARIABLE( g_variables.m_chud_hud_shadow_color, c_color ) ); }

	std::string text_shadow( )
	{
		if ( !GET_VARIABLE( g_variables.m_chud_hud_shadow, bool ) )
			return "";
		char buf[ 128 ]{ };
		sprintf_s( buf, "text-shadow: %.0fpx %.0fpx %.0fpx 1.0 %s;", GET_VARIABLE( g_variables.m_chud_hud_shadow_x, float ),
		           GET_VARIABLE( g_variables.m_chud_hud_shadow_y, float ), GET_VARIABLE( g_variables.m_chud_hud_shadow_blur, float ), shadow_color( ).c_str( ) );
		return buf;
	}

	std::string img_shadow( )
	{
		if ( !GET_VARIABLE( g_variables.m_chud_hud_shadow, bool ) )
			return "";
		char buf[ 128 ]{ };
		sprintf_s( buf, "img-shadow: %.0fpx %.0fpx %.0fpx 1.0 %s;", GET_VARIABLE( g_variables.m_chud_hud_shadow_x, float ),
		           GET_VARIABLE( g_variables.m_chud_hud_shadow_y, float ), GET_VARIABLE( g_variables.m_chud_hud_shadow_blur, float ), shadow_color( ).c_str( ) );
		return buf;
	}

	std::string box_shadow( )
	{
		if ( !GET_VARIABLE( g_variables.m_chud_hud_shadow, bool ) )
			return "";
		char buf[ 128 ]{ };
		sprintf_s( buf, "box-shadow: %s %.0fpx %.0fpx %.0fpx %.0fpx;", shadow_color( ).c_str( ), GET_VARIABLE( g_variables.m_chud_hud_shadow_x, float ),
		           GET_VARIABLE( g_variables.m_chud_hud_shadow_y, float ), GET_VARIABLE( g_variables.m_chud_hud_shadow_blur, float ),
		           GET_VARIABLE( g_variables.m_chud_hud_shadow_spread, float ) );
		return buf;
	}

	std::string font_px( int base )
	{
		const auto scale = GET_VARIABLE( g_variables.m_chud_hud_font_scale, float );
		int px           = static_cast< int >( base * scale / 100.f + 0.5f );
		return std::to_string( std::max( px, 1 ) );
	}

	std::string lower( std::string s )
	{
		std::transform( s.begin( ), s.end( ), s.begin( ), []( unsigned char c ) { return static_cast< char >( std::tolower( c ) ); } );
		return s;
	}

	bool is_shipped_family( const std::string& family )
	{
		const std::string l = lower( family );
		return l.rfind( "stratum2", 0 ) == 0 || l.rfind( "noto", 0 ) == 0 || l == "symbols";
	}

	std::vector< std::string > font_files_for_family( const std::string& family )
	{
		if ( family.empty( ) || is_shipped_family( family ) )
			return { };

		const std::string lower_family = lower( family );
		std::vector< std::string > result;

		for ( const auto root : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER } ) {
			HKEY key = nullptr;
			if ( RegOpenKeyExA( root, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts", 0, KEY_READ, &key ) != ERROR_SUCCESS )
				continue;

			for ( DWORD index = 0;; ++index ) {
				char name[ 512 ]{ };
				BYTE data[ 512 ]{ };
				DWORD name_size = sizeof( name ), data_size = sizeof( data ) - 1, type = 0;

				const auto status = RegEnumValueA( key, index, name, &name_size, nullptr, &type, data, &data_size );
				if ( status == ERROR_NO_MORE_ITEMS )
					break;
				if ( status != ERROR_SUCCESS || type != REG_SZ )
					continue;

				std::string entry = name;
				if ( const auto paren = entry.find( " (" ); paren != std::string::npos )
					entry.erase( paren );
				entry = lower( entry );

				bool match = false;
				for ( size_t start = 0; start <= entry.length( ) && !match; ) {
					const auto amp         = entry.find( " & ", start );
					const std::string part = entry.substr( start, amp == std::string::npos ? std::string::npos : amp - start );
					match                  = ( part == lower_family || part.rfind( lower_family + " ", 0 ) == 0 );
					if ( amp == std::string::npos )
						break;
					start = amp + 3;
				}
				if ( !match )
					continue;

				const std::string value = reinterpret_cast< const char* >( data );
				for ( size_t start = 0; start <= value.length( ); ) {
					const auto comma = value.find( ',', start );
					std::string file = value.substr( start, comma == std::string::npos ? std::string::npos : comma - start );
					if ( const auto slash = file.find_last_of( "\\/" ); slash != std::string::npos )
						file.erase( 0, slash + 1 );
					while ( !file.empty( ) && file.front( ) == ' ' )
						file.erase( 0, 1 );
					if ( !file.empty( ) && std::find( result.begin( ), result.end( ), file ) == result.end( ) )
						result.push_back( file );
					if ( comma == std::string::npos )
						break;
					start = comma + 1;
				}
			}
			RegCloseKey( key );
		}
		return result;
	}

	/* live font, no fonts.conf / restart: files -> panorama's fontconfig app set via hud_font's queue. var = file display name
	   ( menu list ) -> that file, css = family fontconfig read from it; anything else -> every registry file of that family */
	std::string g_live_name{ };
	std::atomic< bool > g_live_reapply{ false };
	std::atomic< bool > g_force_update{ false };

	void live_register_font( )
	{
		const std::string family = active_font_raw( );
		if ( family == g_live_name && !g_live_reapply.exchange( false ) )
			return;
		g_live_name = family;
		g_live_css  = family;

		for ( const auto& file : g_fonts.m_font_files )
			if ( _stricmp( file.m_display_name.c_str( ), family.c_str( ) ) == 0 ) {
				const std::string got = hud_font_add_file( file.m_full_path );
				if ( !got.empty( ) )
					g_live_css = got;
				MESSAGE_INFO( "[f_chud] chud font \"%s\" -> css family \"%s\"", family.c_str( ), g_live_css.c_str( ) );
				return;
			}

		char windir[ MAX_PATH ]{ }, user[ MAX_PATH ]{ };
		ExpandEnvironmentStringsA( "%WINDIR%\\Fonts\\", windir, MAX_PATH );
		ExpandEnvironmentStringsA( "%LOCALAPPDATA%\\Microsoft\\Windows\\Fonts\\", user, MAX_PATH );

		for ( const auto& file : font_files_for_family( family ) ) {
			for ( const char* dir : { windir, user } ) {
				const std::string path = std::string( dir ) + file;
				if ( GetFileAttributesA( path.c_str( ) ) == INVALID_FILE_ATTRIBUTES )
					continue;
				hud_font_add_file( path );
				break;
			}
		}
	}

	/* weapon item class shared by several defs ( items_game ids, cs2 1.42.0.1 ) */
	const std::pair< const char*, const char* >* shared_class_look( int def )
	{
		static const std::vector< std::pair< int, std::pair< const char*, const char* > > > table = {
			{ 61, { "usp_silencer", "usp-s" } },
			{ 60, { "m4a1_silencer", "m4a1-s" } },
			{ 63, { "cz75a", "cz75-auto" } },
			{ 64, { "revolver", "r8 revolver" } },
			{ 23, { "mp5sd", "mp5-sd" } },
			{ 42, { "knife", "knife" } },
			{ 59, { "knife_t", "knife" } },
			{ 41, { "knife", "golden knife" } },
			{ 500, { "bayonet", "bayonet" } },
			{ 503, { "knife_css", "classic knife" } },
			{ 505, { "knife_flip", "flip knife" } },
			{ 506, { "knife_gut", "gut knife" } },
			{ 507, { "knife_karambit", "karambit" } },
			{ 508, { "knife_m9_bayonet", "m9 bayonet" } },
			{ 509, { "knife_tactical", "huntsman knife" } },
			{ 512, { "knife_falchion", "falchion knife" } },
			{ 514, { "knife_survival_bowie", "bowie knife" } },
			{ 515, { "knife_butterfly", "butterfly knife" } },
			{ 516, { "knife_push", "shadow daggers" } },
			{ 517, { "knife_cord", "paracord knife" } },
			{ 518, { "knife_canis", "survival knife" } },
			{ 519, { "knife_ursus", "ursus knife" } },
			{ 520, { "knife_gypsy_jackknife", "navaja knife" } },
			{ 521, { "knife_outdoor", "nomad knife" } },
			{ 522, { "knife_stiletto", "stiletto knife" } },
			{ 523, { "knife_widowmaker", "talon knife" } },
			{ 525, { "knife_skeleton", "skeleton knife" } },
		};
		for ( const auto& [ index, look ] : table )
			if ( index == def )
				return &look;
		return nullptr;
	}

	int killfeed_icon_width( const std::string& weapon )
	{
		static const std::vector< std::pair< std::vector< std::string >, int > > table = {
			{ { "hegrenade", "flashbang", "smokegrenade", "molotov", "incgrenade", "decoy", "firebomb", "diversion" }, 34 },
			{ { "knife", "bayonet", "knife_t", "knife_karambit", "knife_m9_bayonet", "knife_butterfly", "knife_flip", "knife_gut", "knife_tactical",
			    "knife_falchion", "knife_survival_bowie", "knife_push", "knife_ursus", "knife_gypsy_jackknife", "knife_stiletto", "knife_widowmaker",
			    "knife_css", "knife_cord", "knife_canis", "knife_outdoor", "knife_skeleton", "taser" },
			  58 },
			{ { "glock", "usp_silencer", "hkp2000", "p250", "fiveseven", "tec9", "cz75a", "elite", "deagle", "revolver" }, 52 },
			{ { "mac10", "mp9", "mp7", "mp5sd", "ump45", "p90", "bizon" }, 66 },
			{ { "nova", "xm1014", "mag7", "sawedoff" }, 72 },
			{ { "ak47", "m4a1", "m4a1_silencer", "famas", "galilar", "aug", "sg556" }, 84 },
			{ { "awp", "ssg08", "scar20", "g3sg1", "m249", "negev" }, 96 },
		};
		for ( const auto& [ names, width ] : table )
			for ( const auto& name : names )
				if ( weapon == name )
					return width;
		return 70;
	}

	/* air row gun box at the k_add_kill gun height ( scaleform icon swap is csgo only ) */
	int killfeed_gun_width( const std::string& weapon )
	{
		constexpr float k_gun_h = 26.f;
		if ( const auto* svg = n_chud_gun_svg::find( weapon ) )
			return static_cast< int >( std::lround( k_gun_h * svg->m_w / svg->m_h ) );
		return killfeed_icon_width( weapon );
	}

	/* cs2's own killfeed in-air wings ( huddeathnotice inairkill.vsvg ); csgo wrote its wings svg as a loose file, cs2 panorama only
	   loads compiled images */
	constexpr const char* k_air_icon = "file://{images}/hud/deathnotice/inairkill.svg";

	unsigned int color_key( )
	{
		unsigned int hash = 2166136261u;
		const auto mix    = [ & ]( const c_color& color ) {
			for ( int i = 0; i < 4; ++i ) {
				hash ^= static_cast< unsigned int >( color[ i ] );
				hash *= 16777619u;
			}
		};
		mix( GET_VARIABLE( g_variables.m_chud_hud_color, c_color ) );
		mix( GET_VARIABLE( g_variables.m_chud_hud_bg, c_color ) );
		mix( GET_VARIABLE( g_variables.m_chud_hud_secondary, c_color ) );
		return hash;
	}

	std::string panel_bg_style( )
	{
		if ( GET_VARIABLE( g_variables.m_chud_hud_watermark_bg, bool ) )
			return "background-color: #191919ff; border: 1px solid #323232ff; border-radius: 4px;";
		return "background-color: " + hex( GET_VARIABLE( g_variables.m_chud_hud_bg, c_color ) ) + "; border-radius: 8px;";
	}

	void hide_stock( )
	{
		std::string js = k_hide_run;
		replace_all( js, "${hideFn}", k_hide_fn );
		run( js );
	}

	void unhide_stock( )
	{
		std::string js = std::string( k_hide_fn ) + "\nchudUnhideStock();\n";
		run( js );
	}

	void expire_rows( )
	{
		const float now   = real_time( );
		const bool keep_on = GET_VARIABLE( g_variables.m_keep_killfeed, bool );

		const auto expire = [ & ]( std::deque< row_t >::iterator it ) {
			std::string js = k_expire_row;
			replace_all( js, "${rowName}", "ChudKill" + std::to_string( it->m_id ) );
			run( js );
			return g.m_kill_rows.erase( it );
		};

		for ( auto it = g.m_kill_rows.begin( ); it != g.m_kill_rows.end( ); ) {
			if ( !( keep_on && it->m_keep ) && now - it->m_death_time >= 10.f )
				it = expire( it );
			else
				++it;
		}

		while ( g.m_kill_rows.size( ) > 6 ) {
			auto victim = std::find_if( g.m_kill_rows.begin( ), g.m_kill_rows.end( ), [ & ]( const row_t& row ) { return !( keep_on && row.m_keep ); } );
			expire( victim != g.m_kill_rows.end( ) ? victim : g.m_kill_rows.begin( ) );
		}
	}

	void install( )
	{
		const auto scale = GET_VARIABLE( g_variables.m_chud_hud_scale, float );
		char scale_buf[ 16 ]{ }, pad_buf[ 16 ]{ }, font_scale_buf[ 16 ]{ };
		sprintf_s( scale_buf, "%.0f", scale );
		sprintf_s( pad_buf, "%.0f", GET_VARIABLE( g_variables.m_chud_hud_padding, float ) );
		sprintf_s( font_scale_buf, "%.0f", GET_VARIABLE( g_variables.m_chud_hud_font_scale, float ) );

		std::string js = std::string( k_install ) + k_install_2 + k_install_3 + k_install_4;
		replace_all( js, "${hideFn}", k_hide_fn );
		replace_all( js, "${fg}", hex( GET_VARIABLE( g_variables.m_chud_hud_color, c_color ) ) );
		replace_all( js, "${bg}", hex( GET_VARIABLE( g_variables.m_chud_hud_bg, c_color ) ) );
		replace_all( js, "${sec}", hex( GET_VARIABLE( g_variables.m_chud_hud_secondary, c_color ) ) );
		replace_all( js, "${watermark}", GET_VARIABLE( g_variables.m_chud_hud_watermark_bg, bool ) ? "true" : "false" );
		replace_all( js, "${scale}", scale_buf );
		replace_all( js, "${pad}", pad_buf );
		replace_all( js, "${blur}", GET_VARIABLE( g_variables.m_chud_hud_blur, bool ) ? "true" : "false" );
		replace_all( js, "${specAvatars}", GET_VARIABLE( g_variables.m_chud_hud_spectator_avatars, bool ) ? "true" : "false" );
		replace_all( js, "${specMaxW}", std::to_string( GET_VARIABLE( g_variables.m_chud_hud_spectator_max_width, int ) ) );
		replace_all( js, "${font}", active_font( ) );
		replace_all( js, "${nudge}", font_nudge( ) );
		replace_all( js, "${textShadow}", text_shadow( ) );
		replace_all( js, "${imgShadow}", img_shadow( ) );
		replace_all( js, "${boxShadow}", box_shadow( ) );
		replace_all( js, "${fontScale}", font_scale_buf );
		js += "\n$.Msg( '[f_chud] chud installed, root ' + ( P( 'ChudRoot' ) ? 'ok' : 'missing' ) );\n";
		run( js );

		g.m_old_health = g.m_old_clip = g.m_old_reserve = g.m_old_max_clip = -1;
		g.m_old_weapons.clear( );
		g.m_old_active_row.clear( );
		g.m_old_spectators.clear( );
		g.m_old_killfeed_top = -1;

		g.m_inited             = true;
		g.m_built              = true;
		g_stock_hidden_by_chud = true;
	}

	void uninstall( )
	{
		std::string js = k_uninstall;
		replace_all( js, "${hideFn}", k_hide_fn );
		/* minecraft hud still wants the stock hud gone: keep it hidden */
		if ( g_stock_hidden_by_mc )
			replace_all( js, "chudUnhideStock();", "" );
		run( js );

		g.m_built              = false;
		g.m_inited             = false;
		g_stock_hidden_by_chud = false;
		g.m_kill_rows.clear( );
		g.m_pending_kills.clear( );

		/* the unhide nulls geometry f_view's hud removal may own: it re-applies on this flag */
		g_scaleform.m_should_force_update = true;
	}

	void push_colors( )
	{
		std::string js = k_set_colors;
		replace_all( js, "${fg}", hex( GET_VARIABLE( g_variables.m_chud_hud_color, c_color ) ) );
		replace_all( js, "${bg}", hex( GET_VARIABLE( g_variables.m_chud_hud_bg, c_color ) ) );
		replace_all( js, "${sec}", hex( GET_VARIABLE( g_variables.m_chud_hud_secondary, c_color ) ) );
		replace_all( js, "${watermark}", GET_VARIABLE( g_variables.m_chud_hud_watermark_bg, bool ) ? "true" : "false" );
		run( js );
	}

	int team_of( void* entity )
	{
		const std::uint8_t* team = field< std::uint8_t >( entity, "C_BaseEntity", "m_iTeamNum" );
		return team ? *team : 0;
	}

	C_BaseEntity* by_handle( const std::uint32_t handle )
	{
		return handle && handle != 0xFFFFFFFFu ? EntitySystem::GetEntityByHandle( C_BaseHandle( handle ) ) : nullptr;
	}

	/* csgo: every dead, non-hltv player whose observer target is alive. "watcher -> watched", l = watching us */
	std::string spectator_list( C_CSPlayerPawn* local_pawn )
	{
		std::string list = "[";
		if ( !GET_VARIABLE( g_variables.m_chud_hud_spectators, bool ) || !local_pawn )
			return list + "]";

		for ( int i = 1; i <= 64; ++i ) {
			C_BaseEntity* const entity = EntitySystem::GetEntityByIndex( i );
			if ( !entity || !entity->IsEntityPlayerController( ) )
				continue;

			const bool* alive = field< bool >( entity, "CCSPlayerController", "m_bPawnIsAlive" );
			if ( !alive || *alive )
				continue;
			if ( const bool* hltv = field< bool >( entity, "CBasePlayerController", "m_bIsHLTV" ); hltv && *hltv )
				continue;

			const std::uint32_t* observer_handle = field< std::uint32_t >( entity, "CCSPlayerController", "m_hObserverPawn" );
			C_BaseEntity* const observer         = observer_handle ? by_handle( *observer_handle ) : nullptr;
			void** services                      = field< void* >( observer, "C_BasePlayerPawn", "m_pObserverServices" );
			if ( !services || !*services )
				continue;

			const std::uint32_t* target_handle = field< std::uint32_t >( *services, "CPlayer_ObserverServices", "m_hObserverTarget" );
			C_BaseEntity* const target         = target_handle ? by_handle( *target_handle ) : nullptr;
			if ( !target || target->GetHealth( ) <= 0 )
				continue;

			const std::uint32_t* controller_handle = field< std::uint32_t >( target, "C_BasePlayerPawn", "m_hController" );
			C_BaseEntity* const target_controller  = controller_handle ? by_handle( *controller_handle ) : nullptr;
			const int target_index                 = target_controller ? EntitySystem::GetEntityIndex( target_controller ) : 0;

			const std::string text = player_name( i ) + " -> " + player_name( target_index );
			const std::uint64_t* steam = field< std::uint64_t >( entity, "CBasePlayerController", "m_steamID" );
			const std::string xuid     = steam && *steam ? std::to_string( *steam ) : "0";
			const char* team           = team_of( entity ) == 3 ? "CT" : "TERRORIST";

			if ( list.length( ) > 1 )
				list += ",";
			list += "{i:" + std::to_string( i ) + ",t:'" + escape_js( text ) + "',l:" +
			        ( target == reinterpret_cast< C_BaseEntity* >( local_pawn ) ? "true" : "false" ) + ",s:'" + xuid + "',d:'" + team + "'}";
		}
		return list + "]";
	}

	/* bomb: planted c4 ticking -> seconds left, defused -> "defused" */
	void bomb_state( float& remaining, bool& defused )
	{
		remaining = -1.f;
		defused   = false;
		CGlobalVars* const globals = Interfaces::GlobalVars( );
		for ( int i = EntitySystem::NextEntityIndex( 64 ); globals && i >= 0; i = EntitySystem::NextEntityIndex( i ) ) {
			C_BaseEntity* const entity = EntitySystem::GetEntityByIndex( i );
			if ( !entity )
				continue;
			const CSchemaClassBinding* const binding = entity->GetSchemaClassBinding( );
			if ( !binding || !binding->szName || std::strcmp( binding->szName, "C_PlantedC4" ) )
				continue;

			const bool* is_defused = field< bool >( entity, "C_PlantedC4", "m_bBombDefused" );
			if ( is_defused && *is_defused ) {
				defused = true;
				return;
			}
			const bool* ticking = field< bool >( entity, "C_PlantedC4", "m_bBombTicking" );
			const float* blow   = field< float >( entity, "C_PlantedC4", "m_flC4Blow" );
			if ( !ticking || !*ticking || !blow )
				continue;
			remaining = *blow - globals->CurTime;
			return;
		}
	}

	void tick( )
	{
		const auto fg       = hex( GET_VARIABLE( g_variables.m_chud_hud_color, c_color ) );
		const auto bg       = hex( GET_VARIABLE( g_variables.m_chud_hud_bg, c_color ) );
		const auto font     = active_font( );
		const auto sec      = hex( GET_VARIABLE( g_variables.m_chud_hud_secondary, c_color ) );
		const auto panel_bg = panel_bg_style( );
		const auto nudge    = font_nudge( );
		const auto fs17     = font_px( 17 );
		const auto fs18     = font_px( 18 );
		const auto tshadow  = text_shadow( );
		const auto ishadow  = img_shadow( );

		const float now = real_time( );

		C_CSPlayerPawn* const local                 = C_CSPlayerPawn::GetLocalPlayer( );
		CCSPlayerController* const local_controller = CCSPlayerController::GetLocalPlayer( );
		const bool* pawn_alive = field< bool >( local_controller, "CCSPlayerController", "m_bPawnIsAlive" );
		const bool alive       = local && local->GetHealth( ) > 0 && ( !pawn_alive || *pawn_alive );

		if ( alive ) {
			const int health = std::clamp( local->GetHealth( ), 0, 100 );
			if ( health != g.m_old_health ) {
				std::string js = k_set_health;
				replace_all( js, "${hp}", std::to_string( health ) );
				replace_all( js, "${hpFrac}", std::to_string( health ) );
				run( js );
				g.m_old_health = health;
			}

			const std::uint32_t weapon_handle = active_weapon_handle( local );
			if ( C_BaseEntity* const weapon = by_handle( weapon_handle ) ) {
				void* const vdata  = weapon_vdata( weapon );
				const int clip     = weapon_clip( weapon );
				const int reserve  = weapon_reserve( weapon );
				const int max_clip = std::max( weapon_max_clip( vdata ), 0 );

				if ( clip != g.m_old_clip || reserve != g.m_old_reserve || max_clip != g.m_old_max_clip ) {
					const bool has_ammo = max_clip > 0 && clip >= 0;
					char ammo[ 32 ]{ }, frac[ 16 ]{ };
					if ( has_ammo ) {
						sprintf_s( ammo, "%d/%d", clip, reserve );
						sprintf_s( frac, "%d", std::clamp( clip * 100 / max_clip, 0, 100 ) );
					}
					else {
						sprintf_s( ammo, " " );
						sprintf_s( frac, "0" );
					}
					std::string js = k_set_ammo;
					replace_all( js, "${ammo}", ammo );
					replace_all( js, "${ammoFrac}", frac );
					replace_all( js, "${hasAmmo}", has_ammo ? "true" : "false" );
					run( js );
					g.m_old_clip     = clip;
					g.m_old_reserve  = reserve;
					g.m_old_max_clip = max_clip;
				}
			}

			struct entry_t {
				int m_slot{ };
				std::string m_icon{ }, m_name{ };
				bool m_active{ };
			};
			std::vector< entry_t > entries;

			std::uint32_t handles[ 64 ]{ };
			const int count = weapon_handles( local, handles, 64 );
			for ( int i = 0; i < count; ++i ) {
				C_BaseEntity* const entity = by_handle( handles[ i ] );
				void* const vdata          = entity ? weapon_vdata( entity ) : nullptr;
				if ( !vdata )
					continue;

				std::string icon = weapon_short_name( entity, vdata );
				if ( icon.empty( ) )
					continue;
				std::string name = icon;
				if ( const auto look = shared_class_look( weapon_def_index( entity ) ) ) {
					icon = look->first;
					name = look->second;
				}

				entries.push_back( { weapon_gear_slot( vdata ), icon, name, handles[ i ] == weapon_handle } );
			}

			std::stable_sort( entries.begin( ), entries.end( ), []( const entry_t& lhs, const entry_t& rhs ) { return lhs.m_slot < rhs.m_slot; } );

			std::string rows = "[", rows_key = "[", active_row{ };
			int last_slot = -1, slot_dup = 0;
			constexpr int k_slot_grenade = 3;

			for ( size_t i = 0; i < entries.size( ); ) {
				const auto& entry     = entries[ i ];
				const bool is_grenade = entry.m_slot == k_slot_grenade;

				std::string icons = "['" + escape_js( entry.m_icon ) + "'";
				std::string name  = entry.m_name;
				bool active       = entry.m_active;
				size_t consumed   = 1;

				if ( is_grenade ) {
					for ( size_t j = i + 1; j < entries.size( ) && entries[ j ].m_slot == k_slot_grenade; ++j ) {
						icons += ",'" + escape_js( entries[ j ].m_icon ) + "'";
						active |= entries[ j ].m_active;
						++consumed;
					}
					if ( consumed > 1 )
						name = "grenades";
				}
				icons += "]";

				if ( rows.length( ) > 1 )
					rows += ",";

				/* knife + zeus share a slot -> one row id fought over by both. suffix dupes */
				slot_dup  = entry.m_slot == last_slot ? slot_dup + 1 : 0;
				last_slot = entry.m_slot;

				std::string row_id = "ChudWeapSlot" + std::to_string( entry.m_slot + 1 );
				if ( slot_dup )
					row_id += "_" + std::to_string( slot_dup );
				if ( active )
					active_row = row_id;

				const std::string body =
					"id:'" + row_id + "',icons:" + icons + ",name:'" + escape_js( name ) + "',slot:'" + std::to_string( entry.m_slot + 1 ) + "'";
				rows += "{" + body + ",active:" + ( active ? "true" : "false" ) + "}";
				if ( rows_key.length( ) > 1 )
					rows_key += ",";
				rows_key += "{" + body + "}";
				i += consumed;
			}
			rows += "]";
			rows_key += "]";

			if ( rows_key != g.m_old_weapons ) {
				std::string js = k_set_weapons;
				replace_all( js, "${rows}", rows );
				replace_all( js, "${fg}", fg );
				replace_all( js, "${bg}", bg );
				replace_all( js, "${font}", font );
				replace_all( js, "${sec}", sec );
				replace_all( js, "${panelBg}", panel_bg );
				replace_all( js, "${nudge}", nudge );
				replace_all( js, "${fs17}", fs17 );
				replace_all( js, "${textShadow}", tshadow );
				replace_all( js, "${imgShadow}", ishadow );
				run( js );
				g.m_old_weapons    = rows_key;
				g.m_old_active_row = active_row;
			}
			else if ( active_row != g.m_old_active_row ) {
				std::string js = k_set_active_weapon;
				replace_all( js, "${activeRow}", active_row );
				run( js );
				g.m_old_active_row = active_row;
			}
		}

		if ( const std::string list = spectator_list( local ); list != g.m_old_spectators ) {
			std::string js = k_set_spectators;
			replace_all( js, "${list}", list );
			run( js );
			g.m_old_spectators = list;
		}

		while ( !g.m_pending_kills.empty( ) ) {
			const kill_t kill = g.m_pending_kills.front( );
			g.m_pending_kills.pop_front( );

			const int row_id          = g.m_next_row_id++;
			const std::string outline = kill.m_local_involved ? " border: 2px solid " + sec + ";" : "";

			std::string js = k_add_kill;
			replace_all( js, "${rowId}", std::to_string( row_id ) );
			replace_all( js, "${attacker}", escape_js( kill.m_attacker ) );
			replace_all( js, "${victim}", escape_js( kill.m_victim ) );
			replace_all( js, "${weapon}", escape_js( kill.m_weapon ) );
			replace_all( js, "${headshot}", kill.m_headshot ? "true" : "false" );
			replace_all( js, "${inAir}", kill.m_in_air ? "true" : "false" );
			replace_all( js, "${airIcon}", k_air_icon );
			replace_all( js, "${hasAttacker}", kill.m_attacker.empty( ) ? "false" : "true" );
			replace_all( js, "${outline}", outline );
			replace_all( js, "${fg}", fg );
			replace_all( js, "${bg}", bg );
			replace_all( js, "${font}", font );
			replace_all( js, "${sec}", sec );
			replace_all( js, "${panelBg}", panel_bg );
			replace_all( js, "${iconWidth}", std::to_string( killfeed_icon_width( kill.m_weapon ) ) );
			replace_all( js, "${gunWidth}", std::to_string( killfeed_gun_width( kill.m_weapon ) ) );
			replace_all( js, "${nudge}", nudge );
			replace_all( js, "${fs18}", fs18 );
			replace_all( js, "${textShadow}", tshadow );
			replace_all( js, "${imgShadow}", ishadow );
			run( js );

			g.m_kill_rows.push_back( { row_id, now, kill.m_local_killer && GET_VARIABLE( g_variables.m_keep_killfeed, bool ) } );
		}

		expire_rows( );

		if ( now >= g.m_next_hide_pass ) {
			float bomb_remaining = -1.f;
			bool bomb_defused    = false;
			bomb_state( bomb_remaining, bomb_defused );

			const bool bomb_override = bomb_defused || bomb_remaining > 0.f;
			char bomb_text[ 32 ]{ };
			if ( bomb_defused )
				sprintf_s( bomb_text, "defused" );
			else if ( bomb_remaining > 0.f )
				sprintf_s( bomb_text, "%.1f", bomb_remaining );

			std::string js = k_set_timer;
			replace_all( js, "${bombOverride}", bomb_override ? "true" : "false" );
			replace_all( js, "${bombText}", bomb_text );
			replace_all( js, "${bombColor}", bomb_defused ? fg : "#ff4040ff" );
			replace_all( js, "${fg}", fg );
			run( js );

			if ( now >= g.m_next_nuke_pass ) {
				hide_stock( );
				g.m_next_nuke_pass = now + 0.5f;
			}
			g.m_next_hide_pass = now + ( bomb_override ? 0.1f : 0.25f );
		}

		/* killfeed under the watermark when the watermark sits on the right ( imgui px = screen px on cs2 ) */
		{
			const ImVec4 wm      = n_misc::g_watermark_box;
			const float width    = g_ctx.m_width;
			const bool right     = wm.z > wm.x && wm.z > width * 0.5f;
			const int bottom     = right ? static_cast< int >( std::ceil( wm.w ) ) : 0;
			const auto now_ms    = GetTickCount64( );
			if ( bottom != g.m_old_killfeed_top || now_ms >= g.m_next_killfeed_push ) {
				std::string js = k_set_killfeed_top;
				replace_all( js, "${wmBottom}", std::to_string( bottom ) );
				replace_all( js, "${screenH}", std::to_string( std::max( static_cast< int >( g_ctx.m_height ), 1 ) ) );
				run( js );
				g.m_old_killfeed_top   = bottom;
				g.m_next_killfeed_push = now_ms + 1000ull;
			}
		}

		const int team = local_controller ? team_of( local_controller ) : -1;
		if ( team != g.m_old_team ) {
			if ( team == 2 || team == 3 )
				run( k_release_teamselect_focus );
			g.m_old_team = team;
		}
	}

	int layout_key( )
	{
		return static_cast< int >( GET_VARIABLE( g_variables.m_chud_hud_scale, float ) ) ^ ( GET_VARIABLE( g_variables.m_chud_hud_watermark_bg, bool ) ? 0x40000000 : 0 ) ^
		       ( GET_VARIABLE( g_variables.m_chud_hud_blur, bool ) ? 0x20000000 : 0 ) ^
		       ( GET_VARIABLE( g_variables.m_chud_hud_spectator_avatars, bool ) ? 0x08000000 : 0 ) ^
		       ( GET_VARIABLE( g_variables.m_chud_hud_spectator_max_width, int ) << 12 ) ^ ( GET_VARIABLE( g_variables.m_chud_hud_font, int ) << 24 ) ^
		       ( static_cast< int >( GET_VARIABLE( g_variables.m_chud_hud_padding, float ) ) << 4 ) ^
		       ( static_cast< int >( GET_VARIABLE( g_variables.m_chud_hud_font_nudge_x, float ) ) << 10 ) ^
		       ( static_cast< int >( GET_VARIABLE( g_variables.m_chud_hud_font_nudge_y, float ) ) << 16 ) ^
		       ( static_cast< int >( GET_VARIABLE( g_variables.m_chud_hud_font_scale, float ) ) << 6 ) ^
		       ( GET_VARIABLE( g_variables.m_chud_hud_shadow, bool ) ? 0x10000000 : 0 ) ^
		       ( static_cast< int >( GET_VARIABLE( g_variables.m_chud_hud_shadow_blur, float ) ) << 2 ) ^
		       ( static_cast< int >( GET_VARIABLE( g_variables.m_chud_hud_shadow_x, float ) ) << 12 ) ^
		       ( static_cast< int >( GET_VARIABLE( g_variables.m_chud_hud_shadow_y, float ) ) << 18 ) ^
		       ( static_cast< int >( GET_VARIABLE( g_variables.m_chud_hud_shadow_spread, float ) ) << 22 ) ^
		       static_cast< int >( std::hash< std::string >{ }( shadow_color( ) ) ) ^
		       static_cast< int >( std::hash< std::string >{ }( GET_VARIABLE( g_variables.m_chud_hud_font_custom, std::string ) ) );
	}

	std::string fonts_conf_path( )
	{
		/* cs2.exe sits in game\bin\win64, fonts.conf in game\csgo\panorama\fonts */
		char exe_path[ MAX_PATH ]{ };
		if ( !GetModuleFileNameA( nullptr, exe_path, MAX_PATH ) )
			return { };
		std::string root = exe_path;
		for ( int up = 0; up < 3; ++up ) {
			const auto slash = root.find_last_of( "\\/" );
			if ( slash == std::string::npos )
				return { };
			root.erase( slash );
		}
		return root + "\\csgo\\panorama\\fonts\\fonts.conf";
	}

	void clear_font_cache( )
	{
		char temp_path[ MAX_PATH ]{ };
		if ( !GetTempPathA( MAX_PATH, temp_path ) )
			return;
		const std::string cache_dir = std::string( temp_path ) + "fontconfig\\cache\\";

		WIN32_FIND_DATAA find{ };
		HANDLE handle = FindFirstFileA( ( cache_dir + "*.cache-*" ).c_str( ), &find );
		if ( handle == INVALID_HANDLE_VALUE )
			return;
		int removed = 0;
		do {
			if ( !( find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) && DeleteFileA( ( cache_dir + find.cFileName ).c_str( ) ) )
				++removed;
		} while ( FindNextFileA( handle, &find ) );
		FindClose( handle );
		g_logger.print( ( "[chud] cleared " + std::to_string( removed ) + " font cache files\n" ).c_str( ) );
	}
}

/* ---- n_chud_impl ---- */

void n_chud_impl::stock_hide_frame( const bool want_hidden )
{
	/* minecraft hud: stock panorama hud nuked while on ( csgo scaleform hud_removal mc mask ), restored after */
	const float now = real_time( );
	if ( want_hidden ) {
		if ( !g_stock_hidden_by_mc || now >= g_mc_next_nuke ) {
			if ( !g_stock_hidden_by_mc )
				MESSAGE_INFO( "[f_chud] minecraft hud: stock hud hidden" );
			hide_stock( );
			g_stock_hidden_by_mc = true;
			g_mc_next_nuke       = now + 0.5f;
		}
		return;
	}
	if ( !g_stock_hidden_by_mc )
		return;
	g_stock_hidden_by_mc = false;
	if ( !g_stock_hidden_by_chud ) {
		unhide_stock( );
		g_scaleform.m_should_force_update = true;
		MESSAGE_INFO( "[f_chud] minecraft hud: stock hud restored" );
	}
}

void n_chud_impl::chud_level_init( )
{
	const bool built = g.m_built;
	g                = { };
	g.m_built        = built; /* panel tree may survive the map change: an off switch still owes the uninstall */
}

void n_chud_impl::chud_round_start( )
{
	for ( auto& row : g.m_kill_rows )
		row.m_keep = false;
}

void n_chud_impl::chud_on_death( const std::string& attacker, const std::string& victim, const std::string& weapon, const bool headshot,
                                 const bool local_involved, const bool local_killer, const bool in_air )
{
	if ( !GET_VARIABLE( g_variables.m_chud_hud, bool ) )
		return;
	g.m_pending_kills.push_back( { attacker, victim, weapon, headshot, local_involved, local_killer, in_air } );
	while ( g.m_pending_kills.size( ) > 16 )
		g.m_pending_kills.pop_front( );
}

void n_chud_impl::chud_frame( const bool off )
{
	const bool enabled = GET_VARIABLE( g_variables.m_chud_hud, bool ) && !off;

	if ( g_force_update.exchange( false ) || g_chud.m_should_force_update ) {
		g_chud.m_should_force_update = false;
		g.m_inited                   = false;
	}

	if ( !in_game( ) ) {
		g.m_inited   = false;
		g.m_ready_at = 0.f;
		return;
	}

	if ( !enabled ) {
		if ( g.m_built ) {
			uninstall( );
			MESSAGE_INFO( "[f_chud] chud uninstalled%s", off ? " ( eject )" : "" );
		}
		return;
	}

	const float now = real_time( );
	if ( g.m_ready_at == 0.f )
		g.m_ready_at = now + 1.f;
	if ( now < g.m_ready_at )
		return;

	/* debounce: per-frame rebuilds during a slider drag thrash panorama. commit once the value sits still */
	const int key = layout_key( );
	if ( key != g.m_pending_layout ) {
		g.m_pending_layout    = key;
		g.m_style_settle_time = now + 0.20f;
	}
	else if ( key != g.m_old_layout && now >= g.m_style_settle_time ) {
		g.m_inited     = false;
		g.m_old_layout = key;
	}

	if ( !g.m_inited ) {
		live_register_font( );
		install( );
		g.m_old_colors = color_key( );
		push_colors( );
		return;
	}

	if ( const unsigned int colors = color_key( ); colors != g.m_old_colors ) {
		g.m_old_colors = colors;
		push_colors( );
	}

	tick( );
}

/* ---- menu ( menu_deps.h ) ---- */

void n_chud::impl_t::reapply_font( )
{
	g_live_reapply = true;
	g_force_update = true;
}

/* undo button: a bad fonts.conf crashes the whole game. botox never writes fonts.conf on cs2 ( live fontconfig add ), the
   .chud_bak only exists if something older did */
void n_chud::impl_t::restore_fonts_conf( )
{
	const std::string conf_path = fonts_conf_path( );
	if ( conf_path.empty( ) ) {
		g_logger.print( "[chud] could not resolve game path\n" );
		return;
	}

	std::ifstream backup( conf_path + ".chud_bak", std::ios::binary );
	if ( !backup.is_open( ) ) {
		g_logger.print( "[chud] no fonts.conf backup to restore\n" );
		MESSAGE_INFO( "[f_chud] restore fonts.conf: no %s.chud_bak", conf_path.c_str( ) );
		return;
	}
	const std::string original( ( std::istreambuf_iterator< char >( backup ) ), std::istreambuf_iterator< char >( ) );

	std::ofstream out( conf_path, std::ios::trunc | std::ios::binary );
	if ( !out.is_open( ) ) {
		g_logger.print( "[chud] fonts.conf not writable\n" );
		return;
	}
	out << original;
	out.close( );

	clear_font_cache( );
	g_logger.print( "[chud] stock fonts.conf restored\n" );
}
