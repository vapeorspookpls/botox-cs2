// built + run by hud_styles_test.bat: celerity / velocity / murky / nonagon styles, real code on a WARP device
#include "hud_canvas.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <ctime>
#include <format>
#include <map>
#include <string>
#include <thread>
#include <utility>

#include "../ext/imgui/imgui.h"
#include "../ext/imgui/imgui_internal.h"
#include "../ext/imgui/imgui_freetype.h"
#include "../ext/imgui/imgui_impl_dx11.h"
#include "../ext/imgui/helpers/fonts.h"
#include "../ext/fonts/geist_semibold.h"
#include "../ext/fonts/velocity_inter_semibold.h"
#include <ft2build.h>
#include FT_FREETYPE_H

#define MESSAGE_INFO( ... ) ( void )0
#define MESSAGE_ERROR( ... ) ( void )0
namespace n_console { enum class log_level { WARNING }; }
struct console_stub_t {
	template< n_console::log_level > void print( const char* text ) { std::printf( "%s\n", text ); }
} g_console;

struct { float m_width = canvas::W, m_height = canvas::H; } g_ctx_screen;
#define g_ctx g_ctx_screen
#include "fx_cut.cpp"
#include "blur_cut.cpp"
#undef g_ctx

const ImFont* botox_dpi_twin( const ImFont*, const ImDrawList*, const char*, const char* ) { return nullptr; }
float botox_dpi_window_scale( const ImGuiWindow* ) { return 1.f; }
void botox_dbg_log( const char*, ... ) { }
class c_color {
public:
	ImVec4 get_vec4( float ) const;
};
ImVec4 c_color::get_vec4( float ) const { return { }; }

using IDirect3DTexture9 = ID3D11ShaderResourceView;
enum e_flow { FLOW_OUTGOING };

/* variables by name hash, default constructed until set */
template< class T > T& variable( const std::uint32_t id ) { static std::map< std::uint32_t, T > store; return store[ id ]; }
#define GET_VARIABLE( id, T ) variable< T >( id )
struct {
	std::uint32_t m_watermark_clarity_user = 1, m_spectators_list_show_target = 2, m_spectators_list_always_show = 3, m_spectators_list_x = 4, m_spectators_list_y = 5,
	              m_watermark_celerity_flags = 6, m_watermark_velocity_flags = 7, m_watermark_murky_flags = 8, m_watermark_nonagon_flags = 9, m_watermark_celerity_x = 10,
	              m_watermark_celerity_y = 11, m_watermark_nonagon_x = 12, m_watermark_nonagon_y = 13, m_spectators_list_free_pos = 14, m_spectators_velocity_avatars = 15;
} g_variables;

namespace e_font_names
{
	enum : int { font_name_celerity_geist_17, font_name_velocity_inter_15, font_name_nonagon_verdana_15, font_name_tahoma_12, font_name_havoc_tahoma_13, font_name_max };
}
enum class e_glyph_tier { glyph_tier_basic, glyph_tier_full };
#define glyph_tier_basic glyph_tier_basic
void merge_extended_glyphs( ImFontAtlas*, float, unsigned, e_glyph_tier ) { }

namespace n_hud_shim
{
	std::string map_name = "de_mirage";
	ID3D11Device* device( ) { return canvas::dev.Get( ); }
	bool create_texture( const int w, const int h, bool, const void* pixels, const int pitch, ID3D11Texture2D** t, ID3D11ShaderResourceView** v )
	{
		const D3D11_TEXTURE2D_DESC d{ static_cast< UINT >( w ), static_cast< UINT >( h ), 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE };
		const D3D11_SUBRESOURCE_DATA s{ pixels, static_cast< UINT >( pitch ) };
		return SUCCEEDED( device( )->CreateTexture2D( &d, &s, t ) ) && SUCCEEDED( device( )->CreateShaderResourceView( *t, nullptr, v ) );
	}
}

struct vec_t { float length_2d( ) const { return 250.f; } };
struct entity_t { bool is_alive( ) const { return true; } vec_t get_velocity( ) const { return { }; } } local_entity;
struct channel_t { float get_latency( int ) const { return 0.042f; } } channel;
struct engine_t { bool is_in_game( ) const { return true; } channel_t* get_net_channel_info( ) const { return &channel; } } engine;
struct globals_t { float m_interval_per_tick = 1.f / 64.f; } globals;
struct { engine_t* m_engine_client = &engine; globals_t* m_global_vars_base = &globals; } g_interfaces;
struct { entity_t* m_local = &local_entity; float m_width = canvas::W, m_height = canvas::H; bool m_display_stable = true; } g_ctx;
struct { bool m_opened = false; } g_menu;
struct { int get_average_fps( const ImGuiIO& ) const { return 250; } } g_utilities;
struct render_stub_t {
	ImFont* m_fonts[ e_font_names::font_name_max ]{ };
	float m_dpi_panel_scale = 1.f;
	ImVec2 m_mouse{ };
	int begin_stretch_block( ImDrawList* ) const { return 0; }
	void end_stretch_block( int ) const { }
	ImVec2 screen_mouse( ) const { return m_mouse; }
	ImVec2 dpi_panel_pos( const ImVec2 p, ImVec2 ) const { return p; }
	ImVec2 dpi_panel_layout_pos( const ImVec2 p, ImVec2 ) const { return p; }
} g_render;

namespace n_misc
{
	struct spectator_entry_t {
		std::string m_name, m_target_name;
		int m_index = 1, m_team = 2;
		bool m_fake_player = false;
	};
	std::string brand;
	std::string watermark_brand( ) { return brand; }
	ImVec4 g_watermark_box{ };
	struct impl_t {
		void collect_spectators( std::vector< spectator_entry_t >& out ) { out = { { "Alice", "You" }, { "bobby long name", "You" }, { "Zed", "You" } }; }
		void draw_watermark_celerity( );
		void draw_watermark_velocity( );
		void draw_watermark_murky( );
		void draw_watermark_nonagon( );
		void draw_spectator_list_celerity( );
		void draw_spectator_list_velocity( );
		void draw_spectator_list_murky( );
	};
}
IDirect3DTexture9* spectator_avatar_texture( int, int, bool ) { return nullptr; }

#include "styles_cut.inc"
#include "advances_cut.inc"

int main( const int argc, char** argv )
{
	using canvas::check;
	const std::string dir = argc > 1 ? std::string( argv[ 1 ] ) + "/" : "";
	canvas::init( );

	ImGui::CreateContext( );
	ImGuiIO& io    = ImGui::GetIO( );
	io.IniFilename = nullptr;
	io.DisplaySize = ImVec2( canvas::W, canvas::H );
	io.DeltaTime   = 1.f / 250.f;
	ImGui_ImplDX11_Init( canvas::dev.Get( ), canvas::ctx.Get( ) );

	ImFontAtlas* const atlas = io.Fonts;
	ImFont** const fonts     = g_render.m_fonts;
	atlas->TexDesiredWidth   = 2048;
	{
#include "donor_font_cut.inc"
#include "fonts_cut.inc"
		ImFontConfig mono;
		mono.FontBuilderFlags = ImGuiFreeTypeBuilderFlags_Monochrome | ImGuiFreeTypeBuilderFlags_MonoHinting;
		fonts[ e_font_names::font_name_tahoma_12 ]       = atlas->AddFontFromMemoryCompressedTTF( tahoma_compressed_data, tahoma_compressed_size, 12.f, &mono );
		fonts[ e_font_names::font_name_havoc_tahoma_13 ] = atlas->AddFontFromMemoryCompressedTTF( tahoma_compressed_data, tahoma_compressed_size, 13.f, &mono );
	}
	check( ImGuiFreeType::BuildFontAtlas( atlas, 0 ), "font bake" );
	fractional_advances( fonts[ e_font_names::font_name_celerity_geist_17 ], geist_semibold, sizeof( geist_semibold ) );
	for ( int i = 0; i < e_font_names::font_name_max; i++ )
		check( fonts[ i ] && fonts[ i ]->FindGlyphNoFallback( 'A' ), "font has glyphs" );
	for ( const ImWchar c : { 0xe0e3, 0xf1eb, 0xf017 } )
		check( fonts[ e_font_names::font_name_celerity_geist_17 ]->FindGlyphNoFallback( c ), "celerity icon" );

	GET_VARIABLE( g_variables.m_watermark_clarity_user, std::string ) = "developer";
	GET_VARIABLE( g_variables.m_watermark_celerity_flags, int )       = 84;
	GET_VARIABLE( g_variables.m_watermark_velocity_flags, int )       = 127;
	GET_VARIABLE( g_variables.m_watermark_nonagon_flags, int )        = 68;
	for ( const auto id : { g_variables.m_watermark_celerity_x, g_variables.m_watermark_celerity_y, g_variables.m_watermark_nonagon_x, g_variables.m_watermark_nonagon_y } )
		GET_VARIABLE( id, int ) = -1;
	GET_VARIABLE( g_variables.m_spectators_list_x, int ) = 30;
	GET_VARIABLE( g_variables.m_spectators_list_y, int ) = 166; /* celerity donor slot: ( 420 - 88 ) / 2 */

	n_misc::impl_t misc;
	const auto frames = [ & ]( const int count, auto&& draw ) {
		for ( int i = 0; i < count; i++ ) {
			ImGui_ImplDX11_NewFrame( );
			ImGui::NewFrame( );
			draw( );
			ImGui::Render( );
			canvas::begin( );
			ImGui_ImplDX11_RenderDrawData( ImGui::GetDrawData( ) );
		}
	};

	const auto back = canvas::backdrop( );
	const auto shot = [ & ]( const char* name, const char* brand, auto&& draw ) {
		n_misc::brand = brand;
		frames( 700, draw );
		const auto image = canvas::save( ( dir + name + ".raw" ).c_str( ) );
		check( image != back, name );
		return image;
	};

	frames( 1, [ & ] { misc.draw_watermark_velocity( ); } ); /* shader compile is async */
	while ( !n_fx::pixel_shader( k_kawase_down_shader ) || !n_fx::pixel_shader( k_kawase_up_shader ) || !n_fx::pixel_shader( k_panel_shader ) )
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );

	shot( "mine_velocity", "velocity.cat", [ & ] { misc.draw_watermark_velocity( ); misc.draw_spectator_list_velocity( ); } );
	shot( "mine_celerity", "celerity", [ & ] { misc.draw_watermark_celerity( ); misc.draw_spectator_list_celerity( ); } );
	GET_VARIABLE( g_variables.m_spectators_list_show_target, bool ) = true;
	shot( "mine_murky", "murky", [ & ] { misc.draw_watermark_murky( ); misc.draw_spectator_list_murky( ); } );
	shot( "mine_nonagon", "Nonagon infinity", [ & ] { misc.draw_watermark_nonagon( ); } );

	/* blur only: tiles gone inside, untouched outside */
	const auto blurred = shot( "blur_only", "", [ & ] { screen_blur_panel( ImGui::GetForegroundDrawList( ), ImVec2( 300.f, 100.f ), ImVec2( 600.f, 300.f ), 18.f ); } );
	const auto px      = []( const auto& image, const int x, const int y ) { return static_cast< int >( image[ ( y * canvas::W + x ) * 4 ] ); };
	check( std::abs( px( back, 450, 200 ) - px( back, 462, 200 ) ) > 60 && std::abs( px( blurred, 450, 200 ) - px( blurred, 462, 200 ) ) < 40, "backdrop blurred inside" );
	check( px( blurred, 301, 101 ) == px( back, 301, 101 ) && px( blurred, 290, 200 ) == px( back, 290, 200 ), "outside + round corner untouched" );

	/* drag: grabs its own panel only, saves, reset slot = -1 */
	g_menu.m_opened          = true;
	const ImVec4 box         = ( frames( 1, [ & ] { misc.draw_watermark_nonagon( ); } ), n_misc::g_watermark_box );
	io.MouseDown[ 0 ]        = true;
	g_render.m_mouse         = ImVec2( box.x + 5.f, box.y + 5.f );
	const auto both          = [ & ] { misc.draw_watermark_nonagon( ); misc.draw_spectator_list_celerity( ); };
	frames( 2, both );
	g_render.m_mouse = ImVec2( 105.f, 205.f ); /* over the spectator panel too */
	frames( 2, both );
	check( GET_VARIABLE( g_variables.m_watermark_nonagon_x, int ) == 100 && GET_VARIABLE( g_variables.m_watermark_nonagon_y, int ) == 200, "watermark dragged" );
	check( GET_VARIABLE( g_variables.m_spectators_list_x, int ) == 30 && GET_VARIABLE( g_variables.m_spectators_list_y, int ) == 166, "spectator list stayed" );
	g_render.m_mouse = ImVec2( -50.f, -50.f );
	frames( 2, both );
	check( GET_VARIABLE( g_variables.m_watermark_nonagon_x, int ) == 0 && GET_VARIABLE( g_variables.m_watermark_nonagon_y, int ) == 0, "drag clamped to the screen" );

	std::puts( "all passed" );
	return 0;
}
