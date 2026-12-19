#include "skins_econ.h"

#include "../../../valve/functions/entity_system.h"
#include "../materials/materials.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
	using n_skins_econ::valid_ptr;

	// menu "weapon" order; cs2 additions appended ( 31 zeus x27 ) so saved config indices stay
	constexpr std::uint16_t k_weapon_ids[] = { 61, 32, 4, 36, 3, 30, 63, 2, 1, 64, 10, 13, 16, 60, 7, 39, 8, 40,
		                                       9, 38, 11, 29, 14, 28, 27, 25, 35, 26, 23, 33, 34, 17, 19, 24, 31 };
	constexpr int k_weapon_count = static_cast< int >( std::size( k_weapon_ids ) );

	struct knife_t {
		std::uint16_t m_def;
		const char* m_model;
		const char* m_class; // items_game name = weapons.vdata m_szName = clip pick name of the hands graph
	};

	// menu "knife model" order, models = items_game model_player
	constexpr knife_t k_knives[] = {
		{ 0, nullptr, nullptr },
		{ 500, "weapons/models/knife/knife_bayonet/weapon_knife_bayonet.vmdl", "weapon_bayonet" },
		{ 508, "weapons/models/knife/knife_m9/weapon_knife_m9.vmdl", "weapon_knife_m9_bayonet" },
		{ 507, "weapons/models/knife/knife_karambit/weapon_knife_karambit.vmdl", "weapon_knife_karambit" },
		{ 514, "weapons/models/knife/knife_bowie/weapon_knife_bowie.vmdl", "weapon_knife_survival_bowie" },
		{ 515, "weapons/models/knife/knife_butterfly/weapon_knife_butterfly.vmdl", "weapon_knife_butterfly" },
		{ 512, "weapons/models/knife/knife_falchion/weapon_knife_falchion.vmdl", "weapon_knife_falchion" },
		{ 505, "weapons/models/knife/knife_flip/weapon_knife_flip.vmdl", "weapon_knife_flip" },
		{ 506, "weapons/models/knife/knife_gut/weapon_knife_gut.vmdl", "weapon_knife_gut" },
		{ 509, "weapons/models/knife/knife_tactical/weapon_knife_tactical.vmdl", "weapon_knife_tactical" },
		{ 516, "weapons/models/knife/knife_push/weapon_knife_push.vmdl", "weapon_knife_push" },
		{ 520, "weapons/models/knife/knife_navaja/weapon_knife_navaja.vmdl", "weapon_knife_gypsy_jackknife" },
		{ 522, "weapons/models/knife/knife_stiletto/weapon_knife_stiletto.vmdl", "weapon_knife_stiletto" },
		{ 523, "weapons/models/knife/knife_talon/weapon_knife_talon.vmdl", "weapon_knife_widowmaker" },
		{ 519, "weapons/models/knife/knife_ursus/weapon_knife_ursus.vmdl", "weapon_knife_ursus" },
		{ 42, "weapons/models/knife/knife_default_ct/weapon_knife_default_ct.vmdl", "weapon_knife" },
		{ 59, "weapons/models/knife/knife_default_t/weapon_knife_default_t.vmdl", "weapon_knife_t" },
		{ 41, "weapons/models/knife/knife_default_t/weapon_knife_default_t.vmdl", "weapon_knife_t" },
		{ 503, "weapons/models/knife/knife_css/weapon_knife_css.vmdl", "weapon_knife_css" },
		{ 521, "weapons/models/knife/knife_outdoor/weapon_knife_outdoor.vmdl", "weapon_knife_outdoor" },
		{ 518, "weapons/models/knife/knife_canis/weapon_knife_canis.vmdl", "weapon_knife_canis" },
		{ 517, "weapons/models/knife/knife_cord/weapon_knife_cord.vmdl", "weapon_knife_cord" },
		{ 525, "weapons/models/knife/knife_skeleton/weapon_knife_skeleton.vmdl", "weapon_knife_skeleton" },
		{ 526, "weapons/models/knife/knife_kukri/weapon_knife_kukri.vmdl", "weapon_knife_kukri" },
	};
	constexpr int k_knife_count = static_cast< int >( std::size( k_knives ) );

	// menu glove model order: broken fang, bloodhound, sport, slick, leather wrap, moto, specialist, hydra
	constexpr std::uint16_t k_gloves[] = { 0, 4725, 5027, 5030, 5031, 5032, 5033, 5034, 5035 };
	constexpr int k_glove_count = static_cast< int >( std::size( k_gloves ) );

	const char* const k_agent_models[] = {
#include "agent_models.inc"
	};
	static_assert( static_cast< int >( std::size( k_agent_models ) ) == n_skins::AGENT_NAME_COUNT, "agent_models.inc out of sync with AGENT_NAMES" );

	constexpr int k_reapply_frames  = 8;
	constexpr std::uint32_t k_no_handle = 0xFFFFFFFF;
	// C_BaseModelEntity base CCompositeMaterialOwner ( rtti, weapon / hud weapon / pawn ); client calls RegenerateWeaponSkin( ent + 0x610, true )
	constexpr std::uintptr_t k_composite_owner = 0x610;
	// CEntityIdentity +0x10 = full handle ( client 0x180804ae8 compares it to the handle )
	constexpr std::uintptr_t k_identity_handle = 0x10;
	constexpr std::size_t k_attr_size          = 0x48;
	constexpr std::size_t k_name_size          = 161;

	struct offsets_t {
		std::uint32_t identity, identity_flags, scene_node, owner_entity, team, health;
		std::uint32_t node_child, node_sibling, node_owner, model_state, model_name, mesh_mask;
		std::uint32_t weapon_services, my_weapons, hud_arms, econ_gloves, reapply_gloves, spawn_time;
		std::uint32_t attr_manager, attr_item, attrs_initialized, xuid_low, xuid_high, fb_paint, fb_seed, fb_wear, fb_stattrak;
		std::uint32_t def_index, quality, item_id, id_high, id_low, account_id, disallow_soc, initialized, initialized_tags, restore_material, attr_list,
			attr_vector, custom_name;
		std::uint32_t attr_def, attr_value, attr_initial, controller, steam_id;
	} o{ };

	bool g_offsets_ok = false;
	bool g_paint_ok   = false;

	using set_model_fn  = std::int64_t( __fastcall* )( void*, const char* );
	using apply_econ_fn = std::int64_t( __fastcall* )( void*, bool );
	using regen_fn      = void( __fastcall* )( void*, bool );
	// weapon, C_EconItemView*, force, has custom visuals, null ( client 0x180829f70 call site )
	using create_composite_fn = void( __fastcall* )( void*, void*, bool, bool, void* );
	using has_custom_fn       = bool( __fastcall* )( void* );
	using symbol_fn     = void*( * )( const char* );
	using mesh_mask_fn  = void( __fastcall* )( void*, std::uint64_t );
	using body_group_fn = void( __fastcall* )( void*, const char*, unsigned int );
	using alloc_fn      = void* ( * )( std::size_t );
	using free_fn       = void ( * )( void* );
	using insert_fn     = const char*( __fastcall* )( void*, int, const char*, int, bool );
	using precache_fn   = void*( __fastcall* )( void*, void*, const char* );

	set_model_fn s_set_model   = nullptr;
	apply_econ_fn s_apply_econ = nullptr;
	regen_fn s_regen           = nullptr;
	create_composite_fn s_create_composite = nullptr;
	has_custom_fn s_has_custom             = nullptr;
	symbol_fn s_symbol         = nullptr;
	mesh_mask_fn s_mesh_mask   = nullptr;
	body_group_fn s_body_group = nullptr;
	alloc_fn s_alloc           = nullptr;
	free_fn s_free             = nullptr;
	insert_fn s_insert         = nullptr;
	void* s_resource_system    = nullptr;

	template< class F >
	bool seh( F&& fn )
	{
		__try {
			fn( );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	template< class T >
	T& field( void* base, std::uint32_t offset )
	{
		return *reinterpret_cast< T* >( reinterpret_cast< std::uintptr_t >( base ) + offset );
	}

	// SetModel resets m_Collision to the model's bounds; server never resends unchanged mins -> movement saw a wrong hull all game
	void set_pawn_model( void* pawn, const char* model )
	{
		static const std::uint32_t box  = SchemaManager::GetOffset( "C_BaseModelEntity", "m_Collision" );
		static const std::uint32_t mins = SchemaManager::GetOffset( "CCollisionProperty", "m_vecMins" );
		static const std::uint32_t maxs = SchemaManager::GetOffset( "CCollisionProperty", "m_vecMaxs" );
		const bool keep = box && mins && maxs && maxs == mins + 12;
		std::uint8_t saved[ 24 ]{ };
		if ( keep )
			std::memcpy( saved, &field< std::uint8_t >( pawn, box + mins ), sizeof( saved ) );
		s_set_model( pawn, model );
		if ( keep )
			std::memcpy( &field< std::uint8_t >( pawn, box + mins ), saved, sizeof( saved ) );
	}

	bool resolve_offsets( )
	{
		bool ok        = true;
		const auto get = [ &ok ]( const char* cls, const char* name, std::uint32_t& out ) {
			out = SchemaManager::GetOffset( cls, name );
			if ( !out ) {
				MESSAGE_ERROR( "skins: schema %s::%s missing", cls, name );
				ok = false;
			}
		};

		get( "CEntityInstance", "m_pEntity", o.identity );
		get( "CEntityIdentity", "m_flags", o.identity_flags );
		get( "C_BaseEntity", "m_pGameSceneNode", o.scene_node );
		get( "C_BaseEntity", "m_hOwnerEntity", o.owner_entity );
		get( "C_BaseEntity", "m_iTeamNum", o.team );
		get( "C_BaseEntity", "m_iHealth", o.health );
		get( "CGameSceneNode", "m_pChild", o.node_child );
		get( "CGameSceneNode", "m_pNextSibling", o.node_sibling );
		get( "CGameSceneNode", "m_pOwner", o.node_owner );
		get( "CSkeletonInstance", "m_modelState", o.model_state );
		get( "CModelState", "m_ModelName", o.model_name );
		get( "CModelState", "m_MeshGroupMask", o.mesh_mask );
		get( "C_BasePlayerPawn", "m_pWeaponServices", o.weapon_services );
		get( "CPlayer_WeaponServices", "m_hMyWeapons", o.my_weapons );
		get( "C_CSPlayerPawn", "m_hHudModelArms", o.hud_arms );
		get( "C_CSPlayerPawn", "m_EconGloves", o.econ_gloves );
		get( "C_CSPlayerPawn", "m_bNeedToReApplyGloves", o.reapply_gloves );
		get( "C_CSPlayerPawnBase", "m_flLastSpawnTimeIndex", o.spawn_time );
		get( "C_EconEntity", "m_AttributeManager", o.attr_manager );
		get( "C_AttributeContainer", "m_Item", o.attr_item );
		get( "C_EconEntity", "m_bAttributesInitialized", o.attrs_initialized );
		get( "C_EconEntity", "m_OriginalOwnerXuidLow", o.xuid_low );
		get( "C_EconEntity", "m_OriginalOwnerXuidHigh", o.xuid_high );
		get( "C_EconEntity", "m_nFallbackPaintKit", o.fb_paint );
		get( "C_EconEntity", "m_nFallbackSeed", o.fb_seed );
		get( "C_EconEntity", "m_flFallbackWear", o.fb_wear );
		get( "C_EconEntity", "m_nFallbackStatTrak", o.fb_stattrak );
		get( "C_EconItemView", "m_iItemDefinitionIndex", o.def_index );
		get( "C_EconItemView", "m_iEntityQuality", o.quality );
		get( "C_EconItemView", "m_iItemID", o.item_id );
		get( "C_EconItemView", "m_iItemIDHigh", o.id_high );
		get( "C_EconItemView", "m_iItemIDLow", o.id_low );
		get( "C_EconItemView", "m_iAccountID", o.account_id );
		get( "C_EconItemView", "m_bDisallowSOC", o.disallow_soc );
		get( "C_BasePlayerPawn", "m_hController", o.controller );
		get( "CBasePlayerController", "m_steamID", o.steam_id );
		get( "C_EconItemView", "m_bInitialized", o.initialized );
		get( "C_EconItemView", "m_bInitializedTags", o.initialized_tags );
		get( "C_EconItemView", "m_bRestoreCustomMaterialAfterPrecache", o.restore_material );
		get( "C_EconItemView", "m_AttributeList", o.attr_list );
		get( "CAttributeList", "m_Attributes", o.attr_vector );
		get( "C_EconItemView", "m_szCustomName", o.custom_name );
		get( "CEconItemAttribute", "m_iAttributeDefinitionIndex", o.attr_def );
		get( "CEconItemAttribute", "m_flValue", o.attr_value );
		get( "CEconItemAttribute", "m_flInitialValue", o.attr_initial );
		return ok;
	}

	// ---- entities ----
	std::uint8_t* identity_of( void* entity )
	{
		const auto identity = field< std::uint8_t* >( entity, o.identity );
		return valid_ptr( identity ) ? identity : nullptr;
	}

	std::uint32_t handle_of( void* entity )
	{
		const auto identity = identity_of( entity );
		return identity ? field< std::uint32_t >( identity, k_identity_handle ) : k_no_handle;
	}

	std::uint8_t* by_handle( std::uint32_t handle )
	{
		if ( handle == k_no_handle || !EntitySystem::pEntitySystem )
			return nullptr;

		const auto entity = reinterpret_cast< std::uint8_t* >( EntitySystem::GetEntityByIndex( static_cast< int >( handle & 0x7FFF ) ) );
		if ( !valid_ptr( entity ) || handle_of( entity ) != handle )
			return nullptr;
		return entity;
	}

	// EntityFlags_t: spawn / staging / post data update / delete in progress / marked for delete / construction
	bool safe_to_modify( void* entity )
	{
		const auto identity = identity_of( entity );
		return identity && ( field< std::uint32_t >( identity, o.identity_flags ) & ( 0x2 | 0x4 | 0x8 | 0x10 | 0x200 | 0x400 ) ) == 0;
	}

	std::uint8_t* model_state_of( void* entity )
	{
		const auto node = field< std::uint8_t* >( entity, o.scene_node );
		return valid_ptr( node ) ? node + o.model_state : nullptr;
	}

	const char* model_name_of( void* entity )
	{
		const auto state = model_state_of( entity );
		const char* name = state ? field< const char* >( state, o.model_name ) : nullptr;
		return valid_ptr( name ) ? name : nullptr;
	}

	std::uint8_t* item_of( void* weapon ) { return static_cast< std::uint8_t* >( weapon ) + o.attr_manager + o.attr_item; }

	// arms scene node children = C_CS2HudModelWeapon, owner entity = the world weapon
	std::uint8_t* hud_weapon_of( std::uint8_t* pawn, std::uint32_t weapon_handle )
	{
		const auto arms = by_handle( field< std::uint32_t >( pawn, o.hud_arms ) );
		if ( !arms )
			return nullptr;

		const auto node = field< std::uint8_t* >( arms, o.scene_node );
		if ( !valid_ptr( node ) )
			return nullptr;

		auto child = field< std::uint8_t* >( node, o.node_child );
		for ( int i = 0; i < 64 && valid_ptr( child ); i++, child = field< std::uint8_t* >( child, o.node_sibling ) ) {
			const auto owner = field< std::uint8_t* >( child, o.node_owner );
			if ( valid_ptr( owner ) && field< std::uint32_t >( owner, o.owner_entity ) == weapon_handle )
				return owner;
		}
		return nullptr;
	}

	std::uint8_t* hud_arms_of( std::uint8_t* pawn ) { return by_handle( field< std::uint32_t >( pawn, o.hud_arms ) ); }

	// ---- old weapon models ----
	// every gun vmdl: mesh group 0 body_hd, 1 body_legacy ( csgo mesh + its own stock vmat ). zeus ( 31 ) has body_hd only
	constexpr std::uint64_t k_mesh_hd     = 1;
	constexpr std::uint64_t k_mesh_legacy = 2;
	std::unordered_set< std::uint32_t > g_old_models{ }; // handles we flipped

	// C_EconItemView vtable[ 3 ]: paint kit id from attributes / inventory data, 0 = stock ( client 0x18118ede0 )
	int paint_kit_of( std::uint8_t* weapon )
	{
		auto* item    = item_of( weapon );
		const int kit = ( *reinterpret_cast< int( __fastcall*** )( void* ) >( item ) )[ 3 ]( item );
		return kit > 0 ? kit : field< std::int32_t >( weapon, o.fb_paint );
	}

	bool is_stock_gun( std::uint8_t* weapon )
	{
		const std::uint16_t def = field< std::uint16_t >( item_of( weapon ), o.def_index );
		return def != 31 && std::find( std::begin( k_weapon_ids ), std::end( k_weapon_ids ), def ) != std::end( k_weapon_ids ) && paint_kit_of( weapon ) <= 0;
	}

	// weapon uses legacy model ( client 0x180825670 ) -> weapon_is_legacy_model of the first person anim graph
	using uses_legacy_fn = bool( __fastcall* )( void* );
	uses_legacy_fn o_uses_legacy = nullptr;

	bool __fastcall hk_uses_legacy( void* weapon )
	{
		bool legacy = o_uses_legacy( weapon );
		if ( !legacy && !g_ctx.m_unloading && GET_VARIABLE( g_variables.m_old_weapon_models, bool ) )
			seh( [ & ] { legacy = is_stock_gun( static_cast< std::uint8_t* >( weapon ) ); } );
		return legacy;
	}

	// ---- knife clips: drawn hands only ----
	// clip pick = weapon name param of viewmodel.vnmgraph ( ReflectWeaponState 0x180912740: vdata m_szAnimClass, else m_szName ). weapon
	// services step the same graph once a command ( 0x180902b90 CCSPlayerWeaponTimingGraph::RunTick ): its clip ends set the networked weapon
	// state. a custom name there ( subclass swap, 12-11 ) ended draw / inspect at another time than the server ( karambit 4.87 s, stock
	// 6.2 s ): online each snapshot put the old state back and the clip restarted. so vdata stays stock, only the hands get the name
	constexpr std::uint32_t k_graph_controller = 0x1130; // hands -> their weapon graph controller ( getter 0x18093ef90 )
	constexpr std::uint32_t k_name_param       = 0x128;  // controller: { parameter list*, int16 index }, value at list[ +0x10 ][ index ] + 0x18

	struct hands_t {
		std::atomic< void* > m_weapon{ nullptr }, m_arms{ nullptr }, m_name{ nullptr };
		std::atomic< bool > m_drawn{ false }; // last weapon the hands graph took = our knife
	} g_hands{ };

	using reflect_fn = void( __fastcall* )( void*, void* );
	using seed_fn    = void( __fastcall* )( void*, void* );
	reflect_fn o_reflect = nullptr;
	seed_fn o_seed       = nullptr;

	void set_hands_knife( void* weapon, void* arms, std::uint16_t def )
	{
		const char* cls = weapon && arms ? n_skins_econ::knife_class( def ) : nullptr;
		void* name      = cls && s_symbol ? s_symbol( cls ) : nullptr;
		if ( name != g_hands.m_name )
			MESSAGE_INFO( "[knife_anim] hands clips: %s", name ? cls : "stock" );
		g_hands.m_weapon = weapon;
		g_hands.m_arms   = arms;
		g_hands.m_name   = name;
	}

	void __fastcall hk_reflect( void* controller, void* weapon )
	{
		o_reflect( controller, weapon );

		void* const arms = g_hands.m_arms;
		if ( !arms || g_ctx.m_unloading )
			return;
		seh( [ & ] {
			if ( field< void* >( arms, k_graph_controller ) != controller )
				return;
			void* const name = g_hands.m_name;
			g_hands.m_drawn  = name && weapon == g_hands.m_weapon;
			auto* list       = field< std::uint8_t* >( controller, k_name_param );
			const int index  = field< std::int16_t >( controller, k_name_param + 8 );
			if ( !g_hands.m_drawn || !valid_ptr( list ) || index < 0 )
				return;
			auto* values = field< std::uint8_t** >( list, 0x10 );
			if ( valid_ptr( values ) && valid_ptr( values[ index ] ) )
				field< void* >( values[ index ], 0x18 ) = name;
		} );
	}

	// hands back on screen: the game copies the timing graph's state in, that one runs the stock knife's clips
	void __fastcall hk_seed( void* arms, void* state )
	{
		if ( !g_ctx.m_unloading && arms == g_hands.m_arms && g_hands.m_drawn )
			return;
		o_seed( arms, state );
	}

	// ---- knife anim skeleton ----
	// the name picks the clips, but the knife track is sampled on the skeleton the hud knife's CModel lists ( knife_<x>.vnmskel ):
	// another knife's track never reaches the model. CModel +0x440 count / +0x448 entries 0x50 ( client 0x181775e10 ):
	// +0 CNmSkeleton handle, +0x08 vec model bone -> skel bone ( pose apply 0x180ab8840 ), +0x20 vec skel -> model ( push 0x1810c8a70 ),
	// +0x38 float channel maps. patch the entry to the anim knife skeleton, maps by bone name, rebuild arms graph skeleton list ( 0x1809335a0 )
	using rebind_fn = void( __fastcall* )( void* );
	rebind_fn s_rebind = nullptr;

	struct int_vec_t {
		std::int32_t m_size;
		std::int32_t m_pad;
		std::int32_t* m_mem;
		std::int32_t m_alloc;
		std::int32_t m_grow;
	};

	struct skel_patch_t {
		std::uint8_t* m_entry = nullptr;
		void* m_handle        = nullptr;
		std::vector< std::int32_t > m_model_map{ };
		int_vec_t m_skel_map{ };
		std::int32_t m_channels = 0;
		std::int32_t* m_ours    = nullptr;
	} g_skel_patch{ };

	void* g_skel_model           = nullptr;
	const char* g_skel_anim      = nullptr;

	void* deref( void* p ) { return valid_ptr( p ) && valid_ptr( *static_cast< void** >( p ) ) ? *static_cast< void** >( p ) : nullptr; }

	// CNmSkeleton: +0 id, +0x8 bone count, +0x10 bone name symbols ( probe 12-11 )
	int skel_bones( void* skel, const char* const*& names )
	{
		names       = nullptr;
		const int n = valid_ptr( skel ) ? field< std::int32_t >( skel, 0x8 ) : 0;
		if ( n < 1 || n > 128 )
			return 0;
		names = field< const char* const* >( skel, 0x10 );
		return valid_ptr( names ) ? n : 0;
	}

	const char* skel_id( void* skel ) { return valid_ptr( skel ) && valid_ptr( field< const char* >( skel, 0 ) ) ? field< const char* >( skel, 0 ) : ""; }

	// game path ( client 0x18093f570 / 0x18021c320 ): scene node vt[14] = skeleton instance, +0x400 controller, +0x1e0 model handle
	std::uint8_t* skeleton_instance_of( void* entity )
	{
		auto* node = valid_ptr( entity ) ? field< std::uint8_t* >( entity, o.scene_node ) : nullptr;
		if ( !valid_ptr( node ) )
			return nullptr;
		auto* skel = ( *reinterpret_cast< std::uint8_t* ( __fastcall*** )( void* ) >( node ) )[ 14 ]( node );
		return valid_ptr( skel ) ? skel : nullptr;
	}

	std::uint8_t* controller_of( void* entity )
	{
		auto* skel = skeleton_instance_of( entity );
		auto* ctrl = skel ? field< std::uint8_t* >( skel, 0x400 ) : nullptr;
		return valid_ptr( ctrl ) ? ctrl : nullptr;
	}

	std::uint8_t* cmodel_of( void* entity )
	{
		auto* skel = skeleton_instance_of( entity );
		return skel ? static_cast< std::uint8_t* >( deref( field< void* >( skel, 0x1E0 ) ) ) : nullptr;
	}

	// "weapons/models/knife/knife_karambit/weapon_knife_karambit.vmdl" -> "/knife_karambit.vnmskel"
	std::string skel_suffix( const char* model )
	{
		const char* start = model ? std::strstr( model, "knife/" ) : nullptr;
		const char* end   = start ? std::strchr( start + 6, '/' ) : nullptr;
		return end ? "/" + std::string( start + 6, end ) + ".vnmskel" : std::string{ };
	}

	// arms graph def lists every weapon skeleton it can drive ( m_supportedSecondarySkeletons +0x10 count / +0x18 handles )
	void* find_skeleton_handle( std::uint8_t* arms, const std::string& suffix )
	{
		static const std::uint32_t def_off = SchemaManager::FindOffsetIn( "CBaseAnimGraphController", "m_hGraphDefinitionAG2" );
		auto* ctrl = controller_of( arms );
		void* def  = ctrl && def_off ? deref( field< void* >( ctrl, def_off ) ) : nullptr;
		if ( !def )
			return nullptr;
		const int n    = field< std::int32_t >( def, 0x10 );
		auto* handles  = field< void** >( def, 0x18 );
		for ( int i = 0; i < n && i < 256 && valid_ptr( handles ); i++ ) {
			const char* id = skel_id( deref( handles[ i ] ) );
			const std::size_t len = std::strlen( id );
			if ( len >= suffix.size( ) && std::strcmp( id + len - suffix.size( ), suffix.c_str( ) ) == 0 )
				return handles[ i ];
		}
		return nullptr;
	}

	void restore_skel_patch( )
	{
		auto& p = g_skel_patch;
		if ( !p.m_entry )
			return;
		seh( [ & ] {
			auto& model_map = field< int_vec_t >( p.m_entry, 0x08 );
			for ( std::size_t m = 0; m < p.m_model_map.size( ) && m < static_cast< std::size_t >( model_map.m_size ); m++ )
				model_map.m_mem[ m ] = p.m_model_map[ m ];
			field< int_vec_t >( p.m_entry, 0x20 ) = p.m_skel_map;
			field< std::int32_t >( p.m_entry, 0x38 ) = p.m_channels;
			field< void* >( p.m_entry, 0 ) = p.m_handle;
		} );
		if ( p.m_ours )
			s_free( p.m_ours );
		MESSAGE_INFO( "[knife_anim] skeleton restored ( entry %p )", p.m_entry );
		p = { };
	}

	bool apply_skel_patch( std::uint8_t* model, void* anim_handle )
	{
		const int count = field< std::int32_t >( model, 0x440 );
		auto* entries   = field< std::uint8_t* >( model, 0x448 );
		if ( count < 1 || count > 8 || !valid_ptr( entries ) ) {
			MESSAGE_INFO( "[knife_anim] model %p skeleton entries %d, not patched", model, count );
			return false;
		}

		std::uint8_t* entry = nullptr;
		for ( int i = 0; i < count && !entry; i++ )
			if ( std::strstr( skel_id( deref( field< void* >( entries + i * 0x50, 0 ) ) ), "skeletons/weapons/knife" ) )
				entry = entries + i * 0x50;

		if ( !entry ) {
			MESSAGE_INFO( "[knife_anim] model %p has no knife skeleton entry ( %d entries ), not patched", model, count );
			return false;
		}

		void* old_skel = deref( field< void* >( entry, 0 ) );
		void* new_skel = deref( anim_handle );
		if ( old_skel == new_skel )
			return false;

		const char* const* old_names;
		const char* const* new_names;
		const int old_n = skel_bones( old_skel, old_names );
		const int new_n = skel_bones( new_skel, new_names );
		auto& model_map = field< int_vec_t >( entry, 0x08 );
		auto& skel_map  = field< int_vec_t >( entry, 0x20 );
		if ( !old_n || !new_n || skel_map.m_size != old_n || !valid_ptr( skel_map.m_mem ) || model_map.m_size < 1 || model_map.m_size > 256 ||
		     !valid_ptr( model_map.m_mem ) ) {
			MESSAGE_INFO( "[knife_anim] model %p entry %p unexpected layout ( skel %d/%d bones, maps %d/%d ), not patched", model, entry, old_n, new_n,
			              model_map.m_size, skel_map.m_size );
			return false;
		}

		const auto index_in = []( const char* name, const char* const* names, int n ) {
			for ( int i = 0; i < n; i++ )
				if ( valid_ptr( names[ i ] ) && valid_ptr( name ) && std::strcmp( names[ i ], name ) == 0 )
					return i;
			return -1;
		};

		auto* ours = static_cast< std::int32_t* >( s_alloc( sizeof( std::int32_t ) * new_n ) );
		if ( !ours )
			return false;
		for ( int j = 0; j < new_n; j++ ) {
			const int i = index_in( new_names[ j ], old_names, old_n );
			ours[ j ]   = i >= 0 ? skel_map.m_mem[ i ] : -1;
		}

		auto& p     = g_skel_patch;
		p.m_entry   = entry;
		p.m_handle  = field< void* >( entry, 0 );
		p.m_model_map.assign( model_map.m_mem, model_map.m_mem + model_map.m_size );
		p.m_skel_map = skel_map;
		p.m_channels = field< std::int32_t >( entry, 0x38 );
		p.m_ours     = ours;

		int mapped = 0;
		for ( int m = 0; m < model_map.m_size; m++ ) {
			const int v       = model_map.m_mem[ m ];
			model_map.m_mem[ m ] = v >= 0 && v < old_n ? index_in( old_names[ v ], new_names, new_n ) : -1;
			mapped += model_map.m_mem[ m ] >= 0;
		}
		skel_map.m_mem   = ours;
		skel_map.m_size  = new_n;
		skel_map.m_alloc = new_n;
		field< std::int32_t >( entry, 0x38 ) = 0;
		field< void* >( entry, 0 )           = anim_handle;

		MESSAGE_INFO( "[knife_anim] model %p '%s' ( %d bones ) -> '%s' ( %d bones ), model bones %d, mapped %d, float channel sets %d off", model,
		              skel_id( old_skel ), old_n, skel_id( new_skel ), new_n, model_map.m_size, mapped, p.m_channels );
		return true;
	}

	// per frame while the knife is out: keep the hud knife's CModel on the anim knife skeleton, rebuild the arms graph list on any change
	void sync_knife_skeleton( std::uint8_t* pawn, std::uint8_t* hud, const char* anim_model )
	{
		auto* model = hud ? cmodel_of( hud ) : nullptr;
		if ( !model && anim_model )
			return;
		if ( model == g_skel_model && anim_model == g_skel_anim )
			return;

		auto* arms = hud_arms_of( pawn );
		seh( [ & ] {
			restore_skel_patch( );
			if ( model && anim_model ) {
				const std::string suffix = skel_suffix( anim_model );
				void* handle             = arms ? find_skeleton_handle( arms, suffix ) : nullptr;
				if ( handle ) {
					apply_skel_patch( model, handle );
				} else {
					MESSAGE_INFO( "[knife_anim] arms graph has no skeleton '%s'", suffix.c_str( ) );
				}
			}
			if ( auto* ctrl = arms ? controller_of( arms ) : nullptr; ctrl && s_rebind )
				s_rebind( ctrl );
		} );
		g_skel_model = model;
		g_skel_anim  = anim_model;
	}

	// ---- precache ----
	std::unordered_set< std::string > g_precached{ };

	struct buffer_string_t {
		int m_length         = 0;
		int m_allocated_size = static_cast< int >( 0x80000000u | 0x40000000u | 8u );
		char* m_ptr          = nullptr;
	};

	// CResourceSystem vtable[41] PrecacheResource( CBufferString* names, const char* context )
	void precache( const char* path )
	{
		if ( !path || !*path || !s_resource_system || !s_insert || !g_precached.insert( path ).second )
			return;

		seh( [ path ] {
			buffer_string_t names{ };
			s_insert( &names, 0, path, -1, false );
			( *reinterpret_cast< precache_fn** >( s_resource_system ) )[ 41 ]( s_resource_system, &names, "" );
		} );
	}

	// ---- wanted state ----
	constexpr int k_sticker_slots = 5;

	struct want_t {
		bool m_on            = false;
		bool m_knife         = false;
		std::uint16_t m_def  = 0;
		std::uint16_t m_anim_def = 0;
		const char* m_anim_model = nullptr;
		const char* m_model  = nullptr;
		int m_kit            = 0;
		float m_wear         = 0.f;
		int m_seed           = 0;
		int m_stattrak       = -1;
		char m_name[ 41 ]    = { };
		int m_sticker[ k_sticker_slots ]          = { };
		float m_sticker_wear[ k_sticker_slots ]   = { };
		float m_sticker_scale[ k_sticker_slots ]  = { };
		float m_sticker_rotate[ k_sticker_slots ] = { };
		bool m_custom_color                       = false;
		std::uint32_t m_colors[ 4 ]               = { };

		bool operator==( const want_t& ) const = default;
	};

	std::uint32_t pack_color( const c_color& c ) { return c.get< 0 >( ) | c.get< 1 >( ) << 8 | c.get< 2 >( ) << 16 | 0xFFu << 24; }

	bool g_local_is_t = false;

	bool tside( bool player_group )
	{
		const bool same = GET_VARIABLE( player_group ? g_variables.m_skins_same_player : g_variables.m_skins_same_weapons, bool );
		return !same && g_local_is_t;
	}

#define WV( name ) ( tside( false ) ? g_variables.name##_tside : g_variables.name )
#define PV( name ) ( tside( true ) ? g_variables.name##_tside : g_variables.name )

	template< class T >
	bool in_range( const std::vector< T >& v, int i ) { return i >= 0 && i < static_cast< int >( v.size( ) ); }

	void copy_name( char* dst, std::size_t size, const std::string& src )
	{
		const std::size_t len = src.size( ) < size - 1 ? src.size( ) : size - 1;
		std::memcpy( dst, src.data( ), len );
		dst[ len ] = '\0';
	}

	want_t want_weapon( std::uint16_t def )
	{
		want_t w{ };
		if ( !GET_VARIABLE( WV( m_weapon_skins_enable ), bool ) )
			return w;

		int idx = -1;
		for ( int i = 0; i < k_weapon_count; i++ )
			if ( k_weapon_ids[ i ] == def )
				idx = i;
		if ( idx < 0 )
			return w;

		const auto& kits      = GET_VARIABLE( WV( m_weapon_skins_paint_kit ), std::vector< int > );
		const auto& wears     = GET_VARIABLE( WV( m_weapon_skins_wear ), std::vector< float > );
		const auto& seeds     = GET_VARIABLE( WV( m_weapon_skins_seed ), std::vector< int > );
		const auto& stattraks = GET_VARIABLE( WV( m_weapon_skins_stattrak ), std::vector< bool > );
		const auto& kills     = GET_VARIABLE( WV( m_weapon_skins_stattrak_kills ), std::vector< int > );
		const auto& names     = GET_VARIABLE( WV( m_weapon_skins_custom_name ), std::vector< std::string > );
		const auto& s_kits    = GET_VARIABLE( WV( m_weapon_skins_sticker_kit ), std::vector< int > );
		const auto& s_wears   = GET_VARIABLE( WV( m_weapon_skins_sticker_wear ), std::vector< float > );
		const auto& s_scales  = GET_VARIABLE( WV( m_weapon_skins_sticker_scale ), std::vector< float > );
		const auto& s_rotates = GET_VARIABLE( WV( m_weapon_skins_sticker_rotation ), std::vector< float > );

		if ( !in_range( kits, idx ) || !in_range( wears, idx ) || !in_range( seeds, idx ) || !in_range( stattraks, idx ) || !in_range( kills, idx ) ||
		     !in_range( names, idx ) )
			return w;

		w.m_kit      = kits[ idx ];
		w.m_wear     = wears[ idx ];
		w.m_seed     = seeds[ idx ];
		w.m_stattrak = stattraks[ idx ] ? ( kills[ idx ] > 0 ? kills[ idx ] : 0 ) : -1;
		copy_name( w.m_name, sizeof( w.m_name ), names[ idx ] );

		bool any_sticker = false;
		for ( int s = 0; s < k_sticker_slots; s++ ) {
			const int k = idx * k_sticker_slots + s;
			if ( !in_range( s_kits, k ) || !in_range( s_wears, k ) || !in_range( s_scales, k ) || !in_range( s_rotates, k ) || s_kits[ k ] <= 0 )
				continue;

			w.m_sticker[ s ]        = s_kits[ k ];
			w.m_sticker_wear[ s ]   = s_wears[ k ];
			w.m_sticker_scale[ s ]  = s_scales[ k ];
			w.m_sticker_rotate[ s ] = s_rotates[ k ];
			any_sticker             = true;
		}

		const auto& customs  = GET_VARIABLE( WV( m_weapon_skins_custom_color ), std::vector< bool > );
		const auto& colors_1 = GET_VARIABLE( WV( m_weapon_skins_color_1 ), std::vector< c_color > );
		const auto& colors_2 = GET_VARIABLE( WV( m_weapon_skins_color_2 ), std::vector< c_color > );
		const auto& colors_3 = GET_VARIABLE( WV( m_weapon_skins_color_3 ), std::vector< c_color > );
		const auto& colors_4 = GET_VARIABLE( WV( m_weapon_skins_color_4 ), std::vector< c_color > );
		if ( w.m_kit > 0 && in_range( customs, idx ) && customs[ idx ] && in_range( colors_1, idx ) && in_range( colors_2, idx ) &&
		     in_range( colors_3, idx ) && in_range( colors_4, idx ) ) {
			w.m_custom_color = true;
			w.m_colors[ 0 ]  = pack_color( colors_1[ idx ] );
			w.m_colors[ 1 ]  = pack_color( colors_2[ idx ] );
			w.m_colors[ 2 ]  = pack_color( colors_3[ idx ] );
			w.m_colors[ 3 ]  = pack_color( colors_4[ idx ] );
		}

		w.m_on = w.m_kit > 0 || w.m_stattrak >= 0 || w.m_name[ 0 ] || any_sticker;
		return w;
	}

	want_t want_knife( )
	{
		want_t w{ };
		const int anim = GET_VARIABLE( WV( m_knife_anims_model ), int );
		if ( GET_VARIABLE( WV( m_knife_anims_enable ), bool ) && anim > 0 && anim < k_knife_count ) {
			w.m_anim_def   = k_knives[ anim ].m_def;
			w.m_anim_model = k_knives[ anim ].m_model;
		}

		if ( !GET_VARIABLE( WV( m_knife_enable ), bool ) ) {
			w.m_knife = w.m_on = w.m_anim_def != 0;
			return w;
		}

		const int model = GET_VARIABLE( WV( m_knife_model ), int );
		if ( model > 0 && model < k_knife_count ) {
			w.m_def   = k_knives[ model ].m_def;
			w.m_model = k_knives[ model ].m_model;
		}

		w.m_knife    = true;
		w.m_kit      = GET_VARIABLE( WV( m_knife_paint_kit ), int );
		w.m_wear     = GET_VARIABLE( WV( m_knife_wear ), float );
		w.m_seed     = GET_VARIABLE( WV( m_knife_seed ), int );
		const int kills = GET_VARIABLE( WV( m_knife_stattrak_kills ), int );
		w.m_stattrak = GET_VARIABLE( WV( m_knife_stattrak ), bool ) ? ( kills > 0 ? kills : 0 ) : -1;
		copy_name( w.m_name, sizeof( w.m_name ), GET_VARIABLE( WV( m_knife_custom_name ), std::string ) );

		if ( w.m_kit > 0 && GET_VARIABLE( WV( m_knife_custom_color ), bool ) ) {
			w.m_custom_color = true;
			w.m_colors[ 0 ]  = pack_color( GET_VARIABLE( WV( m_knife_color_1 ), c_color ) );
			w.m_colors[ 1 ]  = pack_color( GET_VARIABLE( WV( m_knife_color_2 ), c_color ) );
			w.m_colors[ 2 ]  = pack_color( GET_VARIABLE( WV( m_knife_color_3 ), c_color ) );
			w.m_colors[ 3 ]  = pack_color( GET_VARIABLE( WV( m_knife_color_4 ), c_color ) );
		}

		w.m_on = w.m_def || w.m_anim_def || w.m_kit > 0 || w.m_stattrak >= 0 || w.m_name[ 0 ];
		return w;
	}

	using n_skins_econ::is_knife_def;

	// rules the composite build hook matches ( item def + paint kit attribute ): same def / kit as apply_item writes
	void publish_paint_rules( )
	{
		std::vector< n_skins_paint::rule_t > rules{ };
		const auto add = [ &rules ]( std::uint16_t def, const want_t& w ) {
			if ( w.m_on && w.m_custom_color )
				rules.push_back( { def, w.m_kit, { w.m_colors[ 0 ], w.m_colors[ 1 ], w.m_colors[ 2 ], w.m_colors[ 3 ] } } );
		};

		for ( const std::uint16_t def : k_weapon_ids )
			add( def, want_weapon( def ) );

		const want_t knife = want_knife( );
		add( knife.m_def ? knife.m_def : n_skins_paint::k_any_knife, knife );
		n_skins_paint::publish( rules );
	}

	// ---- per item backup ( restored on drop / disable / eject ) ----
	struct backup_t {
		std::uint16_t m_def;
		std::int32_t m_quality;
		std::uint64_t m_item_id;
		std::uint32_t m_id_high, m_id_low, m_account_id;
		bool m_disallow_soc;
		bool m_initialized;
		bool m_attrs_initialized;
		std::int32_t m_fb_paint, m_fb_seed, m_fb_stattrak;
		float m_fb_wear;
		std::uint32_t m_xuid_low, m_xuid_high;
		char m_name[ k_name_size ];
		std::int32_t m_vec_size, m_vec_alloc;
		void* m_vec_mem;
		std::uint64_t m_mesh_mask;
		char m_model[ 260 ];
	};

	// game resetting a field every frame must not mean a regen every frame: drift reapplies are capped until the next spawn / config change
	constexpr int k_drift_bursts = 3;

	struct item_state_t {
		backup_t m_backup{ };
		void* m_our_attrs = nullptr;
		int m_frames      = 0;
		int m_drift_left  = k_drift_bursts;
		bool m_dirty      = false;
		bool m_log        = false;
		bool m_log_children = false;
		std::uint32_t m_hud = k_no_handle; // hud weapon last applied to: it spawns after the world weapon, often after our apply frames
		std::uint64_t m_mesh = 1;
		int m_model_fixes = 0;
		want_t m_applied{ };
	};

	std::unordered_map< std::uint32_t, item_state_t > g_items{ };

	// velocity donor ( same client build, patterns scan unique ): fabricated item id + own account id, and DisallowSOC so the
	// composite build ( BuildModernWeaponSkinMaterial reads it ) ignores the real inventory item ( owned skin would win otherwise )
	constexpr std::uint64_t k_faux_id = 0xF000000000000000ull;
	std::uint32_t g_account_id        = 0;

	void set_identity( std::uint8_t* item, std::uint64_t id )
	{
		field< std::uint64_t >( item, o.item_id )    = id;
		field< std::uint32_t >( item, o.id_high )    = static_cast< std::uint32_t >( id >> 32 );
		field< std::uint32_t >( item, o.id_low )     = static_cast< std::uint32_t >( id );
		field< std::uint32_t >( item, o.account_id ) = g_account_id;
	}

	// ApplyEconCustomization / RegenerateWeaponSkin read GetSOCData without a null check: SOC allowed only while they run
	template< class F >
	void with_soc( std::uint8_t* item, F&& fn )
	{
		field< bool >( item, o.disallow_soc ) = false;
		fn( );
		field< bool >( item, o.disallow_soc ) = true;
	}

	struct attr_t {
		std::uint16_t m_def;
		float m_value;
	};

	float int_bits( int value )
	{
		float out;
		std::memcpy( &out, &value, sizeof( out ) );
		return out;
	}

	// CAttributeList::m_Attributes = CUtlVector< CEconItemAttribute >: size +0, memory +8, alloc +0x10 ( RegenerateWeaponSkin reads the same shape )
	struct utl_vector_t {
		std::int32_t m_size;
		std::int32_t m_pad;
		void* m_memory;
		std::int32_t m_alloc;
	};

	utl_vector_t* attr_vector_of( std::uint8_t* item ) { return reinterpret_cast< utl_vector_t* >( item + o.attr_list + o.attr_vector ); }

	void save_backup( backup_t& b, std::uint8_t* weapon, std::uint8_t* item )
	{
		b.m_def               = field< std::uint16_t >( item, o.def_index );
		b.m_quality           = field< std::int32_t >( item, o.quality );
		b.m_item_id           = field< std::uint64_t >( item, o.item_id );
		b.m_id_high           = field< std::uint32_t >( item, o.id_high );
		b.m_id_low            = field< std::uint32_t >( item, o.id_low );
		b.m_account_id        = field< std::uint32_t >( item, o.account_id );
		b.m_disallow_soc      = field< bool >( item, o.disallow_soc );
		b.m_initialized       = field< bool >( item, o.initialized );
		std::memcpy( b.m_name, item + o.custom_name, k_name_size );
		b.m_name[ k_name_size - 1 ] = '\0';

		const auto vec = attr_vector_of( item );
		b.m_vec_size   = vec->m_size;
		b.m_vec_mem    = vec->m_memory;
		b.m_vec_alloc  = vec->m_alloc;

		if ( !weapon )
			return;

		b.m_attrs_initialized = field< bool >( weapon, o.attrs_initialized );
		b.m_fb_paint          = field< std::int32_t >( weapon, o.fb_paint );
		b.m_fb_seed           = field< std::int32_t >( weapon, o.fb_seed );
		b.m_fb_stattrak       = field< std::int32_t >( weapon, o.fb_stattrak );
		b.m_fb_wear           = field< float >( weapon, o.fb_wear );
		b.m_xuid_low          = field< std::uint32_t >( weapon, o.xuid_low );
		b.m_xuid_high         = field< std::uint32_t >( weapon, o.xuid_high );

		const auto state = model_state_of( weapon );
		b.m_mesh_mask    = state && !g_old_models.contains( handle_of( weapon ) ) ? field< std::uint64_t >( state, o.mesh_mask ) : k_mesh_hd;
		const char* name = model_name_of( weapon );
		strncpy_s( b.m_model, name ? name : "", _TRUNCATE );
	}

	// swaps our CEconItemAttribute array in; the game's own array is kept for restore, ours freed when replaced
	void write_attrs( std::uint8_t* item, item_state_t& st, const attr_t* attrs, int count )
	{
		const auto vec = attr_vector_of( item );
		if ( st.m_our_attrs && vec->m_memory == st.m_our_attrs ) {
			s_free( st.m_our_attrs );
		} else if ( st.m_our_attrs ) {
			// game re-initialised the list ( and owns / freed ours ): that one is the new original
			st.m_backup.m_vec_size  = vec->m_size;
			st.m_backup.m_vec_mem   = vec->m_memory;
			st.m_backup.m_vec_alloc = vec->m_alloc;
		}
		st.m_our_attrs = nullptr;

		auto* mem = static_cast< std::uint8_t* >( count > 0 ? s_alloc( count * k_attr_size ) : nullptr );
		if ( !mem ) {
			vec->m_size   = st.m_backup.m_vec_size;
			vec->m_memory = st.m_backup.m_vec_mem;
			vec->m_alloc  = st.m_backup.m_vec_alloc;
			return;
		}

		std::memset( mem, 0, count * k_attr_size );
		for ( int i = 0; i < count; i++ ) {
			auto* entry                         = mem + i * k_attr_size;
			field< std::uint16_t >( entry, o.attr_def ) = attrs[ i ].m_def;
			field< float >( entry, o.attr_value )       = attrs[ i ].m_value;
			field< float >( entry, o.attr_initial )     = attrs[ i ].m_value;
		}

		vec->m_size    = count;
		vec->m_memory  = mem;
		vec->m_alloc   = count;
		st.m_our_attrs = mem;
	}

	void restore_attrs( std::uint8_t* item, item_state_t& st )
	{
		const auto vec = attr_vector_of( item );
		if ( !st.m_our_attrs || vec->m_memory != st.m_our_attrs ) {
			st.m_our_attrs = nullptr;
			return;
		}

		vec->m_size   = st.m_backup.m_vec_size;
		vec->m_memory = st.m_backup.m_vec_mem;
		vec->m_alloc  = st.m_backup.m_vec_alloc;
		s_free( st.m_our_attrs );
		st.m_our_attrs = nullptr;
	}

	void set_mesh_mask( void* entity, std::uint64_t mask )
	{
		const auto node = field< std::uint8_t* >( entity, o.scene_node );
		if ( valid_ptr( node ) )
			s_mesh_mask( node, mask );
	}

	// every net update: server resends its own mask ( pvs entry / full packet ), skins come and go
	void run_old_models( bool on )
	{
		const auto mask_of = []( std::uint8_t* entity ) {
			const auto state = model_state_of( entity );
			return state ? field< std::uint64_t >( state, o.mesh_mask ) : 0;
		};
		// first person model: owner = the world weapon
		const auto is_hud  = []( const char* name ) { return name && std::strcmp( name, "C_CS2HudModelWeapon" ) == 0; };
		const auto gun_of  = []( std::uint8_t* entity, bool hud ) { return hud ? by_handle( field< std::uint32_t >( entity, o.owner_entity ) ) : entity; };
		const auto name_of = []( std::uint8_t* entity ) { return n_materials::class_name( reinterpret_cast< C_BaseEntity* >( entity ) ); };

		if ( !EntitySystem::pEntitySystem )
			return;

		for ( auto it = g_old_models.begin( ); it != g_old_models.end( ); ) {
			auto* entity = by_handle( *it );
			bool keep    = false;
			if ( entity )
				seh( [ & ] {
					auto* gun = gun_of( entity, is_hud( name_of( entity ) ) );
					keep      = !safe_to_modify( entity ) || ( on && gun && is_stock_gun( gun ) );
					if ( !keep && mask_of( entity ) == k_mesh_legacy && !( gun && n_skins_econ::paint_kit_legacy( paint_kit_of( gun ) ) ) )
						set_mesh_mask( entity, k_mesh_hd );
				} );
			it = keep ? std::next( it ) : g_old_models.erase( it );
		}

		static bool was_on = false;
		if ( on != was_on )
			MESSAGE_INFO( "[f_skins] old weapon models %s", on ? "on" : "off" );
		const bool log = on && !was_on;
		was_on         = on;
		if ( !on )
			return;

		for ( int index = EntitySystem::NextEntityIndex( 64 ); index >= 0; index = EntitySystem::NextEntityIndex( index ) ) {
			auto* entity     = reinterpret_cast< std::uint8_t* >( EntitySystem::GetEntityByIndex( index ) );
			const char* name = entity ? name_of( entity ) : nullptr;
			const bool hud   = is_hud( name );
			if ( !name || ( !hud && std::strncmp( name, "C_Weapon", 8 ) != 0 && std::strcmp( name, "C_AK47" ) != 0 && std::strcmp( name, "C_DEagle" ) != 0 ) )
				continue;

			seh( [ & ] {
				auto* gun = gun_of( entity, hud );
				if ( !gun || mask_of( entity ) != k_mesh_hd || !safe_to_modify( entity ) || !is_stock_gun( gun ) )
					return;
				g_old_models.insert( handle_of( entity ) );
				set_mesh_mask( entity, k_mesh_legacy );
			} );
		}
		if ( log )
			MESSAGE_INFO( "[f_skins] old weapon models: %d guns flipped", static_cast< int >( g_old_models.size( ) ) );
	}

	// RegenerateWeaponSkin only releases the owner's composites; the build refuses while any exist, stock weapons start with none
	void regen( std::uint8_t* weapon, std::uint8_t* hud )
	{
		s_apply_econ( weapon, true );
		s_regen( weapon + k_composite_owner, true );
		if ( s_create_composite && s_has_custom ) {
			auto* item = item_of( weapon );
			s_create_composite( weapon, item, false, s_has_custom( item ), nullptr );
		}
		if ( hud )
			s_regen( hud + k_composite_owner, true );
	}

	std::uint64_t mesh_for( const want_t& w ) { return w.m_kit > 0 && n_skins_econ::paint_kit_legacy( w.m_kit ) ? 2 : 1; }

	// run inside with_soc( world item ): the regen may read the owner weapon's SOC
	void apply_hud( std::uint8_t* hud, const want_t& w, std::uint64_t mesh )
	{
		if ( w.m_model )
			s_set_model( hud, w.m_model );
		if ( w.m_kit > 0 || w.m_model )
			set_mesh_mask( hud, mesh );
		s_regen( hud + k_composite_owner, true );
	}

	// proves stattrak / nametag / sticker apply: the modules the game attaches are child scene nodes of the weapon
	void log_children( const char* what, std::uint8_t* entity )
	{
		if ( !entity )
			return;

		std::string models{ };
		seh( [ & ] {
			const auto node = field< std::uint8_t* >( entity, o.scene_node );
			auto child      = valid_ptr( node ) ? field< std::uint8_t* >( node, o.node_child ) : nullptr;
			for ( int i = 0; i < 32 && valid_ptr( child ); i++, child = field< std::uint8_t* >( child, o.node_sibling ) ) {
				const auto owner = field< std::uint8_t* >( child, o.node_owner );
				const char* name = valid_ptr( owner ) ? model_name_of( owner ) : nullptr;
				models += name ? name : "?";
				models += "; ";
			}
		} );
		MESSAGE_INFO( "[f_skins] %s children: %s", what, models.empty( ) ? "none" : models.c_str( ) );
	}

	void log_attrs( std::uint8_t* item, const want_t& w )
	{
		std::string ids{ };
		int size = -1;
		seh( [ & ] {
			const auto vec = attr_vector_of( item );
			size           = vec->m_size;
			const auto mem = static_cast< std::uint8_t* >( vec->m_memory );
			for ( int i = 0; i < size && i < 64 && valid_ptr( mem ); i++ )
				ids += std::to_string( field< std::uint16_t >( mem + i * k_attr_size, o.attr_def ) ) + " ";
		} );
		MESSAGE_INFO( "[f_skins] attributes set: %d [ %s] stattrak %d sticker0 %d name '%s' custom colour %d", size, ids.c_str( ), w.m_stattrak,
		              w.m_sticker[ 0 ], w.m_name, w.m_custom_color ? 1 : 0 );
	}

	void apply_item( std::uint8_t* weapon, std::uint8_t* hud, item_state_t& st, const want_t& w )
	{
		auto* item = item_of( weapon );

		attr_t attrs[ 3 + 2 + k_sticker_slots * 4 ];
		int count = 0;
		if ( w.m_kit > 0 )
			attrs[ count++ ] = { 6, static_cast< float >( w.m_kit ) };
		// also without a kit: the game appends a missing 7 / 8 itself, the list moves = drift, 29 reapplies in 0.5 s
		if ( w.m_kit > 0 || w.m_stattrak >= 0 || std::any_of( std::begin( w.m_sticker ), std::end( w.m_sticker ), []( int id ) { return id > 0; } ) ) {
			attrs[ count++ ] = { 7, static_cast< float >( w.m_seed ) };
			attrs[ count++ ] = { 8, w.m_wear };
		}
		if ( w.m_stattrak >= 0 ) {
			attrs[ count++ ] = { 80, int_bits( w.m_stattrak ) };
			attrs[ count++ ] = { 81, int_bits( 0 ) };
		}
		for ( int s = 0; s < k_sticker_slots; s++ ) {
			if ( w.m_sticker[ s ] <= 0 )
				continue;
			const auto base  = static_cast< std::uint16_t >( 113 + s * 4 );
			attrs[ count++ ] = { base, int_bits( w.m_sticker[ s ] ) };
			attrs[ count++ ] = { static_cast< std::uint16_t >( base + 1 ), w.m_sticker_wear[ s ] };
			attrs[ count++ ] = { static_cast< std::uint16_t >( base + 2 ), w.m_sticker_scale[ s ] };
			attrs[ count++ ] = { static_cast< std::uint16_t >( base + 3 ), w.m_sticker_rotate[ s ] };
		}
		seh( [ & ] {
			if ( w.m_knife && w.m_def )
				field< std::uint16_t >( item, o.def_index ) = w.m_def;

			field< std::int32_t >( item, o.quality ) = w.m_knife ? 3 : ( w.m_stattrak >= 0 ? 9 : st.m_backup.m_quality );
			set_identity( item, k_faux_id | handle_of( weapon ) );
			field< bool >( item, o.restore_material ) = true;
			field< bool >( item, o.initialized )      = true;
			field< bool >( item, o.initialized_tags ) = false;

			field< bool >( weapon, o.attrs_initialized )   = true;
			field< std::uint32_t >( weapon, o.xuid_low )   = 0;
			field< std::uint32_t >( weapon, o.xuid_high )  = 0;
			field< std::int32_t >( weapon, o.fb_paint )    = w.m_kit;
			field< std::int32_t >( weapon, o.fb_seed )     = w.m_seed;
			field< float >( weapon, o.fb_wear )            = w.m_wear;
			field< std::int32_t >( weapon, o.fb_stattrak ) = w.m_stattrak;

			char* name = reinterpret_cast< char* >( item + o.custom_name );
			strncpy_s( name, k_name_size, w.m_name[ 0 ] ? w.m_name : st.m_backup.m_name, _TRUNCATE );

			write_attrs( item, st, attrs, count );

			st.m_mesh = mesh_for( w );
			if ( w.m_model )
				s_set_model( weapon, w.m_model );
			if ( w.m_kit > 0 || w.m_model )
				set_mesh_mask( weapon, st.m_mesh );

			with_soc( item, [ & ] {
				regen( weapon, nullptr );
				if ( hud )
					apply_hud( hud, w, st.m_mesh );
			} );
		} );
		st.m_hud = hud ? handle_of( hud ) : k_no_handle;

		if ( st.m_log ) {
			st.m_log = false;
			log_attrs( item, w );
			// owner composites done +0x4a0 / building +0x4b8 ( RegenerateWeaponSkin 0x1814e8ff0 ): 0 / 0 = nothing built, skin stays stock
			int done = -1, building = -1;
			seh( [ & ] {
				done     = field< std::int32_t >( weapon, k_composite_owner + 0x4A0 );
				building = field< std::int32_t >( weapon, k_composite_owner + 0x4B8 );
			} );
			MESSAGE_INFO( "[f_skins] regenerate called weapon %p hud %p composites done %d building %d", weapon, hud, done, building );
		}
	}

	void restore_item( std::uint8_t* weapon, std::uint8_t* hud, item_state_t& st )
	{
		auto* item     = item_of( weapon );
		const auto& b  = st.m_backup;
		const bool swapped_model = st.m_applied.m_model && b.m_model[ 0 ];

		seh( [ & ] {
			field< std::uint16_t >( item, o.def_index )  = b.m_def;
			field< std::int32_t >( item, o.quality )     = b.m_quality;
			field< std::uint64_t >( item, o.item_id )    = b.m_item_id;
			field< std::uint32_t >( item, o.id_high )    = b.m_id_high;
			field< std::uint32_t >( item, o.id_low )     = b.m_id_low;
			field< std::uint32_t >( item, o.account_id ) = b.m_account_id;
			field< bool >( item, o.disallow_soc )        = false;
			field< bool >( item, o.initialized )         = b.m_initialized;
			strncpy_s( reinterpret_cast< char* >( item + o.custom_name ), k_name_size, b.m_name, _TRUNCATE );
			restore_attrs( item, st );

			field< bool >( weapon, o.attrs_initialized )   = b.m_attrs_initialized;
			field< std::uint32_t >( weapon, o.xuid_low )   = b.m_xuid_low;
			field< std::uint32_t >( weapon, o.xuid_high )  = b.m_xuid_high;
			field< std::int32_t >( weapon, o.fb_paint )    = b.m_fb_paint;
			field< std::int32_t >( weapon, o.fb_seed )     = b.m_fb_seed;
			field< float >( weapon, o.fb_wear )            = b.m_fb_wear;
			field< std::int32_t >( weapon, o.fb_stattrak ) = b.m_fb_stattrak;

			if ( swapped_model ) {
				s_set_model( weapon, b.m_model );
				if ( hud )
					s_set_model( hud, b.m_model );
			}

			set_mesh_mask( weapon, b.m_mesh_mask );
			if ( hud )
				set_mesh_mask( hud, b.m_mesh_mask );

			regen( weapon, hud );
			field< bool >( item, o.disallow_soc ) = b.m_disallow_soc;
		} );
	}

	// ---- gloves ----
	struct glove_want_t {
		std::uint16_t m_def = 0;
		int m_kit           = 0;
		float m_wear        = 0.f;
		int m_seed          = 0;
		bool operator==( const glove_want_t& ) const = default;
	};

	struct glove_state_t {
		item_state_t m_item{ };
		bool m_saved   = false;
		int m_clear    = 0;
		int m_update   = 0;
		glove_want_t m_applied{ };
	} g_glove{ };

	glove_want_t want_glove( )
	{
		glove_want_t w{ };
		if ( !GET_VARIABLE( PV( m_gloves_enable ), bool ) )
			return w;

		const int model = GET_VARIABLE( PV( m_gloves_model ), int );
		if ( model <= 0 || model >= k_glove_count )
			return w;

		w.m_def  = k_gloves[ model ];
		w.m_kit  = GET_VARIABLE( PV( m_gloves_paint_kit ), int );
		w.m_wear = GET_VARIABLE( PV( m_gloves_wear ), float );
		w.m_seed = GET_VARIABLE( PV( m_gloves_seed ), int );
		return w;
	}

	void restore_gloves( std::uint8_t* pawn )
	{
		if ( !g_glove.m_saved )
			return;

		auto* item    = pawn + o.econ_gloves;
		const auto& b = g_glove.m_item.m_backup;
		seh( [ & ] {
			field< std::uint16_t >( item, o.def_index ) = b.m_def;
			field< std::int32_t >( item, o.quality )    = b.m_quality;
			field< std::uint64_t >( item, o.item_id )    = b.m_item_id;
			field< std::uint32_t >( item, o.id_high )    = b.m_id_high;
			field< std::uint32_t >( item, o.id_low )     = b.m_id_low;
			field< std::uint32_t >( item, o.account_id ) = b.m_account_id;
			field< bool >( item, o.disallow_soc )        = b.m_disallow_soc;
			field< bool >( item, o.initialized )        = b.m_initialized;
			restore_attrs( item, g_glove.m_item );
			field< bool >( pawn, o.reapply_gloves ) = true;
		} );

		g_glove = { };
	}

	void run_gloves( std::uint8_t* pawn, bool force )
	{
		const glove_want_t w = want_glove( );
		auto* item           = pawn + o.econ_gloves;

		if ( !w.m_def ) {
			restore_gloves( pawn );
			return;
		}

		constexpr std::uint64_t k_glove_id = k_faux_id | 0x10;
		std::uint16_t current = 0;
		bool initialized      = false;
		if ( !seh( [ & ] {
			     current     = field< std::uint16_t >( item, o.def_index );
			     initialized = field< bool >( item, o.initialized ) && field< std::uint64_t >( item, o.item_id ) == k_glove_id;
			     if ( !g_glove.m_saved ) {
				     save_backup( g_glove.m_item.m_backup, nullptr, item );
				     g_glove.m_saved = true;
			     }
		     } ) )
			return;

		if ( force || !( w == g_glove.m_applied ) ) {
			if ( g_glove.m_applied.m_def && g_glove.m_applied.m_def != w.m_def )
				g_glove.m_clear = 2;
			if ( !( w == g_glove.m_applied ) )
				MESSAGE_INFO( "skins: gloves def %u kit %d (was def %u)", w.m_def, w.m_kit, current );
			g_glove.m_update                = 4;
			g_glove.m_applied               = w;
			g_glove.m_item.m_drift_left     = k_drift_bursts;
		} else if ( g_glove.m_clear <= 0 && g_glove.m_update <= 0 && ( current != w.m_def || !initialized ) && g_glove.m_item.m_drift_left > 0 ) {
			g_glove.m_update = 4;
			g_glove.m_item.m_drift_left--;
		}

		if ( g_glove.m_clear > 0 ) {
			g_glove.m_clear--;
			seh( [ & ] {
				field< std::uint16_t >( item, o.def_index ) = 0;
				field< bool >( item, o.initialized )        = false;
				field< bool >( pawn, o.reapply_gloves )     = true;
			} );
			return;
		}

		if ( g_glove.m_update <= 0 )
			return;
		g_glove.m_update--;

		attr_t attrs[ 3 ];
		int count = 0;
		if ( w.m_kit > 0 ) {
			attrs[ count++ ] = { 6, static_cast< float >( w.m_kit ) };
			attrs[ count++ ] = { 7, static_cast< float >( w.m_seed ) };
			attrs[ count++ ] = { 8, w.m_wear };
		}

		seh( [ & ] {
			field< std::uint16_t >( item, o.def_index ) = w.m_def;
			field< std::int32_t >( item, o.quality )    = 3;
			set_identity( item, k_glove_id );
			field< bool >( item, o.disallow_soc )       = true;
			field< bool >( item, o.restore_material )   = true;
			write_attrs( item, g_glove.m_item, attrs, count );
			field< bool >( item, o.initialized ) = true;
			s_body_group( pawn, "first_or_third_person", 1 );
			field< bool >( pawn, o.reapply_gloves ) = true;
		} );
	}

	// ---- agents ----
	struct agent_state_t {
		std::string m_applied{ };
		std::string m_original{ };
		std::string m_original_arms{ };
		bool m_custom = false;
		int m_frames  = 0;
	} g_agent{ };

	// custom = loose model from the menu list: arms get it too
	std::string want_agent( int team, bool& custom )
	{
		custom = false;
		if ( !GET_VARIABLE( g_variables.m_agent_enable, bool ) || ( team != 2 && team != 3 ) )
			return { };

		const bool t             = team == 2;
		const std::string chosen = GET_VARIABLE( t ? g_variables.m_agent_t_custom : g_variables.m_agent_ct_custom, std::string );
		if ( !chosen.empty( ) && GET_VARIABLE( g_variables.m_agent_custom_models, bool ) ) {
			custom = true;
			return chosen;
		}

		const int index = GET_VARIABLE( t ? g_variables.m_agent_t : g_variables.m_agent_ct, int );
		return index > 0 && index < n_skins::AGENT_NAME_COUNT && k_agent_models[ index ] ? k_agent_models[ index ] : std::string( );
	}

	// true = model changed this frame ( gloves need a reapply after SetModel )
	bool run_agent( std::uint8_t* pawn, int team, bool force )
	{
		bool custom            = false;
		const std::string want = want_agent( team, custom );
		auto* arms             = hud_arms_of( pawn );

		if ( want.empty( ) ) {
			if ( g_agent.m_applied.empty( ) )
				return false;

			if ( !g_agent.m_original.empty( ) ) {
				const std::string original = g_agent.m_original, original_arms = g_agent.m_original_arms;
				const bool had_arms        = g_agent.m_custom;
				seh( [ & ] {
					set_pawn_model( pawn, original.c_str( ) );
					if ( had_arms && arms && !original_arms.empty( ) )
						s_set_model( arms, original_arms.c_str( ) );
				} );
			}
			g_agent = { };
			return true;
		}

		// once per pawn, before our first SetModel ( model name format may differ from our path, never compare )
		if ( g_agent.m_original.empty( ) ) {
			const char* current     = model_name_of( pawn );
			const char* arms_model  = arms ? model_name_of( arms ) : nullptr;
			g_agent.m_original      = current ? current : "";
			g_agent.m_original_arms = arms_model ? arms_model : "";
		}

		if ( force || want != g_agent.m_applied ) {
			if ( want != g_agent.m_applied )
				MESSAGE_INFO( "skins: agent %s (original %s)", want.c_str( ), g_agent.m_original.c_str( ) );
			g_agent.m_frames = k_reapply_frames;
		}

		if ( g_agent.m_frames <= 0 )
			return false;
		g_agent.m_frames--;

		precache( want.c_str( ) );
		seh( [ & ] {
			set_pawn_model( pawn, want.c_str( ) );
			if ( custom && arms )
				s_set_model( arms, want.c_str( ) );
		} );

		const bool changed = g_agent.m_applied != want;
		g_agent.m_applied  = want;
		g_agent.m_custom   = custom;
		return changed;
	}

	// ---- frame ----
	std::uint32_t g_last_pawn  = k_no_handle;
	int g_last_team            = 0;
	float g_last_spawn         = 0.f;
	std::atomic< bool > g_restore_done{ false };

	void restore_items( std::uint8_t* pawn )
	{
		for ( auto& [ handle, st ] : g_items ) {
			auto* weapon = by_handle( handle );
			if ( weapon && safe_to_modify( weapon ) )
				restore_item( weapon, pawn ? hud_weapon_of( pawn, handle ) : nullptr, st );
		}
		g_items.clear( );
	}

	void restore_all( std::uint8_t* pawn )
	{
		if ( pawn )
			sync_knife_skeleton( pawn, nullptr, nullptr );
		restore_skel_patch( );
		restore_items( pawn );

		if ( pawn ) {
			restore_gloves( pawn );
			if ( !g_agent.m_applied.empty( ) && !g_agent.m_original.empty( ) ) {
				const std::string original = g_agent.m_original;
				seh( [ & ] { set_pawn_model( pawn, original.c_str( ) ); } );
			}
		}
		g_glove = { };
		g_agent = { };
	}

	/* demo: your own player in the match, by steam id, whoever is on screen */
	std::uint8_t* own_demo_pawn( )
	{
		static const std::uint64_t own_id = [ ]( ) -> std::uint64_t {
			const HMODULE steam = GetModuleHandleA( "steam_api64.dll" );
			const auto user     = steam ? reinterpret_cast< void* ( * )( ) >( GetProcAddress( steam, "SteamAPI_SteamUser_v023" ) ) : nullptr;
			const auto get_id   = steam ? reinterpret_cast< std::uint64_t ( * )( void* ) >( GetProcAddress( steam, "SteamAPI_ISteamUser_GetSteamID" ) ) : nullptr;
			void* const self    = user && get_id ? user( ) : nullptr;
			return self ? get_id( self ) : 0;
		}( );
		static const std::uint32_t pawn_offset = SchemaManager::FindOffsetIn( "CCSPlayerController", "m_hPlayerPawn" );
		if ( !own_id || !pawn_offset || !EntitySystem::pEntitySystem )
			return nullptr;
		for ( int i = 1; i <= 64; i++ ) {
			C_BaseEntity* const controller = EntitySystem::GetEntityByIndex( i );
			if ( controller && controller->IsEntityPlayerController( ) && field< std::uint64_t >( controller, o.steam_id ) == own_id )
				return by_handle( field< std::uint32_t >( controller, pawn_offset ) );
		}
		return nullptr;
	}

	std::uint8_t* local_pawn( )
	{
		if ( Interfaces::pEngineClient && Interfaces::pEngineClient->IsPlayingDemo( ) ) {
			if ( auto* own = own_demo_pawn( ) )
				return identity_of( own ) ? own : nullptr;
			if ( C_CSPlayerPawn::DemoWatchMode( ) )
				return nullptr;
		}
		auto* pawn = reinterpret_cast< std::uint8_t* >( C_CSPlayerPawn::GetLocalPlayer( ) );
		return valid_ptr( pawn ) && identity_of( pawn ) ? pawn : nullptr;
	}

	void run_weapons( std::uint8_t* pawn, std::uint32_t pawn_handle, bool force )
	{
		const auto services = field< std::uint8_t* >( pawn, o.weapon_services );
		const auto* list    = valid_ptr( services ) ? reinterpret_cast< utl_vector_t* >( services + o.my_weapons ) : nullptr;
		const auto* handles = list ? static_cast< const std::uint32_t* >( list->m_memory ) : nullptr;
		const int size      = list && valid_ptr( handles ) && list->m_size > 0 && list->m_size <= 64 ? list->m_size : 0;

		std::uint32_t seen[ 64 ];
		int seen_count  = 0;
		bool have_knife = false;

		for ( int i = 0; i < size; i++ ) {
			const std::uint32_t handle = handles[ i ];
			auto* weapon               = by_handle( handle );
			if ( !weapon || field< std::uint32_t >( weapon, o.owner_entity ) != pawn_handle )
				continue;

			seen[ seen_count++ ] = handle;
			if ( !safe_to_modify( weapon ) )
				continue;

			auto* item         = item_of( weapon );
			const auto found   = g_items.find( handle );
			const bool tracked = found != g_items.end( );
			const std::uint16_t def = tracked ? found->second.m_backup.m_def : field< std::uint16_t >( item, o.def_index );
			const bool knife        = is_knife_def( def );
			const want_t want       = knife ? want_knife( ) : want_weapon( def );

			if ( knife ) {
				have_knife = true;
				sync_knife_skeleton( pawn, hud_weapon_of( pawn, handle ), want.m_anim_model );
				set_hands_knife( weapon, hud_arms_of( pawn ), want.m_anim_def ? want.m_anim_def : want.m_def );
			}

			if ( !want.m_on ) {
				if ( tracked ) {
					restore_item( weapon, hud_weapon_of( pawn, handle ), found->second );
					g_items.erase( found );
				}
				continue;
			}

			auto& st = g_items[ handle ];
			if ( !tracked && !seh( [ & ] { save_backup( st.m_backup, weapon, item ); } ) ) {
				g_items.erase( handle );
				continue;
			}

			const std::uint16_t want_def = want.m_def ? want.m_def : st.m_backup.m_def;
			const bool drift = field< std::uint16_t >( item, o.def_index ) != want_def || field< std::uint64_t >( item, o.item_id ) != ( k_faux_id | handle ) ||
			                   field< std::int32_t >( weapon, o.fb_paint ) != want.m_kit || !field< bool >( item, o.initialized ) ||
			                   ( st.m_our_attrs && attr_vector_of( item )->m_memory != st.m_our_attrs );

			if ( force || !( want == st.m_applied ) ) {
				if ( !( want == st.m_applied ) )
					MESSAGE_INFO( "skins: weapon %u def %u -> %u kit %d seed %d wear %.4f st %d", handle & 0x7FFF, def, want_def, want.m_kit, want.m_seed,
					              want.m_wear, want.m_stattrak );
				st.m_frames      = k_reapply_frames;
				st.m_drift_left  = k_drift_bursts;
				st.m_dirty       = true;
				st.m_log         = true;
				st.m_log_children = true;
			} else if ( drift && st.m_frames <= 0 && st.m_drift_left > 0 ) {
				st.m_frames = k_reapply_frames;
				st.m_dirty  = true;
				st.m_drift_left--;
			}

			// each regen restarts the composite build: apply once, then within the window only when the game reset our fields
			const bool window = st.m_frames > 0;
			if ( window )
				st.m_frames--;

			if ( st.m_dirty || ( window && drift ) ) {
				if ( !st.m_dirty )
					MESSAGE_INFO( "[f_skins] weapon %u drifted inside window, reapplying", handle & 0x7FFF );
				st.m_dirty = false;

				if ( want.m_model )
					precache( want.m_model );

				apply_item( weapon, hud_weapon_of( pawn, handle ), st, want );
				st.m_applied = want;
				continue;
			}

			auto* hud = hud_weapon_of( pawn, handle );
			if ( hud && handle_of( hud ) != st.m_hud && safe_to_modify( hud ) ) {
				st.m_hud         = handle_of( hud );
				st.m_model_fixes = 0;
				MESSAGE_INFO( "[f_skins] hud weapon %u appeared for weapon %u, applying", st.m_hud & 0x7FFF, handle & 0x7FFF );
				seh( [ & ] { with_soc( item, [ & ] { apply_hud( hud, want, st.m_mesh ); } ); } );
			} else if ( hud && ( want.m_kit > 0 || want.m_model ) ) {
				// weapon switch resets the hud mesh group ( velocity re-sets it on every switch )
				const auto state = model_state_of( hud );
				if ( state && field< std::uint64_t >( state, o.mesh_mask ) != st.m_mesh )
					seh( [ & ] { set_mesh_mask( hud, st.m_mesh ); } );

				// vdata names the stock knife model: if the game ever puts that one back, ours again ( capped, each one is a regen )
				const char* model = model_name_of( hud );
				if ( want.m_model && model && std::strcmp( model, want.m_model ) != 0 && st.m_model_fixes < 3 && safe_to_modify( hud ) ) {
					st.m_model_fixes++;
					MESSAGE_INFO( "[f_skins] hud weapon %u model is '%s', set ours again", st.m_hud & 0x7FFF, model );
					seh( [ & ] { with_soc( item, [ & ] { apply_hud( hud, want, st.m_mesh ); } ); } );
				}
			}

			if ( st.m_log_children && !window ) {
				st.m_log_children = false;
				log_children( "weapon", weapon );
				log_children( "hud weapon", hud );
			}
		}

		if ( !have_knife )
			set_hands_knife( nullptr, nullptr, 0 );

		for ( auto it = g_items.begin( ); it != g_items.end( ); ) {
			if ( std::find( seen, seen + seen_count, it->first ) != seen + seen_count ) {
				++it;
				continue;
			}

			// dropped / removed: undo on the entity if it still exists, never keep writing to it
			if ( auto* weapon = by_handle( it->first ); weapon && safe_to_modify( weapon ) )
				restore_item( weapon, nullptr, it->second );
			it = g_items.erase( it );
		}
	}

	void run_frame( )
	{
		auto* pawn = local_pawn( );

		if ( g_ctx.m_unloading ) {
			if ( !g_restore_done ) {
				restore_all( pawn );
				run_old_models( false );
				g_restore_done = true;
			}
			return;
		}

		if ( !pawn )
			return;

		const int team = field< std::uint8_t >( pawn, o.team );
		g_local_is_t   = team == 2;

		const std::uint32_t pawn_handle = handle_of( pawn );

		// dead: weapon list is empty, run_weapons only undoes the guns we dropped
		if ( field< int >( pawn, o.health ) <= 0 ) {
			if ( !g_items.empty( ) )
				run_weapons( pawn, pawn_handle, false );
			// velocity: client death cleanup reads GetSOCData without a null check, never leave DisallowSOC on a dead player's guns
			for ( const auto& entry : g_items ) {
				auto* weapon   = by_handle( entry.first );
				const bool soc = entry.second.m_backup.m_disallow_soc;
				if ( weapon )
					seh( [ & ] { field< bool >( item_of( weapon ), o.disallow_soc ) = soc; } );
			}
			return;
		}

		if ( auto* controller = by_handle( field< std::uint32_t >( pawn, o.controller ) ) )
			g_account_id = static_cast< std::uint32_t >( field< std::uint64_t >( controller, o.steam_id ) );

		const float spawn               = field< float >( pawn, o.spawn_time );

		// update button: back to stock this tick, fresh backup + apply next tick ( same path as drop / pick up )
		if ( g_skins.m_full_update && safe_to_modify( pawn ) ) {
			g_skins.m_full_update = false;
			MESSAGE_INFO( "[f_skins] full update: %d items + gloves to stock, reapply next tick", static_cast< int >( g_items.size( ) ) );
			restore_items( pawn );
			restore_gloves( pawn );
			g_skins.m_forcing_update = true;
			return;
		}

		bool force = g_skins.m_forcing_update;
		g_skins.m_forcing_update = false;

		if ( pawn_handle != g_last_pawn || team != g_last_team || spawn != g_last_spawn ) {
			if ( pawn_handle != g_last_pawn ) {
				g_glove = { };
				g_agent = { };
			}
			g_last_pawn  = pawn_handle;
			g_last_team  = team;
			g_last_spawn = spawn;
			force        = true;
		}

		if ( !safe_to_modify( pawn ) )
			return;

		const bool agent_changed = run_agent( pawn, team, force );
		if ( g_paint_ok )
			publish_paint_rules( );
		run_weapons( pawn, pawn_handle, force );
		run_gloves( pawn, force || agent_changed );
	}

	// shutdown: models still loaded, undo the skeleton patch. init: old models may be gone, only forget it
	void reset_level( bool shutdown )
	{
		// entities and their attribute arrays die with the level ( game frees ours too )
		if ( shutdown )
			seh( [ ] { restore_skel_patch( ); } );
		g_skel_patch = { };
		g_skel_model = nullptr;
		g_skel_anim  = nullptr;
		set_hands_knife( nullptr, nullptr, 0 );
		g_items.clear( );
		g_old_models.clear( );
		g_glove = { };
		g_agent = { };
		g_precached.clear( );
		g_last_pawn  = k_no_handle;
		g_last_team  = 0;
		g_last_spawn = 0.f;
	}
}

const char* n_skins_econ::knife_class( std::uint16_t def )
{
	for ( const knife_t& knife : k_knives )
		if ( def && knife.m_def == def )
			return knife.m_class;
	return nullptr;
}

void f_skins::setup( )
{
	const auto scan = []( const char* name, const char* module, const char* pattern ) -> void* {
		void* hit = Utils::Memory::SignatureScan( module, pattern );
		if ( !hit )
			MESSAGE_ERROR( "skins: pattern %s not found", name );
		return hit;
	};

	s_set_model  = reinterpret_cast< set_model_fn >( scan( "SetModel", "client.dll", "40 53 48 83 EC ? 48 8B D9 4C 8B C2 48 8B 0D ? ? ? ? 48 8D 54 24" ) );
	s_apply_econ = reinterpret_cast< apply_econ_fn >(
		scan( "ApplyEconCustomization", "client.dll", "48 89 5C 24 08 57 48 83 EC 20 8B FA 48 8B D9 E8 ? ? ? ? 48 8B CB E8 ? ? ? ? 48 85 C0" ) );
	s_regen = reinterpret_cast< regen_fn >( scan( "RegenerateWeaponSkin", "client.dll",
	                                               "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 56 41 57 48 83 EC 20 44 0F B6 F2 48 8B F9 E8 ? ? ? ? 45 33 FF" ) );
	s_create_composite = reinterpret_cast< create_composite_fn >(
		scan( "CreateWeaponComposite", "client.dll",
	          "48 85 C9 0F 84 ? ? ? ? 55 56 57 41 56 41 57 48 8D AC 24 ? ? ? ? 48 81 EC ? ? ? ? 48 8B 05 ? ? ? ? 45 0F B6 F9 45 0F B6 F0" ) );
	s_has_custom = reinterpret_cast< has_custom_fn >(
		scan( "ItemHasCustomVisuals", "client.dll",
	          "40 53 48 83 EC 20 48 8B D9 48 85 C9 75 08 32 C0 48 83 C4 20 5B C3 48 8D 0D ? ? ? ? FF 15 ? ? ? ? 48 83 38 00" ) );
	s_rebind    = reinterpret_cast< rebind_fn >(
		scan( "RebuildSecondarySkeletons", "client.dll", "48 89 4C 24 08 55 53 48 8B EC 48 83 EC 78 48 83 B9 50 04 00 00 00 48 8B D9 0F 84 ? ? ? ? 48 89 7C 24 70" ) );
	s_mesh_mask = reinterpret_cast< mesh_mask_fn >(
		scan( "SetMeshGroupMask", "client.dll", "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8D 99 ? ? ? ? 48 8B 71" ) );
	s_body_group = reinterpret_cast< body_group_fn >( scan( "SetBodyGroup", "client.dll",
	                                                        "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 41 8B F8 48 8B F2 48 8B D9 E8 ? ? ? ? 48 85 C0 74 ? 48 8B D6 48 8B C8 E8" ) );

	if ( const HMODULE tier0 = GetModuleHandleA( "tier0.dll" ) ) {
		s_alloc  = reinterpret_cast< alloc_fn >( GetProcAddress( tier0, "MemAlloc_AllocFunc" ) );
		s_free   = reinterpret_cast< free_fn >( GetProcAddress( tier0, "MemAlloc_FreeFunc" ) );
		s_symbol = reinterpret_cast< symbol_fn >( GetProcAddress( tier0, "_MakeGlobalSymbol" ) );
		s_insert = reinterpret_cast< insert_fn >( GetProcAddress( tier0, "?Insert@CBufferString@@QEAAPEBDHPEBDH_N@Z" ) );
	}
	s_resource_system = n_skins_econ::create_interface( "resourcesystem.dll", "ResourceSystem013" );

	g_offsets_ok = resolve_offsets( ) && s_set_model && s_apply_econ && s_regen && s_mesh_mask && s_body_group && s_alloc && s_free;
	if ( !g_offsets_ok ) {
		MESSAGE_ERROR( "skins: disabled, missing pattern / export / schema field" );
		return;
	}
	g_paint_ok = n_skins_paint::setup( );
	HooksManager::CreateHook( "WeaponUsesLegacyModel", "client.dll",
	                          "48 83 EC 28 48 8B 05 ? ? ? ? 8B 50 58 83 FA 01 74 ? 85 D2 74 ? 48 81 C1 ? ? ? ? 74 ? E8 ? ? ? ? 48 85 C0 74 ? 80 B8 AE 00 00 00 00",
	                          false, &o_uses_legacy, reinterpret_cast< void* >( hk_uses_legacy ) );

	// both or none: the name without the seed skip leaves stock clips on the custom knife after a weapon switch
	if ( !s_symbol ) {
		MESSAGE_ERROR( "[knife_anim] tier0 _MakeGlobalSymbol missing, knife clips stay stock" );
	} else if ( HooksManager::CreateHook( "HandsGraphSeed", "client.dll",
	                                    "48 89 5C 24 08 57 48 83 EC 20 48 8B F9 48 8B DA 48 8B 89 ? ? ? ? 48 8B 01 FF 50 70 48 85 C0 74 07 48 8B 80 ? ? ? ? 48 8B 88",
	                                    false, &o_seed, reinterpret_cast< void* >( hk_seed ) ) )
		HooksManager::CreateHook( "ReflectWeaponState", "client.dll",
		                          "40 55 53 57 41 56 41 57 48 8D 6C 24 C9 48 81 EC A0 00 00 00 48 8D 05 ? ? ? ? 48 C7 45 CF B6 00 00 00", false, &o_reflect,
		                          reinterpret_cast< void* >( hk_reflect ) );
}

void f_skins::shutdown( )
{
	if ( !g_offsets_ok )
		return;

	// restore runs on the game thread in FSN ( m_unloading is set before Destroy ); give it a frame or two
	for ( int i = 0; i < 50 && !g_restore_done; i++ )
		std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) );
}

// stage 7 = FRAME_NET_UPDATE_POSTDATAUPDATE_END ( client FSN 0x180b67ea0 jump table ), called before the original: entities already updated
void f_skins::on_frame_stage( int stage )
{
	if ( !g_offsets_ok || ( stage != 7 && !g_ctx.m_unloading ) )
		return;

	run_frame( );
	// not in run_frame: also dead / spectating / demo
	if ( !g_ctx.m_unloading )
		run_old_models( GET_VARIABLE( g_variables.m_old_weapon_models, bool ) );
}

void f_skins::on_override_view( CViewSetup* ) { }
void f_skins::on_paint( ) { }
void f_skins::on_render( ImDrawList* ) { }
void f_skins::on_create_move( CUserCmd* ) { }
void f_skins::on_event( void*, const char* ) { }
void f_skins::on_level_init( const char* ) { reset_level( false ); }
void f_skins::on_level_shutdown( ) { reset_level( true ); }
