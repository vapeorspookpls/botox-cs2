#include "sf_scripts.h"

#include "../chud/chud.h"
#include "../oldhuds/oldhuds.h"
#include "../view/view.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

/* scaleform hud = USELESSSRCCODE\scaleform-hud-cs2-main + csgo moi v2 art / hint / spectator weapon ( tools/sf_moi_art.py ). its js
   ( js/*.js, packed + off-tracked by tools/sf_pack.py ) restyles the stock cs2 hud in the CSGOHud context; art loads through its
   file://{hud}/ ParseImageURL hook from C:\botox-cs2\scaleform, filled from botox-assets */
namespace
{
	constexpr const char* k_scheme  = "file://{hud}/";
	constexpr const char* k_art_dir = "C:\\botox-cs2\\scaleform";
	constexpr const char* k_art_url = "https://raw.githubusercontent.com/gumballpanties-sudo/botox-assets/main/scaleform/hud/";
	constexpr const char* k_parse_image_url_sig = "40 53 57 41 56 48 81 EC 40 04 00 00"; // tools/sf_pack.py --check keeps it unique
	constexpr std::uint64_t k_load_delay = 1500; // donor loadDelay: hud panel must stay the same this long

	using parse_image_url_fn = void ( * )( void* out, const char* url );
	parse_image_url_fn o_parse_image_url = nullptr;

	/* panorama thread: file://{hud}/<name>[?query] -> raw://<art dir>\<name> */
	void hk_parse_image_url( void* out, const char* url )
	{
		const std::size_t scheme = std::strlen( k_scheme );
		if ( url && !std::strncmp( url, k_scheme, scheme ) ) {
			const char* const name  = url + scheme;
			const char* const query = std::strchr( name, '?' );
			const int length        = query ? static_cast< int >( query - name ) : static_cast< int >( std::strlen( name ) );
			char rewritten[ 1024 ];
			std::snprintf( rewritten, sizeof( rewritten ), "raw://%s\\%.*s", k_art_dir, length, name );
			o_parse_image_url( out, rewritten );
			return;
		}
		o_parse_image_url( out, url );
	}

	enum e_art : int { art_idle = 0, art_fetching, art_done };
	std::atomic< int > g_art{ art_idle };
	std::atomic< int > g_art_missing{ 0 }, g_art_failed{ 0 };

	/* worker: only art not on disk yet ( delete C:\botox-cs2\scaleform to pull a botox-assets update ) */
	void fetch_art( )
	{
		for ( const char* name : sf_scripts::k_art_files ) {
			const std::string path = std::string( k_art_dir ) + "\\" + name;
			if ( GetFileAttributesA( path.c_str( ) ) != INVALID_FILE_ATTRIBUTES )
				continue;
			g_art_missing.fetch_add( 1 );
			if ( !n_oldhuds::download( std::string( k_art_url ) + name, path ) )
				g_art_failed.fetch_add( 1 );
		}
		g_art.store( art_done );
	}

	struct driver_t {
		void* m_loaded  = nullptr; // hud panel the scripts ran on
		void* m_pending = nullptr;
		std::uint64_t m_seen_at = 0;
		bool m_art_logged = false, m_blocked_logged = false;
		float m_sent_alpha = -1.f, m_sent_scale = -1.f;
		/* scripts ran and SfOff didn't yet. NOT m_loaded: the hud panel + its js outlive leaving a game ( chud_level_init ),
		   so off in the main menu must still undo them */
		std::atomic< bool > m_js_live{ false };
	} g{ };

	/* game thread. js/_track.js: every module write on a stock panel undone, own panels deleted, loops + events muted.
	   run now, not queued: f_view drops queued js outside a game */
	void unload_scripts( const char* why )
	{
		const bool ran = n_view::run_hud_script_now(
			"try { if (typeof SfOff === 'function') SfOff(); } catch (error) { $.Msg('[f_sf] SfOff: ' + error); }" );
		MESSAGE_INFO( "[f_sf] off ( %s ): %s", why, ran ? "stock hud restored" : "no hud panel, js gone with it" );
		g.m_js_live = false;
		g.m_loaded = g.m_pending = nullptr;
	}

	void load_scripts( )
	{
		std::size_t bytes = 0;
		for ( const sf_scripts::script_t& script : sf_scripts::k_scripts ) {
			std::string js = "try {\nvar contextPanel = $.GetContextPanel();\n";
			js.append( reinterpret_cast< const char* >( script.m_bytes ), script.m_size );
			js += "\n} catch (error) { $.Msg(\"[f_sf] " + std::string( script.m_name ) + ": \" + error); }";
			n_view::run_hud_script( js.c_str( ) );
			bytes += script.m_size;
		}
		MESSAGE_INFO( "[f_sf] ran %zu scripts ( %zu bytes ) on hud panel %p", std::size( sf_scripts::k_scripts ), bytes, g.m_pending );
	}

	/* menu slider -> settings.js plate alpha ( csgo moi alphachanger set: topleft, hp / armor, ammo, money, weapon select ) */
	void push_bg_alpha( )
	{
		const float alpha = std::clamp( GET_VARIABLE( g_variables.m_scaleform_bg_opacity, float ), 0.f, 1.f );
		if ( alpha == g.m_sent_alpha )
			return;
		g.m_sent_alpha = alpha;
		char js[ 160 ];
		std::snprintf( js, sizeof( js ), "SfBgAlpha = %.3f; try { if (typeof ApplySettings === 'function') ApplySettings('menu'); } catch (e) { }",
		               alpha );
		n_view::run_hud_script( js );
	}

	/* menu slider in csgo hud_scaling units -> _track.js ui-scale on the hud regions */
	void push_hud_scale( )
	{
		const float scale = std::clamp( GET_VARIABLE( g_variables.m_scaleform_hud_scale, float ), 0.5f, 0.95f );
		if ( scale == g.m_sent_scale )
			return;
		g.m_sent_scale = scale;
		char js[ 160 ];
		std::snprintf( js, sizeof( js ), "SfHudScale = %.3f; try { SfScaleApply(); } catch (e) { $.Msg('[f_sf] hud scale: ' + e); }", scale );
		n_view::run_hud_script( js );
	}

	bool game_ready( ) { return Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( ); }
}

void f_sfmoi::setup( )
{
	if ( !HooksManager::CreateHook( "f_sf ParseImageURL", "panorama.dll", k_parse_image_url_sig, false, &o_parse_image_url,
	                                reinterpret_cast< void* >( hk_parse_image_url ) ) )
		MESSAGE_ERROR( "[f_sf] ParseImageURL hook failed, scaleform hud art will not load" );
}

void f_sfmoi::shutdown( )
{
	/* a detached download still runs dll code */
	for ( int i = 0; i < 500 && g_art.load( ) == art_fetching; ++i )
		Sleep( 20 );
	/* SfOff must run before the ParseImageURL hook goes ( game thread, next paint ) */
	for ( int i = 0; i < 100 && g.m_js_live; ++i )
		Sleep( 10 );
}

/* game thread. donor followHudPanel: load once per hud panel, after it stayed the same k_load_delay */
void f_sfmoi::on_paint( )
{
	if ( g_ctx.m_unloading ) {
		if ( g.m_js_live )
			unload_scripts( "eject" );
		return;
	}

	/* chud / minecraft hud own the stock hud: one replacement at a time */
	const bool wanted  = GET_VARIABLE( g_variables.m_scaleform, bool );
	const bool blocked = GET_VARIABLE( g_variables.m_chud_hud, bool ) || n_chud_impl::mc_enabled( );
	if ( wanted && blocked && !g.m_blocked_logged )
		MESSAGE_INFO( "[f_sf] scaleform hud waits: chud / minecraft hud is on" );
	g.m_blocked_logged = wanted && blocked;

	if ( ( !wanted || blocked ) && g.m_js_live )
		unload_scripts( blocked ? "chud / minecraft hud on" : "menu" );

	if ( !game_ready( ) || !wanted || blocked ) {
		g.m_loaded = g.m_pending = nullptr;
		return;
	}

	int expected = art_idle;
	if ( g_art.compare_exchange_strong( expected, art_fetching ) ) {
		CreateDirectoryA( "C:\\botox-cs2", nullptr );
		CreateDirectoryA( k_art_dir, nullptr );
		std::thread( fetch_art ).detach( );
	}
	if ( g_art.load( ) != art_done )
		return;
	if ( !g.m_art_logged ) {
		g.m_art_logged = true;
		MESSAGE_INFO( "[f_sf] art: %zu files, %d downloaded, %d failed ( %s from %s )", std::size( sf_scripts::k_art_files ),
		              g_art_missing.load( ) - g_art_failed.load( ), g_art_failed.load( ), k_art_dir, k_art_url );
	}

	void* const panel = n_view::hud_root( );
	if ( !panel ) {
		g.m_loaded = g.m_pending = nullptr;
		return;
	}
	if ( panel == g.m_loaded ) {
		push_bg_alpha( );
		push_hud_scale( );
		return;
	}
	const std::uint64_t now = GetTickCount64( );
	if ( panel != g.m_pending ) {
		g.m_pending = panel;
		g.m_seen_at = now;
		return;
	}
	if ( now - g.m_seen_at < k_load_delay )
		return;
	load_scripts( );
	g.m_sent_alpha = g.m_sent_scale = -1.f;
	g.m_loaded     = panel;
	g.m_js_live = true;
}

void f_sfmoi::on_frame_stage( int ) { }
void f_sfmoi::on_override_view( CViewSetup* ) { }
void f_sfmoi::on_render( ImDrawList* ) { }
void f_sfmoi::on_create_move( CUserCmd* ) { }
void f_sfmoi::on_event( void*, const char* ) { }
void f_sfmoi::on_level_init( const char* ) { }
void f_sfmoi::on_level_shutdown( ) { }
