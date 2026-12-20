#include "view.h"
#include "../hud/hud.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <numbers>

/* csgo overlays.cpp ( scope lines, spread circle ) + indicators.cpp ( sniper crosshair, net graph text, low fps warning ).
   game thread builds a snapshot in on_paint, render thread draws it */
namespace
{
	struct snapshot_t {
		bool m_in_game = false, m_alive = false, m_scoped = false, m_sniper = false, m_gun = false, m_third_person = false;
		float m_spread_radius = 0.f;
		int m_ping = 0;
		float m_tick_rate = 0.f;
		bool m_connected = false;
	};

	std::mutex g_lock;
	snapshot_t g_snapshot{ };

	/* ---- weapon accuracy ( C_CSWeaponBase vtable[415] GetInaccuracy, GetSpread reads vdata m_flSpread[ m_weaponMode ] ) ---- */
	using inaccuracy_fn = float( __fastcall* )( void*, float*, float* );
	using spread_fn     = float( __fastcall* )( void* );
	inaccuracy_fn g_inaccuracy = nullptr;
	spread_fn g_spread         = nullptr;
	bool g_accuracy_resolved   = false;

	void resolve_accuracy( )
	{
		if ( g_accuracy_resolved )
			return;
		g_accuracy_resolved = true;

		g_inaccuracy = reinterpret_cast< inaccuracy_fn >( Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 ? 55 56 57 48 81 EC ? ? ? ? 44 0F 29 84 24" ) );
		g_spread     = reinterpret_cast< spread_fn >(
            Utils::Memory::SignatureScan( "client.dll", "48 63 91 ? ? ? ? 48 8B 81 ? ? ? ? 85 D2 78 ? 48 83 FA 02 73 ? F3 0F 10 84 90 50 07 00 00" ) );

		/* GetSpread hardcodes vdata +0x750 and weapon +0x1a40: only trusted while the schema agrees */
		const std::uint32_t spread_offset = SchemaManager::GetOffset( "CCSWeaponBaseVData", "m_flSpread" );
		const std::uint32_t mode_offset   = SchemaManager::GetOffset( "C_CSWeaponBase", "m_weaponMode" );
		if ( spread_offset != 0x750 || mode_offset != 0x1a40 ) {
			MESSAGE_ERROR( "[f_view] spread: schema m_flSpread %#x m_weaponMode %#x != GetSpread's 0x750 / 0x1a40, inaccuracy overlay off", spread_offset,
			               mode_offset );
			g_spread = nullptr;
		}
		MESSAGE_INFO( "[f_view] accuracy: GetInaccuracy %p GetSpread %p", reinterpret_cast< void* >( g_inaccuracy ), reinterpret_cast< void* >( g_spread ) );
	}

	bool seh_accuracy( void* weapon, float& inaccuracy, float& spread )
	{
		__try {
			inaccuracy = g_inaccuracy( weapon, nullptr, nullptr );
			spread     = g_spread( weapon );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	/* GetInaccuracy updates the accuracy block ( m_flTurningInaccuracyDelta .. m_flRecoilIndex ): copy kept and put back */
	bool weapon_spread( C_BaseEntity* weapon, float& total )
	{
		resolve_accuracy( );
		if ( !g_inaccuracy || !g_spread )
			return false;

		const std::uint32_t begin = SchemaManager::GetOffset( "C_CSWeaponBase", "m_flTurningInaccuracyDelta" );
		const std::uint32_t end   = SchemaManager::GetOffset( "C_CSWeaponBase", "m_flRecoilIndex" );
		if ( !begin || end < begin || end - begin + 4 > 0x100 )
			return false;

		std::uint8_t backup[ 0x100 ]{ };
		auto* const block = reinterpret_cast< std::uint8_t* >( weapon ) + begin;
		std::memcpy( backup, block, end - begin + 4 );

		float inaccuracy = 0.f, spread = 0.f;
		const bool ok = seh_accuracy( weapon, inaccuracy, spread );
		std::memcpy( block, backup, end - begin + 4 );
		if ( !ok ) {
			MESSAGE_ERROR( "[f_view] spread: accuracy call faulted, inaccuracy overlay off" );
			g_inaccuracy = nullptr;
			return false;
		}

		static bool logged = false;
		if ( !logged && inaccuracy > 0.f ) {
			logged = true;
			MESSAGE_INFO( "[f_view] spread: inaccuracy %.5f spread %.5f", inaccuracy, spread );
		}
		total = inaccuracy + spread;
		return std::isfinite( total );
	}

	bool is_gun( const int id )
	{
		static constexpr int k_guns[] = { 1, 2, 3, 4, 7, 8, 9, 10, 11, 13, 14, 16, 17, 19, 23, 24, 25, 26, 27, 28, 29, 30, 32, 33, 34, 35, 36, 38, 39, 40, 60, 61, 63, 64 };
		return std::find( std::begin( k_guns ), std::end( k_guns ), id ) != std::end( k_guns );
	}

	bool is_sniper( const int id ) { return id == 9 || id == 11 || id == 38 || id == 40; }

	float tick_rate( )
	{
		static int last_tick = -1;
		static double last_time = 0.0, rate = 0.0;
		CGlobalVars* const globals = Interfaces::GlobalVars( );
		if ( !globals )
			return 0.f;

		const double now = n_hud::now_seconds( );
		if ( last_tick < 0 || globals->TickCount < last_tick ) {
			last_tick = globals->TickCount;
			last_time = now;
			return static_cast< float >( rate );
		}
		if ( now - last_time >= 1.0 ) {
			rate      = ( globals->TickCount - last_tick ) / ( now - last_time );
			last_tick = globals->TickCount;
			last_time = now;
		}
		return static_cast< float >( rate );
	}

	/* ---- drawing helpers ---- */
	ImDrawList* list( ) { return ImGui::GetBackgroundDrawList( ); }

	float width( ) { return g_ctx.m_width; }
	float height( ) { return g_ctx.m_height; }

	/* screen centred draws widen with the stretched world ( csgo push_crosshair_rect ) */
	float squeeze_x( const float x )
	{
		const float aspect = n_view::overlay_aspect_scale( );
		if ( std::fabs( aspect - 1.f ) < 0.001f || width( ) <= 0.f )
			return x;
		const float center = width( ) * 0.5f;
		return center + ( x - center ) * aspect;
	}

	void rect( float x1, const float y1, float x2, const float y2, const ImU32 color )
	{
		if ( x2 <= x1 || y2 <= y1 )
			return;
		x1 = squeeze_x( x1 );
		x2 = squeeze_x( x2 );
		list( )->AddRectFilled( ImVec2( x1, y1 ), ImVec2( x2, y2 ), color );
	}

	/* edge = picked colour, centre = same at alpha 0, +0.5 px on the rim like the engine fan */
	void gradient_disc( const float x, const float y, const float radius, const int segments, const ImU32 edge )
	{
		ImDrawList* const draw = list( );
		const ImU32 inner      = edge & ~IM_COL32_A_MASK;
		const ImVec2 uv        = ImGui::GetFontTexUvWhitePixel( );
		const float stretch    = n_view::overlay_aspect_scale( );
		draw->PrimReserve( segments * 3, segments * 3 );
		for ( int i = 0; i < segments; ++i ) {
			const float a0 = 2.f * std::numbers::pi_v< float > * i / segments;
			const float a1 = 2.f * std::numbers::pi_v< float > * ( i + 1 ) / segments;
			draw->PrimWriteVtx( ImVec2( x + std::cos( a0 ) * radius * stretch + 0.5f, y + std::sin( a0 ) * radius + 0.5f ), uv, edge );
			draw->PrimWriteVtx( ImVec2( x + std::cos( a1 ) * radius * stretch + 0.5f, y + std::sin( a1 ) * radius + 0.5f ), uv, edge );
			draw->PrimWriteVtx( ImVec2( x, y ), uv, inner );
			const ImDrawIdx base = static_cast< ImDrawIdx >( draw->_VtxCurrentIdx - 3 );
			draw->PrimWriteIdx( base );
			draw->PrimWriteIdx( static_cast< ImDrawIdx >( base + 1 ) );
			draw->PrimWriteIdx( static_cast< ImDrawIdx >( base + 2 ) );
		}
	}

	void text( ImFont* font, const ImVec2& at, const char* value, const ImU32 color, const ImU32 shadow, const int style )
	{
		ImDrawList* const draw = list( );
		const float size       = font->FontSize;
		if ( style == 1 )
			draw->AddText( font, size, ImVec2( at.x + 1.f, at.y + 1.f ), shadow, value );
		else if ( style == 2 )
			for ( int dx = -1; dx <= 1; ++dx )
				for ( int dy = -1; dy <= 1; ++dy )
					if ( dx || dy )
						draw->AddText( font, size, ImVec2( at.x + dx, at.y + dy ), shadow, value );
		draw->AddText( font, size, at, color, value );
	}

	/* ---- remove scope: 1 px black cross where the lens lines were ---- */
	void scope_lines( const snapshot_t& s )
	{
		if ( !GET_VARIABLE( g_variables.m_remove_scope, bool ) || !s.m_alive || !s.m_sniper || !s.m_scoped )
			return;
		const float cx = std::floor( width( ) * 0.5f ), cy = std::floor( height( ) * 0.5f );
		list( )->AddRectFilled( ImVec2( cx, 0.f ), ImVec2( cx + 1.f, height( ) ), IM_COL32( 0, 0, 0, 255 ) );
		list( )->AddRectFilled( ImVec2( 0.f, cy ), ImVec2( width( ), cy + 1.f ), IM_COL32( 0, 0, 0, 255 ) );
	}

	void spread_circle( const snapshot_t& s )
	{
		if ( !GET_VARIABLE( g_variables.m_inaccuracy_overlay, bool ) || !s.m_alive || !s.m_gun || !( s.m_spread_radius >= 4.f ) )
			return;
		const float x = std::floor( width( ) * 0.5f ), y = std::floor( height( ) * 0.5f );
		const ImU32 color = GET_VARIABLE( g_variables.m_inaccuracy_overlay_color, c_color ).get_u32( );
		gradient_disc( x, y, s.m_spread_radius, std::min( static_cast< int >( s.m_spread_radius * std::numbers::pi_v< float > ), 512 ), color );
	}

	/* ---- sniper crosshair ( csgo indicators.cpp, 4 styles ) ---- */
	void ring( const float x1, const float y1, const float x2, const float y2, const ImU32 color, const bool corners )
	{
		if ( corners ) {
			rect( x1 - 1.f, y1 - 1.f, x2 + 1.f, y2 + 1.f, color );
			return;
		}
		rect( x1, y1 - 1.f, x2, y1, color );
		rect( x1, y2, x2, y2 + 1.f, color );
		rect( x1 - 1.f, y1, x1, y2, color );
		rect( x2, y1, x2 + 1.f, y2, color );
	}

	void sniper_clarity( const float cx, const float cy, const bool outline )
	{
		const float x = std::floor( cx ), y = std::floor( cy );
		if ( outline ) {
			const c_color outline_color = GET_VARIABLE( g_variables.m_sniper_crosshair_outline_color, c_color );
			rect( x - 3.f, y - 3.f, x + 3.f, y + 3.f, outline_color.get_u32( 0.15f ) );
			rect( x - 2.f, y - 2.f, x + 2.f, y + 2.f, outline_color.get_u32( ) );
		}
		rect( x - 1.f, y - 1.f, x + 1.f, y + 1.f, GET_VARIABLE( g_variables.m_sniper_crosshair_color, c_color ).get_u32( ) );
	}

	void sniper_interwebz( const float cx, const float cy )
	{
		const float size      = GET_VARIABLE( g_variables.m_sniper_crosshair_interwebz_size, float );
		const float length    = std::floor( 7.f * size + 0.5f );
		const float gap       = static_cast< float >( GET_VARIABLE( g_variables.m_sniper_crosshair_interwebz_gap, int ) );
		const int thickness_i = GET_VARIABLE( g_variables.m_sniper_crosshair_interwebz_thickness, int );
		const float thickness = static_cast< float >( thickness_i < 1 ? 1 : thickness_i );

		const float lo_x = std::floor( cx ) - std::floor( thickness * 0.5f ), hi_x = lo_x + thickness;
		const float lo_y = std::floor( cy ) - std::floor( thickness * 0.5f ), hi_y = lo_y + thickness;

		const ImU32 color         = GET_VARIABLE( g_variables.m_sniper_crosshair_color, c_color ).get_u32( );
		const ImU32 outline_color = GET_VARIABLE( g_variables.m_sniper_crosshair_outline_color, c_color ).get_u32( );
		const bool arm_corners    = GET_VARIABLE( g_variables.m_sniper_crosshair_interwebz_arm_corners, bool );

		const float arms[ 4 ][ 4 ] = {
			{ lo_x - gap - length, lo_y, lo_x - gap, hi_y },
			{ hi_x + gap, lo_y, hi_x + gap + length, hi_y },
			{ lo_x, lo_y - gap - length, hi_x, lo_y - gap },
			{ lo_x, hi_y + gap, hi_x, hi_y + gap + length },
		};
		for ( const auto& arm : arms )
			ring( arm[ 0 ], arm[ 1 ], arm[ 2 ], arm[ 3 ], outline_color, arm_corners );
		for ( const auto& arm : arms )
			rect( arm[ 0 ], arm[ 1 ], arm[ 2 ], arm[ 3 ], color );

		ring( lo_x, lo_y, hi_x, hi_y, outline_color, GET_VARIABLE( g_variables.m_sniper_crosshair_interwebz_dot_corners, bool ) );
		rect( lo_x, lo_y, hi_x, hi_y, GET_VARIABLE( g_variables.m_sniper_crosshair_dot_color, c_color ).get_u32( ) );
	}

	int csgo_round( const float value ) { return static_cast< int >( std::floor( value + 0.5f ) ); }

	void csgo_rect( const int x0, const int y0, const int x1, const int y1, const ImU32 color, const bool outline, const float outline_thickness,
	                const ImU32 outline_color )
	{
		if ( outline )
			rect( static_cast< float >( static_cast< int >( x0 - outline_thickness ) ), static_cast< float >( static_cast< int >( y0 - outline_thickness ) ),
			      static_cast< float >( static_cast< int >( x1 + outline_thickness ) ), static_cast< float >( static_cast< int >( y1 + outline_thickness ) ),
			      outline_color );
		rect( static_cast< float >( x0 ), static_cast< float >( y0 ), static_cast< float >( x1 ), static_cast< float >( y1 ), color );
	}

	void sniper_custom( )
	{
		const float yres          = height( ) / 480.f;
		const c_color color_var   = GET_VARIABLE( g_variables.m_sniper_crosshair_color, c_color );
		c_color outline_var       = GET_VARIABLE( g_variables.m_sniper_crosshair_outline_color, c_color );
		outline_var[ 3 ]          = color_var[ 3 ];
		const ImU32 color         = color_var.get_u32( );
		const ImU32 outline_color = outline_var.get_u32( );

		const bool outline      = GET_VARIABLE( g_variables.m_sniper_crosshair_outline, bool );
		const float outline_thickness = std::clamp( GET_VARIABLE( g_variables.m_sniper_crosshair_outline_thickness, float ), 0.1f, 3.f );

		/* style 4 never expands: distance is the fixed 4 unit minimum + the gap, truncated */
		const int distance = static_cast< int >( 4.f + GET_VARIABLE( g_variables.m_sniper_crosshair_gap, float ) );
		const int bar_size = csgo_round( GET_VARIABLE( g_variables.m_sniper_crosshair_size, float ) * yres );
		const int bar_thickness = std::max( 1, csgo_round( GET_VARIABLE( g_variables.m_sniper_crosshair_thickness, float ) * yres ) );

		const int center_x = static_cast< int >( width( ) ) / 2;
		const int center_y = static_cast< int >( height( ) ) / 2;
		const bool t_style = GET_VARIABLE( g_variables.m_sniper_crosshair_t, bool );

		const int inner_left = center_x - distance - bar_thickness / 2, inner_right = inner_left + 2 * distance + bar_thickness;
		int y0 = center_y - bar_thickness / 2, y1 = y0 + bar_thickness;
		csgo_rect( inner_left - bar_size, y0, inner_left, y1, color, outline, outline_thickness, outline_color );
		csgo_rect( inner_right, y0, inner_right + bar_size, y1, color, outline, outline_thickness, outline_color );

		const int inner_top = center_y - distance - bar_thickness / 2, inner_bottom = inner_top + 2 * distance + bar_thickness;
		int x0 = center_x - bar_thickness / 2, x1 = x0 + bar_thickness;
		if ( !t_style )
			csgo_rect( x0, inner_top - bar_size, x1, inner_top, color, outline, outline_thickness, outline_color );
		csgo_rect( x0, inner_bottom, x1, inner_bottom + bar_size, color, outline, outline_thickness, outline_color );

		if ( GET_VARIABLE( g_variables.m_sniper_crosshair_dot, bool ) ) {
			x0 = center_x - bar_thickness / 2;
			x1 = x0 + bar_thickness;
			y0 = center_y - bar_thickness / 2;
			y1 = y0 + bar_thickness;
			csgo_rect( x0, y0, x1, y1, color, outline, outline_thickness, outline_color );
		}
	}

	void sniper_crosshair( const snapshot_t& s )
	{
		if ( !GET_VARIABLE( g_variables.m_sniper_crosshair, bool ) || !s.m_alive || !s.m_sniper || s.m_scoped )
			return;
		const float cx = width( ) * 0.5f, cy = height( ) * 0.5f;
		switch ( GET_VARIABLE( g_variables.m_sniper_crosshair_style, int ) ) {
		case 1: sniper_clarity( cx, cy, true ); break;
		case 2: sniper_interwebz( cx, cy ); break;
		case 3: sniper_custom( ); break;
		default: sniper_clarity( cx, cy, false ); break;
		}
	}

	/* ---- low fps warning ( fps under the tick rate ) ---- */
	void fps_warning( const snapshot_t& s )
	{
		ImFont* const bold    = g_render.m_fonts[ e_font_names::font_name_tahoma_bd_12 ];
		ImFont* const regular = g_render.m_fonts[ e_font_names::font_name_tahoma_12 ];
		if ( !bold || !regular )
			return;

		const float framerate = ImGui::GetIO( ).Framerate;
		const int needed      = static_cast< int >( s.m_tick_rate + 0.5f );
		const bool low = GET_VARIABLE( g_variables.m_fps_warning, bool ) && s.m_in_game && needed > 0 && static_cast< int >( framerate + 0.5f ) < needed;

		ImAnimationHelper animation( 0x46505357u /* "FPSW" */, ImGui::GetIO( ).DeltaTime );
		animation.Update( 2.f, low ? 2.f : -2.f );
		const float alpha = animation.AnimationData->second;
		if ( alpha <= 0.f || !s.m_in_game )
			return;

		const char* const label = "LOW FPS";
		const ImVec2 size       = bold->CalcTextSizeA( bold->FontSize, FLT_MAX, 0.f, label );
		const ImU32 shadow      = IM_COL32( 0, 0, 0, static_cast< int >( 255.f * alpha ) );
		const float cx          = width( ) * 0.5f;
		text( bold, ImVec2( cx - size.x * 0.5f, 200.f ), label, IM_COL32( 255, 255, 255, static_cast< int >( 255.f * alpha ) ), shadow, 1 );
		text( bold, ImVec2( cx - size.x, 200.f ), "!", IM_COL32( 255, 0, 0, 255 ), shadow, 1 );
		text( bold, ImVec2( cx + size.x, 200.f ), "!", IM_COL32( 255, 0, 0, 255 ), shadow, 1 );

		char line[ 96 ]{ };
		std::snprintf( line, sizeof( line ), "current fps: %d needed fps: %d+", static_cast< int >( framerate + 0.5f ), needed );
		const ImVec2 line_size = regular->CalcTextSizeA( regular->FontSize, FLT_MAX, 0.f, line );
		text( regular, ImVec2( cx - line_size.x * 0.5f, 215.f ), line, IM_COL32( 178, 178, 178, static_cast< int >( 255.f * alpha ) ), shadow, 1 );
	}

	/* ---- net graph text ( csgo CNetGraphPanel::DrawTextFields replica ). items: fps var ping up loss choke cmd tick sv sv_var server ---- */
	void net_graph( const snapshot_t& s )
	{
		if ( !GET_VARIABLE( g_variables.m_net_graph, bool ) )
			return;

		ImFont* font = g_render.m_custom_fonts[ e_custom_font_names::custom_font_name_net_graph ];
		if ( !font )
			font = g_render.m_fonts[ e_font_names::font_name_verdana_11 ];
		if ( !font )
			return;
		const float fs = font->FontSize;

		static float frame_time = 0.f, frame_var = 0.f;
		const float delta = ImGui::GetIO( ).DeltaTime;
		frame_time        = frame_time <= 0.f ? delta : 0.9f * frame_time + 0.1f * delta;
		frame_var         = 0.9f * frame_var + 0.1f * std::fabs( delta - frame_time );
		const float framerate = frame_time > 0.f ? 1.f / frame_time : 0.f;

		const bool warn      = GET_VARIABLE( g_variables.m_net_graph_warn_colors, bool );
		const c_color normal = GET_VARIABLE( g_variables.m_net_graph_color, c_color );
		const c_color warn3  = GET_VARIABLE( g_variables.m_net_graph_warn3, c_color );
		const c_color warn1  = GET_VARIABLE( g_variables.m_net_graph_warn1, c_color );
		const c_color warn2  = GET_VARIABLE( g_variables.m_net_graph_warn2, c_color );
		const auto variance  = [ & ]( const float value, const float base, const float v1, const float v2, const float v3 ) -> c_color {
            if ( !warn || base == 0.f )
                return normal;
            const float d = std::fabs( base - value ) / base;
            return d > v3 ? warn3 : d > v2 ? warn2 : d > v1 ? warn1 : normal;
		};

		const auto& items = GET_VARIABLE( g_variables.m_net_graph_items, std::vector< bool > );
		const auto shown  = [ & ]( const int item ) { return item < static_cast< int >( items.size( ) ) && items[ item ]; };

		struct piece_t {
			const char* m_gap;
			std::string m_text;
			c_color m_color;
		};
		struct row_t {
			std::vector< piece_t > m_left{ };
			piece_t m_right{ "", "", { } };
		};
		std::vector< row_t > rows;

		char sz[ 128 ]{ };
		const auto fmt = [ & ]( const char* format, auto... args ) {
			std::snprintf( sz, sizeof( sz ), format, args... );
			return std::string( sz );
		};

		{
			row_t& r = rows.emplace_back( );
			if ( shown( 0 ) )
				r.m_left.push_back( { "", fmt( "fps: %5i", static_cast< int >( framerate ) ), normal } );
			if ( shown( 1 ) )
				r.m_left.push_back( { "  ", fmt( "var: %4.1f ms", frame_var * 1000.f ), normal } );
			if ( shown( 2 ) )
				r.m_left.push_back( { "  ", fmt( "ping: %i ms", s.m_ping ), normal } );
		}
		{
			row_t& r = rows.emplace_back( );
			if ( shown( 7 ) )
				r.m_left.push_back( { "", fmt( "tick:%5.1f", s.m_tick_rate ), variance( s.m_tick_rate, 64.f, 0.02f, 0.1f, 0.25f ) } );
			if ( shown( 10 ) )
				r.m_right = { "", s.m_in_game ? "online" : s.m_connected ? "loading" : "offline", normal };
		}

		std::erase_if( rows, []( const row_t& r ) { return r.m_left.empty( ) && r.m_right.m_text.empty( ); } );
		if ( rows.empty( ) )
			return;

		const auto text_w = [ & ]( const std::string& value ) { return font->CalcTextSizeA( fs, FLT_MAX, 0.f, value.c_str( ) ).x; };
		float w = text_w( "fps:  435  var: 4.091 ms  ping: 533 ms lerp 112.3 ms   0/0 offline" );
		for ( const row_t& r : rows ) {
			std::string line;
			for ( const piece_t& p : r.m_left )
				line += ( line.empty( ) ? "" : p.m_gap ) + p.m_text;
			w = std::max( w, text_w( line ) + ( r.m_right.m_text.empty( ) ? 0.f : text_w( "  " + r.m_right.m_text ) ) );
		}
		const int sw = static_cast< int >( width( ) ), sh = static_cast< int >( height( ) );
		w            = std::min( w, static_cast< float >( sw - 10 ) );

		/* net_graphpos 1 ( right ) + 64 px graph height, the engine defaults */
		int x = GET_VARIABLE( g_variables.m_net_graph_x, int );
		int y = GET_VARIABLE( g_variables.m_net_graph_y, int );
		if ( x < 0 )
			x = sw - 5 - static_cast< int >( w );
		if ( y < 0 )
			y = sh - 24 - 5 - std::max( 4 * static_cast< int >( fs ), 64 );

		if ( GET_VARIABLE( g_variables.m_net_graph_background, bool ) )
			list( )->AddRectFilled( ImVec2( x - 4.f, y - 2.f ), ImVec2( x + w + 4.f, y + fs * rows.size( ) + 2.f ),
			                        GET_VARIABLE( g_variables.m_net_graph_background_color, c_color ).get_u32( ) );

		const int style     = GET_VARIABLE( g_variables.m_net_graph_text_style, int );
		const ImU32 outline = GET_VARIABLE( g_variables.m_net_graph_outline_color, c_color ).get_u32( );
		float row_y         = static_cast< float >( y );
		for ( const row_t& r : rows ) {
			float px = static_cast< float >( x );
			for ( std::size_t i = 0; i < r.m_left.size( ); ++i ) {
				if ( i )
					px += text_w( r.m_left[ i ].m_gap );
				text( font, ImVec2( std::round( px ), std::round( row_y ) ), r.m_left[ i ].m_text.c_str( ), r.m_left[ i ].m_color.get_u32( ), outline, style );
				px += text_w( r.m_left[ i ].m_text );
			}
			if ( !r.m_right.m_text.empty( ) )
				text( font, ImVec2( std::round( x + w - text_w( r.m_right.m_text ) - 1.f ), std::round( row_y ) ), r.m_right.m_text.c_str( ),
				      r.m_right.m_color.get_u32( ), outline, style );
			row_y += fs;
		}
	}
}

void n_view::overlays_paint( )
{
	snapshot_t s{ };
	s.m_connected = Interfaces::pEngineClient && Interfaces::pEngineClient->IsConnected( );
	s.m_in_game   = Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( ) && EntitySystem::pEntitySystem;
	s.m_tick_rate = s.m_in_game ? tick_rate( ) : 0.f;

	if ( s.m_in_game ) {
		CCSPlayerController* const controller = CCSPlayerController::GetLocalPlayer( );
		C_CSPlayerPawn* const pawn            = C_CSPlayerPawn::GetLocalPlayer( );
		if ( const int* ping = field< int >( controller, "CCSPlayerController", "m_iPing" ) )
			s.m_ping = *ping;

		if ( pawn && pawn->GetHealth( ) > 0 ) {
			s.m_alive = true;
			if ( const bool* scoped = field< bool >( pawn, "C_CSPlayerPawn", "m_bIsScoped" ) )
				s.m_scoped = *scoped;
			s.m_third_person = Interfaces::pCSGOInput && Interfaces::pCSGOInput->IsInThirdPerson( );

			CPlayer_WeaponServices* const services = pawn->GetWeaponServices( );
			C_BaseEntity* const weapon             = services ? EntitySystem::GetEntityByHandle( services->GetWeaponHandle( ) ) : nullptr;
			if ( weapon ) {
				const int id = weapon->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( );
				s.m_sniper   = is_sniper( id );
				s.m_gun      = is_gun( id );

				float spread = 0.f;
				const bool nospread = convar_string( "weapon_accuracy_nospread" ) == "1" || convar_string( "weapon_accuracy_nospread" ) == "true";
				if ( GET_VARIABLE( g_variables.m_inaccuracy_overlay, bool ) && s.m_gun && !nospread && weapon_spread( weapon, spread ) ) {
					/* CWeaponCSBase::GetReticleWeaponSpread: YRES( spread * 320 / tan( fov / 2 ) ), fov = m_iFOV or 90 */
					void** const camera     = field< void* >( pawn, "C_BasePlayerPawn", "m_pCameraServices" );
					const std::uint32_t* fov_value = camera ? field< std::uint32_t >( *camera, "CCSPlayerBase_CameraServices", "m_iFOV" ) : nullptr;
					const float fov = fov_value && *fov_value > 0 && *fov_value < 180 ? static_cast< float >( *fov_value ) : 90.f;
					float radius    = ( g_ctx.m_height / 480.f ) * ( spread * 320.f ) / std::tan( fov * std::numbers::pi_v< float > / 180.f * 0.5f );
					if ( s.m_third_person )
						radius *= 0.9f;
					s.m_spread_radius = radius;
				}
			}
		}
	}

	std::lock_guard lock( g_lock );
	g_snapshot = s;
}

void n_view::overlays_render( )
{
	snapshot_t s{ };
	{
		std::lock_guard lock( g_lock );
		s = g_snapshot;
	}

	if ( s.m_in_game && !s.m_third_person ) {
		scope_lines( s );
		spread_circle( s );
		sniper_crosshair( s );
	}
	net_graph( s );
	fps_warning( s );
}

bool n_view::weapon_cone( void* weapon, float& total ) { return weapon && weapon_spread( static_cast< C_BaseEntity* >( weapon ), total ); }
