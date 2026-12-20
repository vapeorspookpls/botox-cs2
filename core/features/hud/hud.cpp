#include "hud.h"
#include "../oldhuds/oldhuds.h"
#include "../view/view.h"
#include "vp_hud.h"

#include <chrono>
#include <cstring>
#include <thread>

namespace
{
	std::mutex g_frame_mutex;
	n_hud::frame_t g_frame{ };

	Vector3D g_view_angles{ }, g_view_origin{ };
	std::mutex g_view_mutex;

	/* hazard: line ray only ( CRay hull layout unverified, lua_api.cpp ) */
	bool seh_trace( const Vector3D& start, const Vector3D& end, const std::uint64_t mask, CGameTrace* trace )
	{
		__try {
			CRay ray{ };
			CTraceFilter filter{ C_CSPlayerPawn::GetLocalPlayer( ), mask, 3, 15 };
			return TraceManager::TraceShape( start, end, &ray, &filter, trace );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	/* getters copy key+4 too: m_pad must be 0 */
	struct key_symbol_t {
		std::uint32_t m_hash;
		std::uint32_t m_pad;
		const char* m_name;
	};

	/* tier1 MurmurHash2LowerCase, GameEventKeySymbol_t seed */
	std::uint32_t murmur2_lower( const char* text, const std::uint32_t seed )
	{
		char lower[ 128 ]{ };
		std::uint32_t length = 0;
		for ( ; text[ length ] && length < sizeof( lower ) - 1; ++length ) {
			const char c    = text[ length ];
			lower[ length ] = c >= 'A' && c <= 'Z' ? static_cast< char >( c + 32 ) : c;
		}

		constexpr std::uint32_t m = 0x5bd1e995;
		std::uint32_t h           = seed ^ length;
		const auto* data          = reinterpret_cast< const unsigned char* >( lower );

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

	/* IGameEvent vtable 7 = GetInt( key, default ), 18 = pawn handle via hidden out ptr ( event, out, key ) */
	int seh_event_int( void* event, const key_symbol_t* key, const int fallback )
	{
		__try {
			return reinterpret_cast< int ( * )( void*, const key_symbol_t*, int ) >( ( *static_cast< void*** >( event ) )[ 7 ] )( event, key, fallback );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return fallback;
		}
	}

	std::uint32_t seh_event_pawn( void* event, const key_symbol_t* key )
	{
		std::uint32_t handle = 0xFFFFFFFFu;
		__try {
			reinterpret_cast< std::uint32_t* ( * )( void*, std::uint32_t*, const key_symbol_t* ) >( ( *static_cast< void*** >( event ) )[ 18 ] )( event, &handle,
			                                                                                                                                  key );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			handle = 0xFFFFFFFFu;
		}
		return handle;
	}

	bool seh_bone( void* bones, const int bone, float* out )
	{
		__try {
			std::memcpy( out, static_cast< const char* >( bones ) + static_cast< std::size_t >( bone ) * 0x20, sizeof( float ) * 3 );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	std::string safe_name( const char* name )
	{
		if ( !name || IsBadStringPtrA( name, 128 ) )
			return { };
		return std::string( name, strnlen( name, 127 ) );
	}

	CCSPlayerController* controller_of( C_BaseEntity* pawn )
	{
		const std::uint32_t* handle = n_hud::field< std::uint32_t >( pawn, "C_BasePlayerPawn", "m_hController" );
		C_BaseEntity* entity        = handle ? n_hud::from_handle( *handle ) : nullptr;
		return entity && entity->IsEntityPlayerController( ) ? reinterpret_cast< CCSPlayerController* >( entity ) : nullptr;
	}

	int team_of( void* entity )
	{
		const std::uint8_t* team = n_hud::field< std::uint8_t >( entity, "C_BaseEntity", "m_iTeamNum" );
		return team ? *team : 0;
	}

	std::uint64_t steam_id_of( void* controller )
	{
		const std::uint64_t* id = n_hud::field< std::uint64_t >( controller, "CBasePlayerController", "m_steamID" );
		return id ? *id : 0;
	}

	/* cs2 ObserverMode_t ( none fixed in_eye chase roaming directed ) -> csgo numbering */
	int csgo_obs_mode( const int mode )
	{
		switch ( mode ) {
		case 1: return n_hud::obs_fixed;
		case 2: return n_hud::obs_in_eye;
		case 3: return n_hud::obs_chase;
		case 4: return n_hud::obs_roaming;
		case 5: return n_hud::obs_in_eye;
		default: return n_hud::obs_none;
		}
	}

	bool is_sniper( C_CSPlayerPawn* pawn )
	{
		CPlayer_WeaponServices* services = pawn->GetWeaponServices( );
		if ( !services )
			return false;
		C_BaseEntity* weapon = EntitySystem::GetEntityByHandle( services->GetWeaponHandle( ) );
		if ( !weapon )
			return false;
		const int index = weapon->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( );
		/* awp, g3sg1, scar20, ssg08 */
		return index == 9 || index == 11 || index == 38 || index == 40;
	}

	/* never enemies' targets: spectators of you or of your team only */
	void build_game( n_hud::game_t& game )
	{
		game.m_in_game = Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( ) && EntitySystem::pEntitySystem;
		if ( !game.m_in_game )
			return;

		game.m_map = n_oldhuds::map( );

		CCSPlayerController* local_controller = CCSPlayerController::GetLocalPlayer( );
		C_CSPlayerPawn* local_pawn            = C_CSPlayerPawn::GetLocalPlayer( );
		if ( !local_controller || !local_pawn )
			return;

		game.m_local          = true;
		game.m_alive          = local_pawn->GetHealth( ) > 0;
		game.m_local_team     = team_of( local_controller );
		game.m_local_steam_id = steam_id_of( local_controller );
		game.m_local_name     = safe_name( local_controller->GetName( ) );

		if ( const bool* scoped = n_hud::field< bool >( local_pawn, "C_CSPlayerPawn", "m_bIsScoped" ) )
			game.m_scoped = *scoped;
		if ( const int* ping = n_hud::field< int >( local_controller, "CCSPlayerController", "m_iPing" ) )
			game.m_ping = *ping;
		game.m_shots_fired = local_pawn->GetShotsFired( );

		const Vector3D velocity = local_pawn->GetAbsVelocity( );
		game.m_velocity[ 0 ]    = velocity.x;
		game.m_velocity[ 1 ]    = velocity.y;
		game.m_velocity[ 2 ]    = velocity.z;
		game.m_speed            = std::sqrt( velocity.x * velocity.x + velocity.y * velocity.y );
		game.m_sniper           = game.m_alive && is_sniper( local_pawn );
		game.m_flags            = local_pawn->GetFlags( );

		/* FindOffsetIn: GetOffset inserts on a miss; class moved Base -> Pawn across builds */
		static const std::uint32_t id_off = [ ] {
			const std::uint32_t o = SchemaManager::FindOffsetIn( "C_CSPlayerPawn", "m_iIDEntIndex" );
			return o ? o : SchemaManager::FindOffsetIn( "C_CSPlayerPawnBase", "m_iIDEntIndex" );
		}( );
		const int id = id_off ? *reinterpret_cast< const int* >( reinterpret_cast< std::uintptr_t >( local_pawn ) + id_off ) : 0;
		if ( id > 0 ) {
			game.m_id_target = id;
			C_BaseEntity* target = EntitySystem::GetEntityByIndex( id );
			game.m_id_enemy = target && target->IsEntityPlayer( ) && target->IsEntityAlive( ) && target->GetTeamNum( ) != local_pawn->GetTeamNum( );
		}

		for ( int i = 1; i <= 64; ++i ) {
			C_BaseEntity* entity = EntitySystem::GetEntityByIndex( i );
			if ( !entity || !entity->IsEntityPlayerController( ) )
				continue;

			if ( reinterpret_cast< void* >( entity ) == local_controller ) {
				game.m_local_index = i;
				continue;
			}

			const bool* alive = n_hud::field< bool >( entity, "CCSPlayerController", "m_bPawnIsAlive" );
			if ( !alive || *alive )
				continue;

			const std::uint32_t* observer_handle = n_hud::field< std::uint32_t >( entity, "CCSPlayerController", "m_hObserverPawn" );
			C_BaseEntity* observer               = observer_handle ? n_hud::from_handle( *observer_handle ) : nullptr;
			void** services                      = n_hud::field< void* >( observer, "C_BasePlayerPawn", "m_pObserverServices" );
			if ( !services || !*services )
				continue;

			const std::uint32_t* target_handle = n_hud::field< std::uint32_t >( *services, "CPlayer_ObserverServices", "m_hObserverTarget" );
			const std::uint8_t* mode           = n_hud::field< std::uint8_t >( *services, "CPlayer_ObserverServices", "m_iObserverMode" );
			C_BaseEntity* target               = target_handle ? n_hud::from_handle( *target_handle ) : nullptr;
			if ( !target )
				continue;

			CCSPlayerController* target_controller = controller_of( target );
			const bool watching_local              = target == reinterpret_cast< C_BaseEntity* >( local_pawn );
			const int target_team                  = target_controller ? team_of( target_controller ) : team_of( target );
			if ( !watching_local && target_team != game.m_local_team )
				continue;

			n_hud::spectator_t spectator{ };
			spectator.m_name               = safe_name( reinterpret_cast< CCSPlayerController* >( entity )->GetName( ) );
			spectator.m_index              = i;
			spectator.m_team               = team_of( entity );
			spectator.m_steam_id           = steam_id_of( entity );
			spectator.m_fake_player        = spectator.m_steam_id == 0;
			spectator.m_obs_mode           = csgo_obs_mode( mode ? *mode : 0 );
			spectator.m_watching_local     = watching_local;
			spectator.m_target_alive       = target->GetHealth( ) > 0;
			spectator.m_target_team        = target_team;
			spectator.m_target_name        = target_controller ? safe_name( target_controller->GetName( ) ) : std::string( );
			spectator.m_target_steam_id    = target_controller ? steam_id_of( target_controller ) : 0;
			spectator.m_target_fake_player = spectator.m_target_steam_id == 0;
			if ( const bool* hltv = n_hud::field< bool >( entity, "CBasePlayerController", "m_bIsHLTV" ) )
				spectator.m_hltv = *hltv;

			for ( int j = 1; j <= 64; ++j )
				if ( target_controller && EntitySystem::GetEntityByIndex( j ) == reinterpret_cast< C_BaseEntity* >( target_controller ) ) {
					spectator.m_target_index = j;
					break;
				}

			game.m_spectators.push_back( std::move( spectator ) );
		}
	}

	std::atomic< bool > g_release_requested{ false }, g_released{ false };
}

void n_hud::publish( frame_t&& frame )
{
	std::lock_guard lock( g_frame_mutex );
	g_frame = std::move( frame );
}

n_hud::frame_t n_hud::snapshot( )
{
	std::lock_guard lock( g_frame_mutex );
	return g_frame;
}

int n_hud::event_int( void* event, const char* key, const int fallback )
{
	const key_symbol_t symbol{ murmur2_lower( key, 0x31415926 ), 0u, key };
	return event ? seh_event_int( event, &symbol, fallback ) : fallback;
}

std::uint32_t n_hud::event_pawn( void* event, const char* key )
{
	const key_symbol_t symbol{ murmur2_lower( key, 0x31415926 ), 0u, key };
	return event ? seh_event_pawn( event, &symbol ) : 0xFFFFFFFFu;
}

C_BaseEntity* n_hud::from_handle( const std::uint32_t handle )
{
	return handle != 0xFFFFFFFFu && EntitySystem::pEntitySystem ? EntitySystem::GetEntityByHandle( C_BaseHandle( handle ) ) : nullptr;
}

bool n_hud::bone_position( C_BaseEntity* pawn, const int bone, Vector3D& out )
{
	CGameSceneNode* node = pawn ? pawn->GetSceneNode( ) : nullptr;
	if ( !node )
		return false;
	void* bones = node->GetModelState( ).GetBoneData;
	float xyz[ 3 ]{ };
	if ( !bones || !seh_bone( bones, bone, xyz ) || ( xyz[ 0 ] == 0.f && xyz[ 1 ] == 0.f && xyz[ 2 ] == 0.f ) )
		return false;
	out = Vector3D( xyz[ 0 ], xyz[ 1 ], xyz[ 2 ] );
	return true;
}

bool n_hud::world_to_screen( const Vector3D& world, ImVec2& out )
{
	Vector2D screen{ };
	if ( !Math::WorldToScreen( world, screen ) )
		return false;
	/* Math::WorldToScreen already mirrors ( flip world ) and undoes the overlay stretch */
	out = ImVec2( screen.x, screen.y );
	return true;
}

bool n_hud::trace_line( const Vector3D& start, const Vector3D& end, const std::uint64_t mask, trace_hit_t& out )
{
	out = { };
	CGameTrace trace{ };
	if ( !seh_trace( start, end, mask, &trace ) )
		return false;
	out.m_fraction = trace.Fraction;
	out.m_end      = trace.Position;
	out.m_normal   = trace.Normal;
	return true;
}

void n_hud::view_vectors( Vector3D& right, Vector3D& up, Vector3D& origin )
{
	Vector3D angles{ };
	{
		std::lock_guard lock( g_view_mutex );
		angles = g_view_angles;
		origin = g_view_origin;
	}
	const float pitch = angles.x * 3.14159265f / 180.f, yaw = angles.y * 3.14159265f / 180.f;
	const float sp = std::sin( pitch ), cp = std::cos( pitch ), sy = std::sin( yaw ), cy = std::cos( yaw );
	right = Vector3D( sy, -cy, 0.f );
	up    = Vector3D( sp * cy, sp * sy, cp );
}

double n_hud::now_seconds( )
{
	return std::chrono::duration< double >( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
}

void n_hud::draw_prims( ImDrawList* list, const frame_t& frame )
{
	for ( const prim_t& prim : frame.m_prims ) {
		switch ( prim.m_kind ) {
		case prim_t::circle: list->AddCircleFilled( prim.m_pos, prim.m_radius, prim.m_color, 16 ); break;
		case prim_t::rect: list->AddRectFilled( prim.m_pos, prim.m_max, prim.m_color ); break;
		case prim_t::shape: n_particle_shape::fill( list, prim.m_pos, prim.m_radius, prim.m_spin, prim.m_color, prim.m_shape ); break;
		case prim_t::glow: {
			/* kfx_ps glow rings: r 0.4 / 1 / 1.7 / 2.8 at alpha 1 / 0.5 / 0.16 / 0, quad spans 2.8 */
			const float alpha = static_cast< float >( ( prim.m_color >> IM_COL32_A_SHIFT ) & 0xFF ) / 255.f;
			const ImU32 rgb   = prim.m_color & ~IM_COL32_A_MASK;
			const auto ring   = [ & ]( const float r, const float a ) {
                list->AddCircleFilled( prim.m_pos, prim.m_radius * r / 2.8f, rgb | ( static_cast< ImU32 >( a * alpha * 255.f ) << IM_COL32_A_SHIFT ), 20 );
			};
			ring( 2.8f, 0.08f );
			ring( 1.7f, 0.2f );
			ring( 1.f, 0.45f );
			ring( 0.4f, 1.f );
			break;
		}
		case prim_t::smoke: {
			const float alpha = static_cast< float >( ( prim.m_color >> IM_COL32_A_SHIFT ) & 0xFF ) / 255.f;
			const ImU32 rgb   = prim.m_color & ~IM_COL32_A_MASK;
			for ( int i = 4; i >= 1; --i ) {
				const float r = prim.m_radius * 0.75f * static_cast< float >( i ) / 4.f;
				list->AddCircleFilled( prim.m_pos, r, rgb | ( static_cast< ImU32 >( alpha * 0.3f * 255.f ) << IM_COL32_A_SHIFT ), 18 );
			}
			break;
		}
		}
	}

	ImFont* const font = g_render.m_fonts[ font_name_verdana_11 ];
	if ( !font )
		return;
	for ( const text_t& text : frame.m_texts ) {
		const ImVec2 size = font->CalcTextSizeA( font->FontSize, FLT_MAX, 0.f, text.m_text.c_str( ) );
		const ImVec2 at( text.m_pos.x - size.x * 0.5f, text.m_pos.y - size.y * 0.5f );
		list->AddText( font, font->FontSize, ImVec2( at.x + 1.f, at.y + 1.f ), text.m_shadow, text.m_text.c_str( ) );
		list->AddText( font, font->FontSize, at, text.m_color, text.m_text.c_str( ) );
	}
}

void f_hud::setup( )
{
	n_hud::boot_begin( );
	n_hud::crosshair_setup( );
}

void f_hud::shutdown( )
{
	n_hud::boot_eject( );

	/* textures go on the render thread: it may be mid draw with them */
	g_release_requested = true;
	for ( int i = 0; i < 50 && !g_released; ++i )
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );

	n_hud::crosshair_shutdown( );
	n_hud::kill_probe_release( );

	for ( int i = 0; i < 1000 && n_hud::overlays_downloads( ) > 0; ++i )
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
}

void f_hud::on_frame_stage( const int stage ) { n_vp_hud::on_frame_stage( stage ); }

void f_hud::on_override_view( CViewSetup* setup )
{
	std::lock_guard lock( g_view_mutex );
	g_view_angles = setup->Angles;
	g_view_origin = setup->Origin;
}

void f_hud::on_paint( )
{
	n_hud::crosshair_sync_stock( );

	n_hud::frame_t frame{ };
	build_game( frame.m_game );
	n_hud::hit_paint( frame );
	n_hud::kill_paint( frame );
	n_hud::publish( std::move( frame ) );
	n_vp_hud::on_paint( );
}

void f_hud::on_render( ImDrawList* list )
{
	if ( g_release_requested ) {
		if ( !g_released ) {
			n_hud::overlays_shutdown( );
			n_hud::crosshair_release( );
		}
		g_released = true;
		return;
	}

	n_hud::boot_draw( );
	n_hud::kill_probe_render( );

	ImDrawList* const foreground = ImGui::GetForegroundDrawList( );
	const int list_start = list->VtxBuffer.Size, fore_start = foreground->VtxBuffer.Size;

	const n_hud::frame_t frame = n_hud::snapshot( );
	n_hud::draw_prims( list, frame );
	n_hud::crosshair_render( frame.m_game );
	n_vp_hud::on_render( );
	n_hud::hit_render( );
	n_hud::overlays_render( frame.m_game );

	/* boot_screen_fade_others: our overlay fades in after the splash */
	const float reveal = n_hud::boot_reveal( );
	if ( reveal < 1.f ) {
		const ImU32 scale  = static_cast< ImU32 >( reveal * reveal * ( 3.f - 2.f * reveal ) * 256.f );
		const auto scale_alpha = [ scale ]( ImDrawList* target, const int begin ) {
			for ( int v = begin; v < target->VtxBuffer.Size; ++v ) {
				ImU32& col = target->VtxBuffer.Data[ v ].col;
				col        = ( col & ~IM_COL32_A_MASK ) | ( ( ( ( col >> IM_COL32_A_SHIFT ) & 0xFF ) * scale >> 8 ) << IM_COL32_A_SHIFT );
			}
		};
		scale_alpha( list, list_start );
		scale_alpha( foreground, fore_start );
	}
}

void f_hud::on_create_move( CUserCmd* ) { }

void f_hud::on_event( void* event, const char* name )
{
	const bool hurt = !std::strcmp( name, "player_hurt" ), death = !hurt && !std::strcmp( name, "player_death" );
	if ( !hurt && !death )
		return;

	C_CSPlayerPawn* local = C_CSPlayerPawn::GetLocalPlayer( );
	if ( !local )
		return;

	C_BaseEntity* attacker = n_hud::from_handle( n_hud::event_pawn( event, "attacker" ) );
	C_BaseEntity* victim   = n_hud::from_handle( n_hud::event_pawn( event, "userid" ) );
	if ( attacker != reinterpret_cast< C_BaseEntity* >( local ) || !victim || victim == attacker )
		return;

	if ( hurt )
		n_hud::hit_on_hurt( victim, n_hud::event_int( event, "dmg_health" ), n_hud::event_int( event, "hitgroup" ) );
	else
		n_hud::kill_on_death( victim );
}

void f_hud::on_level_init( const char* )
{
	n_hud::hit_level_change( );
	n_hud::kill_level_change( );
}

void f_hud::on_level_shutdown( )
{
	n_hud::hit_level_change( );
	n_hud::kill_level_change( );
	n_hud::publish( { } );
}
