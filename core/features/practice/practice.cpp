#include "practice.h"
#include "../movement/shared/f_move_compat.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <format>
#include <mutex>
#include <unordered_map>

/* f_indicators' verified hud chat print ( FindHudElement + HudChat print, docs\offsets_f_indicators.md ): exposed by the lead ( report ) */
namespace n_indicators
{
	void chat_print( const std::string& html, const std::string& plain );
}

/* botox csgo: practice window ( misc.cpp ), movement notification window ( movement.cpp WindowDetect ), jumpstats
   ( movement.cpp jump_stats ), world_panel.h. game thread builds, render thread draws snapshots */
namespace
{
	std::mutex s_draw_mutex;
	std::vector< std::function< void( ImDrawList* ) > > s_building, s_ready;

	/* practice checkpoint ( game thread ) */
	Vector3D s_cp_pos{ }, s_cp_ang{ };
	bool s_cp_was[ 2 ]{ };

	/* render snapshot of the practice window */
	struct practice_view_t {
		bool show = false, cheats = false;
		int cp_key = 0, tp_key = 0;
	};
	std::mutex s_view_mutex;
	practice_view_t s_view{ };

	std::string key_name( const int vk )
	{
		switch ( vk ) {
		case 0: return "none";
		case VK_LBUTTON: return "mouse1";
		case VK_RBUTTON: return "mouse2";
		case VK_MBUTTON: return "mouse3";
		case VK_XBUTTON1: return "mouse4";
		case VK_XBUTTON2: return "mouse5";
		default: break;
		}
		char buffer[ 64 ]{ };
		const UINT scan = MapVirtualKeyA( static_cast< UINT >( vk ), MAPVK_VK_TO_VSC );
		if ( !scan || !GetKeyNameTextA( static_cast< LONG >( scan << 16 ), buffer, sizeof( buffer ) ) )
			return std::format( "key {}", vk );
		std::string out = buffer;
		std::transform( out.begin( ), out.end( ), out.begin( ), []( const unsigned char c ) { return static_cast< char >( std::tolower( c ) ); } );
		return out;
	}

	/* ---- botox WindowDetect ( movement notifications ) ---- */
	class window_detect_t
	{
	public:
		enum state_t { fade_in, visible, fade_out };
		struct window_t {
			int type = 0;
			std::string info{ };
			float elapsed = 0.f;
			state_t state = fade_in;
			float fade_in_duration = 0.f, visible_duration = 0.f, fade_out_duration = 0.f, total_duration = 0.f;
			float alpha = 0.f;
			ImVec2 target{ }, current{ };
			float accent_progress = 0.f;
			bool start_fade_out   = false;
			int stack_index       = 0;
		};
		static constexpr float k_fade_in = 0.25f, k_visible = 1.8f, k_fade_out = 0.2f, k_quick_fade_out = 0.12f;
		static constexpr float k_spacing = 5.f / 1080.f, k_base_y = 0.8f, k_pad_x = 14.f, k_height = 25.f, k_min_width = 95.f, k_gap = 4.f;

		void add( const int type, const std::string& info )
		{
			if ( info.empty( ) || info.length( ) > 200 )
				return;
			std::lock_guard lock( m_mutex );
			const float now = static_cast< float >( GetTickCount64( ) / 1000.0 );
			while ( !m_recent.empty( ) && now - m_recent.front( ).second > 2.f )
				m_recent.pop_front( );
			for ( const auto& recent : m_recent )
				if ( recent.first == info )
					return;
			m_recent.push_back( { info, now } );

			constexpr int k_max_visible = 5;
			const float height          = 30.f / 1080.f;
			window_t win{ };
			win.type              = type;
			win.info              = info;
			win.fade_in_duration  = k_fade_in;
			win.visible_duration  = k_visible;
			win.fade_out_duration = k_fade_out;
			win.total_duration    = k_fade_in + k_visible + k_fade_out;
			int visible_count     = 0;
			for ( auto& w : m_windows )
				if ( w.state != fade_out )
					visible_count++;
			for ( auto& w : m_windows ) {
				if ( w.state == fade_out )
					continue;
				w.stack_index++;
				w.target.y -= height + k_spacing;
				w.current.y -= height + k_spacing;
				if ( visible_count >= k_max_visible && w.target.y < k_base_y - ( k_max_visible - 1 ) * ( height + k_spacing ) ) {
					w.state             = fade_out;
					w.elapsed           = 0.f;
					w.fade_out_duration = k_fade_out;
				}
			}
			win.target = win.current = ImVec2( 0.5f, k_base_y );
			m_windows.push_back( win );
		}

		void update( const float dt )
		{
			std::lock_guard lock( m_mutex );
			cleanup( );
			std::sort( m_windows.begin( ), m_windows.end( ), []( const window_t& a, const window_t& b ) { return a.target.y > b.target.y; } );
			for ( auto it = m_windows.begin( ); it != m_windows.end( ); ) {
				it->elapsed += dt;
				float total = 0.f;
				if ( it->state == fade_in )
					total = it->elapsed + 0.2f;
				else if ( it->state == visible )
					total = it->fade_in_duration + it->elapsed + 0.2f;
				else
					total = it->fade_in_duration + it->visible_duration + it->elapsed + 0.2f;
				it->accent_progress = std::min( total / ( it->total_duration + 0.4f ), 1.f );
				switch ( it->state ) {
				case fade_in:
					it->alpha = std::min( it->elapsed / it->fade_in_duration, 1.f );
					if ( it->elapsed >= it->fade_in_duration ) {
						it->state   = visible;
						it->elapsed = 0.f;
						it->alpha   = 1.f;
					}
					break;
				case visible:
					it->alpha = 1.f;
					if ( it->elapsed >= it->visible_duration && !it->start_fade_out ) {
						it->start_fade_out = true;
						it->state          = fade_out;
						it->elapsed        = 0.f;
					}
					break;
				case fade_out:
					it->alpha = std::max( 1.f - it->elapsed / it->fade_out_duration, 0.f );
					if ( it->elapsed >= it->fade_out_duration ) {
						it = m_windows.erase( it );
						continue;
					}
					break;
				}
				++it;
			}
		}

		void draw( ImDrawList* draw, const ImVec2& display )
		{
			std::lock_guard lock( m_mutex );
			ImFont* font = g_render.m_fonts[ e_font_names::font_name_verdana_11 ];
			if ( !font )
				return;
			for ( const auto& win : m_windows ) {
				if ( win.state == fade_out && win.alpha <= 0.f )
					continue;
				const ImVec2 text_size = font->CalcTextSizeA( font->FontSize, FLT_MAX, 0.f, win.info.c_str( ) );
				const ImVec2 size( std::max( text_size.x + k_pad_x * 2.f, k_min_width ), k_height );
				const float stack_y = display.y * k_base_y - win.stack_index * ( k_height + k_gap );
				const ImVec2 pos( display.x * win.current.x - size.x * 0.5f, stack_y - size.y * 0.5f );
				const int a          = static_cast< int >( win.alpha * 255 );
				const ImU32 text_col = IM_COL32( 240, 240, 240, a );
				const float rounding = ImGui::GetStyle( ).WindowRounding;
				draw->AddRectFilled( pos, ImVec2( pos.x + size.x, pos.y + size.y ), IM_COL32( 15, 15, 15, a ), rounding );
				draw->AddRect( ImVec2( pos.x + 1.f, pos.y + 1.f ), ImVec2( pos.x + size.x - 1.f, pos.y + size.y - 1.f ), IM_COL32( 50, 50, 50, a ), rounding );

				const c_color accent = GET_VARIABLE( g_variables.m_accent, c_color );
				const float width    = std::max( ( size.x - 2.f ) * ( 1.f - win.accent_progress ), 0.f );
				if ( width > 0.f ) {
					const float cx = pos.x + size.x * 0.5f;
					draw->AddRectFilled( ImVec2( cx - width * 0.5f, pos.y ), ImVec2( cx + width * 0.5f, pos.y + 1.f ),
					                     ImGui::GetColorU32( ImVec4( accent[ 0 ] / 255.f, accent[ 1 ] / 255.f, accent[ 2 ] / 255.f, win.alpha ) ) );
				}

				const ImVec2 text_pos( pos.x + ( size.x - text_size.x ) * 0.5f, pos.y + ( size.y - text_size.y ) * 0.5f );
				if ( win.info.find( '(' ) != std::string::npos && win.info.find( ')' ) != std::string::npos ) {
					float x = text_pos.x;
					for ( const char ch : win.info ) {
						const char str[ 2 ] = { ch, 0 };
						draw->AddText( font, font->FontSize, ImVec2( x + 1.f, text_pos.y + 1.f ), IM_COL32( 0, 0, 0, a / 4 ), str );
						draw->AddText( font, font->FontSize, ImVec2( x, text_pos.y ), text_col, str );
						x += font->CalcTextSizeA( font->FontSize, FLT_MAX, 0.f, str ).x + ( ch == '(' || ch == ')' ? 0.3f : 0.f );
					}
				} else {
					draw->AddText( font, font->FontSize, ImVec2( text_pos.x + 1.f, text_pos.y + 1.f ), IM_COL32( 0, 0, 0, a / 4 ), win.info.c_str( ) );
					draw->AddText( font, font->FontSize, text_pos, text_col, win.info.c_str( ) );
				}
			}
		}

	private:
		std::vector< window_t > m_windows{ };
		std::deque< std::pair< std::string, float > > m_recent{ };
		std::mutex m_mutex;

		void cleanup( )
		{
			constexpr std::size_t k_max = 10;
			if ( m_windows.size( ) <= k_max )
				return;
			const std::size_t remove = m_windows.size( ) - k_max;
			std::sort( m_windows.begin( ), m_windows.end( ), []( const window_t& a, const window_t& b ) { return a.target.y < b.target.y; } );
			for ( std::size_t i = 0; i < remove && i < m_windows.size( ); i++ ) {
				if ( m_windows[ i ].state != fade_out ) {
					m_windows[ i ].state             = fade_out;
					m_windows[ i ].elapsed           = 0.f;
					m_windows[ i ].fade_out_duration = k_quick_fade_out;
				}
			}
		}
	};
	window_detect_t s_windows{ };

	/* ---- jumpstats ( botox movement.cpp jump_stats ): cmd C judged on the first pass of C + 1, its start = C's end ---- */
	struct pawn_state_t {
		bool valid = false;
		int flags  = 0;
		Vector3D origin{ }, velocity{ };
	};

	struct js_t {
		bool active = false, jb = false, void_ = false, ducked = false, duck_open = false;
		int chain = 0, ground_ticks = 0, duck_ticks = 0;
		int strafes = 0, last_dir = 0, sync_ticks = 0, gain_ticks = 0;
		float pre = 0.f, max = 0.f, peak = 0.f;
		Vector3D start{ };
	};
	js_t s_js{ };
	std::atomic< bool > s_js_void{ false };
	std::uint32_t s_js_cmd = 0;
	pawn_state_t s_js_start{ };
	bool s_js_duck = false, s_js_walk = true;
	int s_js_mouse = 0;

	pawn_state_t capture( C_CSPlayerPawn* pawn )
	{
		pawn_state_t s{ };
		if ( !pawn || !pawn->GetSceneNode( ) )
			return s;
		s.valid    = true;
		s.flags    = pawn->GetFlags( );
		s.origin   = pawn->GetSceneNode( )->GetAbsOrigin( );
		s.velocity = pawn->GetAbsVelocity( );
		return s;
	}

	float len2d( const Vector3D& v ) { return std::sqrt( v.x * v.x + v.y * v.y ); }

	void jump_stats_tick( const pawn_state_t& start, const pawn_state_t& end, const bool duck, const int mouse_dx )
	{
		auto& s = s_js;
		const bool was_ground = ( start.flags & FL_ONGROUND ) != 0, now_ground = ( end.flags & FL_ONGROUND ) != 0;
		const float speed_in = len2d( start.velocity ), speed_out = len2d( end.velocity );

		s.ground_ticks = was_ground ? s.ground_ticks + 1 : 0;
		if ( s.ground_ticks > 2 )
			s.chain = 0;

		const auto take_off = [ & ]( const bool jb ) {
			s.active  = true;
			s.jb      = jb;
			s.void_   = false;
			s.start   = start.origin;
			s.peak    = start.origin.z;
			s.pre     = speed_in;
			s.max     = speed_in;
			s.strafes = s.last_dir = s.sync_ticks = s.gain_ticks = 0;
			s.ducked = s.duck_open = duck;
			s.duck_ticks           = 0;
		};

		if ( was_ground && !now_ground ) {
			s.chain = s.ground_ticks == 1 ? s.chain + 1 : 0;
			take_off( false );
		} else if ( !was_ground && !now_ground && start.velocity.z <= 0.f && end.velocity.z > 0.f )
			take_off( true );

		if ( !s.active )
			return;

		if ( !now_ground ) {
			s.max  = std::max( s.max, speed_out );
			s.peak = std::max( s.peak, end.origin.z );
			if ( speed_out > 50.f ) {
				++s.sync_ticks;
				if ( speed_out > speed_in + 0.000001f )
					++s.gain_ticks;
			}
			const int dir = mouse_dx > 0 ? 1 : mouse_dx < 0 ? -1 : 0;
			if ( dir && dir != s.last_dir ) {
				++s.strafes;
				s.last_dir = dir;
			}
			if ( s.duck_open && duck )
				++s.duck_ticks;
			else
				s.duck_open = false;
			if ( s_js_void.exchange( false ) )
				s.void_ = true;
			return;
		}

		s.active = false;
		if ( s.void_ || std::fabs( end.origin.z - s.start.z ) >= ( s.jb ? 16.f : 2.f ) )
			return;

		const float distance     = len2d( end.origin - s.start ) + 32.f;
		const float min_distance = GET_VARIABLE( g_variables.m_jump_stats_show_fails, bool ) ? 150.f : 220.f;
		if ( distance <= min_distance || distance >= 280.f )
			return;

		struct type_t {
			const char* name;
			float tiers[ 5 ];
		};
		static constexpr type_t k_jump       = { "J", { 227.f, 232.f, 237.f, 241.f, 243.f } };
		static constexpr type_t k_long       = { "LJ", { 230.f, 235.f, 240.f, 244.f, 246.f } };
		static constexpr type_t k_mini       = { "MJ", { 220.f, 225.f, 230.f, 234.f, 236.f } };
		static constexpr type_t k_bhop       = { "BH", { 230.f, 234.f, 235.f, 238.f, 240.f } };
		static constexpr type_t k_multi_bhop = { "MBH", { 235.f, 237.f, 242.f, 245.f, 247.f } };
		static constexpr type_t k_jump_bug   = { "JB", { 250.f, 255.f, 260.f, 265.f, 268.f } };
		static constexpr const char* k_colors[ 6 ] = { "#bebebe", "#4b6af9", "#41fe3f", "#fc0301", "#e0ad37", "#d22ce4" };

		const type_t& type = s.jb ? k_jump_bug : s.chain > 1 ? k_multi_bhop : s.chain == 1 ? k_bhop : !s.ducked ? k_jump : s.duck_ticks <= 1 ? k_mini : k_long;
		int tier = 0;
		while ( tier < 5 && distance >= type.tiers[ tier ] )
			++tier;
		const int sync = s.sync_ticks ? static_cast< int >( s.gain_ticks * 100.f / s.sync_ticks ) : 0;

		const std::string html = std::format( R"(<font color="{0}"> {2}: {3:.2f}</font><font color="{1}"> units | </font>)"
		                                      R"(<font color="{0}">{4}</font><font color="{1}"> strafes | </font>)"
		                                      R"(<font color="{0}">{5:.0f}</font><font color="{1}"> pre | </font>)"
		                                      R"(<font color="{0}">{6:.0f}</font><font color="{1}"> max | </font>)"
		                                      R"(<font color="{0}">{7:.2f}</font><font color="{1}"> height | </font>)"
		                                      R"(<font color="{0}">{8}%</font><font color="{1}"> sync</font>)",
		                                      k_colors[ tier ], k_colors[ 0 ], type.name, distance, s.strafes, s.pre, s.max, s.peak - s.start.z, sync );
		const std::string plain = std::format( "{}: {:.2f} units | {} strafes | {:.0f} pre | {:.0f} max | {:.2f} height | {}% sync", type.name, distance,
		                                       s.strafes, s.pre, s.max, s.peak - s.start.z, sync );
		n_indicators::chat_print( html, plain );
		MESSAGE_INFO( "[f_practice] jumpstat %s", plain.c_str( ) );
	}

	void jump_stats_cmd( CUserCmd* cmd, C_CSPlayerPawn* pawn )
	{
		if ( !GET_VARIABLE( g_variables.m_jump_stats, bool ) || !pawn || !pawn->IsEntityAlive( ) ) {
			s_js       = { };
			s_js_cmd   = 0;
			s_js_start = { };
			return;
		}

		const std::uint32_t number = cmd->CommandNumber;
		if ( number != s_js_cmd ) {
			const pawn_state_t now = capture( pawn );
			if ( s_js_start.valid && now.valid && number == s_js_cmd + 1 && s_js_walk )
				jump_stats_tick( s_js_start, now, s_js_duck, s_js_mouse );
			else if ( number != s_js_cmd + 1 )
				s_js.active = false;
			if ( !s_js_walk )
				s_js.active = false;
			s_js_cmd   = number;
			s_js_start = now;
		}

		/* last pass wins: the cmd as it goes out */
		s_js_duck  = cmd->IsHeld( IN_DUCK );
		s_js_mouse = cmd->Base( ) ? cmd->Base( )->MouseDX : 0;
		s_js_walk  = pawn->GetMoveType( ) == MOVETYPE_WALK;
	}

	void practice_think( C_CSPlayerPawn* pawn )
	{
		const bool window    = GET_VARIABLE( g_variables.m_practice_window, bool );
		const bool sourcemod = GET_VARIABLE( g_variables.m_practice_sourcemod, bool );
		const bool cheats    = n_practice::convar_float( "sv_cheats", 0.f ) != 0.f;
		const int cp_key     = GET_VARIABLE( g_variables.m_practice_cp_key, key_bind_t ).m_key;
		const int tp_key     = GET_VARIABLE( g_variables.m_practice_tp_key, key_bind_t ).m_key;

		{
			std::scoped_lock lock( s_view_mutex );
			s_view = { window && GET_VARIABLE( g_variables.m_practice_window_show, bool ) && pawn && pawn->IsEntityAlive( ), cheats, cp_key, tp_key };
		}

		/* botox g_input.is_key_released: the release edge */
		const auto released = [ & ]( const int index, const int key ) {
			const bool down = n_practice::key_down( key );
			const bool edge = s_cp_was[ index ] && !down;
			s_cp_was[ index ] = down;
			return edge && !n_practice::keys_blocked( );
		};
		const bool cp = released( 0, cp_key ), tp = released( 1, tp_key );

		if ( !window || ( !sourcemod && !cheats ) || !pawn || !pawn->IsEntityAlive( ) || !pawn->GetSceneNode( ) )
			return;

		if ( cp ) {
			if ( !( pawn->GetFlags( ) & FL_ONGROUND ) ) {
				g_logger.print( "[practice] you need to be on ground to set a checkpoint." );
				return;
			}
			/* unknown client cmds forward to server ( sourcemod style plugin ) */
			if ( sourcemod )
				g_interfaces.m_engine_client->client_cmd_unrestricted( "sm_saveloc" );
			if ( Interfaces::pCSGOInput )
				if ( const Vector3D* view = Interfaces::pCSGOInput->GetViewAngles( ) )
					s_cp_ang = *view;
			s_cp_pos = pawn->GetSceneNode( )->GetAbsOrigin( );
			g_logger.print( "[practice] saved checkpoint." );
			MESSAGE_INFO( "[f_practice] cp %.2f %.2f %.2f", s_cp_pos.x, s_cp_pos.y, s_cp_pos.z );
		} else if ( tp ) {
			if ( sourcemod )
				g_interfaces.m_engine_client->client_cmd_unrestricted( "sm_tp @me" );
			if ( !cheats || s_cp_ang.IsZero( ) || s_cp_pos.IsZero( ) )
				return;
			/* setpos / setang: client.dll + server.dll command strings ( 1.42.0.1 ); no vscript in cs2, velocity is not zeroed */
			const std::string command =
				std::format( "setpos {} {} {};setang {} {} {}", s_cp_pos.x, s_cp_pos.y, s_cp_pos.z, s_cp_ang.x, s_cp_ang.y, s_cp_ang.z );
			g_interfaces.m_engine_client->client_cmd_unrestricted( command.c_str( ) );
			MESSAGE_INFO( "[f_practice] tp: %s", command.c_str( ) );
		}
	}

	void practice_render( )
	{
		practice_view_t view{ };
		{
			std::scoped_lock lock( s_view_mutex );
			view = s_view;
		}
		ImFont* bold = g_render.m_fonts[ e_font_names::font_name_verdana_bd_11 ];
		if ( !view.show || !bold )
			return;

		constexpr const char* title = "practice";
		const ImVec2 title_size     = bold->CalcTextSizeA( bold->FontSize, FLT_MAX, 0.f, title );
		ImGui::SetNextWindowSizeConstraints( ImVec2( title_size.x + 25.f, title_size.y + 5.f ), ImVec2( FLT_MAX, FLT_MAX ) );
		ImGui::Begin( "botox-practice-window-ui", nullptr,
		              ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize );
		n_practice::panel_chrome( title );
		ImGui::SetCursorPosY( 30.f );
		if ( !GET_VARIABLE( g_variables.m_practice_sourcemod, bool ) && !view.cheats )
			ImGui::Text( "sv_cheats is not enabled" );
		else {
			ImGui::Text( "%s - checkpoint", key_name( view.cp_key ).c_str( ) );
			ImGui::Text( "%s - teleport", key_name( view.tp_key ).c_str( ) );
		}
		ImGui::End( );
	}
}

/* ---- shared helpers ---- */

float n_practice::now( )
{
	static const auto start = std::chrono::steady_clock::now( );
	return std::chrono::duration< float >( std::chrono::steady_clock::now( ) - start ).count( );
}

/* ponytail: menu + window focus only ( no cs2 input layer yet: chat / console typing still reaches binds ) */
static bool window_unfocused( )
{
	DWORD process = 0;
	GetWindowThreadProcessId( GetForegroundWindow( ), &process );
	return process != GetCurrentProcessId( );
}

bool n_practice::keys_blocked( ) { return g_menu.m_opened || window_unfocused( ); }

bool n_practice::binds_blocked( ) { return g_menu.m_typing || window_unfocused( ); }

bool n_practice::key_down( const int vk )
{
	return vk > 0 && vk < 256 && ( GetAsyncKeyState( vk ) & 0x8000 ) != 0;
}

static bool bind_live( const key_bind_t& bind )
{
	const bool blocked = n_practice::binds_blocked( );
	switch ( bind.m_key_style ) {
	case 0: return true;
	case 1: return n_practice::key_down( bind.m_key ) && !blocked;
	case 2: {
		/* ponytail: polled edge, a press + release between two calls is missed */
		static std::unordered_map< const key_bind_t*, std::pair< bool, bool > > s_state;
		/* game thread ( features ) + render thread ( keybind indicators ) */
		static std::mutex s_mutex;
		std::scoped_lock lock( s_mutex );
		auto& [ was_down, on ] = s_state[ &bind ];
		const bool is_down     = n_practice::key_down( bind.m_key ) && !blocked;
		if ( was_down && !is_down && !blocked )
			on = !on;
		was_down = is_down;
		return on;
	}
	default: return false;
	}
}

/* csgo check_input: always asked live ( a toggle counts its releases in there, skipping it under a replay would lose flips ) */
static bool replay_bind( const bool live, const int key, const int style )
{
	if ( !n_practice::rec_in_feat_scope( ) )
		return live;
	const int play = n_practice::rec_bind_play( key, style );
	const bool on  = play >= 0 ? play != 0 : live;
	if ( on )
		n_practice::rec_bind_note( key, style );
	return on;
}

bool n_practice::bind_active( const key_bind_t& bind ) { return replay_bind( bind_live( bind ), bind.m_key, bind.m_key_style ); }

bool n_practice::hold_active( const int vk ) { return replay_bind( key_down( vk ) && !binds_blocked( ), vk, 1 ); }

bool n_practice::edge_t::pressed( const key_bind_t& bind )
{
	const bool now  = key_down( bind.m_key ) && !keys_blocked( );
	const bool edge = now && !m_was;
	m_was           = now;
	return edge;
}

C_CSPlayerPawn* n_practice::local_pawn( )
{
	return in_game( ) ? C_CSPlayerPawn::GetLocalPlayer( ) : nullptr;
}

bool n_practice::in_game( )
{
	return Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( );
}

bool n_practice::w2s( const Vector3D& world, ImVec2& out )
{
	Vector2D screen{ };
	if ( !Math::WorldToScreen( world, screen ) || !std::isfinite( screen.x ) || !std::isfinite( screen.y ) )
		return false;
	out = ImVec2( screen.x, screen.y );
	return true;
}

void n_practice::angle_vectors( const Vector3D& angles, Vector3D* forward )
{
	constexpr float k_rad = 3.14159265358979323846f / 180.f;
	const float sp = std::sin( angles.x * k_rad ), cp = std::cos( angles.x * k_rad );
	const float sy = std::sin( angles.y * k_rad ), cy = std::cos( angles.y * k_rad );
	if ( forward )
		*forward = Vector3D( cp * cy, cp * sy, -sp );
}

float n_practice::convar_float( const char* name, const float fallback )
{
	CConVar* const var = Interfaces::pConVar ? Interfaces::pConVar->GetConVar( name ) : nullptr;
	if ( !var )
		return fallback;
	/* lua_api.cpp e_cvar_type order */
	const CVarValue& v = var->value;
	switch ( var->nType ) {
	case 0: return v.i1 ? 1.f : 0.f;
	case 1: return static_cast< float >( v.i16 );
	case 2: return static_cast< float >( v.u16 );
	case 3: return static_cast< float >( v.i32 );
	case 4: return static_cast< float >( v.u32 );
	case 5: return static_cast< float >( v.i64 );
	case 6: return static_cast< float >( v.u64 );
	case 7: return v.fl;
	case 8: return static_cast< float >( v.db );
	default: return fallback;
	}
}

/* f_move trace: reads start solid at +0xbb ( docs\offsets_f_move.md ), clear path = Fraction 1 */
bool n_practice::trace( const Vector3D& from, const Vector3D& to, const std::uint64_t mask, CGameTrace& out )
{
	return f_move::trace_line( from, to, out, mask );
}

std::string n_practice::map_name( )
{
	return g_movement_recorder.m_current_map;
}

void n_practice::queue( std::function< void( ImDrawList* ) > fn )
{
	s_building.emplace_back( std::move( fn ) );
}

unsigned int n_practice::accent_u32( const float alpha )
{
	const ImVec4 c = ImGui::GetStyleColorVec4( ImGuiCol_Accent );
	return ImGui::GetColorU32( ImVec4( c.x, c.y, c.z, alpha ) );
}

void n_practice::panel( const ImVec2& anchor, std::string title, std::vector< row_t > rows, const float alpha, const bool above, const float gap )
{
	if ( alpha <= 0.f )
		return;
	queue( [ x = anchor.x, y = anchor.y, title = std::move( title ), rows = std::move( rows ), alpha, above, gap ]( ImDrawList* list ) {
		ImFont* font = g_render.m_fonts[ e_font_names::font_name_verdana_11 ];
		ImFont* bold = g_render.m_fonts[ e_font_names::font_name_verdana_bd_11 ];
		if ( !font || !bold )
			return;

		constexpr float band = 25.f, pad = 8.f;
		const auto tw        = []( ImFont* f, const std::string& s ) { return f->CalcTextSizeA( f->FontSize, FLT_MAX, 0.f, s.c_str( ) ).x; };
		const float row_h    = font->FontSize + 2.f;

		float width = tw( bold, title ) + 40.f;
		for ( const auto& r : rows )
			width = std::max( width, tw( font, r.label ) + 22.f + tw( font, r.value ) + pad * 2.f );
		const float height = rows.empty( ) ? band : band + pad + row_h * static_cast< float >( rows.size( ) );

		const float x0 = std::floor( x - width * 0.5f );
		const float y0 = std::floor( above ? y - gap - height : y + gap );
		const ImVec2 p0( x0, y0 ), p1( x0 + width, y0 + height );

		const float rounding = ImGui::GetStyle( ).WindowRounding;
		ImVec4 bg            = ImGui::GetStyleColorVec4( ImGuiCol_WindowBg );
		bg.w                 = alpha;
		ImVec4 accent        = ImGui::GetStyleColorVec4( ImGuiCol_Accent );
		accent.w             = alpha;

		list->AddRectFilled( p0, p1, ImGui::GetColorU32( bg ), rounding );
		list->AddRectFilled( p0, ImVec2( p1.x, y0 + band ), ImColor( 25 / 255.f, 25 / 255.f, 25 / 255.f, alpha ), rounding,
		                     rows.empty( ) ? ImDrawFlags_RoundCornersAll : ImDrawFlags_RoundCornersTop );
		RenderFadedGradientLine( list, ImVec2( x0, y0 + band - 1.f ), ImVec2( width, 1.f ), ImColor( accent ) );

		const ImVec2 ts = bold->CalcTextSizeA( bold->FontSize, FLT_MAX, 0.f, title.c_str( ) );
		list->AddText( bold, bold->FontSize, ImVec2( std::floor( x0 + ( width - ts.x ) * 0.5f ), std::floor( y0 + ( band - ts.y ) * 0.5f ) ),
		               ImColor( 1.f, 1.f, 1.f, alpha ), title.c_str( ) );

		float row_y = y0 + band + 2.f;
		for ( const auto& r : rows ) {
			const ImU32 value_col = r.tone == tone_accent ? ImGui::GetColorU32( accent )
			                        : r.tone == tone_grey ? static_cast< ImU32 >( ImColor( 0.5f, 0.5f, 0.5f, alpha ) )
			                                              : static_cast< ImU32 >( ImColor( 1.f, 1.f, 1.f, alpha ) );
			list->AddText( font, font->FontSize, ImVec2( x0 + pad, row_y ), ImColor( 0.63f, 0.63f, 0.63f, alpha ), r.label.c_str( ) );
			list->AddText( font, font->FontSize, ImVec2( x0 + width - pad - tw( font, r.value ), row_y ), value_col, r.value.c_str( ) );
			row_y += row_h;
		}

		list->AddRect( ImVec2( x0 + 1.f, y0 + 1.f ), ImVec2( p1.x - 1.f, p1.y - 1.f ), ImColor( 50 / 255.f, 50 / 255.f, 50 / 255.f, alpha ), rounding );
	} );
}

void n_practice::dot( const ImVec2& c, const float r, const unsigned int ring, const float alpha )
{
	queue( [ c, r, ring, alpha ]( ImDrawList* list ) {
		ImVec4 bg = ImGui::GetStyleColorVec4( ImGuiCol_WindowBg );
		bg.w      = alpha;
		list->AddCircleFilled( c, r, ImGui::GetColorU32( bg ), 32 );
		list->AddCircle( c, r, ImColor( 50 / 255.f, 50 / 255.f, 50 / 255.f, alpha ), 32, 3.f );
		list->AddCircle( c, r - 0.5f, ring, 32, 1.f );
	} );
}

void n_practice::panel_chrome( const char* title, const float alpha )
{
	constexpr float band = 25.f;
	ImFont* bold         = g_render.m_fonts[ e_font_names::font_name_verdana_bd_11 ];
	ImGuiWindow* window  = ImGui::GetCurrentWindow( );
	ImDrawList* list     = window->DrawList;
	const ImVec2 pos = window->Pos, size = window->Size;
	const float rounding = ImGui::GetStyle( ).WindowRounding;

	ImGui::PushClipRect( pos, ImVec2( pos.x + size.x, pos.y + band ), false );
	list->AddRectFilled( pos, ImVec2( pos.x + size.x, pos.y + band ), ImColor( 25 / 255.f, 25 / 255.f, 25 / 255.f, alpha ), rounding, ImDrawFlags_RoundCornersTop );
	ImGui::PopClipRect( );

	RenderFadedGradientLine( list, ImVec2( pos.x, pos.y + band - 1.f ), ImVec2( size.x, 1.f ), static_cast< ImColor >( ImGui::GetColorU32( ImGuiCol_Accent ) ) );

	if ( bold ) {
		const ImVec2 ts = bold->CalcTextSizeA( bold->FontSize, FLT_MAX, 0.f, title );
		list->AddText( bold, bold->FontSize, ImVec2( pos.x + ( size.x - ts.x ) / 2.f, pos.y + ( band - ts.y ) / 2.f ), ImColor( 1.f, 1.f, 1.f, alpha ), title );
	}

	ImGui::PushClipRect( ImVec2( pos.x + 1.f, pos.y + 1.f ), ImVec2( pos.x + size.x - 1.f, pos.y + size.y - 1.f ), false );
	list->AddRect( ImVec2( pos.x + 1.f, pos.y + 1.f ), ImVec2( pos.x + size.x - 1.f, pos.y + size.y - 1.f ), ImColor( 50 / 255.f, 50 / 255.f, 50 / 255.f, alpha ),
	               rounding );
	ImGui::PopClipRect( );
}

void n_practice::notify_render( ImDrawList* list )
{
	s_windows.update( ImGui::GetIO( ).DeltaTime );
	s_windows.draw( list, ImGui::GetIO( ).DisplaySize );
}

void n_practice::jump_stats_void( )
{
	s_js_void = true;
}

/* menu_deps.h: botox movement_add_window = notification stack ( any thread ) */
void movement_add_window( const int type, const std::string& text )
{
	s_windows.add( type, text );
}

/* ---- module ---- */

void f_practice::setup( ) { }

void f_practice::shutdown( )
{
	std::scoped_lock lock( s_draw_mutex );
	s_ready.clear( );
}

void f_practice::on_frame_stage( int )
{
	if ( g_ctx.m_unloading )
		return;
	n_practice::rec_frame_stage( );
}

void f_practice::on_override_view( CViewSetup* ) { }

void f_practice::on_paint( )
{
	if ( g_ctx.m_unloading )
		return;

	s_building.clear( );
	C_CSPlayerPawn* const pawn = n_practice::local_pawn( );
	practice_think( pawn );
	n_practice::rec_paint( );
	n_practice::dist_paint( );
	n_practice::finder_paint( );

	std::scoped_lock lock( s_draw_mutex );
	s_ready.swap( s_building );
}

void f_practice::on_render( ImDrawList* list )
{
	if ( g_ctx.m_unloading || !list )
		return;
	n_practice::dist_render( list );
	{
		std::scoped_lock lock( s_draw_mutex );
		for ( const auto& fn : s_ready )
			fn( list );
	}
	n_practice::points_render( );
	practice_render( );
	n_practice::rec_render( );
	n_practice::notify_render( ImGui::GetForegroundDrawList( ) );
}

void f_practice::on_create_move( CUserCmd* cmd )
{
	if ( g_ctx.m_unloading || !cmd || !cmd->Base( ) )
		return;
	C_CSPlayerPawn* const pawn = Globals::LocalPlayerPawn;
	n_practice::rec_create_move( cmd );
	n_practice::dist_create_move( cmd );
	n_practice::finder_create_move( cmd );
	jump_stats_cmd( cmd, pawn );
}

void f_practice::on_event( void*, const char* name )
{
	if ( !g_ctx.m_unloading && name )
		n_practice::rec_event( name );
}

void f_practice::on_level_init( const char* map )
{
	n_practice::rec_level( map ? map : "" );
	n_practice::dist_level( );
	n_practice::finder_level( );
	s_js = { };
}

void f_practice::on_level_shutdown( )
{
	n_practice::rec_level( "" );
	n_practice::dist_level( );
	n_practice::finder_level( );
	s_js = { };
}
