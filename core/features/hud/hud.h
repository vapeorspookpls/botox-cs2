#pragma once
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "../features.h"
#include "../../../valve/functions/trace_manager.h"
#include "../../../valve/functions/entity_system.h"
#include "../../menu/menu_deps.h"
#include "../../menu/menu.h"
#include "../../menu/particle_shapes.h"

namespace n_hud
{
	/* csgo e_obs_mode numbering, the ported styles switch on it */
	enum e_obs_mode : int { obs_none = 0, obs_deathcam, obs_freezecam, obs_fixed, obs_in_eye, obs_chase, obs_roaming };

	struct spectator_t {
		std::string m_name{ }, m_target_name{ };
		int m_index = 0, m_team = 0, m_obs_mode = 0;
		int m_target_index = 0, m_target_team = 0;
		bool m_fake_player = false, m_target_fake_player = false, m_hltv = false;
		bool m_watching_local = false, m_target_alive = true;
		std::uint64_t m_steam_id = 0, m_target_steam_id = 0;
	};

	struct game_t {
		bool m_in_game = false, m_local = false, m_alive = false, m_scoped = false, m_sniper = false;
		int m_local_index = 0, m_local_team = 0, m_ping = 0, m_shots_fired = 0;
		std::uint64_t m_local_steam_id = 0;
		std::string m_local_name{ }, m_map{ };
		float m_velocity[ 3 ]{ };
		float m_speed = 0.f;
		int m_flags   = 0;
		/* m_iIDEntIndex: 0 = none; enemy = alive enemy player pawn */
		int m_id_target = 0;
		bool m_id_enemy = false;
		std::vector< spectator_t > m_spectators{ };
	};

	/* screen space, built on the game thread from world positions */
	struct prim_t {
		enum kind_t : int { circle, glow, shape, rect, smoke };
		int m_kind   = circle;
		ImVec2 m_pos{ }, m_max{ };
		float m_radius = 0.f, m_spin = 0.f;
		ImU32 m_color  = 0;
		int m_shape    = 0;
	};

	struct text_t {
		ImVec2 m_pos{ };
		ImU32 m_color = 0, m_shadow = 0;
		std::string m_text{ };
	};

	struct frame_t {
		game_t m_game{ };
		std::vector< prim_t > m_prims{ };
		std::vector< text_t > m_texts{ };
	};

	/* game thread publishes once per OnPaint, render thread copies */
	void publish( frame_t&& frame );
	frame_t snapshot( );

	/* IGameEvent ( verified p1 slots, lua_api.cpp ) */
	int event_int( void* event, const char* key, int fallback = 0 );
	std::uint32_t event_pawn( void* event, const char* key );

	/* schema field by name, nullptr when the class / field is unknown */
	template< class T >
	T* field( void* base, const char* class_name, const char* field_name )
	{
		if ( !base )
			return nullptr;
		const std::uint32_t offset = SchemaManager::GetOffset( class_name, field_name );
		return offset ? reinterpret_cast< T* >( reinterpret_cast< std::uintptr_t >( base ) + offset ) : nullptr;
	}

	C_BaseEntity* from_handle( std::uint32_t handle );
	bool bone_position( C_BaseEntity* pawn, int bone, Vector3D& out );
	bool world_to_screen( const Vector3D& world, ImVec2& out );
	void view_vectors( Vector3D& right, Vector3D& up, Vector3D& origin );

	struct trace_hit_t {
		float m_fraction = 1.f;
		Vector3D m_end{ }, m_normal{ };
	};
	/* game thread, skips the local pawn */
	bool trace_line( const Vector3D& start, const Vector3D& end, std::uint64_t mask, trace_hit_t& out );
	double now_seconds( );

	/* hitmarker.cpp */
	int hitgroup_bone( int hitgroup );
	void hit_on_hurt( C_BaseEntity* victim, int damage, int hitgroup );
	void hit_paint( frame_t& frame );
	void hit_render( );
	void hit_level_change( );

	/* kill_effects.cpp */
	void kill_on_death( C_BaseEntity* victim );
	void kill_paint( frame_t& frame );
	void kill_level_change( );
	/* render thread: model colors pixel readback */
	void kill_probe_render( );
	void kill_probe_release( );

	/* crosshair.cpp */
	void crosshair_setup( );
	void crosshair_shutdown( );
	void crosshair_sync_stock( );
	void crosshair_release( );
	/* custom or csgo crosshair on: f_hud holds the stock "crosshair" convar */
	bool crosshair_owns_stock( );
	void crosshair_render( const game_t& game );

	/* boot_screen.cpp */
	void boot_begin( );
	void boot_draw( );
	bool boot_active( );
	float boot_reveal( );
	void boot_eject( );

	/* spectator_list.cpp */
	void overlays_render( const game_t& game );
	void overlays_shutdown( );
	/* url images still downloading on detached threads: unload waits for 0 */
	int overlays_downloads( );

	void draw_prims( ImDrawList* list, const frame_t& frame );
}

/* unload thread, botox names: begin = splash covers the screen ( restores go under it ), end = splash fades out */
void boot_screen_eject_begin( );
void boot_screen_eject_end( );
