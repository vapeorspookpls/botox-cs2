#include "world_internal.h"
#include "sun_shadow.h"
#include "vp_sky.h"

#include <algorithm>
#include <cmath>
#include <cstring>

/* botox sun_angle ( cl_csm_rot_* ): CS2 turns the map's C_LightEnvironmentEntity instead. angles go in the way a network
   update would: CGameSceneNode m_angRotation, then node vtable[25] ( client 0x1809fa370, ( node, relatch ) ) copies it to the
   wrapped local angles, rebuilds m_nodeToWorld and fires the transform-changed vfunc [15] the light follows */
namespace
{
	struct sun_state_t {
		C_BaseEntity* m_entity = nullptr;
		int m_index            = -1;
		float m_next_search    = 0.f;
		bool m_captured        = false;
		Vector3D m_stored{ };
		n_sun_shadow::state_t m_stored_shadow{ };
		bool m_shadow = false;
		float m_drift = 0.f, m_last = 0.f;
	};
	sun_state_t g_sun{ };
	bool g_searched = false;

	struct shadow_cvar_t {
		CConVar* m_convar = nullptr;
		bool m_captured   = false, m_float = false;
		float m_stored    = 0.f;
	};
	shadow_cvar_t g_shadow{ };

	std::uint32_t angle_offset( )
	{
		static const std::uint32_t offset = SchemaManager::GetOffset( "CGameSceneNode", "m_angRotation" );
		return offset;
	}

	std::uint32_t identity_offset( )
	{
		static const std::uint32_t offset = SchemaManager::GetOffset( "CEntityInstance", "m_pEntity" );
		return offset;
	}

	std::uint32_t group_offset( )
	{
		static const std::uint32_t offset = SchemaManager::GetOffset( "CEntityIdentity", "m_worldGroupId" );
		return offset;
	}

	bool world_group( C_BaseEntity* entity, std::uint32_t& out )
	{
		const std::uint32_t identity_at = identity_offset( ), group_at = group_offset( );
		if ( !entity || !identity_at || !group_at )
			return false;
		__try {
			const auto identity = *reinterpret_cast< std::uintptr_t* >( reinterpret_cast< std::uintptr_t >( entity ) + identity_at );
			if ( !identity )
				return false;
			out = *reinterpret_cast< std::uint32_t* >( identity + group_at );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool write_angles( C_BaseEntity* entity, const Vector3D& angles )
	{
		__try {
			CGameSceneNode* node = entity->GetSceneNode( );
			if ( !node )
				return false;
			*reinterpret_cast< Vector3D* >( reinterpret_cast< std::uintptr_t >( node ) + angle_offset( ) ) = angles;
			Utils::Memory::CallVMT< void >( node, 25, true );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool read_angles( C_BaseEntity* entity, Vector3D& out )
	{
		__try {
			CGameSceneNode* node = entity->GetSceneNode( );
			if ( !node )
				return false;
			out = *reinterpret_cast< Vector3D* >( reinterpret_cast< std::uintptr_t >( node ) + angle_offset( ) );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	const n_sun_shadow::offsets_t& shadow_offsets( )
	{
		static const n_sun_shadow::offsets_t offsets{ SchemaManager::GetOffset( "CLightComponent", "m_nDirectLight" ),
			                                          SchemaManager::GetOffset( "CLightComponent", "m_nBakedShadowIndex" ),
			                                          SchemaManager::GetOffset( "CLightComponent", "m_bMixedShadows" ) };
		return offsets;
	}

	std::uint32_t component_offset( )
	{
		static const std::uint32_t offset = SchemaManager::GetOffset( "C_LightEntity", "m_CLightComponent" );
		return offset;
	}

	/* the game reads these on the next relatch ( write_angles ) */
	bool swap_shadow( C_BaseEntity* entity, const n_sun_shadow::state_t& state, n_sun_shadow::state_t* old )
	{
		const std::uint32_t component_at  = component_offset( );
		const n_sun_shadow::offsets_t& at = shadow_offsets( );
		if ( !component_at || !at.valid( ) )
			return false;
		__try {
			void* const component = *reinterpret_cast< void** >( reinterpret_cast< std::uintptr_t >( entity ) + component_at );
			if ( !component )
				return false;
			if ( old )
				*old = n_sun_shadow::read( component, at );
			n_sun_shadow::write( component, at, state );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	/* csm_max_shadow_dist_override = cl_csm_max_shadow_dist; float type taken from viewmodel_fov ( float convar ) */
	void shadow_distance( const bool enabled, const float distance )
	{
		if ( !g_shadow.m_convar && Interfaces::pConVar ) {
			g_shadow.m_convar     = Interfaces::pConVar->GetConVar( "csm_max_shadow_dist_override" );
			const CConVar* ref    = Interfaces::pConVar->GetConVar( "viewmodel_fov" );
			g_shadow.m_float      = g_shadow.m_convar && ref && g_shadow.m_convar->nType == ref->nType;
		}
		if ( !g_shadow.m_convar || !g_shadow.m_float )
			return;

		if ( !enabled || distance <= 0.f ) {
			if ( g_shadow.m_captured ) {
				g_shadow.m_convar->value.fl = g_shadow.m_stored;
				g_shadow.m_captured         = false;
			}
			return;
		}
		if ( !g_shadow.m_captured ) {
			g_shadow.m_stored   = g_shadow.m_convar->value.fl;
			g_shadow.m_captured = true;
		}
		g_shadow.m_convar->value.fl = distance;
	}

	void restore_light( )
	{
		if ( g_sun.m_captured && g_sun.m_entity && EntitySystem::GetEntityByIndex( g_sun.m_index ) == g_sun.m_entity ) {
			if ( g_sun.m_shadow )
				swap_shadow( g_sun.m_entity, g_sun.m_stored_shadow, nullptr );
			write_angles( g_sun.m_entity, g_sun.m_stored );
		}
		g_sun.m_captured = false;
		g_sun.m_shadow   = false;
	}
}

/* buy menu, mvp, item and intro scenes bring their own light_environment into the same entity list, often at a lower index.
   the map's one shares the local player's world group ( the game picks a light's scene by it, client 0x1801c52d0 ) */
C_BaseEntity* n_world::find_map_sun( int& index )
{
	std::uint32_t own = 0;
	if ( !world_group( reinterpret_cast< C_BaseEntity* >( local_pawn( ) ), own ) )
		return nullptr;

	for ( int i = EntitySystem::NextEntityIndex( 0 ); i >= 0; i = EntitySystem::NextEntityIndex( i ) ) {
		C_BaseEntity* const entity = EntitySystem::GetEntityByIndex( i );
		if ( !entity )
			continue;
		const CSchemaClassBinding* const binding = entity->GetSchemaClassBinding( );
		if ( !binding || !binding->szName || std::strcmp( binding->szName, "C_LightEnvironmentEntity" ) )
			continue;

		std::uint32_t group = 0;
		Vector3D angles{ };
		const bool known = world_group( entity, group );
		read_angles( entity, angles );
		const bool map = known && group == own;
		if ( map || !g_searched )
			MESSAGE_INFO( "[sun] light_environment %d: group %u ( player %u ), angles %.1f %.1f %.1f -> %s", i, group, own, angles.x, angles.y, angles.z,
			              map ? "map sun" : "other scene" );
		if ( map ) {
			index      = i;
			g_searched = true;
			return entity;
		}
	}
	g_searched = true;
	return nullptr;
}

void n_world::sun_update( const bool restore )
{
	/* vp sky: live orb "move shadows too" turns the light too, sun angle off or on */
	Vector3D orb{ };
	const bool orb_light = !restore && n_vp_sky::orb_light_angles( orb );
	const bool user      = !restore && GET_VARIABLE( g_variables.m_sun_angle, bool );
	const bool enabled   = ( user || orb_light ) && angle_offset( ) && local_pawn( );
	shadow_distance( enabled && user, GET_VARIABLE( g_variables.m_sun_angle_shadow_distance, float ) );

	if ( !enabled ) {
		restore_light( );
		g_sun.m_drift = 0.f;
		return;
	}

	if ( g_sun.m_entity && EntitySystem::GetEntityByIndex( g_sun.m_index ) != g_sun.m_entity ) {
		g_sun.m_entity   = nullptr;
		g_sun.m_captured = false;
		g_sun.m_shadow   = false;
	}

	const float now = n_world::now( );
	if ( !g_sun.m_entity ) {
		if ( now < g_sun.m_next_search )
			return;
		g_sun.m_next_search = now + 2.f;
		if ( !( g_sun.m_entity = find_map_sun( g_sun.m_index ) ) )
			return;
	}

	const bool fresh = !g_sun.m_captured;
	if ( fresh ) {
		if ( !read_angles( g_sun.m_entity, g_sun.m_stored ) )
			return;
		g_sun.m_captured = true;
		g_sun.m_shadow   = swap_shadow( g_sun.m_entity, n_sun_shadow::k_live, &g_sun.m_stored_shadow );
		MESSAGE_INFO( "[sun] light %d: map angles %.1f %.1f %.1f, shadows %s ( was direct %d baked %d mixed %d )", g_sun.m_index, g_sun.m_stored.x,
		              g_sun.m_stored.y, g_sun.m_stored.z, g_sun.m_shadow ? "live" : "FAILED", g_sun.m_stored_shadow.m_direct,
		              g_sun.m_stored_shadow.m_baked, g_sun.m_stored_shadow.m_mixed );
	}

	const float delta = now - g_sun.m_last;
	g_sun.m_last      = now;
	const float speed = GET_VARIABLE( g_variables.m_sun_angle_speed, float );
	if ( speed != 0.f && delta > 0.f && delta < 1.f )
		g_sun.m_drift = std::fmod( g_sun.m_drift + speed * delta, 360.f );
	else if ( speed == 0.f )
		g_sun.m_drift = 0.f;

	/* base = sun angle, else the map's own. live orb "move shadows too" wins ( amphs patch_sun_light ) */
	Vector3D wanted = user ? Vector3D( GET_VARIABLE( g_variables.m_sun_angle_pitch, float ),
	                                   std::fmod( GET_VARIABLE( g_variables.m_sun_angle_yaw, float ) + g_sun.m_drift, 360.f ),
	                                   GET_VARIABLE( g_variables.m_sun_angle_roll, float ) )
	                       : g_sun.m_stored;
	if ( orb_light )
		wanted = Vector3D( orb.x, orb.y, wanted.z );

	Vector3D current{ };
	if ( read_angles( g_sun.m_entity, current ) && ( fresh || current.x != wanted.x || current.y != wanted.y || current.z != wanted.z ) )
		write_angles( g_sun.m_entity, wanted );
}

/* the light dies with the level, nothing to put back */
void n_world::sun_level_shutdown( )
{
	g_sun      = { };
	g_searched = false;
	shadow_distance( false, 0.f );
}
