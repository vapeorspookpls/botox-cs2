#include "vp_surface.h"
#include "world_internal.h"
#include "../materials/materials.h"
#include "vp_surface_source.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

/* Mori world_port.cpp ( frosting hook ), donor Features_World_World.cpp.inc ( Wetness_t ), donor map_surface_effects.inc ( wireframe ).
   client.dll / scenesystem.dll build 0x6B04B843 = the build Mori's notes were taken on */
namespace
{
	namespace src          = n_vp_surface::src;
	using draw_primitive_t = n_materials::draw_primitive_t;

	struct cfg_t {
		std::atomic< bool > m_in_game{ false }, m_wet{ false }, m_frost{ false }, m_frost_indoors{ false }, m_wire{ false };
		std::atomic< float > m_wet_coverage{ 4.f }, m_wet_speed{ 1.f }, m_frost_amount{ 1.f };
		std::atomic< std::uint32_t > m_wire_rgba{ 0 };
	};
	cfg_t g_cfg{ };
	bool g_unloaded = false;

	/* ---- model wetness: client UpdateShaderParam 0x18016a960 ( Mori pattern, 1 hit; velocity set_shader_param call site resolves to it ) ---- */

	/* murmur2 lowercase, seed 0x31415926 ( = velocity shader_hash constants ) */
	constexpr std::uint32_t k_rain_exposure_to_sky = 0x374C1B3C, k_rain_timer = 0x2DBEE393, k_rain_wetness = 0x0F592812;
	std::atomic< bool > g_logged_wet{ false };


	/* ---- model frosting: client 0x180c95210 ( state, entity, float* position ). state[ 0 ] / [ 1 ] = frost amounts the original writes,
	   +0x1c position-valid byte, +0x1d cleared by the original's state reset ( movups +0x10 from a zeroed stack block ) = our forced flag ---- */

	using fn_frost_t   = void( __fastcall* )( void*, void*, float* );
	fn_frost_t o_frost = nullptr;
	std::atomic< bool > g_logged_frost{ false };

	void __fastcall hk_frost( void* state, void* entity, float* position )
	{
		if ( !state )
			return;
		/* keep indoors off = amphs natural frost: the original grows / melts it, world frost switched on in frost_world_frame.
		   +0x1d mark: 1 = forced by us, 2 = grown in natural mode. a mark whose mode is gone = one zeroing pass ( the original returns early
		   once world frost is back off, it would never clear it ) */
		const bool frost    = !g_ctx.m_unloading && g_cfg.m_frost.load( std::memory_order_relaxed );
		const bool indoors  = g_cfg.m_frost_indoors.load( std::memory_order_relaxed );
		const bool forcing  = frost && indoors;
		const bool natural  = frost && !indoors;
		auto* values        = static_cast< float* >( state );
		unsigned char& forced = static_cast< unsigned char* >( state )[ 0x1D ];
		if ( ( forced == 1 && !forcing ) || ( forced == 2 && !natural ) ) {
			std::fill_n( values, 4, 0.f );
			forced = 0;
		}
		o_frost( state, entity, position );
		if ( forcing ) {
			values[ 0 ] = values[ 1 ] = g_cfg.m_frost_amount.load( std::memory_order_relaxed );
			forced                    = 1;
			if ( !g_logged_frost.exchange( true ) )
				MESSAGE_INFO( "[vp_surface] frosting: first forced state %p", state );
		} else if ( natural )
			forced = 2;
	}

	/* ---- map wireframe ---- */

	/* CMaterial2 vtable[4] ( materialsystem2 0x18000a100: byte +0xb & 1 ) = IsLoaded. -1 = fault */
	int seh_loaded( void* material )
	{
		__try {
			return reinterpret_cast< bool( __fastcall* )( void* ) >( ( *static_cast< void*** >( material ) )[ 4 ] )( material ) ? 1 : 0;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return -1;
		}
	}

	struct surface_material_t {
		void** m_handle  = nullptr;
		void* m_material = nullptr;
		std::string m_name;
		ULONGLONG m_created = 0;
		bool m_failed       = false;
	};

	struct snapshot_t {
		std::string m_map;
		std::set< std::string, std::less<> > m_opaque_world;
		void* m_wireframe = nullptr;
	};

	std::atomic< std::shared_ptr< const snapshot_t > > g_snapshot{ std::make_shared< const snapshot_t >( ) };
	std::atomic< std::shared_ptr< const std::string > > g_status{ std::make_shared< const std::string >( "Surface effects off" ) };

	/* game thread only */
	std::unique_ptr< src::Preparation > g_preparation;
	/* game thread vs unload thread ( n_vp_surface::shutdown ): worker must die before FreeLibrary, never in a static dtor */
	std::mutex g_prep_mutex;
	bool g_prep_closed = false;
	/* map|material -> opaque world surface */
	std::map< std::string, bool, std::less<> > g_opaque;
	surface_material_t g_wire{ };
	bool g_wire_attempted = false, g_native_failed = false, g_logged_wire = false;
	std::string g_map;

	struct request_t {
		std::string m_key, m_name, m_map;
	};
	std::mutex g_requests_mutex;
	std::deque< request_t > g_requests;
	std::set< std::string > g_requested;

	std::atomic< bool > g_logged_draw{ false };
	std::uint32_t g_identity_offset = 0;

	std::filesystem::path csgo_dir( )
	{
		char path[ MAX_PATH ]{ };
		const HMODULE client = GetModuleHandleA( "client.dll" );
		if ( !client || !GetModuleFileNameA( client, path, MAX_PATH ) )
			return { };
		/* game\csgo\bin\win64\client.dll */
		return std::filesystem::path( path ).parent_path( ).parent_path( ).parent_path( );
	}

	/* null / error / fallback resources leave the original draw untouched */
	bool refresh_surface_material( surface_material_t* entry )
	{
		void* const material = n_materials::handle_material( entry->m_handle );
		const char* name     = material ? n_materials::material_name( material ) : nullptr;
		entry->m_material    = nullptr;
		if ( !name || entry->m_name != name )
			return true;
		const int loaded = seh_loaded( material );
		if ( loaded < 0 )
			return false;
		entry->m_material = loaded ? material : nullptr;
		return true;
	}

	enum class owner_t { map, excluded };

	bool seh_owner_handle( void* object, std::uint32_t& handle )
	{
		__try {
			handle = *reinterpret_cast< std::uint32_t* >( static_cast< std::uint8_t* >( object ) + 0xC0 );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	/* entity at the handle's index whose CEntityIdentity +0x10 handle is the same one ( serial checked, Mori native::valid ) */
	C_BaseEntity* seh_owner_entity( const std::uint32_t handle )
	{
		__try {
			C_BaseEntity* entity = EntitySystem::GetEntityByIndex( static_cast< int >( handle & 0x7fff ) );
			if ( !entity || !g_identity_offset )
				return nullptr;
			const auto identity = *reinterpret_cast< std::uintptr_t* >( reinterpret_cast< std::uintptr_t >( entity ) + g_identity_offset );
			if ( !n_materials::sane( identity ) || *reinterpret_cast< std::uint32_t* >( identity + 0x10 ) != handle )
				return nullptr;
			return entity;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return nullptr;
		}
	}

	owner_t surface_owner( const draw_primitive_t& primitive )
	{
		if ( !primitive.m_scene_object )
			return owner_t::map;
		std::uint32_t handle = 0;
		if ( !seh_owner_handle( primitive.m_scene_object, handle ) )
			return owner_t::excluded;
		/* zero and the invalid handle are the two ownerless encodings */
		if ( !handle || handle == 0xFFFFFFFFu )
			return owner_t::map;
		C_BaseEntity* const entity = seh_owner_entity( handle );
		const char* name           = entity ? n_materials::class_name( entity ) : nullptr;
		if ( !name || strnlen( name, 96 ) >= 95 )
			return owner_t::excluded;
		constexpr std::string_view props[]{ "C_PhysicsProp", "C_PhysicsPropMultiplayer", "C_DynamicProp", "C_BasePropDoor", "C_PropDoorRotating", "C_BreakableProp" };
		return std::find( std::begin( props ), std::end( props ), std::string_view( name ) ) != std::end( props ) ? owner_t::map : owner_t::excluded;
	}

	/* empty = keeps its plain draw only */
	std::string surface_name( const draw_primitive_t& primitive )
	{
		const char* raw = primitive.m_material ? n_materials::material_name( primitive.m_material ) : nullptr;
		if ( !raw || surface_owner( primitive ) == owner_t::excluded )
			return { };
		auto normalized = src::normalize( std::string_view( raw, strnlen( raw, 1025 ) ) );
		return src::eligible_material( normalized, false ) || src::eligible_prop_material( normalized ) ? normalized : std::string{ };
	}

	void request_surface( const std::string& map, const std::string& name )
	{
		const auto key = map + "|" + name;
		std::scoped_lock lock( g_requests_mutex );
		if ( g_requested.size( ) >= src::material_limit || !g_requested.insert( key ).second )
			return;
		g_requests.push_back( { key, name, map } );
	}

	/* own only the fields changed for this draw; the destructor puts them back. no engine material edited in place */
	class primitive_restore_t
	{
		struct saved_t {
			draw_primitive_t* m_primitive;
			void* m_material;
			void* m_material2;
			std::uint8_t m_rgba[ 4 ];
		};
		std::vector< saved_t > m_saved;

	public:
		explicit primitive_restore_t( const std::size_t capacity ) { m_saved.reserve( capacity ); }
		primitive_restore_t( const primitive_restore_t& ) = delete;
		void replace( draw_primitive_t& primitive, void* material, const std::uint32_t* rgba = nullptr )
		{
			if ( !material )
				return;
			saved_t& s    = m_saved.emplace_back( );
			s.m_primitive = &primitive;
			s.m_material  = primitive.m_material;
			s.m_material2 = primitive.m_material2;
			std::memcpy( s.m_rgba, primitive.m_rgba, 4 );
			primitive.m_material = primitive.m_material2 = material;
			if ( rgba )
				std::memcpy( primitive.m_rgba, rgba, 4 );
		}
		~primitive_restore_t( )
		{
			for ( auto& s : m_saved ) {
				s.m_primitive->m_material  = s.m_material;
				s.m_primitive->m_material2 = s.m_material2;
				std::memcpy( s.m_primitive->m_rgba, s.m_rgba, 4 );
			}
		}
	};

	/* donor map_surface_frame: game thread, bounded native work per frame */
	void surface_frame( const bool wireframe, const std::string_view map_name )
	{
		const auto map  = src::normalize( map_name );
		auto published  = std::make_shared< snapshot_t >( );
		published->m_map = map;
		if ( !wireframe || map.empty( ) ) {
			g_snapshot.store( std::move( published ) );
			g_status.store( std::make_shared< const std::string >( wireframe ? "Surface effects: waiting for map" : "Surface effects off" ) );
			return;
		}
		if ( g_native_failed ) {
			g_snapshot.store( std::move( published ) );
			g_status.store( std::make_shared< const std::string >( "Native surface materials unavailable" ) );
			return;
		}
		if ( !g_wire_attempted ) {
			g_wire_attempted = true;
			g_wire.m_name    = "materials/botox/vp_surface_wire.vmat";
			/* F_WIREFRAME / CsgoForward come from the installed tools_wireframe shader; depth test stays on */
			constexpr auto source = R"kv(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
 shader = "tools_wireframe.vfx"
 F_WIREFRAME = 1
 F_NO_ZTEST = 0
 F_NO_CULLING = 0
 g_bIgnoreTintAlpha = 0
 g_OverrideColorFactor = 0.0
 g_vOverrideColor = [1, 1, 1, 1]
}
)kv";
			g_wire.m_created = GetTickCount64( );
			g_wire.m_handle  = n_materials::create_material( g_wire.m_name.c_str( ), source );
			if ( !g_wire.m_handle ) {
				g_wire.m_failed = true;
				MESSAGE_ERROR( "[vp_surface] wireframe material create failed" );
			}
		}
		if ( !g_wire.m_failed ) {
			if ( !refresh_surface_material( &g_wire ) )
				g_native_failed = true;
			if ( g_wire.m_material ) {
				published->m_wireframe = g_wire.m_material;
				if ( !g_logged_wire ) {
					g_logged_wire = true;
					MESSAGE_INFO( "[vp_surface] wireframe material ready %p", g_wire.m_material );
				}
			} else if ( GetTickCount64( ) - g_wire.m_created > 5000 ) {
				g_wire.m_failed = true;
				MESSAGE_ERROR( "[vp_surface] wireframe material never loaded ( 5 s )" );
			}
		}

		decltype( g_preparation->take_ready( 2 ) ) ready;
		{
			std::scoped_lock prep( g_prep_mutex );
			if ( g_prep_closed )
				return;
			if ( !g_preparation ) {
				g_preparation = std::make_unique< src::Preparation >( csgo_dir( ) );
				MESSAGE_INFO( "[vp_surface] archive worker started ( %s )", csgo_dir( ).string( ).c_str( ) );
			}
			std::deque< request_t > requests;
			{
				std::scoped_lock lock( g_requests_mutex );
				requests.swap( g_requests );
			}
			for ( auto& request : requests )
				g_preparation->request( request.m_key, request.m_name, request.m_map );
			ready = g_preparation->take_ready( 2 );
		}
		for ( const auto& definition : ready )
			g_opaque[ definition.key ] = definition.opaque_world;
		for ( const auto& [ key, opaque ] : g_opaque )
			if ( opaque && key.starts_with( map + "|" ) )
				published->m_opaque_world.insert( key.substr( map.size( ) + 1 ) );

		std::string status = published->m_wireframe && !published->m_opaque_world.empty( )
		                         ? "Mesh wireframe ready (" + std::to_string( published->m_opaque_world.size( ) ) + " materials)"
		                         : g_wire.m_failed ? "Mesh wireframe unavailable"
		                                           : "Mesh wireframe preparing supported surfaces";
		{
			std::scoped_lock lock( g_requests_mutex );
			if ( g_requested.size( ) >= src::material_limit )
				status += " | Material cache limit reached";
		}
		g_snapshot.store( std::move( published ) );
		g_status.store( std::make_shared< const std::string >( std::move( status ) ) );
	}

	/* ---- amphs frost.cpp natural mode. the frost update ( 0x180c95210 ) returns early unless WorldRendererMgr IsFrostEnabled( world ) ( vt 0x1d0 );
	   CMapInfo spawn calls SetFrostEnabled( world, m_bFrostEnabled ) ( vt 0x1c8 ) at client 0x180d2e3b5: +0x3 rel32 -> &mgr, +0x22 rel32 -> &resolver,
	   +0x27 rel32 -> resolve( resolver, identity +0x38 ) = world. game thread only ---- */
	constexpr const char* k_frost_world_pattern =
		"48 8B 05 ? ? ? ? 48 8B 56 10 0F B6 9E ? ? ? ? 48 8B 08 8B 52 38 48 8B B9 C8 01 00 00 48 8B 0D ? ? ? ? E8 ? ? ? ? 48 8B 0D ? ? ? ? 44 0F B6 C3 48 8B D0 FF D7";
	constexpr std::size_t k_set_frost = 0x1C8, k_is_frost = 0x1D0, k_identity_group = 0x38;

	struct frost_world_t {
		bool m_tried = false, m_ok = false;
		std::uintptr_t m_mgr_slot = 0, m_resolver_slot = 0, m_resolve = 0;
		std::uintptr_t m_world = 0;
		bool m_default = false, m_applied = false, m_logged_fail = false;
	} g_frost_world{ };

	std::uintptr_t rip_target( const std::uintptr_t disp_at, const std::uintptr_t next ) { return next + *reinterpret_cast< const std::int32_t* >( disp_at ); }

	bool frost_world_api( )
	{
		if ( g_frost_world.m_tried )
			return g_frost_world.m_ok;
		g_frost_world.m_tried   = true;
		const auto site         = reinterpret_cast< std::uintptr_t >( Utils::Memory::SignatureScan( "client.dll", k_frost_world_pattern ) );
		if ( site ) {
			g_frost_world.m_mgr_slot      = rip_target( site + 0x03, site + 0x07 );
			g_frost_world.m_resolver_slot = rip_target( site + 0x22, site + 0x26 );
			g_frost_world.m_resolve       = rip_target( site + 0x27, site + 0x2B );
		}
		g_frost_world.m_ok = site && g_identity_offset;
		MESSAGE_INFO( "[vp_surface] frost natural: world api site %p mgr %p resolver %p resolve %p identity 0x%x%s", reinterpret_cast< void* >( site ),
		              reinterpret_cast< void* >( g_frost_world.m_mgr_slot ), reinterpret_cast< void* >( g_frost_world.m_resolver_slot ),
		              reinterpret_cast< void* >( g_frost_world.m_resolve ), g_identity_offset, g_frost_world.m_ok ? "" : " UNAVAILABLE" );
		return g_frost_world.m_ok;
	}

	/* 0 = no world / fault */
	std::uintptr_t seh_current_world( const std::uintptr_t pawn )
	{
		__try {
			const auto identity = *reinterpret_cast< std::uintptr_t* >( pawn + g_identity_offset );
			const auto resolver = *reinterpret_cast< std::uintptr_t* >( g_frost_world.m_resolver_slot );
			if ( !identity || !resolver )
				return 0;
			const int group = *reinterpret_cast< int* >( identity + k_identity_group );
			return reinterpret_cast< std::uintptr_t( __fastcall* )( std::uintptr_t, int ) >( g_frost_world.m_resolve )( resolver, group );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return 0;
		}
	}

	/* is: out = IsFrostEnabled( world ); set: SetFrostEnabled( world, value ). false = fault / no manager */
	bool seh_world_frost( const std::uintptr_t world, const bool set, bool& value )
	{
		__try {
			const auto mgr = *reinterpret_cast< std::uintptr_t* >( g_frost_world.m_mgr_slot );
			if ( !mgr )
				return false;
			const auto vtable = *reinterpret_cast< std::uintptr_t* >( mgr );
			if ( set )
				reinterpret_cast< void( __fastcall* )( std::uintptr_t, std::uintptr_t, bool ) >( *reinterpret_cast< std::uintptr_t* >( vtable + k_set_frost ) )( mgr, world, value );
			else
				value = reinterpret_cast< bool( __fastcall* )( std::uintptr_t, std::uintptr_t ) >( *reinterpret_cast< std::uintptr_t* >( vtable + k_is_frost ) )( mgr, world );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	std::uintptr_t current_world( )
	{
		C_CSPlayerPawn* const pawn = n_world::local_pawn( );
		return pawn && frost_world_api( ) ? seh_current_world( reinterpret_cast< std::uintptr_t >( pawn ) ) : 0;
	}

	/* map default back, only while that world is still the live one */
	void frost_world_release( )
	{
		if ( !g_frost_world.m_applied )
			return;
		g_frost_world.m_applied = false;
		bool off                = false;
		if ( !g_frost_world.m_default && g_frost_world.m_world && current_world( ) == g_frost_world.m_world )
			seh_world_frost( g_frost_world.m_world, true, off );
		MESSAGE_INFO( "[vp_surface] frost natural: off, map default %d back", g_frost_world.m_default ? 1 : 0 );
	}

	/* every frame stage 7: CMapInfo respawn ( round / reload ) writes the map default again */
	void frost_world_frame( )
	{
		if ( !g_cfg.m_frost || g_cfg.m_frost_indoors || !g_cfg.m_in_game ) {
			frost_world_release( );
			return;
		}
		const std::uintptr_t world = current_world( );
		bool enabled               = false;
		if ( !world || !seh_world_frost( world, false, enabled ) ) {
			if ( !g_frost_world.m_logged_fail && g_frost_world.m_tried ) {
				g_frost_world.m_logged_fail = true;
				MESSAGE_INFO( "[vp_surface] frost natural: no world / IsFrostEnabled FAILED ( world %p )", reinterpret_cast< void* >( world ) );
			}
			return;
		}
		if ( world != g_frost_world.m_world || !g_frost_world.m_applied ) {
			g_frost_world.m_world   = world;
			g_frost_world.m_default = enabled;
			g_frost_world.m_applied = true;
			MESSAGE_INFO( "[vp_surface] frost natural: world %p map default %d -> on", reinterpret_cast< void* >( world ), enabled ? 1 : 0 );
		}
		bool on = true;
		if ( !enabled )
			seh_world_frost( world, true, on );
	}

	/* requests + worker reset; the wire material stays resident ( botox create_material never releases ) */
	void surface_reset( )
	{
		g_snapshot.store( std::make_shared< const snapshot_t >( ) );
		{
			std::scoped_lock prep( g_prep_mutex );
			g_preparation.reset( );
		}
		{
			std::scoped_lock lock( g_requests_mutex );
			g_requests.clear( );
			g_requested.clear( );
		}
	}

	void snapshot_vars( )
	{
		const auto finite = []( const float value, const float fallback ) { return std::isfinite( value ) ? value : fallback; };
		g_cfg.m_in_game      = n_world::local_pawn( ) != nullptr;
		g_cfg.m_wet          = GET_VARIABLE( g_variables.m_model_wetness, bool );
		g_cfg.m_wet_coverage = std::clamp( finite( GET_VARIABLE( g_variables.m_model_wetness_coverage, float ), 4.f ), 0.f, 4.f );
		g_cfg.m_wet_speed    = std::clamp( finite( GET_VARIABLE( g_variables.m_model_wetness_speed, float ), 1.f ), 0.f, 10.f );
		g_cfg.m_frost        = GET_VARIABLE( g_variables.m_model_frosting, bool );
		g_cfg.m_frost_indoors = GET_VARIABLE( g_variables.m_vp_rain_frost_indoors, bool );
		g_cfg.m_frost_amount = std::clamp( finite( GET_VARIABLE( g_variables.m_model_frosting_amount, float ), 1.f ), 0.f, 1.f );
		g_cfg.m_wire         = GET_VARIABLE( g_variables.m_world_wireframe, bool );
		const c_color color  = GET_VARIABLE( g_variables.m_world_wireframe_color, c_color );
		g_cfg.m_wire_rgba    = static_cast< std::uint32_t >( color[ 0 ] ) | static_cast< std::uint32_t >( color[ 1 ] ) << 8 |
		                    static_cast< std::uint32_t >( color[ 2 ] ) << 16 | static_cast< std::uint32_t >( color[ 3 ] ) << 24;
	}
}

void n_vp_surface::setup( )
{
	g_identity_offset = SchemaManager::GetOffset( "CEntityInstance", "m_pEntity" );
	const bool frost = HooksManager::CreateHook( "ModelFrostUpdate", "client.dll",
	                                             "40 55 57 41 ? 41 57 48 8D 6C 24 ? 48 81 EC D8 00 00 00 ? 8B ? ? 8B ? 48 8B 52 10 48 8B F9 8B 42 30 0F BA E0 0B", false,
	                                             &o_frost, reinterpret_cast< void* >( hk_frost ) );
	MESSAGE_INFO( "[vp_surface] setup: wetness via [vp_world] UpdateShaderParam ( see its setup line ), frosting hook %d, identity offset 0x%x", frost ? 1 : 0, g_identity_offset );
}

void n_vp_surface::on_frame_stage( const int stage )
{
	if ( g_ctx.m_unloading ) {
		if ( g_unloaded )
			return;
		g_unloaded = true;
		frost_world_release( );
		g_cfg.m_wet = g_cfg.m_frost = g_cfg.m_wire = false;
		surface_reset( );
		g_status.store( std::make_shared< const std::string >( "Surface effects off" ) );
		return;
	}
	snapshot_vars( );
	if ( stage == 7 )
		frost_world_frame( );
	if ( stage == 7 )
		surface_frame( g_cfg.m_wire, g_cfg.m_in_game ? g_map : std::string{ } );
}

void n_vp_surface::shutdown( )
{
	std::unique_ptr< src::Preparation > worker;
	{
		std::scoped_lock prep( g_prep_mutex );
		g_prep_closed = true;
		worker.swap( g_preparation );
	}
	worker.reset( );
}

void n_vp_surface::on_level_init( const char* map ) { g_map = map ? map : ""; }

void n_vp_surface::on_level_shutdown( )
{
	g_map.clear( );
	/* the world dies with the map ( CMapInfo teardown sets its own frost ): forget it, never call into it */
	g_frost_world.m_applied = false;
	g_frost_world.m_world   = 0;
	surface_reset( );
}

void n_vp_surface::on_shader_param( const std::uint32_t hash, float* value )
{
	if ( !g_cfg.m_wet.load( std::memory_order_relaxed ) || !g_cfg.m_in_game.load( std::memory_order_relaxed ) )
		return;
	float write = 0.f;
	if ( hash == k_rain_exposure_to_sky )
		write = 1.f;
	else if ( hash == k_rain_timer )
		write = n_world::now( ) * g_cfg.m_wet_speed.load( std::memory_order_relaxed );
	else if ( hash == k_rain_wetness )
		write = g_cfg.m_wet_coverage.load( std::memory_order_relaxed );
	else
		return;
	for ( int i = 0; i < 4; i++ )
		value[ i ] = write;
	if ( !g_logged_wet.exchange( true ) )
		MESSAGE_INFO( "[vp_surface] wetness: first shader param write ( hash 0x%08x )", hash );
}

bool n_vp_surface::active( ) { return !g_ctx.m_unloading && g_cfg.m_wire.load( std::memory_order_relaxed ); }

/* donor map_surface_draw */
void n_vp_surface::draw( void* data, const int count, const submit_t& submit )
{
	submit( data, count );
	auto* const list = static_cast< draw_primitive_t* >( data );
	if ( !active( ) || !list || count <= 0 || count > 16384 )
		return;
	const auto snapshot = g_snapshot.load( );
	if ( snapshot->m_map.empty( ) )
		return;
	std::vector< bool > wire( static_cast< std::size_t >( count ), false );
	std::size_t wire_count = 0;
	for ( int i = 0; i < count; ++i ) {
		const auto name = surface_name( list[ i ] );
		if ( name.empty( ) )
			continue;
		if ( !snapshot->m_opaque_world.contains( name ) )
			request_surface( snapshot->m_map, name );
		else if ( snapshot->m_wireframe ) {
			wire[ static_cast< std::size_t >( i ) ] = true;
			++wire_count;
		}
	}
	if ( !wire_count )
		return;
	if ( !g_logged_draw.exchange( true ) )
		MESSAGE_INFO( "[vp_surface] draw: first pass, %zu wire prims of %d", wire_count, count );
	/* Mori draws wire copies of the prims; here the same prims are re-drawn in place ( wire material + colour, put back after ) as runs
	   inside the caller's array, the shape remove decals already draws live. originals drew first, their depth occludes the edges */
	const std::uint32_t wire_rgba = g_cfg.m_wire_rgba.load( std::memory_order_relaxed );
	primitive_restore_t restore( wire_count );
	for ( int i = 0; i < count; ++i )
		if ( wire[ static_cast< std::size_t >( i ) ] )
			restore.replace( list[ i ], snapshot->m_wireframe, &wire_rgba );
	int start = -1;
	for ( int i = 0; i <= count; ++i ) {
		if ( i < count && wire[ static_cast< std::size_t >( i ) ] ) {
			if ( start < 0 )
				start = i;
		} else if ( start >= 0 ) {
			submit( &list[ start ], i - start );
			start = -1;
		}
	}
}

std::string n_vp_surface::status( ) { return *g_status.load( ); }
