#pragma once
#include "c_color.h"
#include "config.h"
#include "font_setting_t.h"

enum e_player_flags {
	player_flag_money = 0,
	player_flag_armor,
	player_flag_helmet,
	player_flag_kit,
	player_flag_defusing,
	player_flag_walking,
	player_flag_scoped,
	player_flag_flashed,
	player_flag_bomb,
	player_flag_hostage,
	player_flag_immunity,
	player_flag_wallbangable,
	player_flag_flashkill,
	player_flags_max
};

enum e_bar_side {
	bar_side_left = 0,
	bar_side_right,
	bar_side_top,
	bar_side_bottom,
	bar_side_corner
};

enum e_distance_unit {
	distance_unit_meters = 0,
	distance_unit_units,
	distance_unit_feet
};

enum e_avatar_position {
	avatar_position_name = 0,
	avatar_position_top,
	avatar_position_bottom,
	avatar_position_head
};

enum e_name_position {
	name_position_above = 0,
	name_position_below,
	name_position_inside_top,
	name_position_inside_bottom
};

enum e_box_outline_side {
	box_outline_side_inside = 0,
	box_outline_side_outside,
	box_outline_side_both
};

constexpr int chams_max_layers = 8;

enum e_skybox_type {
	skybox_off = 0,
	skybox_cloudy01,
	skybox_night02,
	skybox_night02b,
	skybox_baggage,
	skybox_tibet,
	skybox_vietnam,
	skybox_lunacy,
	skybox_embassy,
	skybox_italy,
	skybox_jungle,
	skybox_office,
	skybox_daylight01,
	skybox_daylight02,
	skybox_daylight03,
	skybox_daylight04,
	skybox_day02_05,
	skybox_nukeblank,
	skybox_dustblank,
	skybox_venice,
	skybox_vertigo,
	skybox_vertigoblue,
	skybox_dust,
	skybox_aztec,
	skybox_minecraft,
	skybox_custom, // m_skybox_custom = name scanned from csgo\materials\skybox
	skybox_max
};

enum e_font_flags : int {
	font_flag_no_antialias = 0,
	font_flag_dropshadow,
	font_flag_outline,
	font_flag_monospace,
	font_flag_bold,
	font_flag_max
};

enum e_log_types {
	log_type_hit_enemy,
	log_type_hit_teammate,
	log_type_purchase,
	log_type_votes,
	log_type_max,
};

/* detections multi-combo order, the label list must match it */
enum e_detection_types {
	detect_eb = 0,
	detect_tb,
	detect_sg,
	detect_ps,
	detect_hs,
	detect_rb,
	detect_bounce,
	detect_cs,
	detect_max
};

enum e_keybind_indicators {
	key_eb = 0,
	key_ps,
	key_ej,
	key_lj,
	key_dh,
	key_mj,
	key_jb,
	key_tb,
	key_sg,
	key_wc,
	key_st,
	key_psa,
	key_fr,
	key_lb,
	key_lg,
	key_lfc,
	key_fl,
	key_oh,
	key_ac,
	key_ab,
	key_tung,
	key_es,
	key_hsw,
	key_zb,
	key_az,
	key_esurf,
	key_ec,
	key_aal,
	key_bs,
	key_hs,
	key_bounce,
	key_cs,
	key_rb,
	key_max
};

enum e_keybind_labels {
	label_eb = 0,
	label_ps,
	label_ej,
	label_lj,
	label_dh,
	label_mj,
	label_jb,
	label_tb,
	label_sg,
	label_wc,
	label_fr,
	label_as,
	label_ast,
	label_bast,
	label_lb,
	label_lg,
	label_lfc,
	label_fl,
	label_oh,
	label_ac,
	label_ab,
	label_tung,
	label_es,
	label_hsw,
	label_zb,
	label_az,
	label_esurf,
	label_pjast,
	label_ec,
	label_aal,
	label_bs,
	label_hs,
	label_bounce,
	label_cs,
	label_rb,
	label_max
};

/* { menu name, default label }. default also keys the show/fade anims, so a rename never restarts them */
inline constexpr const char* k_keybind_labels[ label_max ][ 2 ] = {
	{ "edgebug", "eb" },       { "pixelsurf", "ps" },         { "edgejump", "ej" },       { "longjump", "lj" },
	{ "delayhop", "dh" },      { "minijump", "mj" },          { "jumpbug", "jb" },        { "texturebug", "tb" },
	{ "surf glue", "sg" },     { "wallclimb", "wc" },         { "fireman", "fr" },        { "autostrafe", "as" },
	{ "ps assist", "ast" },    { "bounce assist", "bast" },   { "ladder bug", "lb" },     { "ladder glide", "lg" },
	{ "freelook climb", "lfc" }, { "fast ladder", "fl" },     { "one hop", "oh" },        { "auto crouch", "ac" },
	{ "auto bounce", "ab" },   { "tung surf", "tung" },       { "edge skip", "es" },      { "half sideways", "hsw" },
	{ "zeus bug", "zb" },      { "air freeze", "az" },        { "edge surf", "esurf" },   { "pj assist", "pjast" },
	{ "edge catch", "ec" },    { "air align", "ag" },         { "backstab", "bs" },      { "headsurf", "hs" },
	{ "bounce", "bc" },        { "corner stuck", "cs" },    { "risebug", "rb" },
};

enum e_indicator_style {
	indicator_style_default = 0,
	indicator_style_static,
	indicator_style_smooth,
	indicator_style_mitosis,
	indicator_style_kamidere,
	indicator_style_squash,
	indicator_style_kamibebra,
	indicator_style_max
};

inline constexpr const char* k_indicator_style_names = "default\0static\0smooth\0mitosis\0kamidere\0squash & stretch\0kamibebra\0";

enum e_smooth_origin {
	smooth_origin_auto = 0,
	smooth_origin_right,
	smooth_origin_bottom,
	smooth_origin_left,
	smooth_origin_top,
	smooth_origin_center /* default style spawn: in place, fade, smooth reflow */
};

/* appended, saved configs keep 1 = right / 2 = bottom */
inline constexpr const char* k_shot_stamina_gradient_names = "off\0horizontal\0vertical\0by speed\0";
inline constexpr const char* k_smooth_origin_names ="auto\0right\0bottom\0left\0top\0center\0";

enum e_pre_layout {
	pre_layout_right = 0,
	pre_layout_above,
	pre_layout_below
};

inline constexpr const char* k_pre_layout_names = "right\0above\0below\0";

enum e_pre_align {
	pre_align_bottom = 0,
	pre_align_top
};

inline constexpr const char* k_pre_align_names = "bottom\0top\0";

enum e_hud_elements {
	hud_element_health = 0,
	hud_element_ammo,
	hud_element_weapon_select,
	hud_element_killfeed,
	hud_element_radar,
	hud_element_money,
	hud_element_timer,
	hud_element_chat,
	hud_element_alerts,
	hud_element_hint,
	hud_element_radio,
	hud_element_vote,
	hud_element_spectator,
	hud_element_freezepanel,
	hud_element_winpanel,
	hud_element_c4_icon,
	hud_element_max
};

namespace n_variables
{
	struct impl_t {
		ADD_VARIABLE( c_color, m_accent, c_color( 129, 99, 251, 255 ) );
		ADD_VARIABLE( float, m_dpi_scale, 100.f );
		ADD_VARIABLE( bool, m_dpi_scale_panels, false );
		ADD_VARIABLE( bool, m_menu_blur, false );
		ADD_VARIABLE( float, m_menu_blur_amount, 100.f );
		ADD_VARIABLE( float, m_menu_blur_darken, 18.f );
		ADD_VARIABLE( int, m_menu_style, 0 );
		ADD_VARIABLE( int, m_menu_opacity, 100 );
		ADD_VARIABLE( key_bind_t, m_menu_key, key_bind_t( 0x2D /* VK_INSERT */, 1 ) );

		ADD_VARIABLE( bool, m_knife_enable, false );
		ADD_VARIABLE( int, m_knife_model, 0 );
		ADD_VARIABLE( bool, m_knife_fix_view, false );
		ADD_VARIABLE( bool, m_knife_anims_enable, false );
		ADD_VARIABLE( int, m_knife_anims_model, 0 );
		ADD_VARIABLE( bool, m_deagle_spinner, false );
		ADD_VARIABLE( key_bind_t, m_deagle_spinner_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_pure_bypass, false );
		ADD_VARIABLE( bool, m_aaa_bypass, false );
		ADD_VARIABLE( int, m_knife_paint_kit, 0 );
		ADD_VARIABLE( float, m_knife_wear, 0.0001f );
		ADD_VARIABLE( int, m_knife_seed, 0 );
		ADD_VARIABLE( bool, m_knife_stattrak, false );
		ADD_VARIABLE( int, m_knife_stattrak_kills, 0 );
		// stattrak digits drawn from a white copy of stat_digit.vtf tinted by $color2 ( skins_changers.cpp stattrak_color )
		ADD_VARIABLE( std::string, m_knife_custom_name, "" );
		/* overwrites the kit's 4 palette colours in CCSWeaponVisualsDataProcessor::SetVisualsData.
		   only palette styles react (solid / ano / spray / hydro), "original" style ignores them */
		ADD_VARIABLE( bool, m_knife_custom_color, false );
		ADD_VARIABLE( c_color, m_knife_color_1, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_knife_color_2, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_knife_color_3, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_knife_color_4, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_gloves_enable, false );
		ADD_VARIABLE( int, m_gloves_model, 0 );
		ADD_VARIABLE( int, m_gloves_paint_kit, 0 );
		ADD_VARIABLE( float, m_gloves_wear, 0.0001f );
		ADD_VARIABLE( int, m_gloves_seed, 0 );
		// overwrites the glove kit's 8 $palettecolor values ( CCSClothingVisualsDataProcessor composite keyvalues )
		ADD_VARIABLE( bool, m_gloves_custom_color, false );
		ADD_VARIABLE_VECTOR( c_color, 8, m_gloves_colors, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_weapon_skins_enable, false );
		ADD_VARIABLE( int, m_weapon_skins_selected, 0 );
		ADD_VARIABLE_VECTOR( int, 35, m_weapon_skins_paint_kit, 0 );
		ADD_VARIABLE_VECTOR( float, 35, m_weapon_skins_wear, 0.0001f );
		ADD_VARIABLE_VECTOR( int, 35, m_weapon_skins_seed, 0 );
		ADD_VARIABLE_VECTOR( bool, 35, m_weapon_skins_stattrak, false );
		ADD_VARIABLE_VECTOR( int, 35, m_weapon_skins_stattrak_kills, 0 );
		ADD_VARIABLE_VECTOR( bool, 35, m_weapon_skins_stattrak_custom_color, false );
		ADD_VARIABLE_VECTOR( c_color, 35, m_weapon_skins_stattrak_color, c_color( 230, 110, 30, 255 ) );
		ADD_VARIABLE_VECTOR( std::string, 35, m_weapon_skins_custom_name, "" );
		ADD_VARIABLE_VECTOR( bool, 35, m_weapon_skins_custom_color, false );
		ADD_VARIABLE_VECTOR( c_color, 35, m_weapon_skins_color_1, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE_VECTOR( c_color, 35, m_weapon_skins_color_2, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE_VECTOR( c_color, 35, m_weapon_skins_color_3, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE_VECTOR( c_color, 35, m_weapon_skins_color_4, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( int, m_weapon_skins_sticker_slot, 0 );
		ADD_VARIABLE_VECTOR( int, 175, m_weapon_skins_sticker_kit, 0 );
		ADD_VARIABLE_VECTOR( float, 175, m_weapon_skins_sticker_wear, 0.f );
		ADD_VARIABLE_VECTOR( float, 175, m_weapon_skins_sticker_scale, 1.f );
		ADD_VARIABLE_VECTOR( float, 175, m_weapon_skins_sticker_rotation, 0.f );
		ADD_VARIABLE_VECTOR( std::string, 175, m_weapon_skins_sticker_image, "" );
		ADD_VARIABLE( bool, m_agent_enable, false );
		ADD_VARIABLE( int, m_agent_t, 0 );
		ADD_VARIABLE( int, m_agent_ct, 0 );
		ADD_VARIABLE( std::string, m_agent_t_custom, "" );
		ADD_VARIABLE( std::string, m_agent_ct_custom, "" );
		ADD_VARIABLE( bool, m_agent_custom_models, false );

		// vars above = ct set (+ both teams when same), _tside = t set, picked by SKIN_VAR
		ADD_VARIABLE( bool, m_skins_same_weapons, true );
		ADD_VARIABLE( bool, m_skins_same_player, true );
		ADD_VARIABLE( bool, m_knife_enable_tside, false );
		ADD_VARIABLE( int, m_knife_model_tside, 0 );
		ADD_VARIABLE( bool, m_knife_fix_view_tside, false );
		ADD_VARIABLE( bool, m_knife_anims_enable_tside, false );
		ADD_VARIABLE( int, m_knife_anims_model_tside, 0 );
		ADD_VARIABLE( int, m_knife_paint_kit_tside, 0 );
		ADD_VARIABLE( float, m_knife_wear_tside, 0.0001f );
		ADD_VARIABLE( int, m_knife_seed_tside, 0 );
		ADD_VARIABLE( bool, m_knife_stattrak_tside, false );
		ADD_VARIABLE( int, m_knife_stattrak_kills_tside, 0 );
		ADD_VARIABLE( std::string, m_knife_custom_name_tside, "" );
		ADD_VARIABLE( bool, m_knife_custom_color_tside, false );
		ADD_VARIABLE( c_color, m_knife_color_1_tside, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_knife_color_2_tside, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_knife_color_3_tside, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_knife_color_4_tside, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_gloves_enable_tside, false );
		ADD_VARIABLE( int, m_gloves_model_tside, 0 );
		ADD_VARIABLE( int, m_gloves_paint_kit_tside, 0 );
		ADD_VARIABLE( float, m_gloves_wear_tside, 0.0001f );
		ADD_VARIABLE( int, m_gloves_seed_tside, 0 );
		ADD_VARIABLE( bool, m_gloves_custom_color_tside, false );
		ADD_VARIABLE_VECTOR( c_color, 8, m_gloves_colors_tside, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_weapon_skins_enable_tside, false );
		ADD_VARIABLE_VECTOR( int, 35, m_weapon_skins_paint_kit_tside, 0 );
		ADD_VARIABLE_VECTOR( float, 35, m_weapon_skins_wear_tside, 0.0001f );
		ADD_VARIABLE_VECTOR( int, 35, m_weapon_skins_seed_tside, 0 );
		ADD_VARIABLE_VECTOR( bool, 35, m_weapon_skins_stattrak_tside, false );
		ADD_VARIABLE_VECTOR( int, 35, m_weapon_skins_stattrak_kills_tside, 0 );
		ADD_VARIABLE_VECTOR( bool, 35, m_weapon_skins_stattrak_custom_color_tside, false );
		ADD_VARIABLE_VECTOR( c_color, 35, m_weapon_skins_stattrak_color_tside, c_color( 230, 110, 30, 255 ) );
		ADD_VARIABLE_VECTOR( std::string, 35, m_weapon_skins_custom_name_tside, "" );
		ADD_VARIABLE_VECTOR( bool, 35, m_weapon_skins_custom_color_tside, false );
		ADD_VARIABLE_VECTOR( c_color, 35, m_weapon_skins_color_1_tside, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE_VECTOR( c_color, 35, m_weapon_skins_color_2_tside, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE_VECTOR( c_color, 35, m_weapon_skins_color_3_tside, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE_VECTOR( c_color, 35, m_weapon_skins_color_4_tside, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE_VECTOR( int, 175, m_weapon_skins_sticker_kit_tside, 0 );
		ADD_VARIABLE_VECTOR( float, 175, m_weapon_skins_sticker_wear_tside, 0.f );
		ADD_VARIABLE_VECTOR( float, 175, m_weapon_skins_sticker_scale_tside, 1.f );
		ADD_VARIABLE_VECTOR( float, 175, m_weapon_skins_sticker_rotation_tside, 0.f );
		ADD_VARIABLE_VECTOR( std::string, 175, m_weapon_skins_sticker_image_tside, "" );

		ADD_VARIABLE( bool, m_aimbot_enable, false );
		ADD_VARIABLE( key_bind_t, m_aimbot_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_aimbot_on_key, false );
		ADD_VARIABLE( bool, m_aimbot_silent, false );
		ADD_VARIABLE( float, m_aimbot_silent_step, 15.f );
		ADD_VARIABLE( bool, m_aimbot_no_switch, false );
		ADD_VARIABLE( float, m_aimbot_switch_delay, 0.25f );
		ADD_VARIABLE( bool, m_aimbot_scope_fov_scale, false );
		ADD_VARIABLE( int, m_aimbot_weapon_settings, 0 );
		/* general class: fov / smooth keep their old names so old cfgs load */
		ADD_VARIABLE( float, m_aimbot_fov, 5.f );
		ADD_VARIABLE( float, m_aimbot_smooth, 1.f );
		ADD_VARIABLE( bool, m_aimbot_rcs, true );
		ADD_VARIABLE( float, m_aimbot_rcs_scale, 2.f );
		ADD_VARIABLE( int, m_aimbot_hitbox, 0 );
		ADD_VARIABLE( float, m_aimbot_general_rcs, 100.f );
		ADD_VARIABLE_VECTOR( bool, 7, m_aimbot_hitboxes, true );
		ADD_VARIABLE( bool, m_aimbot_lethal_body, false );
		/* per class, aim_config order in aimbot.cpp: pistol, heavy pistol, rifle, smg, sniper, scout, heavy */
		ADD_VARIABLE_VECTOR( bool, 7, m_aimbot_class_override, false );
		ADD_VARIABLE_VECTOR( float, 7, m_aimbot_class_fov, 5.f );
		ADD_VARIABLE_VECTOR( float, 7, m_aimbot_class_smooth, 5.f );
		ADD_VARIABLE_VECTOR( float, 7, m_aimbot_class_rcs, 100.f );
		ADD_VARIABLE_VECTOR( bool, 49, m_aimbot_class_hitboxes, true );
		ADD_VARIABLE_VECTOR( bool, 7, m_aimbot_class_lethal_body, false );
		ADD_VARIABLE_VECTOR( float, 7, m_aimbot_class_rcs_scale, 2.f );
		ADD_VARIABLE_VECTOR( int, 7, m_aimbot_class_hitbox, 0 );
		ADD_VARIABLE( float, m_aimbot_hitchance, 0.f );
		ADD_VARIABLE_VECTOR( float, 7, m_aimbot_class_hitchance, 0.f );
		ADD_VARIABLE( int, m_aimbot_rcs_start, 1 );
		ADD_VARIABLE( float, m_aimbot_rcs_pitch, 100.f );
		ADD_VARIABLE( float, m_aimbot_rcs_yaw, 100.f );
		ADD_VARIABLE( bool, m_aimbot_rcs_only_with_aimbot, true );
		ADD_VARIABLE( bool, m_aimbot_autoshoot, false );
		ADD_VARIABLE( bool, m_aimbot_autoscope, false );
		ADD_VARIABLE( bool, m_aimbot_teammates, false );
		ADD_VARIABLE( bool, m_aimbot_vis_check, true );
		ADD_VARIABLE( bool, m_aimbot_autowall, false );
		ADD_VARIABLE( int, m_aimbot_min_damage, 1 );
		ADD_VARIABLE( bool, m_aimbot_draw_fov, false );
		ADD_VARIABLE( c_color, m_aimbot_fov_color, c_color( 255, 255, 255, 160 ) );

		ADD_VARIABLE( bool, m_triggerbot_enable, false );
		ADD_VARIABLE( key_bind_t, m_triggerbot_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( int, m_triggerbot_delay_ms, 0 );
		ADD_VARIABLE( bool, m_triggerbot_teammates, false );
		ADD_VARIABLE_VECTOR( bool, 5, m_triggerbot_hitboxes, true );
		ADD_VARIABLE( int, m_triggerbot_hitchance, 60 );
		ADD_VARIABLE( bool, m_triggerbot_autowall, false );
		ADD_VARIABLE( int, m_triggerbot_min_damage, 20 );
		ADD_VARIABLE( bool, m_triggerbot_scoped_only, true );

		ADD_VARIABLE( bool, m_grenade_aim, false );
		ADD_VARIABLE( key_bind_t, m_grenade_aim_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE_VECTOR( bool, 5, m_grenade_aim_types, true );
		ADD_VARIABLE( float, m_grenade_aim_fov, 30.f );
		ADD_VARIABLE( int, m_grenade_aim_arc, 0 );
		ADD_VARIABLE( bool, m_grenade_aim_bounce, false );
		ADD_VARIABLE( bool, m_grenade_aim_silent, true );
		ADD_VARIABLE( bool, m_grenade_aim_auto_throw, false );
		ADD_VARIABLE( bool, m_grenade_aim_draw, true );
		ADD_VARIABLE( c_color, m_grenade_aim_color, c_color( 255, 200, 60, 255 ) );

		ADD_VARIABLE( bool, m_players, false );
		ADD_VARIABLE( key_bind_t, m_players_key, key_bind_t( 0, 0 ) );
		ADD_VARIABLE( bool, m_players_teammates, false );
		ADD_VARIABLE( float, m_players_max_distance, 0.f );
		ADD_VARIABLE( bool, m_players_distance_fade, false );
		ADD_VARIABLE( bool, m_players_sound_only, false );
		ADD_VARIABLE( float, m_players_sound_duration, 1.5f );
		ADD_VARIABLE( bool, m_players_sound_fade, true );
		ADD_VARIABLE( bool, m_players_box, false );
		ADD_VARIABLE( bool, m_players_box_corner, false );
		ADD_VARIABLE( bool, m_players_box_3d, false );
		ADD_VARIABLE( bool, m_players_box_outline, false );
		ADD_VARIABLE( int, m_players_box_outline_side, e_box_outline_side::box_outline_side_both );
		ADD_VARIABLE( float, m_players_box_rounding, 0.f );
		ADD_VARIABLE( float, m_players_box_thickness, 1.f );
		ADD_VARIABLE( float, m_players_box_outline_thickness, 1.f );
		ADD_VARIABLE( c_color, m_players_box_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_players_box_outline_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( bool, m_players_box_visibility_colors, false );
		ADD_VARIABLE( c_color, m_players_box_visible_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_players_box_invisible_color, c_color( 255, 90, 90, 255 ) );
		ADD_VARIABLE( bool, m_players_box_fill, false );
		ADD_VARIABLE( c_color, m_players_box_fill_color, c_color( 0, 0, 0, 80 ) );
		ADD_VARIABLE( bool, m_players_box_fill_gradient, false );
		ADD_VARIABLE( c_color, m_players_box_fill_bottom_color, c_color( 0, 0, 0, 0 ) );
		ADD_VARIABLE( bool, m_players_health_bar, false );
		ADD_VARIABLE( int, m_players_health_bar_style, 0 );
		ADD_VARIABLE( int, m_players_health_bar_side, e_bar_side::bar_side_left );
		ADD_VARIABLE( float, m_players_health_bar_thickness, 2.f );
		ADD_VARIABLE( float, m_players_health_bar_corner_rounding, 6.f );
		ADD_VARIABLE( float, m_players_health_bar_corner_size, 0.33f );
		ADD_VARIABLE( int, m_players_health_bar_corner_pick, 0 );
		ADD_VARIABLE( bool, m_players_health_bar_outline, true );
		ADD_VARIABLE( bool, m_players_health_bar_custom_color, false );
		ADD_VARIABLE( bool, m_players_health_text, false );
		ADD_VARIABLE( bool, m_players_health_suffix, false );
		ADD_VARIABLE( int, m_players_health_text_style, 0 );
		ADD_VARIABLE( bool, m_players_health_text_custom_color, false );
		ADD_VARIABLE( c_color, m_players_health_text_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_players_health_bar_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_players_health_bar_bg_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( bool, m_players_health_bar_gradient, false );
		ADD_VARIABLE( c_color, m_players_health_bar_bottom_color, c_color( 255, 0, 0, 255 ) );
		ADD_VARIABLE( bool, m_players_name, false );
		ADD_VARIABLE( c_color, m_players_name_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( int, m_players_name_position, e_name_position::name_position_above );
		ADD_VARIABLE( bool, m_players_name_visibility_colors, false );
		ADD_VARIABLE( c_color, m_players_name_visible_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_players_name_invisible_color, c_color( 255, 90, 90, 255 ) );
		ADD_VARIABLE( bool, m_weapon_name, false );
		ADD_VARIABLE( c_color, m_weapon_name_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_weapon_icon, false );
		ADD_VARIABLE( c_color, m_weapon_icon_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_player_ammo_bar, false );
		ADD_VARIABLE( c_color, m_player_ammo_bar_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_players_skeleton, false );
		ADD_VARIABLE( c_color, m_players_skeleton_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( int, m_players_skeleton_type, 0 );
		ADD_VARIABLE( float, m_players_skeleton_thickness, 1.f );
		ADD_VARIABLE( bool, m_players_skeleton_circle_joints, false );
		ADD_VARIABLE( bool, m_players_skeleton_visibility_colors, false );
		ADD_VARIABLE( c_color, m_players_skeleton_visible_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_players_skeleton_invisible_color, c_color( 255, 90, 90, 255 ) );
		ADD_VARIABLE( bool, m_players_hitboxes, false );
		ADD_VARIABLE( int, m_players_hitboxes_mode, 0 );
		ADD_VARIABLE( c_color, m_players_hitboxes_color, c_color( 255, 255, 255, 150 ) );
		ADD_VARIABLE( float, m_players_hitboxes_thickness, 1.f );
		ADD_VARIABLE( float, m_players_hitboxes_duration, 2.f );
		ADD_VARIABLE( bool, m_glow_enable, false );
		ADD_VARIABLE( c_color, m_glow_vis_color, c_color( 224, 175, 86, 153 ) );
		ADD_VARIABLE( c_color, m_glow_invis_color, c_color( 114, 155, 221, 153 ) );
		ADD_VARIABLE( bool, m_glow_legacy, false );
		ADD_VARIABLE( int, m_glow_legacy_style, 0 );
		ADD_VARIABLE( bool, m_glow_normal_blend, false );
		ADD_VARIABLE( float, m_glow_thickness, 15.f );
		ADD_VARIABLE( bool, m_glow_gradient, false );
		ADD_VARIABLE( c_color, m_glow_vis_outer_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( c_color, m_glow_invis_outer_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( float, m_glow_gradient_inner, 60.f );
		ADD_VARIABLE( bool, m_glow_wave, false );
		ADD_VARIABLE( c_color, m_glow_wave_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( float, m_glow_wave_speed, 0.5f );
		ADD_VARIABLE( float, m_glow_wave_size, 0.35f );
		ADD_VARIABLE( float, m_glow_wave_strength, 0.8f );
		ADD_VARIABLE( bool, m_glow_wave_player, true );
		ADD_VARIABLE( float, m_glow_wave_angle, 0.f );
		ADD_VARIABLE( bool, m_glow_pulse, false );
		ADD_VARIABLE( float, m_glow_pulse_speed, 1.f );
		ADD_VARIABLE( float, m_glow_pulse_min, 35.f );
		ADD_VARIABLE( bool, m_inner_glow, false );
		ADD_VARIABLE( c_color, m_inner_glow_vis_color, c_color( 255, 255, 255, 200 ) );
		ADD_VARIABLE( c_color, m_inner_glow_invis_color, c_color( 114, 155, 221, 200 ) );
		ADD_VARIABLE( float, m_inner_glow_intensity, 1.5f );
		ADD_VARIABLE( float, m_inner_glow_size, 12.f );
		ADD_VARIABLE( bool, m_inner_glow_bones, true );
		ADD_VARIABLE( bool, m_inner_glow_model, true );
		ADD_VARIABLE( float, m_inner_glow_bone_width, 50.f );
		ADD_VARIABLE( bool, m_players_preview, false );
		ADD_VARIABLE( bool, m_players_avatar, false );
		ADD_VARIABLE( float, m_players_avatar_size, 14.f );
		ADD_VARIABLE( int, m_players_avatar_position, 1 );
		ADD_VARIABLE( float, m_players_avatar_head_scale, 1.f );
		ADD_VARIABLE( bool, m_out_of_fov_arrows, false );
		ADD_VARIABLE( c_color, m_out_of_fov_arrows_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_out_of_fov_arrows_wall_color, c_color( 255, 90, 90, 255 ) );
		ADD_VARIABLE( float, m_out_of_fov_arrows_width, 18.f );
		ADD_VARIABLE( float, m_out_of_fov_arrows_height, 22.f );
		ADD_VARIABLE( int, m_out_of_fov_arrows_distance, 200 );
		ADD_VARIABLE( bool, m_out_of_fov_arrows_avatar, false );
		ADD_VARIABLE( bool, m_out_of_fov_arrows_aspect, false );
		ADD_VARIABLE( int, m_out_of_fov_arrows_style, 0 );
		ADD_VARIABLE( int, m_out_of_fov_arrows_type, 0 );
		ADD_VARIABLE( c_color, m_out_of_fov_arrows_sound_color, c_color( 255, 160, 0, 255 ) );
		ADD_VARIABLE( float, m_out_of_fov_arrows_sound_duration, 1.5f );
		ADD_VARIABLE( bool, m_out_of_fov_arrows_sound_fade, true );
		ADD_VARIABLE( bool, m_players_distance, false );
		ADD_VARIABLE( int, m_players_distance_unit, e_distance_unit::distance_unit_meters );
		ADD_VARIABLE( c_color, m_players_distance_color, c_color( 255, 255, 255, 255 ) );

		ADD_VARIABLE( bool, m_players_flags, false );
		ADD_VARIABLE_VECTOR( bool, e_player_flags::player_flags_max, m_player_flags, false );
		ADD_VARIABLE( c_color, m_players_flags_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_players_flags_alert_color, c_color( 255, 90, 90, 255 ) );

		ADD_VARIABLE( bool, m_players_line_of_sight, false );
		ADD_VARIABLE( c_color, m_players_line_of_sight_color, c_color( 255, 0, 0, 255 ) );

		ADD_VARIABLE( bool, m_chams_enable, true );
		ADD_VARIABLE( bool, m_chams_local_enable, true );
		ADD_VARIABLE_VECTOR( int, chams_max_layers, m_chams_visible_layers, -1 );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_visible_colors, c_color( 114, 0, 221, 153 ) );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_visible_dark_colors, c_color( 20, 0, 60, 255 ) );
		ADD_VARIABLE_VECTOR( int, chams_max_layers, m_chams_occluded_layers, -1 );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_occluded_colors, c_color( 0, 200, 221, 153 ) );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_occluded_dark_colors, c_color( 0, 40, 60, 153 ) );
		ADD_VARIABLE( float, m_chams_two_tone_threshold, 0.5f );
		ADD_VARIABLE( float, m_chams_two_tone_edge, 0.f );
		ADD_VARIABLE( float, m_chams_glass_refract, 12.f );
		ADD_VARIABLE( float, m_chams_glass_bump, 1.f );
		ADD_VARIABLE( bool, m_chams_ragdolls, false );
		ADD_VARIABLE_VECTOR( int, chams_max_layers, m_chams_shot_layers, -1 );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_shot_colors, c_color( 255, 255, 255, 200 ) );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_shot_dark_colors, c_color( 60, 60, 60, 200 ) );
		ADD_VARIABLE( float, m_chams_shot_duration, 2.f );
		ADD_VARIABLE( bool, m_chams_shot_xqz, true );
		ADD_VARIABLE( float, m_sound_esp_min_volume, 0.f );
		ADD_VARIABLE( float, m_sound_esp_max_distance, 0.f );
		ADD_VARIABLE_VECTOR( int, chams_max_layers, m_chams_sound_layers, -1 );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_sound_colors, c_color( 255, 160, 0, 153 ) );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_sound_dark_colors, c_color( 60, 30, 0, 153 ) );
		ADD_VARIABLE( float, m_chams_sound_duration, 1.f );
		ADD_VARIABLE( bool, m_chams_sound_fade, true );
		ADD_VARIABLE_VECTOR( int, chams_max_layers, m_chams_arms_layers, -1 );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_arms_colors, c_color( 114, 0, 221, 153 ) );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_arms_dark_colors, c_color( 20, 0, 60, 255 ) );
		ADD_VARIABLE_VECTOR( int, chams_max_layers, m_chams_sleeve_layers, -1 );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_sleeve_colors, c_color( 0, 200, 221, 153 ) );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_sleeve_dark_colors, c_color( 0, 40, 60, 255 ) );
		ADD_VARIABLE_VECTOR( int, chams_max_layers, m_chams_weapon_layers, -1 );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_weapon_colors, c_color( 114, 155, 221, 153 ) );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_weapon_dark_colors, c_color( 20, 30, 60, 255 ) );
		ADD_VARIABLE_VECTOR( int, chams_max_layers, m_chams_trail_layers, -1 );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_trail_colors, c_color( 114, 155, 221, 153 ) );
		ADD_VARIABLE_VECTOR( c_color, chams_max_layers, m_chams_trail_dark_colors, c_color( 20, 30, 60, 153 ) );
		ADD_VARIABLE( float, m_chams_trail_time, 0.25f );
		ADD_VARIABLE( int, m_chams_trail_ghosts, 16 );
		ADD_VARIABLE( bool, m_chams_trail_gradient, true );

		ADD_VARIABLE( bool, m_dropped_weapons, false );
		ADD_VARIABLE( bool, m_dropped_weapons_box, false );
		ADD_VARIABLE( bool, m_dropped_weapons_box_corner, false );
		ADD_VARIABLE( bool, m_dropped_weapons_box_outline, false );
		ADD_VARIABLE( c_color, m_dropped_weapons_box_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_dropped_weapons_box_outline_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( bool, m_dropped_weapons_name, false );
		ADD_VARIABLE( c_color, m_dropped_weapons_name_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_dropped_weapons_icon, false );
		ADD_VARIABLE( c_color, m_dropped_weapons_icon_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_dropped_weapons_glow, false );
		ADD_VARIABLE( c_color, m_dropped_weapons_glow_vis_color, c_color( 255, 255, 255, 153 ) );
		ADD_VARIABLE( c_color, m_dropped_weapons_glow_invis_color, c_color( 114, 155, 221, 153 ) );

		ADD_VARIABLE( bool, m_bomb_esp, false );
		ADD_VARIABLE( bool, m_bomb_esp_icon, true );
		ADD_VARIABLE( bool, m_bomb_esp_timer, true );
		ADD_VARIABLE( c_color, m_bomb_esp_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_bomb_esp_defuse_color, c_color( 90, 255, 130, 255 ) );
		ADD_VARIABLE( c_color, m_bomb_esp_fail_color, c_color( 255, 90, 90, 255 ) );

		ADD_VARIABLE( bool, m_thrown_objects, false );
		ADD_VARIABLE( bool, m_thrown_objects_name, false );
		ADD_VARIABLE( c_color, m_thrown_objects_name_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_thrown_objects_icon, false );
		ADD_VARIABLE( c_color, m_thrown_objects_icon_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_grenade_warning, false );
		ADD_VARIABLE( bool, m_grenade_trajectories, false );
		ADD_VARIABLE( c_color, m_grenade_trajectories_color, c_color( 255, 71, 0, 255 ) );

		ADD_VARIABLE( bool, m_damage_numbers, false );
		ADD_VARIABLE( c_color, m_damage_numbers_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( float, m_damage_numbers_duration, 1.5f );
		ADD_VARIABLE( float, m_damage_numbers_speed, 20.f );
		ADD_VARIABLE( bool, m_damage_numbers_stack, true );

		ADD_VARIABLE( bool, m_bomb_timer_bar, false );
		ADD_VARIABLE( int, m_bomb_timer_bar_position, 60 );

		ADD_VARIABLE( bool, m_grenade_path, false );
		ADD_VARIABLE( c_color, m_grenade_path_color, c_color( 90, 160, 255, 255 ) );
		ADD_VARIABLE( c_color, m_grenade_path_bounce_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_grenade_path_detonate_color, c_color( 255, 90, 90, 255 ) );
		ADD_VARIABLE( float, m_grenade_path_thickness, 1.5f );
		ADD_VARIABLE( bool, m_grenade_path_radius, true );
		ADD_VARIABLE( bool, m_inaccuracy_overlay, false );
		ADD_VARIABLE( bool, m_recoil_overlay, false );
		ADD_VARIABLE( c_color, m_inaccuracy_overlay_color, c_color( 30, 30, 30, 60 ) );
		ADD_VARIABLE( bool, m_penetration_reticle, false );
		ADD_VARIABLE( bool, m_remove_scope, false );
		ADD_VARIABLE( bool, m_instant_scope, false );

		ADD_VARIABLE( bool, m_precipitation, false );
		ADD_VARIABLE( int, m_precipitation_type, 0 );
		ADD_VARIABLE( int, m_precipitation_clipart_shape, 1 );
		ADD_VARIABLE( int, m_precipitation_clipart_color_mode, 0 );
		ADD_VARIABLE( c_color, m_precipitation_clipart_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( float, m_precipitation_clipart_saturation, 0.7f );
		ADD_VARIABLE( float, m_precipitation_clipart_rainbow_speed, 0.2f );
		ADD_VARIABLE( int, m_precipitation_clipart_density, 600 );
		ADD_VARIABLE( float, m_precipitation_clipart_intensity, 2.f );
		ADD_VARIABLE( float, m_precipitation_clipart_glow_intensity, 2.f );
		ADD_VARIABLE( float, m_precipitation_clipart_gravity_x, 0.f );
		ADD_VARIABLE( float, m_precipitation_clipart_gravity_y, 0.f );
		ADD_VARIABLE( float, m_precipitation_clipart_gravity_z, 0.f );
		ADD_VARIABLE( float, m_precipitation_density, 80.f );
		ADD_VARIABLE( bool, m_fog, false );
		ADD_VARIABLE( float, m_fog_start, 0.f );
		ADD_VARIABLE( float, m_fog_end, 0.f );
		ADD_VARIABLE( c_color, m_fog_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( float, m_fog_density, 100.f );

		ADD_VARIABLE( int, m_skybox, e_skybox_type::skybox_off );
		ADD_VARIABLE( std::string, m_skybox_custom, "" );

		ADD_VARIABLE( bool, m_sun_angle, false );
		ADD_VARIABLE( float, m_sun_angle_pitch, 50.f );
		ADD_VARIABLE( float, m_sun_angle_yaw, 43.f );
		ADD_VARIABLE( float, m_sun_angle_roll, 0.f );
		ADD_VARIABLE( float, m_sun_angle_speed, 0.f );
		ADD_VARIABLE( float, m_sun_angle_shadow_distance, 0.f );

		/* engine defaults ( engine2 / client cvar registration ) */
		ADD_VARIABLE( bool, m_engine_dof, false );
		ADD_VARIABLE( float, m_engine_dof_near_blurry, -100.f );
		ADD_VARIABLE( float, m_engine_dof_near_crisp, 0.f );
		ADD_VARIABLE( float, m_engine_dof_far_crisp, 180.f );
		ADD_VARIABLE( float, m_engine_dof_far_blurry, 2000.f );
		ADD_VARIABLE( float, m_engine_dof_tilt, 0.5f );
		ADD_VARIABLE( float, m_engine_dof_radius_scale, 0.25f );
		ADD_VARIABLE( float, m_engine_dof_max_blur, 5.f );

		/* botox csgo names + defaults, color is ours ( black = csgo look ) */
		ADD_VARIABLE( bool, m_ambient_occlusion, false );
		ADD_VARIABLE( float, m_ambient_occlusion_radius, 40.f );
		ADD_VARIABLE( float, m_ambient_occlusion_intensity, 1.6f );
		ADD_VARIABLE( int, m_ambient_occlusion_samples, 12 );
		ADD_VARIABLE( float, m_ambient_occlusion_scale, 0.75f );
		ADD_VARIABLE( float, m_ambient_occlusion_bias, 0.2f );
		ADD_VARIABLE( float, m_ambient_occlusion_blur, 1.f );
		ADD_VARIABLE( float, m_ambient_occlusion_fade_start, 1200.f );
		ADD_VARIABLE( float, m_ambient_occlusion_fade_end, 3000.f );
		ADD_VARIABLE( bool, m_ambient_occlusion_fog_fade, true );
		ADD_VARIABLE( bool, m_ambient_occlusion_smoke_fade, true );
		ADD_VARIABLE( bool, m_ambient_occlusion_viewmodel, true );
		ADD_VARIABLE( c_color, m_ambient_occlusion_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( bool, m_ambient_occlusion_debug, false );

		ADD_VARIABLE( bool, m_reflections, false );
		ADD_VARIABLE( float, m_reflections_intensity, 0.5f );
		ADD_VARIABLE( float, m_reflections_distance, 4000.f );
		ADD_VARIABLE( float, m_reflections_blur, 0.5f );
		ADD_VARIABLE( float, m_reflections_falloff, 0.3f );
		ADD_VARIABLE( int, m_reflections_quality, 1 );
		ADD_VARIABLE( bool, m_reflections_smooth_normals, true );
		ADD_VARIABLE( bool, m_reflections_viewmodel, false );
		ADD_VARIABLE( bool, m_reflections_debug, false );

		/* botox csgo names + defaults ( depth_fx.cpp ) */
		ADD_VARIABLE( bool, m_emphasize, false );
		ADD_VARIABLE( float, m_emphasize_focus_depth, 0.f );
		ADD_VARIABLE( float, m_emphasize_focus_range, 0.f );
		ADD_VARIABLE( float, m_emphasize_focus_edge, 0.001f );
		ADD_VARIABLE( bool, m_emphasize_spherical, true );
		ADD_VARIABLE( int, m_emphasize_sphere_fov, 180 );
		ADD_VARIABLE( float, m_emphasize_sphere_x, 0.537f );
		ADD_VARIABLE( float, m_emphasize_sphere_y, 0.5f );
		ADD_VARIABLE( c_color, m_emphasize_blend_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( float, m_emphasize_blend_factor, 0.2f );
		ADD_VARIABLE( float, m_emphasize_effect_factor, 1.f );
		ADD_VARIABLE( bool, m_emphasize_viewmodel, false );

		ADD_VARIABLE( bool, m_show_depth, false );
		ADD_VARIABLE( int, m_show_depth_present_type, 0 );
		ADD_VARIABLE( bool, m_show_depth_blend, false );
		ADD_VARIABLE( bool, m_show_depth_live_preview, false );
		ADD_VARIABLE( bool, m_show_depth_upside_down, false );
		ADD_VARIABLE( bool, m_show_depth_reversed, false );
		ADD_VARIABLE( bool, m_show_depth_logarithmic, false );
		ADD_VARIABLE( float, m_show_depth_scale_x, 1.f );
		ADD_VARIABLE( float, m_show_depth_scale_y, 1.f );
		ADD_VARIABLE( int, m_show_depth_offset_x, 0 );
		ADD_VARIABLE( int, m_show_depth_offset_y, 0 );
		ADD_VARIABLE( float, m_show_depth_far_plane, 1000.f );
		ADD_VARIABLE( float, m_show_depth_multiplier, 1.f );

		ADD_VARIABLE( bool, m_adaptive_fog, false );
		ADD_VARIABLE( c_color, m_adaptive_fog_color, c_color( 230, 230, 230, 255 ) );
		ADD_VARIABLE( float, m_adaptive_fog_max, 0.8f );
		ADD_VARIABLE( float, m_adaptive_fog_curve, 1.5f );
		ADD_VARIABLE( float, m_adaptive_fog_start, 0.05f );
		ADD_VARIABLE( float, m_adaptive_fog_bloom_threshold, 10.25f );
		ADD_VARIABLE( float, m_adaptive_fog_bloom_power, 10.f );
		ADD_VARIABLE( float, m_adaptive_fog_bloom_width, 0.2f );
		ADD_VARIABLE( bool, m_adaptive_fog_viewmodel, false );

		ADD_VARIABLE( bool, m_depth_distort, false );
		ADD_VARIABLE( int, m_depth_distort_effect, 1 );
		ADD_VARIABLE( int, m_depth_distort_animate, 0 );
		ADD_VARIABLE( float, m_depth_distort_anim_speed, 1.f );
		ADD_VARIABLE( float, m_depth_distort_center_x, 0.5f );
		ADD_VARIABLE( float, m_depth_distort_center_y, 0.5f );
		ADD_VARIABLE( bool, m_depth_distort_use_offset, false );
		ADD_VARIABLE( float, m_depth_distort_offset_x, 0.5f );
		ADD_VARIABLE( float, m_depth_distort_offset_y, 0.5f );
		ADD_VARIABLE( float, m_depth_distort_radius, 0.5f );
		ADD_VARIABLE( float, m_depth_distort_tension, 1.f );
		ADD_VARIABLE( float, m_depth_distort_magnitude, -0.5f );
		ADD_VARIABLE( float, m_depth_distort_angle, 180.f );
		ADD_VARIABLE( bool, m_depth_distort_inverse, false );
		ADD_VARIABLE( float, m_depth_distort_inner_radius, 0.f );
		ADD_VARIABLE( int, m_depth_distort_splices, 10 );
		ADD_VARIABLE( float, m_depth_distort_amplitude, 1.f );
		ADD_VARIABLE( float, m_depth_distort_period, 0.25f );
		ADD_VARIABLE( float, m_depth_distort_phase, 0.f );
		ADD_VARIABLE( int, m_depth_distort_wave_type, 1 );
		ADD_VARIABLE( float, m_depth_distort_wave_angle, 0.f );
		ADD_VARIABLE( float, m_depth_distort_wave_period, 3.f );
		ADD_VARIABLE( float, m_depth_distort_wave_amplitude, 0.075f );
		ADD_VARIABLE( float, m_depth_distort_drunk_strength_x, 25.f );
		ADD_VARIABLE( float, m_depth_distort_drunk_strength_y, 25.f );
		ADD_VARIABLE( float, m_depth_distort_drunk_speed, 2.f );
		ADD_VARIABLE( float, m_depth_distort_drunk_angle, 180.f );
		ADD_VARIABLE( float, m_depth_distort_drunk_angle_speed, 1.f );
		ADD_VARIABLE( float, m_depth_distort_planet_rot_x, 0.5f );
		ADD_VARIABLE( float, m_depth_distort_planet_rot_y, 0.5f );
		ADD_VARIABLE( float, m_depth_distort_planet_rot_z, 0.5f );
		ADD_VARIABLE( float, m_depth_distort_planet_scale, 10.f );
		ADD_VARIABLE( float, m_depth_distort_planet_offset_x, 0.f );
		ADD_VARIABLE( float, m_depth_distort_planet_offset_y, 0.f );
		ADD_VARIABLE( float, m_depth_distort_planet_seam, 0.5f );
		ADD_VARIABLE( float, m_depth_distort_slit_position, 0.5f );
		ADD_VARIABLE( float, m_depth_distort_slit_speed, 1.f );
		ADD_VARIABLE( int, m_depth_distort_slit_direction, 0 );
		ADD_VARIABLE( c_color, m_depth_distort_border_color, c_color( 255, 0, 0, 255 ) );
		ADD_VARIABLE( float, m_depth_distort_aspect, 0.f );
		ADD_VARIABLE( float, m_depth_distort_aspect_angle, 0.f );
		ADD_VARIABLE( int, m_depth_distort_blend, 0 );
		ADD_VARIABLE( float, m_depth_distort_opacity, 1.f );
		ADD_VARIABLE( int, m_depth_distort_depth_mode, 0 );
		ADD_VARIABLE( float, m_depth_distort_depth_distance, 200.f );
		ADD_VARIABLE( float, m_depth_distort_depth_range, 0.f );
		ADD_VARIABLE( float, m_depth_distort_depth_ramp, 600.f );
		ADD_VARIABLE( bool, m_depth_distort_protect, true );
		ADD_VARIABLE( bool, m_depth_distort_fade, false );
		ADD_VARIABLE( bool, m_depth_distort_viewmodel, false );

		ADD_VARIABLE( bool, m_world_modulation, false );
		ADD_VARIABLE( c_color, m_world_modulation_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( float, m_world_modulation_brightness, 100.f );

		ADD_VARIABLE( bool, m_prop_modulation, false );
		ADD_VARIABLE( c_color, m_prop_modulation_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( float, m_prop_modulation_brightness, 100.f );

		ADD_VARIABLE( bool, m_skybox_modulation, false );
		ADD_VARIABLE( c_color, m_skybox_modulation_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( float, m_skybox_modulation_brightness, 100.f );

		ADD_VARIABLE( bool, m_lighting_modulation, false );
		ADD_VARIABLE( c_color, m_lighting_modulation_color, c_color( 255, 150, 60, 255 ) );
		ADD_VARIABLE( bool, m_lighting_modulation_lamps, true );
		ADD_VARIABLE( int, m_lighting_modulation_intensity, 4 );
		ADD_VARIABLE( float, m_lighting_modulation_radius, 95.f );
		ADD_VARIABLE( int, m_lighting_modulation_max, 32 );
		ADD_VARIABLE( float, m_lighting_modulation_distance, 450.f );
		ADD_VARIABLE( int, m_lighting_modulation_style, 1 );
		ADD_VARIABLE( bool, m_lighting_modulation_glows, true );
		ADD_VARIABLE( float, m_lighting_modulation_glow_brightness, 100.f );

		ADD_VARIABLE( bool, m_custom_smoke, false );
		ADD_VARIABLE( c_color, m_custom_smoke_color, c_color( 120, 175, 255, 255 ) );
		ADD_VARIABLE( bool, m_custom_molotov, false );
		ADD_VARIABLE( c_color, m_custom_molotov_color, c_color( 70, 150, 255, 255 ) );
		ADD_VARIABLE( bool, m_custom_blood, false );
		ADD_VARIABLE( c_color, m_custom_blood_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_footstep_fx, false );
		ADD_VARIABLE( int, m_footstep_fx_type, 0 );
		ADD_VARIABLE( bool, m_footstep_fx_custom_color, false );
		ADD_VARIABLE( c_color, m_footstep_fx_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_fullbright, false );
		ADD_VARIABLE( bool, m_flip_world, false );
		ADD_VARIABLE( bool, m_flip_world_mirror_hand, false );
		ADD_VARIABLE( bool, m_rear_mirror, false );
		ADD_VARIABLE( int, m_rear_mirror_width, 360 );
		ADD_VARIABLE( int, m_rear_mirror_height, 120 );
		ADD_VARIABLE( float, m_rear_mirror_fov, 90.f );
		ADD_VARIABLE( float, m_rear_mirror_rounding, 10.f );
		ADD_VARIABLE( bool, m_rear_mirror_flip, true );
		ADD_VARIABLE( bool, m_dlight, false );
		ADD_VARIABLE( bool, m_dlight_local, false );
		ADD_VARIABLE( c_color, m_dlight_local_color, c_color( 120, 160, 255, 255 ) );
		ADD_VARIABLE( float, m_dlight_radius, 150.f );
		ADD_VARIABLE( int, m_dlight_brightness, 5 );
		ADD_VARIABLE( int, m_ragdoll_gravity, 0 );
		ADD_VARIABLE( float, m_ragdoll_gravity_strength, 1.f );
		ADD_VARIABLE( bool, m_disable_post_processing, false );
		ADD_VARIABLE( bool, m_remove_hud_elements, false );
		ADD_VARIABLE_VECTOR( bool, e_hud_elements::hud_element_max, m_removed_hud_elements, false );
		ADD_VARIABLE( bool, m_keep_killfeed, false );
		ADD_VARIABLE( bool, m_killfeed_air_icon, false );
		ADD_VARIABLE( bool, m_old_shaders, false );
		ADD_VARIABLE( bool, m_old_shaders_weapons, true );
		ADD_VARIABLE( bool, m_old_shaders_arms, true );
		ADD_VARIABLE( bool, m_old_shaders_players, true );
		ADD_VARIABLE( bool, m_old_shaders_world, true );
		ADD_VARIABLE( bool, m_old_shaders_props, true );
		ADD_VARIABLE( bool, m_old_csgo, false );
		ADD_VARIABLE( bool, m_old_csgo_players, true );
		ADD_VARIABLE( bool, m_old_csgo_sounds, true );
		ADD_VARIABLE( bool, m_old_csgo_ranks, true );
		ADD_VARIABLE( bool, m_old_csgo_misc, true );
		ADD_VARIABLE( bool, m_old_csgo_inspect, true );
		ADD_VARIABLE( bool, m_world_texture, false );
		ADD_VARIABLE_VECTOR( int, 7, m_world_texture_preset, 0 );
		ADD_VARIABLE_VECTOR( std::string, 7, m_world_texture_custom, "" );
		ADD_VARIABLE( bool, m_world_texture_remove_decals, false );
		ADD_VARIABLE( bool, m_prop_texture, false );
		ADD_VARIABLE( int, m_prop_texture_preset, 0 );
		ADD_VARIABLE( std::string, m_prop_texture_custom, "" );
		ADD_VARIABLE( bool, m_flat_textures, false );
		ADD_VARIABLE( bool, m_remove_ragdolls, false );
		ADD_VARIABLE( bool, m_remove_first_person_legs, false );
		ADD_VARIABLE( bool, m_remove_visual_recoil, false );
		ADD_VARIABLE( bool, m_remove_smoke, false );
		ADD_VARIABLE( bool, m_remove_flash, false );
		ADD_VARIABLE( float, m_remove_flash_opacity, 0.f );
		ADD_VARIABLE( bool, m_blind_wire_smoke, false );
		ADD_VARIABLE( c_color, m_blind_wire_smoke_color, c_color( 90, 180, 255, 255 ) );
		ADD_VARIABLE( bool, m_blind_wire_flash, false );
		ADD_VARIABLE( c_color, m_blind_wire_flash_color, c_color( 20, 70, 190, 255 ) );

		ADD_VARIABLE( bool, m_bullet_tracers, false );
		ADD_VARIABLE( bool, m_bullet_tracers_local, true );
		ADD_VARIABLE( bool, m_bullet_tracers_team, false );
		ADD_VARIABLE( c_color, m_bullet_tracers_local_color, c_color( 150, 130, 255, 255 ) );
		ADD_VARIABLE( c_color, m_bullet_tracers_team_color, c_color( 80, 160, 255, 255 ) );
		ADD_VARIABLE( int, m_bullet_tracers_sprite, 0 );
		ADD_VARIABLE( float, m_bullet_tracers_life, 3.f );
		ADD_VARIABLE( float, m_bullet_tracers_width, 2.f );

		ADD_VARIABLE( bool, m_movement_trail, false );
		ADD_VARIABLE( c_color, m_movement_trail_color, c_color( 150, 130, 255, 255 ) );
		ADD_VARIABLE( c_color, m_movement_trail_crouch_color, c_color( 255, 130, 200, 255 ) );
		ADD_VARIABLE( bool, m_movement_trail_rainbow, false );
		ADD_VARIABLE( bool, m_movement_trail_air_only, true );
		ADD_VARIABLE( int, m_movement_trail_sprite, 1 );
		ADD_VARIABLE( float, m_movement_trail_life, 2.5f );
		ADD_VARIABLE( float, m_movement_trail_width, 3.f );

		ADD_VARIABLE( bool, m_bullet_impacts, false );
		ADD_VARIABLE( c_color, m_bullet_impacts_client_color, c_color( 255, 0, 0, 127 ) );
		ADD_VARIABLE( c_color, m_bullet_impacts_server_color, c_color( 0, 0, 255, 127 ) );
		ADD_VARIABLE( float, m_bullet_impacts_size, 2.f );
		ADD_VARIABLE( float, m_bullet_impacts_duration, 4.f );

		ADD_VARIABLE( bool, m_world_hit_marker, false );
		ADD_VARIABLE( c_color, m_world_hit_marker_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( float, m_world_hit_marker_size, 6.f );
		ADD_VARIABLE( float, m_world_hit_marker_duration, 1.f );

		ADD_VARIABLE( bool, m_third_person, false );
		ADD_VARIABLE( key_bind_t, m_third_person_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( float, m_third_person_distance, 100.f );
		ADD_VARIABLE( bool, m_third_person_collision, true );
		ADD_VARIABLE( float, m_third_person_offset_side, 0.f );
		ADD_VARIABLE( float, m_third_person_offset_up, 0.f );

		ADD_VARIABLE( bool, m_force_region, false );
		ADD_VARIABLE( int, m_force_region_index, 7 );

		ADD_VARIABLE( bool, m_aspect_ratio_enable, false );
		ADD_VARIABLE( float, m_aspect_ratio, 1.777778f );
		ADD_VARIABLE( bool, m_aspect_ratio_hud, false );
		ADD_VARIABLE( bool, m_aspect_ratio_overlay, false );
		ADD_VARIABLE( bool, m_aspect_ratio_cheat_overlay, false );
		ADD_VARIABLE( bool, m_resolution_spoof, false );
		ADD_VARIABLE( int, m_resolution_spoof_width, 1024 );
		ADD_VARIABLE( int, m_resolution_spoof_height, 768 );
		ADD_VARIABLE( bool, m_resolution_spoof_dump, false );
		ADD_VARIABLE( int, m_resolution_spoof_debug, 0 );
		ADD_VARIABLE( bool, m_resolution_spoof_stretch, true );
		/* dead end: mat_setvideomode (real mode change) CRASHES the game while injected */
		ADD_VARIABLE( bool, m_resolution_spoof_overlay, true );
		ADD_VARIABLE( bool, m_resolution_spoof_net_graph, true );

		ADD_VARIABLE( bool, m_color_correction, false );
		ADD_VARIABLE( float, m_color_correction_exposure, 0.f );
		ADD_VARIABLE( float, m_color_correction_red, 1.f );
		ADD_VARIABLE( float, m_color_correction_green, 1.f );
		ADD_VARIABLE( float, m_color_correction_blue, 1.f );
		ADD_VARIABLE( float, m_color_correction_hue, 0.f );
		ADD_VARIABLE( float, m_color_correction_saturation, 1.f );
		ADD_VARIABLE( float, m_color_correction_contrast, 1.f );
		ADD_VARIABLE( float, m_color_correction_temperature, 0.f );
		ADD_VARIABLE( float, m_color_correction_levels_in_black, 0.f );
		ADD_VARIABLE( float, m_color_correction_levels_in_white, 1.f );
		ADD_VARIABLE( float, m_color_correction_levels_gamma, 1.f );
		ADD_VARIABLE( float, m_color_correction_levels_out_black, 0.f );
		ADD_VARIABLE( float, m_color_correction_levels_out_white, 1.f );
		ADD_VARIABLE( float, m_color_correction_highlights, 0.f );
		ADD_VARIABLE( float, m_color_correction_shadows, 0.f );
		ADD_VARIABLE_VECTOR( float, 24, m_color_correction_curve_points, -1.f );
		ADD_VARIABLE_VECTOR( float, 24, m_color_correction_curve_red_points, -1.f );
		ADD_VARIABLE_VECTOR( float, 24, m_color_correction_curve_green_points, -1.f );
		ADD_VARIABLE_VECTOR( float, 24, m_color_correction_curve_blue_points, -1.f );
		ADD_VARIABLE( bool, m_sharpen, false );
		ADD_VARIABLE( float, m_sharpen_strength, 0.65f );
		ADD_VARIABLE( float, m_sharpen_threshold, 0.f );
		ADD_VARIABLE( bool, m_film_grain, false );
		ADD_VARIABLE( float, m_film_grain_intensity, 0.05f );
		ADD_VARIABLE( float, m_film_grain_size, 1.6f );
		ADD_VARIABLE( float, m_film_grain_response_position, 0.5f );
		ADD_VARIABLE( float, m_film_grain_response_range, 0.5f );
		ADD_VARIABLE( float, m_film_grain_response_minimum, 0.f );
		ADD_VARIABLE( bool, m_vignette, false );
		ADD_VARIABLE( c_color, m_vignette_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( float, m_vignette_radius, 0.45f );
		ADD_VARIABLE( float, m_vignette_feather, 0.5f );
		ADD_VARIABLE( float, m_vignette_aspect, 1.f );
		ADD_VARIABLE( float, m_vignette_blur, 0.f );
		ADD_VARIABLE( bool, m_vignette_invert, false );
		ADD_VARIABLE( bool, m_invert_filter, false );
		ADD_VARIABLE( int, m_invert_filter_mode, 0 );
		ADD_VARIABLE( float, m_invert_filter_strength, 1.f );
		ADD_VARIABLE( bool, m_posterize, false );
		ADD_VARIABLE( int, m_posterize_levels, 6 );
		ADD_VARIABLE( float, m_posterize_dither, 0.f );
		ADD_VARIABLE( float, m_posterize_strength, 1.f );
		ADD_VARIABLE( bool, m_deband, false );
		ADD_VARIABLE( int, m_deband_iterations, 2 );
		ADD_VARIABLE( float, m_deband_strength, 10.f );
		ADD_VARIABLE( float, m_deband_radius, 14.f );
		ADD_VARIABLE( float, m_deband_grain, 16.f );
		ADD_VARIABLE( bool, m_channel_shift, false );
		ADD_VARIABLE( float, m_channel_shift_red_x, 3.f );
		ADD_VARIABLE( float, m_channel_shift_red_y, 0.f );
		ADD_VARIABLE( float, m_channel_shift_green_x, 0.f );
		ADD_VARIABLE( float, m_channel_shift_green_y, 0.f );
		ADD_VARIABLE( float, m_channel_shift_blue_x, -3.f );
		ADD_VARIABLE( float, m_channel_shift_blue_y, 0.f );
		/* on: shift leaves color correction, runs in depth_fx.cpp */
		ADD_VARIABLE( bool, m_channel_shift_depth, false );
		ADD_VARIABLE( int, m_channel_shift_depth_mode, 0 );
		ADD_VARIABLE( float, m_channel_shift_depth_distance, 200.f );
		ADD_VARIABLE( float, m_channel_shift_depth_range, 0.f );
		ADD_VARIABLE( float, m_channel_shift_depth_ramp, 600.f );

		ADD_VARIABLE( bool, m_bloom, false );
		ADD_VARIABLE( float, m_bloom_intensity, 1.2f );
		ADD_VARIABLE( float, m_bloom_curve, 1.5f );
		ADD_VARIABLE( float, m_bloom_radius, 0.67f );
		ADD_VARIABLE( float, m_bloom_saturation, 2.f );
		ADD_VARIABLE( float, m_bloom_aspect, 0.f );

		ADD_VARIABLE( bool, m_motion_blur_test, false );
		ADD_VARIABLE( bool, m_true_motion_blur, false );
		ADD_VARIABLE( float, m_true_motion_blur_shutter, 8.f );
		ADD_VARIABLE( float, m_true_motion_blur_camera, 1.f );
		ADD_VARIABLE( int, m_true_motion_blur_samples, 32 );
		ADD_VARIABLE( float, m_true_motion_blur_max, 0.06f );
		ADD_VARIABLE( float, m_true_motion_blur_gamma, 1.f );
		ADD_VARIABLE( bool, m_true_motion_blur_depth, true );
		ADD_VARIABLE( int, m_true_motion_blur_debug, 0 );
		ADD_VARIABLE( bool, m_true_motion_blur_vm, true );
		ADD_VARIABLE( float, m_true_motion_blur_vm_trail, 8.f );
		ADD_VARIABLE( float, m_true_motion_blur_vm_streak, 0.f );
		ADD_VARIABLE( float, m_true_motion_blur_vm_amount, 1.f );


		/* visuals - viewmodel. offset + roll go in override_view, which runs after CalcViewModelView. fov must not:
		   fovViewmodel is written after OverrideView, so draw_view_models writes it. no master toggle, each row gates itself */
		ADD_VARIABLE( bool, m_viewmodel_offset_enable, false );
		ADD_VARIABLE( float, m_viewmodel_x, 0.f );
		ADD_VARIABLE( float, m_viewmodel_y, 0.f );
		ADD_VARIABLE( float, m_viewmodel_z, 0.f );
		ADD_VARIABLE( float, m_viewmodel_roll, 0.f );
		ADD_VARIABLE( bool, m_viewmodel_fov_enable, false );
		ADD_VARIABLE( float, m_viewmodel_fov, 68.f );
		ADD_VARIABLE( bool, m_world_fov_enable, false );
		ADD_VARIABLE( float, m_world_fov, 0.f );
		ADD_VARIABLE( bool, m_weapon_sway, false );
		ADD_VARIABLE( float, m_weapon_sway_scale, 1.6f );
		ADD_VARIABLE( bool, m_old_weapon_models, false );
		ADD_VARIABLE( bool, m_weapon_sheen, false );
		ADD_VARIABLE( c_color, m_weapon_sheen_color, c_color( 200, 20, 15, 255 ) );
		ADD_VARIABLE( float, m_weapon_sheen_delay, 5.f );
		ADD_VARIABLE( bool, m_weapon_sheen_normal, false );
		ADD_VARIABLE( float, m_weapon_sheen_env, 3.f );
		ADD_VARIABLE( float, m_weapon_sheen_width, 0.4f );
		ADD_VARIABLE( bool, m_viewmodel_bob, false );
		ADD_VARIABLE( float, m_viewmodel_bob_cycle, 0.98f );
		ADD_VARIABLE( float, m_viewmodel_bob_vertical, 0.25f );
		ADD_VARIABLE( float, m_viewmodel_bob_lateral, 0.4f );
		ADD_VARIABLE( float, m_viewmodel_bob_lower, 21.f );
		ADD_VARIABLE( bool, m_viewmodel_csgo, false );
		ADD_VARIABLE( float, m_viewmodel_shift_left, 1.5f );
		ADD_VARIABLE( float, m_viewmodel_shift_right, 0.75f );
		ADD_VARIABLE( bool, m_viewmodel_low_fps, false );
		ADD_VARIABLE( float, m_viewmodel_low_fps_rate, 24.f );

		ADD_VARIABLE( bool, m_mv_bhop, false );
		ADD_VARIABLE( int, m_mv_bhop_hit_chance, 100 );
		ADD_VARIABLE( bool, m_mv_air_strafe, false );
		ADD_VARIABLE( bool, m_mv_air_strafe_directional, true );
		ADD_VARIABLE( int, m_mv_air_strafe_type, 0 );
		ADD_VARIABLE( bool, m_mv_strafe_quantized, false );
		ADD_VARIABLE( key_bind_t, m_mv_air_strafe_key, key_bind_t( 0, 0 ) );
		ADD_VARIABLE( bool, m_mv_jump_bug, false );
		ADD_VARIABLE( key_bind_t, m_mv_jump_bug_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_mv_fast_ladder, false );
		ADD_VARIABLE( key_bind_t, m_mv_fast_ladder_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_mv_edge_jump, false );
		ADD_VARIABLE( key_bind_t, m_mv_edge_jump_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_mv_edge_stop, false );
		ADD_VARIABLE( key_bind_t, m_mv_edge_stop_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_mv_slow_walk, false );
		ADD_VARIABLE( key_bind_t, m_mv_slow_walk_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( float, m_mv_slow_walk_speed, 33.f );
		ADD_VARIABLE( bool, m_mv_quick_stop, false );
		ADD_VARIABLE( bool, m_mv_quick_stop_on_land, false );
		ADD_VARIABLE( bool, m_mv_blockbot, false );
		ADD_VARIABLE( key_bind_t, m_mv_blockbot_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_mv_edge_jump_ladder, false );
		ADD_VARIABLE( bool, m_mv_jump_bug_standing, true );
		ADD_VARIABLE( bool, m_mv_jump_bug_crouching, true );
		ADD_VARIABLE( bool, m_mv_long_jump, false );
		ADD_VARIABLE( key_bind_t, m_mv_long_jump_key, key_bind_t( 0, 0 ) );
		ADD_VARIABLE( bool, m_mv_long_jump_adaptive, false );
		ADD_VARIABLE_VECTOR( bool, 3, m_mv_long_jump_adaptive_stop, true );
		ADD_VARIABLE( float, m_mv_long_jump_adaptive_time, 0.3f );
		ADD_VARIABLE( bool, m_mv_long_jump_edge_jump, false );
		ADD_VARIABLE( bool, m_mv_long_jump_edge_jump_ladder, false );
		ADD_VARIABLE( bool, m_mv_mini_jump, false );
		ADD_VARIABLE( key_bind_t, m_mv_mini_jump_key, key_bind_t( 0, 0 ) );
		ADD_VARIABLE( bool, m_mv_mini_jump_edge_jump, false );
		ADD_VARIABLE( bool, m_mv_mini_jump_hold_duck, false );
		ADD_VARIABLE( bool, m_mv_crouch_bug, false );
		ADD_VARIABLE( key_bind_t, m_mv_crouch_bug_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_mv_crouch_bug_standing, true );
		ADD_VARIABLE( bool, m_mv_crouch_bug_crouching, true );
		ADD_VARIABLE( bool, m_mv_crouch_bug_fall_damage, false );
		ADD_VARIABLE( bool, m_mv_delay_hop, false );
		ADD_VARIABLE( key_bind_t, m_mv_delay_hop_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( int, m_mv_delay_hop_ticks, 2 );
		ADD_VARIABLE( bool, m_mv_air_duck, false );
		ADD_VARIABLE( key_bind_t, m_mv_air_duck_key, key_bind_t( 0, 0 ) );
		ADD_VARIABLE( bool, m_mv_auto_duck, false );
		ADD_VARIABLE( key_bind_t, m_mv_auto_duck_key, key_bind_t( 0, 0 ) );
		ADD_VARIABLE( int, m_mv_auto_duck_ticks, 6 );
		ADD_VARIABLE( bool, m_mv_no_ladder_regrab, false );
		ADD_VARIABLE( bool, m_mv_no_ladder_regrab_ignore_held, true );
		ADD_VARIABLE( bool, m_mv_ladder_glide, false );
		ADD_VARIABLE( key_bind_t, m_mv_ladder_glide_key, key_bind_t( 0, 0 ) );
		ADD_VARIABLE( bool, m_mv_instant_descent, false );
		ADD_VARIABLE( key_bind_t, m_mv_instant_descent_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_mv_snap_tap, false );
		ADD_VARIABLE( bool, m_mv_null_strafes, false );
		ADD_VARIABLE( bool, m_mv_legit_strafe, false );
		ADD_VARIABLE( key_bind_t, m_mv_legit_strafe_key, key_bind_t( 0, 0 ) );
		ADD_VARIABLE( bool, m_mv_legit_strafe_check_mouse, true );
		ADD_VARIABLE( bool, m_mv_legit_strafe_check_buttons, false );

		ADD_VARIABLE( bool, m_mv_edge_bug, false );
		ADD_VARIABLE( key_bind_t, m_mv_edge_bug_key, key_bind_t( 0, 1 ) );
		/* botox csgo edgebug style 0 ( csgo m_edgebug_* names, same defaults ) */
		ADD_VARIABLE( float, m_mv_edge_bug_predict_time, 0.35f );
		ADD_VARIABLE( int, m_mv_edge_bug_detection_mode, 0 );
		ADD_VARIABLE( bool, m_mv_edge_bug_autostrafe_to_edge, true );
		ADD_VARIABLE( float, m_mv_edge_bug_autostrafe_max_angle, 180.f );
		ADD_VARIABLE_VECTOR( bool, 2, m_mv_edge_bug_types, true );
		ADD_VARIABLE( bool, m_mv_edge_bug_cur_stance, false );
		ADD_VARIABLE( bool, m_mv_edge_bug_dont_unduck, false );
		ADD_VARIABLE( bool, m_mv_edge_bug_mouse_steer, true );
		ADD_VARIABLE( int, m_mv_edge_bug_paths, 3 );
		ADD_VARIABLE( bool, m_mv_edge_bug_steer_keep_stance, false );
		ADD_VARIABLE( float, m_mv_edge_bug_search_effort, 1.f );
		ADD_VARIABLE( bool, m_mv_edge_bug_search_rising, false );
		ADD_VARIABLE( bool, m_mv_edge_bug_duck_timing, true );
		ADD_VARIABLE( bool, m_mv_edge_bug_full_window, true );
		ADD_VARIABLE( bool, m_mv_edge_bug_lip_refine, true );
		ADD_VARIABLE( bool, m_mv_edge_bug_lip_exit, true );
		ADD_VARIABLE( bool, m_mv_edge_bug_scout, true );
		ADD_VARIABLE( float, m_mv_edge_bug_max_turn, 100.f );
		ADD_VARIABLE( int, m_mv_edge_bug_refine_steps, 7 );
		ADD_VARIABLE( bool, m_mv_edge_bug_path_bend, true );
		ADD_VARIABLE( bool, m_mv_edge_bug_ebanat_shapes, true );
		ADD_VARIABLE( bool, m_mv_edge_bug_mouse_lock, false );
		ADD_VARIABLE( int, m_mv_edge_bug_mouse_lock_type, 1 );
		ADD_VARIABLE( float, m_mv_edge_bug_mouse_lock_strength, 100.f );
		ADD_VARIABLE( bool, m_mv_edge_bug_visualize, false );
		ADD_VARIABLE( c_color, m_mv_edge_bug_visualize_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( float, m_mv_edge_bug_visualize_thickness, 1.5f );
		ADD_VARIABLE( int, m_mv_edge_bug_visualize_shape, 0 );
		ADD_VARIABLE( int, m_mv_edge_bug_visualize_fill, 0 );
		ADD_VARIABLE( float, m_mv_edge_bug_visualize_fill_alpha, 0.35f );
		ADD_VARIABLE( c_color, m_mv_edge_bug_visualize_pad_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_mv_edge_bug_visualize_projected, false );
		ADD_VARIABLE( float, m_mv_edge_bug_visualize_size, 16.f );
		ADD_VARIABLE( bool, m_mv_edge_bug_dirty_detections, false );
		ADD_VARIABLE( int, m_mv_edge_bug_sound, 4 );
		ADD_VARIABLE( std::string, m_mv_edge_bug_sound_file, "" );
		ADD_VARIABLE( float, m_mv_edge_bug_sound_volume, 1.f );
		ADD_VARIABLE( bool, m_mv_edge_bug_flash, true );
		ADD_VARIABLE( c_color, m_mv_edge_bug_flash_color, c_color( 145, 60, 255, 105 ) );
		ADD_VARIABLE( int, m_mv_edge_bug_flash_duration, 280 );
		/* botox csgo edge skip ( csgo m_edge_skip_* names, same defaults ) */
		ADD_VARIABLE( bool, m_mv_edge_skip, false );
		ADD_VARIABLE( key_bind_t, m_mv_edge_skip_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_mv_edge_skip_use_eb, true );
		ADD_VARIABLE( float, m_mv_edge_skip_predict_time, 0.35f );
		ADD_VARIABLE( float, m_mv_edge_skip_max_angle, 180.f );
		ADD_VARIABLE( int, m_mv_edge_skip_search_amount, 2 );
		ADD_VARIABLE( bool, m_mv_edge_skip_mouse_lock, false );
		ADD_VARIABLE( int, m_mv_edge_skip_mouse_lock_type, 1 );
		ADD_VARIABLE( float, m_mv_edge_skip_mouse_lock_strength, 100.f );
		ADD_VARIABLE( int, m_mv_edge_skip_sound, 0 );
		ADD_VARIABLE( std::string, m_mv_edge_skip_sound_file, "" );
		ADD_VARIABLE( float, m_mv_edge_skip_sound_volume, 1.f );
		ADD_VARIABLE( bool, m_mv_edge_skip_visualize, false );

		ADD_VARIABLE( bool, m_mv_pixel_surf, false );
		ADD_VARIABLE( key_bind_t, m_mv_pixel_surf_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( int, m_mv_pixel_surf_sound, 0 );
		ADD_VARIABLE( std::string, m_mv_pixel_surf_sound_file, "" );
		ADD_VARIABLE( float, m_mv_pixel_surf_sound_volume, 1.f );

		ADD_VARIABLE( bool, m_mv_texture_bug, false );
		ADD_VARIABLE( key_bind_t, m_mv_texture_bug_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( int, m_mv_texture_bug_sound, 0 );
		ADD_VARIABLE( std::string, m_mv_texture_bug_sound_file, "" );
		ADD_VARIABLE( float, m_mv_texture_bug_sound_volume, 1.f );
		/* leg surf engine knobs, shared by the pixel surf and texture bug binds */
		ADD_VARIABLE( bool, m_mv_leg_surf_duck_pose, true );
		ADD_VARIABLE( bool, m_mv_leg_surf_accel, false );
		ADD_VARIABLE( bool, m_mv_leg_surf_accel_legit, false );
		ADD_VARIABLE( float, m_mv_leg_surf_assist_fov, 30.f );
		ADD_VARIABLE( int, m_mv_leg_surf_assist_ticks, 32 );

		ADD_VARIABLE( bool, m_mv_rise_bug, false );
		ADD_VARIABLE( key_bind_t, m_mv_rise_bug_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_mv_rise_bug_visualise, true );
		ADD_VARIABLE( bool, m_mv_rise_bug_simple, false );
		ADD_VARIABLE( int, m_mv_rise_bug_distance, 500 );
		ADD_VARIABLE( int, m_mv_rise_bug_min_length, 0 );

		ADD_VARIABLE( bool, m_mv_head_surf, false );
		ADD_VARIABLE( key_bind_t, m_mv_head_surf_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_mv_head_surf_visualise, true );
		ADD_VARIABLE( bool, m_mv_head_surf_lines, true );
		ADD_VARIABLE( bool, m_mv_head_surf_simple, false );
		ADD_VARIABLE( int, m_mv_head_surf_distance, 500 );
		ADD_VARIABLE( bool, m_mv_head_surf_reverse_brake, false );
		ADD_VARIABLE( int, m_mv_head_surf_sound, 0 );
		ADD_VARIABLE( std::string, m_mv_head_surf_sound_file, "" );
		ADD_VARIABLE( float, m_mv_head_surf_sound_volume, 1.f );

		ADD_VARIABLE( bool, m_mv_surf_glue, false );
		ADD_VARIABLE( key_bind_t, m_mv_surf_glue_key, key_bind_t( 0, 1 ) );

		ADD_VARIABLE( bool, m_mv_fireman, false );
		ADD_VARIABLE( key_bind_t, m_mv_fireman_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_mv_fireman_side_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_mv_fireman_sides_only, false );
		ADD_VARIABLE( bool, m_mv_fireman_crouch_jump, true );
		ADD_VARIABLE( bool, m_mv_fireman_approach, true );
		ADD_VARIABLE( bool, m_mv_fireman_diagnostics, false );

		ADD_VARIABLE( bool, m_healthshot_effect, false );
		ADD_VARIABLE_VECTOR( bool, 3, m_healthshot_triggers, true );
		ADD_VARIABLE( float, m_healthshot_duration, 1.f );
		ADD_VARIABLE( bool, m_death_particles, false );
		ADD_VARIABLE( int, m_death_particles_type, 0 );
		ADD_VARIABLE( int, m_death_particles_soul_style, 0 );
		ADD_VARIABLE( int, m_death_particles_soul_shape, 0 );
		ADD_VARIABLE( c_color, m_death_particles_color, c_color( 140, 200, 255, 255 ) );
		ADD_VARIABLE( int, m_death_particles_amount, 8 );
		ADD_VARIABLE( float, m_death_particles_size, 1.f );
		ADD_VARIABLE( float, m_death_particles_lifetime, 3.f );
		ADD_VARIABLE( bool, m_death_particles_multicolor, false );
		ADD_VARIABLE( bool, m_death_particles_model_colors, false );
		ADD_VARIABLE( bool, m_death_particles_glow, true );
		ADD_VARIABLE( int, m_death_particles_mc_mode, 0 );
		ADD_VARIABLE( float, m_death_particles_mc_xp_time, 10.f );
		ADD_VARIABLE( key_bind_t, m_free_point_key, key_bind_t( 0, 1 ) );

		ADD_VARIABLE( bool, m_pixel_calc, false );
		ADD_VARIABLE( key_bind_t, m_pixel_calc_aim_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_pixel_calc_solve_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_pixel_calc_show_point, true );
		ADD_VARIABLE( int, m_pixel_calc_moves, 1023 );
		ADD_VARIABLE( int, m_pixel_calc_type, 0 );
		ADD_VARIABLE( bool, m_pixel_calc_advanced_readout, false );

		ADD_VARIABLE( bool, m_route_calc, false );
		ADD_VARIABLE( key_bind_t, m_route_calc_add_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_route_calc_solve_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_route_calc_delete_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_route_calc_clear_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( int, m_route_calc_max_results, 6 );
		ADD_VARIABLE( int, m_route_calc_popup_time, 6 );
		ADD_VARIABLE( int, m_route_calc_delay_ticks, 2 );
		ADD_VARIABLE( bool, m_route_calc_start_here, true );
		ADD_VARIABLE( int, m_route_calc_start_styles, 31 );
		ADD_VARIABLE( int, m_route_calc_global_moves, 1023 );
		/* add a point the pixel finder never marked as a pixelsurf as one anyway */
		ADD_VARIABLE( bool, m_route_calc_allow_invalid, false );
		ADD_VARIABLE( bool, m_route_calc_snap_edge, false );
		ADD_VARIABLE( bool, m_route_calc_show_keys, true );
		ADD_VARIABLE( bool, m_route_calc_show_path, true );
		ADD_VARIABLE( int, m_route_calc_path_alpha, 255 );
		ADD_VARIABLE( float, m_route_calc_path_thickness, 2.f );
		ADD_VARIABLE( bool, m_route_calc_show_bar, true );
		ADD_VARIABLE( bool, m_route_calc_advanced_readout, false );
		ADD_VARIABLE( bool, m_route_calc_pinned, false );
		ADD_VARIABLE( bool, m_dist_calc, false );
		ADD_VARIABLE( key_bind_t, m_dist_calc_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_detections, false );
		ADD_VARIABLE_VECTOR( bool, e_detection_types::detect_max, m_detection_types, false );
		ADD_VARIABLE( std::string, m_detection_label, "botox" );
		ADD_VARIABLE( bool, m_detection_stack_eb, false );
		ADD_VARIABLE( std::string, m_detection_separator, " | " );
		ADD_VARIABLE( c_color, m_detection_separator_color, c_color( 190, 190, 190, 255 ) );
		ADD_VARIABLE( c_color, m_detection_label_color, c_color( 190, 190, 190, 255 ) );
		ADD_VARIABLE( int, m_detection_prefix_mode, 0 );
		ADD_VARIABLE( c_color, m_detection_prefix_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( std::string, m_detection_prefix, "" );
		ADD_VARIABLE_VECTOR( std::string, 16, m_detection_prefixes, "" );
		ADD_VARIABLE( int, m_detection_prefixes_count, 0 );
		ADD_VARIABLE( bool, m_hit_marker, false );
		ADD_VARIABLE( int, m_hit_marker_style, 0 );
		ADD_VARIABLE( float, m_hit_marker_size, 10.f );
		ADD_VARIABLE( float, m_hit_marker_speed, 1.f );
		ADD_VARIABLE( float, m_hit_marker_thickness, 1.f );
		ADD_VARIABLE( c_color, m_hit_marker_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_hit_marker_outline, false );
		ADD_VARIABLE( c_color, m_hit_marker_outline_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( float, m_hit_marker_outline_thickness, 1.f );
		ADD_VARIABLE( bool, m_hit_sound, false );
		ADD_VARIABLE( int, m_hit_sound_type, 0 );
		ADD_VARIABLE( std::string, m_hit_sound_custom, "" );
		ADD_VARIABLE( float, m_hit_sound_volume, 1.f );
		ADD_VARIABLE( bool, m_movement_fix, true );
		ADD_VARIABLE( bool, m_tick_fix_128, false );

		ADD_VARIABLE( bool, m_velocity_indicator, false );
		ADD_VARIABLE( bool, m_velocity_indicator_show_pre_speed, false );
		ADD_VARIABLE( bool, m_velocity_indicator_fade_alpha, false );
		ADD_VARIABLE( bool, m_velocity_indicator_custom_color, false );
		ADD_VARIABLE( int, m_velocity_indicator_padding, 125 );
		ADD_VARIABLE( int, m_velocity_indicator_style, 0 );
		ADD_VARIABLE( int, m_stamina_indicator_style, 0 );
		ADD_VARIABLE( int, m_key_indicators_style, 0 );
		ADD_VARIABLE( int, m_velocity_indicator_smooth_origin, 0 );
		ADD_VARIABLE( int, m_stamina_indicator_smooth_origin, 0 );
		ADD_VARIABLE( int, m_key_indicators_smooth_origin, 0 );
		ADD_VARIABLE( float, m_velocity_indicator_smooth_angle, 0.f );
		ADD_VARIABLE( float, m_stamina_indicator_smooth_angle, 0.f );
		ADD_VARIABLE( float, m_key_indicators_smooth_angle, 0.f );
		ADD_VARIABLE( bool, m_key_indicators_smooth_random_angle, false );
		ADD_VARIABLE( bool, m_velocity_indicator_smooth_random_angle, false );
		ADD_VARIABLE( bool, m_key_indicators_smooth_drive_by, false );
		ADD_VARIABLE( bool, m_velocity_indicator_smooth_drive_by, false );
		ADD_VARIABLE( bool, m_stamina_indicator_smooth_drive_by, false );
		ADD_VARIABLE( float, m_key_indicators_static_fade, 0.f );
		ADD_VARIABLE( bool, m_velocity_indicator_shadow, true );
		ADD_VARIABLE( float, m_velocity_indicator_shadow_blur, 0.f );
		ADD_VARIABLE( bool, m_stamina_indicator_shadow, true );
		ADD_VARIABLE( float, m_stamina_indicator_shadow_blur, 0.f );
		ADD_VARIABLE( bool, m_key_indicators_shadow, true );
		ADD_VARIABLE( float, m_key_indicators_shadow_blur, 0.f );
		ADD_VARIABLE( float, m_velocity_indicator_scale, 1.f );
		ADD_VARIABLE( int, m_velocity_indicator_pre_layout, 0 );
		ADD_VARIABLE( float, m_velocity_indicator_pre_scale, 1.f );
		ADD_VARIABLE( int, m_velocity_indicator_pre_align, 0 );
		ADD_VARIABLE( c_color, m_indicator_kami_shadow_color, c_color( 252, 193, 255, 255 ) );
		ADD_VARIABLE( c_color, m_indicator_kamibebra_accent, c_color( 252, 194, 255, 255 ) );
		ADD_VARIABLE( float, m_stamina_indicator_scale, 1.f );
		ADD_VARIABLE( float, m_key_indicators_scale, 1.f );
		ADD_VARIABLE( float, m_key_press_scale, 1.f );

		ADD_VARIABLE( c_color, m_velocity_indicator_color1, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_velocity_indicator_color2, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_velocity_indicator_color3, c_color( 255, 199, 89, 255 ) );
		ADD_VARIABLE( c_color, m_velocity_indicator_color4, c_color( 255, 119, 119, 255 ) );
		ADD_VARIABLE( c_color, m_velocity_indicator_color5, c_color( 30, 255, 109, 255 ) );

		ADD_VARIABLE( bool, m_stamina_indicator, false );
		ADD_VARIABLE( bool, m_stamina_indicator_show_pre_speed, false );
		ADD_VARIABLE( c_color, m_stamina_indicator_color1, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_stamina_indicator_color2, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_stamina_indicator_fade_alpha, false );
		ADD_VARIABLE( int, m_stamina_indicator_padding, 125 );

		ADD_VARIABLE( c_color, m_key_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_key_color_success, c_color( 0, 255, 0, 255 ) );
		ADD_VARIABLE( bool, m_key_indicators_enable, false );
		ADD_VARIABLE( bool, m_key_indicators_horizontal, false );
		ADD_VARIABLE( bool, m_key_indicators_shadow_detect, false );
		ADD_VARIABLE( int, m_key_indicators_position, 100 );
		ADD_VARIABLE_VECTOR( bool, e_keybind_indicators::key_max, m_key_indicators, false );
		ADD_VARIABLE( bool, m_key_indicators_custom_labels, false );
		ADD_VARIABLE_VECTOR( std::string, e_keybind_labels::label_max, m_key_indicators_labels, "" );
		ADD_VARIABLE( bool, m_key_indicators_particles, false );
		ADD_VARIABLE( int, m_key_indicators_particle_shape, 0 );
		ADD_VARIABLE( c_color, m_key_indicators_particle_color, c_color( 175, 210, 170, 255 ) );
		ADD_VARIABLE( bool, m_key_indicators_particle_random, false );
		ADD_VARIABLE( int, m_key_indicators_particle_amount, 12 );
		ADD_VARIABLE( float, m_key_indicators_particle_size, 3.f );
		ADD_VARIABLE( float, m_key_indicators_particle_speed, 140.f );
		ADD_VARIABLE( float, m_key_indicators_particle_gravity, 90.f );
		ADD_VARIABLE( float, m_key_indicators_particle_life, 0.8f );
		ADD_VARIABLE( float, m_key_indicators_particle_cooldown, 0.25f );
		ADD_VARIABLE( bool, m_key_indicators_glow, false );
		ADD_VARIABLE( c_color, m_key_indicators_glow_color, c_color( 175, 210, 170, 255 ) );
		ADD_VARIABLE( float, m_key_indicators_glow_blur, 10.f );
		ADD_VARIABLE( int, m_key_indicators_glow_strength, 2 );
		ADD_VARIABLE( float, m_key_indicators_glow_life, 0.6f );

		ADD_VARIABLE( c_color, m_velocity_indicator_shadow_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( c_color, m_stamina_indicator_shadow_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( c_color, m_key_indicators_shadow_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( bool, m_key_indicators_outline, false );
		ADD_VARIABLE( c_color, m_key_indicators_outline_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( int, m_key_indicators_outline_px, 1 );
		ADD_VARIABLE( int, m_key_indicators_shadow_x, 1 );
		ADD_VARIABLE( int, m_key_indicators_shadow_y, 1 );
		ADD_VARIABLE( bool, m_velocity_indicator_outline, false );
		ADD_VARIABLE( c_color, m_velocity_indicator_outline_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( int, m_velocity_indicator_outline_px, 1 );
		ADD_VARIABLE( int, m_velocity_indicator_shadow_x, 1 );
		ADD_VARIABLE( int, m_velocity_indicator_shadow_y, 1 );
		ADD_VARIABLE( bool, m_stamina_indicator_outline, false );
		ADD_VARIABLE( c_color, m_stamina_indicator_outline_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( int, m_stamina_indicator_outline_px, 1 );
		ADD_VARIABLE( int, m_stamina_indicator_shadow_x, 1 );
		ADD_VARIABLE( int, m_stamina_indicator_shadow_y, 1 );
		ADD_VARIABLE( bool, m_key_press_outline, false );
		ADD_VARIABLE( c_color, m_key_press_outline_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( int, m_key_press_outline_px, 1 );
		ADD_VARIABLE( int, m_key_press_shadow_x, 1 );
		ADD_VARIABLE( int, m_key_press_shadow_y, 1 );
		ADD_VARIABLE( c_color, m_key_color_predict, c_color( 0, 255, 0, 255 ) );
		ADD_VARIABLE( int, m_key_indicators_spacing, 0 );
		ADD_VARIABLE( int, m_stamina_indicator_pre_layout, 0 );
		ADD_VARIABLE( float, m_stamina_indicator_pre_scale, 1.f );
		ADD_VARIABLE( int, m_stamina_indicator_pre_align, 0 );

		ADD_VARIABLE( bool, m_velocity_graph, false );
		ADD_VARIABLE( int, m_velocity_graph_width, 300 );
		ADD_VARIABLE( int, m_velocity_graph_height, 60 );
		ADD_VARIABLE( int, m_velocity_graph_position, 80 );
		ADD_VARIABLE( int, m_velocity_graph_offset_x, 0 );
		ADD_VARIABLE( int, m_velocity_graph_length, 200 );
		ADD_VARIABLE( float, m_velocity_graph_max, 0.f );
		ADD_VARIABLE( float, m_velocity_graph_thickness, 1.5f );
		ADD_VARIABLE( int, m_velocity_graph_smooth, 0 );
		ADD_VARIABLE( c_color, m_velocity_graph_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_velocity_graph_gain_colors, false );
		ADD_VARIABLE( c_color, m_velocity_graph_color_gain, c_color( 30, 255, 109, 255 ) );
		ADD_VARIABLE( c_color, m_velocity_graph_color_loss, c_color( 255, 119, 119, 255 ) );
		ADD_VARIABLE( bool, m_velocity_graph_fade_sides, true );
		ADD_VARIABLE( float, m_velocity_graph_fade, 0.2f );
		ADD_VARIABLE( bool, m_velocity_graph_fill, false );
		ADD_VARIABLE( c_color, m_velocity_graph_fill_color, c_color( 255, 255, 255, 40 ) );
		ADD_VARIABLE( bool, m_velocity_graph_fill_height, false );
		ADD_VARIABLE( bool, m_velocity_graph_jump_speeds, true );
		ADD_VARIABLE( c_color, m_velocity_graph_text_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( float, m_velocity_graph_text_scale, 0.75f );
		ADD_VARIABLE( bool, m_velocity_graph_text_shadow, true );

		ADD_VARIABLE( bool, m_units_indicator, false );
		ADD_VARIABLE( bool, m_units_indicator_vertical, false );
		ADD_VARIABLE( c_color, m_units_indicator_color, c_color( 180, 130, 255, 255 ) );
		ADD_VARIABLE( bool, m_units_indicator_shadow, true );
		ADD_VARIABLE( float, m_units_indicator_scale, 1.f );
		ADD_VARIABLE( int, m_units_indicator_padding, 95 );
		ADD_VARIABLE( float, m_units_indicator_stay, 3.f );
		ADD_VARIABLE( int, m_units_indicator_style, 0 );
		ADD_VARIABLE( int, m_units_indicator_smooth_origin, 0 );
		ADD_VARIABLE( float, m_units_indicator_smooth_angle, 0.f );
		ADD_VARIABLE( bool, m_units_indicator_smooth_random_angle, false );
		ADD_VARIABLE( bool, m_units_indicator_smooth_drive_by, false );
		ADD_VARIABLE( float, m_units_indicator_shadow_blur, 0.f );
		ADD_VARIABLE( c_color, m_units_indicator_shadow_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( int, m_units_indicator_shadow_x, 1 );
		ADD_VARIABLE( int, m_units_indicator_shadow_y, 1 );
		ADD_VARIABLE( bool, m_units_indicator_outline, false );
		ADD_VARIABLE( c_color, m_units_indicator_outline_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( int, m_units_indicator_outline_px, 1 );

		ADD_VARIABLE( bool, m_shot_stamina_indicator, false );
		ADD_VARIABLE( int, m_shot_stamina_indicator_style, 0 );
		ADD_VARIABLE( int, m_shot_stamina_indicator_smooth_origin, 0 );
		ADD_VARIABLE( float, m_shot_stamina_indicator_smooth_angle, 0.f );
		ADD_VARIABLE( bool, m_shot_stamina_indicator_smooth_drive_by, false );
		ADD_VARIABLE( c_color, m_shot_stamina_indicator_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_shot_stamina_indicator_bg_color, c_color( 0, 0, 0, 120 ) );
		ADD_VARIABLE( int, m_shot_stamina_indicator_gradient, 0 );
		ADD_VARIABLE( c_color, m_shot_stamina_indicator_color2, c_color( 120, 255, 120, 255 ) );
		ADD_VARIABLE( int, m_shot_stamina_indicator_rounding, 0 );
		ADD_VARIABLE( int, m_shot_stamina_indicator_width, 120 );
		ADD_VARIABLE( int, m_shot_stamina_indicator_height, 4 );
		ADD_VARIABLE( int, m_shot_stamina_indicator_padding, 160 );
		ADD_VARIABLE( bool, m_shot_stamina_indicator_shadow, true );
		ADD_VARIABLE( float, m_shot_stamina_indicator_shadow_blur, 0.f );
		ADD_VARIABLE( c_color, m_shot_stamina_indicator_shadow_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( int, m_shot_stamina_indicator_shadow_x, 1 );
		ADD_VARIABLE( int, m_shot_stamina_indicator_shadow_y, 1 );
		ADD_VARIABLE( bool, m_shot_stamina_indicator_outline, false );
		ADD_VARIABLE( c_color, m_shot_stamina_indicator_outline_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( int, m_shot_stamina_indicator_outline_px, 1 );

		ADD_VARIABLE( bool, m_net_graph, false );
		ADD_VARIABLE_VECTOR( bool, 11, m_net_graph_items, true );
		ADD_VARIABLE( bool, m_net_graph_in_out, false );
		ADD_VARIABLE( bool, m_net_graph_lerp, false );
		ADD_VARIABLE( int, m_net_graph_x, -1 );
		ADD_VARIABLE( int, m_net_graph_y, -1 );
		ADD_VARIABLE( c_color, m_net_graph_color, c_color( 229, 229, 178, 255 ) );
		ADD_VARIABLE( bool, m_net_graph_warn_colors, true );
		ADD_VARIABLE( c_color, m_net_graph_warn1, c_color( 255, 255, 31, 255 ) );
		ADD_VARIABLE( c_color, m_net_graph_warn2, c_color( 255, 125, 31, 255 ) );
		ADD_VARIABLE( c_color, m_net_graph_warn3, c_color( 255, 31, 31, 255 ) );
		ADD_VARIABLE( int, m_net_graph_text_style, 2 );
		ADD_VARIABLE( c_color, m_net_graph_outline_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( bool, m_net_graph_background, false );
		ADD_VARIABLE( c_color, m_net_graph_background_color, c_color( 0, 0, 0, 120 ) );

		ADD_VARIABLE( bool, m_key_press_indicator, false );
		ADD_VARIABLE( int, m_key_press_layout, 0 );
		ADD_VARIABLE( int, m_key_press_released, 0 );
		ADD_VARIABLE( bool, m_key_press_duck_jump, true );
		ADD_VARIABLE( bool, m_key_press_mouse, false );
		ADD_VARIABLE( c_color, m_key_press_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_key_press_color_released, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( float, m_key_press_fade, 0.f );
		ADD_VARIABLE( int, m_key_press_gap_x, 10 );
		ADD_VARIABLE( int, m_key_press_gap_y, 4 );
		ADD_VARIABLE( int, m_key_press_position, 200 );
		ADD_VARIABLE( int, m_key_press_offset_x, 0 );
		ADD_VARIABLE( bool, m_key_press_shadow, true );
		ADD_VARIABLE( float, m_key_press_shadow_blur, 0.f );

		ADD_VARIABLE( bool, m_spectators_list, false );
		ADD_VARIABLE( c_color, m_spectators_list_text_color_one, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_spectators_list_text_color_two, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( int, m_spectators_list_type, 0 );
		ADD_VARIABLE( bool, m_spectators_avatar, false );
		ADD_VARIABLE( bool, m_spectators_always_show, false );
		ADD_VARIABLE( int, m_spectators_list_style, 0 );
		ADD_VARIABLE( float, m_spectators_chillware_max_width, 300.f );
		ADD_VARIABLE( bool, m_spectators_list_show_target, true );
		ADD_VARIABLE( bool, m_spectators_list_always_show, false );
		ADD_VARIABLE( int, m_spectators_list_x, 300 );
		ADD_VARIABLE( int, m_spectators_list_y, 100 );
		ADD_VARIABLE( int, m_spectators_list_width, 230 );
		ADD_VARIABLE( bool, m_spectators_list_interwebz_background, true );
		ADD_VARIABLE( int, m_spectators_list_interwebz_label_x, 0 );
		ADD_VARIABLE( bool, m_spectators_list_delusional_left, false );
		ADD_VARIABLE( bool, m_spectators_inba_rainbow, false );
		ADD_VARIABLE( float, m_spectators_inba_rainbow_speed, 0.6f );
		ADD_VARIABLE( int, m_spectators_lumi_type, 0 );
		ADD_VARIABLE( bool, m_spectators_lumi_hide_gotv, true );
		ADD_VARIABLE( bool, m_spectators_lumi_blur, false );
		ADD_VARIABLE( bool, m_spectators_lumi_glow, false );
		ADD_VARIABLE( bool, m_spectators_kami_hide_gotv, true );
		ADD_VARIABLE( bool, m_spectators_kami_blur, false );
		ADD_VARIABLE( bool, m_spectators_kami_circle, true );
		ADD_VARIABLE( float, m_spectators_kami_opacity, 80.f );
		ADD_VARIABLE( bool, m_spectators_lumi_mascot, false );
		ADD_VARIABLE( std::string, m_spectators_lumi_mascot_path, "" );
		ADD_VARIABLE( float, m_spectators_lumi_mascot_size, 60.f );
		ADD_VARIABLE( float, m_spectators_lumi_mascot_x, 0.f );
		ADD_VARIABLE( float, m_spectators_lumi_mascot_y, 0.f );
		ADD_VARIABLE( bool, m_spectators_kamibebra_animate, false );
		ADD_VARIABLE( bool, m_spectators_kamibebra_dynamic, false );
		ADD_VARIABLE( bool, m_spectators_kamibebra_always_show, false );
		ADD_VARIABLE( bool, m_spectators_kamibebra_bold, false );
		ADD_VARIABLE( bool, m_spectators_kamibebra_window_shadow, false );
		ADD_VARIABLE( c_color, m_spectators_kamibebra_local_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_spectators_kamibebra_other_color, c_color( 60, 60, 60, 255 ) );
		ADD_VARIABLE( bool, m_spectators_kamibebra_local_shadow, false );
		ADD_VARIABLE( c_color, m_spectators_kamibebra_local_shadow_color, c_color( 102, 210, 184, 255 ) );
		ADD_VARIABLE( bool, m_spectators_kamibebra_other_shadow, false );
		ADD_VARIABLE( c_color, m_spectators_kamibebra_other_shadow_color, c_color( 0, 0, 0, 128 ) );
		ADD_VARIABLE( bool, m_spectators_kamibebra_custom_title, false );
		ADD_VARIABLE( std::string, m_spectators_kamibebra_title_text, "Spectators" );
		ADD_VARIABLE( bool, m_spectators_kamibebra_gif, false );
		ADD_VARIABLE( int, m_spectators_kamibebra_gif_type, 0 );
		ADD_VARIABLE( std::string, m_spectators_kamibebra_gif_path, "" );
		ADD_VARIABLE( float, m_spectators_kamibebra_gif_size, 64.f );
		ADD_VARIABLE( float, m_spectators_eyes_size, 28.f );
		ADD_VARIABLE( bool, m_spectators_eyes_emoji, false );
		ADD_VARIABLE( c_color, m_spectators_airplane_title_color, c_color( 254, 254, 254, 254 ) );
		ADD_VARIABLE( c_color, m_spectators_airplane_gradient_color, c_color( 39, 39, 39, 254 ) );
		ADD_VARIABLE( c_color, m_spectators_airplane_local_color, c_color( 0, 254, 0, 254 ) );
		ADD_VARIABLE( c_color, m_spectators_airplane_other_color, c_color( 254, 254, 254, 254 ) );
		ADD_VARIABLE( bool, m_spectators_airplane_outline, false );
		ADD_VARIABLE( int, m_spectators_airplane_title_case, 0 );
		ADD_VARIABLE( bool, m_spectators_bhopcheat_mode, false );
		ADD_VARIABLE( bool, m_scaleform, false );
		/* m_scaleform_* below unused since the 12-06 scaleform-hud-cs2 port ( kept so config indexes stay put ), except bg_opacity, hud_scale */
		ADD_VARIABLE( int, m_scaleform_style, 0 );
		ADD_VARIABLE_VECTOR( bool, 10, m_scaleform_hud_elements, true );
		ADD_VARIABLE_VECTOR( bool, 6, m_scaleform_other_elements, false );
		ADD_VARIABLE_VECTOR( bool, 4, m_scaleform_removals, false );
		ADD_VARIABLE( int, m_scaleform_win_panel_style, 0 );
		ADD_VARIABLE( float, m_scaleform_bg_opacity, 1.f );
		ADD_VARIABLE( float, m_scaleform_hud_scale, 0.85f ); /* csgo hud_scaling: 0.5 .. 0.95, 0.85 = 1x */
		ADD_VARIABLE( bool, m_scaleform_rarity_names, true );
		ADD_VARIABLE( bool, m_scaleform_kf_hide_assist, false );
		ADD_VARIABLE( bool, m_scaleform_kf_clear_round, false );
		ADD_VARIABLE( bool, m_chud_hud, false );
		ADD_VARIABLE( c_color, m_chud_hud_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_chud_hud_bg, c_color( 0, 0, 0, 217 ) );
		ADD_VARIABLE( float, m_chud_hud_scale, 100.f );
		ADD_VARIABLE( float, m_chud_hud_padding, 28.f );
		ADD_VARIABLE( c_color, m_chud_hud_secondary, c_color( 170, 170, 170, 255 ) );
		ADD_VARIABLE( bool, m_chud_hud_watermark_bg, false );
		ADD_VARIABLE( bool, m_chud_hud_blur, false );
		ADD_VARIABLE( bool, m_chud_hud_spectators, false );
		ADD_VARIABLE( bool, m_chud_hud_spectator_avatars, false );
		/* px cap on a row's TEXT, longer names get panorama's text-overflow: ellipsis */
		ADD_VARIABLE( int, m_chud_hud_spectator_max_width, 300 );
		ADD_VARIABLE( bool, m_chud_hud_shadow, false );
		ADD_VARIABLE( c_color, m_chud_hud_shadow_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( float, m_chud_hud_shadow_blur, 6.f );
		ADD_VARIABLE( float, m_chud_hud_shadow_x, 2.f );
		ADD_VARIABLE( float, m_chud_hud_shadow_y, 2.f );
		ADD_VARIABLE( float, m_chud_hud_shadow_spread, 0.f );
		ADD_VARIABLE( int, m_chud_hud_font, 0 );
		ADD_VARIABLE( std::string, m_chud_hud_font_custom, "" );
		ADD_VARIABLE( float, m_chud_hud_font_nudge_x, 0.f );
		ADD_VARIABLE( float, m_chud_hud_font_nudge_y, 0.f );
		ADD_VARIABLE( float, m_chud_hud_font_scale, 100.f );

		ADD_VARIABLE( std::string, m_def_hud_font, "" );
		ADD_VARIABLE( float, m_def_hud_font_scale, 100.f );
		ADD_VARIABLE( float, m_def_hud_font_nudge_x, 0.f );
		ADD_VARIABLE( float, m_def_hud_font_nudge_y, 0.f );
		ADD_VARIABLE( int, m_def_hud_font_quality, 0 );

		ADD_VARIABLE( bool, m_mc_hud, false );
		ADD_VARIABLE( bool, m_mc_hud_crosshair, true );
		ADD_VARIABLE( int, m_mc_hud_gui_scale, 0 );

		ADD_VARIABLE( bool, m_cod4_hud, false );
		ADD_VARIABLE( key_bind_t, m_cod4_hud_hardpoint_key, key_bind_t( 0x4E, 1 ) );
		ADD_VARIABLE( int, m_cod4_hud_xp, 0 );
		ADD_VARIABLE( std::string, m_cod4_hud_dvars, "" );

		ADD_VARIABLE( bool, m_urt_hud, false );
		ADD_VARIABLE( std::string, m_urt_hud_cvars, "" );
		ADD_VARIABLE( key_bind_t, m_urt_hud_map_key, key_bind_t( 0, 1 ) );

		ADD_VARIABLE( bool, m_gta_hud, false );
		ADD_VARIABLE( float, m_gta_hud_radar_units, 11.f ); // csgo units per sa metre for the 180 m radar range (39.37 = true scale)

		ADD_VARIABLE( bool, m_fps_warning, true );

		ADD_VARIABLE( bool, m_auto_revive, false );
		ADD_VARIABLE( int, m_auto_revive_mode, 1 );

		ADD_VARIABLE( bool, m_auto_buy, false );
		ADD_VARIABLE( int, m_auto_buy_primary, 0 );
		ADD_VARIABLE( int, m_auto_buy_secondary, 0 );
		ADD_VARIABLE( int, m_auto_buy_armor, 0 );
		ADD_VARIABLE_VECTOR( bool, 6, m_auto_buy_grenades, false );
		ADD_VARIABLE_VECTOR( bool, 2, m_auto_buy_extras, false );
		ADD_VARIABLE( bool, m_team_damage_popup, false );
		ADD_VARIABLE( bool, m_team_damage_warning, true );

		ADD_VARIABLE( bool, m_bot_names, false );
		ADD_VARIABLE( int, m_bot_names_mode, 3 );
		ADD_VARIABLE( std::string, m_bot_names_same, "botox" );
		ADD_VARIABLE( int, m_bot_names_length, 8 );
		ADD_VARIABLE( bool, m_bot_names_no_prefix, true );
		ADD_VARIABLE( bool, m_bot_names_ping, false );
		ADD_VARIABLE( bool, m_bot_names_profile, false );
		ADD_VARIABLE( bool, m_bot_names_colors, false );

		/* custom names, fpsoverlay names tab 1:1 (misc/custom_names.cpp). streamer mode 0 off, 1 team / enemy label,
		   2 one label (fpsoverlay 2 / 3; its class mode has no cs:go side) -- never masks you. cycle lists: 16 rows +
		   count each. trigger 0 timer (interval s, game time), 1 on your kill. per-player names = player list page */
		ADD_VARIABLE( int, m_streamer_mode, 0 );
		ADD_VARIABLE( std::string, m_streamer_team_label, "teammate" );
		ADD_VARIABLE( std::string, m_streamer_enemy_label, "enemy" );
		ADD_VARIABLE( std::string, m_streamer_everyone_label, "player" );
		ADD_VARIABLE( bool, m_use_custom_username, false );
		ADD_VARIABLE( std::string, m_custom_username, "" );
		ADD_VARIABLE( bool, m_enable_name_cycle, false );
		ADD_VARIABLE( bool, m_enable_team_label_cycle, false );
		ADD_VARIABLE( bool, m_enable_enemy_label_cycle, false );
		ADD_VARIABLE( bool, m_enable_everyone_label_cycle, false );
		ADD_VARIABLE_VECTOR( std::string, 16, m_name_cycle, "" );
		ADD_VARIABLE_VECTOR( std::string, 16, m_team_label_cycle, "" );
		ADD_VARIABLE_VECTOR( std::string, 16, m_enemy_label_cycle, "" );
		ADD_VARIABLE_VECTOR( std::string, 16, m_everyone_label_cycle, "" );
		ADD_VARIABLE( int, m_name_cycle_count, 0 );
		ADD_VARIABLE( int, m_team_label_cycle_count, 0 );
		ADD_VARIABLE( int, m_enemy_label_cycle_count, 0 );
		ADD_VARIABLE( int, m_everyone_label_cycle_count, 0 );
		ADD_VARIABLE( int, m_name_trigger, 0 );
		ADD_VARIABLE( float, m_name_interval, 5.f );

		ADD_VARIABLE( bool, m_performance, false );
		ADD_VARIABLE( bool, m_performance_threaded_bones, true );
		ADD_VARIABLE( bool, m_performance_force_preload, true );
		ADD_VARIABLE( bool, m_performance_skip_unused_records, true );
		ADD_VARIABLE( bool, m_performance_multicore_render, true );
		ADD_VARIABLE( bool, m_performance_high_priority, false );
		ADD_VARIABLE( bool, m_performance_fast_cores, true );
		ADD_VARIABLE( bool, m_performance_no_focus_sleep, true );

		ADD_VARIABLE( bool, m_watermark, true );
		ADD_VARIABLE( bool, m_watermark_tickrate, true );
		ADD_VARIABLE( bool, m_watermark_fps, true );
		ADD_VARIABLE( bool, m_watermark_time, true );
		ADD_VARIABLE( bool, m_watermark_ping, false );
		ADD_VARIABLE( bool, m_watermark_velocity, false );
		ADD_VARIABLE( int, m_watermark_style, 0 );
		ADD_VARIABLE( std::string, m_watermark_clarity_user, "dev" );
		ADD_VARIABLE( std::string, m_watermark_text, "botox" );
		ADD_VARIABLE( bool, m_watermark_user, false );
		ADD_VARIABLE( int, m_watermark_label, 0 );
		ADD_VARIABLE( float, m_watermark_evolve_alpha, 100.f );
		ADD_VARIABLE( c_color, m_watermark_havoc_color, c_color( 115, 155, 255, 255 ) );
		ADD_VARIABLE( c_color, m_spectators_havoc_color, c_color( 115, 155, 255, 255 ) );
		ADD_VARIABLE( c_color, m_watermark_interium_bg, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( c_color, m_spectators_interium_bg, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( c_color, m_watermark_gamesense_game_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_watermark_lobotomy_title_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_watermark_gamesense_sense_color, c_color( 149, 184, 6, 255 ) );
		ADD_VARIABLE( bool, m_watermark_gamesense_bar, true );
		ADD_VARIABLE( float, m_watermark_gamesense_x, 0.f );
		ADD_VARIABLE( float, m_watermark_gamesense_y, 0.f );
		ADD_VARIABLE( bool, m_spectators_gamesense_bar, true );
		ADD_VARIABLE( float, m_spectators_hotwheels_gap, 2.f );
		ADD_VARIABLE( float, m_spectators_datashell_gap, 5.f );
		ADD_VARIABLE( float, m_spectators_primordial_transparency, 0.f ); /* primordial "Transparency" 0..100, bg only */
		ADD_VARIABLE( bool, m_spectators_primordial_disable_header, false ); /* primordial "Disable Header" ( menu closed ) */
		ADD_VARIABLE( int, m_watermark_lumi_design, 0 );
		ADD_VARIABLE( bool, m_watermark_lumi_animated_title, false );
		ADD_VARIABLE( bool, m_watermark_lumi_no_border, false );
		ADD_VARIABLE( c_color, m_watermark_lumi_title_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( float, m_watermark_lumi_offset_x, 0.f );
		ADD_VARIABLE( float, m_watermark_lumi_offset_y, 0.f );
		ADD_VARIABLE( bool, m_watermark_lumi_glow, false );
		ADD_VARIABLE( float, m_watermark_lumi_glow_radius, 5.f );
		ADD_VARIABLE( float, m_watermark_lumi_glow_opacity, 0.45f );
		ADD_VARIABLE( bool, m_watermark_lumi_shadow_color, false );
		ADD_VARIABLE( bool, m_watermark_skebob_typing, false );
		ADD_VARIABLE( bool, m_watermark_dna_glow, true );
		ADD_VARIABLE( int, m_watermark_dna_glow_ticks, 15 );
		ADD_VARIABLE( bool, m_spectators_skebob_background, true );
		ADD_VARIABLE( bool, m_spectators_skebob_title, true );
		ADD_VARIABLE( bool, m_watermark_kami_outline, false );
		ADD_VARIABLE( c_color, m_watermark_kami_outline_color, c_color( 252, 194, 255, 255 ) );
		ADD_VARIABLE( bool, m_watermark_kami_rgb_mode, false );
		ADD_VARIABLE( float, m_watermark_kami_rgb_speed, 0.5f );
		ADD_VARIABLE( bool, m_watermark_kami_bold_font, false );
		ADD_VARIABLE( bool, m_watermark_kami_custom_text, false );
		ADD_VARIABLE( std::string, m_watermark_kami_custom_text_value, "botox" );
		ADD_VARIABLE( bool, m_watermark_kami_mikudere_type, false );
		ADD_VARIABLE( bool, m_watermark_kami_text_color_like_stroke, false );
		ADD_VARIABLE( bool, m_watermark_kami_rounding, false );
		ADD_VARIABLE( float, m_watermark_kami_rounding_value, 0.0f );
		ADD_VARIABLE( int, m_watermark_kami_show_flags, 0 );
		ADD_VARIABLE( bool, m_watermark_kami_typing, false );
		ADD_VARIABLE( int, m_watermark_kami_typing_speed, 5 );
		ADD_VARIABLE( int, m_watermark_kami_deleting_speed, 8 );
		ADD_VARIABLE( float, m_watermark_kami_typing_inactive, 2.0f );
		ADD_VARIABLE( float, m_watermark_kami_deleting_inactive, 0.5f );
		ADD_VARIABLE( bool, m_watermark_gif, false );
		ADD_VARIABLE( int, m_watermark_gif_type, 0 );
		ADD_VARIABLE( std::string, m_watermark_gif_path, "" );
		ADD_VARIABLE( int, m_watermark_gif_side, 0 );
		ADD_VARIABLE( float, m_watermark_gif_scale, 100.f );
		ADD_VARIABLE( float, m_watermark_gif_rotation, 0.f );
		ADD_VARIABLE( float, m_watermark_gif_gap, 4.f );
		ADD_VARIABLE( float, m_watermark_gif_offset_x, 0.f );
		ADD_VARIABLE( float, m_watermark_gif_offset_y, 0.f );
		ADD_VARIABLE( float, m_watermark_gif_alpha, 100.f );
		ADD_VARIABLE( bool, m_watermark_gif_flip, false );

		/* visuals > images: any count, one n_screen_image::to_line per image, '\n' joined ( misc.h screen_images ) */
		ADD_VARIABLE( bool, m_screen_images, false );
		ADD_VARIABLE( std::string, m_screen_images_list, "" );

		ADD_VARIABLE( bool, m_points, false );
		ADD_VARIABLE( bool, m_points_big_font, false );
		ADD_VARIABLE( bool, m_points_readout, false );
		ADD_VARIABLE( float, m_points_appear_speed, 1.f );
		ADD_VARIABLE( float, m_points_speed, 1.f );
		ADD_VARIABLE( float, m_points_x_offset, 0.f );
		ADD_VARIABLE( float, m_points_y_offset, 0.f );
		ADD_VARIABLE( bool, m_points_standalone, false );
		ADD_VARIABLE( int, m_points_position, 0 );

		ADD_VARIABLE( bool, m_media_player, false );
		ADD_VARIABLE( bool, m_media_player_cover_art, true );
		ADD_VARIABLE( int, m_media_player_position, 0 );
		ADD_VARIABLE( bool, m_media_player_background, true );
		ADD_VARIABLE( bool, m_media_player_progress_bar, true );
		ADD_VARIABLE( bool, m_media_player_simple, false );
		ADD_VARIABLE( bool, m_media_player_lumi, false );
		ADD_VARIABLE( bool, m_media_player_visualizer, false );
		ADD_VARIABLE( int, m_media_player_visualizer_bar_width, 3 );
		ADD_VARIABLE( float, m_media_player_visualizer_height, 18.f );
		ADD_VARIABLE( bool, m_media_player_visualizer_smooth, false );
		ADD_VARIABLE( bool, m_media_player_visualizer_custom_color, false );
		ADD_VARIABLE( c_color, m_media_player_visualizer_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_media_player_lyrics, false );
		ADD_VARIABLE( int, m_media_player_lyrics_rows, 3 );
		ADD_VARIABLE( float, m_media_player_lyrics_offset, 0.f );
		ADD_VARIABLE( bool, m_media_player_lyrics_youtube, false );
		ADD_VARIABLE( bool, m_media_player_lyrics_youtube_auto, false );
		ADD_VARIABLE( bool, m_media_player_time, false );
		ADD_VARIABLE( bool, m_media_player_ingame_control, false );
		ADD_VARIABLE( key_bind_t, m_media_player_previous_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_media_player_toggle_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_media_player_next_key, key_bind_t( 0, 1 ) );

		ADD_VARIABLE( bool, m_web, false );
		ADD_VARIABLE( std::string, m_web_url, "https://www.youtube.com/" );
		ADD_VARIABLE( int, m_web_resolution, 720 );
		ADD_VARIABLE( int, m_web_aspect, 0 );
		ADD_VARIABLE( bool, m_web_panel, false );
		ADD_VARIABLE( bool, m_web_panel_always, false );
		ADD_VARIABLE( float, m_web_panel_opacity, 1.f );
		ADD_VARIABLE( float, m_web_scale, 1.f );
		ADD_VARIABLE( float, m_web_round, 4.f );
		ADD_VARIABLE( float, m_web_world_opacity, 1.f );
		ADD_VARIABLE( int, m_web_depth_mode, 0 );
		ADD_VARIABLE( int, m_web_back_mode, 0 );
		ADD_VARIABLE( bool, m_web_auto_play, false );
		ADD_VARIABLE( bool, m_web_play_from_start, false );
		ADD_VARIABLE( bool, m_web_auto_remove, false );
		ADD_VARIABLE( float, m_web_volume, 0.5f );
		ADD_VARIABLE( bool, m_web_volume_distance, false );
		ADD_VARIABLE( float, m_web_volume_near, 128.f );
		ADD_VARIABLE( float, m_web_volume_far, 900.f );
		ADD_VARIABLE( bool, m_web_crosshair_pointer, true );
		ADD_VARIABLE( bool, m_web_click_only, false );
		ADD_VARIABLE( bool, m_web_block_fire, true );
		ADD_VARIABLE( bool, m_web_scroll_input, true );
		ADD_VARIABLE( key_bind_t, m_web_place_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_web_remove_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_web_click_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_web_right_click_key, key_bind_t( 0x02, 1 ) );

		ADD_VARIABLE( bool, m_clantag, false );
		ADD_VARIABLE( std::string, m_clantag_text, "botox" );
		ADD_VARIABLE( int, m_clantag_animation, 0 );
		ADD_VARIABLE( float, m_clantag_speed, 1.f );
		ADD_VARIABLE( float, m_clantag_hold, 2.f );
		ADD_VARIABLE( std::string, m_clantag_frames, "b\nbo\nbot\nboto\nbotox" );

		ADD_VARIABLE( std::string, m_cvar_list, "" );
		/* one "title\tcommand" per line */
		ADD_VARIABLE( std::string, m_convenience_buttons,
		              "connect y6o EU\tconnect 193.23.209.155:27015\nkill all bots\tsv_cheats 1; bot_kill all\nkick all bots\tbot_kick all\n"
		              "give ak47\tsv_cheats 1; give weapon_ak47\ngive awp\tsv_cheats 1; give weapon_awp\ngive deagle\tsv_cheats 1; give weapon_deagle\n"
		              "give usp\tsv_cheats 1; give weapon_usp_silencer" );

		ADD_VARIABLE( bool, m_discord_rpc, false );
		ADD_VARIABLE( std::string, m_discord_rpc_image, "" );

		/* fpsoverlay minesweeper: difficulty 0..2 presets, 3 = custom width x height, mines */
		ADD_VARIABLE( bool, m_minesweeper, false );
		ADD_VARIABLE( bool, m_minesweeper_night, true );
		ADD_VARIABLE( int, m_minesweeper_difficulty, 1 );
		ADD_VARIABLE( int, m_minesweeper_width, 20 );
		ADD_VARIABLE( int, m_minesweeper_height, 20 );
		ADD_VARIABLE( int, m_minesweeper_mines, 60 );

		ADD_VARIABLE( bool, m_sniper_crosshair, false );
		ADD_VARIABLE( int, m_sniper_crosshair_style, 0 );
		ADD_VARIABLE( c_color, m_sniper_crosshair_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( c_color, m_sniper_crosshair_outline_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( c_color, m_sniper_crosshair_dot_color, c_color( 255, 0, 0, 255 ) );
		ADD_VARIABLE( float, m_sniper_crosshair_interwebz_size, 1.7f );
		ADD_VARIABLE( int, m_sniper_crosshair_interwebz_thickness, 2 );
		ADD_VARIABLE( int, m_sniper_crosshair_interwebz_gap, 3 );
		ADD_VARIABLE( bool, m_sniper_crosshair_interwebz_arm_corners, false );
		ADD_VARIABLE( bool, m_sniper_crosshair_interwebz_dot_corners, false );
		ADD_VARIABLE( float, m_sniper_crosshair_size, 5.f );
		ADD_VARIABLE( float, m_sniper_crosshair_thickness, 0.5f );
		ADD_VARIABLE( float, m_sniper_crosshair_gap, 1.f );
		ADD_VARIABLE( bool, m_sniper_crosshair_dot, true );
		ADD_VARIABLE( bool, m_sniper_crosshair_t, false );
		ADD_VARIABLE( bool, m_sniper_crosshair_outline, true );
		ADD_VARIABLE( float, m_sniper_crosshair_outline_thickness, 1.f );

		ADD_VARIABLE( bool, m_custom_crosshair, false );
		ADD_VARIABLE( bool, m_custom_crosshair_antialias, false );
		ADD_VARIABLE( int, m_custom_crosshair_blend, 0 );
		ADD_VARIABLE( c_color, m_custom_crosshair_color, c_color( 0, 255, 0, 255 ) );
		ADD_VARIABLE( c_color, m_custom_crosshair_outline_color, c_color( 0, 0, 0, 255 ) );
		ADD_VARIABLE( float, m_custom_crosshair_thickness, 1.f );
		ADD_VARIABLE( float, m_custom_crosshair_length, 4.f );
		ADD_VARIABLE( float, m_custom_crosshair_gap, 2.f );
		ADD_VARIABLE( bool, m_custom_crosshair_sides_only, false );
		ADD_VARIABLE( bool, m_custom_crosshair_side_left, true );
		ADD_VARIABLE( bool, m_custom_crosshair_side_right, true );
		ADD_VARIABLE( bool, m_custom_crosshair_side_bottom, true );
		ADD_VARIABLE( bool, m_custom_crosshair_side_top, true );
		ADD_VARIABLE( bool, m_custom_crosshair_dot, false );
		ADD_VARIABLE( bool, m_custom_crosshair_dot_circle, false );
		ADD_VARIABLE( bool, m_custom_crosshair_outline, false );
		ADD_VARIABLE( float, m_custom_crosshair_outline_thickness, 0.5f );
		ADD_VARIABLE( bool, m_custom_crosshair_outline_sides_only, false );
		ADD_VARIABLE( bool, m_custom_crosshair_outline_side_left, true );
		ADD_VARIABLE( bool, m_custom_crosshair_outline_side_right, true );
		ADD_VARIABLE( bool, m_custom_crosshair_outline_side_top, true );
		ADD_VARIABLE( bool, m_custom_crosshair_outline_side_bottom, true );
		ADD_VARIABLE( bool, m_custom_crosshair_outline_on_lines, true );
		ADD_VARIABLE( bool, m_custom_crosshair_outline_on_dot, true );
		ADD_VARIABLE( bool, m_custom_crosshair_outline_blur, false );
		ADD_VARIABLE( float, m_custom_crosshair_outline_blur_radius, 3.f );
		ADD_VARIABLE( float, m_custom_crosshair_aspect, 1.f );
		ADD_VARIABLE( float, m_custom_crosshair_gap_aspect, 1.f );
		ADD_VARIABLE( bool, m_custom_crosshair_dynamic, false );
		ADD_VARIABLE( float, m_custom_crosshair_dynamic_min, 0.f );
		ADD_VARIABLE( float, m_custom_crosshair_dynamic_max, 3.f );
		ADD_VARIABLE( float, m_custom_crosshair_dynamic_ref, 400.f );
		ADD_VARIABLE( bool, m_custom_crosshair_gradient, false );
		ADD_VARIABLE( c_color, m_custom_crosshair_gradient_center, c_color( 0, 255, 0, 255 ) );
		ADD_VARIABLE( c_color, m_custom_crosshair_gradient_outer, c_color( 0, 255, 0, 0 ) );
		ADD_VARIABLE( float, m_custom_crosshair_gradient_start, 0.f );
		ADD_VARIABLE( float, m_custom_crosshair_gradient_end, 1.f );
		ADD_VARIABLE( bool, m_custom_crosshair_taper, false );
		ADD_VARIABLE( float, m_custom_crosshair_taper_near, 1.f );
		ADD_VARIABLE( float, m_custom_crosshair_taper_far, 0.f );
		ADD_VARIABLE( bool, m_custom_crosshair_dot_custom_color, false );
		ADD_VARIABLE( c_color, m_custom_crosshair_dot_color, c_color( 0, 255, 0, 255 ) );
		ADD_VARIABLE( float, m_custom_crosshair_rotation, 0.f );

		ADD_VARIABLE( bool, m_csgo_crosshair, false );
		ADD_VARIABLE( int, m_csgo_crosshair_style, 0 );
		ADD_VARIABLE( c_color, m_csgo_crosshair_color, c_color( 130, 177, 22, 255 ) );
		ADD_VARIABLE( float, m_csgo_crosshair_gap, 0.f );
		ADD_VARIABLE( float, m_csgo_crosshair_gap_aspect, 1.f );
		ADD_VARIABLE( float, m_csgo_crosshair_aspect, 1.f );
		ADD_VARIABLE( float, m_csgo_crosshair_scale, 1.f );
		ADD_VARIABLE( bool, m_csgo_crosshair_crisp, true );
		ADD_VARIABLE( bool, m_csgo_crosshair_linear, true );
		ADD_VARIABLE( bool, m_csgo_crosshair_additive, true );
		ADD_VARIABLE( float, m_csgo_crosshair_black, 1.f );
		ADD_VARIABLE( float, m_csgo_crosshair_vel_sens, 1.f );
		ADD_VARIABLE( float, m_csgo_crosshair_smooth, 0.f );
		ADD_VARIABLE( bool, m_csgo_crosshair_arcs, true );
		ADD_VARIABLE( bool, m_csgo_crosshair_pips, true );
		ADD_VARIABLE( bool, m_csgo_crosshair_enemy_red, true );

		ADD_VARIABLE( bool, m_force_crosshair, false );

		ADD_VARIABLE( bool, m_panorama_crosshair_color, false );
		ADD_VARIABLE( c_color, m_panorama_crosshair_color_value, c_color( 0, 255, 0, 255 ) );

		ADD_VARIABLE( bool, m_panorama_hud_color, false );
		ADD_VARIABLE( c_color, m_panorama_hud_color_value, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_panorama_hud_color_additive, false );
		ADD_VARIABLE( bool, m_panorama_hud_color_rainbow, false );
		ADD_VARIABLE( float, m_panorama_hud_color_rainbow_speed, 0.6f );

		ADD_VARIABLE( bool, m_square_radar, false );

		ADD_VARIABLE( bool, m_chat_translator, false );
		ADD_VARIABLE( int, m_chat_translator_language, 0 );
		ADD_VARIABLE( bool, m_chat_translator_own, false );
		ADD_VARIABLE( int, m_chat_translator_own_language, 1 );
		ADD_VARIABLE( std::string, m_chat_translator_own_prefix, "!t" );
		ADD_VARIABLE( bool, m_typing_bubbles, false );
		ADD_VARIABLE( c_color, m_typing_bubbles_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( float, m_typing_bubbles_size, 1.f );

		ADD_VARIABLE( bool, m_practice_window, false );
		ADD_VARIABLE( key_bind_t, m_practice_cp_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_practice_tp_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_practice_window_show, true );
		ADD_VARIABLE( bool, m_practice_sourcemod, false );

		ADD_VARIABLE( bool, m_fake_pov, false );
		ADD_VARIABLE( key_bind_t, m_fake_pov_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( int, m_fake_pov_mode, 0 );
		ADD_VARIABLE( float, m_fake_pov_spin_speed, 120.f );
		ADD_VARIABLE( float, m_fake_pov_smooth, 6.f );
		ADD_VARIABLE( bool, m_fake_pov_snap_view, false );
		ADD_VARIABLE( bool, m_fake_pov_arrow, false );
		ADD_VARIABLE( float, m_fake_pov_arrow_size, 16.f );
		ADD_VARIABLE( float, m_fake_pov_arrow_dist, 90.f );
		ADD_VARIABLE( c_color, m_fake_pov_arrow_color, c_color( 255, 255, 255, 255 ) );

		ADD_VARIABLE( bool, m_hide_sourcemod, false );

		ADD_VARIABLE( bool, m_jump_stats, false );
		ADD_VARIABLE( bool, m_jump_stats_show_fails, false );

		ADD_VARIABLE( bool, m_movement_rec, false );
		ADD_VARIABLE( bool, m_movement_rec_show_line, true );
		ADD_VARIABLE( bool, m_movement_rec_preview_line, false );
		ADD_VARIABLE( bool, m_movement_rec_render, true );
		ADD_VARIABLE( int, m_movement_rec_position, 0 );
		ADD_VARIABLE( bool, m_movement_rec_lockva, true );
		ADD_VARIABLE( bool, m_movement_rec_lockgoingtostart, true );
		ADD_VARIABLE( bool, m_movement_rec_clipper, false );
		ADD_VARIABLE( bool, m_movement_rec_clipper_box, true );
		ADD_VARIABLE( float, m_movement_rec_clip_max, 60.f );
		ADD_VARIABLE( float, m_movement_rec_clip_stop_delay, 0.25f );
		ADD_VARIABLE( bool, m_movement_rec_stop_on_move, false );
		ADD_VARIABLE( bool, m_movement_rec_force_weapon, true );
		ADD_VARIABLE( int, m_movement_rec_yaw, 0 );
		ADD_VARIABLE( float, m_movement_rec_spin_speed, 360.f );
		ADD_VARIABLE( float, m_movement_rec_smooth_start, 0.f );
		ADD_VARIABLE( float, m_movement_rec_smooth_end, 0.f );
		ADD_VARIABLE( key_bind_t, m_movement_rec_keystartrecord, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_movement_rec_keystoprecord, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_movement_rec_keysaveroute, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_movement_rec_keystartplay, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_movement_rec_keystopplay, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_movement_rec_keyclip, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( key_bind_t, m_movement_rec_keyclearrecord, key_bind_t( 0, 1 ) );

		ADD_VARIABLE_VECTOR( bool, e_log_types::log_type_max, m_log_types, false );

		ADD_VARIABLE_VECTOR( bool, e_font_flags::font_flag_max, m_indicator_font_flags, false );
		ADD_VARIABLE( font_setting_t, m_indicator_font_settings, font_setting_t( "Verdanab", 29 ) );

		ADD_VARIABLE_VECTOR( bool, e_font_flags::font_flag_max, m_esp_font_flags, false );
		ADD_VARIABLE( font_setting_t, m_esp_font_settings, font_setting_t( "Verdanab", 11 ) );

		ADD_VARIABLE_VECTOR( bool, e_font_flags::font_flag_max, m_net_graph_font_flags, false );
		ADD_VARIABLE( font_setting_t, m_net_graph_font_settings, font_setting_t( "lucon", 14 ) );

		ADD_VARIABLE( bool, m_debug_log, false );
		ADD_VARIABLE( bool, m_safe_mode, false );
		ADD_VARIABLE( bool, m_botox_network, false );
		ADD_VARIABLE( bool, m_botox_network_skins, true );
		ADD_VARIABLE( bool, m_botox_network_web, false );
		// appended, not beside the head surf block: inserting shifts every later index (stale obj trap)
		ADD_VARIABLE( bool, m_mv_head_surf_advanced, false );
		ADD_VARIABLE( float, m_mv_head_surf_advanced_ms, 9.f );
		// recorder ( botox csgo ), appended for the same reason
		ADD_VARIABLE( bool, m_movement_rec_take_over_rec, false ); /* stopped playback goes on recording */
		ADD_VARIABLE( key_bind_t, m_movement_rec_keyfakeview, key_bind_t( 0, 0 ) ); /* style 0 = always on */
		ADD_VARIABLE( float, m_movement_rec_fake_blend, 0.25f );
		ADD_VARIABLE( bool, m_mv_head_surf_duck_pose, false ); /* appended: hs engine "use duck pose", opt-in */
		/* appended: bounce bind (leg / head bounce, split off the texture bug) */
		ADD_VARIABLE( bool, m_mv_bounce, false );
		ADD_VARIABLE( key_bind_t, m_mv_bounce_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_mv_bounce_leg, true );
		ADD_VARIABLE( bool, m_mv_bounce_head, true );
		ADD_VARIABLE( bool, m_mv_bounce_duck_pose, true );
		ADD_VARIABLE( float, m_mv_bounce_assist_fov, 30.f );
		ADD_VARIABLE( int, m_mv_bounce_assist_ticks, 32 );
		/* appended 12-07: mori / velocity visual port, one file per unit */
#include "vars_vp_world.inc"
#include "vars_vp_surface.inc"
#include "vars_vp_mapgeo.inc"
#include "vars_vp_weather.inc"
#include "vars_vp_grenade.inc"
#include "vars_vp_impacts.inc"
#include "vars_vp_removals.inc"
#include "vars_vp_hud.inc"
#include "vars_vp_items.inc"
#include "vars_vp_grenadefx.inc"
#include "vars_vp_lights.inc"
#include "vars_vp_sky.inc"
#include "vars_vp_rain.inc"
		ADD_VARIABLE( bool, m_mv_bhop_landing_duck, false );
		ADD_VARIABLE( float, m_mv_texture_bug_assist_fov, 30.f ); /* appended 12-09: tb own assist, split off ps */
		ADD_VARIABLE( int, m_mv_texture_bug_assist_ticks, 32 );
		/* appended 12-14: auto bounce ( botox csgo ) */
		ADD_VARIABLE( bool, m_mv_auto_bounce, false );
		ADD_VARIABLE( key_bind_t, m_mv_auto_bounce_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( float, m_mv_auto_bounce_min_gain, 0.f );
		ADD_VARIABLE( float, m_mv_auto_bounce_reach, 128.f );
		ADD_VARIABLE( int, m_mv_auto_bounce_mode, 0 );
		ADD_VARIABLE( bool, m_mv_auto_bounce_jump, true );
		ADD_VARIABLE( bool, m_mv_auto_bounce_crouch, false );
		ADD_VARIABLE( bool, m_mv_auto_bounce_align, false );
		ADD_VARIABLE( bool, m_mv_auto_bounce_visualize, false );
		ADD_VARIABLE( c_color, m_mv_auto_bounce_visualize_color, c_color( 120, 200, 255, 255 ) );
		/* appended 12-14: corner stuck ( hang on a wall's outer corner ) */
		ADD_VARIABLE( bool, m_mv_corner_stuck, false );
		ADD_VARIABLE( key_bind_t, m_mv_corner_stuck_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( float, m_mv_corner_stuck_search_ms, 6.f );
		ADD_VARIABLE( bool, m_mv_corner_stuck_visualize, false );
		ADD_VARIABLE( bool, m_mv_corner_stuck_steer, false );
		ADD_VARIABLE( float, m_mv_corner_stuck_steer_range, 32.f );
		/* appended 12-16: pixel finder ( botox csgo drag scan ) */
		ADD_VARIABLE( bool, m_pixel_finder, false );
		ADD_VARIABLE( key_bind_t, m_pixel_finder_key, key_bind_t( 0, 1 ) );
		ADD_VARIABLE( bool, m_pixel_finder_texturebugs, true );
		ADD_VARIABLE( c_color, m_pixel_finder_texturebugs_color, c_color( 0, 200, 255, 255 ) );
		ADD_VARIABLE( bool, m_pixel_finder_bounces, true );
		ADD_VARIABLE( c_color, m_pixel_finder_bounces_color, c_color( 255, 0, 0, 255 ) );
		ADD_VARIABLE( bool, m_pixel_finder_headsurfs, true );
		ADD_VARIABLE( c_color, m_pixel_finder_headsurfs_color, c_color( 0, 255, 0, 255 ) );
		ADD_VARIABLE( bool, m_pixel_finder_length, true );
		ADD_VARIABLE( bool, m_mv_head_surf_turn, false ); /* appended 12-16: hs "change direction" */
		/* appended 12-20: celerity / velocity / murky / nonagon. flags = e_wm_part, x / y -1 = donor slot */
		ADD_VARIABLE( int, m_watermark_celerity_flags, 84 );
		ADD_VARIABLE( int, m_watermark_velocity_flags, 127 );
		ADD_VARIABLE( int, m_watermark_murky_flags, 0 );
		ADD_VARIABLE( int, m_watermark_nonagon_flags, 68 );
		ADD_VARIABLE( int, m_watermark_celerity_x, -1 );
		ADD_VARIABLE( int, m_watermark_celerity_y, -1 );
		ADD_VARIABLE( int, m_watermark_nonagon_x, -1 );
		ADD_VARIABLE( int, m_watermark_nonagon_y, -1 );
		ADD_VARIABLE( bool, m_spectators_list_free_pos, false );
		ADD_VARIABLE( bool, m_spectators_velocity_avatars, true );
		/* appended 12-18 (fork): pixel surf lines (edges the leg surf holds at the feet, same idea as head surf lines) */
		ADD_VARIABLE( bool, m_mv_pixel_surf_lines, true );
		ADD_VARIABLE( bool, m_mv_pixel_surf_simple, false );
		ADD_VARIABLE( int, m_mv_pixel_surf_distance, 500 );
		ADD_VARIABLE( bool, m_mv_pixel_surf_map, true );
#ifdef _DEBUG
		ADD_VARIABLE( bool, m_debugger_visual, false );
		ADD_VARIABLE( bool, m_disable_interp, false );
#endif
	};
};

inline n_variables::impl_t g_variables{ };
