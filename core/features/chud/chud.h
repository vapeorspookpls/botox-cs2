#pragma once
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>

#include <cstdint>
#include <string>

#include "../features.h"
#include "../../menu/menu_deps.h"
#include "../../schema/schema.h"
#include "../../../valve/functions/entity_system.h"

/* f_chud: chud panorama hud, minecraft hud, default / chud hud font. panorama js goes through f_view's RunScript queue
   ( n_view::run_hud_script, CSGOHud context, run later in the same OnPaint: f_view fans out after f_chud ) */
namespace n_chud_impl
{
	template< class T >
	T* field( void* base, const char* cls, const char* name )
	{
		if ( !base )
			return nullptr;
		const std::uint32_t offset = SchemaManager::GetOffset( cls, name );
		return offset ? reinterpret_cast< T* >( reinterpret_cast< std::uintptr_t >( base ) + offset ) : nullptr;
	}

	bool ejecting( );
	bool in_game( );
	float real_time( );
	void run( const std::string& js );
	void replace_all( std::string& text, const std::string& find, const std::string& sub );
	std::string escape_js( const std::string& in );

	/* weapon helpers ( game thread ) */
	void* weapon_vdata( C_BaseEntity* weapon );
	std::string weapon_short_name( C_BaseEntity* weapon, void* vdata ); /* "weapon_ak47" -> "ak47" */
	int weapon_gear_slot( void* vdata );          /* gear_slot_t: 0 rifle, 1 pistol, 2 knife, 3 grenades, 4 c4 */
	int weapon_max_clip( void* vdata );
	int weapon_clip( C_BaseEntity* weapon );
	int weapon_reserve( C_BaseEntity* weapon );
	int weapon_def_index( C_BaseEntity* weapon );
	/* m_hMyWeapons handles, CNetworkUtlVectorBase: int count +0, data +8 ( same layout misc.cpp reads ) */
	int weapon_handles( C_CSPlayerPawn* pawn, std::uint32_t* out, int max );
	std::uint32_t active_weapon_handle( C_CSPlayerPawn* pawn );
	std::string player_name( int index ); /* controller entity index */

	/* stock hud hidden by chud or mc hud: chud_hud.cpp owns the nuke js */
	void stock_hide_frame( bool want_hidden );

	/* chud_hud.cpp */
	void chud_frame( bool off );
	void chud_level_init( );
	void chud_on_death( const std::string& attacker, const std::string& victim, const std::string& weapon, bool headshot, bool local_involved,
	                    bool local_killer, bool in_air );
	void chud_round_start( );

	/* hud_font.cpp */
	void hud_font_setup( );
	void hud_font_frame( bool off );
	std::string hud_font_add_file( const std::string& path );
	void hud_font_shutdown( );

	/* mc_hud.cpp */
	void mc_paint( bool off );
	void mc_render( ImDrawList* list );
	void mc_on_death( int attacker_index, int victim_index, const char* weapon );
	void mc_release( );
	bool mc_enabled( );
}
