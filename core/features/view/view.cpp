#include "view.h"
#include "vp_removals.h"
#include "../esp/vp_grenade.h"
#include "../esp/inner_glow.h"
#include "../esp/preview_model.h"
#include "../misc/misc.h"
#include "../hud/hud.h"
#include "../screen/blind_wire.h"
#include "../world/vp_grenadefx.h"
#include "../world/vp_sky.h"

#include "../../../valve/structs/c_view_setup.h"
#include "../../../valve/structs/c_csgo_input.h"
#include "../../../valve/structs/c_user_cmd.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <intrin.h>
#include <thread>

namespace
{
	/* CViewSetup ( client 0x180b97597 builder, runs after OverrideView ): +0x551 bit 2 = explicit aspect at +0x4d4, else w / h
	   and fov / viewmodel fov ( +0x498 / +0x49c ) get ScaleFOVByWidthRatio( aspect * 0.75 ); with the bit set both are skipped */
	constexpr std::ptrdiff_t k_setup_aspect = 0x4d4, k_setup_flags = 0x551;
	constexpr std::uint8_t k_explicit_aspect = 1u << 1;

	std::atomic< bool > g_unload_done{ false };
	bool g_set_aspect_flag = false;

	float scale_fov( const float fov, const float ratio )
	{
		constexpr float k_half = 3.14159265f / 360.f;
		return std::atan( std::tan( fov * k_half ) * ratio ) / k_half;
	}

	CConVar* convar( const char* name ) { return Interfaces::pConVar ? Interfaces::pConVar->GetConVar( name ) : nullptr; }

	/* cheat flagged bool: engine2 0x1801c2986 refuses the console without sv_cheats, render code reads the value itself every frame */
	void set_convar( const char* name, const std::string& value )
	{
		CConVar* const var = convar( name );
		if ( var && var->nType == 0 && ( var->nFlags & FCVAR_CHEAT ) )
			var->value.i1 = value != "0";
		else
			n_misc_impl::exec_now( ( std::string( name ) + " " + value ).c_str( ) );
	}

	C_CSPlayerPawn* local_alive( )
	{
		if ( !Interfaces::pEngineClient || !Interfaces::pEngineClient->IsInGame( ) || !EntitySystem::pEntitySystem )
			return nullptr;
		C_CSPlayerPawn* const pawn = C_CSPlayerPawn::GetLocalPlayer( );
		return pawn && pawn->GetHealth( ) > 0 ? pawn : nullptr;
	}

	void* camera_services( C_CSPlayerPawn* pawn )
	{
		void** const services = n_view::field< void* >( pawn, "C_BasePlayerPawn", "m_pCameraServices" );
		return services ? *services : nullptr;
	}

	/* ---- convar owned features ---- */
	n_view::owned_convar_t g_post{ "r_csgo_postprocess_enable" };
	n_view::owned_convar_t g_radar{ "cl_radar_square_always" };
	n_view::owned_convar_t g_xhair_style{ "cl_crosshaircolor" };
	n_view::owned_convar_t g_xhair_r{ "cl_crosshaircolor_r" };
	n_view::owned_convar_t g_xhair_g{ "cl_crosshaircolor_g" };
	n_view::owned_convar_t g_xhair_b{ "cl_crosshaircolor_b" };
	n_view::owned_convar_t g_xhair_a{ "cl_crosshairalpha" };

	void convar_features( const bool off )
	{
		g_post.want( !off && GET_VARIABLE( g_variables.m_disable_post_processing, bool ) && !GET_VARIABLE( g_variables.m_safe_mode, bool ), "0" );
		g_radar.want( !off && GET_VARIABLE( g_variables.m_square_radar, bool ), "1" );

		const bool on       = !off && GET_VARIABLE( g_variables.m_panorama_crosshair_color, bool );
		const c_color color = GET_VARIABLE( g_variables.m_panorama_crosshair_color_value, c_color );
		g_xhair_style.want( on, "5" );
		g_xhair_r.want( on, std::to_string( color[ 0 ] ) );
		g_xhair_g.want( on, std::to_string( color[ 1 ] ) );
		g_xhair_b.want( on, std::to_string( color[ 2 ] ) );
		g_xhair_a.want( on, std::to_string( color[ 3 ] ) );
	}

	/* ---- instant scope: fov lerp start put at its end ( csgo m_iFOVStart = fov ) ---- */
	void instant_scope( )
	{
		if ( !GET_VARIABLE( g_variables.m_instant_scope, bool ) || n_view::ejecting( ) )
			return;
		C_CSPlayerPawn* const pawn = local_alive( );
		void* const camera         = pawn ? camera_services( pawn ) : nullptr;
		std::uint32_t* const fov   = n_view::field< std::uint32_t >( camera, "CCSPlayerBase_CameraServices", "m_iFOV" );
		std::uint32_t* const start = n_view::field< std::uint32_t >( camera, "CCSPlayerBase_CameraServices", "m_iFOVStart" );
		if ( !fov || !start )
			return;

		static bool logged = false;
		if ( !logged && *fov != *start ) {
			logged = true;
			MESSAGE_INFO( "[f_view] instant scope: fov %u start %u ( start snaps to fov )", *fov, *start );
		}
		if ( *start != *fov )
			*start = *fov;
	}

	/* ---- flip world input: mouse yaw delta mirrored once a frame, strafe keys swapped in the cmd ---- */
	struct flip_input_t {
		bool m_active = false;
		float m_yaw   = 0.f;
	} g_flip{ };

	void flip_mouse( )
	{
		const bool want = n_view::g_mirroring.load( ) && !UI::Toggled && local_alive( ) && Interfaces::pCSGOInput;
		if ( !want ) {
			g_flip.m_active = false;
			return;
		}

		Vector3D* const view = Interfaces::pCSGOInput->GetViewAngles( );
		if ( !view )
			return;

		if ( !g_flip.m_active ) {
			g_flip = { true, view->y };
			MESSAGE_INFO( "[f_view] flip world: mouse yaw mirror on ( yaw %.1f )", view->y );
			return;
		}

		float delta = view->y - g_flip.m_yaw;
		delta       = std::remainder( delta, 360.f );
		if ( std::fabs( delta ) < 1e-4f )
			return;

		Vector3D mirrored = *view;
		mirrored.y        = std::remainder( g_flip.m_yaw - delta, 360.f );
		Interfaces::pCSGOInput->SetViewAngles( mirrored );
		g_flip.m_yaw = mirrored.y;
	}

	void flip_cmd( CUserCmd* cmd )
	{
		if ( !cmd || !n_view::g_mirroring.load( ) )
			return;

		CBaseUserCmdPB* const base = cmd->Base( );
		if ( !base )
			return;

		/* gun inside the mirror: other hand so it lands on the usual side. cs2 takes the hand from the cmd ( cl_prefer_lefthanded exec never stuck ).
		   picked once per cmd: later passes must not invert it back */
		if ( !GET_VARIABLE( g_variables.m_flip_world_mirror_hand, bool ) ) {
			static std::uint32_t s_cmd = 0;
			static bool s_left         = false;
			if ( cmd->CommandNumber != s_cmd ) {
				s_cmd  = cmd->CommandNumber;
				s_left = !cmd->CSGOUserCmd.LeftHandDesired;
			}
			cmd->CSGOUserCmd.LeftHandDesired = s_left;
			cmd->CSGOUserCmd.SetBits( CSGOUSERCMD_BITS_LEFT_HAND_DESIRED );

			static std::uint64_t s_log = 0;
			if ( GetTickCount64( ) - s_log > 5000 ) {
				s_log                    = GetTickCount64( );
				const bool* const handed  = n_view::field< bool >( C_CSPlayerPawn::GetLocalPlayer( ), "C_CSPlayerPawn", "m_bLeftHanded" );
				MESSAGE_INFO( "[f_view] flip world: cmd hand left %d ( pawn m_bLeftHanded %s )", s_left ? 1 : 0, handed ? ( *handed ? "1" : "0" ) : "no field" );
			}
		}

		const std::uint64_t lr = cmd->ButtonState.Value & ( IN_MOVELEFT | IN_MOVERIGHT );
		if ( lr == IN_MOVELEFT || lr == IN_MOVERIGHT ) {
			cmd->SetButton( IN_MOVELEFT, lr == IN_MOVERIGHT );
			cmd->SetButton( IN_MOVERIGHT, lr == IN_MOVELEFT );
		}
		base->SideMove = -base->SideMove;
		base->SetBits( BASE_BITS_LEFTMOVE );

		for ( int i = 0; i < base->SubtickMoves.nCurrentSize && base->SubtickMoves.pRep; ++i ) {
			CSubtickMoveStep* const step = base->SubtickMoves.pRep->tElements[ i ];
			if ( !step )
				continue;
			if ( step->Buttons == IN_MOVELEFT )
				step->Buttons = IN_MOVERIGHT;
			else if ( step->Buttons == IN_MOVERIGHT )
				step->Buttons = IN_MOVELEFT;
			step->AnalogLeftDelta = -step->AnalogLeftDelta;
		}
	}

	/* ---- post fx layer builder ( client 0x1811f15b0 ): 5th arg -> { float health boost amount, bool legacy sniper scope, +8 float inaccuracy,
	   +0xc float bob[ 2 ], +0x14 int line width, +0x18 int spread gap ( the game reads it only with cl_sniper_show_inaccuracy on ) } ---- */
	using post_fx_fn = void*( __fastcall* )( void*, void*, void*, void*, std::uint8_t* );
	post_fx_fn o_post_fx = nullptr;

	void* __fastcall hk_post_fx( void* a, void* b, void* c, void* d, std::uint8_t* fx )
	{
		if ( g_ctx.m_unloading || !fx )
			return o_post_fx( a, b, c, d, fx );

		static std::atomic< bool > seen_scope{ false }, seen_boost{ false };
		if ( fx[ 4 ] && !seen_scope.exchange( true ) )
			MESSAGE_INFO( "[f_view] post fx: legacy sniper scope layer requested ( remove scope %s )",
			              GET_VARIABLE( g_variables.m_remove_scope, bool ) ? "on" : "off" );
		float boost = 0.f;
		std::memcpy( &boost, fx, sizeof( boost ) );
		if ( boost > 0.f && !seen_boost.exchange( true ) )
			MESSAGE_INFO( "[f_view] post fx: health boost layer %.3f", boost );

		if ( fx[ 4 ] && GET_VARIABLE( g_variables.m_remove_scope, bool ) && !g_ctx.m_unloading )
			fx[ 4 ] = 0;

		n_vp_sky::scope_t scope{ };
		if ( fx[ 4 ] ) {
			static CConVar* const show_gap = Interfaces::pConVar ? Interfaces::pConVar->GetConVar( "cl_sniper_show_inaccuracy" ) : nullptr;
			scope.m_on = true;
			std::memcpy( &scope.m_inaccuracy, fx + 0x8, sizeof( scope.m_inaccuracy ) );
			std::memcpy( scope.m_bob, fx + 0xc, sizeof( scope.m_bob ) );
			std::memcpy( &scope.m_line_width, fx + 0x14, sizeof( scope.m_line_width ) );
			if ( show_gap && show_gap->value.i1 )
				std::memcpy( &scope.m_gap, fx + 0x18, sizeof( scope.m_gap ) );
		}
		n_vp_sky::on_scope( scope );

		return o_post_fx( a, b, c, d, fx );
	}

	/* ---- botox csgo remove smoke: skip the smoke volume draw ( velocity render_smoke ). csgo wireframe / opacity modes have no cs2 path ---- */
	using render_smoke_fn = void( __fastcall* )( void*, void*, int, int, void*, void* );
	render_smoke_fn o_render_smoke = nullptr;

	void __fastcall hk_render_smoke( void* a, void* b, int c, int d, void* e, void* f )
	{
		if ( GET_VARIABLE( g_variables.m_remove_smoke, bool ) && !g_ctx.m_unloading )
			return;
		if ( !g_ctx.m_unloading && n_vp_grenade::replace_smoke( ) )
			return;
		o_render_smoke( a, b, c, d, e, f );
	}

	/* ---- remove flash: scale max / overlay / screenshot alpha by opacity on local + spectated pawn, only for this draw ----
	   overlay alpha is built from max alpha before the draw, so max alone = no change ( only 0 = skip draw worked ) */
	using draw_flash_fn = void( __fastcall* )( void*, int, void*, void*, void* );
	draw_flash_fn o_draw_flash = nullptr;

	void __fastcall hk_draw_flash( void* a, int b, void* c, void* d, void* e )
	{
		n_blind_wire::on_draw_flash( _ReturnAddress( ) );
		if ( !GET_VARIABLE( g_variables.m_remove_flash, bool ) || g_ctx.m_unloading || !EntitySystem::pEntitySystem ) {
			n_vp_grenadefx::on_draw_flash( );
			return o_draw_flash( a, b, c, d, e );
		}

		const float opacity = std::clamp( GET_VARIABLE( g_variables.m_remove_flash_opacity, float ), 0.f, 100.f );
		if ( opacity <= 0.f )
			return;
		if ( opacity >= 100.f ) {
			n_vp_grenadefx::on_draw_flash( );
			return o_draw_flash( a, b, c, d, e );
		}

		C_CSPlayerPawn* const pawn  = C_CSPlayerPawn::GetLocalPlayer( );
		void** const services       = n_view::field< void* >( pawn, "C_BasePlayerPawn", "m_pObserverServices" );
		const std::uint32_t* handle = services && *services ? n_view::field< std::uint32_t >( *services, "CPlayer_ObserverServices", "m_hObserverTarget" ) : nullptr;
		C_BaseEntity* const target  = handle ? n_hud::from_handle( *handle ) : nullptr;
		void* const pawns[ 2 ]{ pawn, target && target != reinterpret_cast< C_BaseEntity* >( pawn ) ? target : nullptr };

		struct slot_t { float* p; float saved, wrote; };
		static constexpr const char* k_names[ 3 ]{ "m_flFlashMaxAlpha", "m_flFlashOverlayAlpha", "m_flFlashScreenshotAlpha" };
		slot_t slots[ 6 ]{ };
		int count       = 0;
		const float k   = opacity * 0.01f;
		for ( void* const base : pawns )
			for ( const char* const name : k_names )
				if ( float* const p = n_view::field< float >( base, "C_CSPlayerPawnBase", name ) ) {
					slots[ count ] = { p, *p, *p * k };
					*p             = slots[ count++ ].wrote;
				}

		static float s_last_log = -1.f;
		if ( count >= 3 && slots[ 1 ].saved > 1.f && std::fabs( slots[ 1 ].saved - s_last_log ) > 40.f ) {
			s_last_log = slots[ 1 ].saved;
			MESSAGE_INFO( "[f_view] flash pre: max %.0f overlay %.0f shot %.0f k %.2f", slots[ 0 ].saved, slots[ 1 ].saved, slots[ 2 ].saved, k );
		}

		n_vp_grenadefx::on_draw_flash( );
		o_draw_flash( a, b, c, d, e );

		/* game rewrote it in the draw = keep game value ( client-only, recomputed next frame ), else restore */
		for ( int i = 0; i < count; ++i )
			if ( *slots[ i ].p == slots[ i ].wrote )
				*slots[ i ].p = slots[ i ].saved;
	}
}

/* ---- shared helpers ---- */
bool n_view::ejecting( ) { return g_ctx.m_unloading.load( ); }

std::string n_view::convar_string( const char* name )
{
	CConVar* const var = convar( name );
	if ( !var )
		return { };

	/* EConVarType: 0 bool, 3 int32, 4 uint32, 7 float32 ( types of reference convars are checked at setup ) */
	char text[ 64 ]{ };
	switch ( var->nType ) {
	case 0: return var->value.i1 ? "1" : "0";
	case 1: std::snprintf( text, sizeof( text ), "%d", var->value.i16 ); break;
	case 2: std::snprintf( text, sizeof( text ), "%u", var->value.u16 ); break;
	case 3: std::snprintf( text, sizeof( text ), "%d", var->value.i32 ); break;
	case 4: std::snprintf( text, sizeof( text ), "%u", var->value.u32 ); break;
	case 7: std::snprintf( text, sizeof( text ), "%g", var->value.fl ); break;
	case 8: std::snprintf( text, sizeof( text ), "%g", var->value.db ); break;
	default: return { };
	}
	return text;
}

void n_view::owned_convar_t::want( const bool on, const std::string& value )
{
	if ( on ) {
		if ( !m_owned ) {
			m_saved = convar_string( m_name );
			m_owned = true;
			m_last.clear( );
			MESSAGE_INFO( "[f_view] convar %s taken ( was '%s' )", m_name, m_saved.c_str( ) );
		}
		/* re-sent when the game or the player moved it, at most once a second ( a locked convar never takes it ) */
		const std::string current = convar_string( m_name );
		const std::uint64_t now   = GetTickCount64( );
		if ( value != m_last || ( !current.empty( ) && current != value && now >= m_retry ) ) {
			set_convar( m_name, value );
			const std::string after = convar_string( m_name );
			if ( value != m_last && !after.empty( ) && after != value )
				MESSAGE_INFO( "[f_view] convar %s still '%s' after '%s' ( cheat / locked convar? )", m_name, after.c_str( ), value.c_str( ) );
			m_last  = value;
			m_retry = now + 1000;
		}
		return;
	}

	if ( !m_owned )
		return;
	if ( !m_saved.empty( ) )
		set_convar( m_name, m_saved );
	m_owned = false;
	m_last.clear( );
}

bool n_view::spoof_enabled( ) { return GET_VARIABLE( g_variables.m_resolution_spoof, bool ) && !ejecting( ); }
bool n_view::stretch_res( ) { return spoof_enabled( ) && GET_VARIABLE( g_variables.m_resolution_spoof_stretch, bool ); }

static bool aspect_var( const bool value ) { return value && GET_VARIABLE( g_variables.m_aspect_ratio_enable, bool ) && !n_view::ejecting( ); }

bool n_view::aspect_on( ) { return stretch_res( ) || aspect_var( true ); }

float n_view::aspect_wanted( )
{
	if ( !stretch_res( ) )
		return GET_VARIABLE( g_variables.m_aspect_ratio, float );
	return static_cast< float >( std::max( GET_VARIABLE( g_variables.m_resolution_spoof_width, int ), 32 ) ) /
	       static_cast< float >( std::max( GET_VARIABLE( g_variables.m_resolution_spoof_height, int ), 32 ) );
}

bool n_view::aspect_hud( ) { return stretch_res( ) || aspect_var( GET_VARIABLE( g_variables.m_aspect_ratio_hud, bool ) ); }
bool n_view::aspect_crosshair( ) { return stretch_res( ) || aspect_var( GET_VARIABLE( g_variables.m_aspect_ratio_overlay, bool ) ); }
bool n_view::aspect_cheat_overlay( ) { return stretch_res( ) || aspect_var( GET_VARIABLE( g_variables.m_aspect_ratio_cheat_overlay, bool ) ); }

float n_view::aspect_scale( )
{
	if ( !aspect_on( ) )
		return 1.f;
	const float wanted = aspect_wanted( );
	const int width = g_screen_width.load( ), height = g_screen_height.load( );
	if ( wanted <= 0.f || width <= 0 || height <= 0 )
		return 1.f;
	return std::clamp( static_cast< float >( width ) / static_cast< float >( height ) / wanted, 0.25f, 4.f );
}

float n_view::overlay_aspect_scale( ) { return aspect_cheat_overlay( ) ? 1.f : aspect_crosshair( ) ? aspect_scale( ) : 1.f; }

void n_view::healthshot( const int trigger )
{
	if ( !GET_VARIABLE( g_variables.m_healthshot_effect, bool ) || ejecting( ) )
		return;
	const auto& on = GET_VARIABLE( g_variables.m_healthshot_triggers, std::vector< bool > );
	if ( trigger < 0 || trigger >= static_cast< int >( on.size( ) ) || !on[ trigger ] )
		return;

	C_CSPlayerPawn* const pawn = local_alive( );
	CGlobalVars* const globals = Interfaces::GlobalVars( );
	float* const expire        = n_view::field< float >( pawn, "C_CSPlayerPawn", "m_flHealthShotBoostExpirationTime" );
	if ( !expire || !globals )
		return;

	const float duration = std::clamp( GET_VARIABLE( g_variables.m_healthshot_duration, float ), 0.1f, 5.f );
	*expire              = globals->CurTime + duration;
	MESSAGE_INFO( "[f_view] healthshot trigger %d: expire %.2f ( curtime %.2f ), expect '[f_view] post fx: health boost layer'", trigger, *expire,
	              globals->CurTime );
}

/* ---- module ---- */
void f_view::setup( )
{
	if ( !HooksManager::CreateHook( "f_view PostFxLayers", "client.dll", "48 89 5C 24 18 55 56 41 54 41 56 41 57 48 8D 6C 24 D1 48 81", false, &o_post_fx,
	                                reinterpret_cast< void* >( hk_post_fx ) ) )
		MESSAGE_ERROR( "[f_view] post fx hook failed: remove scope off" );
	if ( !HooksManager::CreateHook( "f_view DrawFlashEffect", "client.dll", "85 D2 0F 88 ? ? ? ? 48 89 4C 24 ? 55 56", false, &o_draw_flash,
	                                reinterpret_cast< void* >( hk_draw_flash ) ) )
		MESSAGE_ERROR( "[f_view] draw flash hook failed: remove flash off" );
	/* call site inside SmokeVolumeDrawArray -> E8 target */
	std::uint8_t* const smoke_call = Utils::Memory::SignatureScan( "client.dll", "5C 24 28 48 89 44 24 20 E8 ? ? ? ? 48 8B 5C 24 60" );
	std::uint8_t* const smoke_fn   = smoke_call ? Utils::Memory::RelativeAddress( smoke_call + 8, 1, 5 ) : nullptr;
	const bool smoke_ok = smoke_fn && MH_CreateHook( smoke_fn, reinterpret_cast< void* >( hk_render_smoke ), reinterpret_cast< void** >( &o_render_smoke ) ) == MH_OK &&
	                      MH_EnableHook( smoke_fn ) == MH_OK;
	if ( smoke_ok ) {
		MESSAGE_INFO( "[f_view] render smoke hooked at %p", smoke_fn );
	} else {
		MESSAGE_ERROR( "[f_view] render smoke hook failed ( pattern %p ): remove smoke off", smoke_call );
	}
	n_vp_removals::setup( );

	const CConVar* const vm_fov = convar( "viewmodel_fov" );
	const CConVar* const color  = convar( "cl_crosshaircolor" );
	MESSAGE_INFO( "[f_view] convar types: viewmodel_fov %u ( float = 7 ), cl_crosshaircolor %u ( int32 = 3 )", vm_fov ? vm_fov->nType : 99u,
	              color ? color->nType : 99u );
}

/* unload thread: game thread restores on its next on_paint ( console commands + panorama are game thread only ) */
void f_view::shutdown( )
{
	for ( int i = 0; i < 100 && !g_unload_done; ++i )
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
	n_view::screen_release( );
}

void f_view::on_frame_stage( int stage )
{
	if ( g_ctx.m_unloading )
		return;
	instant_scope( );
	n_vp_removals::frame_stage( stage );
}

void f_view::on_override_view( CViewSetup* setup )
{
	if ( !setup || g_ctx.m_unloading ) {
		if ( setup && g_set_aspect_flag ) {
			*reinterpret_cast< std::uint8_t* >( reinterpret_cast< std::uintptr_t >( setup ) + k_setup_flags ) &= static_cast< std::uint8_t >( ~k_explicit_aspect );
			g_set_aspect_flag = false;
		}
		return;
	}

	auto* const bytes = reinterpret_cast< std::uint8_t* >( setup );

	if ( n_view::aspect_on( ) ) {
		const float ratio = std::clamp( n_view::aspect_wanted( ), 0.25f, 4.f );
		/* viewmodel fov is written after OverrideView: with the explicit bit it stays unscaled ( 4:3 = factor 1, exact ) */
		setup->Fov = std::clamp( scale_fov( setup->Fov, ratio * 0.75f ), 1.f, 179.f );
		std::memcpy( bytes + k_setup_aspect, &ratio, sizeof( ratio ) );
		bytes[ k_setup_flags ] |= k_explicit_aspect;
		if ( !g_set_aspect_flag )
			MESSAGE_INFO( "[f_view] aspect ratio %.3f on view setup ( fov now %.1f )", ratio, setup->Fov );
		g_set_aspect_flag = true;
	}
	else if ( g_set_aspect_flag ) {
		bytes[ k_setup_flags ] &= static_cast< std::uint8_t >( ~k_explicit_aspect );
		g_set_aspect_flag = false;
	}

	/* camera at the input angles = no aim punch / view punch on screen ( csgo removed view punch + punch * scale ) */
	if ( GET_VARIABLE( g_variables.m_remove_visual_recoil, bool ) && Interfaces::pCSGOInput && local_alive( ) && !Interfaces::pEngineClient->IsPlayingDemo( ) &&
	     !Interfaces::pCSGOInput->IsInThirdPerson( ) ) {
		if ( const Vector3D* const view = Interfaces::pCSGOInput->GetViewAngles( ) ) {
			static bool logged = false;
			if ( !logged && ( std::fabs( setup->Angles.x - view->x ) > 0.05f || std::fabs( setup->Angles.z ) > 0.05f ) ) {
				logged = true;
				MESSAGE_INFO( "[f_view] visual recoil: camera %.2f %.2f %.2f -> input %.2f %.2f", setup->Angles.x, setup->Angles.y, setup->Angles.z, view->x,
				              view->y );
			}
			setup->Angles = Vector3D( view->x, view->y, 0.f );
		}
	}
}

void f_view::on_paint( )
{
	if ( g_ctx.m_unloading ) {
		if ( !g_unload_done ) {
			convar_features( true );
			n_vp_removals::restore( );
			g_flip.m_active = false;
			g_unload_done   = true;
		}
		/* drain every frame: other modules queue restore js after this paint */
		n_view::panorama_frame( );
		return;
	}

	convar_features( false );
	flip_mouse( );
	n_view::panorama_frame( );
	n_view::overlays_paint( );
}

void f_view::on_render( ImDrawList* )
{
	g_render.m_overlay_stretch = !g_ctx.m_unloading && n_view::aspect_cheat_overlay( ) ? n_view::aspect_scale( ) : 1.f;
	if ( g_ctx.m_unloading ) {
		n_preview_model::release( );
		n_inner_glow::release_preview( );
		return;
	}
	n_view::screen_passes( );
	n_view::overlays_render( );
}

void f_view::on_create_move( CUserCmd* ) { }

/* create_move.cpp, before rec_begin_cmd + every module: movement features read your mirrored keys and their output goes out as written */
void view_flip_cmd( CUserCmd* cmd )
{
	if ( !g_ctx.m_unloading )
		flip_cmd( cmd );
}

/* create_move.cpp, end of the hook: view turns our features made ( eb lock, aimbot, recorder ) are not mouse, flip_mouse must not mirror them */
void view_flip_features_turned( const float from, const float to )
{
	if ( g_flip.m_active )
		g_flip.m_yaw = std::remainder( g_flip.m_yaw + std::remainder( to - from, 360.f ), 360.f );
}

void f_view::on_event( void* event, const char* name )
{
	if ( g_ctx.m_unloading || !name )
		return;

	if ( !std::strcmp( name, "round_start" ) ) {
		n_view::panorama_round_reset( );
		return;
	}
	if ( std::strcmp( name, "player_death" ) )
		return;

	C_CSPlayerPawn* const local = C_CSPlayerPawn::GetLocalPlayer( );
	if ( !local )
		return;
	C_BaseEntity* const attacker = n_hud::from_handle( n_hud::event_pawn( event, "attacker" ) );
	C_BaseEntity* const victim   = n_hud::from_handle( n_hud::event_pawn( event, "userid" ) );
	if ( attacker == reinterpret_cast< C_BaseEntity* >( local ) && victim && victim != attacker )
		n_view::healthshot( 0 );
}

void f_view::on_level_init( const char* ) { n_view::panorama_level_change( ); }
void f_view::on_level_shutdown( ) { n_view::panorama_level_change( ); }

bool view_is_mirroring( ) { return n_view::g_mirroring.load( ); }

/* world projections already carry the aspect: undo the background list stretch ( csgo world_to_screen to_overlay_x ) */
float view_overlay_x( const float x ) { return g_render.to_overlay_x( x ); }
float view_screen_x( const float x ) { return g_render.to_screen_x( x ); }

void view_screen_size( float& w, float& h )
{
	w = g_ctx.m_width;
	h = g_ctx.m_height;
	if ( w < 1.f || h < 1.f ) {
		w = ImGui::GetIO( ).DisplaySize.x;
		h = ImGui::GetIO( ).DisplaySize.y;
	}
}
