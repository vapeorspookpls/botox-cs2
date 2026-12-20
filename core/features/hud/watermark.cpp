#include "spectator_shim.h"

/* botox misc on_end_scene ( overlay part ) + on_paint_traverse draw_spectating_local, render thread */
void n_misc::impl_t::on_end_scene( )
{
	this->draw_spectating_local( );

	this->draw_watermark( );
	this->draw_watermark_gif( );
	this->draw_screen_images( );

	if ( !g_ctx.m_local || !g_interfaces.m_engine_client->is_in_game( ) || g_ctx.m_local->get_observer_mode( ) == 1 )
		return;

	[ & ]( bool can_draw_spectator_list, int style, int type ) {
		if ( !can_draw_spectator_list )
			return;

		/* menu open = every style acts as always show; flags restored on exit so cfg never saves the force */
		n_misc::spectators_always_show_cfg = GET_VARIABLE( g_variables.m_spectators_list_always_show, bool );
		struct always_show_scope_t {
			bool* m_flags[ 3 ] = { &GET_VARIABLE( g_variables.m_spectators_list_always_show, bool ),
				                   &GET_VARIABLE( g_variables.m_spectators_always_show, bool ),
				                   &GET_VARIABLE( g_variables.m_spectators_kamibebra_always_show, bool ) };
			bool m_saved[ 3 ]  = { *m_flags[ 0 ], *m_flags[ 1 ], *m_flags[ 2 ] };
			bool m_active      = g_menu.m_opened;

			always_show_scope_t( )
			{
				if ( m_active )
					for ( bool* flag : m_flags )
						*flag = true;
			}

			~always_show_scope_t( )
			{
				if ( m_active )
					for ( int i = 0; i < 3; i++ )
						*m_flags[ i ] = m_saved[ i ];
			}
		} always_show_scope{ };

		switch ( style ) {
		case 0:
			if ( type == 0 )
				draw_spectator_list( );
			break;
		case 1: draw_spectator_list_delusional( ); break;
		case 2: draw_spectator_list_interwebz( ); break;
		case 3: draw_spectator_list_winxp( ); break;
		case 4: draw_spectator_list_clarity( ); break;
		case 5: draw_spectator_list_chillware( ); break;
		case 6: draw_spectator_list_lobotomy( ); break;
		case 7: draw_spectator_list_kamibebra( ); break;
		case 8: draw_spectator_list_eyes( ); break;
		case 9: draw_spectator_list_cumhacck( ); break;
		case 10: draw_spectator_list_clarity_v2( ); break;
		case 11: draw_spectator_list_airplane( ); break;
		case 12: draw_spectator_list_bhopcheat( ); break;
		case 13: draw_spectator_list_millionware( ); break;
		case 14: draw_spectator_list_aimware( ); break;
		case 15: draw_spectator_list_havoc( ); break;
		case 16: draw_spectator_list_onetap( ); break;
		case 17: draw_spectator_list_airflow( ); break;
		case 18: draw_spectator_list_evolve( ); break;
		case 19: draw_spectator_list_legendware( ); break;
		case 20: draw_spectator_list_interium( ); break;
		case 21: draw_spectator_list_chillware_v2( ); break;
		case 22: draw_spectator_list_skebob( ); break;
		case 23: draw_spectator_list_cumidere( ); break;
		case 24: draw_spectator_list_illusory( ); break;
		case 25: draw_spectator_list_lumi( ); break;
		case 26: draw_spectator_list_billware( ); break;
		case 27: draw_spectator_list_inkabanium( ); break;
		case 28: draw_spectator_list_dna( ); break;
		case 29: draw_spectator_list_cucumber( ); break;
		case 30: draw_spectator_list_howeweware( ); break;
		case 31: draw_spectator_list_gamesense( ); break;
		case 32: draw_spectator_list_kamidere( ); break;
		case 33: draw_spectator_list_millionware_v1( ); break;
		case 34: draw_spectator_list_hotwheels_v1( ); break;
		case 35: draw_spectator_list_grimoire( ); break;
		case 36: draw_spectator_list_datashell( ); break;
		case 37: draw_spectator_list_requiem( ); break;
		case 38: draw_spectator_list_primordial( ); break;
		case 39: draw_spectator_list_celerity( ); break;
		case 40: draw_spectator_list_velocity( ); break;
		case 41: draw_spectator_list_murky( ); break;
		default: break;
		}
	}( GET_VARIABLE( g_variables.m_spectators_list, bool ), GET_VARIABLE( g_variables.m_spectators_list_style, int ),
	   GET_VARIABLE( g_variables.m_spectators_list_type, int ) );
}

void n_hud::overlays_render( const game_t& game )
{
	if ( !g_render.m_fonts[ e_font_names::font_name_verdana_11 ] || !g_render.m_fonts[ e_font_names::font_name_verdana_bd_11 ] )
		return;

	n_hud_shim::sync( game );
	g_misc.on_end_scene( );
}

void n_hud::overlays_shutdown( )
{
	g_misc.release_spectator_textures( false );
	n_hud_shim::release_point_filter( );
	g_avatar_cache.release( );
}

int n_hud::overlays_downloads( )
{
	return g_url_image_downloads;
}

static std::string watermark_clock( )
{
	std::time_t raw = std::time( nullptr );
	std::tm     lt  = { };
	localtime_s( &lt, &raw );

	char time_buf[ 6 ] = { };
	snprintf( time_buf, sizeof( time_buf ), "%02d:%02d", lt.tm_hour, lt.tm_min );

	return time_buf;
}

std::string n_misc::watermark_label( )
{
	switch ( GET_VARIABLE( g_variables.m_watermark_label, int ) ) {
	case 0:
		return watermark_clock( );
	case 1:
		return std::to_string( g_utilities.get_average_fps( ImGui::GetIO( ) ) ) + " fps";
	case 2:
		return GET_VARIABLE( g_variables.m_watermark_clarity_user, std::string );
	default:
		return { };
	}
}

std::string n_misc::watermark_brand( )
{
	const std::string& text = GET_VARIABLE( g_variables.m_watermark_text, std::string );
	return text.empty( ) ? "botox" : text;
}

static std::vector< std::string > watermark_info_parts( )
{
	std::vector< std::string > parts;

	if ( GET_VARIABLE( g_variables.m_watermark_user, bool ) )
		parts.push_back( " | " + GET_VARIABLE( g_variables.m_watermark_clarity_user, std::string ) );

	/* server tickrate = 1 / interval_per_tick. in game only: outside it the interval is stale */
	if ( GET_VARIABLE( g_variables.m_watermark_tickrate, bool ) && g_interfaces.m_engine_client->is_in_game( ) && g_interfaces.m_global_vars_base &&
	     g_interfaces.m_global_vars_base->m_interval_per_tick > 0.f )
		parts.push_back( " | " + std::to_string( static_cast< int >( 1.f / g_interfaces.m_global_vars_base->m_interval_per_tick + 0.5f ) ) + " tick" );

	if ( GET_VARIABLE( g_variables.m_watermark_fps, bool ) )
		parts.push_back( " | " + std::to_string( g_utilities.get_average_fps( ImGui::GetIO( ) ) ) + " fps" );

	if ( GET_VARIABLE( g_variables.m_watermark_time, bool ) )
		parts.push_back( " | " + watermark_clock( ) );

	return parts;
}

void n_misc::impl_t::draw_watermark( )
{
	n_misc::g_watermark_box = { };

	if ( g_ctx.m_width <= 0 || g_ctx.m_height <= 0 )
		return;

	const int style = GET_VARIABLE( g_variables.m_watermark_style, int );

	if ( style == 3 )
		return this->draw_watermark_clarity_v2( );

	if ( style == 19 )
		return this->draw_watermark_cucumber( );

	if ( !GET_VARIABLE( g_variables.m_watermark, bool ) )
		return;

	switch ( style ) {
	case 1:
		return this->draw_watermark_kamibebra( );
	case 2:
		return this->draw_watermark_clarity( );
	case 4:
		return this->draw_watermark_delusional( );
	case 5:
		return this->draw_watermark_interwebz( );
	case 6:
		return this->draw_watermark_havoc( );
	case 7:
		return this->draw_watermark_onetap( );
	case 8:
		return this->draw_watermark_airflow( );
	case 9:
		return this->draw_watermark_evolve( );
	case 10:
		return this->draw_watermark_legendware( );
	case 11:
		return this->draw_watermark_interium( );
	case 12:
		return this->draw_watermark_skebob( );
	case 13:
		return this->draw_watermark_cumidere( );
	case 14:
		return this->draw_watermark_illusory( );
	case 15:
		return this->draw_watermark_lumi( );
	case 16:
		return this->draw_watermark_billware( );
	case 17:
		return this->draw_watermark_dna( );
	case 18:
		return this->draw_watermark_dna_clarity( );
	case 20:
		return this->draw_watermark_howeweware( );
	case 21:
		return this->draw_watermark_gamesense( );
	case 22:
		return this->draw_watermark_millionware_v1( );
	case 23:
		return this->draw_watermark_lobotomy_v2( );
	case 24:
		return this->draw_watermark_grimoire( );
	case 25:
		return this->draw_watermark_datashell( );
	case 26:
		return this->draw_watermark_requiem( );
	case 27:
		return this->draw_watermark_primordial( );
	case 28:
		return this->draw_watermark_celerity( );
	case 29:
		return this->draw_watermark_velocity( );
	case 30:
		return this->draw_watermark_murky( );
	case 31:
		return this->draw_watermark_nonagon( );
	default:
		break;
	}

	const auto bold_font = g_render.m_fonts[ e_font_names::font_name_verdana_bd_11 ];
	const auto slim_font = g_render.m_fonts[ e_font_names::font_name_verdana_11 ];
	if ( !bold_font || !slim_font )
		return;

	const ImU32 accent = ImGui::GetColorU32( ImGuiCol_::ImGuiCol_Accent );
	const ImU32 white  = IM_COL32( 255, 255, 255, 255 );

	std::vector< std::tuple< std::string, ImU32, ImFont* > > segments;
	segments.emplace_back( n_misc::watermark_brand( ), white, bold_font );

	for ( auto& part : watermark_info_parts( ) )
		segments.emplace_back( std::move( part ), accent, slim_font );

	float content_w = 0.f, content_h = 0.f;
	for ( const auto& [ text, color, seg_font ] : segments ) {
		const auto s = seg_font->CalcTextSizeA( seg_font->FontSize, FLT_MAX, 0.f, text.c_str( ) );
		content_w += s.x;
		content_h = ( std::max )( content_h, s.y );
	}

	constexpr float padding_x = 14.f, height = 25.f, min_width = 95.f;

	const float rounding = ImGui::GetStyle( ).WindowRounding;

	const float width = segments.size( ) > 1u
	                    ? ( std::max )( content_w + padding_x * 2.f, min_width )
	                    : content_w + padding_x * 2.f;

	const float pos_x = g_ctx.m_width - width - 8.f;
	const float pos_y = 8.f;

	n_misc::g_watermark_box = ImVec4( pos_x, pos_y, pos_x + width, pos_y + height );

	const auto draw_list = ImGui::GetForegroundDrawList( );
	const auto block     = g_render.begin_stretch_block( draw_list );

	draw_list->AddRectFilled( ImVec2( pos_x, pos_y ), ImVec2( pos_x + width, pos_y + height ),
	                          ImColor( 25 / 255.f, 25 / 255.f, 25 / 255.f, 1.f ), rounding );
	draw_list->AddRect( ImVec2( pos_x + 1.f, pos_y + 1.f ), ImVec2( pos_x + width - 1.f, pos_y + height - 1.f ),
	                    ImColor( 50 / 255.f, 50 / 255.f, 50 / 255.f, 1.f ), rounding );

	float       text_x = pos_x + ( width - content_w ) * 0.5f;
	const float text_y = pos_y + ( height - content_h ) * 0.5f;

	for ( const auto& [ text, color, seg_font ] : segments ) {
		draw_list->AddText( seg_font, seg_font->FontSize, ImVec2( text_x, text_y ), color, text.c_str( ) );
		text_x += seg_font->CalcTextSizeA( seg_font->FontSize, FLT_MAX, 0.f, text.c_str( ) ).x;
	}

	g_render.end_stretch_block( block );
}

static c_color kami_rgb_last{ 255, 255, 255, 255 };

static c_color kami_rgb_color( const float dt )
{
	static float rgb_phase = 0.f;

	float speed = GET_VARIABLE( g_variables.m_watermark_kami_rgb_speed, float );
	if ( speed <= 0.f )
		speed = 0.5f;

	rgb_phase += dt * speed * 0.2f;
	if ( rgb_phase > 1.f )
		rgb_phase -= std::floor( rgb_phase );

	const float h = rgb_phase * 6.f;
	const int   i = static_cast< int >( h );
	const float f = h - static_cast< float >( i ), q = 1.f - f;

	constexpr float s = 0.6f, v = 0.9f;

	float r = 0.f, g = 0.f, b = 0.f;
	switch ( i % 6 ) {
	case 0: r = v; g = v * ( 1.f - s * ( 1.f - f ) ); b = v * ( 1.f - s ); break;
	case 1: r = v * ( 1.f - s * q ); g = v; b = v * ( 1.f - s ); break;
	case 2: r = v * ( 1.f - s ); g = v; b = v * ( 1.f - s * ( 1.f - f ) ); break;
	case 3: r = v * ( 1.f - s ); g = v * ( 1.f - s * q ); b = v; break;
	case 4: r = v * ( 1.f - s * ( 1.f - f ) ); g = v * ( 1.f - s ); b = v; break;
	case 5: r = v; g = v * ( 1.f - s ); b = v * ( 1.f - s * q ); break;
	}

	return kami_rgb_last = c_color( static_cast< int >( r * 255.f ), static_cast< int >( g * 255.f ), static_cast< int >( b * 255.f ), 255 );
}

void n_misc::impl_t::draw_watermark_kamibebra( )
{
	ImFont* const font = g_render.m_fonts[ GET_VARIABLE( g_variables.m_watermark_kami_bold_font, bool ) ? e_font_names::font_name_kamibebra_bold_13
	                                                                                                      : e_font_names::font_name_kamibebra_13 ];
	if ( !font )
		return;

	const float dt = ImGui::GetIO( ).DeltaTime;

	const bool        custom_text = GET_VARIABLE( g_variables.m_watermark_kami_custom_text, bool );
	const std::string main_text   = custom_text ? GET_VARIABLE( g_variables.m_watermark_kami_custom_text_value, std::string ) : n_misc::watermark_brand( );

	static std::string last_main_text{ };
	static size_t      typing_index = 0;
	static float       typing_timer = 0.f, pause_timer = 0.f;
	static bool        typing_deleting = false, in_pause = false, pause_after_typing = false;

	if ( main_text != last_main_text ) {
		typing_index    = 0;
		typing_deleting = false;
		typing_timer    = 0.f;
		last_main_text  = main_text;
	}

	std::string display_main_text = main_text;

	if ( GET_VARIABLE( g_variables.m_watermark_kami_typing, bool ) ) {
		if ( in_pause ) {
			pause_timer += dt;

			if ( pause_timer >= ( pause_after_typing ? GET_VARIABLE( g_variables.m_watermark_kami_typing_inactive, float )
			                                         : GET_VARIABLE( g_variables.m_watermark_kami_deleting_inactive, float ) ) ) {
				in_pause        = false;
				pause_timer     = 0.f;
				typing_deleting = pause_after_typing;
			}
		} else {
			typing_timer += dt;

			const int chars_per_second = typing_deleting ? GET_VARIABLE( g_variables.m_watermark_kami_deleting_speed, int )
			                                             : GET_VARIABLE( g_variables.m_watermark_kami_typing_speed, int );

			if ( typing_timer >= 1.f / static_cast< float >( ( std::max )( chars_per_second, 1 ) ) ) {
				typing_timer = 0.f;

				if ( !typing_deleting && typing_index < main_text.length( ) )
					++typing_index;
				else if ( typing_deleting && typing_index > 0 )
					--typing_index;
				else {
					in_pause           = true;
					pause_timer        = 0.f;
					pause_after_typing = !typing_deleting;
				}
			}
		}

		display_main_text = main_text.substr( 0, typing_index );
	} else {
		typing_index    = 0;
		typing_deleting = false;
	}

	const int  show_flags = GET_VARIABLE( g_variables.m_watermark_kami_show_flags, int );
	const bool show_user = ( show_flags & 1 ) != 0, show_time = ( show_flags & 2 ) != 0, show_fps = ( show_flags & 4 ) != 0;

	static int   cached_fps       = 0;
	static float fps_update_timer = 0.f;

	if ( show_fps ) {
		fps_update_timer += dt;

		if ( fps_update_timer >= 0.5f ) {
			cached_fps       = dt > 0.f ? static_cast< int >( 1.f / dt ) : 0;
			fps_update_timer = 0.f;
		}
	}

	const std::string time_text = show_time ? watermark_clock( ) : std::string{ };
	const std::string fps_text  = std::to_string( cached_fps );
	const std::string& user     = GET_VARIABLE( g_variables.m_watermark_clarity_user, std::string );

	std::string full_text = display_main_text;
	if ( show_user )
		full_text += " | " + user;
	if ( show_time )
		full_text += " | " + time_text;
	if ( show_fps )
		full_text += " | " + fps_text + " fps";

	const float  font_size = font->FontSize;
	const ImVec2 full_size = font->CalcTextSizeA( font_size, FLT_MAX, 0.f, full_text.c_str( ) );

	constexpr float min_width = 95.f, height = 28.f, padding_x = 14.f;

	float width = min_width;

	if ( !GET_VARIABLE( g_variables.m_watermark_kami_mikudere_type, bool ) && ( custom_text || ( show_flags & 7 ) != 0 ) ) {
		const float  target_width  = ( std::max )( full_size.x + padding_x * 2.f, min_width );
		static float current_width = target_width;

		current_width += ( target_width - current_width ) * 12.f * dt;
		width = current_width;
	}

	const float pos_x = g_ctx.m_width - width - 8.f, pos_y = 8.f;

	n_misc::g_watermark_box = ImVec4( pos_x, pos_y, pos_x + width, pos_y + height );

	const float rounding =
		GET_VARIABLE( g_variables.m_watermark_kami_rounding, bool ) ? GET_VARIABLE( g_variables.m_watermark_kami_rounding_value, float ) : 4.f;

	const auto draw_list = ImGui::GetForegroundDrawList( );
	const auto block     = g_render.begin_stretch_block( draw_list );

	draw_list->AddRectFilled( ImVec2( pos_x, pos_y ), ImVec2( pos_x + width, pos_y + height ), IM_COL32( 16, 16, 16, 255 ), rounding );

	const c_color& stroke = GET_VARIABLE( g_variables.m_watermark_kami_outline_color, c_color );

	if ( GET_VARIABLE( g_variables.m_watermark_kami_outline, bool ) ) {
		const c_color outline = GET_VARIABLE( g_variables.m_watermark_kami_rgb_mode, bool ) ? kami_rgb_color( dt ) : stroke;

		draw_list->AddRect( ImVec2( pos_x, pos_y ), ImVec2( pos_x + width, pos_y + height ), IM_COL32( outline[ 0 ], outline[ 1 ], outline[ 2 ], outline[ 3 ] ),
		                    rounding, ImDrawFlags_RoundCornersAll, 1.f );
	}

	/* "text color like stroke" takes the picked colour, never the rgb one */
	const ImU32 main_color =
		GET_VARIABLE( g_variables.m_watermark_kami_text_color_like_stroke, bool ) ? IM_COL32( stroke[ 0 ], stroke[ 1 ], stroke[ 2 ], 255 ) : IM_COL32( 255, 255, 255, 255 );
	constexpr ImU32 info_color = IM_COL32( 146, 144, 145, 255 );

	float       text_x = pos_x + ( width - full_size.x ) * 0.5f;
	const float text_y = pos_y + ( height - full_size.y ) * 0.5f - 1.f;

	const auto put = [ & ]( const std::string& text, const ImU32 color ) {
		draw_list->AddText( font, font_size, ImVec2( text_x, text_y ), color, text.c_str( ) );
		text_x += font->CalcTextSizeA( font_size, FLT_MAX, 0.f, text.c_str( ) ).x;
	};

	put( display_main_text, main_color );

	if ( show_user ) {
		put( " | ", info_color );
		put( user, info_color );
	}

	if ( show_time ) {
		put( " | ", info_color );
		put( time_text, info_color );
	}

	if ( show_fps ) {
		put( " | ", info_color );
		put( fps_text, main_color );
		put( " fps", info_color );
	}

	g_render.end_stretch_block( block );
}

void n_misc::impl_t::draw_watermark_clarity( )
{
	const auto font = g_render.m_fonts[ e_font_names::font_name_verdana_bd_11 ];
	if ( !font )
		return;

	std::string text = n_misc::watermark_brand( );
	for ( const auto& part : watermark_info_parts( ) )
		text += part;

	const float  font_size = font->FontSize;
	const ImVec2 text_size = font->CalcTextSizeA( font_size, FLT_MAX, 0.f, text.c_str( ) );
	const ImVec2 position( g_ctx.m_width - 6.f - text_size.x, 5.f );

	n_misc::g_watermark_box = ImVec4( position.x, position.y, position.x + text_size.x, position.y + text_size.y );

	const auto draw_list = ImGui::GetForegroundDrawList( );
	const auto block     = g_render.begin_stretch_block( draw_list );

	draw_list->AddText( font, font_size, ImVec2( position.x + 1.f, position.y + 1.f ), IM_COL32( 0, 0, 0, 255 ), text.c_str( ) );
	draw_list->AddText( font, font_size, position, IM_COL32( 255, 255, 255, 255 ), text.c_str( ) );

	g_render.end_stretch_block( block );
}

void n_misc::impl_t::draw_watermark_delusional( )
{
	const auto font = g_render.m_fonts[ e_font_names::font_name_tahoma_12 ];
	if ( !font )
		return;

	const std::string label = watermark_label( );
	const std::string main  = label.empty( ) ? watermark_brand( ) : watermark_brand( ) + " | " + label;

	const ImVec2 text_size = font->CalcTextSizeA( 12.f, FLT_MAX, 0.f, main.c_str( ) );
	const ImVec2 padding( 7.f, 7.f ), margin( 4.f, 3.f );
	const float  w = static_cast< float >( g_ctx.m_width );

	const ImVec4 accent              = ImGui::GetStyleColorVec4( ImGuiCol_::ImGuiCol_Accent );
	const ImU32  outline_start_color = ImColor( accent.x, accent.y, accent.z, 1.f );
	const ImU32  outline_end_color   = ImColor( accent.x, accent.y, accent.z, 0.f );

	n_misc::g_watermark_box = ImVec4( w - text_size.x - padding.x - margin.x * 2.f - 1.f, padding.y - 1.f, w - padding.x + 1.f,
	                                  text_size.y + padding.y + margin.y * 2.f + 1.f );

	const auto draw_list = ImGui::GetForegroundDrawList( );
	const auto block     = g_render.begin_stretch_block( draw_list );

	draw_list->AddRectFilledMultiColor( ImVec2( w - text_size.x - padding.x - margin.x * 2.f - 1.f, padding.y - 1.f ),
	                                    ImVec2( w - padding.x + 1.f, text_size.y + padding.y + margin.y * 2.f + 1.f ), outline_start_color,
	                                    outline_start_color, outline_end_color, outline_end_color );

	draw_list->AddRectFilled( ImVec2( w - text_size.x - padding.x - margin.x * 2.f, padding.y ),
	                          ImVec2( w - padding.x, text_size.y + padding.y + margin.y * 2.f ), ImColor( 0.08f, 0.08f, 0.08f, 1.f ), 0.f );

	draw_list->AddText( font, 12.f, ImVec2( w - text_size.x - padding.x - margin.x + 1.f, padding.y + margin.y ), IM_COL32( 0, 0, 0, 255 ),
	                    main.c_str( ) );
	draw_list->AddText( font, 12.f, ImVec2( w - text_size.x - padding.x - margin.x, padding.y + margin.y ), IM_COL32( 255, 255, 255, 255 ),
	                    main.c_str( ) );

	g_render.end_stretch_block( block );
}

#pragma comment( lib, "gdi32" )

namespace
{
	/* interwebz CDraw.cpp:14 vgui font "Calibri" tall 20, weight 0, flags 0x200 outline; Surface.cpp:55 DrawStringA( center, 250, 20 ).
	   csgo vgui ported 1:1 (Kisak vgui_surfacelib): CWin32Font Create / GetCharABCWidths / GetCharRGBA = GDI bilevel, so texels are 0 or 255,
	   FontEffects ApplyOutlineToTexture, CFontManager::GetTextSize, CMatSystemSurface::DrawPrintText. kept as pixel runs, rebuilt on text change */
	struct vgui_run_t
	{
		int   m_x0, m_x1, m_y;
		ImU32 m_color;
	};

	struct vgui_text_t
	{
		int                       m_wide = 0, m_tall = 0, m_frame = 0;
		std::vector< vgui_run_t > m_runs;
	};

	/* CWin32Font glyph: abc already widened for the outline, rgba = m_b x tall cell ( FontTextureCache entry ). spaces keep abc only */
	struct vgui_glyph_t
	{
		int                          m_a = 0, m_b = 0, m_c = 0;
		std::vector< unsigned char > m_rgba;
	};

	struct vgui_font_t
	{
		int                                         m_tall = 0;
		std::unordered_map< wchar_t, vgui_glyph_t > m_glyphs;
	};

	/* GDI opened only while new chars show up: CWin32Font::Create, then GetCharABCWidths + GetCharRGBA once per char */
	bool load_interwebz_glyphs( vgui_font_t& font, const std::wstring& text )
	{
		constexpr int outline = 1;

		std::wstring missing;
		for ( const wchar_t ch : text )
			if ( !font.m_glyphs.contains( ch ) && missing.find( ch ) == std::wstring::npos )
				missing += ch;

		if ( font.m_tall && missing.empty( ) )
			return true;

		const HDC dc = CreateCompatibleDC( nullptr );
		if ( !dc )
			return false;

		const HFONT hfont = CreateFontA( 20, 0, 0, 0, 0, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
		                                 NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Calibri" );
		const HGDIOBJ old_font = hfont ? SelectObject( dc, hfont ) : nullptr;

		TEXTMETRICA    tm{ };
		HBITMAP        dib        = nullptr;
		HGDIOBJ        old_bitmap = nullptr;
		unsigned char* bits       = nullptr;
		int            bitmap_wide = 0, bitmap_tall = 0;

		if ( hfont ) {
			SetMapMode( dc, MM_TEXT );
			SetTextAlign( dc, TA_LEFT | TA_TOP | TA_UPDATECP );
		}

		if ( hfont && GetTextMetricsA( dc, &tm ) ) {
			bitmap_wide = tm.tmMaxCharWidth + outline * 2;
			bitmap_tall = tm.tmHeight + outline * 2;

			BITMAPINFOHEADER header{ };
			header.biSize        = sizeof( header );
			header.biWidth       = bitmap_wide;
			header.biHeight      = -bitmap_tall;
			header.biPlanes      = 1;
			header.biBitCount    = 32;
			header.biCompression = BI_RGB;

			dib = CreateDIBSection( dc, reinterpret_cast< BITMAPINFO* >( &header ), DIB_RGB_COLORS, reinterpret_cast< void** >( &bits ), nullptr, 0 );
			if ( dib )
				old_bitmap = SelectObject( dc, dib );
		}

		if ( old_bitmap && bits ) {
			const int height = font.m_tall = tm.tmHeight + outline * 2; /* m_iHeight = cell tall = GetTextSize tall */

			for ( const wchar_t ch : missing ) {
				vgui_glyph_t& glyph = font.m_glyphs[ ch ];

				int a = 0, b = tm.tmMaxCharWidth, c = 0;

				if ( ABC abc{ }; GetCharABCWidthsW( dc, ch, ch, &abc ) ) {
					a = abc.abcA;
					b = static_cast< int >( abc.abcB );
					c = abc.abcC;
				} else if ( SIZE size{ }; GetTextExtentPoint32W( dc, &ch, 1, &size ) )
					b = size.cx;

				/* abc cache widens the cell for the outline, advance unchanged */
				glyph.m_a = a - outline;
				glyph.m_b = b + outline * 2;
				glyph.m_c = c - outline;

				if ( iswspace( ch ) )
					continue;

				const int rgba_wide = std::max( glyph.m_b, 1 ), rgba_tall = std::max( height, 1 );
				std::vector< unsigned char >& rgba = glyph.m_rgba;
				rgba.assign( static_cast< std::size_t >( rgba_wide ) * rgba_tall * 4, 0 );

				/* GetCharRGBA render-to-bitmap path ( no FONTFLAG_ANTIALIAS ): glyph black box lands at column outline */
				SetBkColor( dc, RGB( 0, 0, 0 ) );
				SetTextColor( dc, RGB( 255, 255, 255 ) );
				SetBkMode( dc, OPAQUE );
				MoveToEx( dc, -glyph.m_a, 0, nullptr );

				const RECT rect{ 0, 0, glyph.m_b, height };
				ExtTextOutW( dc, 0, 0, ETO_OPAQUE, &rect, nullptr, 0, nullptr );
				ExtTextOutW( dc, 0, 0, 0, nullptr, &ch, 1, nullptr );
				SetBkMode( dc, TRANSPARENT );
				GdiFlush( );

				const int wide = std::min( glyph.m_b, bitmap_wide ), tall = std::min( height, bitmap_tall );

				for ( int j = outline; j < tall - outline; j++ ) {
					for ( int i = outline; i < wide - outline; i++ ) {
						if ( i >= rgba_wide || j >= rgba_tall )
							continue;

						const unsigned char* const src = bits + ( i + j * bitmap_wide ) * 4;
						unsigned char* const       dst = &rgba[ ( i + j * rgba_wide ) * 4 ];

						dst[ 0 ] = src[ 0 ];
						dst[ 1 ] = src[ 1 ];
						dst[ 2 ] = src[ 2 ];
						dst[ 3 ] = static_cast< unsigned char >( static_cast< float >( src[ 0 ] ) * 0.34f + static_cast< float >( src[ 1 ] ) * 0.55f +
						                                         static_cast< float >( src[ 2 ] ) * 0.11f );
					}
				}

				/* ApplyOutlineToTexture: empty texel next to a lit one ( all 4 channels != 0 ) turns opaque black */
				for ( int y = 0; y < rgba_tall; y++ ) {
					for ( int x = 0; x < rgba_wide; x++ ) {
						unsigned char* const texel = &rgba[ ( x + y * rgba_wide ) * 4 ];
						if ( texel[ 3 ] != 0 )
							continue;

						for ( int sx = -outline; sx <= outline; sx++ ) {
							for ( int sy = -outline; sy <= outline; sy++ ) {
								const int tx = x + sx, ty = y + sy;
								if ( ( !sx && !sy ) || tx < 0 || tx >= rgba_wide || ty < 0 || ty >= rgba_tall )
									continue;

								const unsigned char* const test = &rgba[ ( tx + ty * rgba_wide ) * 4 ];
								if ( test[ 0 ] && test[ 1 ] && test[ 2 ] && test[ 3 ] ) {
									texel[ 0 ] = texel[ 1 ] = texel[ 2 ] = 0;
									texel[ 3 ] = 255;
								}
							}
						}
					}
				}
			}
		}

		if ( old_bitmap )
			SelectObject( dc, old_bitmap );
		if ( dib )
			DeleteObject( dib );
		if ( old_font )
			SelectObject( dc, old_font );
		if ( hfont )
			DeleteObject( hfont );

		DeleteDC( dc );

		return font.m_tall > 0 && std::ranges::all_of( text, [ & ]( const wchar_t ch ) { return font.m_glyphs.contains( ch ); } );
	}

	void raster_interwebz_text( vgui_text_t& out, const std::wstring& text )
	{
		static vgui_font_t font;

		out.m_wide = out.m_tall = 0;
		out.m_runs.clear( );

		if ( !load_interwebz_glyphs( font, text ) )
			return;

		const int height = out.m_tall = font.m_tall;

		struct cell_t
		{
			const vgui_glyph_t* m_glyph;
			int                 m_x;
		};

		std::vector< cell_t > cells;
		cells.reserve( text.size( ) );

		float xx    = 0.f;
		int   total = 0, min_x = 0, max_x = 0;

		for ( const wchar_t ch : text ) {
			const vgui_glyph_t& glyph = font.m_glyphs.at( ch );
			const int           a = glyph.m_a, b = glyph.m_b, c = glyph.m_c;

			/* GetTextSize: '&' never counts, '\n' restarts the line, wide = ceil of the widest run */
			if ( ch == L'\n' )
				xx = 0.f;
			else if ( ch != L'&' ) {
				xx += static_cast< float >( a + b + c );
				if ( xx > static_cast< float >( out.m_wide ) )
					out.m_wide = static_cast< int >( std::ceil( xx ) );
			}

			/* DrawPrintText: spaces skipped, cell x = total + floor( a + 0.6 ), total += floor( a + b + c + 0.6 ); all ints, so exact */
			if ( !iswspace( ch ) && !glyph.m_rgba.empty( ) ) {
				cells.push_back( { &glyph, total + a } );
				min_x = std::min( min_x, total + a );
				max_x = std::max( max_x, total + a + b );
			}

			total += a + b + c;
		}

		const int            canvas_wide = max_x - min_x;
		std::vector< ImU32 > canvas( static_cast< std::size_t >( canvas_wide ) * height, 0 );

		/* quads draw in string order with alpha blend; texels are 0 / 255 so a later cell simply covers an earlier one */
		for ( const cell_t& cell : cells ) {
			const int rgba_wide = std::max( cell.m_glyph->m_b, 1 );

			for ( int j = 0; j < height; j++ ) {
				for ( int i = 0; i < rgba_wide; i++ ) {
					const unsigned char* const texel = &cell.m_glyph->m_rgba[ ( i + j * rgba_wide ) * 4 ];
					if ( texel[ 3 ] )
						canvas[ static_cast< std::size_t >( cell.m_x - min_x + i ) + static_cast< std::size_t >( j ) * canvas_wide ] =
							IM_COL32( texel[ 0 ], texel[ 1 ], texel[ 2 ], texel[ 3 ] );
				}
			}
		}

		for ( int y = 0; y < height; y++ ) {
			const ImU32* const row = canvas.data( ) + static_cast< std::size_t >( y ) * canvas_wide;

			for ( int x = 0; x < canvas_wide; ) {
				int end = x + 1;
				while ( end < canvas_wide && row[ end ] == row[ x ] )
					end++;

				if ( row[ x ] )
					out.m_runs.push_back( { x + min_x, end + min_x, y, row[ x ] } );

				x = end;
			}
		}
	}
}

namespace
{
	/* interwebz text cache ( watermark + media player ), render thread only. past 64 strings, ones unused for 120 frames go */
	const vgui_text_t& interwebz_text( const std::string& line )
	{
		static std::unordered_map< std::string, vgui_text_t > cache;
		const int frame = ImGui::GetFrameCount( );

		const auto [ it, fresh ] = cache.try_emplace( line );
		if ( fresh ) {
			/* interwebz getWidht reads the text as utf-8 */
			std::wstring wide( static_cast< std::size_t >( std::max( MultiByteToWideChar( CP_UTF8, 0, line.c_str( ), -1, nullptr, 0 ), 1 ) ), L'\0' );
			MultiByteToWideChar( CP_UTF8, 0, line.c_str( ), -1, wide.data( ), static_cast< int >( wide.size( ) ) );
			wide.pop_back( );

			raster_interwebz_text( it->second, wide );
		}

		it->second.m_frame = frame;

		if ( cache.size( ) > 64 )
			std::erase_if( cache, [ frame ]( const auto& entry ) { return frame - entry.second.m_frame > 120; } );

		return it->second;
	}

	/* cell top-left at the int text pos; vgui multiplies texels by the text color: body = color, outline = black at color alpha */
	void draw_interwebz_text( ImDrawList* list, const vgui_text_t& text, const ImVec2 pos, const ImU32 color )
	{
		const auto modulate = [ color ]( const ImU32 texel ) {
			ImU32 out = 0;
			for ( int shift = 0; shift < 32; shift += 8 )
				out |= ( ( ( texel >> shift ) & 0xFF ) * ( ( color >> shift ) & 0xFF ) + 127 ) / 255 << shift;
			return out;
		};

		const float x = std::floor( pos.x ), y = std::floor( pos.y );

		for ( const vgui_run_t& run : text.m_runs )
			list->AddRectFilled( ImVec2( x + static_cast< float >( run.m_x0 ), y + static_cast< float >( run.m_y ) ),
			                     ImVec2( x + static_cast< float >( run.m_x1 ), y + static_cast< float >( run.m_y + 1 ) ), modulate( run.m_color ) );
	}
}

void n_misc::impl_t::draw_watermark_interwebz( )
{
	std::string brand = watermark_brand( );
	std::transform( brand.begin( ), brand.end( ), brand.begin( ), []( const unsigned char c ) { return static_cast< char >( std::toupper( c ) ); } );

	const std::string label = watermark_label( );
	const vgui_text_t& text = interwebz_text( brand + " CS:GO" + ( label.empty( ) ? "" : " | " + label ) );

	if ( text.m_runs.empty( ) )
		return;

	const auto draw_list = ImGui::GetForegroundDrawList( );
	const auto block     = g_render.begin_stretch_block( draw_list );

	/* DrawStringA center: x -= GetTextSize wide / 2 ( int ), cell top at y */
	draw_interwebz_text( draw_list, text, ImVec2( static_cast< float >( 250 - text.m_wide / 2 ), 20.f ), IM_COL32_WHITE );

	g_render.end_stretch_block( block );
}

void n_misc::impl_t::draw_watermark_onetap( )
{
	const auto font = g_render.m_fonts[ e_font_names::font_name_tahoma_12 ];
	if ( !font )
		return;

	std::string text = watermark_brand( );

	if ( const std::string label = watermark_label( ); !label.empty( ) )
		text += " | " + label;

	if ( g_ctx.m_local && g_interfaces.m_engine_client->is_in_game( ) ) {
		const float interval = g_interfaces.m_global_vars_base ? g_interfaces.m_global_vars_base->m_interval_per_tick : 0.f;
		const int   rate     = interval > 0.f ? static_cast< int >( 1.f / interval + 0.5f ) : 0;
		const int   choke    = g_interfaces.m_client_state ? g_interfaces.m_client_state->m_choked_commands : 0;

		text += std::format( " | rate: {} | choke: {} | shots: {}", rate, choke, g_ctx.m_local->get_shots_fired( ) );
	}

	const float w = static_cast< float >( g_ctx.m_width );

	n_misc::g_watermark_box = ImVec4( w - 280.f, 10.f, w - 10.f, 30.f );

	const auto draw_list = ImGui::GetForegroundDrawList( );
	const auto block     = g_render.begin_stretch_block( draw_list );

	draw_list->AddRectFilled( ImVec2( w - 280.f, 10.f ), ImVec2( w - 10.f, 30.f ), IM_COL32( 185, 90, 105, 160 ) );
	draw_list->AddText( font, font->FontSize, ImVec2( w - 275.f, 14.f ), IM_COL32( 255, 255, 255, 150 ), text.c_str( ) );

	g_render.end_stretch_block( block );
}

void n_misc::impl_t::draw_watermark_clarity_v2( )
{
	if ( !GET_VARIABLE( g_variables.m_watermark, bool ) )
		return;

	const auto font      = g_render.m_fonts[ e_font_names::font_name_clarity_inter_semibold_14 ];
	const auto icon_font = g_render.m_fonts[ e_font_names::font_name_clarity_icon_50 ];
	if ( !font || !icon_font || !g_interfaces.m_global_vars_base )
		return;

	const auto text_size = [ ]( const ImFont* f, const std::string& text ) {
		const ImVec2 size = f->CalcTextSizeA( f->FontSize, FLT_MAX, 0.f, text.c_str( ) );
		return std::pair{ static_cast< int >( size.x ), static_cast< int >( size.y ) };
	};

	static int   fps = 0, frames = 0;
	static float frame_sum = 0.f, last_update = 0.f, slot_width = 0.f;

	frame_sum += g_interfaces.m_global_vars_base->m_abs_frame_time;
	++frames;
	if ( const float now = g_interfaces.m_global_vars_base->m_real_time; now - 0.4f >= last_update || now < last_update ) {
		fps         = frame_sum > 0.f ? static_cast< int >( 1.f / ( frame_sum / static_cast< float >( frames ) ) ) : 0;
		frames      = 0;
		frame_sum   = 0.f;
		last_update = now;
	}

	const ImVec4 accent_v = ImGui::GetStyleColorVec4( ImGuiCol_::ImGuiCol_Accent );
	const ImU32  accent   = ImGui::ColorConvertFloat4ToU32( ImVec4( accent_v.x, accent_v.y, accent_v.z, 1.f ) );

	const std::string fps_text = std::to_string( fps );

	/* number slot = digits * width( "9" ) + 3, eased at 15 / s so the box never jitters per digit */
	const float slot_target = static_cast< float >( static_cast< int >( fps_text.size( ) ) * text_size( font, "9" ).first + 3 );
	if ( slot_width != slot_target )
		slot_width = std::lerp( slot_width, slot_target, std::clamp( 15.f * ImGui::GetIO( ).DeltaTime, 0.f, 1.f ) );

	struct segment_t {
		std::string m_text;
		ImU32 m_color;
		int m_width;
	};

	const segment_t segments[ ] = {
		{ watermark_brand( ), accent, -1 },
		{ { }, 0, 12 },
		{ GET_VARIABLE( g_variables.m_watermark_clarity_user, std::string ), IM_COL32( 255, 255, 255, 150 ), -1 },
		{ { }, 0, 12 },
		{ fps_text, IM_COL32( 255, 255, 255, 255 ), static_cast< int >( slot_width ) },
		{ "fps", IM_COL32( 255, 255, 255, 150 ), -1 },
	};

	const auto segment_width = [ & ]( const segment_t& segment ) {
		return segment.m_width == -1 ? text_size( font, segment.m_text ).first : segment.m_width;
	};

	int text_width = 0;
	for ( const auto& segment : segments )
		text_width += segment_width( segment );

	constexpr int font_h = 10;
	const int w = text_width + 10 * 2, h = font_h + 7 * 2;
	const int x = g_ctx.m_width - 7 - w, y = 7;

	const auto draw_list = ImGui::GetForegroundDrawList( );
	const auto block     = g_render.begin_stretch_block( draw_list );

	const auto rect = [ & ]( const int grow ) {
		return std::pair{ ImVec2( static_cast< float >( x - grow ), static_cast< float >( y - grow ) ),
			              ImVec2( static_cast< float >( x + w + grow ), static_cast< float >( y + h + grow ) ) };
	};

	const auto [ fill_min, fill_max ] = rect( 3 );
	draw_list->AddRectFilled( fill_min, fill_max, IM_COL32( 25, 25, 25, 255 ), 5.f );

	n_misc::g_watermark_box = ImVec4( fill_min.x, fill_min.y, fill_max.x, fill_max.y );

	{
		const auto [ icon_w, icon_h ] = text_size( icon_font, "A" );

		draw_list->PushClipRect( fill_min, fill_max, true );
		draw_list->AddText( icon_font, icon_font->FontSize,
		                    ImVec2( static_cast< float >( x + 15 - icon_w / 2 ), static_cast< float >( y + h / 2 - 1 - icon_h / 2 ) ),
		                    ( accent & ~IM_COL32_A_MASK ) | ( 35u << IM_COL32_A_SHIFT ), "A" );
		draw_list->PopClipRect( );
	}

	const ImU32 rings[ ] = { IM_COL32( 0, 0, 0, 255 ), IM_COL32( 50, 50, 50, 255 ), IM_COL32( 0, 0, 0, 255 ) };
	for ( int grow = 0; grow < 3; ++grow ) {
		const auto [ ring_min, ring_max ] = rect( grow );
		draw_list->AddRect( ring_min, ring_max, rings[ grow ], 5.f );
	}

	int       cursor = x + 10;
	const int mid    = y + h / 2;
	for ( const auto& segment : segments ) {
		if ( !segment.m_text.empty( ) ) {
			const float ty     = static_cast< float >( mid - text_size( font, segment.m_text ).second / 2 );
			const float a      = static_cast< float >( ( segment.m_color >> IM_COL32_A_SHIFT ) & 0xFF ) / 255.f;
			const auto  pass_a = static_cast< ImU32 >( ( 1.f - std::sqrt( 1.f - a ) ) * 255.f + 0.5f );
			const ImU32 color  = ( segment.m_color & ~IM_COL32_A_MASK ) | ( pass_a << IM_COL32_A_SHIFT );
			for ( const float dx : { 0.f, 0.5f } )
				draw_list->AddText( font, font->FontSize, ImVec2( static_cast< float >( cursor ) + dx, ty ), color, segment.m_text.c_str( ) );
		} else {
			constexpr int half = font_h / 2;
			draw_list->AddLine( ImVec2( static_cast< float >( cursor + 6 ), static_cast< float >( mid - half ) ),
			                    ImVec2( static_cast< float >( cursor + 6 ), static_cast< float >( mid + half ) ), IM_COL32( 50, 50, 50, 255 ) );
		}
		cursor += segment_width( segment );
	}

	g_render.end_stretch_block( block );
}

