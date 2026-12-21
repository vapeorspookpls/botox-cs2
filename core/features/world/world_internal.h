#pragma once
#include "../features.h"
#include "../../menu/menu_deps.h"
#include "../../../valve/functions/trace_manager.h"
#include "../../../valve/structs/c_csgo_input.h"
#include "../../../valve/structs/c_view_setup.h"
#include "../../../valve/math/math.h"

#include <atomic>

namespace n_world
{
	float now( );
	bool bind_active( const key_bind_t& bind );
	C_CSPlayerPawn* local_pawn( );
	bool scoped( C_CSPlayerPawn* pawn );
	bool trace_line( const Vector3D& from, const Vector3D& to, C_CSPlayerPawn* skip, CGameTrace& out, std::uint64_t mask = MASK_SHOT );
	void angle_vectors( const Vector3D& angles, Vector3D* forward, Vector3D* right, Vector3D* up );

	void camera_setup( );
	void camera_snapshot( );
	void camera_override_view( CViewSetup* setup );
	void camera_restore( );

	void scene_setup( );
	void scene_snapshot( );
	void scene_level_shutdown( );

	void fog_update( bool restore );
	void fog_level_shutdown( );

	C_BaseEntity* find_map_sun( int& index );
	void sun_update( bool restore );
	void sun_level_shutdown( );

	void dof_update( bool restore_only );

	void precip_paint( );
	void precip_reset( );
	void precip_round_start( );

	void bullets_frame( );
	void bullets_paint( );
	void bullets_event( void* event, const char* name );
	void bullets_reset( );

	inline std::atomic< bool > g_restored{ false };
}

/* visual port 12-07 ( vp_world_post.cpp ): engine bloom / gamma / exposure / night mode, volumetric fog, ambient, sky removals */
namespace n_vp_world
{
	void setup( );
	void snapshot( );
	bool sky_2d_removed( );
	void restore( );
	void level_shutdown( );
}
