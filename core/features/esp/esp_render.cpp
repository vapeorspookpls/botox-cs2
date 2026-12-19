#define NOMINMAX
#include "esp.h"
#include "corner_bar.h"
#include "esp_weapons.h"
#include "../../config/variables.h"
#include "../../renderer/render.h"
#include "../../../valve/math/math.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace
{
	std::string truncate_utf8_len( const std::string& s, const std::size_t max_chars )
	{
		std::string out;
		std::size_t count = 0;
		for ( std::size_t i = 0; i < s.size( ) && count < max_chars; ) {
			const unsigned char c = static_cast< unsigned char >( s[ i ] );
			std::size_t len       = 1;
			if ( ( c & 0xE0 ) == 0xC0 )
				len = 2;
			else if ( ( c & 0xF0 ) == 0xE0 )
				len = 3;
			else if ( ( c & 0xF8 ) == 0xF0 )
				len = 4;
			if ( i + len > s.size( ) )
				break;
			out.append( s, i, len );
			i += len;
			++count;
		}
		return out;
	}

	Vector3D skeleton_spline( const Vector3D& p0, const Vector3D& p1, const Vector3D& p2, const Vector3D& p3, const float u )
	{
		const auto knot = []( const Vector3D& a, const Vector3D& b ) {
			const Vector3D d = b - a;
			return ( std::max )( std::sqrt( d.x * d.x + d.y * d.y + d.z * d.z ), 1e-3f );
		};
		const auto mix = []( const Vector3D& a, const Vector3D& b, const float ta, const float tb, const float t ) {
			return a * ( ( tb - t ) / ( tb - ta ) ) + b * ( ( t - ta ) / ( tb - ta ) );
		};
		const float t1   = knot( p0, p1 );
		const float t2   = t1 + knot( p1, p2 );
		const float t3   = t2 + knot( p2, p3 );
		const float t    = t1 + ( t2 - t1 ) * u;
		const Vector3D a1 = mix( p0, p1, 0.f, t1, t );
		const Vector3D a2 = mix( p1, p2, t1, t2, t );
		const Vector3D a3 = mix( p2, p3, t2, t3, t );
		return mix( mix( a1, a2, 0.f, t2, t ), mix( a2, a3, t1, t3, t ), t1, t2, t );
	}

	void push_smooth_skeleton( const std::vector< n_esp::esp_skeleton_edge_t >& edges, const std::uint32_t color, const float thickness,
	                           const std::function< bool( const Vector3D&, Vector2D& ) >& w2s, std::vector< n_esp::esp_draw_cmd_t >& out )
	{
		if ( edges.empty( ) )
			return;
		constexpr int k_nodes   = 129;
		constexpr int k_samples = 8;
		int degree[ k_nodes ]{ };
		for ( const auto& e : edges ) {
			if ( e.child >= 0 && e.child < k_nodes )
				degree[ e.child ]++;
			if ( e.parent >= 0 && e.parent < k_nodes )
				degree[ e.parent ]++;
		}

		std::vector< bool > used( edges.size( ), false );
		std::vector< std::vector< ImVec2 > > lines;

		const auto emit = [ & ]( const std::vector< Vector3D >& p ) {
			const int m = static_cast< int >( p.size( ) );
			if ( m < 2 )
				return;
			std::vector< ImVec2 > line;
			const auto add = [ & ]( const Vector3D& w ) {
				Vector2D s{ };
				if ( w2s( w, s ) )
					line.emplace_back( s.x, s.y );
				else if ( !line.empty( ) )
					lines.push_back( std::exchange( line, { } ) );
			};
			for ( int j = 0; j + 1 < m; j++ ) {
				const Vector3D p0 = j > 0 ? p[ j - 1 ] : p[ 0 ] * 2.f - p[ 1 ];
				const Vector3D p3 = j + 2 < m ? p[ j + 2 ] : p[ m - 1 ] * 2.f - p[ m - 2 ];
				for ( int s = 0; s < k_samples; s++ )
					add( skeleton_spline( p0, p[ j ], p[ j + 1 ], p3, static_cast< float >( s ) / k_samples ) );
			}
			add( p[ m - 1 ] );
			if ( line.size( ) >= 2 )
				lines.push_back( std::move( line ) );
		};

		for ( int pass = 0; pass < 2; pass++ ) {
			for ( std::size_t first = 0; first < edges.size( ); first++ ) {
				if ( used[ first ] )
					continue;
				const auto& e0        = edges[ first ];
				const bool from_child = e0.child >= 0 && e0.child < k_nodes && degree[ e0.child ] != 2;
				const bool parent_deg2 = e0.parent >= 0 && e0.parent < k_nodes && degree[ e0.parent ] == 2;
				if ( pass == 0 && !from_child && parent_deg2 )
					continue;
				int node = ( from_child || pass == 1 ) ? e0.child : e0.parent;
				std::vector< Vector3D > chain{ node == e0.child ? e0.child_pos : e0.parent_pos };
				for ( std::size_t cur = first;; ) {
					used[ cur ]    = true;
					const auto& e  = edges[ cur ];
					const bool fwd = e.child == node;
					node           = fwd ? e.parent : e.child;
					chain.push_back( fwd ? e.parent_pos : e.child_pos );
					if ( node < 0 || node >= k_nodes || degree[ node ] != 2 )
						break;
					std::size_t next = edges.size( );
					for ( std::size_t k = 0; k < edges.size( ); k++ ) {
						if ( !used[ k ] && ( edges[ k ].child == node || edges[ k ].parent == node ) ) {
							next = k;
							break;
						}
					}
					if ( next == edges.size( ) )
						break;
					cur = next;
				}
				emit( chain );
			}
		}

		for ( const auto& line : lines ) {
			for ( std::size_t i = 0; i + 1 < line.size( ); i++ )
				n_esp::push_line( out, line[ i ], line[ i + 1 ], color, thickness );
		}
	}

	std::uint32_t scale_alpha( const std::uint32_t col, const float alpha )
	{
		const std::uint32_t a = static_cast< std::uint32_t >( ( ( col >> 24 ) & 0xFFu ) * std::clamp( alpha, 0.f, 1.f ) );
		return ( col & 0x00FFFFFFu ) | ( a << 24 );
	}
}

ImFont* n_esp::resolve_font( const int font_slot )
{
	switch ( font_slot ) {
	case esp_font_bold:
		return g_render.m_fonts[ e_font_names::font_name_verdana_bd_11 ] ? g_render.m_fonts[ e_font_names::font_name_verdana_bd_11 ] : ImGui::GetFont( );
	case esp_font_small:
		return g_render.m_fonts[ e_font_names::font_name_menu_tahoma_9 ] ? g_render.m_fonts[ e_font_names::font_name_menu_tahoma_9 ] : ImGui::GetFont( );
	case esp_font_icon:
		return g_render.m_fonts[ e_font_names::font_name_icon_12 ] ? g_render.m_fonts[ e_font_names::font_name_icon_12 ] : ImGui::GetFont( );
	default:
		if ( g_render.m_custom_fonts[ e_custom_font_names::custom_font_name_esp ] )
			return g_render.m_custom_fonts[ e_custom_font_names::custom_font_name_esp ];
		return g_render.m_fonts[ e_font_names::font_name_verdana_11 ] ? g_render.m_fonts[ e_font_names::font_name_verdana_11 ] : ImGui::GetFont( );
	}
}

ImVec2 n_esp::measure_text( const int font_slot, const char* text )
{
	if ( !text || !text[ 0 ] )
		return ImVec2( 0.f, 0.f );
	std::shared_lock lock( g_render.m_font_mutex );
	ImFont* const font = resolve_font( font_slot );
	if ( !font )
		return ImVec2( 0.f, 11.f );
	return font->CalcTextSizeA( font->FontSize, FLT_MAX, 0.f, text );
}

void n_esp::push_line( std::vector< esp_draw_cmd_t >& out, const ImVec2 a, const ImVec2 b, const std::uint32_t col, const float thickness )
{
	esp_draw_cmd_t cmd;
	cmd.type      = e_cmd_type::line;
	cmd.p1        = a;
	cmd.p2        = b;
	cmd.col1      = col;
	cmd.thickness = thickness;
	out.push_back( std::move( cmd ) );
}

void n_esp::push_rect( std::vector< esp_draw_cmd_t >& out, const ImVec2 min, const ImVec2 max, const std::uint32_t col, const float thickness,
                       const float rounding )
{
	esp_draw_cmd_t cmd;
	cmd.type      = e_cmd_type::rect;
	cmd.p1        = min;
	cmd.p2        = max;
	cmd.col1      = col;
	cmd.thickness = thickness;
	cmd.rounding  = rounding;
	out.push_back( std::move( cmd ) );
}

void n_esp::push_rect_filled( std::vector< esp_draw_cmd_t >& out, const ImVec2 min, const ImVec2 max, const std::uint32_t col, const float rounding )
{
	esp_draw_cmd_t cmd;
	cmd.type     = e_cmd_type::rect_filled;
	cmd.p1       = min;
	cmd.p2       = max;
	cmd.col1     = col;
	cmd.rounding = rounding;
	out.push_back( std::move( cmd ) );
}

void n_esp::push_gradient_rect( std::vector< esp_draw_cmd_t >& out, const ImVec2 min, const ImVec2 max, const std::uint32_t top,
                                const std::uint32_t bottom, const float rounding )
{
	esp_draw_cmd_t cmd;
	cmd.type     = e_cmd_type::gradient_rect;
	cmd.p1       = min;
	cmd.p2       = max;
	cmd.col1     = top;
	cmd.col2     = bottom;
	cmd.rounding = rounding;
	out.push_back( std::move( cmd ) );
}

void n_esp::push_corner_rect( std::vector< esp_draw_cmd_t >& out, const float left, const float top, const float right, const float bottom,
                              const std::uint32_t col, const float thickness, const float rounding )
{
	const float w = right - left;
	const float h = bottom - top;
	const float cw = ( std::max )( w * 0.25f, 3.f );
	const float ch = ( std::max )( h * 0.25f, 3.f );
	const float r  = std::clamp( rounding, 0.f, ( std::min )( cw, ch ) * 0.5f );

	// top-left
	push_line( out, ImVec2( left + r, top ), ImVec2( left + cw, top ), col, thickness );
	push_line( out, ImVec2( left, top + r ), ImVec2( left, top + ch ), col, thickness );
	if ( r > 0.5f )
		push_line( out, ImVec2( left, top + r ), ImVec2( left + r, top ), col, thickness );

	// top-right
	push_line( out, ImVec2( right - cw, top ), ImVec2( right - r, top ), col, thickness );
	push_line( out, ImVec2( right, top + r ), ImVec2( right, top + ch ), col, thickness );
	if ( r > 0.5f )
		push_line( out, ImVec2( right - r, top ), ImVec2( right, top + r ), col, thickness );

	// bottom-left
	push_line( out, ImVec2( left, bottom - ch ), ImVec2( left, bottom - r ), col, thickness );
	push_line( out, ImVec2( left + r, bottom ), ImVec2( left + cw, bottom ), col, thickness );
	if ( r > 0.5f )
		push_line( out, ImVec2( left, bottom - r ), ImVec2( left + r, bottom ), col, thickness );

	// bottom-right
	push_line( out, ImVec2( right, bottom - ch ), ImVec2( right, bottom - r ), col, thickness );
	push_line( out, ImVec2( right - cw, bottom ), ImVec2( right - r, bottom ), col, thickness );
	if ( r > 0.5f )
		push_line( out, ImVec2( right - r, bottom ), ImVec2( right, bottom - r ), col, thickness );
}

void n_esp::push_text( std::vector< esp_draw_cmd_t >& out, const int font_slot, const ImVec2 pos, const std::string& text,
                       const std::uint32_t col, const std::uint32_t shadow_col, const int text_flags )
{
	if ( text.empty( ) )
		return;
	esp_draw_cmd_t cmd;
	cmd.type       = e_cmd_type::text;
	cmd.font_slot  = font_slot;
	cmd.p1         = pos;
	cmd.str        = text;
	cmd.col1       = col;
	cmd.col2       = shadow_col;
	cmd.text_flags = text_flags;
	out.push_back( std::move( cmd ) );
}

void n_esp::push_ring_arrow( std::vector< esp_draw_cmd_t >& out, const ImVec2 pos, const float x, const float y, const float width,
                             const float height, const std::uint32_t color )
{
	const bool interium   = GET_VARIABLE( g_variables.m_out_of_fov_arrows_style, int ) == 1;
	const float gap       = interium ? 0.f : 3.f;
	const ImVec2 base     = ImVec2( pos.x + x * gap, pos.y + y * gap );
	const float half_w    = width * 0.5f;
	const float notch     = height * ( interium ? 0.2f : 0.15f );
	const ImVec2 tip      = ImVec2( base.x + x * height, base.y + y * height );
	const ImVec2 left     = ImVec2( base.x - y * half_w, base.y + x * half_w );
	const ImVec2 mid      = ImVec2( base.x + x * notch, base.y + y * notch );
	const ImVec2 right    = ImVec2( base.x + y * half_w, base.y - x * half_w );

	if ( !interium ) {
		esp_draw_cmd_t cmd;
		cmd.type = e_cmd_type::poly_filled;
		cmd.p1   = tip;
		cmd.p2   = left;
		cmd.p3   = mid;
		cmd.p4   = right;
		cmd.col1 = color;
		out.push_back( std::move( cmd ) );
		return;
	}

	esp_draw_cmd_t fill_cmd;
	fill_cmd.type      = e_cmd_type::poly_filled;
	fill_cmd.p1        = tip;
	fill_cmd.p2        = left;
	fill_cmd.p3        = mid;
	fill_cmd.p4        = right;
	fill_cmd.col1      = scale_alpha( color, 0.45f );
	out.push_back( std::move( fill_cmd ) );

	esp_draw_cmd_t outline_cmd;
	outline_cmd.type      = e_cmd_type::poly_outline;
	outline_cmd.p1        = tip;
	outline_cmd.p2        = left;
	outline_cmd.p3        = mid;
	outline_cmd.p4        = right;
	outline_cmd.col1      = color;
	outline_cmd.thickness = 1.5f;
	out.push_back( std::move( outline_cmd ) );

	push_line( out, mid, tip, color, 1.5f );
}

void n_esp::draw_player( const esp_player_t& player, const std::function< bool( const Vector3D&, Vector2D& ) >& w2s,
                         std::vector< esp_draw_cmd_t >& out )
{
	const esp_box_t& box = player.box;
	const float alpha    = player.alpha;

	std::string hp_text = std::to_string( player.health );
	if ( GET_VARIABLE( g_variables.m_players_health_suffix, bool ) )
		hp_text.append( "hp" );

	const float factor = std::clamp( player.health_factor, 0.f, 1.f );
	const float hue    = ( factor * 120.f ) / 360.f;

	float padding[ 4 ] = { 0.f, 0.f, 0.f, 0.f }; // left, top, right, bottom

	float box_rounding = GET_VARIABLE( g_variables.m_players_box, bool )
	                         ? ( std::max )( GET_VARIABLE( g_variables.m_players_box_rounding, float ), 0.f ) *
	                               ( std::min )( ( box.bottom - box.top ) / 200.f, 1.f )
	                         : 0.f;

	if ( GET_VARIABLE( g_variables.m_players_box_corner, bool ) )
		box_rounding = ( std::min )( box_rounding, ( std::min )( ( box.right - box.left ) / 3.f, ( box.bottom - box.top ) / 5.f ) );

	// 1. Box fill
	if ( GET_VARIABLE( g_variables.m_players_box_fill, bool ) ) {
		const auto top = GET_VARIABLE( g_variables.m_players_box_fill_color, c_color );
		if ( GET_VARIABLE( g_variables.m_players_box_fill_gradient, bool ) ) {
			push_gradient_rect( out, ImVec2( box.left, box.top ), ImVec2( box.right, box.bottom ), top.get_u32( alpha ),
			                    GET_VARIABLE( g_variables.m_players_box_fill_bottom_color, c_color ).get_u32( alpha ), box_rounding );
		} else {
			push_rect_filled( out, ImVec2( box.left, box.top ), ImVec2( box.right, box.bottom ), top.get_u32( alpha ), box_rounding );
		}
	}

	// 2. Bounding box (2D / Corner / 3D)
	if ( GET_VARIABLE( g_variables.m_players_box, bool ) ) {
		const c_color box_color = GET_VARIABLE( g_variables.m_players_box_visibility_colors, bool )
		                              ? ( player.visible ? GET_VARIABLE( g_variables.m_players_box_visible_color, c_color )
		                                                 : GET_VARIABLE( g_variables.m_players_box_invisible_color, c_color ) )
		                              : GET_VARIABLE( g_variables.m_players_box_color, c_color );

		const bool has_outline     = GET_VARIABLE( g_variables.m_players_box_outline, bool );
		const int outline_side     = GET_VARIABLE( g_variables.m_players_box_outline_side, int );
		const float outline_thick  = ( std::max )( GET_VARIABLE( g_variables.m_players_box_outline_thickness, float ), 1.f );
		const std::uint32_t out_c  = GET_VARIABLE( g_variables.m_players_box_outline_color, c_color ).get_u32( alpha );
		const float box_thickness  = std::clamp(
			GET_VARIABLE( g_variables.m_players_box_thickness, float ), 1.f,
			( std::max )( std::floor( ( std::min )( box.right - box.left, box.bottom - box.top ) / 4.f ), 1.f ) );

		if ( GET_VARIABLE( g_variables.m_players_box_3d, bool ) ) {
			if ( player.has_obb && w2s ) {
				const Vector3D mins = player.obb_mins, maxs = player.obb_maxs;
				std::array< Vector2D, 8 > corners{ };
				bool on_screen = true;
				for ( std::size_t i = 0; i < 8 && on_screen; i++ ) {
					const Vector3D pt( ( i & 1U ) ? maxs.x : mins.x, ( i & 2U ) ? maxs.y : mins.y, ( i & 4U ) ? maxs.z : mins.z );
					Vector3D world{ };
					Math::VectorTransform( pt, player.frame, world );
					on_screen = w2s( world, corners[ i ] );
				}
				if ( on_screen ) {
					constexpr std::size_t edges[ 12 ][ 2 ] = { { 0, 1 }, { 1, 3 }, { 3, 2 }, { 2, 0 }, { 4, 5 }, { 5, 7 },
						                                       { 7, 6 }, { 6, 4 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
					if ( has_outline ) {
						for ( const auto& e : edges )
							push_line( out, ImVec2( corners[ e[ 0 ] ].x, corners[ e[ 0 ] ].y ), ImVec2( corners[ e[ 1 ] ].x, corners[ e[ 1 ] ].y ),
							           out_c, box_thickness + outline_thick * 2.f );
					}
					const std::uint32_t line_col = box_color.get_u32( alpha );
					for ( const auto& e : edges )
						push_line( out, ImVec2( corners[ e[ 0 ] ].x, corners[ e[ 0 ] ].y ), ImVec2( corners[ e[ 1 ] ].x, corners[ e[ 1 ] ].y ),
						           line_col, box_thickness );
				}
			}
		} else if ( !GET_VARIABLE( g_variables.m_players_box_corner, bool ) ) {
			if ( has_outline ) {
				if ( outline_side == box_outline_side_outside || outline_side == box_outline_side_both )
					push_rect( out, ImVec2( box.left - outline_thick, box.top - outline_thick ),
					           ImVec2( box.right + outline_thick, box.bottom + outline_thick ), out_c, outline_thick, box_rounding );
				if ( outline_side == box_outline_side_inside || outline_side == box_outline_side_both )
					push_rect( out, ImVec2( box.left + box_thickness, box.top + box_thickness ),
					           ImVec2( box.right - box_thickness, box.bottom - box_thickness ), out_c, outline_thick,
					           ( std::max )( box_rounding - box_thickness, 0.f ) );
			}
			push_rect( out, ImVec2( box.left, box.top ), ImVec2( box.right, box.bottom ), box_color.get_u32( alpha ), box_thickness, box_rounding );
		} else {
			const float inset           = ( box_thickness - 1.f ) * 0.5f;
			const float corner_rounding = ( std::max )( box_rounding - inset, 0.f );
			if ( has_outline )
				push_corner_rect( out, box.left + inset, box.top + inset, box.right - inset, box.bottom - inset, out_c,
				                  box_thickness + outline_thick, corner_rounding );
			push_corner_rect( out, box.left + inset, box.top + inset, box.right - inset, box.bottom - inset, box_color.get_u32( alpha ),
			                  box_thickness, corner_rounding );
		}
	}

	// 3. Name
	if ( GET_VARIABLE( g_variables.m_players_name, bool ) ) {
		std::string converted_name = truncate_utf8_len( player.name, 24U );
		if ( converted_name.length( ) < player.name.length( ) )
			converted_name.append( "..." );
		if ( player.bot )
			converted_name.insert( 0, "[bot] " );

		const ImVec2 text_size  = measure_text( esp_font_text, converted_name.c_str( ) );
		const int name_position = GET_VARIABLE( g_variables.m_players_name_position, int );
		const float name_x      = box.left + box.width * 0.5f - text_size.x * 0.5f;
		const float name_y      = [ & ]( ) -> float {
			switch ( name_position ) {
			case name_position_below: return box.bottom + 2.f + padding[ 3 ];
			case name_position_inside_top: return box.top + 2.f;
			case name_position_inside_bottom: return box.bottom - 2.f - text_size.y;
			default: return box.top - 3.f - text_size.y;
			}
		}( );

		const c_color name_color = GET_VARIABLE( g_variables.m_players_name_visibility_colors, bool )
		                               ? ( player.visible ? GET_VARIABLE( g_variables.m_players_name_visible_color, c_color )
		                                                  : GET_VARIABLE( g_variables.m_players_name_invisible_color, c_color ) )
		                               : GET_VARIABLE( g_variables.m_players_name_color, c_color );

		push_text( out, esp_font_text, ImVec2( name_x, name_y ), converted_name, name_color.get_u32( alpha ),
		           c_color( 0.f, 0.f, 0.f, 1.f ).get_u32( alpha ), 1 );

		if ( name_position == name_position_above )
			padding[ 1 ] += text_size.y + 1.f;
		else if ( name_position == name_position_below )
			padding[ 3 ] += text_size.y + 1.f;
	}

	const bool health_text_custom = GET_VARIABLE( g_variables.m_players_health_text_custom_color, bool );
	const auto health_text_color  = [ & ]( const c_color& fallback ) -> c_color {
		return health_text_custom ? GET_VARIABLE( g_variables.m_players_health_text_color, c_color ) : fallback;
	};

	// 4. Health text (default bottom style)
	if ( GET_VARIABLE( g_variables.m_players_health_text, bool ) && GET_VARIABLE( g_variables.m_players_health_text_style, int ) == 0 ) {
		const ImVec2 text_size = measure_text( esp_font_text, hp_text.c_str( ) );
		push_text( out, esp_font_text, ImVec2( box.left + ( box.width - text_size.x ) * 0.5f, box.bottom + 2.f + padding[ 3 ] ), hp_text,
		           health_text_color( c_color::from_hsb( hue, 1.f, 1.f, 1.f ) ).get_u32( alpha ), c_color( 0.f, 0.f, 0.f, 1.f ).get_u32( alpha ),
		           1 );
		padding[ 3 ] += text_size.y + 1.f;
	}

	// 5. Ammo bar, weapon name, weapon icon
	if ( player.weapon_def_idx != 0 ) {
		const weapon_info_t winfo = get_weapon_info( player.weapon_def_idx );
		if ( GET_VARIABLE( g_variables.m_player_ammo_bar, bool ) && winfo.m_is_gun ) {
			const float af = std::clamp( player.ammo_factor, 0.f, 1.f );
			const float y1 = box.bottom + 3.f + padding[ 3 ];
			const float y2 = y1 + 2.f;
			push_rect_filled( out, ImVec2( box.left - 1.f, y1 - 1.f ), ImVec2( box.right + 1.f, y2 + 1.f ), c_color( 0, 0, 0, 255 ).get_u32( alpha ) );
			push_rect_filled( out, ImVec2( box.left, y1 ), ImVec2( box.left + box.width * af, y2 ),
			                  GET_VARIABLE( g_variables.m_player_ammo_bar_color, c_color ).get_u32( alpha ) );
			padding[ 3 ] += 6.f;
		}

		if ( GET_VARIABLE( g_variables.m_weapon_name, bool ) ) {
			const ImVec2 text_size = measure_text( esp_font_text, winfo.m_name );
			push_text( out, esp_font_text, ImVec2( box.left + ( box.width - text_size.x ) * 0.5f, box.bottom + 2.f + padding[ 3 ] ), winfo.m_name,
			           GET_VARIABLE( g_variables.m_weapon_name_color, c_color ).get_u32( alpha ), c_color( 0, 0, 0, 255 ).get_u32( alpha ), 1 );
			padding[ 3 ] += text_size.y + 1.f;
		}

		if ( GET_VARIABLE( g_variables.m_weapon_icon, bool ) && winfo.m_icon[ 0 ] ) {
			const ImVec2 text_size = measure_text( esp_font_icon, winfo.m_icon );
			push_text( out, esp_font_icon, ImVec2( box.left + ( box.width - text_size.x ) * 0.5f, box.bottom + 2.f + padding[ 3 ] ), winfo.m_icon,
			           GET_VARIABLE( g_variables.m_weapon_icon_color, c_color ).get_u32( alpha ), c_color( 0, 0, 0, 255 ).get_u32( alpha ), 1 );
			padding[ 3 ] += text_size.y + 1.f;
		}
	}

	// 6. Distance
	if ( GET_VARIABLE( g_variables.m_players_distance, bool ) ) {
		char buf[ 32 ]{ };
		const int unit = GET_VARIABLE( g_variables.m_players_distance_unit, int );
		if ( unit == distance_unit_units )
			std::snprintf( buf, sizeof( buf ), "%.0fu", player.distance );
		else if ( unit == distance_unit_feet )
			std::snprintf( buf, sizeof( buf ), "%.0fft", player.distance * 0.0625f );
		else
			std::snprintf( buf, sizeof( buf ), "%.0fm", player.distance * 0.01905f );

		const ImVec2 text_size = measure_text( esp_font_text, buf );
		push_text( out, esp_font_text, ImVec2( box.left + ( box.width - text_size.x ) * 0.5f, box.bottom + 2.f + padding[ 3 ] ), buf,
		           GET_VARIABLE( g_variables.m_players_distance_color, c_color ).get_u32( alpha ), c_color( 0, 0, 0, 255 ).get_u32( alpha ), 1 );
		padding[ 3 ] += text_size.y + 1.f;
	}

	// 7. Health bar
	const bool interwebz_bar = GET_VARIABLE( g_variables.m_players_health_bar, bool ) && GET_VARIABLE( g_variables.m_players_health_bar_style, int ) == 1;
	const bool side_text     = GET_VARIABLE( g_variables.m_players_health_text, bool ) && GET_VARIABLE( g_variables.m_players_health_text_style, int ) == 1;

	if ( interwebz_bar ) {
		// interwebz CESP.cpp DrawHealthBox + DrawHeader, same calls same order
		const int x = static_cast< int >( box.left ), y = static_cast< int >( box.bottom ) + 5;
		const double w   = static_cast< double >( static_cast< int >( box.right ) - x );
		const int hp     = static_cast< int >( std::lround( factor * 100.f ) );
		const int bar_w  = static_cast< int >( 100 * ( w * 0.5 * 0.1 ) * 0.2 ) + 2;
		const int fill_w = static_cast< int >( hp * ( w * 0.5 * 0.1 ) * 0.2 ) + 2;

		const c_color esp = GET_VARIABLE( g_variables.m_players_health_bar_custom_color, bool )
		                        ? GET_VARIABLE( g_variables.m_players_health_bar_color, c_color )
		                    : GET_VARIABLE( g_variables.m_players_box_visibility_colors, bool )
		                        ? ( player.visible ? GET_VARIABLE( g_variables.m_players_box_visible_color, c_color )
		                                           : GET_VARIABLE( g_variables.m_players_box_invisible_color, c_color ) )
		                        : GET_VARIABLE( g_variables.m_players_box_color, c_color );

		const std::uint32_t fill_color = esp.get_u32( alpha );
		const std::uint32_t dark_color = c_color( static_cast< int >( esp[ 0 ] / 1.5f ), static_cast< int >( esp[ 1 ] / 1.5f ),
		                                          static_cast< int >( esp[ 2 ] / 1.5f ), static_cast< int >( esp[ 3 ] ) )
		                                     .get_u32( alpha );
		const std::uint32_t white = c_color( 255, 255, 255, static_cast< int >( esp[ 3 ] ) ).get_u32( alpha );
		const std::uint32_t black = GET_VARIABLE( g_variables.m_players_health_bar_bg_color, c_color ).get_u32( alpha );

		const auto fill_rgba = [ & ]( const int px, const int py, const int pw, const std::uint32_t color ) {
			push_rect_filled( out, ImVec2( static_cast< float >( px ), static_cast< float >( py ) ),
			                  ImVec2( static_cast< float >( px + pw ), static_cast< float >( py + 1 ) ), color );
		};

		for ( int i = 0; i < 5; i++ ) {
			fill_rgba( x - i, y + i, bar_w, black );
			fill_rgba( x - i, y + i, fill_w, fill_color );
			fill_rgba( x - 3, y + 3, fill_w, dark_color );
			fill_rgba( x - 4, y + 4, fill_w, dark_color );
		}

		fill_rgba( x, y, bar_w, white );
		fill_rgba( x - 4, y + 5, bar_w, white );

		for ( int i = 0; i < 5; i++ )
			fill_rgba( x - i, y + i, 1, white );
		for ( int i = 1; i < 5; i++ )
			fill_rgba( x + bar_w - i, y + i, 1, white );

		if ( side_text ) {
			const ImVec2 text_size = measure_text( esp_font_text, hp_text.c_str( ) );
			push_text( out, esp_font_text, ImVec2( static_cast< float >( x + bar_w + 2 ), y + 3.f - text_size.y * 0.5f ), hp_text,
			           health_text_color( c_color( 255, 255, 255, 255 ) ).get_u32( alpha ), c_color( 0, 0, 0, 255 ).get_u32( alpha ), 1 );
		}
	} else if ( GET_VARIABLE( g_variables.m_players_health_bar, bool ) ) {
		const int bar_side    = GET_VARIABLE( g_variables.m_players_health_bar_side, int );
		const bool horizontal = bar_side == bar_side_top || bar_side == bar_side_bottom;
		const float thick     = GET_VARIABLE( g_variables.m_players_health_bar_thickness, float );
		const bool outline    = GET_VARIABLE( g_variables.m_players_health_bar_outline, bool );
		const float gap       = outline ? 3.f : 2.f;

		const c_color bar_col = GET_VARIABLE( g_variables.m_players_health_bar_custom_color, bool )
		                            ? GET_VARIABLE( g_variables.m_players_health_bar_color, c_color )
		                            : c_color::from_hsb( hue, 1.f, 1.f, 1.f );
		const c_color bg_col  = GET_VARIABLE( g_variables.m_players_health_bar_bg_color, c_color );

		if ( bar_side == bar_side_corner ) {
			const bool box_on = GET_VARIABLE( g_variables.m_players_box, bool );
			const int left = static_cast< int >( box.left ), top = static_cast< int >( box.top );
			const int right = static_cast< int >( box.right ), bottom = static_cast< int >( box.bottom );
			const int box_w = right - left, box_h = bottom - top;

			const float corner_size = std::clamp( GET_VARIABLE( g_variables.m_players_health_bar_corner_size, float ), 0.1f, 1.f );
			const float even_arm    = box_on ? static_cast< float >( ( std::min )( box_w / 3, box_h / 5 ) )
			                                 : static_cast< float >( ( std::min )( box_w, box_h ) ) * corner_size;
			const bool ride_box = box_on && GET_VARIABLE( g_variables.m_players_box_corner, bool ) && !GET_VARIABLE( g_variables.m_players_box_3d, bool );
			const float arm_x   = ride_box ? static_cast< float >( box_w / 3 ) : even_arm;
			const float arm_y   = ride_box ? static_cast< float >( box_h / 5 ) : even_arm;

			const float base_rounding = box_on ? box_rounding
			                                   : ( std::max )( GET_VARIABLE( g_variables.m_players_health_bar_corner_rounding, float ), 0.f ) *
			                                         ( std::min )( static_cast< float >( box_h ) / 200.f, 1.f );

			const corner_bar_t bar = build_corner_bar( left, top, right, bottom, arm_x, arm_y, thick, outline, base_rounding,
			                                           GET_VARIABLE( g_variables.m_players_health_bar_corner_pick, int ), factor );

			const auto push_path = [ & ]( const std::vector< ImVec2 >& path, const std::uint32_t color, const float width ) -> esp_draw_cmd_t& {
				esp_draw_cmd_t cmd;
				cmd.type      = e_cmd_type::polyline;
				cmd.pts       = path;
				cmd.col1      = color;
				cmd.thickness = width;
				return out.emplace_back( std::move( cmd ) );
			};

			if ( outline )
				push_path( bar.outer, c_color( 0, 0, 0, 255 ).get_u32( alpha ), thick + 2.f );
			push_path( bar.track, bg_col.get_u32( alpha ), thick );

			if ( bar.fill.size( ) >= 2 ) {
				esp_draw_cmd_t& fill = push_path( bar.fill, bar_col.get_u32( alpha ), thick );
				if ( GET_VARIABLE( g_variables.m_players_health_bar_custom_color, bool ) && GET_VARIABLE( g_variables.m_players_health_bar_gradient, bool ) ) {
					const float end_a = bar.track.front( ).y, end_b = bar.track.back( ).y;
					fill.type = e_cmd_type::polyline_gradient;
					fill.col2 = GET_VARIABLE( g_variables.m_players_health_bar_bottom_color, c_color ).get_u32( alpha );
					fill.p1.y = ( std::min )( end_a, end_b ) - thick * 0.5f;
					fill.p2.y = ( std::max )( end_a, end_b ) + thick * 0.5f;
				}
			}

			if ( side_text ) {
				const ImVec2 text_size = measure_text( esp_font_text, hp_text.c_str( ) );
				push_text( out, esp_font_text,
				           ImVec2( bar.flip_x ? bar.text_tip.x : bar.text_tip.x - text_size.x, bar.flip_y ? bar.text_tip.y - text_size.y : bar.text_tip.y ),
				           hp_text, health_text_color( c_color( 255, 255, 255, 255 ) ).get_u32( alpha ), c_color( 0, 0, 0, 255 ).get_u32( alpha ), 1 );
			}
		} else {
			float x1 = box.left, y1 = box.top, x2 = box.right, y2 = box.bottom;
			if ( bar_side == bar_side_left ) {
				x2 = box.left - gap;
				x1 = x2 - thick;
			} else if ( bar_side == bar_side_right ) {
				x1 = box.right + gap;
				x2 = x1 + thick;
			} else if ( bar_side == bar_side_top ) {
				y2 = box.top - gap - padding[ 1 ];
				y1 = y2 - thick;
			} else {
				y1 = box.bottom + gap + padding[ 3 ];
				y2 = y1 + thick;
			}

			const float pad = outline ? 1.f : 0.f;
			push_rect_filled( out, ImVec2( x1 - pad, y1 - pad ), ImVec2( x2 + pad, y2 + pad ), bg_col.get_u32( alpha ) );

			const float fx1 = horizontal ? x1 : x1;
			const float fy1 = horizontal ? y1 : y2 - ( y2 - y1 ) * factor;
			const float fx2 = horizontal ? x1 + ( x2 - x1 ) * factor : x2;
			const float fy2 = y2;

			if ( GET_VARIABLE( g_variables.m_players_health_bar_gradient, bool ) ) {
				const c_color bot_col = GET_VARIABLE( g_variables.m_players_health_bar_bottom_color, c_color );
				push_gradient_rect( out, ImVec2( fx1, fy1 ), ImVec2( fx2, fy2 ), bar_col.get_u32( alpha ), bot_col.get_u32( alpha ) );
			} else {
				push_rect_filled( out, ImVec2( fx1, fy1 ), ImVec2( fx2, fy2 ), bar_col.get_u32( alpha ) );
			}

			if ( bar_side == bar_side_left )
				padding[ 0 ] += thick + gap + 1.f;
			else if ( bar_side == bar_side_right )
				padding[ 2 ] += thick + gap + 1.f;
		}
	}

	// 8. Health text (side style), interwebz + corner bar draw their own
	const bool corner_bar = GET_VARIABLE( g_variables.m_players_health_bar, bool ) && GET_VARIABLE( g_variables.m_players_health_bar_side, int ) == bar_side_corner;
	if ( side_text && !interwebz_bar && !corner_bar ) {
		const ImVec2 text_size = measure_text( esp_font_small, hp_text.c_str( ) );
		push_text( out, esp_font_small, ImVec2( box.left - padding[ 0 ] - text_size.x - 2.f, box.top ), hp_text,
		           health_text_color( c_color( 255, 255, 255, 255 ) ).get_u32( alpha ), c_color( 0, 0, 0, 255 ).get_u32( alpha ), 2 );
	}

	// 9. Flags
	if ( GET_VARIABLE( g_variables.m_players_flags, bool ) ) {
		const auto& flag_enabled = GET_VARIABLE( g_variables.m_player_flags, std::vector< bool > );
		const std::uint32_t col_normal = GET_VARIABLE( g_variables.m_players_flags_color, c_color ).get_u32( alpha );
		const std::uint32_t col_alert  = GET_VARIABLE( g_variables.m_players_flags_alert_color, c_color ).get_u32( alpha );

		float flag_y = box.top;
		const float flag_x = box.right + padding[ 2 ] + 3.f;
		const auto add_flag = [ & ]( const std::string& label, const bool alert ) {
			if ( label.empty( ) )
				return;
			const ImVec2 sz = measure_text( esp_font_small, label.c_str( ) );
			push_text( out, esp_font_small, ImVec2( flag_x, flag_y ), label, alert ? col_alert : col_normal, c_color( 0, 0, 0, 255 ).get_u32( alpha ), 2 );
			flag_y += sz.y + 1.f;
		};

		auto enabled = [ & ]( const int idx ) -> bool {
			return idx >= 0 && idx < static_cast< int >( flag_enabled.size( ) ) && flag_enabled[ idx ];
		};

		if ( enabled( player_flag_money ) && player.money > 0 )
			add_flag( "$" + std::to_string( player.money ), false );
		if ( enabled( player_flag_armor ) && ( player.flags[ player_flag_armor ] || player.flags[ player_flag_helmet ] ) ) {
			if ( enabled( player_flag_helmet ) && player.flags[ player_flag_helmet ] )
				add_flag( "hk", false );
			else
				add_flag( "k", false );
		} else if ( enabled( player_flag_helmet ) && player.flags[ player_flag_helmet ] ) {
			add_flag( "h", false );
		}
		if ( enabled( player_flag_kit ) && player.flags[ player_flag_kit ] )
			add_flag( "kit", false );
		if ( enabled( player_flag_defusing ) && player.flags[ player_flag_defusing ] )
			add_flag( "defusing", true );
		if ( enabled( player_flag_walking ) && player.flags[ player_flag_walking ] )
			add_flag( "shift", false );
		if ( enabled( player_flag_scoped ) && player.flags[ player_flag_scoped ] )
			add_flag( "scoped", true );
		if ( enabled( player_flag_flashed ) && player.flags[ player_flag_flashed ] )
			add_flag( "flashed", true );
		if ( enabled( player_flag_bomb ) && player.flags[ player_flag_bomb ] )
			add_flag( "c4", true );
		if ( enabled( player_flag_hostage ) && player.flags[ player_flag_hostage ] )
			add_flag( "hostage", true );
		if ( enabled( player_flag_immunity ) && player.flags[ player_flag_immunity ] )
			add_flag( "immune", true );
		if ( enabled( player_flag_wallbangable ) && player.flags[ player_flag_wallbangable ] )
			add_flag( "wallbang", true );
		if ( enabled( player_flag_flashkill ) && player.flags[ player_flag_flashkill ] )
			add_flag( "flashkill", true );
	}

	// 10. Skeleton
	if ( GET_VARIABLE( g_variables.m_players_skeleton, bool ) ) {
		const c_color skel_col = GET_VARIABLE( g_variables.m_players_skeleton_visibility_colors, bool )
		                             ? ( player.visible ? GET_VARIABLE( g_variables.m_players_skeleton_visible_color, c_color )
		                                                : GET_VARIABLE( g_variables.m_players_skeleton_invisible_color, c_color ) )
		                             : GET_VARIABLE( g_variables.m_players_skeleton_color, c_color );
		const std::uint32_t col = skel_col.get_u32( alpha );
		const float thick       = GET_VARIABLE( g_variables.m_players_skeleton_thickness, float );
		const int skel_type     = GET_VARIABLE( g_variables.m_players_skeleton_type, int );
		const bool joints       = GET_VARIABLE( g_variables.m_players_skeleton_circle_joints, bool );

		if ( !player.skeleton_2d_points.empty( ) ) {
			for ( std::size_t i = 0; i + 1 < player.skeleton_2d_points.size( ); i += 2 ) {
				const ImVec2 a( player.skeleton_2d_points[ i ].x, player.skeleton_2d_points[ i ].y );
				const ImVec2 b( player.skeleton_2d_points[ i + 1 ].x, player.skeleton_2d_points[ i + 1 ].y );
				push_line( out, a, b, col, thick );
				if ( joints ) {
					esp_draw_cmd_t c;
					c.type   = e_cmd_type::circle_filled;
					c.p1     = a;
					c.radius = thick + 1.f;
					c.col1   = col;
					out.push_back( c );
				}
			}
		} else if ( !player.skeleton_edges.empty( ) && w2s ) {
			if ( skel_type == 2 ) {
				push_smooth_skeleton( player.skeleton_edges, col, thick, w2s, out );
			} else {
				for ( const auto& e : player.skeleton_edges ) {
					Vector2D a{ }, b{ };
					if ( w2s( e.child_pos, a ) && w2s( e.parent_pos, b ) ) {
						push_line( out, ImVec2( a.x, a.y ), ImVec2( b.x, b.y ), col, thick );
						if ( joints ) {
							esp_draw_cmd_t c;
							c.type   = e_cmd_type::circle_filled;
							c.p1     = ImVec2( a.x, a.y );
							c.radius = thick + 1.f;
							c.col1   = col;
							out.push_back( c );
						}
					}
				}
			}
		}
	}

	// 11. Line of sight
	if ( GET_VARIABLE( g_variables.m_players_line_of_sight, bool ) && player.has_los && w2s ) {
		Vector2D a{ }, b{ };
		if ( w2s( player.los_start, a ) && w2s( player.los_end, b ) ) {
			push_line( out, ImVec2( a.x, a.y ), ImVec2( b.x, b.y ),
			           GET_VARIABLE( g_variables.m_players_line_of_sight_color, c_color ).get_u32( alpha ), 1.5f );
		}
	}
}

void n_esp::render_commands( ImDrawList* list, const std::vector< esp_draw_cmd_t >& cmds )
{
	if ( !list || cmds.empty( ) )
		return;

	std::shared_lock font_lock( g_render.m_font_mutex );

	for ( const auto& cmd : cmds ) {
		switch ( cmd.type ) {
		case e_cmd_type::line:
			list->AddLine( cmd.p1, cmd.p2, cmd.col1, cmd.thickness );
			break;
		case e_cmd_type::rect:
			list->AddRect( cmd.p1, cmd.p2, cmd.col1, cmd.rounding, 0, cmd.thickness );
			break;
		case e_cmd_type::rect_filled:
			list->AddRectFilled( cmd.p1, cmd.p2, cmd.col1, cmd.rounding );
			break;
		case e_cmd_type::gradient_rect:
			list->AddRectFilledMultiColor( cmd.p1, cmd.p2, cmd.col1, cmd.col1, cmd.col2, cmd.col2 );
			break;
		case e_cmd_type::poly_filled: {
			const ImVec2 pts[ 4 ] = { cmd.p1, cmd.p2, cmd.p3, cmd.p4 };
			list->AddConvexPolyFilled( pts, 4, cmd.col1 );
			break;
		}
		case e_cmd_type::poly_outline: {
			const ImVec2 pts[ 4 ] = { cmd.p1, cmd.p2, cmd.p3, cmd.p4 };
			list->AddPolyline( pts, 4, cmd.col1, ImDrawFlags_Closed, cmd.thickness );
			break;
		}
		case e_cmd_type::polyline:
			list->AddPolyline( cmd.pts.data( ), static_cast< int >( cmd.pts.size( ) ), cmd.col1, ImDrawFlags_None, cmd.thickness );
			break;
		case e_cmd_type::polyline_gradient: {
			const int first_vertex = list->VtxBuffer.Size;
			list->AddPolyline( cmd.pts.data( ), static_cast< int >( cmd.pts.size( ) ), IM_COL32_WHITE, ImDrawFlags_None, cmd.thickness );

			const ImVec4 top = ImGui::ColorConvertU32ToFloat4( cmd.col1 ), bottom = ImGui::ColorConvertU32ToFloat4( cmd.col2 );
			const float height = ( std::max )( cmd.p2.y - cmd.p1.y, 1.f );

			for ( int i = first_vertex; i < list->VtxBuffer.Size; ++i ) {
				ImDrawVert& vertex   = list->VtxBuffer[ i ];
				const float t        = std::clamp( ( vertex.pos.y - cmd.p1.y ) / height, 0.f, 1.f );
				const float coverage = static_cast< float >( ( vertex.col >> IM_COL32_A_SHIFT ) & 0xFF ) / 255.f;

				vertex.col = ImGui::ColorConvertFloat4ToU32( ImVec4( top.x + ( bottom.x - top.x ) * t, top.y + ( bottom.y - top.y ) * t,
				                                                     top.z + ( bottom.z - top.z ) * t, ( top.w + ( bottom.w - top.w ) * t ) * coverage ) );
			}
			break;
		}
		case e_cmd_type::circle:
			list->AddCircle( cmd.p1, cmd.radius, cmd.col1, 0, cmd.thickness );
			break;
		case e_cmd_type::circle_filled:
			list->AddCircleFilled( cmd.p1, cmd.radius, cmd.col1 );
			break;
		case e_cmd_type::text: {
			ImFont* const font = resolve_font( cmd.font_slot );
			if ( !font )
				break;
			const float size = font->FontSize;
			if ( cmd.text_flags == 1 ) {
				list->AddText( font, size, ImVec2( cmd.p1.x + 1.f, cmd.p1.y + 1.f ), cmd.col2, cmd.str.c_str( ) );
			} else if ( cmd.text_flags == 2 ) {
				list->AddText( font, size, ImVec2( cmd.p1.x - 1.f, cmd.p1.y ), cmd.col2, cmd.str.c_str( ) );
				list->AddText( font, size, ImVec2( cmd.p1.x + 1.f, cmd.p1.y ), cmd.col2, cmd.str.c_str( ) );
				list->AddText( font, size, ImVec2( cmd.p1.x, cmd.p1.y - 1.f ), cmd.col2, cmd.str.c_str( ) );
				list->AddText( font, size, ImVec2( cmd.p1.x, cmd.p1.y + 1.f ), cmd.col2, cmd.str.c_str( ) );
			}
			list->AddText( font, size, cmd.p1, cmd.col1, cmd.str.c_str( ) );
			break;
		}
		}
	}
}
