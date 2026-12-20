#define NOMINMAX
#include "render.h"

#include "../../ext/fonts/mc_font_ttf.h"
#include "../../ext/fonts/primordial_roboto.h"
#include "../../ext/fonts/spectator_fonts.h"
#include "../../ext/imgui/helpers/fonts.h"
#include "../../ext/imgui/imgui.h"
#include "../../ext/imgui/imgui_freetype.h"
#include "../../ext/imgui/imgui_impl_dx11.h"
#include "../../ext/imgui/imgui_impl_win32.h"
#include "../../ext/imgui/imgui_internal.h"
#include "../menu/menu.h"
#include "../menu/menu_deps.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <d3d11.h>
#include <format>
#include <thread>
#include <unordered_set>
#include <utility>

#include <ft2build.h>
#include FT_FREETYPE_H

extern char g_ft_build_fail[ 160 ];

void botox_dbg_log( const char* fmt, ... )
{
	if ( !GET_VARIABLE( g_variables.m_debug_log, bool ) )
		return;

	char line[ 512 ];
	va_list args;
	va_start( args, fmt );
	vsnprintf( line, sizeof( line ), fmt, args );
	va_end( args );
	g_console.print( line );
}

struct font_set_t {
	ImFontAtlas* m_atlas = nullptr;
	ImFont* m_fonts[ e_font_names::font_name_max ]{ };
	ImFont* m_custom_fonts[ e_custom_font_names::custom_font_name_max ]{ };
	int m_custom_text_flags[ e_custom_font_names::custom_font_name_max ]{ };
	ImFont* m_custom_outline[ e_custom_font_names::custom_font_name_max ]{ };
	float m_build_ms = 0.f;
};

/* dpi twins: main atlas fonts that drew on a dpi scaled list, re-rasterized at size x scale (antialiased) in a
   side atlas. imgui_draw RenderText takes glyph quads from the twin (botox_dpi_twin), layout from the base */
constexpr int k_dpi_twin_max = 16;

struct dpi_font_request_t {
	float m_scale = 1.f;
	int m_count   = 0;
	const ImFont* m_bases[ k_dpi_twin_max ]{ };

	bool operator==( const dpi_font_request_t& ) const = default;
};

struct dpi_font_set_t {
	ImFontAtlas* m_atlas = nullptr;
	float m_scale        = 1.f;
	int m_count          = 0;
	const ImFont* m_bases[ k_dpi_twin_max ]{ };
	ImFont* m_fonts[ k_dpi_twin_max ]{ };
	float m_build_ms = 0.f;
};

/* render thread, except the pending hand-off. wanted = every base seen on a scaled list at m_scale */
static std::atomic< dpi_font_set_t* > g_pending_dpi_fonts{ nullptr };
static dpi_font_set_t* g_dpi_fonts = nullptr;
static dpi_font_request_t g_dpi_wanted{ }, g_dpi_seen{ }, g_dpi_baked{ };
static std::chrono::steady_clock::time_point g_dpi_changed{ };

/* bg / fg lists inside an open panel stretch block this frame (dpi scaled when "dpi scale panels" is on) */
static std::vector< const ImDrawList* > g_open_panel_lists{ };

/* a menu popup ghost list ( menu.cpp ) can still bind a dropped twin texture: release it only after the ghost fade is surely over */
struct retired_texture_t {
	ID3D11ShaderResourceView* m_view;
	std::chrono::steady_clock::time_point m_at;
	unsigned int m_frame;
};
static std::vector< retired_texture_t > g_retired_dpi_textures{ };
static unsigned int g_render_frame = 0;

static void release_retired_dpi_textures( const bool all )
{
	const auto now = std::chrono::steady_clock::now( );

	std::erase_if( g_retired_dpi_textures, [ & ]( const retired_texture_t& retired ) {
		if ( !all && ( now - retired.m_at < std::chrono::seconds( 2 ) || g_render_frame - retired.m_frame < 8u ) )
			return false;

		retired.m_view->Release( );
		return true;
	} );
}

/* TexID set = uploaded = render thread only ( worker discards never got a texture ) */
static void discard_dpi_set( dpi_font_set_t* set )
{
	if ( !set )
		return;

	if ( set->m_atlas && set->m_atlas->TexID )
		g_retired_dpi_textures.push_back( { static_cast< ID3D11ShaderResourceView* >( set->m_atlas->TexID ), std::chrono::steady_clock::now( ), g_render_frame } );

	IM_DELETE( set->m_atlas );
	delete set;
}

namespace
{

	constexpr ImWchar k_latin_ext_ranges[] = {
		0x0020, 0x024F,
		0x0250, 0x02AF,
		0x02B0, 0x02FF,
		0x0300, 0x036F,
		0x0370, 0x03FF,
		0x0400, 0x04FF,
		0x0500, 0x052F,
		0x1E00, 0x1EFF,
		0x1F00, 0x1FFF,
		0,
	};

	constexpr ImWchar k_symbol_ranges[] = {
		0x2000, 0x206F,
		0x2070, 0x209F,
		0x20A0, 0x20CF,
		0x2100, 0x214F,
		0x2150, 0x218F,
		0x2190, 0x21FF,
		0x2200, 0x22FF,
		0x2300, 0x23FF,
		0x2460, 0x24FF,
		0x2500, 0x257F,
		0x2580, 0x259F,
		0x25A0, 0x25FF,
		0x2600, 0x26FF,
		0x2700, 0x27BF,
		0x2B00, 0x2BFF,
		0,
	};

	constexpr ImWchar k_rtl_ranges[] = {
		0x0590, 0x05FF,
		0x0600, 0x06FF,
		0x0750, 0x077F,
		0xFB00, 0xFB4F,
		0xFB50, 0xFDFF,
		0xFE70, 0xFEFF,
		0,
	};

	constexpr ImWchar k_thai_ranges[] = {
		0x0E00, 0x0E7F,
		0,
	};

	constexpr ImWchar k_indic_ranges[] = {
		0x0900, 0x097F,
		0x0980, 0x09FF,
		0x0A00, 0x0A7F,
		0x0A80, 0x0AFF,
		0x0B00, 0x0B7F,
		0x0C00, 0x0C7F,
		0x0D00, 0x0D7F,
		0,
	};

	constexpr ImWchar k_georgian_ranges[] = {
		0x10A0, 0x10FF,
		0x2D00, 0x2D2F,
		0,
	};

	constexpr ImWchar k_latin_more_ranges[] = {
		0x1D00, 0x1DBF,
		0x1DC0, 0x1DFF,
		0x2C60, 0x2C7F,
		0xA4D0, 0xA4FF,
		0xA720, 0xA7FF,
		0,
	};

	constexpr ImWchar k_symbol_more_ranges[] = {
		0x20D0,  0x20FF,
		0x2400,  0x245F,
		0x27C0,  0x27FF,
		0x2900,  0x2AFF,
		0x2E00,  0x2E7F,
		0x1D100, 0x1D1FF,
		0x1D400, 0x1D7FF,
		0,
	};

	constexpr ImWchar k_cjk_more_ranges[] = {
		0x2E80, 0x2FDF,
		0xFE50, 0xFE6F,
		0,
	};

	constexpr ImWchar k_yi_ranges[] = {
		0xA000, 0xA4CF,
		0,
	};

	constexpr ImWchar k_syllabics_ranges[] = {
		0x1400, 0x167F,
		0x18B0, 0x18FF,
		0,
	};

	constexpr ImWchar k_glagolitic_ranges[] = {
		0x2C00, 0x2C5F,
		0,
	};

	/* FontData of every disk font: never erased, configs ( dpi bakes copy them ) point at these. build workers only, one at a time */
	std::unordered_set< std::string > g_font_paths{ };

	/* freetype reads the file in 16 kb pages while the atlas builds ( ImGuiFreeTypeBuilderFlags_File ): a cjk .ttc is never one
	   13-19 mb block, the hole a 16 mb tier0 / panorama alloc needs ( OOM 11-20 at a font reload ). unreadable = skipped */
	ImFont* add_system_font( ImFontAtlas* atlas, const std::string& path, const float size, ImFontConfig config, const ImWchar* ranges = nullptr )
	{
		const HANDLE file = CreateFileA( path.c_str( ), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr );
		if ( file == INVALID_HANDLE_VALUE )
			return nullptr;

		LARGE_INTEGER bytes{ };
		const bool readable = GetFileSizeEx( file, &bytes ) && bytes.QuadPart > 0 && bytes.QuadPart < 0x7fffffff;
		CloseHandle( file );
		if ( !readable )
			return nullptr;

		config.FontDataOwnedByAtlas = false;
		config.FontBuilderFlags |= ImGuiFreeTypeBuilderFlags_File;

		return atlas->AddFontFromMemoryTTF( const_cast< char* >( g_font_paths.insert( path ).first->c_str( ) ), static_cast< int >( bytes.QuadPart ), size,
		                                    &config, ranges );
	}

	bool merge_font( ImFontAtlas* atlas, const char* const* candidate_paths, const float size, const unsigned int builder_flags,
	                 const ImWchar* ranges )
	{
		ImFontConfig font_config     = { };
		font_config.MergeMode        = true;
		font_config.FontBuilderFlags = builder_flags;

		for ( int i = 0; candidate_paths[ i ]; ++i )
			if ( add_system_font( atlas, candidate_paths[ i ], size, font_config, ranges ) )
				return true;

		return false;
	}

	std::string system_font_path( const char* file_name )
	{
		static const std::string windows = [ ] {
			char directory[ MAX_PATH ]{ };
			return std::string( GetWindowsDirectoryA( directory, MAX_PATH ) ? directory : "C:\\Windows" );
		}( );
		return std::vformat( "{}\\Fonts\\{}", std::make_format_args( windows, file_name ) );
	}

	struct font_request_t {
		std::vector< bool > m_indicator_flags, m_esp_flags, m_net_graph_flags;
		font_setting_t m_indicator, m_esp, m_net_graph;

		bool operator==( const font_request_t& ) const = default;
	};

	/* request of the last started main build, {} after a failed one so the next ask retries */
	font_request_t g_font_started{ };

	font_request_t current_font_request( )
	{
		return { GET_VARIABLE( g_variables.m_indicator_font_flags, std::vector< bool > ),
		         GET_VARIABLE( g_variables.m_esp_font_flags, std::vector< bool > ),
		         GET_VARIABLE( g_variables.m_net_graph_font_flags, std::vector< bool > ),
		         GET_VARIABLE( g_variables.m_indicator_font_settings, font_setting_t ),
		         GET_VARIABLE( g_variables.m_esp_font_settings, font_setting_t ),
		         GET_VARIABLE( g_variables.m_net_graph_font_settings, font_setting_t ) };
	}

	/* a set that never got installed (unload, or a newer build replaced it) */
	void discard_font_set( font_set_t* set )
	{
		if ( !set )
			return;

		IM_DELETE( set->m_atlas );
		delete set;
	}
}

static float widest_digit_em( const std::string& path )
{
	FT_Library library = nullptr;
	if ( FT_Init_FreeType( &library ) )
		return 0.f;

	float em     = 0.f;
	FT_Face face = nullptr;
	if ( !ImGuiFreeType::OpenFileFace( library, path.c_str( ), 0, reinterpret_cast< void** >( &face ) ) ) {
		if ( face->units_per_EM )
			for ( char c = '0'; c <= '9'; ++c )
				if ( !FT_Load_Char( face, c, FT_LOAD_NO_SCALE ) )
					em = std::max( em, static_cast< float >( face->glyph->advance.x ) / face->units_per_EM );

		FT_Done_Face( face );
	}

	FT_Done_FreeType( library );
	return em;
}

static void add_font_flags( const std::vector< bool >& font_flags, ImFontConfig& font_config, const std::string& path, const float size )
{
	if ( font_flags.size( ) < e_font_flags::font_flag_max )
		return;

	if ( font_flags[ e_font_flags::font_flag_no_antialias ] )
		font_config.FontBuilderFlags |= ImGuiFreeTypeBuilderFlags_Monochrome | ImGuiFreeTypeBuilderFlags_MonoHinting;

	const bool bold = font_flags[ e_font_flags::font_flag_bold ];
	if ( bold )
		font_config.FontBuilderFlags |= ImGuiFreeTypeBuilderFlags_Bold;

	/* imgui centres each glyph in the fixed cell; PixelSnapH floors that shift to whole px (half px = blurry glyphs).
	   synthetic bold widens each glyph by ~size / 24 */
	if ( font_flags[ e_font_flags::font_flag_monospace ] )
		if ( const float em = widest_digit_em( path ); em > 0.f ) {
			font_config.GlyphMinAdvanceX = font_config.GlyphMaxAdvanceX = std::round( em * size + ( bold ? size / 24.f : 0.f ) );
			font_config.PixelSnapH                                       = true;
		}
}

/* dropshadow / outline = draw time looks, text( ) reads them per font */
static int font_text_flags( const std::vector< bool >& font_flags )
{
	if ( font_flags.size( ) < e_font_flags::font_flag_max )
		return e_text_flags::text_flag_none;

	return ( font_flags[ e_font_flags::font_flag_dropshadow ] ? e_text_flags::text_flag_dropshadow : 0 ) |
	       ( font_flags[ e_font_flags::font_flag_outline ] ? e_text_flags::text_flag_outline : 0 );
}

/* lean build = every full tier font at basic glyphs ( no cjk / thai / indic ... merges ): the full atlas is one ~33 mb block, a
   fragmented 32 bit process ( injected mid server, a stream hook loaded: largest free 28 mb, log 11-17 ) has none, and a failed
   build kept the boot set = one 11 px face for every font. build worker only */
static bool s_font_lean = false;

/* device texture cap, from the feature level at init. the 4096 wide main atlas is ~8500 tall: a card capped at 8192
   refused it every try = old atlas kept = every glyph a solid box */
static std::atomic< int > s_tex_max_w{ D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION }, s_tex_max_h{ D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION };

/* merge system fallback fonts into the last added font so non-ascii names render, not '?'. call right
   after the owning AddFont*; size + builder_flags must match the base font. */
static void merge_extended_glyphs( ImFontAtlas* atlas, const float size, const unsigned int builder_flags, e_glyph_tier tier )
{
	if ( s_font_lean )
		tier = e_glyph_tier::glyph_tier_basic;

	if ( size <= 0.f )
		return;

	{
		const std::string bold = system_font_path( "segoeuib.ttf" ), regular = system_font_path( "segoeui.ttf" ),
		                  verdana = system_font_path( "verdana.ttf" ), tahoma = system_font_path( "tahoma.ttf" );
		const char* candidates[] = { bold.c_str( ), regular.c_str( ), verdana.c_str( ), tahoma.c_str( ), nullptr };

		merge_font( atlas, candidates, size, builder_flags, k_latin_ext_ranges );
	}

	{
		const std::string symbol = system_font_path( "seguisym.ttf" ), arial = system_font_path( "arial.ttf" );
		const char* candidates[] = { symbol.c_str( ), arial.c_str( ), nullptr };

		merge_font( atlas, candidates, size, builder_flags, k_symbol_ranges );
	}

	if ( tier != e_glyph_tier::glyph_tier_full )
		return;

	{
		const std::string arial = system_font_path( "arial.ttf" ), tahoma = system_font_path( "tahoma.ttf" );
		const char* candidates[] = { arial.c_str( ), tahoma.c_str( ), nullptr };

		merge_font( atlas, candidates,size, builder_flags, k_rtl_ranges );
	}

	{
		const std::string leelawadee = system_font_path( "leelawui.ttf" ), tahoma = system_font_path( "tahoma.ttf" );
		const char* candidates[] = { leelawadee.c_str( ), tahoma.c_str( ), nullptr };

		merge_font( atlas, candidates,size, builder_flags, k_thai_ranges );
	}

	{
		const std::string nirmala_ttc = system_font_path( "Nirmala.ttc" ), nirmala = system_font_path( "Nirmala.ttf" );
		const char* candidates[] = { nirmala_ttc.c_str( ), nirmala.c_str( ), nullptr };

		merge_font( atlas, candidates,size, builder_flags, k_indic_ranges );
	}

	{
		const std::string sylfaen = system_font_path( "sylfaen.ttf" );
		const char* candidates[] = { sylfaen.c_str( ), nullptr };

		merge_font( atlas, candidates, size, builder_flags, k_georgian_ranges );
	}

	{
		const std::string meiryo = system_font_path( "meiryo.ttc" ), yu_gothic = system_font_path( "YuGothM.ttc" ),
		                  ms_yahei = system_font_path( "msyh.ttc" );
		const char* candidates[] = { meiryo.c_str( ), yu_gothic.c_str( ), ms_yahei.c_str( ), nullptr };

		merge_font( atlas, candidates,size, builder_flags, atlas->GetGlyphRangesJapanese( ) );
	}

	{
		const std::string ms_yahei = system_font_path( "msyh.ttc" ), simsun = system_font_path( "simsun.ttc" );
		const char* candidates[] = { ms_yahei.c_str( ), simsun.c_str( ), nullptr };

		merge_font( atlas, candidates,size, builder_flags, atlas->GetGlyphRangesChineseSimplifiedCommon( ) );
	}

	{
		const std::string bold = system_font_path( "segoeuib.ttf" ), regular = system_font_path( "segoeui.ttf" ),
		                  arial = system_font_path( "arial.ttf" );
		const char* candidates[] = { bold.c_str( ), regular.c_str( ), arial.c_str( ), nullptr };

		merge_font( atlas, candidates, size, builder_flags, k_latin_more_ranges );
	}

	{
		const std::string symbol = system_font_path( "seguisym.ttf" ), cambria = system_font_path( "cambria.ttc" );
		const char* candidates[] = { symbol.c_str( ), cambria.c_str( ), nullptr };

		merge_font( atlas, candidates, size, builder_flags, k_symbol_more_ranges );
	}

	{
		const std::string yu_gothic = system_font_path( "YuGothM.ttc" ), ms_yahei = system_font_path( "msyh.ttc" );
		const char* candidates[] = { yu_gothic.c_str( ), ms_yahei.c_str( ), nullptr };

		merge_font( atlas, candidates, size, builder_flags, k_cjk_more_ranges );
	}

	{
		const std::string yi = system_font_path( "msyi.ttf" );
		const char* candidates[] = { yi.c_str( ), nullptr };

		merge_font( atlas, candidates, size, builder_flags, k_yi_ranges );
	}

	{
		const std::string gadugi = system_font_path( "gadugi.ttf" );
		const char* candidates[] = { gadugi.c_str( ), nullptr };

		merge_font( atlas, candidates, size, builder_flags, k_syllabics_ranges );
	}

	{
		const std::string historic = system_font_path( "seguihis.ttf" );
		const char* candidates[] = { historic.c_str( ), nullptr };

		merge_font( atlas, candidates, size, builder_flags, k_glagolitic_ranges );
	}
}

/* aventum.dll text object ( ctor +0x2b3c0 stores size = 6 * 2 ) draws every gui string at 12 px from its 14 px atlas font:
   bake that scale into the glyph quads + metrics so every FontSize / CalcTextSize caller matches. once per fresh atlas */
static void draw_at_size( ImFont* font, const float size )
{
	if ( !font || font->FontSize <= 0.f || font->FontSize == size )
		return;

	const float k = size / font->FontSize;
	for ( ImFontGlyph& glyph : font->Glyphs ) {
		glyph.X0 *= k;
		glyph.Y0 *= k;
		glyph.X1 *= k;
		glyph.Y1 *= k;
		glyph.AdvanceX *= k;
	}

	font->FontSize = size;
	font->Ascent *= k;
	font->Descent *= k;
	font->BuildLookupTable( );
}

/* celerity bakes with stb_truetype: advances stay fractional, the freetype builder rounds them up */
static void fractional_advances( ImFont* font, const unsigned char* data, const int size )
{
	FT_Library library = nullptr;
	if ( !font || FT_Init_FreeType( &library ) )
		return;

	FT_Face face = nullptr;
	if ( !FT_New_Memory_Face( library, data, size, 0, &face ) ) {
		const float scale = font->FontSize / static_cast< float >( face->ascender - face->descender );

		for ( ImFontGlyph& glyph : font->Glyphs ) {
			const unsigned int c = glyph.Codepoint;
			if ( c < 0x20 || ( c > 0xff && c < 0x400 ) || c > 0x52f )
				continue;
			if ( const FT_UInt index = FT_Get_Char_Index( face, c ); index && !FT_Load_Glyph( face, index, FT_LOAD_NO_SCALE ) )
				glyph.AdvanceX = static_cast< float >( face->glyph->advance.x ) * scale;
		}

		font->BuildLookupTable( );
		FT_Done_Face( face );
	}

	FT_Done_FreeType( library );
}

static bool build_fonts( font_set_t& set, const font_request_t& request )
{
	ImFontAtlas* const atlas = set.m_atlas = IM_NEW( ImFontAtlas )( );
	ImFont** const fonts     = set.m_fonts;

	/* merged blocks make the atlas wide: cap it so the driver never refuses the texture, no pow2 height. card under 16384 tall
	   = go as wide as it allows ( 8192 halves the height ) */
	const int max_w = s_tex_max_w.load( ), max_h = s_tex_max_h.load( );
	atlas->TexDesiredWidth = max_w > 0 && max_h > 0 && max_h < 16384 ? std::min( max_w, 8192 ) : 4096;
	atlas->Flags |= ImFontAtlasFlags_NoPowerOfTwoHeight;

	ImFontConfig verdana_font_config = { };
	verdana_font_config.FontBuilderFlags =
		ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Monochrome | ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_MonoHinting;

	fonts[ e_font_names::font_name_verdana_11 ] =
		atlas->AddFontFromMemoryCompressedTTF( verdana_compressed_data, verdana_compressed_size, 11.f, &verdana_font_config );
	merge_extended_glyphs( atlas,11.f, verdana_font_config.FontBuilderFlags, e_glyph_tier::glyph_tier_full );

	fonts[ e_font_names::font_name_verdana_bd_11 ] =
		atlas->AddFontFromMemoryCompressedTTF( verdana_bold_compressed_data, verdana_bold_compressed_size, 11.f, &verdana_font_config );
	merge_extended_glyphs( atlas,11.f, verdana_font_config.FontBuilderFlags, e_glyph_tier::glyph_tier_full );

	fonts[ e_font_names::font_name_indicator_29 ] =
		atlas->AddFontFromMemoryCompressedTTF( verdana_bold_compressed_data, verdana_bold_compressed_size, 29.f );
	merge_extended_glyphs( atlas,29.f, 0, e_glyph_tier::glyph_tier_basic );

	ImFontConfig tahoma_font_config = { };
	tahoma_font_config.FontBuilderFlags =
		ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Monochrome | ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_MonoHinting;

	fonts[ e_font_names::font_name_tahoma_12 ] =
		atlas->AddFontFromMemoryCompressedTTF( tahoma_compressed_data, tahoma_compressed_size, 12.f, &tahoma_font_config );
	merge_extended_glyphs( atlas,12.f, tahoma_font_config.FontBuilderFlags, e_glyph_tier::glyph_tier_full );

	fonts[ e_font_names::font_name_tahoma_bd_12 ] =
		atlas->AddFontFromMemoryCompressedTTF( tahoma_bold_compressed_data, tahoma_bold_compressed_size, 12.f, &tahoma_font_config );
	merge_extended_glyphs( atlas,12.f, tahoma_font_config.FontBuilderFlags, e_glyph_tier::glyph_tier_full );

	ImFontConfig chillware_font_config     = { };
	chillware_font_config.FontBuilderFlags = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_NoHinting;

	fonts[ e_font_names::font_name_chillware_13 ] =
		atlas->AddFontFromMemoryCompressedTTF( verdana_bold_compressed_data, verdana_bold_compressed_size, 13.f, &chillware_font_config );
	merge_extended_glyphs( atlas,13.f, chillware_font_config.FontBuilderFlags, e_glyph_tier::glyph_tier_full );

	const auto add_donor_font = [ & ]( const unsigned char* data, const int size, const float pixels, const unsigned int flags,
	                                   const bool merge = true ) -> ImFont* {
		ImFontConfig config         = { };
		config.FontDataOwnedByAtlas = false;
		config.PixelSnapH           = true;
		config.OversampleH          = 5;
		config.OversampleV          = 1;
		config.FontBuilderFlags     = flags;

		ImFont* const font = atlas->AddFontFromMemoryTTF( const_cast< unsigned char* >( data ), size, pixels, &config,
		                                                     atlas->GetGlyphRangesCyrillic( ) );
		if ( merge )
			merge_extended_glyphs( atlas,pixels, flags, e_glyph_tier::glyph_tier_full );

		return font;
	};

	fonts[ e_font_names::font_name_lobotomy_13 ] = add_donor_font( sf_pro_display_semibold, sizeof( sf_pro_display_semibold ), 13.f,
	                                                                 ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Bitmap );
	fonts[ e_font_names::font_name_lobotomy_bold_13 ] = add_donor_font( sf_pro_display_bold, sizeof( sf_pro_display_bold ), 13.f,
	                                                                      ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Bitmap, false );
	fonts[ e_font_names::font_name_kamibebra_13 ] =
		add_donor_font( rubik_regular, sizeof( rubik_regular ), 13.f, ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Bitmap );
	fonts[ e_font_names::font_name_kamibebra_bold_13 ] =
		add_donor_font( rubik_medium, sizeof( rubik_medium ), 13.f,
	                    ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Bitmap | ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_LightHinting );
	fonts[ e_font_names::font_name_kamibebra_22 ] =
		add_donor_font( rubik_regular, sizeof( rubik_regular ), 22.f, ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Bitmap, false );

	fonts[ e_font_names::font_name_cumhacck_35 ] =
		atlas->AddFontFromMemoryCompressedTTF( verdana_bold_compressed_data, verdana_bold_compressed_size, 35.f, &tahoma_font_config );

	fonts[ e_font_names::font_name_airplane_title ] = add_donor_font( montserrat_regular, sizeof( montserrat_regular ), 10.f, 0, false );

	ImFontConfig airplane_rows_config     = { };
	airplane_rows_config.FontBuilderFlags = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_MonoHinting;

	fonts[ e_font_names::font_name_airplane_rows ] =
		atlas->AddFontFromMemoryCompressedTTF( tahoma_bold_compressed_data, tahoma_bold_compressed_size, 11.f, &airplane_rows_config );
	merge_extended_glyphs( atlas, 11.f, airplane_rows_config.FontBuilderFlags, e_glyph_tier::glyph_tier_full );

	fonts[ e_font_names::font_name_clarity_icon_50 ] =
		add_donor_font( clarity_icon_font, sizeof( clarity_icon_font ), 50.f, ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_NoHinting, false );

	fonts[ e_font_names::font_name_clarity_inter_semibold_14 ] = add_donor_font( inter_semibold, sizeof( inter_semibold ), 14.f, 0, false );
	merge_extended_glyphs( atlas, 14.f, 0, e_glyph_tier::glyph_tier_basic );
	fonts[ e_font_names::font_name_clarity_inter_bold_15 ]     = add_donor_font( inter_bold, sizeof( inter_bold ), 15.f, 0, false );
	fonts[ e_font_names::font_name_clarity_inter_medium_15 ]   = add_donor_font( inter_medium, sizeof( inter_medium ), 15.f, 0 );

	fonts[ e_font_names::font_name_sunflower_30 ] = add_donor_font( sunflower_medium, sizeof( sunflower_medium ), 30.f, 0, false );
	merge_extended_glyphs( atlas, 30.f, 0, e_glyph_tier::glyph_tier_basic );

	fonts[ e_font_names::font_name_interwebz_calibri ] =
		add_system_font( atlas, system_font_path( "calibri.ttf" ).c_str( ), 16.f, tahoma_font_config );

	fonts[ e_font_names::font_name_havoc_tahoma_13 ] =
		atlas->AddFontFromMemoryCompressedTTF( tahoma_compressed_data, tahoma_compressed_size, 13.f, &tahoma_font_config );
	merge_extended_glyphs( atlas, 13.f, tahoma_font_config.FontBuilderFlags, e_glyph_tier::glyph_tier_full );

	{
		ImFontConfig evolve_config     = { };
		evolve_config.FontBuilderFlags = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_NoHinting;

		fonts[ e_font_names::font_name_evolve_16 ] = add_system_font( atlas, system_font_path( "segoeui.ttf" ).c_str( ), 16.f, evolve_config );
		if ( fonts[ e_font_names::font_name_evolve_16 ] )
			merge_extended_glyphs( atlas, 16.f, evolve_config.FontBuilderFlags, e_glyph_tier::glyph_tier_full );

		fonts[ e_font_names::font_name_evolve_bold_16 ] =
			add_system_font( atlas, system_font_path( "segoeuib.ttf" ).c_str( ), 16.f, evolve_config );
		if ( fonts[ e_font_names::font_name_evolve_bold_16 ] )
			merge_extended_glyphs( atlas, 16.f, evolve_config.FontBuilderFlags, e_glyph_tier::glyph_tier_basic );
	}

	{
		ImFontConfig legendware_config     = { };
		legendware_config.FontBuilderFlags = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_MonoHinting;

		fonts[ e_font_names::font_name_legendware_verdana_12 ] =
			atlas->AddFontFromMemoryCompressedTTF( verdana_compressed_data, verdana_compressed_size, 12.f, &legendware_config );
		merge_extended_glyphs( atlas, 12.f, legendware_config.FontBuilderFlags, e_glyph_tier::glyph_tier_basic );
	}

	fonts[ e_font_names::font_name_legendware_lucida_10 ] = add_system_font( atlas, system_font_path( "lucon.ttf" ).c_str( ), 10.f, tahoma_font_config );
	if ( fonts[ e_font_names::font_name_legendware_lucida_10 ] )
		merge_extended_glyphs( atlas, 10.f, tahoma_font_config.FontBuilderFlags, e_glyph_tier::glyph_tier_full );

	{
		ImFontConfig interium_config         = { };
		interium_config.FontDataOwnedByAtlas = false;

		fonts[ e_font_names::font_name_interium_droid_24 ] = atlas->AddFontFromMemoryTTF(
			const_cast< unsigned char* >( droid_sans_bold ), sizeof( droid_sans_bold ), 24.f, &interium_config, atlas->GetGlyphRangesCyrillic( ) );
		merge_extended_glyphs( atlas, 24.f, 0, e_glyph_tier::glyph_tier_basic );
	}

	{
		ImFontConfig skebob_config         = { };
		skebob_config.FontDataOwnedByAtlas = false;

		fonts[ e_font_names::font_name_skebob_nunito_14 ] = atlas->AddFontFromMemoryTTF(
			const_cast< unsigned char* >( nunito_medium ), sizeof( nunito_medium ), 14.f, &skebob_config, atlas->GetGlyphRangesCyrillic( ) );
		merge_extended_glyphs( atlas, 14.f, 0, e_glyph_tier::glyph_tier_basic );

		fonts[ e_font_names::font_name_skebob_arial_12 ] =
			add_system_font( atlas, system_font_path( "arial.ttf" ).c_str( ), 12.f, ImFontConfig{ }, atlas->GetGlyphRangesCyrillic( ) );
		if ( fonts[ e_font_names::font_name_skebob_arial_12 ] )
			merge_extended_glyphs( atlas, 12.f, 0, e_glyph_tier::glyph_tier_full );

		fonts[ e_font_names::font_name_skebob_arial_13 ] =
			add_system_font( atlas, system_font_path( "arial.ttf" ).c_str( ), 13.f, ImFontConfig{ }, atlas->GetGlyphRangesCyrillic( ) );
		if ( fonts[ e_font_names::font_name_skebob_arial_13 ] )
			merge_extended_glyphs( atlas, 13.f, 0, e_glyph_tier::glyph_tier_basic );

		ImFontConfig cumidere_config     = { };
		cumidere_config.FontBuilderFlags = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_LightHinting;

		fonts[ e_font_names::font_name_cumidere_tahoma_16 ] =
			atlas->AddFontFromMemoryCompressedTTF( tahoma_compressed_data, tahoma_compressed_size, 16.f, &cumidere_config );
		merge_extended_glyphs( atlas, 16.f, cumidere_config.FontBuilderFlags, e_glyph_tier::glyph_tier_basic );

		ImFontConfig illusory_config     = { };
		illusory_config.FontBuilderFlags =
			ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_MonoHinting | ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Bold;

		fonts[ e_font_names::font_name_illusory_tahoma_13 ] =
			atlas->AddFontFromMemoryCompressedTTF( tahoma_compressed_data, tahoma_compressed_size, 13.f, &illusory_config );
		merge_extended_glyphs( atlas, 13.f, illusory_config.FontBuilderFlags, e_glyph_tier::glyph_tier_basic );

		fonts[ e_font_names::font_name_lumi_rubik_16 ] =
			add_donor_font( rubik_regular, sizeof( rubik_regular ), 16.f, ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_MonoHinting, false );
		merge_extended_glyphs( atlas, 16.f, ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_MonoHinting, e_glyph_tier::glyph_tier_basic );

		ImFontConfig lumi_proggy_config     = { };
		lumi_proggy_config.FontBuilderFlags = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_MonoHinting |
		                                      ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Monochrome;
		fonts[ e_font_names::font_name_lumi_proggy_13 ] = atlas->AddFontDefault( &lumi_proggy_config );

		ImFontConfig inba_config     = { };
		inba_config.FontBuilderFlags = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_NoHinting;

		fonts[ e_font_names::font_name_inba_tahoma_13 ] =
			atlas->AddFontFromMemoryCompressedTTF( tahoma_compressed_data, tahoma_compressed_size, 13.f, &inba_config );
		merge_extended_glyphs( atlas, 13.f, inba_config.FontBuilderFlags, e_glyph_tier::glyph_tier_basic );

		ImFontConfig dna_config         = { };
		dna_config.FontDataOwnedByAtlas = false;
		dna_config.FontBuilderFlags     = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_NoHinting;

		fonts[ e_font_names::font_name_dna_montserrat_15 ] = atlas->AddFontFromMemoryTTF(
			const_cast< unsigned char* >( dna_montserrat_medium ), sizeof( dna_montserrat_medium ), 15.f, &dna_config, atlas->GetGlyphRangesCyrillic( ) );
		merge_extended_glyphs( atlas, 15.f, dna_config.FontBuilderFlags, e_glyph_tier::glyph_tier_basic );

		fonts[ e_font_names::font_name_dna_pt_root_bold_15 ] = atlas->AddFontFromMemoryTTF(
			const_cast< unsigned char* >( pt_root_ui_bold ), sizeof( pt_root_ui_bold ), 15.f, &dna_config, atlas->GetGlyphRangesCyrillic( ) );
		merge_extended_glyphs( atlas, 15.f, dna_config.FontBuilderFlags, e_glyph_tier::glyph_tier_basic );

		fonts[ e_font_names::font_name_dna_clarity_icon_50 ] = atlas->AddFontFromMemoryTTF(
			const_cast< unsigned char* >( dna_clarity_icon ), sizeof( dna_clarity_icon ), 50.f, &dna_config );

		fonts[ e_font_names::font_name_cucumber_tahoma_14 ] =
			atlas->AddFontFromMemoryCompressedTTF( tahoma_compressed_data, tahoma_compressed_size, 14.f, &inba_config );
		merge_extended_glyphs( atlas, 14.f, inba_config.FontBuilderFlags, e_glyph_tier::glyph_tier_basic );

		fonts[ e_font_names::font_name_cucumber_verdana_14 ] =
			atlas->AddFontFromMemoryCompressedTTF( verdana_compressed_data, verdana_compressed_size, 14.f, &inba_config );

		fonts[ e_font_names::font_name_howeweware_minecraft_14 ] =
			atlas->AddFontFromMemoryTTF( const_cast< unsigned char* >( n_mc_assets::k_minecraft_ttf ), sizeof( n_mc_assets::k_minecraft_ttf ), 14.f, &dna_config,
		                                 atlas->GetGlyphRangesCyrillic( ) );
		merge_extended_glyphs( atlas, 14.f, dna_config.FontBuilderFlags, e_glyph_tier::glyph_tier_basic );
	}

	/* chifirium gamesense: 15 px atlas, drawn at 13 */
	fonts[ e_font_names::font_name_gamesense_sf_bold_15 ] =
		add_donor_font( sf_pro_display_bold, sizeof( sf_pro_display_bold ), 15.f, ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Bitmap, false );
	merge_extended_glyphs( atlas, 15.f, ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Bitmap, e_glyph_tier::glyph_tier_basic );

	/* millionware v1 tahoma11: vgui tall 11 = gdi cell 11, non-aa */
	fonts[ e_font_names::font_name_millionware_tahoma_11 ] =
		atlas->AddFontFromMemoryCompressedTTF( tahoma_compressed_data, tahoma_compressed_size, 11.f, &tahoma_font_config );
	merge_extended_glyphs( atlas, 11.f, tahoma_font_config.FontBuilderFlags, e_glyph_tier::glyph_tier_basic );

	/* grimoire menu_font_bold: tahomabd 11, mono hinting ( its Bitmap flag is a no-op, tahomabd has no EBDT ) */
	fonts[ e_font_names::font_name_grimoire_tahoma_bd_11 ] =
		atlas->AddFontFromMemoryCompressedTTF( tahoma_bold_compressed_data, tahoma_bold_compressed_size, 11.f, &tahoma_font_config );
	merge_extended_glyphs( atlas, 11.f, tahoma_font_config.FontBuilderFlags, e_glyph_tier::glyph_tier_basic );

	/* datashell watermark_font: verdanab 12, flags mono hinting + no antialiasing */
	fonts[ e_font_names::font_name_datashell_verdana_bd_12 ] =
		atlas->AddFontFromMemoryCompressedTTF( verdana_bold_compressed_data, verdana_bold_compressed_size, 12.f, &verdana_font_config );
	merge_extended_glyphs( atlas, 12.f, verdana_font_config.FontBuilderFlags, e_glyph_tier::glyph_tier_basic );

	/* primordial hud font ( create_font 0x40471900, fonts #1 + #5 ): Tahoma 13 weight 400 flags 0x80 = no FONTFLAG_ANTIALIAS ->
	   FreeType Monochrome alone ( no MonoHinting = FT_LOAD_TARGET_NORMAL hinting ), not bold. #1's range list ( 0x40ccdf50: latin ext /
	   greek / arabic / thai + cyrillic + vietnamese + the cjk sets' punctuation / kana / fullwidth ) read from tahoma itself like the donor
	   ( codepoints tahoma lacks are skipped ); its msjh cjk merge -> basic tier ( fills only what tahoma lacks ) */
	{
		static const ImWchar primordial_ranges[] = { 0x0020, 0x00FF, 0x0100, 0x024F, 0x0300, 0x03FF, 0x0400, 0x052F, 0x0600, 0x06FF,
			                                         0x0E00, 0x0E7F, 0x1EA0, 0x1EF9, 0x2000, 0x206F, 0x2DE0, 0x2DFF, 0x3000, 0x30FF,
			                                         0x31F0, 0x31FF, 0xA640, 0xA69F, 0xFF00, 0xFFEF, 0xFFFD, 0xFFFD, 0 };
		ImFontConfig primordial_config     = { };
		primordial_config.FontBuilderFlags = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Monochrome;
		fonts[ e_font_names::font_name_primordial_tahoma_13 ] =
			atlas->AddFontFromMemoryCompressedTTF( tahoma_compressed_data, tahoma_compressed_size, 13.f, &primordial_config, primordial_ranges );
		merge_extended_glyphs( atlas, 13.f, primordial_config.FontBuilderFlags, e_glyph_tier::glyph_tier_basic );
	}

	{
		ImFontConfig lobotomy_v1_config     = { };
		lobotomy_v1_config.PixelSnapH       = true;
		lobotomy_v1_config.FontBuilderFlags = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Monochrome |
		                                      ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_MonoHinting |
		                                      ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Bitmap;

		fonts[ e_font_names::font_name_menu_tahoma_9 ] =
			atlas->AddFontFromMemoryCompressedTTF( tahoma_compressed_data, tahoma_compressed_size, 9.f, &lobotomy_v1_config, atlas->GetGlyphRangesCyrillic( ) );
		fonts[ e_font_names::font_name_menu_tahoma_bd_9 ] = atlas->AddFontFromMemoryCompressedTTF(
			tahoma_bold_compressed_data, tahoma_bold_compressed_size, 9.f, &lobotomy_v1_config, atlas->GetGlyphRangesCyrillic( ) );
	}

	/* primordial theme: its own embedded roboto pair, freetype antialiased ( create_font sets Monochrome only without
	   FONTFLAG_ANTIALIAS ). px = guess, primordial sizes its fonts at runtime */
	fonts[ e_font_names::font_name_primordial_roboto_13 ] =
		add_donor_font( primordial_roboto_regular, sizeof( primordial_roboto_regular ), 13.f, 0 );
	fonts[ e_font_names::font_name_primordial_roboto_medium_13 ] =
		add_donor_font( primordial_roboto_medium, sizeof( primordial_roboto_medium ), 13.f, 0, false );

	/* aventum.dll gui font slot 0 ( every menu string ): its embedded verdana = stock verdana.ttf ( same checksum ), 14 px,
	   ImFontConfig FontBuilderFlags 0x200 = Bitmap only. Bitmap matters here: nominal size request, not real-dim */
	{
		ImFontConfig aventum_config     = { };
		aventum_config.FontBuilderFlags = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Bitmap;

		fonts[ e_font_names::font_name_aventum_verdana_14 ] =
			atlas->AddFontFromMemoryCompressedTTF( verdana_compressed_data, verdana_compressed_size, 14.f, &aventum_config );
		merge_extended_glyphs( atlas, 14.f, aventum_config.FontBuilderFlags, e_glyph_tier::glyph_tier_full );
	}

	{
		/* celerity fonts.cpp: Geist 17 unhinted ( stb ) x1.2 coverage, fa solid 14 merged */
		ImFontConfig celerity_config         = { };
		celerity_config.FontDataOwnedByAtlas = false;
		celerity_config.RasterizerMultiply   = 1.2f;
		celerity_config.FontBuilderFlags     = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_NoHinting;

		fonts[ e_font_names::font_name_celerity_geist_17 ] = atlas->AddFontFromMemoryTTF(
			const_cast< unsigned char* >( geist_semibold ), sizeof( geist_semibold ), 17.f, &celerity_config, atlas->GetGlyphRangesCyrillic( ) );

		static const ImWchar celerity_icon_ranges[] = { 0xe0e3, 0xe0e3, 0xf017, 0xf017, 0xf1eb, 0xf1eb, 0 };
		celerity_config.MergeMode  = true;
		celerity_config.PixelSnapH = true;
		atlas->AddFontFromMemoryTTF( const_cast< unsigned char* >( celerity_icons ), sizeof( celerity_icons ), 14.f, &celerity_config, celerity_icon_ranges );
		merge_extended_glyphs( atlas, 17.f, celerity_config.FontBuilderFlags, e_glyph_tier::glyph_tier_full );

		/* velocity xdraw load_font: FT_LOAD_TARGET_NORMAL | FT_LOAD_FORCE_AUTOHINT */
		fonts[ e_font_names::font_name_velocity_inter_15 ] = add_donor_font( velocity_inter_semibold, sizeof( velocity_inter_semibold ), 15.f,
		                                                                     ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_ForceAutoHint );

		ImFontConfig nonagon_config     = { };
		nonagon_config.FontBuilderFlags = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_LightHinting;
		fonts[ e_font_names::font_name_nonagon_verdana_15 ] = atlas->AddFontFromMemoryCompressedTTF(
			verdana_compressed_data, verdana_compressed_size, 15.f, &nonagon_config, atlas->GetGlyphRangesCyrillic( ) );
		merge_extended_glyphs( atlas, 15.f, nonagon_config.FontBuilderFlags, e_glyph_tier::glyph_tier_basic );
	}

	{
		/* fpsoverlay minesweeper cell numbers: tahoma bold 19, digits 1-8 only */
		static const ImWchar minesweeper_ranges[] = { '1', '8', 0 };
		ImFontConfig minesweeper_config = { };
		minesweeper_config.PixelSnapH   = true;

		fonts[ e_font_names::font_name_minesweeper_19 ] = atlas->AddFontFromMemoryCompressedTTF(
			tahoma_bold_compressed_data, tahoma_bold_compressed_size, 19.f, &minesweeper_config, minesweeper_ranges );
	}

	fonts[ e_font_names::font_name_points_montserrat_italic_18 ] = add_donor_font(
		montserrat_medium_italic, sizeof( montserrat_medium_italic ), 18.f, ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Bitmap, false );

	{
		ImFontConfig airflow_config         = { };
		airflow_config.FontDataOwnedByAtlas = false;

		fonts[ e_font_names::font_name_airflow_14 ] = atlas->AddFontFromMemoryTTF(
			const_cast< unsigned char* >( sf_ui_display_semibold ), sizeof( sf_ui_display_semibold ), 14.f, &airflow_config,
			atlas->GetGlyphRangesCyrillic( ) );
		merge_extended_glyphs( atlas, 14.f, 0, e_glyph_tier::glyph_tier_full );
	}

	static const ImWchar icon_ranges[] = { 0xe005, 0xf8ff, 0 };

	fonts[ e_font_names::font_name_icon_13 ] =
		atlas->AddFontFromMemoryCompressedTTF( icon_font_compressed_data, icon_font_compressed_size, 13.f, 0, icon_ranges );

	ImFontConfig icon_font_config     = { };
	icon_font_config.FontBuilderFlags = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_LightHinting;

	constexpr ImWchar weapon_icon_ranges[] = { 0xe000, 0xf8ff, 0 };
	fonts[ e_font_names::font_name_icon_12 ] = atlas->AddFontFromMemoryCompressedTTF(
		weapon_icons_compressed_data, weapon_icons_compressed_size, 12.f, &icon_font_config, weapon_icon_ranges );
	fonts[ e_font_names::font_name_cod4_weapon_icon_48 ] = atlas->AddFontFromMemoryCompressedTTF(
		weapon_icons_compressed_data, weapon_icons_compressed_size, 48.f, &icon_font_config, weapon_icon_ranges );

	auto reload_custom_font = [ & ]( const std::vector< bool >& font_flags, const font_setting_t& font_setting, const int slot,
	                                 ImFont* const fallback_font, const e_glyph_tier tier ) {
		const std::string font_path = g_fonts.find_path( font_setting.m_name );

		ImFontConfig font_config = { };
		add_font_flags( font_flags, font_config, font_path, static_cast< float >( font_setting.m_size ) );

		ImFont* const font =
			font_setting.m_size > 0 ? add_system_font( atlas, font_path, static_cast< float >( font_setting.m_size ), font_config ) : nullptr;

		/* fallback = a stock font other text shares: no looks on it */
		if ( font ) {
			merge_extended_glyphs( atlas, static_cast< float >( font_setting.m_size ), font_config.FontBuilderFlags, tier );
			set.m_custom_fonts[ slot ]      = font;
			set.m_custom_text_flags[ slot ] = font_text_flags( font_flags );

			/* after the merges (they join the last added font): stroked twin for outlines, base latin only */
			ImFontConfig outline_config = font_config;
			outline_config.FontBuilderFlags |= ImGuiFreeTypeBuilderFlags_Stroke;
			set.m_custom_outline[ slot ] = add_system_font( atlas, font_path, static_cast< float >( font_setting.m_size ), outline_config );
		}
		else
			set.m_custom_fonts[ slot ] = fallback_font;
	};

	reload_custom_font( request.m_indicator_flags, request.m_indicator, e_custom_font_names::custom_font_name_indicator,
	                    fonts[ e_font_names::font_name_indicator_29 ], e_glyph_tier::glyph_tier_basic );

	reload_custom_font( request.m_esp_flags, request.m_esp, e_custom_font_names::custom_font_name_esp,
	                    fonts[ e_font_names::font_name_verdana_bd_11 ], e_glyph_tier::glyph_tier_full );

	reload_custom_font( request.m_net_graph_flags, request.m_net_graph, e_custom_font_names::custom_font_name_net_graph,
	                    fonts[ e_font_names::font_name_legendware_lucida_10 ] ? fonts[ e_font_names::font_name_legendware_lucida_10 ]
	                                                                          : fonts[ e_font_names::font_name_verdana_11 ],
	                    e_glyph_tier::glyph_tier_basic );

	if ( !ImGuiFreeType::BuildFontAtlas( atlas, 0x0 ) )
		return false;

	/* still over the cap: CreateTexture can never take it, the worker bakes lean instead */
	if ( max_w > 0 && max_h > 0 && ( atlas->TexWidth > max_w || atlas->TexHeight > max_h ) ) {
		std::snprintf( g_ft_build_fail, sizeof( g_ft_build_fail ), "atlas %dx%d over device max %dx%d", atlas->TexWidth, atlas->TexHeight, max_w, max_h );
		return false;
	}

	draw_at_size( fonts[ e_font_names::font_name_aventum_verdana_14 ], 12.f );
	fractional_advances( fonts[ e_font_names::font_name_celerity_geist_17 ], geist_semibold, sizeof( geist_semibold ) );
	return true;
}

/* std::thread entry is noexcept: a throw out of a bake = std::terminate. caught = failed bake */
static void build_fonts_worker( const font_request_t request )
{
	font_set_t* const set = new font_set_t{ };

	const auto start = std::chrono::steady_clock::now( );

	bool built = false;
	try {
		built = build_fonts( *set, request );
	} catch ( const std::exception& e ) {
		std::snprintf( g_ft_build_fail, sizeof( g_ft_build_fail ), "threw %s", e.what( ) );
	}

	if ( !built ) {
		IM_DELETE( set->m_atlas );
		set->m_atlas = nullptr;
	}

	set->m_build_ms = std::chrono::duration< float, std::milli >( std::chrono::steady_clock::now( ) - start ).count( );

	botox_dbg_log( "FONT: main built ok=%d %.0f ms", set->m_atlas != nullptr, set->m_build_ms );

	discard_font_set( g_render.m_pending_fonts.exchange( set ) );

	g_render.m_font_build_running = false;
}

/* swap a finished set in, render thread, before NewFrame */
void n_render::impl_t::install_fonts( font_set_t* set )
{
	if ( !set->m_atlas ) {
		g_font_started           = { };
		const std::string reason = g_ft_build_fail;
		g_console.print< n_console::log_level::WARNING >( std::vformat( "font rebuild failed: {} - kept the old fonts", std::make_format_args( reason ) ).c_str( ) );
		delete set;
		return;
	}

	ImGuiIO& io                = ImGui::GetIO( );
	ImFontAtlas* const retired = io.Fonts;

	{
		std::unique_lock< std::shared_mutex > font_lock( this->m_font_mutex );

		ImGui_ImplDX11_DestroyFontsTexture( );

		io.Fonts = set->m_atlas;
		std::ranges::copy( set->m_fonts, this->m_fonts );
		std::ranges::copy( set->m_custom_fonts, this->m_custom_fonts );
		std::ranges::copy( set->m_custom_text_flags, this->m_custom_text_flags );
		std::ranges::copy( set->m_custom_outline, this->m_custom_outline );
	}

	/* twins are keyed by the retired fonts: drop them, the next scaled frame asks again */
	discard_dpi_set( g_pending_dpi_fonts.exchange( nullptr ) );
	discard_dpi_set( std::exchange( g_dpi_fonts, nullptr ) );
	g_dpi_wanted = g_dpi_seen = g_dpi_baked = { };

	if ( retired && retired != set->m_atlas )
		IM_DELETE( retired );

	if ( const float build_ms = set->m_build_ms; build_ms > 0.f ) {
		const int width = set->m_atlas->TexWidth, height = set->m_atlas->TexHeight;
		g_console.print( std::vformat( "fonts rebuilt off the render thread in {:.0f} ms, atlas {}x{}", std::make_format_args( build_ms, width, height ) ).c_str( ) );
	}

	delete set;
}

static bool build_dpi_fonts( dpi_font_set_t& set, const dpi_font_request_t& request )
{
	ImFontAtlas* const atlas = set.m_atlas = IM_NEW( ImFontAtlas )( );
	atlas->Flags |= ImFontAtlasFlags_NoPowerOfTwoHeight;

	set.m_scale = request.m_scale;
	set.m_count = request.m_count;

	const float scale       = set.m_scale;
	constexpr unsigned mono = ImGuiFreeTypeBuilderFlags_Monochrome | ImGuiFreeTypeBuilderFlags_MonoHinting;

	for ( int i = 0; i < set.m_count; ++i ) {
		const ImFont* const base = set.m_bases[ i ] = request.m_bases[ i ];

		for ( int c = 0; c < base->ConfigDataCount; ++c ) {
			ImFontConfig config = base->ConfigData[ c ];

			/* full glyph tiers (cjk, indic ..) stay 100 %: a string needing one draws the base font */
			if ( c > 0 && config.GlyphRanges != k_latin_ext_ranges && config.GlyphRanges != k_symbol_ranges )
				continue;

			config.FontDataOwnedByAtlas = false;
			config.DstFont              = nullptr;
			config.SizePixels *= scale;
			config.GlyphOffset       = ImVec2( config.GlyphOffset.x * scale, config.GlyphOffset.y * scale );
			config.GlyphExtraSpacing = ImVec2( config.GlyphExtraSpacing.x * scale, config.GlyphExtraSpacing.y * scale );
			config.GlyphMinAdvanceX *= scale;
			if ( config.GlyphMaxAdvanceX < FLT_MAX )
				config.GlyphMaxAdvanceX *= scale;

			/* 1 bit glyphs only fit the size they were hinted at: rescaled = antialiased */
			if ( config.FontBuilderFlags & mono )
				config.FontBuilderFlags = ( config.FontBuilderFlags & ~mono ) | ImGuiFreeTypeBuilderFlags_LightHinting;

			ImFont* const font = atlas->AddFont( &config );
			if ( c == 0 )
				set.m_fonts[ i ] = font;
		}
	}

	if ( !ImGuiFreeType::BuildFontAtlas( atlas, 0x0 ) )
		return false;

	/* base drawn under its baked size ( draw_at_size ): twin follows, so twin / base stays = scale ( RenderText snap grid ) */
	for ( int i = 0; i < set.m_count; ++i )
		if ( set.m_bases[ i ]->ConfigDataCount > 0 && set.m_bases[ i ]->FontSize != set.m_bases[ i ]->ConfigData[ 0 ].SizePixels )
			draw_at_size( set.m_fonts[ i ], set.m_bases[ i ]->FontSize * scale );

	return true;
}

/* 4096 x 4096 px. a 30 px font at 200 % alone is ~5.5 m px */
constexpr float k_dpi_atlas_max_px = 4096.f * 4096.f;

/* same flag as the main rebuild: reads the live atlas' font bytes, so no main rebuild may swap it meanwhile */
static void build_dpi_fonts_worker( dpi_font_request_t request )
{
	const auto start = std::chrono::steady_clock::now( );

	dpi_font_set_t* set = nullptr;

	/* over budget ( or over the device texture cap ): drop the biggest font (it stays on the 100 % atlas) and bake again */
	for ( ;; ) {
		set = new dpi_font_set_t{ };

		bool built = false;
		try {
			built = build_dpi_fonts( *set, request );
		} catch ( const std::exception& e ) {
			std::snprintf( g_ft_build_fail, sizeof( g_ft_build_fail ), "dpi bake threw %s", e.what( ) );
		}

		if ( !built ) {
			IM_DELETE( set->m_atlas );
			set->m_atlas = nullptr;
			break;
		}

		const int width = set->m_atlas->TexWidth, height = set->m_atlas->TexHeight;
		if ( request.m_count <= 1 || ( static_cast< float >( width ) * static_cast< float >( height ) <= k_dpi_atlas_max_px &&
		                               width <= s_tex_max_w.load( ) && height <= s_tex_max_h.load( ) ) )
			break;

		discard_dpi_set( set );

		const ImFont** const end = request.m_bases + request.m_count;
		const ImFont** const big = std::max_element( request.m_bases, end, []( const ImFont* a, const ImFont* b ) { return a->FontSize < b->FontSize; } );
		std::move( big + 1, end, big );
		request.m_bases[ --request.m_count ] = nullptr;
	}

	set->m_build_ms = std::chrono::duration< float, std::milli >( std::chrono::steady_clock::now( ) - start ).count( );

	botox_dbg_log( "[render] dpi bake done ok=%d fonts=%d %.0f ms", set->m_atlas != nullptr, set->m_count, set->m_build_ms );

	discard_dpi_set( g_pending_dpi_fonts.exchange( set ) );

	g_render.m_font_build_running = false;
}

/* rgba ( white + alpha ): the backend's A8 shader only binds its own font view, any other texture takes the plain shader */
static ID3D11ShaderResourceView* upload_dpi_atlas( ID3D11Device* device, ImFontAtlas* atlas )
{
	unsigned char* pixels = nullptr;
	int width = 0, height = 0;
	atlas->GetTexDataAsRGBA32( &pixels, &width, &height );

	if ( !device || !pixels || width <= 0 || height <= 0 )
		return nullptr;

	D3D11_TEXTURE2D_DESC desc = { };
	desc.Width                = static_cast< UINT >( width );
	desc.Height               = static_cast< UINT >( height );
	desc.MipLevels            = 1;
	desc.ArraySize            = 1;
	desc.Format               = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.SampleDesc.Count     = 1;
	desc.Usage                = D3D11_USAGE_DEFAULT;
	desc.BindFlags            = D3D11_BIND_SHADER_RESOURCE;

	D3D11_SUBRESOURCE_DATA data = { };
	data.pSysMem                = pixels;
	data.SysMemPitch            = desc.Width * 4;

	ID3D11Texture2D* texture = nullptr;
	if ( FAILED( device->CreateTexture2D( &desc, &data, &texture ) ) || !texture )
		return nullptr;

	ID3D11ShaderResourceView* view = nullptr;
	if ( FAILED( device->CreateShaderResourceView( texture, nullptr, &view ) ) )
		view = nullptr;
	texture->Release( );

	/* glyphs stay, cpu pixels go: d3d11 keeps the texture ( no device reset re-upload ) */
	if ( view )
		atlas->ClearTexData( );

	return view;
}

/* render thread, before NewFrame: install a baked set, upload its texture, bake again once the wanted fonts settle */
static void update_dpi_fonts( ID3D11Device* device )
{
	++g_render_frame;
	release_retired_dpi_textures( false );

	if ( dpi_font_set_t* const set = g_pending_dpi_fonts.exchange( nullptr ) ) {
		if ( !set->m_atlas ) {
			g_console.print< n_console::log_level::WARNING >( "dpi font bake failed - scaled text stays on the 100 % fonts" );
			delete set;
		}
		else {
			discard_dpi_set( std::exchange( g_dpi_fonts, set ) );

			const int width = set->m_atlas->TexWidth, height = set->m_atlas->TexHeight, count = set->m_count;
			const float percent = set->m_scale * 100.f;
			g_console.print( std::vformat( "dpi fonts baked: {} fonts at {:.0f} % in {:.0f} ms, atlas {}x{}",
			                               std::make_format_args( count, percent, set->m_build_ms, width, height ) )
			                     .c_str( ) );
		}
	}

	if ( g_dpi_fonts && !g_dpi_fonts->m_atlas->TexID ) {
		const int width = g_dpi_fonts->m_atlas->TexWidth, height = g_dpi_fonts->m_atlas->TexHeight;
		g_dpi_fonts->m_atlas->SetTexID( upload_dpi_atlas( device, g_dpi_fonts->m_atlas ) );

		/* dropped, not retried a frame: wanted == baked, so it stays on the base fonts until the scale or fonts change */
		if ( !g_dpi_fonts->m_atlas->TexID ) {
			g_console.print< n_console::log_level::WARNING >(
				std::vformat( "dpi font texture {}x{} failed - scaled text stays on the 100 % fonts", std::make_format_args( width, height ) ).c_str( ) );
			discard_dpi_set( std::exchange( g_dpi_fonts, nullptr ) );
		}
		else
			botox_dbg_log( "[render] dpi twin texture %dx%d up, rgba srv %p", width, height, g_dpi_fonts->m_atlas->TexID );
	}

	if ( g_render.m_dpi_scale == 1.f ) {
		discard_dpi_set( std::exchange( g_dpi_fonts, nullptr ) );
		g_dpi_wanted = g_dpi_seen = g_dpi_baked = { };
		return;
	}

	const auto now = std::chrono::steady_clock::now( );

	if ( !( g_dpi_wanted == g_dpi_seen ) ) {
		g_dpi_seen    = g_dpi_wanted;
		g_dpi_changed = now;
	}

	if ( !g_dpi_wanted.m_count || g_dpi_wanted == g_dpi_baked || now - g_dpi_changed < std::chrono::milliseconds( 250 ) || g_render.m_reload_fonts ||
	     g_render.m_font_build_running )
		return;

	g_dpi_baked                   = g_dpi_wanted;
	g_render.m_font_build_running = true;

	botox_dbg_log( "[render] dpi bake start %.0f %% fonts=%d", g_dpi_wanted.m_scale * 100.f, g_dpi_wanted.m_count );
	std::thread( build_dpi_fonts_worker, g_dpi_wanted ).detach( );
}

n_render::impl_t::stretch_block_t n_render::impl_t::begin_stretch_block( ImDrawList* list, const bool panel )
{
	if ( panel )
		g_open_panel_lists.push_back( list );

	return { list, list->VtxBuffer.Size, 0, ImMax( list->CmdBuffer.Size - 1, 0 ), 0, panel };
}

void n_render::impl_t::end_stretch_block( stretch_block_t block )
{
	if ( block.m_panel ) {
		if ( const auto it = std::find( g_open_panel_lists.rbegin( ), g_open_panel_lists.rend( ), block.m_list ); it != g_open_panel_lists.rend( ) )
			g_open_panel_lists.erase( std::next( it ).base( ) );
	}

	block.m_vertex_end  = block.m_list->VtxBuffer.Size;
	block.m_command_end = block.m_list->CmdBuffer.Size;

	if ( block.m_vertex_end > block.m_vertex_begin )
		this->m_stretch_blocks.push_back( block );
}

static n_render::impl_t::stretch_block_t g_queued_block{ };

void n_render::impl_t::queue_stretch_block_begin( )
{
	g_queued_block = this->begin_stretch_block( ImGui::GetBackgroundDrawList( ) );
}

void n_render::impl_t::queue_stretch_block_end( )
{
	if ( g_queued_block.m_list )
		this->end_stretch_block( std::exchange( g_queued_block, { } ) );
}

/* block extent as shown: each vertex clamped to its command's clip rect. raw min / max moved with scissored overflow
   ( marquee glyphs half past the box edge ) and the pivot with it, the whole panel jittered */
static bool block_bounds( const n_render::impl_t::stretch_block_t& block, ImVec2& lo, ImVec2& hi )
{
	const ImDrawList* list = block.m_list;
	const int last_vtx     = ImMin( block.m_vertex_end, list->VtxBuffer.Size );

	lo = ImVec2( FLT_MAX, FLT_MAX );
	hi = ImVec2( -FLT_MAX, -FLT_MAX );

	for ( int c = block.m_command_begin, end = ImMin( block.m_command_end, list->CmdBuffer.Size ); c < end; ++c ) {
		const ImDrawCmd& cmd = list->CmdBuffer[ c ];
		if ( cmd.UserCallback )
			continue;

		const ImVec2 clip_lo( cmd.ClipRect.x, cmd.ClipRect.y ), clip_hi( cmd.ClipRect.z, cmd.ClipRect.w );
		for ( unsigned int i = 0; i < cmd.ElemCount && cmd.IdxOffset + i < static_cast< unsigned int >( list->IdxBuffer.Size ); ++i ) {
			const int v = static_cast< int >( cmd.VtxOffset + list->IdxBuffer[ cmd.IdxOffset + i ] );
			if ( v < block.m_vertex_begin || v >= last_vtx )
				continue;

			const ImVec2 p = ImClamp( list->VtxBuffer[ v ].pos, clip_lo, clip_hi );
			lo             = ImMin( lo, p );
			hi             = ImMax( hi, p );
		}
	}

	return lo.x <= hi.x;
}

static float stretch_pivot( float lo, float hi, float screen_width )
{
	const float room = screen_width - ( hi - lo );

	return lo + ( hi - lo ) * ( room > 1.f ? ImSaturate( lo / room ) : 0.5f );
}

static void stretch_vertices( ImDrawList* list, int begin, int end, float pivot, float scale )
{
	for ( int v = begin, last = ImMin( end, list->VtxBuffer.Size ); v < last; ++v )
		list->VtxBuffer[ v ].pos.x = pivot + ( list->VtxBuffer[ v ].pos.x - pivot ) * scale;
}

/* clip rects travel with the vertices (screen space, used raw by the backend) or widened panels get cut.
   grow_only: rect also covers draws outside the range (full screen), may widen, never narrow */
static void stretch_clip_rects( ImDrawList* list, int begin, int end, float pivot, float scale, bool grow_only )
{
	for ( int c = begin, last = ImMin( end, list->CmdBuffer.Size ); c < last; ++c ) {
		ImVec4& clip  = list->CmdBuffer[ c ].ClipRect;
		const float x = pivot + ( clip.x - pivot ) * scale;
		const float z = pivot + ( clip.z - pivot ) * scale;

		clip.x = grow_only ? ImMin( clip.x, x ) : x;
		clip.z = grow_only ? ImMax( clip.z, z ) : z;
	}
}

static bool is_stretched_window( const ImGuiWindow* window )
{
	const std::string_view name = window->Name;

	return name.find( "botox-spectators" ) != std::string_view::npos || name == "botox-practice-window-ui" ||
	       name == "botox-route-calc-keys" || name == "##websurf_bare" || name == "##mr_clipper_box" || name == "botox-rear-mirror";
}

static bool window_unscaled( const ImGuiWindow* root )
{
	return root && g_render.m_dpi_scale != 1.f && g_render.m_dpi_panel_scale == 1.f && is_stretched_window( root );
}

static float unscaled_axis_shown( const float lo, const float size, const float screen, const float scale )
{
	const float room_logical = screen / scale - size, room_screen = screen - size;

	return room_logical > 1.f && room_screen > 0.f ? lo * room_screen / room_logical : lo * scale;
}

static float unscaled_axis_layout( const float shown, const float size, const float screen, const float scale )
{
	const float room_logical = screen / scale - size, room_screen = screen - size;

	return room_logical > 1.f && room_screen > 0.f ? shown * room_logical / room_screen : shown / scale;
}

static ImVec2 unscaled_window_offset( const ImGuiWindow* root, const ImVec2 screen, const float scale )
{
	return ImVec2( unscaled_axis_shown( root->Pos.x, root->Size.x, screen.x, scale ) - root->Pos.x,
	               unscaled_axis_shown( root->Pos.y, root->Size.y, screen.y, scale ) - root->Pos.y );
}

static ImRect window_drawn_rect( const ImGuiWindow* window, ImRect rect, const ImVec2 screen )
{
	const float scale = g_render.m_dpi_scale;

	if ( window_unscaled( window->RootWindow ) ) {
		rect.Translate( unscaled_window_offset( window->RootWindow, screen, scale ) );
		return rect;
	}

	return ImRect( rect.Min.x * scale, rect.Min.y * scale, rect.Max.x * scale, rect.Max.y * scale );
}

float botox_dpi_window_scale( const ImGuiWindow* root )
{
	return window_unscaled( root ) ? 1.f : g_render.m_dpi_scale;
}

ImVec2 botox_client_scale( )
{
	return g_render.m_client_scale;
}

/* true = dpi_scale_overlays grows this list's vertices by m_dpi_scale (scaled windows, panel blocks on bg / fg) */
static bool list_dpi_scaled( const ImDrawList* list )
{
	if ( list == ImGui::GetBackgroundDrawList( ) || list == ImGui::GetForegroundDrawList( ) )
		return g_render.m_dpi_panel_scale != 1.f && std::ranges::find( g_open_panel_lists, list ) != g_open_panel_lists.end( );

	const ImGuiContext& g     = *GImGui;
	const ImGuiWindow* window = g.CurrentWindow && g.CurrentWindow->DrawList == list ? g.CurrentWindow : nullptr;

	for ( int i = 0; !window && i < g.Windows.Size; ++i )
		if ( g.Windows[ i ]->DrawList == list )
			window = g.Windows[ i ];

	return window && !window_unscaled( window->RootWindow );
}

/* imgui_draw RenderText / RenderChar: the twin to draw font from on this list, null = the base atlas. a missing
   twin is wanted for the next bake (update_dpi_fonts) */
const ImFont* botox_dpi_twin( const ImFont* font, const ImDrawList* list, const char* text, const char* text_end )
{
	const float scale = g_render.m_dpi_scale;
	if ( scale == 1.f || !font || !GImGui || font->ContainerAtlas != ImGui::GetIO( ).Fonts || !list_dpi_scaled( list ) )
		return nullptr;

	const ImFont* twin = nullptr;

	if ( const dpi_font_set_t* const set = g_dpi_fonts; set && set->m_scale == scale && set->m_atlas->TexID )
		for ( int i = 0; i < set->m_count && !twin; ++i )
			if ( set->m_bases[ i ] == font )
				twin = set->m_fonts[ i ];

	if ( !twin ) {
		if ( g_dpi_wanted.m_scale != scale )
			g_dpi_wanted = { scale };

		const ImFont** const end = g_dpi_wanted.m_bases + g_dpi_wanted.m_count;
		if ( g_dpi_wanted.m_count < k_dpi_twin_max && std::find( g_dpi_wanted.m_bases, end, font ) == end )
			g_dpi_wanted.m_bases[ g_dpi_wanted.m_count++ ] = font;

		return nullptr;
	}

	/* one texture per draw: a glyph only the base has (full tiers) keeps the whole string on the base */
	for ( const char* s = text; s < text_end; ) {
		unsigned int c = static_cast< unsigned char >( *s );
		s += c < 0x80 ? 1 : ImTextCharFromUtf8( &c, s, text_end );

		if ( c >= 32 && !twin->FindGlyphNoFallback( static_cast< ImWchar >( c ) ) && font->FindGlyphNoFallback( static_cast< ImWchar >( c ) ) )
			return nullptr;
	}

	return twin;
}

static ImVec2 dpi_logical_mouse( const ImVec2 mouse, const ImVec2 screen, const float scale )
{
	ImGuiContext& g = *GImGui;

	if ( g.MovingWindow && window_unscaled( g.MovingWindow->RootWindow ) ) {
		const ImVec2 size = g.MovingWindow->RootWindow->Size, k = g.ActiveIdClickOffset;

		return ImVec2( unscaled_axis_layout( mouse.x - k.x, size.x, screen.x, scale ) + k.x,
		               unscaled_axis_layout( mouse.y - k.y, size.y, screen.y, scale ) + k.y );
	}

	const ImGuiWindow* owner = g.MovingWindow ? g.MovingWindow : g.ActiveId ? g.ActiveIdWindow : nullptr;

	for ( int i = g.Windows.Size - 1; !owner && i >= 0; --i ) {
		const ImGuiWindow* window = g.Windows[ i ];
		if ( !window->Active || window->Hidden || ( window->Flags & ImGuiWindowFlags_NoMouseInputs ) )
			continue;

		if ( window_drawn_rect( window, window->OuterRectClipped, screen ).Contains( mouse ) )
			owner = window;
	}

	if ( owner && window_unscaled( owner->RootWindow ) ) {
		const ImVec2 offset = unscaled_window_offset( owner->RootWindow, screen, scale );

		return ImVec2( mouse.x - offset.x, mouse.y - offset.y );
	}

	return ImVec2( mouse.x / scale, mouse.y / scale );
}

static bool overlay_stretch( float& scale, float& center_x )
{
	scale = g_render.m_overlay_stretch.load( );
	if ( !std::isfinite( scale ) || fabsf( scale - 1.f ) < 0.001f )
		return false;

	center_x = g_ctx.m_width * 0.5f;

	return center_x > 0.f;
}

float n_render::impl_t::to_overlay_x( float screen_x )
{
	float scale, center_x;

	return overlay_stretch( scale, center_x ) ? center_x + ( screen_x - center_x ) / scale : screen_x;
}

float n_render::impl_t::to_screen_x( float overlay_x )
{
	float scale, center_x;

	return overlay_stretch( scale, center_x ) ? center_x + ( overlay_x - center_x ) * scale : overlay_x;
}

static void stretch_overlays( )
{
	float scale, center_x;
	if ( !overlay_stretch( scale, center_x ) )
		return;

	const float screen_width = center_x * 2.f;

	for ( const auto& block : g_render.m_stretch_blocks ) {
		ImVec2 lo, hi;
		if ( !block_bounds( block, lo, hi ) )
			continue;

		const float pivot = stretch_pivot( lo.x, hi.x, screen_width );

		stretch_vertices( block.m_list, block.m_vertex_begin, block.m_vertex_end, pivot, scale );
		stretch_clip_rects( block.m_list, block.m_command_begin, block.m_command_end, pivot, scale, true );
	}

	for ( ImGuiWindow* window : GImGui->Windows ) {
		if ( !window->Active || window->Hidden || !window->DrawList || !is_stretched_window( window->RootWindow ) )
			continue;

		const ImGuiWindow* root = window->RootWindow;
		const ImRect drawn      = window_drawn_rect( root, root->Rect( ), ImVec2( g_ctx.m_width, g_ctx.m_height ) );
		const float pivot       = stretch_pivot( drawn.Min.x, drawn.Max.x, screen_width );

		stretch_vertices( window->DrawList, 0, INT_MAX, pivot, scale );
		stretch_clip_rects( window->DrawList, 0, INT_MAX, pivot, scale, false );
	}

	ImDrawList* background = ImGui::GetBackgroundDrawList( );

	for ( int v = 0; v < background->VtxBuffer.Size; ++v ) {
		if ( std::ranges::any_of( g_render.m_stretch_blocks, [ & ]( const auto& block ) {
				 return block.m_list == background && v >= block.m_vertex_begin && v < block.m_vertex_end;
			 } ) )
			continue;

		background->VtxBuffer[ v ].pos.x = center_x + ( background->VtxBuffer[ v ].pos.x - center_x ) * scale;
	}

	stretch_clip_rects( background, 0, INT_MAX, center_x, scale, true );

	static bool logged = false;
	if ( !std::exchange( logged, true ) )
		botox_dbg_log( "[render] overlay stretch x%.3f around x %.0f, %d panel blocks", scale, center_x, static_cast< int >( g_render.m_stretch_blocks.size( ) ) );
}

static float wanted_dpi_scale( )
{
	float percent = GET_VARIABLE( g_variables.m_dpi_scale, float );
	if ( !std::isfinite( percent ) )
		percent = 100.f;

	const float scale = ImClamp( percent, 25.f, 200.f ) / 100.f;

	return fabsf( scale - 1.f ) < 0.001f ? 1.f : scale;
}

/* dpi pivot per axis from the block's centre: outer 20 % of the screen = that edge, so corner-stacked panels grow as one
   and never overlap; middle 60 % slides edge to edge. slope 1 / 0.6 < 2 keeps the shown position monotonic up to 200 % */
constexpr float dpi_edge_zone = 0.2f;

static float dpi_pivot( const float centre, const float screen )
{
	if ( screen <= 0.f )
		return 0.f;

	const float edge_lo = screen * dpi_edge_zone, edge_hi = screen * ( 1.f - dpi_edge_zone );

	return ImClamp( ( centre - edge_lo ) / ( edge_hi - edge_lo ), 0.f, 1.f ) * screen;
}

static float dpi_axis_shown( const float lo, const float size, const float screen, const float scale )
{
	const float pivot = dpi_pivot( lo + size * 0.5f, screen );

	return pivot + ( lo - pivot ) * scale;
}

static float dpi_axis_layout( const float shown, const float size, const float screen, const float scale )
{
	const float half = size * 0.5f, edge_lo = screen * dpi_edge_zone, edge_hi = screen * ( 1.f - dpi_edge_zone );

	if ( shown <= dpi_axis_shown( edge_lo - half, size, screen, scale ) )
		return shown / scale;

	if ( shown >= dpi_axis_shown( edge_hi - half, size, screen, scale ) )
		return screen + ( shown - screen ) / scale;

	const float slope = screen / ( edge_hi - edge_lo );

	return ( shown - slope * ( half - edge_lo ) * ( 1.f - scale ) ) / ( scale + slope * ( 1.f - scale ) );
}

ImVec2 n_render::impl_t::dpi_panel_pos( const ImVec2 pos, const ImVec2 size )
{
	if ( this->m_dpi_panel_scale == 1.f )
		return pos;

	return ImVec2( dpi_axis_shown( pos.x, size.x, g_ctx.m_width, this->m_dpi_panel_scale ),
	               dpi_axis_shown( pos.y, size.y, g_ctx.m_height, this->m_dpi_panel_scale ) );
}

ImVec2 n_render::impl_t::dpi_panel_layout_pos( const ImVec2 shown, const ImVec2 size )
{
	if ( this->m_dpi_panel_scale == 1.f )
		return shown;

	return ImVec2( dpi_axis_layout( shown.x, size.x, g_ctx.m_width, this->m_dpi_panel_scale ),
	               dpi_axis_layout( shown.y, size.y, g_ctx.m_height, this->m_dpi_panel_scale ) );
}

ImVec2 n_render::impl_t::screen_mouse( )
{
	return ImVec2( this->m_screen_mouse_x, this->m_screen_mouse_y );
}

/* mouse in a stretch block's layout space: undoes the overlay stretch ( runs last, pivot from the drawn block ) then dpi */
ImVec2 n_render::impl_t::panel_mouse( const ImVec2 pos, const ImVec2 size )
{
	const ImVec2 shown = this->dpi_panel_pos( pos, size );
	const float dpi    = this->m_dpi_panel_scale;
	ImVec2 mouse       = this->screen_mouse( );

	float stretch, center_x;
	if ( overlay_stretch( stretch, center_x ) ) {
		const float pivot = stretch_pivot( shown.x, shown.x + size.x * dpi, center_x * 2.f );
		mouse.x           = pivot + ( mouse.x - pivot ) / stretch;
	}

	return ImVec2( pos.x + ( mouse.x - shown.x ) / dpi, pos.y + ( mouse.y - shown.y ) / dpi );
}

static void dpi_scale_overlays( ImDrawData* draw_data, const ImVec2 screen )
{
	const float scale = g_render.m_dpi_scale;
	if ( scale == 1.f )
		return;

	ImDrawList* const background = ImGui::GetBackgroundDrawList( );
	ImDrawList* const foreground = ImGui::GetForegroundDrawList( );

	static ImVector< ImDrawList* > shifted;
	static ImVector< ImVec2 > offsets;
	shifted.resize( 0 );
	offsets.resize( 0 );

	for ( const ImGuiWindow* window : GImGui->Windows ) {
		if ( !window->Active || !window->DrawList || !window_unscaled( window->RootWindow ) )
			continue;

		shifted.push_back( window->DrawList );
		offsets.push_back( unscaled_window_offset( window->RootWindow, screen, scale ) );
	}

	for ( int i = 0; i < draw_data->CmdListsCount; ++i ) {
		ImDrawList* const list = draw_data->CmdLists[ i ];
		if ( list == background || list == foreground )
			continue;

		if ( ImDrawList* const* const found = shifted.find( list ); found != shifted.end( ) ) {
			const ImVec2 offset = offsets[ static_cast< int >( found - shifted.begin( ) ) ];

			for ( ImDrawVert& vertex : list->VtxBuffer ) {
				vertex.pos.x += offset.x;
				vertex.pos.y += offset.y;
			}

			for ( ImDrawCmd& command : list->CmdBuffer ) {
				command.ClipRect.x += offset.x;
				command.ClipRect.y += offset.y;
				command.ClipRect.z += offset.x;
				command.ClipRect.w += offset.y;
			}

			continue;
		}

		for ( ImDrawVert& vertex : list->VtxBuffer ) {
			vertex.pos.x *= scale;
			vertex.pos.y *= scale;
		}

		for ( ImDrawCmd& command : list->CmdBuffer ) {
			command.ClipRect.x *= scale;
			command.ClipRect.y *= scale;
			command.ClipRect.z *= scale;
			command.ClipRect.w *= scale;
		}
	}

	for ( const auto& block : g_render.m_stretch_blocks ) {
		if ( g_render.m_dpi_panel_scale == 1.f || !block.m_panel || ( block.m_list != background && block.m_list != foreground ) )
			continue;

		ImVector< ImDrawVert >& vertices = block.m_list->VtxBuffer;
		const int last                   = ImMin( block.m_vertex_end, vertices.Size );

		ImVec2 lo, hi;
		if ( !block_bounds( block, lo, hi ) )
			continue;

		/* pivot x ( 1 - scale ) whole: twin glyphs snapped to whole scaled px land on whole screen px ( <= 0.5 px shift ) */
		const auto snap = [ scale ]( const float pivot ) { return ImFloorSigned( pivot * ( 1.f - scale ) + 0.5f ) / ( 1.f - scale ); };
		const ImVec2 pivot( snap( dpi_pivot( ( lo.x + hi.x ) * 0.5f, screen.x ) ), snap( dpi_pivot( ( lo.y + hi.y ) * 0.5f, screen.y ) ) );

		for ( int v = block.m_vertex_begin; v < last; ++v ) {
			ImVec2& pos = vertices[ v ].pos;
			pos         = ImVec2( pivot.x + ( pos.x - pivot.x ) * scale, pivot.y + ( pos.y - pivot.y ) * scale );
		}

		for ( int c = block.m_command_begin, end = ImMin( block.m_command_end, block.m_list->CmdBuffer.Size ); c < end; ++c ) {
			ImVec4& clip = block.m_list->CmdBuffer[ c ].ClipRect;

			clip.x = ImMin( clip.x, pivot.x + ( clip.x - pivot.x ) * scale );
			clip.y = ImMin( clip.y, pivot.y + ( clip.y - pivot.y ) * scale );
			clip.z = ImMax( clip.z, pivot.x + ( clip.z - pivot.x ) * scale );
			clip.w = ImMax( clip.w, pivot.y + ( clip.w - pivot.y ) * scale );
		}
	}

	/* every vertex is screen px now. the dx11 backend sizes viewport + scissor by FramebufferScale ( dx9 ignored it ) */
	draw_data->DisplaySize      = screen;
	draw_data->FramebufferScale = ImVec2( 1.f, 1.f );
}

static ImVec2 target_size( ID3D11DeviceContext* context, const ImVec2 fallback )
{
	ID3D11RenderTargetView* view = nullptr;
	context->OMGetRenderTargets( 1, &view, nullptr );
	if ( !view )
		return fallback;

	ID3D11Resource* resource = nullptr;
	view->GetResource( &resource );
	view->Release( );

	ID3D11Texture2D* texture = nullptr;
	if ( resource ) {
		resource->QueryInterface( IID_PPV_ARGS( &texture ) );
		resource->Release( );
	}
	if ( !texture )
		return fallback;

	D3D11_TEXTURE2D_DESC desc{ };
	texture->GetDesc( &desc );
	texture->Release( );

	return desc.Width && desc.Height ? ImVec2( static_cast< float >( desc.Width ), static_cast< float >( desc.Height ) ) : fallback;
}

static void render_lists(const ImDrawData* source, ImVector< ImDrawList* >& lists, float fade, float slide = 0.f )
{
	if ( lists.empty( ) )
		return;

	ImDrawData part    = *source;
	part.DisplayPos.y -= slide;
	part.CmdLists      = lists.Data;
	part.CmdListsCount = lists.Size;
	part.TotalVtxCount = 0;
	part.TotalIdxCount = 0;

	for ( const ImDrawList* list : lists ) {
		part.TotalVtxCount += list->VtxBuffer.Size;
		part.TotalIdxCount += list->IdxBuffer.Size;
	}

	if ( fade < 1.f )
		ImGui_ImplDX11_RenderDrawDataFaded( &part, fade );
	else
		ImGui_ImplDX11_RenderDrawData( &part );
}

void n_render::impl_t::on_present( void* window, ID3D11Device* device, ID3D11DeviceContext* context, const std::function< void( ) >& under,
                                   const std::function< void( ) >& function )
{
	if ( !this->m_initialised ) {
		ImGui::CreateContext( );

		static const std::string ini_path = ( g_config.m_path / ( "imgui.ini" ) ).string( );

		ImGui::GetIO( ).IniFilename = ini_path.c_str( );

		ImGui_ImplWin32_Init( window );
		ImGui_ImplDX11_Init( device, context );

		{
			const D3D_FEATURE_LEVEL level = device->GetFeatureLevel( );
			const int max_dim             = level >= D3D_FEATURE_LEVEL_11_0  ? D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION
			                                : level >= D3D_FEATURE_LEVEL_10_0 ? D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION / 2 /* fl 10 = 8192 */
			                                : level >= D3D_FEATURE_LEVEL_9_3  ? D3D_FL9_3_REQ_TEXTURE2D_U_OR_V_DIMENSION
			                                                                  : D3D_FL9_1_REQ_TEXTURE2D_U_OR_V_DIMENSION;
			s_tex_max_w = s_tex_max_h = max_dim;
			botox_dbg_log( "[render] device feature level %#x, texture max %d px", static_cast< unsigned >( level ), max_dim );
		}

		auto& style = ImGui::GetStyle( );

		[ & ]( ) {
			style.WindowRounding    = 5.f;
			style.ChildRounding     = 0.f;
			style.FrameRounding     = 2.f;
			style.GrabRounding      = 3.f;
			style.PopupRounding     = 3.f;
			style.ScrollbarRounding = 0.f;

			style.FrameBorderSize  = 0.f;
			style.WindowBorderSize = 0.f;
			style.PopupBorderSize  = 0.f;
			style.ScrollbarSize    = 8.f;
			style.GrabMinSize      = 0.f;

			style.WindowPadding   = ImVec2( 8, 8 );
			style.FramePadding    = ImVec2( 0, 0 );
			style.ButtonTextAlign = ImVec2( 0.5f, 0.5f );
			style.ItemSpacing     = ImVec2( 8, 8 );

			style.AntiAliasedFill        = true;
			style.AntiAliasedLines       = true;
			style.AntiAliasedLinesUseTex = true;
		}( );

		[ & ]( ) {
			style.Colors[ ImGuiCol_::ImGuiCol_WindowBg ]  = ImVec4( 10 / 255.f, 10 / 255.f, 10 / 255.f, 1.f );
			style.Colors[ ImGuiCol_::ImGuiCol_ChildBg ]   = ImVec4( 15 / 255.f, 15 / 255.f, 15 / 255.f, 1.f );
			style.Colors[ ImGuiCol_::ImGuiCol_FrameBg ]   = ImVec4( 25 / 255.f, 25 / 255.f, 25 / 255.f, 1.f );
			style.Colors[ ImGuiCol_::ImGuiCol_PopupBg ]   = ImVec4( 20 / 255.f, 20 / 255.f, 20 / 255.f, 1.f );
			style.Colors[ ImGuiCol_::ImGuiCol_CheckMark ] = ImVec4( 0 / 255.f, 0 / 255.f, 0 / 255.f, 1.f );
			style.Colors[ ImGuiCol_::ImGuiCol_Button ]    = ImVec4( 20 / 255.f, 20 / 255.f, 20 / 255.f, 1.f );

			style.Colors[ ImGuiCol_::ImGuiCol_Border ]       = ImVec4( 0 / 255.f, 0 / 255.f, 0 / 255.f, 0.f );
			style.Colors[ ImGuiCol_::ImGuiCol_BorderShadow ] = ImVec4( 0 / 255.f, 0 / 255.f, 0 / 255.f, 0.f );
			style.Colors[ ImGuiCol_::ImGuiCol_ScrollbarBg ] = ImVec4( 0 / 255.f, 0 / 255.f, 0 / 255.f, 0.f ); /* no track unless a theme sets it */
		}( );

		/* menu verdana pair now (latin only, ms), full set on the reload worker: building it here froze the first frame */
		font_set_t* const set = new font_set_t{ };
		set->m_atlas          = IM_NEW( ImFontAtlas )( );

		ImFontConfig config     = { };
		config.FontBuilderFlags = ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_Monochrome | ImGuiFreeTypeBuilderFlags::ImGuiFreeTypeBuilderFlags_MonoHinting;

		ImFont* const regular = set->m_atlas->AddFontFromMemoryCompressedTTF( verdana_compressed_data, verdana_compressed_size, 11.f, &config );
		ImFont* const bold    = set->m_atlas->AddFontFromMemoryCompressedTTF( verdana_bold_compressed_data, verdana_bold_compressed_size, 11.f, &config );

		if ( !ImGuiFreeType::BuildFontAtlas( set->m_atlas, 0x0 ) ) {
			const std::string reason = g_ft_build_fail;
			g_console.print< n_console::log_level::WARNING >( std::vformat( "boot font build failed: {}", std::make_format_args( reason ) ).c_str( ) );
		}

		std::ranges::fill( set->m_fonts, regular );
		std::ranges::fill( set->m_custom_fonts, regular );
		set->m_fonts[ e_font_names::font_name_verdana_bd_11 ] = bold;
		this->install_fonts( set );

		this->m_reload_fonts = true;
		this->m_initialised  = true;
	}

	/* finished worker atlas: picked up with no worker running only */
	if ( !this->m_font_build_running )
		if ( font_set_t* const set = this->m_pending_fonts.exchange( nullptr ) )
			this->install_fonts( set );

	/* config load / lua font write: rebuild only when font vars moved */
	if ( std::exchange( this->m_reload_fonts_if_changed, false ) && !( current_font_request( ) == g_font_started ) )
		this->m_reload_fonts = true;

	const bool running = this->m_font_build_running.load( );
	const bool pending = this->m_pending_fonts.load( ) != nullptr;

	if ( this->m_reload_fonts && !running && !pending ) {
		this->m_font_build_running = true;
		this->m_reload_fonts       = false;

		botox_dbg_log( "FONT: reload start" );
		g_font_started = current_font_request( );
		std::thread( build_fonts_worker, g_font_started ).detach( );
	}

	update_dpi_fonts( device );

	if ( const ImFontAtlas* const live = ImGui::GetIO( ).Fonts; live->Fonts.empty( ) || !live->Fonts[ 0 ]->ContainerAtlas ) {
		static bool said = false;
		if ( !std::exchange( said, true ) )
			g_console.print< n_console::log_level::WARNING >( "no built font, overlay off (see font atlas line above)" );
		return;
	}

	ImGui_ImplDX11_NewFrame( );
	ImGui_ImplWin32_NewFrame( );

	ImGuiIO& io = ImGui::GetIO( );

	/* game res below the window ( fullscreen windowed, dxgi stretch ): draw in backbuffer px, mouse from client px */
	const ImVec2 client = io.DisplaySize, screen = target_size( context, client );
	this->m_client_scale = client.x > 0.f && client.y > 0.f ? ImVec2( screen.x / client.x, screen.y / client.y ) : ImVec2( 1.f, 1.f );
	if ( ImGui::IsMousePosValid( &io.MousePos ) )
		io.MousePos = ImVec2( io.MousePos.x * this->m_client_scale.x, io.MousePos.y * this->m_client_scale.y );
	io.DisplaySize = screen;
	{
		static ImVec2 s_logged{ };
		if ( s_logged.x != client.x || s_logged.y != client.y ) {
			s_logged = client;
			botox_dbg_log( "[render] window %.0fx%.0f, backbuffer %.0fx%.0f", client.x, client.y, screen.x, screen.y );
		}
	}

	this->m_dpi_scale       = wanted_dpi_scale( );
	this->m_dpi_panel_scale = GET_VARIABLE( g_variables.m_dpi_scale_panels, bool ) ? this->m_dpi_scale : 1.f;

	io.DisplaySize             = ImVec2( screen.x / this->m_dpi_scale, screen.y / this->m_dpi_scale );
	io.DisplayFramebufferScale = ImVec2( this->m_dpi_scale, this->m_dpi_scale );

	/* curves tessellate in logical px: finer when they draw bigger, so rounded corners stay round on screen */
	ImGui::GetStyle( ).CircleTessellationMaxError = 0.30f / ImMax( this->m_dpi_scale, 1.f );

	this->m_screen_mouse_x = io.MousePos.x;
	this->m_screen_mouse_y = io.MousePos.y;

	if ( this->m_dpi_scale != 1.f && ImGui::IsMousePosValid( &io.MousePos ) )
		io.MousePos = dpi_logical_mouse( io.MousePos, screen, this->m_dpi_scale );

	{
		static float s_logged_scale = 1.f;
		if ( this->m_dpi_scale != s_logged_scale ) {
			s_logged_scale = this->m_dpi_scale;
			botox_dbg_log( "[render] dpi %.0f %% panels %d: logical %.0fx%.0f of %.0fx%.0f, mouse %.0f %.0f -> %.0f %.0f", this->m_dpi_scale * 100.f,
			               this->m_dpi_panel_scale != 1.f, io.DisplaySize.x, io.DisplaySize.y, screen.x, screen.y, this->m_screen_mouse_x,
			               this->m_screen_mouse_y, io.MousePos.x, io.MousePos.y );
		}
	}

	ImGui::NewFrame( );

	g_ctx.m_width  = screen.x;
	g_ctx.m_height = screen.y;

	if ( this->m_dpi_scale != 1.f ) {
		for ( ImDrawList* list : { ImGui::GetBackgroundDrawList( ), ImGui::GetForegroundDrawList( ) } )
			list->PushClipRect( ImVec2( 0.f, 0.f ), ImMax( screen, io.DisplaySize ), false );
	}

	this->m_stretch_blocks.clear( );
	g_open_panel_lists.clear( );
	g_queued_block = { };

	under( );

	function( );

	ImGui::EndFrame( );
	ImGui::Render( );

	ImDrawData* draw_data = ImGui::GetDrawData( );

	dpi_scale_overlays( draw_data, screen );
	stretch_overlays( );

	static ImVector< ImDrawList* > owned, before, menu, after, popup_list;
	static ImVector< n_menu::impl_t::faded_list_t > popups;

	const float fade = g_menu.fade_draw_lists( owned, popups );

	if ( owned.empty( ) && popups.empty( ) ) {
		ImGui_ImplDX11_RenderDrawData( draw_data );
		return;
	}

	before.resize( 0 );
	menu.resize( 0 );
	after.resize( 0 );

	for ( int i = 0; i < draw_data->CmdListsCount; ++i ) {
		ImDrawList* list = draw_data->CmdLists[ i ];

		if ( owned.contains( list ) )
			menu.push_back( list );
		else if ( !std::any_of( popups.begin( ), popups.end( ), [ & ]( const auto& popup ) { return popup.m_list == list; } ) )
			( menu.empty( ) ? before : after ).push_back( list );
	}

	/* open slides up into place, close slides down: ease out cubic on the fade clock, whole px keeps text sharp */
	const float rest  = 1.f - ImSaturate( g_menu.m_anim_progress );
	const float slide = ImFloor( 12.f * this->m_dpi_scale * rest * rest * rest + 0.5f );

	render_lists( draw_data, before, 1.f );
	render_lists( draw_data, menu, fade, slide );

	/* popups on top of menu, each at its own alpha ( ghosts are not in draw_data ) */
	for ( const auto& popup : popups ) {
		popup_list.resize( 0 );
		popup_list.push_back( popup.m_list );
		render_lists( draw_data, popup_list, popup.m_alpha, slide );
	}

	render_lists( draw_data, after, 1.f );
}

void n_render::impl_t::on_release( )
{
	if ( !this->m_initialised )
		return;

	this->m_initialised = false;

	for ( int i = 0; i < 1000 && this->m_font_build_running; ++i )
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );

	discard_font_set( this->m_pending_fonts.exchange( nullptr ) );
	discard_dpi_set( g_pending_dpi_fonts.exchange( nullptr ) );
	discard_dpi_set( std::exchange( g_dpi_fonts, nullptr ) );
	g_dpi_wanted = g_dpi_seen = g_dpi_baked = { };
	release_retired_dpi_textures( true );

	ImGui_ImplDX11_Shutdown( );
	ImGui_ImplWin32_Shutdown( );
	ImGui::DestroyContext( );
	ImGuiFreeType::ReleasePixelSlot( );
}
