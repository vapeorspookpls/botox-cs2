#pragma once
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <string>

#include "../features.h"
#include "../../menu/menu_deps.h"
#include "../../schema/schema.h"

class CConVar;
struct ID3D11ShaderResourceView;

namespace n_view
{
	/* schema field by name, cached per ( class, field ) literal pair; nullptr when unknown */
	template< class T >
	T* field( void* base, const char* cls, const char* name )
	{
		if ( !base )
			return nullptr;
		const std::uint32_t offset = SchemaManager::GetOffset( cls, name );
		return offset ? reinterpret_cast< T* >( reinterpret_cast< std::uintptr_t >( base ) + offset ) : nullptr;
	}

	/* game thread: every var reads off while ejecting so each feature runs its own restore branch */
	bool ejecting( );

	/* convar owned while a feature is on: value saved on first take, put back on release ( console command, cheat flagged bool = value written direct ) */
	struct owned_convar_t {
		const char* m_name = nullptr;
		std::string m_saved{ };
		bool m_owned = false;
		std::string m_last{ };
		std::uint64_t m_retry = 0;

		void want( bool on, const std::string& value );
	};
	std::string convar_string( const char* name );
	/* game thread: inaccuracy + spread of the held gun, radians; false = unknown */
	bool weapon_cone( void* weapon, float& total );

	/* aspect changer, every stretch site reads these ( csgo resolution_spoof.h names ) */
	bool spoof_enabled( );
	bool stretch_res( );
	bool aspect_on( );
	float aspect_wanted( );
	bool aspect_hud( );
	bool aspect_crosshair( );
	bool aspect_cheat_overlay( );
	float aspect_scale( );
	/* screen centred overlays ( crosshairs, scope, spread ) widen by this, 1 = nothing */
	float overlay_aspect_scale( );

	/* screen size, render thread writes */
	inline std::atomic< int > g_screen_width{ 0 }, g_screen_height{ 0 };

	/* flip_world image pass ran last frame: input + overlays mirror with it */
	inline std::atomic< bool > g_mirroring{ false };

	/* panorama.cpp, game thread */
	void panorama_frame( );
	void panorama_on_death( bool attacker_in_air );
	void panorama_level_change( );
	void panorama_round_reset( );
	bool panorama_restored( );
	void run_hud_script( const char* script );
	/* game thread only: runs on the hud panel right now, in a game or not ( the hud panel outlives a map ). false = no panel */
	bool run_hud_script_now( const char* script );
	bool hud_script_ready( );
	/* CSGOHud root panel, nullptr while unresolved; changes when the hud context is rebuilt */
	void* hud_root( );

	/* screen_pass.cpp, render thread */
	void screen_passes( );
	void screen_release( );

	/* overlays.cpp */
	void overlays_paint( );
	void overlays_render( );

	/* healthshot effect, trigger 0 kill, 1 / 2 movement detections ( csgo on_healthshot ) */
	void healthshot( int trigger );
}
