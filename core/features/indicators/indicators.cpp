#include "indicators.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <format>
#include <mutex>
#include <random>
#include <thread>

#include "../../../valve/functions/trace_manager.h"
#include "../../../valve/functions/entity_system.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "../movement/movement.h"
#include "../movement/edgebug/eb_logic.h"
#include "jump_stamina_core.h"
#include "../movement/shared/move_vars.h"
#include "../movement/texturebug/knobs.h"
#include "../practice/practice.h"
#include "../view/view.h"

namespace MovementInternal
{
	extern bool JumpBugActive, EdgeBugActive, PixelSurfActive, HeadSurfActive, TextureBugActive, EdgeSkipActive;
	extern int EdgeSkipFired;
	extern bool CornerStuckHolding;
	extern int CornerStuckFired;
	bool RiseBugRising( );
	extern int RiseBugFired;
	extern bool LegSurfActive, LegSurfLastHead;
	extern std::uint32_t LegSurfHitCommand, ClassicHeldCommand;
	extern int LegSurfHitType;
	extern std::uint32_t BhopPressCommand, JumpBugCommand, EdgeBugSoundCommand, EdgeSkipSoundCommand;
}

namespace
{
	std::mutex s_snap_mutex;
	n_indicators::snapshot_t s_snap{ };

	std::atomic< bool > s_release_requested{ false }, s_released{ false };

	template< class T >
	T* field( void* base, const char* cls, const char* name, std::uint32_t& cache, bool& logged )
	{
		if ( !base )
			return nullptr;
		if ( !cache )
			cache = SchemaManager::GetOffset( cls, name );
		if ( !logged ) {
			logged = true;
			MESSAGE_INFO( "[f_indicators] schema %s::%s = 0x%x", cls, name, cache );
		}
		return cache ? reinterpret_cast< T* >( reinterpret_cast< std::uintptr_t >( base ) + cache ) : nullptr;
	}

	float stamina_of( C_CSPlayerPawn* pawn )
	{
		static std::uint32_t off = 0;
		static bool logged       = false;
		void* const services     = pawn->GetMovementServices( );
		const float* v           = field< float >( services, "CCSPlayer_MovementServices", "m_flStamina", off, logged );
		const float stamina      = v ? *v : 0.f;

		static CConVar* legacy = nullptr;
		if ( !legacy && Interfaces::pConVar )
			legacy = Interfaces::pConVar->FindVar( "sv_legacy_jump" );
		const CGlobalVars* const globals = Interfaces::GlobalVars( );
		if ( !services || !globals || !legacy || legacy->value.i1 )
			return stamina;

		static std::uint32_t jump = 0, tick = 0, frac = 0, vz = 0;
		static bool jump_logged = false;
		if ( !jump ) {
			jump = SchemaManager::GetOffset( "CCSPlayer_MovementServices", "m_ModernJump" );
			tick = SchemaManager::GetOffset( "CCSPlayerModernJump", "m_nLastLandedTick" );
			frac = SchemaManager::GetOffset( "CCSPlayerModernJump", "m_flLastLandedFrac" );
			vz   = SchemaManager::GetOffset( "CCSPlayerModernJump", "m_flLastLandedVelocityZ" );
		}
		if ( !jump_logged ) {
			jump_logged = true;
			MESSAGE_INFO( "[f_indicators] modern jump +0x%x land tick +0x%x frac +0x%x vz +0x%x", jump, tick, frac, vz );
		}
		if ( !jump || !tick || !frac || !vz )
			return stamina;

		const std::uintptr_t mj = reinterpret_cast< std::uintptr_t >( services ) + jump;
		/* ponytail: now frac = 0 ( max 0.6 tick = 0.9 stamina off ); game adds render frac */
		const float since = ( static_cast< float >( globals->TickCount - *reinterpret_cast< const int* >( mj + tick ) + 1 ) - *reinterpret_cast< const float* >( mj + frac ) ) * TICK_INTERVAL;
		return n_jump_stamina::as_stamina( n_jump_stamina::impulse_mul( *reinterpret_cast< const float* >( mj + vz ), since, stamina ) );
	}

	float velocity_modifier_of( C_CSPlayerPawn* pawn )
	{
		static std::uint32_t off = 0;
		static bool logged       = false;
		const float* v           = field< float >( pawn, "C_CSPlayerPawn", "m_flVelocityModifier", off, logged );
		return v ? *v : 1.f;
	}

	float half_gravity( )
	{
		static CConVar* gravity = nullptr;
		if ( !gravity && Interfaces::pConVar )
			gravity = Interfaces::pConVar->FindVar( "sv_gravity" );
		const float g = gravity ? gravity->value.fl : 800.f;
		return ( std::isfinite( g ) && g > 0.f ? g : 800.f ) * 0.5f * TICK_INTERVAL;
	}

	/* ---- chat print: FindHudElement( "CCSGO_HudVoiceStatus" ) - 0x20 = hud chat, the game's own call sites ( client 0x180cde332 ) ---- */
	using find_hud_fn   = std::uint8_t*( __fastcall* )( const char* );
	using chat_print_fn = void( __fastcall* )( void*, const char*, int, std::uint8_t* );

	find_hud_fn find_hud      = nullptr;
	chat_print_fn chat_fn     = nullptr;
	std::once_flag chat_once;

	/* two client.dll scans = ~34 ms: done in setup, never in the cmd of the first trick ( hs ride lost to it, log 12-07 17:13 ) */
	void chat_resolve( )
	{
		std::call_once( chat_once, [ ] {
			find_hud_fn& find   = find_hud;
			chat_print_fn& print = chat_fn;
			find     = reinterpret_cast< find_hud_fn >(
                Utils::Memory::SignatureScan( "client.dll", "40 53 48 83 EC 20 48 8B 05 ? ? ? ? 48 8B D9 48 85 C0 74 ? 48 89 5C 24 38" ) );
			print = reinterpret_cast< chat_print_fn >( Utils::Memory::SignatureScan(
				"client.dll", "48 89 5C 24 10 48 89 74 24 18 48 89 7C 24 20 55 41 56 41 57 48 8D AC 24 A0 F0 FF FF B8 60 10 00 00" ) );
			MESSAGE_INFO( "[f_indicators] chat find hud %p print %p", reinterpret_cast< void* >( find ), reinterpret_cast< void* >( print ) );
		} );
	}

	void chat_print( const std::string& html, const std::string& plain )
	{
		chat_resolve( );
		const find_hud_fn find   = find_hud;
		const chat_print_fn print = chat_fn;
		std::uint8_t* const element = find ? find( "CCSGO_HudVoiceStatus" ) : nullptr;
		if ( !element || !print ) {
			MESSAGE_INFO( "[f_indicators] chat %s", plain.c_str( ) );
			return;
		}

		/* flags[ 0 ] = text already formatted ( copied verbatim ), flags[ 1 ] = 0 also echoes to console */
		std::uint8_t flags[ 8 ] = { 1, 0 };
		print( element - 0x20, html.c_str( ), -1, flags );
	}

	std::string to_hex( const c_color& color )
	{
		return std::format( "#{:02x}{:02x}{:02x}", static_cast< unsigned >( color[ 0 ] ), static_cast< unsigned >( color[ 1 ] ),
		                    static_cast< unsigned >( color[ 2 ] ) );
	}

	std::string escape( const std::string& in )
	{
		std::string out;
		for ( const char c : in ) {
			switch ( c ) {
			case '<': out += "&lt;"; break;
			case '>': out += "&gt;"; break;
			case '&': out += "&amp;"; break;
			default: out += c;
			}
		}
		return out;
	}

	std::string detection_label( )
	{
		const std::string label = GET_VARIABLE( g_variables.m_detection_label, std::string );
		return label.empty( ) ? std::string( "botox" ) : label;
	}

	std::string detection_separator( )
	{
		const std::string separator = GET_VARIABLE( g_variables.m_detection_separator, std::string );
		return separator.empty( ) ? std::string( " | " ) : separator;
	}

	/* static text, or random list: new pick per trick, never same twice in a row */
	std::string pick_prefix( )
	{
		static std::string last;
		const int mode = GET_VARIABLE( g_variables.m_detection_prefix_mode, int );
		if ( mode == 1 )
			return GET_VARIABLE( g_variables.m_detection_prefix, std::string );
		if ( mode != 2 )
			return { };

		const auto& rows = GET_VARIABLE( g_variables.m_detection_prefixes, std::vector< std::string > );
		const int count  = std::clamp( GET_VARIABLE( g_variables.m_detection_prefixes_count, int ), 0, static_cast< int >( rows.size( ) ) );
		std::vector< const std::string* > pool;
		bool any = false;
		for ( int i = 0; i < count; ++i ) {
			any |= !rows[ i ].empty( );
			if ( !rows[ i ].empty( ) && rows[ i ] != last )
				pool.push_back( &rows[ i ] );
		}
		static std::minstd_rand rng( static_cast< unsigned >( GetTickCount64( ) ) );
		if ( !pool.empty( ) )
			last = *pool[ rng( ) % pool.size( ) ];
		else if ( !any )
			last.clear( );
		return last;
	}

	/* own slot: a pixelsurf mid chain must not swap the eb line's prefix on x2+ */
	std::string eb_prefix( const bool chained )
	{
		static std::string eb_last;
		if ( !chained || GET_VARIABLE( g_variables.m_detection_prefix_mode, int ) != 2 )
			eb_last = pick_prefix( );
		return eb_last;
	}

	bool mvfx_due( const int slot )
	{
		static ULONGLONG last[ 8 ]{ };
		const ULONGLONG now = GetTickCount64( );
		if ( now - last[ slot ] < 100 )
			return false;
		last[ slot ] = now;
		return true;
	}

	bool detection_on( const e_detection_types type )
	{
		if ( !GET_VARIABLE( g_variables.m_detections, bool ) )
			return false;
		const auto& types = GET_VARIABLE( g_variables.m_detection_types, std::vector< bool > );
		return types.size( ) > static_cast< std::size_t >( type ) && types[ type ];
	}

	std::string detection_html( const std::string& event, const std::string& prefix )
	{
		const std::string pre = prefix.empty( ) ? std::string( )
		                                        : std::format( "<font color='{}'>{} </font>", to_hex( GET_VARIABLE( g_variables.m_detection_prefix_color, c_color ) ),
		                                                       escape( prefix ) );
		return std::format( "<font color='{}'>{}</font><font color='{}'>{}</font>{}<font color='{}'>{}</font>",
		                    to_hex( GET_VARIABLE( g_variables.m_accent, c_color ) ), escape( detection_label( ) ),
		                    to_hex( GET_VARIABLE( g_variables.m_detection_separator_color, c_color ) ), escape( detection_separator( ) ), pre,
		                    to_hex( GET_VARIABLE( g_variables.m_detection_label_color, c_color ) ), event );
	}

	std::string detection_plain( const std::string& event, const std::string& prefix )
	{
		return detection_label( ) + detection_separator( ) + ( prefix.empty( ) ? std::string( ) : prefix + " " ) + event;
	}

	void print_detection( const e_detection_types type, const std::string& event, const std::string& prefix )
	{
		if ( detection_on( type ) )
			chat_print( detection_html( event, prefix ), detection_plain( event, prefix ) );
	}

	/* csgo push_notice k_tag_eb / k_restack_eb on cs2 HudChat. target = newest eb line not seen before ( its label may appear a frame
	   late ), else the tagged one, else the newest eb line; h null = tag only, else rewrite the target in place. no target on a
	   rewrite: a new label next to the newest chat label ( or in HudChat ) carries the line. label matched raw or html-escaped */
	constexpr const char* k_eb_js =
		"(function(h,lbl,lble){try{var chat=$.GetContextPanel().FindChildTraverse('HudChat');if(!chat){$.Msg('[mvfx] eb: no HudChat');return;}"
		"var all=[],unseen=[],tagged=null,any=null;var walk=function(p){var k=p.GetChildCount();for(var i=0;i<k;++i){var c=p.GetChild(i);"
		"if(c.paneltype==='Label'&&c.text){any=c;if(c.text.indexOf('edgebugged')!==-1&&(c.text.indexOf(lbl)!==-1||c.text.indexOf(lble)!==-1)){all.push(c);"
		"if(!c.BHasClass('BotoxEbSeen'))unseen.push(c);if(c.BHasClass('BotoxEbLine'))tagged=c;}}walk(c);}};walk(chat);"
		"var t=unseen.length?unseen[unseen.length-1]:(h!==null?(tagged||(all.length?all[all.length-1]:null)):null);"
		"for(var i=0;i<unseen.length;++i)unseen[i].AddClass('BotoxEbSeen');"
		"var made=false;if(!t&&h!==null){t=$.CreatePanel('Label',any?any.GetParent():chat,'');t.AddClass('BotoxEbSeen');made=true;}"
		"if(t&&t!==tagged){if(tagged)tagged.RemoveClass('BotoxEbLine');t.AddClass('BotoxEbLine');}"
		"if(t&&h!==null){t.html=true;t.text=h;}"
		"$.Msg('[mvfx] eb '+(h===null?'tag':'restack')+': eb lines '+all.length+' new '+unseen.length+' target '+(t?1:0)+(made?' ( fallback new label )':''));"
		"}catch(e){$.Msg('[mvfx] eb: '+e);}})";

	std::string js_quoted( const std::string& in )
	{
		std::string out = "'";
		for ( const char c : in ) {
			if ( c == '\'' || c == '\\' )
				out.push_back( '\\' );
			if ( c != '\n' && c != '\r' )
				out.push_back( c );
		}
		return out + "'";
	}

	void print_eb( const int chain )
	{
		static float line_time = -1.f;
		if ( !detection_on( detect_eb ) )
			return;

		const bool chained       = chain > 1;
		const std::string event  = chained ? std::format( "edgebugged x{}", chain ) : std::string( "edgebugged" );
		const std::string prefix = eb_prefix( chained );
		const std::string html   = detection_html( event, prefix );
		if ( !GET_VARIABLE( g_variables.m_detection_stack_eb, bool ) ) {
			chat_print( html, detection_plain( event, prefix ) );
			return;
		}

		const float now  = n_indicators::real_now( );
		const bool alive = line_time >= 0.f && now >= line_time && now - line_time < 13.5f;
		if ( chained && alive && n_view::hud_script_ready( ) ) {
			const std::string js = std::string( k_eb_js ) + "(" + js_quoted( html ) + "," + js_quoted( detection_label( ) ) + "," + js_quoted( escape( detection_label( ) ) ) + ");";
			n_view::run_hud_script( js.c_str( ) );
			if ( mvfx_due( 5 ) )
				MESSAGE_INFO( "[mvfx] eb restack x%d ( line %.1f s old )", chain, now - line_time );
			return;
		}

		chat_print( html, detection_plain( event, prefix ) );
		line_time = now;
		n_view::run_hud_script( ( std::string( k_eb_js ) + "(null," + js_quoted( detection_label( ) ) + "," + js_quoted( escape( detection_label( ) ) ) + ");" ).c_str( ) );
	}

	/* csgo surf_sound: a new surf, then every 10u slid, 120 ms apart at least */
	struct surf_sound_t {
		bool m_was_surfing = false;
		Vector3D m_last_pos{ };
		float m_accum       = 0.f;
		int m_off_ticks     = INT_MAX;
		ULONGLONG m_next_ms = 0;
	};

	void surf_sound( surf_sound_t& s, const bool surfing, const Vector3D& pos, const int trick )
	{
		if ( surfing ) {
			constexpr ULONGLONG min_gap = 120;
			const ULONGLONG now         = GetTickCount64( );
			const bool new_surf         = !s.m_was_surfing && s.m_off_ticks >= 8;
			s.m_off_ticks               = 0;
			if ( new_surf ) {
				if ( now >= s.m_next_ms ) {
					Movement::PlayTrickSound( trick );
					s.m_next_ms = now + min_gap;
				}
				s.m_accum = 0.f;
			} else {
				const float dx = pos.x - s.m_last_pos.x, dy = pos.y - s.m_last_pos.y;
				const float travelled = std::sqrt( dx * dx + dy * dy );
				if ( travelled >= 0.05f )
					s.m_accum += travelled;
				while ( s.m_accum >= 10.f ) {
					s.m_accum -= 10.f;
					if ( now >= s.m_next_ms ) {
						Movement::PlayTrickSound( trick );
						s.m_next_ms = now + min_gap;
					}
				}
			}
			s.m_last_pos = pos;
		} else {
			if ( s.m_off_ticks < INT_MAX )
				++s.m_off_ticks;
			if ( s.m_off_ticks >= 8 )
				s.m_accum = 0.f;
		}
		s.m_was_surfing = surfing;
	}

	/* ---- per cmd START state ( on_create_move runs before Prediction::Run: pawn = what the last cmd left ) ---- */
	struct det_t {
		bool m_have          = false;
		std::uint32_t m_prev_cmd = 0;
		bool m_prev_air = false, m_prev_ground = false, m_prev_jump = false, m_prev_pinned = false;
		float m_prev_vz = 0.f, m_prev_speed = 0.f;
		Vector3D m_prev_origin{ };

		int m_cand_tick = 0;
		float m_cand_vz = 0.f;
		int m_last_bug_tick = 0, m_chain = 0, m_ground_ticks = 0;
		int m_tb_off = INT_MAX, m_as_off = INT_MAX, m_ps_off = INT_MAX, m_bounce_off = INT_MAX, m_cs_off = INT_MAX;

		bool m_ps_now = false, m_tb_now = false, m_as_now = false, m_ladder_now = false;
		float m_eb_at = -1.f, m_bounce_at = -1.f;
		int m_fired_eb = 0, m_fired_ps = 0, m_fired_jb = 0, m_fired_tb = 0, m_fired_as = 0, m_fired_fr = 0, m_fired_bounce = 0;
		bool m_eb_plan = false, m_ps_plan = false, m_jb_plan = false, m_hs_plan = false, m_es_plan = false, m_rb_plan = false;
		int m_surf_tick = -1000, m_eb_plan_tick = -1000; /* last cmd hs / ps / tb, eb owned the move */
		int m_ls_ps_tick = -1000, m_ls_tb_tick = -1000; /* last cmd the leg surf engine owned for the ps / tb bind */
		std::uint32_t m_ls_hit_seen = 0;
		surf_sound_t m_ps_sound{ }, m_tb_sound{ };

		int m_units_trick_tick = INT_MIN;
		bool m_units_active = false, m_units_pending = false;
		Vector3D m_units_start{ };
		int m_units_air_tick = 0, m_units_land_tick = 0;
		float m_units_res = 0.f, m_units_res_vert = 0.f;
		float m_units = 0.f, m_units_vert = 0.f, m_units_time = -1.f;

		unsigned m_takeoff_seq     = 0;
		int m_takeoff_velocity     = 0;
		float m_takeoff_stamina    = 0.f;

		std::uint64_t m_buttons = 0;
		int m_mouse_dx          = 0;
		float m_cmd_time        = -1.f;
	};
	det_t s_det{ };

	bool trace( const Vector3D& from, const Vector3D& to, C_CSPlayerPawn* skip, CGameTrace& out )
	{
		CRay ray{ };
		CTraceFilter filter{ skip, MASK_PLAYERSOLID, 3, 15 };
		out = { };
		__try {
			return TraceManager::TraceShape( from, to, &ray, &filter, &out ) && out.DidHit( ) && !out.AllSolid;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	constexpr float k_hull = 16.f;

	/* csgo pin face dz > 1 ( prediction touch list ) re-derived: a flat floor face more than 1u above the feet under the hull */
	bool face_above_feet( const Vector3D& origin, C_CSPlayerPawn* pawn )
	{
		constexpr float k_in = k_hull - 0.1f;
		const float corners[ 5 ][ 2 ] = { { 0.f, 0.f }, { k_in, k_in }, { -k_in, k_in }, { k_in, -k_in }, { -k_in, -k_in } };
		for ( const auto& c : corners ) {
			CGameTrace tr{ };
			if ( trace( Vector3D( origin.x + c[ 0 ], origin.y + c[ 1 ], origin.z + 20.f ), Vector3D( origin.x + c[ 0 ], origin.y + c[ 1 ], origin.z ), pawn,
			            tr ) &&
			     tr.Normal.z > 0.999f && tr.Position.z - origin.z > 1.f )
				return true;
		}
		return false;
	}

	/* bhop lands + jumps in one tick: ground never seen, so in-air jump impulse counts too */
	constexpr bool took_off( const bool on_ground, const bool last_on_ground, const float vz, const float last_vz )
	{
		return !on_ground && ( last_on_ground || ( vz > 200.f && vz - last_vz > 200.f ) );
	}
	static_assert( took_off( false, true, 0.f, 0.f ) );
	static_assert( took_off( false, false, 290.f, -300.f ) );
	static_assert( !took_off( false, false, 280.f, 286.f ) );
	static_assert( !took_off( true, false, 290.f, -300.f ) );
	static_assert( !took_off( false, false, -50.f, -300.f ) );

	/* landing point inside a land + jump tick, as tick fraction: fall then rise under gravity, solve dz for the split */
	constexpr float hop_land_frac( const float dz, const float vz0, const float vz1, const float g_dt, const float dt )
	{
		const float den = vz1 - vz0 + g_dt;
		if ( den <= 0.f )
			return 1.f;
		const float after = ( dz / dt - vz0 + 0.5f * g_dt ) / den;
		return 1.f - ( after < 0.f ? 0.f : after > 1.f ? 1.f : after );
	}
	/* land at half tick: vz -300, gravity 800, jump 300 -> z -0.048828, vz 293.75 */
	static_assert( hop_land_frac( -0.048828f, -300.f, 293.75f, 12.5f, 1.f / 64.f ) > 0.49f &&
	               hop_land_frac( -0.048828f, -300.f, 293.75f, 12.5f, 1.f / 64.f ) < 0.51f );
	static_assert( hop_land_frac( 0.f, 0.f, -12.5f, 12.5f, 1.f / 64.f ) == 1.f );

	/* cmd numbers restart per level: a mark left from the last one is ahead of tick, unsigned wrap = not recent */
	constexpr bool cmd_recent( const int tick, const std::uint32_t mark, const std::uint32_t within )
	{
		return mark && static_cast< std::uint32_t >( tick ) - mark <= within;
	}
	static_assert( cmd_recent( 100, 100, 2 ) && cmd_recent( 100, 98, 2 ) );
	static_assert( !cmd_recent( 101, 98, 2 ) );
	static_assert( !cmd_recent( 209, 10758, 2 ) ); /* log 12-16: ps / tb stuck on for 2 min after a map change */
	static_assert( !cmd_recent( 1, 0, 2 ) );

	/* ledge ride / engine leg surf owner: 1 tb, 2 ps, 0 none. a bounce ( hit type 4 ) never gets here */
	constexpr int surf_owner( const bool tb_bind, const bool classic, const bool ls_surf, const bool ls_ps )
	{
		if ( tb_bind )
			return classic || ls_surf ? 1 : 0;
		return classic || ( ls_surf && ls_ps ) ? 2 : 0;
	}
	static_assert( surf_owner( true, true, false, false ) == 1 );
	static_assert( surf_owner( true, false, true, false ) == 1 );
	static_assert( surf_owner( false, true, false, false ) == 2 );
	static_assert( surf_owner( false, false, true, true ) == 2 );
	static_assert( surf_owner( false, false, true, false ) == 0 ); /* surf glue bind's engine surf: neither */
	static_assert( surf_owner( true, false, false, false ) == 0 );

	void units_land( det_t& d, const int tick, const Vector3D& at )
	{
		d.m_units_active    = false;
		const float dx      = at.x - d.m_units_start.x, dy = at.y - d.m_units_start.y;
		d.m_units_res       = std::sqrt( dx * dx + dy * dy ) + 32.f;
		d.m_units_res_vert  = at.z - d.m_units_start.z;
		d.m_units_land_tick = tick;
		d.m_units_pending   = d.m_units_trick_tick < d.m_units_air_tick;
	}

	void units_track( det_t& d, const int tick, const bool ground, const bool was_ground, const bool hop, const std::uint8_t move_type, const Vector3D& origin,
	                  const Vector3D& hop_land )
	{
		constexpr int k_confirm = 2;
		if ( d.m_units_trick_tick > tick || d.m_units_land_tick > tick ) {
			d.m_units_trick_tick = INT_MIN;
			d.m_units_land_tick  = 0;
			d.m_units_active = d.m_units_pending = false;
		}

		if ( !GET_VARIABLE( g_variables.m_units_indicator, bool ) || move_type != MOVETYPE_WALK ) {
			d.m_units_active = d.m_units_pending = false;
			return;
		}

		if ( d.m_units_pending ) {
			if ( d.m_units_trick_tick >= d.m_units_air_tick )
				d.m_units_pending = false;
			else if ( tick - d.m_units_land_tick >= k_confirm ) {
				d.m_units_pending = false;
				d.m_units         = d.m_units_res;
				d.m_units_vert    = d.m_units_res_vert;
				d.m_units_time    = n_indicators::real_now( );
			}
		}

		if ( !ground ) {
			if ( hop && d.m_units_active )
				units_land( d, tick, hop_land );
			if ( was_ground || hop || !d.m_units_active ) {
				d.m_units_start    = was_ground ? d.m_prev_origin : hop ? hop_land : origin;
				d.m_units_air_tick = d.m_units_land_tick ? std::max( tick, d.m_units_land_tick + k_confirm + 1 ) : tick;
			}
			d.m_units_active = true;
			return;
		}
		if ( d.m_units_active )
			units_land( d, tick, origin );
	}

	/* detections fire when a trick was PERFORMED: off cmd STARTs, never a plan */
	void run_detections( CUserCmd* cmd, C_CSPlayerPawn* pawn )
	{
		det_t& d = s_det;

		const int tick            = static_cast< int >( cmd->CommandNumber );
		/* later CreateMove pass of same cmd = mid-tick pawn: would wipe the eb candidate + poison prev state */
		if ( d.m_have && d.m_prev_cmd == static_cast< std::uint32_t >( tick ) )
			return;
		const int flags           = pawn->GetFlags( );
		const std::uint8_t move   = pawn->GetMoveType( );
		const Vector3D vel        = pawn->GetAbsVelocity( );
		CGameSceneNode* const node = pawn->GetSceneNode( );
		if ( !node )
			return;
		const Vector3D origin = node->GetAbsOrigin( );

		const bool ground = ( flags & FL_ONGROUND ) != 0;
		const float g     = half_gravity( );
		const bool air    = !ground && move == MOVETYPE_WALK;
		const float vz    = vel.z;
		const float speed = std::sqrt( vel.x * vel.x + vel.y * vel.y );
		const bool prev_ok = d.m_have && d.m_prev_air && d.m_prev_cmd + 1 == static_cast< std::uint32_t >( tick );
		const bool dbg_on  = GET_VARIABLE( g_variables.m_debug_log, bool );
		const float now    = n_indicators::real_now( );

		if ( d.m_have && d.m_prev_cmd + 1 != static_cast< std::uint32_t >( tick ) && dbg_on )
			n_indicators::dbg( "cmd gap prev=%u now=%d", d.m_prev_cmd, tick );

		const bool jumped = d.m_have && d.m_prev_ground && !ground && d.m_prev_jump;
		d.m_ground_ticks  = ground ? d.m_ground_ticks + 1 : 0;
		if ( d.m_chain && ( d.m_ground_ticks >= 2 || jumped ) ) {
			n_indicators::dbg( "EBC: reset chain=%d ground_ticks=%d jumped=%d", d.m_chain, d.m_ground_ticks, jumped ? 1 : 0 );
			d.m_chain = 0;
		}

		const auto pinned_vz = [ & ]( const float z, const float tolerance ) { return std::fabs( z - -g ) < tolerance; };
		const bool pinned      = air && pinned_vz( vz, 0.01f );
		const bool prev_pinned = prev_ok && d.m_prev_pinned;
		const bool tb_face     = pinned && face_above_feet( origin, pawn );

		if ( dbg_on && air && std::fabs( vz ) < 20.f && prev_ok && std::fabs( d.m_prev_vz ) < 20.f )
			n_indicators::dbg( "pin? vz=%.4f prev=%.4f -g=%.4f xy=%.1f face=%d tick=%d", vz, d.m_prev_vz, -g, speed, tb_face ? 1 : 0, tick );

		/* physical bug: lip reflect zeroes vz, gravity leaves -g, xy kept. confirmed next start if airborne + falling again or landed */
		int phys_bug_tick = 0;
		{
			const bool landed_walk = ground && move == MOVETYPE_WALK;
			if ( d.m_cand_tick && tick == d.m_cand_tick + 1 ) {
				const bool dirty = GET_VARIABLE( g_variables.m_mv_edge_bug_dirty_detections, bool ) && air;
				const bool hopped = air && EdgeBugLogic::confirmed_landing_hop(
				    MovementInternal::BhopPressCommand == d.m_prev_cmd, vz, d.m_cand_vz, g );
				const bool surf = EdgeBugLogic::surf_catch_veto( tick, d.m_surf_tick, d.m_eb_plan_tick );
				if ( !tb_face && !surf && ( landed_walk || hopped || ( air && vz < d.m_cand_vz - g * 1.5f ) || dirty ) )
					phys_bug_tick = d.m_cand_tick - 1;
				else
					n_indicators::dbg( "EBC: cand lost air=%d gnd=%d tb=%d surf=%d vz=%.2f cand_vz=%.2f tick=%d", air ? 1 : 0, landed_walk ? 1 : 0, tb_face ? 1 : 0,
					                   surf ? 1 : 0, vz, d.m_cand_vz, tick );
			}
			d.m_cand_tick = 0;

			if ( air && prev_ok && d.m_prev_vz < -15.f && vz < 1.f - g && vz > -g - std::max( 1.f, d.m_prev_vz * -0.25f ) && speed > 1.f &&
			     speed >= d.m_prev_speed * 0.5f ) {
				if ( tb_face )
					n_indicators::dbg( "EBC: tb veto tick=%d", tick );
				else {
					d.m_cand_tick = tick;
					d.m_cand_vz   = vz;
				}
			}
		}

		if ( phys_bug_tick ) {
			const int gap = phys_bug_tick - d.m_last_bug_tick;
			if ( d.m_last_bug_tick && std::abs( gap ) <= 2 )
				n_indicators::dbg( "EBC: dup dropped gap=%d tick=%d", gap, tick );
			else {
				d.m_units_trick_tick = tick;
				d.m_chain++;
				d.m_fired_eb++;
				n_practice::points_on_trick( e_points_trick::edge_bug );
				d.m_eb_at = now;
				if ( mvfx_due( 0 ) )
					MESSAGE_INFO( "[mvfx] eb chain=%d vz_prev=%.2f sound=%d stack=%d tick=%d", d.m_chain, d.m_prev_vz,
					              GET_VARIABLE( g_variables.m_mv_edge_bug_sound, int ), GET_VARIABLE( g_variables.m_detection_stack_eb, bool ) ? 1 : 0, tick );
				n_view::healthshot( 1 );
				print_eb( d.m_chain );
				/* csgo: an edge skip that just rang owns the sound */
				const std::uint32_t es_rang = MovementInternal::EdgeSkipSoundCommand;
				if ( es_rang && std::abs( tick - static_cast< int >( es_rang ) ) <= 2 )
					n_indicators::dbg( "EBC: sound skipped, es rang tick=%d es=%u", tick, es_rang );
				else {
					MovementInternal::EdgeBugSoundCommand = static_cast< std::uint32_t >( tick );
					Movement::PlayTrickSound( Movement::trick_sound_eb );
				}
				d.m_last_bug_tick = phys_bug_tick;
			}
		}

		const auto fresh = [ ]( const bool on, int& off ) {
			const bool f = on && off >= 8;
			off          = on ? 0 : off < INT_MAX ? off + 1 : off;
			return f;
		};
		const auto fresh_points = [ & ]( const bool on, int& off, const e_points_trick trick, const e_points_trick ride ) {
			const bool f = fresh( on, off );
			if ( on )
				n_practice::points_on_trick( f ? trick : ride );
			return f;
		};

		/* leg surf engine: the bind that owned the ride names it (its holds look like a ps either way), a kept bounce counts once */
		const bool ls_ps   = tick - d.m_ls_ps_tick <= 2;
		const bool ls_tb   = tick - d.m_ls_tb_tick <= 2;
		const std::uint32_t ls_hit_cmd = MovementInternal::LegSurfHitCommand;
		const bool ls_hit  = ls_hit_cmd != d.m_ls_hit_seen && cmd_recent( tick, ls_hit_cmd, 3 );
		if ( ls_hit )
			d.m_ls_hit_seen = ls_hit_cmd;
		const bool ls_bounce = ls_hit && MovementInternal::LegSurfHitType == 4;
		if ( fresh( ls_bounce, d.m_bounce_off ) ) {
			d.m_fired_bounce++;
			d.m_bounce_at = now;
			print_detection( detect_bounce, "bounced", pick_prefix( ) );
			if ( mvfx_due( 6 ) )
				MESSAGE_INFO( "[mvfx] bounce prev_vz=%.2f xy=%.1f head=%d tick=%d", d.m_prev_vz, speed, MovementInternal::LegSurfLastHead ? 1 : 0, tick );
		}

		/* a ledge ride's own on-edge count ( boosted rides swing vz -0.4 .. -6.6, never pinned ); the bind that ran it names it */
		const bool classic = cmd_recent( tick, MovementInternal::ClassicHeldCommand, 2 );
		/* a head line hit without the hs bind = the tb bind's own ( top of the hull ) */
		const bool hs_bind = Variables::Misc::HeadSurf && Variables::Misc::HeadSurfKey.IsActive( );
		const bool ls_surf = ls_hit && MovementInternal::LegSurfHitType == 1 && ( !MovementInternal::LegSurfLastHead || !hs_bind );
		const bool tb_bind = Variables::Misc::TextureBug && Variables::Misc::TextureBugKey.IsActive( ) &&
		                     !( Variables::Misc::PixelSurf && Variables::Misc::PixelSurfKey.IsActive( ) );
		const int owner    = surf_owner( tb_bind, classic, ls_surf, ls_ps );
		const bool tb_ride = owner == 1, ps_ride = owner == 2;
		const bool tb_like = ( tb_face && !ls_ps ) || ( pinned && ls_tb ) || tb_ride;

		const bool tb_phys = ( tb_like && prev_ok && d.m_prev_vz < 0.f ) || tb_ride;
		if ( fresh_points( tb_phys, d.m_tb_off, e_points_trick::texture_bug, e_points_trick::texture_bug_ride ) ) {
			d.m_fired_tb++;
			print_detection( detect_tb, "texturebugged", pick_prefix( ) );
			if ( mvfx_due( 1 ) )
				MESSAGE_INFO( "[mvfx] tb prev_vz=%.2f xy=%.1f ride=%s sound=%d tick=%d", d.m_prev_vz, speed, classic ? "ledge" : ls_surf ? "engine" : "pin",
				              GET_VARIABLE( g_variables.m_mv_texture_bug_sound, int ), tick );
		}

		/* the engine's hang ends every tick at v (0,0,0) (game stop dead), not pinned: its kept type 5 names it */
		/* corner stuck hang: hull put mid-air at a wall corner while the bind's trial holds it ( owns the hang, not surfglued ) */
		const bool cs_phys = MovementInternal::CornerStuckHolding && air && prev_ok && origin.z == d.m_prev_origin.z &&
		                     std::hypot( origin.x - d.m_prev_origin.x, origin.y - d.m_prev_origin.y ) < 0.01f;
		if ( fresh( cs_phys, d.m_cs_off ) ) {
			print_detection( detect_cs, "cornerstucked", pick_prefix( ) );
			if ( mvfx_due( 7 ) )
				MESSAGE_INFO( "[mvfx] cs vz=%.3f tick=%d", vz, tick );
		}

		const bool ls_as   = ( ls_hit && MovementInternal::LegSurfHitType == 5 ) || ( SurfGlueVars::Held( ) && cmd_recent( tick, SurfGlueVars::HeadRideCommand, 2 ) );
		const bool as_phys = ( ( pinned && vel.x == 0.f && vel.y == 0.f ) || ls_as ) && !cs_phys;
		if ( fresh_points( as_phys, d.m_as_off, e_points_trick::surf_glue, e_points_trick::surf_glue_ride ) ) {
			d.m_fired_as++;
			print_detection( detect_sg, "surfglued", pick_prefix( ) );
			if ( mvfx_due( 2 ) )
				MESSAGE_INFO( "[mvfx] as vz=%.3f tick=%d", vz, tick );
		}

		const bool ps_phys = ( ( pinned && prev_pinned && speed > 0.f ) || ps_ride ) && !as_phys && !tb_like;
		if ( ps_phys )
			d.m_units_trick_tick = tick;
		if ( fresh_points( ps_phys, d.m_ps_off, e_points_trick::pixel_surf, e_points_trick::pixel_surf_ride ) ) {
			d.m_fired_ps++;
			print_detection( detect_ps, "pixelsurfed", pick_prefix( ) );
			n_view::healthshot( 2 );
			if ( mvfx_due( 3 ) )
				MESSAGE_INFO( "[mvfx] ps xy=%.1f vz=%.4f sound=%d tick=%d", speed, vz, GET_VARIABLE( g_variables.m_mv_pixel_surf_sound, int ), tick );
		}

		/* a cs2 bhop lands + jumps inside one tick, same vz as a jumpbug: the cmd that wrote it decides */
		if ( prev_ok && d.m_prev_vz < 0.f && air && vz > 250.f && MovementInternal::JumpBugCommand == d.m_prev_cmd ) {
			d.m_fired_jb++;
			n_practice::points_on_trick( e_points_trick::jump_bug );
		}
		if ( prev_ok && d.m_prev_vz < -15.f && move == MOVETYPE_LADDER ) {
			d.m_fired_fr++;
			n_practice::points_on_trick( e_points_trick::fireman );
		}
		/* rising catch of a surf / corner hang zeroes vz too, not a head bounce */
		if ( prev_ok && d.m_prev_vz > g * 2.f + 1.f && air && pinned_vz( vz, 1.f ) && !as_phys && !cs_phys && tick - d.m_surf_tick > 2 )
			n_practice::points_on_trick( e_points_trick::head_ceiling );

		d.m_ps_now     = ps_phys;
		d.m_tb_now     = tb_like;
		d.m_as_now     = as_phys;
		d.m_ladder_now = move == MOVETYPE_LADDER;

		surf_sound( d.m_ps_sound, ps_phys, origin, Movement::trick_sound_ps );
		surf_sound( d.m_tb_sound, tb_phys, origin, Movement::trick_sound_tb );

		const bool took = d.m_have && d.m_prev_cmd + 1 == static_cast< std::uint32_t >( tick ) && move == MOVETYPE_WALK &&
		                  took_off( ground, d.m_prev_ground, vz, d.m_prev_vz );
		const bool hop  = took && !d.m_prev_ground;
		Vector3D hop_land = origin;
		if ( hop ) {
			const Vector3D& p = d.m_prev_origin;
			const float f     = hop_land_frac( origin.z - p.z, d.m_prev_vz, vz, 2.f * g, TICK_INTERVAL );
			const float t     = f * TICK_INTERVAL;
			hop_land          = Vector3D( p.x + ( origin.x - p.x ) * f, p.y + ( origin.y - p.y ) * f, p.z + d.m_prev_vz * t - g / TICK_INTERVAL * t * t );
		}
		if ( took ) {
			d.m_takeoff_velocity = static_cast< int >( std::round( speed ) );
			d.m_takeoff_stamina  = stamina_of( pawn );
			++d.m_takeoff_seq;
			n_indicators::dbg( "[spd] cmd take off v=%d hop=%d tick=%d", d.m_takeoff_velocity, hop ? 1 : 0, tick );
		}

		units_track( d, tick, ground, d.m_have && d.m_prev_ground, hop, move, origin, hop_land );

		d.m_have        = true;
		d.m_prev_cmd    = static_cast< std::uint32_t >( tick );
		d.m_prev_air    = air;
		d.m_prev_ground = ground;
		d.m_prev_jump   = cmd->IsHeld( IN_JUMP );
		d.m_prev_pinned = pinned;
		d.m_prev_vz     = vz;
		d.m_prev_speed  = speed;
		d.m_prev_origin = origin;
	}

	/* paint: csgo per frame state ( velocity() / stamina() ) */
	struct speed_track_t {
		bool m_last_on_ground = false;
		int m_last_velocity   = 0;
		int m_tick_prev       = 0;
		int m_take_off_velocity  = 0;
		float m_take_off_stamina = 0.f;
		float m_take_off_until   = 0.f;
		float m_last_vz          = 0.f;
		unsigned m_seq           = 0;
		unsigned m_cmd_seen      = 0;
	};
	speed_track_t s_speed{ };
}

float n_indicators::real_now( )
{
	static const auto start = std::chrono::steady_clock::now( );
	return std::chrono::duration< float >( std::chrono::steady_clock::now( ) - start ).count( );
}

void n_indicators::publish( snapshot_t&& snap )
{
	std::lock_guard lock( s_snap_mutex );
	s_snap = std::move( snap );
}

n_indicators::snapshot_t n_indicators::snapshot( )
{
	std::lock_guard lock( s_snap_mutex );
	return s_snap;
}

void n_indicators::dbg( const char* fmt, ... )
{
	if ( !GET_VARIABLE( g_variables.m_debug_log, bool ) )
		return;
	char buffer[ 512 ];
	va_list args;
	va_start( args, fmt );
	std::vsnprintf( buffer, sizeof( buffer ), fmt, args );
	va_end( args );
	MESSAGE_INFO( "[f_indicators] %s", buffer );
}

void f_indicators::setup( ) { chat_resolve( ); }

void f_indicators::shutdown( )
{
	/* textures go on the render thread: it may be mid draw with them */
	s_release_requested = true;
	for ( int i = 0; i < 50 && !s_released; ++i )
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
	if ( !s_released )
		n_indicators::release_textures( );
}

void f_indicators::on_frame_stage( int ) { }

void f_indicators::on_override_view( CViewSetup* ) { }

void f_indicators::on_paint( )
{
	n_indicators::snapshot_t snap{ };

	C_CSPlayerPawn* const pawn = Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( ) && EntitySystem::pEntitySystem
	                                 ? C_CSPlayerPawn::GetLocalPlayer( )
	                                 : nullptr;
	if ( !pawn ) {
		s_det              = { };
		snap.m_takeoff_seq = s_speed.m_seq;
		n_indicators::publish( std::move( snap ) );
		return;
	}

	const float now = n_indicators::real_now( );
	const CGlobalVars* const globals = Interfaces::GlobalVars( );

	snap.m_local     = true;
	snap.m_alive     = pawn->GetHealth( ) > 0;
	snap.m_on_ground = ( pawn->GetFlags( ) & FL_ONGROUND ) != 0;
	snap.m_tick      = globals ? globals->TickCount : 0;

	const Vector3D velocity = pawn->GetAbsVelocity( );
	snap.m_speed            = std::sqrt( velocity.x * velocity.x + velocity.y * velocity.y );
	snap.m_velocity         = static_cast< int >( std::round( snap.m_speed ) );
	snap.m_stamina          = stamina_of( pawn );
	snap.m_velocity_modifier = velocity_modifier_of( pawn );

	speed_track_t& s = s_speed;
	const det_t& d   = s_det;
	/* paint misses most land + jump in one tick bhops (log 12-07: 47/155), cmd starts see all; paint only without cmds ( demo ) */
	const bool cmd_live = d.m_cmd_time >= 0.f && now - d.m_cmd_time < 0.5f;
	const bool off      = cmd_live ? d.m_takeoff_seq > s.m_cmd_seen : took_off( snap.m_on_ground, s.m_last_on_ground, velocity.z, s.m_last_vz );
	s.m_cmd_seen        = d.m_takeoff_seq;
	if ( off ) {
		s.m_take_off_velocity = cmd_live ? d.m_takeoff_velocity : snap.m_velocity;
		s.m_take_off_stamina  = cmd_live ? d.m_takeoff_stamina : snap.m_stamina;
		s.m_take_off_until    = now + 2.f;
		++s.m_seq;
		n_indicators::dbg( "[spd] take off v=%d st=%.1f cmd=%d", s.m_take_off_velocity, s.m_take_off_stamina, cmd_live ? 1 : 0 );
	}
	snap.m_last_velocity     = s.m_last_velocity;
	snap.m_take_off_velocity = s.m_take_off_velocity;
	snap.m_take_off_stamina  = s.m_take_off_stamina;
	snap.m_pre_window        = s.m_take_off_until > now;
	snap.m_takeoff_seq       = s.m_seq;
	if ( s.m_tick_prev + 5 < snap.m_tick || snap.m_tick < s.m_tick_prev ) {
		s.m_last_velocity = snap.m_velocity;
		s.m_tick_prev     = snap.m_tick;
	}
	s.m_last_on_ground = snap.m_on_ground;
	s.m_last_vz        = velocity.z;

	snap.m_has_cmd  = snap.m_alive && cmd_live;
	snap.m_buttons  = d.m_buttons;
	snap.m_mouse_dx = d.m_mouse_dx;

	constexpr float k_pulse = 0.2f;
	const auto pulse        = [ & ]( const float at ) { return at >= 0.f && now - at < k_pulse; };
	/* csgo: lit only while an eb is queued; EdgeBugActive = the lock holds for a due cmd still ahead, so predicted while lit */
	snap.m_success[ label_eb ]    = d.m_eb_plan;
	snap.m_success[ label_es ]    = d.m_es_plan;
	snap.m_predicted[ label_eb ]  = d.m_eb_plan && !pulse( d.m_eb_at );
	snap.m_success[ label_ps ]    = d.m_ps_plan || d.m_ps_now;
	snap.m_predicted[ label_ps ]  = !d.m_ps_now;
	snap.m_success[ label_tung ]  = d.m_ps_now;
	snap.m_success[ label_jb ]    = d.m_jb_plan;
	snap.m_success[ label_hs ]    = d.m_hs_plan;
	snap.m_success[ label_rb ]    = d.m_rb_plan;
	snap.m_eb_at                  = d.m_eb_at;
	snap.m_success[ label_tb ]    = d.m_tb_now;
	snap.m_success[ label_esurf ] = d.m_tb_now;
	snap.m_success[ label_sg ]   = d.m_as_now;
	snap.m_success[ label_bounce ] = pulse( d.m_bounce_at );
	snap.m_success[ label_cs ]    = MovementInternal::CornerStuckHolding;
	snap.m_success[ label_fr ]    = d.m_ladder_now;

	std::fill( std::begin( snap.m_fired ), std::end( snap.m_fired ), -1 );
	snap.m_fired[ label_eb ]   = d.m_fired_eb;
	snap.m_fired[ label_es ]   = MovementInternal::EdgeSkipFired;
	snap.m_fired[ label_ps ]   = d.m_fired_ps;
	snap.m_fired[ label_ast ]  = d.m_fired_ps;
	snap.m_fired[ label_tung ] = d.m_fired_ps;
	snap.m_fired[ label_jb ]   = d.m_fired_jb;
	snap.m_fired[ label_tb ]   = d.m_fired_tb;
	snap.m_fired[ label_sg ]  = d.m_fired_as;
	snap.m_fired[ label_fr ]   = d.m_fired_fr;
	snap.m_fired[ label_bounce ] = d.m_fired_bounce;
	snap.m_fired[ label_cs ]     = MovementInternal::CornerStuckFired;
	snap.m_fired[ label_rb ]     = MovementInternal::RiseBugFired;

	snap.m_units      = d.m_units;
	snap.m_units_vert = d.m_units_vert;
	snap.m_units_time = d.m_units_time;

	n_indicators::publish( std::move( snap ) );
}

void f_indicators::on_render( ImDrawList* list )
{
	if ( s_release_requested ) {
		if ( !s_released )
			n_indicators::release_textures( );
		s_released = true;
		return;
	}

	if ( !list )
		return;

	const n_indicators::snapshot_t snap = n_indicators::snapshot( );

	if ( snap.m_eb_at >= 0.f && GET_VARIABLE( g_variables.m_mv_edge_bug, bool ) && GET_VARIABLE( g_variables.m_mv_edge_bug_flash, bool ) ) {
		const float duration = static_cast< float >( std::clamp( GET_VARIABLE( g_variables.m_mv_edge_bug_flash_duration, int ), 50, 1500 ) ) / 1000.f;
		const float t        = ( n_indicators::real_now( ) - snap.m_eb_at ) / duration;
		if ( t >= 0.f && t < 1.f ) {
			const c_color& color = GET_VARIABLE( g_variables.m_mv_edge_bug_flash_color, c_color );
			const float remain   = 1.f - t;
			const int alpha      = static_cast< int >( static_cast< float >( color[ 3 ] ) * remain * remain );
			if ( alpha > 0 )
				list->AddRectFilled( ImVec2( 0.f, 0.f ), ImGui::GetIO( ).DisplaySize, IM_COL32( color[ 0 ], color[ 1 ], color[ 2 ], alpha ) );
		}
	}

	n_indicators::draw( list, snap );
}

void f_indicators::on_create_move( CUserCmd* cmd )
{
	if ( g_ctx.m_unloading || !cmd )
		return;

	C_CSPlayerPawn* const pawn = C_CSPlayerPawn::GetLocalPlayer( );
	if ( !pawn || pawn->GetHealth( ) <= 0 ) {
		s_det = { };
		return;
	}

	s_det.m_buttons  = cmd->ButtonState.Value;
	s_det.m_mouse_dx = cmd->Base( ) ? cmd->Base( )->MouseDX : 0;
	s_det.m_cmd_time = n_indicators::real_now( );
	s_det.m_eb_plan  = MovementInternal::EdgeBugActive;
	s_det.m_es_plan  = MovementInternal::EdgeSkipActive;
	s_det.m_ps_plan  = MovementInternal::PixelSurfActive;
	s_det.m_jb_plan  = MovementInternal::JumpBugActive;
	s_det.m_hs_plan  = MovementInternal::HeadSurfActive;
	s_det.m_rb_plan  = MovementInternal::RiseBugRising( );
	if ( s_det.m_eb_plan )
		s_det.m_eb_plan_tick = static_cast< int >( cmd->CommandNumber );
	if ( s_det.m_ps_plan || s_det.m_hs_plan || MovementInternal::TextureBugActive )
		s_det.m_surf_tick = static_cast< int >( cmd->CommandNumber );
	if ( MovementInternal::LegSurfActive && MovementInternal::PixelSurfActive )
		s_det.m_ls_ps_tick = static_cast< int >( cmd->CommandNumber );
	if ( MovementInternal::LegSurfActive && MovementInternal::TextureBugActive )
		s_det.m_ls_tb_tick = static_cast< int >( cmd->CommandNumber );

	run_detections( cmd, pawn );
}

void f_indicators::on_event( void*, const char* ) { }

void f_indicators::on_level_init( const char* )
{
	MovementInternal::ClassicHeldCommand = MovementInternal::LegSurfHitCommand = SurfGlueVars::HeadRideCommand = 0;
	s_det   = { };
	s_speed = { .m_seq = s_speed.m_seq };
}

void f_indicators::on_level_shutdown( )
{
	s_det   = { };
	s_speed = { .m_seq = s_speed.m_seq };
}

void n_indicators::chat_print( const std::string& html, const std::string& plain ) { ::chat_print( html, plain ); }
void n_indicators::print_detection( const int type, const std::string& event )
{
	if ( type >= 0 && type < detect_max && detection_on( static_cast< e_detection_types >( type ) ) )
		::print_detection( static_cast< e_detection_types >( type ), event, pick_prefix( ) );
}
