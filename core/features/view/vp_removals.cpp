#include "vp_removals.h"

#include "../../../valve/structs/c_view_setup.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <utility>
#include <vector>

namespace
{
	C_CSPlayerPawn* local_pawn( )
	{
		if ( !Interfaces::pEngineClient || !Interfaces::pEngineClient->IsInGame( ) || !EntitySystem::pEntitySystem )
			return nullptr;
		return C_CSPlayerPawn::GetLocalPlayer( );
	}

	bool scoped( C_CSPlayerPawn* pawn )
	{
		const bool* const value = n_view::field< bool >( pawn, "C_CSPlayerPawn", "m_bIsScoped" );
		return value && *value;
	}

	/* velocity active_zoom_level: 0 unscoped, else weapon m_zoomLevel clamped 1..2 */
	int zoom_level( C_CSPlayerPawn* pawn )
	{
		if ( !scoped( pawn ) )
			return 0;
		CPlayer_WeaponServices* const services = pawn->GetWeaponServices( );
		C_BaseEntity* const weapon             = services ? EntitySystem::GetEntityByHandle( services->GetWeaponHandle( ) ) : nullptr;
		const int* const level                 = n_view::field< int >( weapon, "C_CSWeaponBaseGun", "m_zoomLevel" );
		return level ? std::clamp( *level, 1, 2 ) : 1;
	}

	bool zoom_removed( C_CSPlayerPawn* pawn )
	{
		const bool first = GET_VARIABLE( g_variables.m_remove_zoom_first, bool ), second = GET_VARIABLE( g_variables.m_remove_zoom_second, bool );
		if ( !first && !second )
			return false;
		const int level = zoom_level( pawn );
		return ( level == 1 && first ) || ( level == 2 && second );
	}

	/* f_materials managed_convar_t: value written straight in ( cheat flagged r_draw* refuse the console ), stored value back on off */
	struct managed_convar_t {
		const char* m_name;
		CConVar* m_convar = nullptr;
		bool m_looked     = false;
		bool m_captured   = false;
		CVarValue m_stored{ };

		bool resolve( )
		{
			if ( !m_looked && Interfaces::pConVar ) {
				m_looked = true;
				m_convar = Interfaces::pConVar->GetConVar( m_name );
				MESSAGE_INFO( "[vp_removals] convar %s %p type %u flags 0x%x", m_name, static_cast< void* >( m_convar ), m_convar ? m_convar->nType : 0u,
				              m_convar ? m_convar->nFlags : 0u );
				if ( m_convar && m_convar->nType != 0 && m_convar->nType != 3 && m_convar->nType != 7 )
					m_convar = nullptr;
			}
			return m_convar != nullptr;
		}

		double read( ) const
		{
			switch ( m_convar->nType ) {
			case 0: return m_convar->value.i1 ? 1.0 : 0.0;
			case 3: return m_convar->value.i32;
			default: return m_convar->value.fl;
			}
		}

		void write( const double value )
		{
			switch ( m_convar->nType ) {
			case 0: m_convar->value.i1 = value != 0.0; break;
			case 3: m_convar->value.i32 = static_cast< int >( value ); break;
			default: m_convar->value.fl = static_cast< float >( value ); break;
			}
		}

		void apply( const bool enabled, const double value )
		{
			if ( !enabled ) {
				if ( m_captured && m_convar ) {
					m_convar->value = m_stored;
					m_captured      = false;
				}
				return;
			}
			if ( !resolve( ) )
				return;
			if ( !m_captured ) {
				m_stored   = m_convar->value;
				m_captured = true;
				MESSAGE_INFO( "[vp_removals] %s taken ( was %.0f )", m_name, read( ) );
			}
			if ( read( ) != value )
				write( value );
		}
	};

	/* velocity removals: particles / players / viewmodel. world: r_drawworld ( worldrenderer ) ignores a raw write, scene.cpp skips the
	   aggregate draws instead ( read on render workers ) */
	managed_convar_t g_particles{ "r_drawparticles" }, g_players{ "r_drawcsplayers" }, g_viewmodel{ "r_drawviewmodel" };
	std::atomic< bool > g_world_removed{ false };

	void convars( const bool off )
	{
		g_particles.apply( !off && GET_VARIABLE( g_variables.m_remove_particles, bool ), 0.0 );
		g_world_removed = !off && GET_VARIABLE( g_variables.m_remove_world, bool );
		g_players.apply( !off && GET_VARIABLE( g_variables.m_remove_players, bool ), 0.0 );
		g_viewmodel.apply( !off && GET_VARIABLE( g_variables.m_remove_viewmodel, bool ), 0.0 );
	}

	/* SetRenderAlpha ( client 0x180965210 ): ( entity, u8 ) -> m_clrRender.a ( +0xca3 ) + scene object refresh; velocity "game_event_get_string" */
	using set_alpha_fn = void( __fastcall* )( void*, std::uint8_t );
	set_alpha_fn g_set_alpha = nullptr;
	bool g_alpha_changed     = false;
	C_CSPlayerPawn* g_alpha_pawn = nullptr;
	int g_alpha_index            = -1;

	void seh_set_alpha( void* entity, const std::uint8_t alpha )
	{
		__try {
			g_set_alpha( entity, alpha );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	/* cs2 ragdoll = the dead C_CSPlayerPawn's own body ( materials.cpp ragdoll gravity hooks its builder ); the client never
	   reads cl_disable_ragdolls. dead pawns go alpha 0, back to 255 on respawn / off. runs after local_alpha so a dead local body stays hidden */
	std::vector< std::uint32_t > g_hidden_pawns{ };

	void ragdolls( const bool off )
	{
		if ( !g_set_alpha )
			return;
		/* out of game the bodies died with the map: forget them, never touch stale handles */
		if ( !local_pawn( ) ) {
			g_hidden_pawns.clear( );
			return;
		}
		std::vector< std::uint32_t > hidden{ };
		if ( !off && GET_VARIABLE( g_variables.m_remove_ragdolls, bool ) ) {
			for ( int i = 1; i <= 64; i++ ) {
				C_BaseEntity* const controller = EntitySystem::GetEntityByIndex( i );
				if ( !controller || !controller->IsEntityPlayerController( ) )
					continue;
				const std::uint32_t* const handle = n_view::field< std::uint32_t >( controller, "CCSPlayerController", "m_hPlayerPawn" );
				C_BaseEntity* const pawn          = handle ? EntitySystem::GetEntityByHandle( C_BaseHandle( *handle ) ) : nullptr;
				if ( !pawn || pawn->GetHealth( ) > 0 )
					continue;
				seh_set_alpha( pawn, 0 );
				hidden.push_back( *handle );
			}
			if ( !hidden.empty( ) && g_hidden_pawns.empty( ) ) {
				static bool logged = false;
				if ( !std::exchange( logged, true ) )
					MESSAGE_INFO( "[vp_removals] ragdolls: %d dead pawn(s) hidden", static_cast< int >( hidden.size( ) ) );
			}
		}
		for ( const std::uint32_t handle : g_hidden_pawns )
			if ( std::find( hidden.begin( ), hidden.end( ), handle ) == hidden.end( ) )
				if ( C_BaseEntity* const pawn = EntitySystem::GetEntityByHandle( C_BaseHandle( handle ) ) )
					seh_set_alpha( pawn, 255 );
		g_hidden_pawns = std::move( hidden );
	}

	void local_alpha( const bool off )
	{
		if ( !g_set_alpha )
			return;
		C_CSPlayerPawn* const pawn = local_pawn( );
		if ( !pawn ) {
			g_alpha_changed = false;
			return;
		}

		/* demo: other player on screen now, last one back to solid ( if he still exists ) */
		if ( g_alpha_changed && pawn != g_alpha_pawn ) {
			if ( EntitySystem::GetEntityByIndex( g_alpha_index ) == g_alpha_pawn )
				g_set_alpha( g_alpha_pawn, 255 );
			g_alpha_changed = false;
		}

		const bool alive = pawn->GetHealth( ) > 0;
		const bool want  = !off && alive && GET_VARIABLE( g_variables.m_local_alpha, bool ) &&
		                  ( !GET_VARIABLE( g_variables.m_local_alpha_only_scoped, bool ) || scoped( pawn ) );
		if ( want ) {
			const auto alpha = static_cast< std::uint8_t >( std::clamp( GET_VARIABLE( g_variables.m_local_alpha_opacity, float ), 0.f, 1.f ) * 255.f );
			if ( !g_alpha_changed )
				MESSAGE_INFO( "[vp_removals] local alpha %u on pawn %p", alpha, static_cast< void* >( pawn ) );
			g_set_alpha( pawn, alpha );
			g_alpha_changed = true;
			g_alpha_pawn    = pawn;
			g_alpha_index   = EntitySystem::GetEntityIndex( pawn );
			return;
		}
		if ( g_alpha_changed ) {
			g_set_alpha( pawn, 255 );
			g_alpha_changed = false;
		}
	}

	/* DrawOverheadInfo ( client 0x180afb860 ): ( pawn, view slot ) -> draw it. Mori remove local / remove team */
	using overhead_fn = bool( __fastcall* )( void*, int );
	overhead_fn o_overhead = nullptr;

	bool __fastcall hk_overhead( void* pawn, const int slot )
	{
		if ( g_ctx.m_unloading || !pawn || !EntitySystem::pEntitySystem )
			return o_overhead( pawn, slot );
		const auto& remove   = GET_VARIABLE( g_variables.m_overhead_remove, std::vector< bool > );
		const bool rem_local = remove.size( ) > 0 && remove[ 0 ], rem_team = remove.size( ) > 1 && remove[ 1 ];
		if ( !rem_local && !rem_team )
			return o_overhead( pawn, slot );

		C_CSPlayerPawn* const local = C_CSPlayerPawn::GetLocalPlayer( );
		if ( !local )
			return o_overhead( pawn, slot );
		const bool is_local = pawn == local;
		const bool removed  = is_local ? rem_local : rem_team && static_cast< C_CSPlayerPawn* >( pawn )->GetTeamNum( ) == local->GetTeamNum( );
		if ( !removed )
			return o_overhead( pawn, slot );

		static bool logged = false;
		if ( !logged ) {
			logged = true;
			MESSAGE_INFO( "[vp_removals] overhead info removed ( %s )", is_local ? "local" : "team" );
		}
		return false;
	}

	/* team intro netvar callback ( client 0x18076a470 ): fires team_intro_start / team_intro_end on change of +0xf0c */
	using team_intro_fn = void( __fastcall* )( void*, void*, bool* );
	team_intro_fn o_team_intro = nullptr;

	void __fastcall hk_team_intro( void* a, void* b, bool* value )
	{
		/* only the start is skipped: the end transition always runs so the field / hud never stick in intro state */
		if ( !g_ctx.m_unloading && value && *value && GET_VARIABLE( g_variables.m_remove_team_intro, bool ) ) {
			static bool s_logged = false;
			if ( !s_logged ) {
				s_logged = true;
				MESSAGE_INFO( "[vp_removals] team intro start skipped" );
			}
			return;
		}
		o_team_intro( a, b, value );
	}

	/* camera services view punch ( client 0x1808827d0, reads +0x48 angle / +0x54 tick / +0x58 ratio ): Mori visual recoil "remove shake" */
	using view_punch_fn = void*( __fastcall* )( void*, float*, float*, float* );
	view_punch_fn o_view_punch = nullptr;

	void* __fastcall hk_view_punch( void* services, float* a, float* b, float* c )
	{
		if ( !g_ctx.m_unloading && services && GET_VARIABLE( g_variables.m_remove_view_shake, bool ) ) {
			float* const angle   = n_view::field< float >( services, "CPlayer_CameraServices", "m_vecCsViewPunchAngle" );
			std::int32_t* const tick = n_view::field< std::int32_t >( services, "CPlayer_CameraServices", "m_nCsViewPunchAngleTick" );
			float* const ratio   = n_view::field< float >( services, "CPlayer_CameraServices", "m_flCsViewPunchAngleTickRatio" );
			static bool logged   = false;
			if ( !logged && angle && ( angle[ 0 ] != 0.f || angle[ 1 ] != 0.f || angle[ 2 ] != 0.f ) ) {
				logged = true;
				MESSAGE_INFO( "[vp_removals] view shake zeroed ( %.2f %.2f %.2f )", angle[ 0 ], angle[ 1 ], angle[ 2 ] );
			}
			if ( angle )
				angle[ 0 ] = angle[ 1 ] = angle[ 2 ] = 0.f;
			if ( tick )
				*tick = -1;
			if ( ratio )
				*ratio = 0.f;
		}
		return o_view_punch( services, a, b, c );
	}

	/* UpdateFovSensitivity ( client 0x180b1d9a0 ): ( pawn ), writes m_flFOVSensitivityAdjust ( +0x149c ). velocity camera::update_fov_sensitivity */
	using fov_sens_fn = void( __fastcall* )( void* );
	fov_sens_fn o_fov_sens = nullptr;

	float zoom_ratio( )
	{
		static CConVar* const var = Interfaces::pConVar ? Interfaces::pConVar->GetConVar( "zoom_sensitivity_ratio" ) : nullptr;
		return var && var->nType == 7 ? var->value.fl : 1.f;
	}

	void __fastcall hk_fov_sens( void* pawn )
	{
		o_fov_sens( pawn );
		if ( g_ctx.m_unloading || !pawn )
			return;
		C_CSPlayerPawn* const local = local_pawn( );
		if ( pawn != local )
			return;
		float* const adjust = n_view::field< float >( pawn, "C_BasePlayerPawn", "m_flFOVSensitivityAdjust" );
		if ( !adjust )
			return;
		if ( zoom_removed( local ) ) {
			*adjust = 1.f;
			return;
		}
		if ( GET_VARIABLE( g_variables.m_scoped_fov_override, bool ) && scoped( local ) )
			*adjust = zoom_ratio( ) * std::clamp( GET_VARIABLE( g_variables.m_scoped_fov, float ), 1.f, 179.f ) / 90.f;
	}
}

void n_vp_removals::setup( )
{
	const bool overhead = HooksManager::CreateHook( "vp_removals DrawOverheadInfo", "client.dll",
	                                                "40 53 48 83 EC ? 48 8B D9 83 FA ? 75 ? 48 8B 0D ? ? ? ? 48 8D 54 24 ? 48 8B 01 FF 90 ? ? ? ? 8B 10",
	                                                false, &o_overhead, reinterpret_cast< void* >( hk_overhead ) );
	const bool intro    = HooksManager::CreateHook( "vp_removals TeamIntro", "client.dll", "48 83 EC ? 45 0F B6 08", false, &o_team_intro,
	                                                reinterpret_cast< void* >( hk_team_intro ) );
	const bool punch    = HooksManager::CreateHook( "vp_removals ViewPunch", "client.dll", "40 55 56 57 41 56 41 57 48 8D 6C 24", false, &o_view_punch,
	                                                reinterpret_cast< void* >( hk_view_punch ) );
	const bool sens     = HooksManager::CreateHook( "vp_removals UpdateFovSensitivity", "client.dll",
	                                                "48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 30 48 8B B9 ? ? ? ? 48 8B F1 48 8B CF 48 89 5C 24 40", false,
	                                                &o_fov_sens, reinterpret_cast< void* >( hk_fov_sens ) );

	/* SetRenderAlpha writes +0xca3: only trusted while m_clrRender is still at +0xca0 */
	std::uint8_t* const call       = Utils::Memory::SignatureScan( "client.dll", "E8 ? ? ? ? 85 DB 0F 9F C3" );
	const std::uint32_t clr_render = SchemaManager::GetOffset( "C_BaseModelEntity", "m_clrRender" );
	if ( call && clr_render == 0xca0 )
		g_set_alpha = reinterpret_cast< set_alpha_fn >( Utils::Memory::RelativeAddress( call, 1, 5 ) );

	MESSAGE_INFO( "[vp_removals] setup: overhead %d team intro %d view punch %d fov sens %d set alpha %p ( call %p, m_clrRender 0x%x )", overhead, intro,
	              punch, sens, reinterpret_cast< void* >( g_set_alpha ), static_cast< void* >( call ), clr_render );
}

void n_vp_removals::frame_stage( const int stage )
{
	if ( stage != 7 )
		return;
	convars( false );
	local_alpha( false );
	ragdolls( false );
}

void n_vp_removals::restore( )
{
	convars( true );
	local_alpha( true );
	ragdolls( true );
}

bool n_vp_removals::world_removed( ) { return !g_ctx.m_unloading && g_world_removed.load( std::memory_order_relaxed ); }

void n_vp_removals::override_fov( CViewSetup* setup, C_CSPlayerPawn* pawn )
{
	if ( !setup || !pawn || !pawn->IsEntityAlive( ) )
		return;
	const int level = zoom_level( pawn );
	if ( !level )
		return;

	if ( zoom_removed( pawn ) ) {
		const float base = 90.f + ( GET_VARIABLE( g_variables.m_world_fov_enable, bool ) ? GET_VARIABLE( g_variables.m_world_fov, float ) : 0.f );
		static bool logged = false;
		if ( !logged ) {
			logged = true;
			MESSAGE_INFO( "[vp_removals] zoom level %d removed: fov %.1f -> %.1f", level, setup->Fov, base );
		}
		setup->Fov = std::clamp( base, 1.f, 179.f );
		return;
	}
	if ( GET_VARIABLE( g_variables.m_scoped_fov_override, bool ) )
		setup->Fov = std::clamp( GET_VARIABLE( g_variables.m_scoped_fov, float ), 1.f, 179.f );
}
