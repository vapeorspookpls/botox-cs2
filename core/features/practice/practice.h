#pragma once
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include "../../menu/menu_deps.h"
#include "../features.h"
#include "../../menu/menu.h"
#include "../../../valve/functions/trace_manager.h"
#include "../../../valve/functions/entity_system.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "../../../valve/structs/c_csgo_input.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

/* botox csgo e_points_trick order: points_on_trick( trick ) from the movement detectors ( shared, see report ) */
enum class e_points_trick : int {
	edge_bug, fireman, jump_bug, head_ceiling,
	pixel_surf, texture_bug, surf_glue, wall_climb, edge_surf,
	pixel_surf_ride, texture_bug_ride, surf_glue_ride, wall_climb_ride, edge_surf_ride
};
inline int g_trick_fired[ static_cast< int >( e_points_trick::pixel_surf_ride ) ]{ };

namespace n_practice
{
	/* public: movement module calls these ( any game thread hook ) */
	void points_on_trick( e_points_trick trick );
	/* a performed eb / tb / surf glue / wall climb / ps this tick: the jump in progress is no jumpstat */
	void jump_stats_void( );

	/* ---- shared helpers ( practice.cpp ) ---- */
	float now( );
	bool keys_blocked( );
	/* feature binds live on under the menu: only typing / binding a key in it stops them */
	bool binds_blocked( );
	bool key_down( int vk );
	/* botox check_input semantics: 0 always, 1 hold, 2 toggle on release.
	   inside rec_feat_scope_t a playing route answers ( live replay ), else the keyboard; an active bind is noted for the recording */
	bool bind_active( const key_bind_t& bind );
	/* a bare key held as a hold bind ( same replay / note path ) */
	bool hold_active( int vk );

	struct edge_t {
		bool m_was = false;
		/* fresh press of the bind key, blocked = no edge */
		bool pressed( const key_bind_t& bind );
	};

	C_CSPlayerPawn* local_pawn( );
	bool in_game( );
	std::string map_name( );
	bool w2s( const Vector3D& world, ImVec2& out );
	void angle_vectors( const Vector3D& angles, Vector3D* forward );
	float convar_float( const char* name, float fallback );
	bool trace( const Vector3D& from, const Vector3D& to, std::uint64_t mask, CGameTrace& out );

	/* game thread queues ( on_paint ), render thread draws the last published list */
	void queue( std::function< void( ImDrawList* ) > fn );

	/* botox world_panel.h: panel chrome tag anchored at a screen point */
	enum e_tone { tone_white, tone_accent, tone_grey };
	struct row_t {
		std::string label, value;
		int tone = tone_white;
	};
	void panel( const ImVec2& anchor, std::string title, std::vector< row_t > rows = { }, float alpha = 1.f, bool above = true, float gap = 8.f );
	void dot( const ImVec2& c, float r, unsigned int ring, float alpha = 1.f );
	/* render thread, inside an imgui window: title band + border ( practice / recorder chrome ) */
	void panel_chrome( const char* title, float alpha = 1.f );
	unsigned int accent_u32( float alpha = 1.f );

	/* ---- recorder.cpp ---- */
	/* movement feature section of create_move: bind_active inside = a feature bind ( noted / answered by the route ) */
	struct rec_feat_scope_t {
		rec_feat_scope_t( );
		~rec_feat_scope_t( );
		rec_feat_scope_t( const rec_feat_scope_t& )            = delete;
		rec_feat_scope_t& operator=( const rec_feat_scope_t& ) = delete;
	};
	bool rec_in_feat_scope( );
	/* -1 = ask the keyboard, 0 off, 1 on */
	int rec_bind_play( int key, int style );
	void rec_bind_note( int key, int style );
	/* create_move before every feature ( and lua ) */
	void rec_begin_cmd( CUserCmd* cmd );
	void rec_create_move( CUserCmd* cmd );
	void rec_frame_stage( );
	void rec_paint( );
	void rec_render( );
	void rec_event( const char* name );
	void rec_level( const char* map );
	void rec_reset( );

	/* ---- dist_calc.cpp ---- */
	void dist_create_move( CUserCmd* cmd );
	void dist_paint( );
	void dist_render( ImDrawList* list );
	void dist_level( );
	/* render thread: dashes accent / grey running along a -> b, offset = the line's own clock */
	void dashed_line( ImDrawList* list, const ImVec2& a, const ImVec2& b, float& offset );

	/* ---- pixel_finder.cpp ---- */
	void finder_create_move( CUserCmd* cmd );
	void finder_paint( );
	void finder_level( );

	/* ---- points_hud.cpp ---- */
	void points_render( );

	/* ---- practice.cpp ---- */
	void notify_render( ImDrawList* list );
}
