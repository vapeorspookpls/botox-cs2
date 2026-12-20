#pragma once
/* botox csgo spectator_list.cpp / misc.cpp watermark code runs here unchanged where it can: the names it reads
   ( g_ctx.m_local, g_interfaces, g_entity_cache, g_render ... ) are rebuilt from the game thread snapshot, render thread only */
#include "hud.h"

#include <d3d11.h>
#include <urlmon.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#pragma comment( lib, "urlmon.lib" )

bool extras_media_has_media( );

using IDirect3DTexture9 = ID3D11ShaderResourceView;

enum e_obs_mode : int { obs_mode_none = 0, obs_mode_deathcam, obs_mode_freezecam, obs_mode_fixed, obs_mode_in_eye, obs_mode_chase, obs_mode_roaming };
enum e_team_id : int { team_none = 0, team_spectator = 1, team_tt = 2, team_ct = 3 };
enum e_enumeration_type : int { type_players = 0 };
enum e_flow : int { FLOW_OUTGOING = 0, FLOW_INCOMING = 1 };

struct c_vector_2d {
	float m_x = 0.f, m_y = 0.f;
	c_vector_2d( ) = default;
	c_vector_2d( const float x, const float y ) : m_x( x ), m_y( y ) { }
};

struct hud_vector_t {
	float m_x = 0.f, m_y = 0.f, m_z = 0.f;
	float length_2d( ) const { return std::sqrt( m_x * m_x + m_y * m_y ); }
	float length( ) const { return std::sqrt( m_x * m_x + m_y * m_y + m_z * m_z ); }
};

struct player_info_t {
	char m_name[ 128 ]{ };
	bool m_is_hltv     = false;
	bool m_fake_player = false;
};

/* one row per controller index from the snapshot: local, spectators, their targets */
class c_base_entity {
public:
	int m_index = 0, m_team = 0, m_obs_mode = 0, m_target = 0, m_shots_fired = 0;
	std::uint64_t m_steam_id = 0;
	bool m_alive = false, m_used = false;
	hud_vector_t m_velocity{ };
	player_info_t m_info{ };

	int get_index( ) const { return m_index; }
	int get_team( ) const { return m_team; }
	bool is_alive( ) const { return m_alive; }
	bool is_dormant( ) const { return false; }
	/* never enemy radar state ( scope ) */
	int is_spotted( ) const { return 0; }
	int get_observer_target_handle( ) const { return m_target; }
	int get_observer_mode( ) const { return m_obs_mode; }
	hud_vector_t get_velocity( ) const { return m_velocity; }
	int get_shots_fired( ) const { return m_shots_fired; }
	int get_health( ) const { return m_alive ? 100 : 0; }
	bool is_player( ) const { return true; }
};

namespace n_hud_shim
{
	inline c_base_entity entities[ 65 ]{ };
	inline int ping_ms = 0;
	inline bool in_game = false;
	inline std::string map_name{ };

	struct net_channel_t {
		bool is_loopback( ) const { return false; }
		float get_latency( int ) const { return static_cast< float >( ping_ms ) / 1000.f; }
		float get_avg_latency( int ) const { return static_cast< float >( ping_ms ) / 1000.f; }
		/* cs2: no server address read yet */
		const char* get_address( ) const { return nullptr; }
	};
	inline net_channel_t net_channel{ };

	struct engine_t {
		bool is_in_game( ) const { return in_game; }
		bool is_connected( ) const { return in_game; }
		bool is_playing_demo( ) const { return false; }
		bool get_player_info( const int index, player_info_t* out ) const
		{
			if ( index < 1 || index > 64 || !entities[ index ].m_used )
				return false;
			*out = entities[ index ].m_info;
			return true;
		}
		net_channel_t* get_net_channel_info( ) const { return in_game ? &net_channel : nullptr; }
	};

	struct entity_list_t {
		void* get_client_entity_from_handle( const int handle ) const
		{
			return handle >= 1 && handle <= 64 && entities[ handle ].m_used ? &entities[ handle ] : nullptr;
		}
	};

	struct globals_t {
		float m_frame_time = 0.f, m_abs_frame_time = 0.f, m_real_time = 0.f, m_interval_per_tick = 1.f / 64.f;
		int m_max_clients = 64;
	};

	struct client_state_t {
		int m_choked_commands = 0;
	};

	struct interfaces_t {
		engine_t* m_engine_client             = nullptr;
		entity_list_t* m_client_entity_list   = nullptr;
		globals_t* m_global_vars_base         = nullptr;
		client_state_t* m_client_state        = nullptr;
	};

	inline engine_t engine{ };
	inline entity_list_t entity_list{ };
	inline globals_t globals{ };
	inline client_state_t client_state{ };

	struct ctx_t {
		c_base_entity* m_local     = nullptr;
		float m_width = 0.f, m_height = 0.f;
		bool m_is_window_focused   = false;
		int m_last_spectators_y    = 5;
		bool m_display_stable      = true;
	};

	struct entity_cache_t {
		template< class fn_t >
		void enumerate( int, fn_t&& fn ) const
		{
			for ( int i = 1; i <= 64; ++i )
				if ( entities[ i ].m_used )
					fn( &entities[ i ] );
		}
	};

	/* dpi scale + aspect stretch are not ported: blocks are no-ops, panels lay out 1:1 */
	struct render_t {
		ImFont* ( &m_fonts )[ e_font_names::font_name_max ] = ::g_render.m_fonts;
		float& m_dpi_panel_scale                               = ::g_render.m_dpi_panel_scale;
		IDirect3DTexture9* m_terrorist_avatar                  = nullptr;
		IDirect3DTexture9* m_counter_terrorist_avatar          = nullptr;

		n_render::impl_t::stretch_block_t begin_stretch_block( ImDrawList* list, const bool panel = true ) const { return ::g_render.begin_stretch_block( list, panel ); }
		void end_stretch_block( const n_render::impl_t::stretch_block_t block ) const { ::g_render.end_stretch_block( block ); }
		void queue_stretch_block_begin( ) const { ::g_render.queue_stretch_block_begin( ); }
		void queue_stretch_block_end( ) const { ::g_render.queue_stretch_block_end( ); }
		ImVec2 dpi_panel_pos( const ImVec2& pos, const ImVec2& size ) const { return ::g_render.dpi_panel_pos( pos, size ); }
		ImVec2 dpi_panel_layout_pos( const ImVec2& pos, const ImVec2& size ) const { return ::g_render.dpi_panel_layout_pos( pos, size ); }
		ImVec2 screen_mouse( ) const { return ::g_render.screen_mouse( ); }
		float to_overlay_x( const float x ) const { return ::g_render.to_overlay_x( x ); }
		float to_screen_x( const float x ) const { return ::g_render.to_screen_x( x ); }
		ImFont* menu_font( const bool bold ) const { return ::g_render.menu_font( bold ); }
	};

	struct utilities_t {
		std::string truncate_utf8( const std::string& text, const size_t max_bytes ) const { return ::g_utilities.truncate_utf8( text, max_bytes ); }
		int get_average_fps( const ImGuiIO& io ) const
		{
			static int average_fps   = static_cast< int >( io.Framerate + 0.5f );
			static float last_checked = globals.m_real_time;
			if ( std::fabs( last_checked - globals.m_real_time ) > 2.0f ) {
				average_fps  = static_cast< int >( io.Framerate + 0.5f );
				last_checked = globals.m_real_time;
			}
			return average_fps;
		}
	};

	/* cs2 has no cl_cmdrate / cl_updaterate: fixed 64 */
	struct convar_t {
		float get_float( ) const { return 64.f; }
		int get_int( ) const { return 64; }
	};
	inline convar_t fixed_rate{ };
	struct convars_t {
		template< class key_t >
		convar_t* operator[]( key_t ) const { return &fixed_rate; }
	};
	using c_cconvar = convar_t;

	struct media_player_t {
		struct has_t {
			operator bool( ) const { return extras_media_has_media( ); }
		} m_has_media;
	};

	/* steam small avatars by player index ( steam_api64 flat api ), nullptr = loading / bot / none: column kept, nothing drawn */
	struct avatar_cache_t {
		IDirect3DTexture9* operator[]( int index ) const;
		void release( ) const;
	};

	inline interfaces_t interfaces{ &engine, &entity_list, &globals, &client_state };
	inline ctx_t ctx{ };
	inline entity_cache_t entity_cache{ };
	inline render_t render{ };
	inline utilities_t utilities{ };
	inline convars_t convars{ };
	inline media_player_t media_player{ };
	inline avatar_cache_t avatar_cache{ };

	inline ImVec2 screen_size( ) { return ImVec2( ::g_ctx.m_width, ::g_ctx.m_height ); }

	/* render thread, before the botox draws */
	void sync( const n_hud::game_t& game );

	ID3D11Device* device( );
	ID3D11DeviceContext* context( );
	/* B8G8R8A8 ( gdi+ PixelFormat32bppARGB memory order ), dynamic: Map / WRITE_DISCARD */
	bool create_texture( int width, int height, bool dynamic, const void* pixels, int pitch, ID3D11Texture2D** texture, ID3D11ShaderResourceView** view );
	bool upload_texture( ID3D11Texture2D* texture, int width, int height, const void* pixels, int pitch );
	/* draw callback: point sampling until ImDrawCallback_ResetRenderState */
	void point_filter( const ImDrawList*, const ImDrawCmd* );
	void release_point_filter( );
}

using n_hud_shim::c_cconvar;
inline float g_trick_time = -1.f;
inline std::atomic< int > g_url_image_downloads{ 0 };

namespace n_image_cache
{
	inline bool download_file( const std::string& url, const std::string& destination )
	{
		return SUCCEEDED( URLDownloadToFileA( nullptr, url.c_str( ), destination.c_str( ), 0, nullptr ) );
	}
}

namespace n_misc
{
	struct spectator_data_t {
		std::string m_text          = { };
		IDirect3DTexture9* m_avatar = { };
		c_color m_color             = { };
		int m_index                 = { };
	};

	struct spectator_entry_t {
		std::string m_name        = { };
		std::string m_target_name = { };
		std::string m_mode        = { };
		int m_obs_mode            = { };
		int m_index               = { };
		int m_team                = { };
		bool m_fake_player        = { };
		bool m_watching_local     = { };
		int m_target_index        = { };
		int m_target_team         = { };
		bool m_target_fake_player = { };
	};

	std::string watermark_label( );
	std::string watermark_brand( );

	inline bool spectators_always_show_cfg = false;

	inline ImVec4 g_watermark_box{ };
	inline ImVec4 g_watermark_gif_box{ };

	IDirect3DTexture9* lua_image_frame( const std::string& key );
	void lua_image_sweep( );

	struct media_look_t {
		bool m_box     = true;
		ImU32 m_title  = IM_COL32( 255, 255, 255, 255 );
		ImU32 m_artist = IM_COL32( 146, 144, 145, 255 );
		int m_fx       = 0;
	};

	bool media_player_donor_look( int style, media_look_t& look );
	void media_player_donor_frame( ImDrawList* list, ImVec2 min, ImVec2 max, int style );

	struct impl_t {
		void on_end_scene( );

		void draw_watermark( );
		void draw_watermark_kamibebra( );
		void draw_watermark_clarity( );
		void draw_watermark_clarity_v2( );
		void draw_watermark_delusional( );
		void draw_watermark_interwebz( );
		void draw_watermark_havoc( );
		void draw_watermark_onetap( );
		void draw_watermark_airflow( );
		void draw_watermark_evolve( );
		void draw_watermark_legendware( );
		void draw_watermark_interium( );
		void draw_watermark_skebob( );
		void draw_watermark_cumidere( );
		void draw_watermark_illusory( );
		void draw_watermark_lumi( );
		void draw_watermark_billware( );
		void draw_watermark_dna( );
		void draw_watermark_dna_clarity( );
		void draw_watermark_cucumber( );
		void draw_watermark_howeweware( );
		void draw_watermark_gamesense( );
		void draw_watermark_millionware_v1( );
		void draw_watermark_lobotomy_v2( );
		void draw_watermark_grimoire( );
		void draw_watermark_datashell( );
		void draw_watermark_requiem( );
		void draw_watermark_primordial( );
		void draw_watermark_celerity( );
		void draw_watermark_velocity( );
		void draw_watermark_murky( );
		void draw_watermark_nonagon( );
		void draw_watermark_gif( );
		void draw_screen_images( );

		void draw_spectator_list( );
		void draw_spectating_local( );

		void collect_spectators( std::vector< spectator_entry_t >& out, bool all_players = false, bool keep_hltv = false, bool keep_dead_target = false );

		void draw_spectator_list_delusional( );
		void draw_spectator_list_interwebz( );
		void draw_spectator_list_winxp( );
		void draw_spectator_list_clarity( );
		void draw_spectator_list_chillware( );
		void draw_spectator_list_lobotomy( );
		void draw_spectator_list_kamibebra( );
		void draw_spectator_list_clarity_v2( );
		void draw_spectator_list_eyes( );
		void draw_spectator_list_cumhacck( );
		void draw_spectator_list_airplane( );
		void draw_spectator_list_bhopcheat( );
		void draw_spectator_list_millionware( );
		void draw_spectator_list_aimware( );
		void draw_spectator_list_havoc( );
		void draw_spectator_list_onetap( );
		void draw_spectator_list_airflow( );
		void draw_spectator_list_evolve( );
		void draw_spectator_list_legendware( );
		void draw_spectator_list_interium( );
		void draw_spectator_list_chillware_v2( );
		void draw_spectator_list_skebob( );
		void draw_spectator_list_cumidere( );
		void draw_spectator_list_illusory( );
		void draw_spectator_list_lumi( );
		void draw_spectator_list_lumi_new( );
		void draw_spectator_list_lumi_interwebz( );
		void draw_spectator_list_kamidere( );
		void draw_spectator_list_billware( );
		void draw_spectator_list_inkabanium( );
		void draw_spectator_list_dna( );
		void draw_spectator_list_cucumber( );
		void draw_spectator_list_howeweware( );
		void draw_spectator_list_gamesense( );
		void draw_spectator_list_millionware_v1( );
		void draw_spectator_list_hotwheels_v1( );
		void draw_spectator_list_grimoire( );
		void draw_spectator_list_datashell( );
		void draw_spectator_list_requiem( );
		void draw_spectator_list_primordial( );
		void draw_spectator_list_celerity( );
		void draw_spectator_list_velocity( );
		void draw_spectator_list_murky( );

		void release_spectator_textures( bool textures_only = false );
	};
}

inline n_misc::impl_t g_misc{ };

/* the ported files read these names; every one resolves to the snapshot shim above */
#define g_ctx n_hud_shim::ctx
#define g_interfaces n_hud_shim::interfaces
#define g_entity_cache n_hud_shim::entity_cache
#define g_render n_hud_shim::render
#define g_utilities n_hud_shim::utilities
#define g_convars n_hud_shim::convars
#define g_media_player n_hud_shim::media_player
#define g_avatar_cache n_hud_shim::avatar_cache
