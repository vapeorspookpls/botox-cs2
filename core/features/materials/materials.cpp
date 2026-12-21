#include "materials.h"
#include "shot_ghost.h"
#include "../../../valve/functions/trace_manager.h"
#include "../../hooks/client/client_hooks.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
	std::atomic< bool > g_restored{ false };

	void* create_interface( const char* module, const char* name )
	{
		const HMODULE handle = GetModuleHandleA( module );
		using fn_t           = void* ( * )( const char*, int* );
		const auto fn        = handle ? reinterpret_cast< fn_t >( GetProcAddress( handle, "CreateInterface" ) ) : nullptr;
		return fn ? fn( name, nullptr ) : nullptr;
	}

	/* ---- material creation chain ( docs/offsets_f_materials.md ) ---- */

	using fn_set_type_t     = void*( __fastcall* )( void*, unsigned int, unsigned int );
	using fn_load_kv3_t     = bool( __fastcall* )( void*, void*, const char*, const void*, const char*, unsigned int );
	using fn_create_t       = void**( __fastcall* )( void*, void***, const char*, void*, unsigned int, unsigned int );
	using fn_find_t         = void**( __fastcall* )( void*, void***, const char* );
	using fn_init_name_t    = void( __fastcall* )( void*, const char* );
	using fn_precache_t     = void*( __fastcall* )( void*, void*, const char* );
	using fn_particle_t     = void*( __fastcall* )( void*, int*, const char*, int, void*, void*, void*, int );
	using fn_control_point_t = bool( __fastcall* )( void*, int, int, const Vector3D*, int );
	using fn_destroy_t       = void( __fastcall* )( void*, int, bool, bool );
	using fn_point_entity_t  = bool( __fastcall* )( void*, int, int, void*, int, const char*, const Vector3D*, bool, std::int64_t );

	struct kv3_id_t {
		const char* m_name;
		std::uint64_t m_lo, m_hi;
	};

	/* CBufferString with 0xc8 inline bytes, +0xd0 / +0xd8 = resource hash / fourcc ( the layout materialsystem2 0x18003af00 builds on its stack ) */
	struct resource_name_t {
		std::uint32_t m_length    = 0;
		std::uint32_t m_flags     = 0xc00000c8u;
		std::uint8_t m_data[ 0xc8 ]{ };
		std::uint64_t m_hash      = 0;
		std::uint64_t m_type      = 0;
	};
	static_assert( offsetof( resource_name_t, m_hash ) == 0xd0 && offsetof( resource_name_t, m_type ) == 0xd8 );

	struct chain_t {
		bool m_tried = false, m_ok = false;
		fn_set_type_t m_set_type    = nullptr;
		fn_load_kv3_t m_load_kv3    = nullptr;
		void* m_material_system     = nullptr;
		void* m_resource_system     = nullptr;
		fn_init_name_t m_init_name  = nullptr;
		void** m_particle_global    = nullptr;
		fn_particle_t m_particle    = nullptr;
		fn_control_point_t m_point  = nullptr;
		fn_destroy_t m_destroy      = nullptr;
		fn_point_entity_t m_point_entity = nullptr;
	};
	chain_t g_chain{ };

	/* KeyValues3 ( 16 bytes, tier0 0x1802150b0 writes +0 / +8 ); ZOPA leaks it, kept alive here until unload */
	std::vector< std::unique_ptr< std::uint8_t[] > > g_kv_storage{ };
	std::unordered_map< std::string, void** > g_created{ }, g_loaded{ };
	std::unordered_set< std::string > g_precached{ };

	chain_t& chain( )
	{
		if ( g_chain.m_tried )
			return g_chain;
		g_chain.m_tried = true;

		if ( const HMODULE tier0 = GetModuleHandleA( "tier0.dll" ) )
			g_chain.m_load_kv3 = reinterpret_cast< fn_load_kv3_t >(
				GetProcAddress( tier0, "?LoadKV3@@YA_NPEAVKeyValues3@@PEAVCUtlString@@PEBDAEBUKV3ID_t@@2I@Z" ) );
		g_chain.m_set_type        = reinterpret_cast< fn_set_type_t >( Utils::Memory::SignatureScan( "tier0.dll", "40 53 48 83 EC ? 80 FA ? 0F B6 C2 41 B9" ) );
		g_chain.m_material_system = create_interface( "materialsystem2.dll", "VMaterialSystem2_001" );
		g_chain.m_resource_system = create_interface( "resourcesystem.dll", "ResourceSystem013" );
		g_chain.m_init_name       = reinterpret_cast< fn_init_name_t >( Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 ? 57 48 83 EC ? 8B 41 ? 48 8D 79" ) );

		if ( std::uint8_t* hit = Utils::Memory::SignatureScan( "client.dll", "48 8B 35 ? ? ? ? 44 89 6C 24 ?" ) )
			g_chain.m_particle_global = reinterpret_cast< void** >( Utils::Memory::RelativeAddress( hit, 3, 7 ) );
		g_chain.m_particle = reinterpret_cast< fn_particle_t >( Utils::Memory::SignatureScan( "client.dll", "4C 8B DC 53 48 81 EC 90 00 00 00 F2 0F 10 05" ) );
		g_chain.m_point    = reinterpret_cast< fn_control_point_t >(
			Utils::Memory::SignatureScan( "client.dll", "48 83 EC 58 F3 41 0F 10 51 04 F3 41 0F 10 09 F3 41 0F 10 59 08" ) );
		/* DestroyEffect ( client 0x1809d5930 ): ( mgr, index, false, false ) = the game's own stop at 0x1809fdc99 */
		g_chain.m_destroy = reinterpret_cast< fn_destroy_t >(
			Utils::Memory::SignatureScan( "client.dll", "83 FA FF 0F 84 ? ? ? ? 41 54 41 56 41 57 48 83 EC 40 48 89 5C 24 60 45 0F B6 E1" ) );

		/* SetControlPointEnt ( client 0x180a11710, vscript SetParticleControlEnt native 0x1803e66a0 calls it ): ( mgr, index, cp, entity,
		   attach type, attachment name, const Vector* offset, lock orientation, 0 ); false until the effect's collection exists */
		g_chain.m_point_entity = reinterpret_cast< fn_point_entity_t >(
			Utils::Memory::SignatureScan( "client.dll", "41 54 41 55 41 57 48 81 EC ? ? ? ? 4D 8B F9 45 8B E0 4C 8B D9 83 FA FF" ) );

		/* the interface must be the CMaterialSystem2 whose vtable[29] is the CreateMaterial the pattern finds */
		const auto create = Utils::Memory::SignatureScan( "materialsystem2.dll",
			"48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 41 56 48 81 EC ? ? ? ? 48 8B 05 ? ? ? ? 48 8B F2" );
		bool vtable_ok = false;
		if ( g_chain.m_material_system && create )
			vtable_ok = ( *static_cast< void*** >( g_chain.m_material_system ) )[ 29 ] == create;

		g_chain.m_ok = g_chain.m_load_kv3 && g_chain.m_set_type && vtable_ok;
		MESSAGE_INFO( "[f_materials] chain kv3 %p settype %p matsys %p vtable29 %d resource %p initname %p particle %p/%p/%p/%p -> %s",
		              reinterpret_cast< void* >( g_chain.m_load_kv3 ), reinterpret_cast< void* >( g_chain.m_set_type ), g_chain.m_material_system,
		              vtable_ok ? 1 : 0, g_chain.m_resource_system, reinterpret_cast< void* >( g_chain.m_init_name ),
		              static_cast< void* >( g_chain.m_particle_global ), reinterpret_cast< void* >( g_chain.m_particle ),
		              reinterpret_cast< void* >( g_chain.m_point ), reinterpret_cast< void* >( g_chain.m_destroy ), g_chain.m_ok ? "ok" : "MATERIALS OFF" );
		return g_chain;
	}

	/* ---- convars ( value union +0x58, EConVarType: 0 bool, 3 int32, 7 float32 ) ---- */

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
				MESSAGE_INFO( "[f_materials] convar %s %p type %u flags 0x%x", m_name, static_cast< void* >( m_convar ),
				              m_convar ? m_convar->nType : 0u, m_convar ? m_convar->nFlags : 0u );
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
			if ( !resolve( ) )
				return;
			if ( !enabled ) {
				if ( m_captured ) {
					m_convar->value = m_stored;
					m_captured      = false;
				}
				return;
			}
			if ( !m_captured ) {
				m_stored   = m_convar->value;
				m_captured = true;
			}
			if ( read( ) != value )
				write( value );
		}
	};

	managed_convar_t g_fullbright{ "mat_fullbright" };
	/* force crosshair: ShouldDrawCrosshair ( client 0x180829d30, weapon ), only caller the hud crosshair 0x180eb4a1a. snipers fail
	   on their vdata +0x72c flag; weapon_debug_spread_show also skipped it but switched the crosshair style path ( 0x180d9f70a ).
	   the hud's other gate ( 0x180833b40, zoom state ) already passes while unscoped */
	std::atomic< bool > g_force_crosshair{ false };
	using fn_should_draw_t = bool( __fastcall* )( void* );
	fn_should_draw_t o_should_draw = nullptr;

	bool __fastcall hk_should_draw( void* weapon )
	{
		const bool drawn = o_should_draw( weapon );
		if ( drawn || !weapon || g_ctx.m_unloading || !g_force_crosshair.load( std::memory_order_relaxed ) )
			return drawn;
		/* weapon vtable[380] ( +0xbe0 ) = weapon type, the same call the original makes: 5 = sniper rifle */
		return Utils::Memory::CallVMT< int >( weapon, 380 ) == 5;
	}

	/* ---- game event listener ( CGameEventManager vtable[3] AddListener, [5] RemoveListener ) ---- */

	class event_listener_t
	{
	public:
		virtual ~event_listener_t( ) = default;
		virtual void fire_game_event( void* ) { }
		virtual int get_event_debug_id( ) { return 42; }
	};
	event_listener_t g_listener{ };
	void* g_event_manager    = nullptr;
	bool g_listening         = false;
	bool g_listen_failed     = false;

	/* the FireEventClientSide hook's own manager arg: re-scanning its prologue after MinHook patched it never matched ( log 12-04 ) */
	void* event_manager( )
	{
		void* manager = FireEventClientSide::pManager.load( std::memory_order_relaxed );
		/* fallback: the CGameEventManager global ( client 0x182221b70, offsets.md ), no vtable compare against the hooked prologue */
		static void** slot = [ ]( ) -> void** {
			std::uint8_t* hit = Utils::Memory::SignatureScan( "client.dll", "48 8B 0D ? ? ? ? 48 8B 01 FF 50 ? FF C3" );
			return hit ? reinterpret_cast< void** >( Utils::Memory::RelativeAddress( hit, 3, 7 ) ) : nullptr;
		}( );
		void* const global = slot ? *slot : nullptr;
		static bool logged = false;
		if ( !logged ) {
			logged = true;
			MESSAGE_INFO( "[f_materials] event manager: hook arg %p, global %p", manager, global );
		}
		if ( !manager )
			manager = global;
		/* the manager is a static object inside client.dll ( log 12-05: 0x7FFA... ): sane()'s heap ceiling rejected it, listener never added */
		return reinterpret_cast< std::uintptr_t >( manager ) > 0x10000 ? manager : nullptr;
	}

	bool seh_add_listener( void* manager, const char* name )
	{
		using fn_add_t = bool( __fastcall* )( void*, void*, const char*, bool );
		__try {
			return reinterpret_cast< fn_add_t >( ( *static_cast< void*** >( manager ) )[ 3 ] )( manager, &g_listener, name, false );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	void listen( )
	{
		if ( g_listening || g_listen_failed )
			return;
		/* null until the first game event of the session: try again next frame */
		g_event_manager = event_manager( );
		if ( !g_event_manager )
			return;
		g_listening        = seh_add_listener( g_event_manager, "bullet_impact" );
		g_listen_failed    = !g_listening;
		MESSAGE_INFO( "[f_materials] listen ( manager %p ) bullet_impact %d", g_event_manager, g_listening ? 1 : 0 );
	}

	void unlisten( )
	{
		if ( !g_listening || !g_event_manager )
			return;
		using fn_remove_t = void( __fastcall* )( void*, void* );
		reinterpret_cast< fn_remove_t >( ( *static_cast< void*** >( g_event_manager ) )[ 5 ] )( g_event_manager, &g_listener );
		g_listening = false;
	}

	/* ---- smoke colour: C_SmokeGrenadeProjectile::m_vSmokeColor, colour only ---- */

	struct smoke_t {
		C_BaseEntity* m_entity;
		Vector3D m_original;
	};
	std::unordered_map< int, smoke_t > g_smokes{ };
	float g_smoke_scale = -1.f;

	void seh_write( Vector3D* field, const Vector3D* value )
	{
		__try {
			*field = *value;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	void smoke_restore( )
	{
		static const std::uint32_t offset = SchemaManager::GetOffset( "C_SmokeGrenadeProjectile", "m_vSmokeColor" );
		for ( const auto& [ index, smoke ] : g_smokes )
			if ( offset && EntitySystem::GetEntityByIndex( index ) == smoke.m_entity )
				seh_write( reinterpret_cast< Vector3D* >( reinterpret_cast< std::uintptr_t >( smoke.m_entity ) + offset ), &smoke.m_original );
		g_smokes.clear( );
	}

	void smoke_frame( const bool restore )
	{
		static const std::uint32_t offset = SchemaManager::GetOffset( "C_SmokeGrenadeProjectile", "m_vSmokeColor" );
		if ( restore || !offset || !GET_VARIABLE( g_variables.m_custom_smoke, bool ) || !EntitySystem::pEntitySystem ) {
			smoke_restore( );
			return;
		}

		const c_color color = GET_VARIABLE( g_variables.m_custom_smoke_color, c_color );
		for ( int index = EntitySystem::NextEntityIndex( 64 ); index >= 0; index = EntitySystem::NextEntityIndex( index ) ) {
			C_BaseEntity* entity = EntitySystem::GetEntityByIndex( index );
			if ( !entity )
				continue;
			const char* name = n_materials::class_name( entity );
			if ( !name || std::strcmp( name, "C_SmokeGrenadeProjectile" ) != 0 )
				continue;

			auto* field = reinterpret_cast< Vector3D* >( reinterpret_cast< std::uintptr_t >( entity ) + offset );
			auto it     = g_smokes.find( index );
			if ( it == g_smokes.end( ) || it->second.m_entity != entity ) {
				it = g_smokes.insert_or_assign( index, smoke_t{ entity, *field } ).first;
				/* units not traced: 0..255 when the game's own value is above 1.5, else 0..1 */
				if ( g_smoke_scale < 0.f ) {
					const float peak = ( std::max )( { field->x, field->y, field->z } );
					g_smoke_scale    = peak > 1.5f ? 1.f : 1.f / 255.f;
					MESSAGE_INFO( "[f_materials] smoke colour original %.3f %.3f %.3f -> scale %s", field->x, field->y, field->z,
					              g_smoke_scale == 1.f ? "0..255" : "0..1" );
				}
			}
			*field = Vector3D( color[ 0 ] * g_smoke_scale, color[ 1 ] * g_smoke_scale, color[ 2 ] * g_smoke_scale );
		}
	}

	/* ---- ragdoll gravity: botox CCSRagdoll m_vecForce proxy -> the pawn's ragdoll builder ( client 0x180c6c2c0 ). it runs inside the network
	   update, so writing m_vRagdollDamageForce from a frame stage is too late ---- */

	using fn_build_ragdoll_t = void( __fastcall* )( C_CSPlayerPawn*, int, Vector3D*, const char*, bool );
	fn_build_ragdoll_t o_build_ragdoll = nullptr;

	void __fastcall hk_build_ragdoll( C_CSPlayerPawn* pawn, int bone, Vector3D* force, const char* weapon, bool headshot )
	{
		const int mode        = g_ctx.m_unloading ? 0 : GET_VARIABLE( g_variables.m_ragdoll_gravity, int );
		C_CSPlayerPawn* local = mode > 0 && pawn && force ? n_materials::local_pawn( ) : nullptr;
		const float length    = local ? std::hypot( force->x, force->y, force->z ) : 0.f;
		if ( !local || pawn == local || pawn->GetTeamNum( ) == local->GetTeamNum( ) || ( mode == 1 && length < 1.f ) )
			return o_build_ragdoll( pawn, bone, force, weapon, headshot );

		const float strength = std::clamp( GET_VARIABLE( g_variables.m_ragdoll_gravity_strength, float ), 0.1f, 5.f );
		Vector3D pushed      = *force;
		if ( mode == 1 ) {
			/* cs2 damage force is ~15x csgo's ( 36000 vs 2400 ): csgo's x60 result, not its factor */
			const float scale = 150000.f * strength / length;
			pushed.x *= scale;
			pushed.y *= scale;
			pushed.z = ( std::max )( force->z * 2.f, std::hypot( pushed.x, pushed.y ) * 0.25f );
		} else {
			pushed.x *= 0.1f;
			pushed.y *= 0.1f;
			pushed.z = 250000.f * strength;
		}
		MESSAGE_INFO( "[f_materials] ragdoll force mode %d %.0f %.0f %.0f ( %s ) -> %.0f %.0f %.0f", mode, force->x, force->y, force->z,
		              weapon ? weapon : "", pushed.x, pushed.y, pushed.z );
		/* with a weapon name the game swaps the length for a fixed one per weapon ( 0x180c5ead0 ); empty = force used as is */
		o_build_ragdoll( pawn, bone, &pushed, "", headshot );
	}

	/* ---- footstep fx ( botox k_footstep_particles, cs2 vpcf of the same effect ) ---- */

	constexpr const char* k_footstep_particles[] = { "particles/blood_impact/blood_impact_mist_heavy.vpcf",
		                                             "particles/critters/chicken/chicken_gone_feathers.vpcf",
		                                             "particles/inferno_fx/molotov_explosion_child_fireball1.vpcf",
		                                             "particles/water_impact/slime_splash_01_reversed.vpcf",
		                                             "particles/pet_photo/confetti/photo_confetti.vpcf",
		                                             "particles/water_impact/water_splash_01.vpcf",
		                                             "particles/water_impact/water_splash_02.vpcf" };

	/* CGameParticleManager create ( client 0x1807c8210, attach 8 = world ) + control point 0 = position ( 0x180a11640 ) */
	int seh_particle( const chain_t* c, void* manager, const char* path, const Vector3D* origin )
	{
		int effect = -1;
		__try {
			c->m_particle( manager, &effect, path, 8, nullptr, nullptr, nullptr, 0 );
			if ( effect != -1 )
				c->m_point( manager, effect, 0, origin, 0 );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			effect = -1;
		}
		return effect;
	}

	void footstep( C_CSPlayerPawn* pawn, const bool landed )
	{
		chain_t& c    = chain( );
		void* manager = n_materials::particle_manager( );
		CGameSceneNode* node = pawn->GetSceneNode( );
		if ( !manager || !c.m_particle || !c.m_point || !node )
			return;

		const char* path = k_footstep_particles[ std::clamp( GET_VARIABLE( g_variables.m_footstep_fx_type, int ), 0, 6 ) ];
		n_materials::precache( path, 'fcpv' );

		const Vector3D origin = node->GetAbsOrigin( );
		const int effect      = seh_particle( &c, manager, path, &origin );

		static int s_logged = 0;
		if ( s_logged++ < 5 )
			MESSAGE_INFO( "[f_materials] footstep fx %s %s effect %d at %.0f %.0f %.0f", landed ? "land" : "step", path, effect, origin.x, origin.y, origin.z );
	}

	/* own step clock = sdk CBasePlayer::UpdateStepSound ( walk 400 ms, run 300 ms, ladder 350 ms, speed >= 90, run >= 220 ) + landing.
	   the server's player_footstep reached the client ~once a minute ( log 12-08: 3 in 76 s while moving ) */
	float g_step_next  = 0.f;
	bool g_step_ground = true;

	void footstep_frame( )
	{
		C_CSPlayerPawn* pawn = n_materials::local_pawn( );
		if ( !GET_VARIABLE( g_variables.m_footstep_fx, bool ) || !pawn || !pawn->IsEntityAlive( ) ) {
			g_step_ground = true;
			return;
		}

		const int move_type = pawn->GetMoveType( );
		const bool ladder   = move_type == MOVETYPE_LADDER;
		const bool ground   = ( pawn->GetFlags( ) & FL_ONGROUND ) != 0;
		const bool landed   = ground && !g_step_ground;
		g_step_ground       = ground;
		if ( move_type == MOVETYPE_NOCLIP )
			return;

		const float now      = n_materials::now( );
		const Vector3D vel   = pawn->GetAbsVelocity( );
		const float speed    = std::sqrt( vel.x * vel.x + vel.y * vel.y + vel.z * vel.z );
		const bool moving    = ladder || ( ground && vel.x * vel.x + vel.y * vel.y > 1e-8f );
		if ( !landed && ( !moving || speed < 90.f || now < g_step_next ) )
			return;

		g_step_next = now + ( ladder ? 0.35f : speed < 220.f ? 0.4f : 0.3f );
		footstep( pawn, landed );
	}

	/* tier1 MurmurHash2, GameEventKeySymbol_t seed */
	std::uint32_t murmur2( const char* text, const std::uint32_t seed )
	{
		constexpr std::uint32_t m = 0x5bd1e995;
		std::uint32_t length      = static_cast< std::uint32_t >( std::strlen( text ) );
		std::uint32_t h           = seed ^ length;
		const auto* data          = reinterpret_cast< const unsigned char* >( text );
		while ( length >= 4 ) {
			std::uint32_t k = 0;
			std::memcpy( &k, data, 4 );
			k *= m;
			k ^= k >> 24;
			k *= m;
			h *= m;
			h ^= k;
			data += 4;
			length -= 4;
		}
		switch ( length ) {
		case 3: h ^= static_cast< std::uint32_t >( data[ 2 ] ) << 16; [[fallthrough]];
		case 2: h ^= static_cast< std::uint32_t >( data[ 1 ] ) << 8; [[fallthrough]];
		case 1:
			h ^= data[ 0 ];
			h *= m;
		}
		h ^= h >> 13;
		h *= m;
		h ^= h >> 15;
		return h;
	}

	struct event_key_t {
		std::uint32_t m_hash, m_pad;
		const char* m_name;
	};

	/* KeyValues3 SetType ( tier0 0x1802150b0 ) -> LoadKV3 text ( tier0 export ) -> CMaterialSystem2 vtable[29] CreateMaterial ( 0x18003af00 ):
	   ( this unused, CMaterial2*** out, name, kv, flags 0, bool 1 ); *out = handle, *handle = CMaterial2* */
	void** seh_create( const chain_t* c, void* kv, const char* kv3, const char* name )
	{
		/* generic text kv3 format guid 7412167c-06e9-4698-aff2-e63eb59037e7 */
		const kv3_id_t id{ "generic", 0x41B818518343427Eull, 0xB5F447C23C0CDF8Cull };
		__try {
			c->m_set_type( kv, 1u, 6u );
			if ( !c->m_load_kv3( kv, nullptr, kv3, &id, "", 0u ) )
				return nullptr;
			void** handle = nullptr;
			reinterpret_cast< fn_create_t >( ( *static_cast< void*** >( c->m_material_system ) )[ 29 ] )( c->m_material_system, &handle, name, kv, 0u, 1u );
			return handle && n_materials::sane( reinterpret_cast< std::uintptr_t >( handle ) ) ? handle : nullptr;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return nullptr;
		}
	}

	void** seh_find( const chain_t* c, const char* vmat )
	{
		__try {
			void** handle = nullptr;
			reinterpret_cast< fn_find_t >( ( *static_cast< void*** >( c->m_material_system ) )[ 14 ] )( c->m_material_system, &handle, vmat );
			return handle && n_materials::sane( reinterpret_cast< std::uintptr_t >( handle ) ) ? handle : nullptr;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return nullptr;
		}
	}

	bool seh_precache( const chain_t* c, const char* path, const std::uint32_t type )
	{
		__try {
			resource_name_t name{ };
			c->m_init_name( &name, path );
			name.m_type = type;
			reinterpret_cast< fn_precache_t >( ( *static_cast< void*** >( c->m_resource_system ) )[ 41 ] )( c->m_resource_system, &name, "" );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}
}

/* ---- shared helpers ---- */

bool n_materials::sane( const std::uintptr_t p ) { return p > 0x10000 && p < 0x00007FF000000000ull; }

const char* n_materials::material_name( void* material )
{
	/* CMaterial2 vtable[0] = GetName ( materialsystem2 0x18000b350 ) */
	__try {
		return ( *static_cast< const char* ( *** )( void* ) >( material ) )[ 0 ]( material );
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		return nullptr;
	}
}

float n_materials::now( )
{
	static const auto start = std::chrono::steady_clock::now( );
	return std::chrono::duration< float >( std::chrono::steady_clock::now( ) - start ).count( );
}

C_CSPlayerPawn* n_materials::local_pawn( )
{
	if ( !Interfaces::pEngineClient || !Interfaces::pEngineClient->IsInGame( ) )
		return nullptr;
	return C_CSPlayerPawn::GetLocalPlayer( );
}

const char* n_materials::class_name( C_BaseEntity* entity )
{
	__try {
		CSchemaClassBinding* binding = entity ? entity->GetSchemaClassBinding( ) : nullptr;
		return binding ? binding->szName : nullptr;
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		return nullptr;
	}
}

int n_materials::event_int( void* event, const char* key )
{
	const event_key_t k{ murmur2( key, 0x31415926 ), 0u, key };
	__try {
		return reinterpret_cast< int( __fastcall* )( void*, const event_key_t*, int ) >( ( *static_cast< void*** >( event ) )[ 7 ] )( event, &k, -1 );
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		return -1;
	}
}

/* CGameEvent vtable[9] GetFloat: default in xmm2, result in xmm0 */
float n_materials::event_float( void* event, const char* key )
{
	const event_key_t k{ murmur2( key, 0x31415926 ), 0u, key };
	__try {
		return reinterpret_cast< float( __fastcall* )( void*, const event_key_t*, float ) >( ( *static_cast< void*** >( event ) )[ 9 ] )( event, &k, 0.f );
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		return 0.f;
	}
}

/* event userid = player slot = controller entindex - 1 */
int n_materials::local_slot( )
{
	auto* controller = reinterpret_cast< C_BaseEntity* >( CCSPlayerController::GetLocalPlayer( ) );
	return controller ? EntitySystem::GetEntityIndex( controller ) - 1 : -1;
}

void* n_materials::handle_material( void** handle )
{
	if ( !handle )
		return nullptr;
	__try {
		void* material = *handle;
		return sane( reinterpret_cast< std::uintptr_t >( material ) ) ? material : nullptr;
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		return nullptr;
	}
}

void** n_materials::create_material( const char* name, const char* kv3 )
{
	if ( const auto it = g_created.find( name ); it != g_created.end( ) )
		return it->second;

	chain_t& c     = chain( );
	void** handle  = nullptr;
	if ( c.m_ok ) {
		auto storage = std::make_unique< std::uint8_t[] >( 0x100 );
		std::memset( storage.get( ), 0, 0x100 );
		handle = seh_create( &c, storage.get( ), kv3, name );
		g_kv_storage.push_back( std::move( storage ) );
	}
	void* material  = handle_material( handle );
	const char* got = material ? material_name( material ) : nullptr;
	MESSAGE_INFO( "[f_materials] create %s -> handle %p material %p ( %s )", name, static_cast< void* >( handle ), material, got ? got : "-" );
	g_created[ name ] = handle;
	return handle;
}

/* CMaterialSystem2 vtable[14] FindOrCreateFromResource ( materialsystem2 0x180037280: 'vmat' name -> resource system [79] load ).
   handle lives until level shutdown only ( g_loaded cleared there ): the next map frees + reuses the slot */
void** n_materials::load_material( const char* vmat )
{
	if ( const auto it = g_loaded.find( vmat ); it != g_loaded.end( ) )
		return it->second;

	chain_t& c           = chain( );
	void** const handle  = c.m_ok ? seh_find( &c, vmat ) : nullptr;
	void* material       = handle_material( handle );
	const char* got      = material ? material_name( material ) : nullptr;
	/* a vmat not resident yet resolves to the error material ( log 12-05: pbr_reflectivity_50b / snow_mix_2 -> materials/error.vmat,
	   white_1 already loaded by the map -> fine ): not cached, the caller precaches and asks again later */
	const bool error = got && std::strstr( got, "materials/error" );
	static int s_logged = 0;
	if ( !error || s_logged++ < 8 )
		MESSAGE_INFO( "[f_materials] load %s -> handle %p material %p ( %s )", vmat, static_cast< void* >( handle ), material, got ? got : "-" );
	if ( error )
		return nullptr;
	g_loaded[ vmat ] = handle;
	return handle;
}

/* CResourceSystem vtable[41] PrecacheResource ( resourcesystem 0x180016b20 ), name built like the game ( client 0x18197e020 ) */
bool n_materials::precache( const char* path, const std::uint32_t type )
{
	if ( !path || !*path || g_precached.count( path ) )
		return true;

	chain_t& c = chain( );
	if ( !c.m_resource_system || !c.m_init_name )
		return false;

	const bool ok = seh_precache( &c, path, type );
	g_precached.insert( path );
	MESSAGE_INFO( "[f_materials] precache %s %s", path, ok ? "ok" : "FAULT" );
	return ok;
}

void* n_materials::particle_manager( )
{
	chain_t& c = chain( );
	if ( !c.m_particle_global )
		return nullptr;
	void* manager = *c.m_particle_global;
	return sane( reinterpret_cast< std::uintptr_t >( manager ) ) ? manager : nullptr;
}

int n_materials::particle_create( const char* vpcf )
{
	chain_t& c    = chain( );
	void* manager = particle_manager( );
	if ( !vpcf || !manager || !c.m_particle || !c.m_point )
		return -1;
	precache( vpcf, 'fcpv' );
	const Vector3D origin{ };
	return seh_particle( &c, manager, vpcf, &origin );
}

void n_materials::particle_point( const int effect, const int point, const Vector3D& at )
{
	chain_t& c    = chain( );
	void* manager = particle_manager( );
	if ( effect == -1 || !manager || !c.m_point )
		return;
	__try {
		c.m_point( manager, effect, point, &at, 0 );
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
	}
}

bool n_materials::particle_entity( const int effect, const int point, C_BaseEntity* entity )
{
	chain_t& c    = chain( );
	void* manager = particle_manager( );
	if ( effect == -1 || !manager || !entity || !c.m_point_entity )
		return false;
	const Vector3D offset{ };
	__try {
		/* attach 1 = PATTACH_ABSORIGIN_FOLLOW ( 8 = world, CreateEffect ) */
		return c.m_point_entity( manager, effect, point, entity, 1, nullptr, &offset, false, 0 );
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		return false;
	}
}

void n_materials::particle_destroy( const int effect )
{
	chain_t& c    = chain( );
	void* manager = particle_manager( );
	if ( effect == -1 || !manager || !c.m_destroy )
		return;
	__try {
		c.m_destroy( manager, effect, false, false );
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
	}
}

/* ---- menu stubs owned here ---- */

int n_old_mods::impl_t::count( ) { return k_max_packs; }

const char* n_old_mods::impl_t::label( const int pack )
{
	static constexpr const char* k_labels[ k_max_packs ] = { "player models", "sounds", "ranks", "misc", "inventory inspect" };
	return k_labels[ std::clamp( pack, 0, k_max_packs - 1 ) ];
}

/* csgo packs are source 1 content ( mdl / vtf / wav ): cs2 never downloads or mounts them, nothing is in flight */
float n_old_mods::impl_t::progress( int ) const { return 0.f; }

/* ---- module ---- */

void f_materials::setup( )
{
	n_materials::now( );
	HooksManager::CreateHook( "ShouldDrawCrosshair", "client.dll",
	                          "48 89 5C 24 08 57 48 83 EC 20 48 8B D9 E8 ? ? ? ? 48 85 C0 0F 84 ? ? ? ? 48 8B 05 ? ? ? ? 80 78 58 00", false,
	                          &o_should_draw, reinterpret_cast< void* >( hk_should_draw ) );
	HooksManager::CreateHook( "BuildRagdoll", "client.dll",
	                          "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 30 48 83 B9 ? ? ? ? 00 49 8B E9 49 8B F8 8B F2 48 8B D9 0F 85", false,
	                          &o_build_ragdoll, reinterpret_cast< void* >( hk_build_ragdoll ) );
	n_materials::textures_setup( );
	n_materials::sheen_setup( );
	n_shot_ghost::setup( );
}

/* unload thread: the game thread puts everything back ( on_frame_stage sees m_unloading ), wait for it */
void f_materials::shutdown( )
{
	for ( int i = 0; i < 50 && !g_restored.load( ); i++ )
		std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) );
}

void f_materials::on_frame_stage( const int stage )
{
	if ( g_ctx.m_unloading ) {
		if ( !g_restored ) {
			unlisten( );
			g_fullbright.apply( false, 0.0 );
			g_force_crosshair = false;
			smoke_frame( true );
			n_materials::textures_frame( true );
			n_materials::sheen_frame( true );
			n_materials::chams_frame( true );
			g_restored = true;
		}
		return;
	}

	if ( stage == 6 )
		n_shot_ghost::objects( );
	/* the rest once a frame ( like f_world fog ) */
	if ( stage != 7 )
		return;

	chain( );
	if ( n_materials::local_pawn( ) )
		listen( );

	g_fullbright.apply( GET_VARIABLE( g_variables.m_fullbright, bool ), 1.0 );
	/* csgo force crosshair: game crosshair on snipers while unscoped ( set while scoped it draws over the scope ) */
	{
		static const std::uint32_t scoped_offset = SchemaManager::GetOffset( "C_CSPlayerPawn", "m_bIsScoped" );
		C_CSPlayerPawn* pawn = n_materials::local_pawn( );
		const bool scoped    = pawn && scoped_offset && *reinterpret_cast< bool* >( reinterpret_cast< std::uintptr_t >( pawn ) + scoped_offset );
		g_force_crosshair = GET_VARIABLE( g_variables.m_force_crosshair, bool ) && pawn && pawn->IsEntityAlive( ) && !scoped;
	}

	smoke_frame( true );
	footstep_frame( );
	n_materials::textures_frame( false );
	n_materials::sheen_frame( false );
	n_materials::chams_frame( false );
}

void f_materials::on_override_view( CViewSetup* ) { }
void f_materials::on_paint( ) { }
void f_materials::on_render( ImDrawList* ) { }
void f_materials::on_create_move( CUserCmd* ) { }

void f_materials::on_event( void* event, const char* name )
{
	if ( !g_ctx.m_unloading && event && name && std::strcmp( name, "player_hurt" ) == 0 )
		n_shot_ghost::on_hurt( event );
}

void f_materials::on_level_init( const char* ) { }

void f_materials::on_level_shutdown( )
{
	n_shot_ghost::reset( );
	g_smokes.clear( );
	n_materials::textures_level_shutdown( );
	g_loaded.clear( );
	g_precached.clear( );
}
