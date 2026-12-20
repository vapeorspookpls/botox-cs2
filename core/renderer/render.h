#pragma once

#include <atomic>
#include <functional>
#include <shared_mutex>
#include <vector>

#include "../../ext/imgui/imgui.h"

struct ImGuiWindow;
struct font_set_t;
struct ID3D11Device;
struct ID3D11DeviceContext;

inline constexpr float k_indicator_scale_min = 0.1f, k_indicator_scale_max = 4.f;

enum e_font_names {
	font_name_verdana_11 = 0,
	font_name_verdana_bd_11,
	font_name_icon_12,
	font_name_indicator_29,
	font_name_tahoma_12,
	font_name_tahoma_bd_12,
	font_name_icon_13,
	font_name_chillware_13,
	font_name_lobotomy_13,
	font_name_kamibebra_13,
	font_name_kamibebra_bold_13,
	font_name_lobotomy_bold_13,
	font_name_cumhacck_35,
	font_name_airplane_title,
	font_name_airplane_rows,
	font_name_clarity_icon_50,
	font_name_clarity_inter_semibold_14,
	font_name_clarity_inter_bold_15,
	font_name_clarity_inter_medium_15,
	font_name_sunflower_30,
	font_name_interwebz_calibri,
	font_name_havoc_tahoma_13,
	font_name_airflow_14,
	font_name_evolve_16,
	font_name_evolve_bold_16,
	font_name_legendware_verdana_12,
	font_name_legendware_lucida_10,
	font_name_interium_droid_24,
	font_name_skebob_nunito_14,
	font_name_skebob_arial_12,
	font_name_skebob_arial_13,
	font_name_cumidere_tahoma_16,
	font_name_illusory_tahoma_13,
	font_name_lumi_rubik_16,
	font_name_lumi_proggy_13,
	font_name_inba_tahoma_13,
	font_name_dna_montserrat_15,
	font_name_dna_pt_root_bold_15,
	font_name_dna_clarity_icon_50,
	font_name_cucumber_tahoma_14,
	font_name_cucumber_verdana_14,
	font_name_howeweware_minecraft_14,
	font_name_gamesense_sf_bold_15,
	font_name_millionware_tahoma_11,
	font_name_points_montserrat_italic_18,
	font_name_cod4_weapon_icon_48,
	font_name_menu_tahoma_9,
	font_name_menu_tahoma_bd_9,
	font_name_kamibebra_22,
	font_name_minesweeper_19,
	font_name_primordial_roboto_13,
	font_name_primordial_roboto_medium_13,
	font_name_grimoire_tahoma_bd_11,
	font_name_datashell_verdana_bd_12,
	font_name_primordial_tahoma_13,
	font_name_aventum_verdana_14,
	font_name_celerity_geist_17,
	font_name_velocity_inter_15,
	font_name_nonagon_verdana_15,
	font_name_max
};

enum e_custom_font_names {
	custom_font_name_indicator = 0,
	custom_font_name_esp,
	custom_font_name_net_graph,
	custom_font_name_max
};

enum e_glyph_tier {
	glyph_tier_basic = 0,
	glyph_tier_full
};

enum e_text_flags {
	text_flag_none       = 0,
	text_flag_dropshadow = 1,
	text_flag_outline    = 2
};

namespace n_render
{
	struct impl_t {
		/* render thread, inside Present: fonts, NewFrame, under(), function(), Render + menu fade split */
		void on_present( void* window, ID3D11Device* device, ID3D11DeviceContext* context, const std::function< void( ) >& under,
		                 const std::function< void( ) >& function );
		void on_release( );

		/* aspect "cheat overlay" stretch, 1 = off. f_view writes it every frame; stretch_overlays reads it after Render */
		std::atomic< float > m_overlay_stretch{ 1.f };

		float to_overlay_x( float screen_x );
		/* where a background list x lands after stretch_overlays ( inverse of to_overlay_x ) */
		float to_screen_x( float overlay_x );

		struct stretch_block_t {
			ImDrawList* m_list;
			int m_vertex_begin, m_vertex_end, m_command_begin, m_command_end;
			bool m_panel;
		};

		/* render thread. one block = one panel: own stretch pivot, dpi scaled when "dpi scale panels" is on */
		stretch_block_t begin_stretch_block( ImDrawList* list, bool panel = true );
		void end_stretch_block( stretch_block_t block );

		/* render thread, background list ( cs2 has no queued callback draws: the block opens right away ) */
		void queue_stretch_block_begin( );
		void queue_stretch_block_end( );

		std::vector< stretch_block_t > m_stretch_blocks;

		float m_dpi_scale       = 1.f;
		float m_dpi_panel_scale = 1.f;

		/* backbuffer px per window client px ( != 1 when the game res is below the window ) */
		ImVec2 m_client_scale{ 1.f, 1.f };

		/* io.MousePos before the dpi remap = screen px */
		ImVec2 screen_mouse( );
		float m_screen_mouse_x = -FLT_MAX, m_screen_mouse_y = -FLT_MAX;

		ImVec2 dpi_panel_pos( ImVec2 pos, ImVec2 size );
		ImVec2 dpi_panel_layout_pos( ImVec2 shown, ImVec2 size );
		ImVec2 panel_mouse( ImVec2 pos, ImVec2 size );

		std::shared_mutex m_font_mutex = { };

		ImFont *m_fonts[ e_font_names::font_name_max ]{ }, *m_custom_fonts[ e_custom_font_names::custom_font_name_max ]{ };
		int m_custom_text_flags[ e_custom_font_names::custom_font_name_max ]{ };
		ImFont* m_custom_outline[ e_custom_font_names::custom_font_name_max ]{ };

		/* menu style fonts: set only while the menu window draws, verdana pair otherwise */
		int m_menu_font_slots[ 2 ] = { e_font_names::font_name_verdana_11, e_font_names::font_name_verdana_bd_11 };

		ImFont* menu_font( const bool bold ) const
		{
			ImFont* const font = this->m_fonts[ this->m_menu_font_slots[ bold ] ];
			return font ? font : this->m_fonts[ bold ? e_font_names::font_name_verdana_bd_11 : e_font_names::font_name_verdana_11 ];
		}

		std::atomic< font_set_t* > m_pending_fonts{ nullptr };
		std::atomic< bool > m_font_build_running{ false };

		void install_fonts( font_set_t* set );

		bool m_initialised = false, m_reload_fonts = true;

		/* config load / lua font write: reload only if the font request changed ( forced reload = m_reload_fonts ) */
		bool m_reload_fonts_if_changed = false;
	};
}

inline n_render::impl_t g_render{ };

/* imgui fork hooks: window vertex scale ( imgui.cpp Begin ), dpi twin font ( imgui_draw.cpp RenderText / RenderChar ) */
float botox_dpi_window_scale( const ImGuiWindow* root );
const ImFont* botox_dpi_twin( const ImFont* font, const ImDrawList* list, const char* text, const char* text_end );

/* menu background blur ( botox misc screen pass ), false = not drawn */
bool screen_blur_fullscreen_smooth( ImDrawList* list, ImU32 tint, float amount );

/* rounded rect of blurred backdrop ( celerity / velocity dual kawase ), nothing drawn while the shaders compile */
void screen_blur_panel( ImDrawList* list, ImVec2 min, ImVec2 max, float rounding );
