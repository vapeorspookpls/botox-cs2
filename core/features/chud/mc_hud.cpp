#include "chud.h"
#include "mc_assets.h"
#include "mc_logic.h"
#include "../misc/misc.h"
#include "../skins/skins_econ.h"

#include <d3d11.h>
#include <objidl.h>
#include <shlwapi.h>

namespace Gdiplus
{
	using std::max;
	using std::min;
}
#include <gdiplus.h>

#pragma comment( lib, "gdiplus.lib" )
#pragma comment( lib, "shlwapi.lib" )

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <deque>
#include <mutex>
#include <string_view>

/* minecraft 1.21.11 survival hud, botox csgo hacks/mc_hud 1:1 ( decompiled Gui / ChatComponent rules in mc_logic.h ).
   game thread ( OnPaint ) snapshots, render thread ( OnRender ) draws. stock hud nuked by chud_hud.cpp while on.
   chat: death messages only, no cs2 chat feed / key hook */
using namespace n_mc_assets;
using n_mc_logic::text_t;
using namespace n_chud_impl;

namespace
{
	struct slot_t {
		int m_sprite         = -1;
		int m_count          = 0;
		std::uint32_t m_tint = 0;
	};

	struct snapshot_t {
		bool m_in_game = false, m_alive = false, m_scoped = false;
		int m_health = 0, m_armor = 0, m_money = 0, m_selected = 0;
		std::uint32_t m_weapon_handle = 0;
		slot_t m_slots[ 9 ]{ };
		slot_t m_offhand{ };
		std::string m_item_name{ };
	};

	std::mutex g_lock; /* g_snapshot + g_lines */
	snapshot_t g_snapshot{ };

	double now_seconds( )
	{
		static const auto start = std::chrono::steady_clock::now( );
		return std::chrono::duration< double >( std::chrono::steady_clock::now( ) - start ).count( );
	}

	/* MC runs its gui at 20 ticks a second */
	long long mc_tick( ) { return static_cast< long long >( now_seconds( ) * 20.0 ); }
	long long now_ms( ) { return static_cast< long long >( now_seconds( ) * 1000.0 ); }

	struct line_t {
		text_t m_text{ };
		long long m_tick = 0;
		int m_message    = 0;
	};
	std::deque< line_t > g_lines{ };
	int g_next_message = 0;

	void push_line( const text_t& text )
	{
		const long long tick = mc_tick( );
		std::lock_guard< std::mutex > lock( g_lock );
		const int id = g_next_message++;
		/* ChatComponent.addMessage: wrapped at chat width 320, newest last, 100 messages kept */
		for ( auto& line : n_mc_logic::wrap( text, 320 ) )
			g_lines.push_back( { std::move( line ), tick, id } );
		while ( !g_lines.empty( ) && g_lines.front( ).m_message < g_next_message - 100 )
			g_lines.pop_front( );
	}

	/* ---- render ---- */

	/* hazard: ImGui_ImplDX11_Data ( ext/imgui/imgui_impl_dx11.cpp ) starts with device, context */
	ID3D11Device* device( )
	{
		void* const backend = ImGui::GetCurrentContext( ) ? ImGui::GetIO( ).BackendRendererUserData : nullptr;
		return backend ? static_cast< ID3D11Device** >( backend )[ 0 ] : nullptr;
	}

	ID3D11DeviceContext* context( )
	{
		void* const backend = ImGui::GetCurrentContext( ) ? ImGui::GetIO( ).BackendRendererUserData : nullptr;
		return backend ? reinterpret_cast< ID3D11DeviceContext** >( backend )[ 1 ] : nullptr;
	}

	struct texture_t {
		ID3D11ShaderResourceView* m_view = nullptr;
		bool m_tried                     = false;
	};
	std::array< texture_t, sprite_max > g_textures{ };
	ULONG_PTR g_gdiplus = 0;
	ID3D11SamplerState* g_point     = nullptr;
	ID3D11BlendState* g_invert      = nullptr;

	/* png ( sprite bytes ) -> BGRA, rgb zeroed under alpha 0 so the invert blend needs no alpha test */
	ID3D11ShaderResourceView* load_png( const sprite_t& s )
	{
		ID3D11Device* const dev = device( );
		if ( !dev )
			return nullptr;
		if ( !g_gdiplus ) {
			Gdiplus::GdiplusStartupInput input{ };
			if ( Gdiplus::GdiplusStartup( &g_gdiplus, &input, nullptr ) != Gdiplus::Ok ) {
				g_gdiplus = 0;
				return nullptr;
			}
		}

		IStream* const stream = SHCreateMemStream( s.m_png, s.m_size );
		if ( !stream )
			return nullptr;
		ID3D11ShaderResourceView* view = nullptr;
		{
			Gdiplus::Bitmap bitmap( stream );
			Gdiplus::BitmapData bits{ };
			const Gdiplus::Rect rect( 0, 0, static_cast< INT >( bitmap.GetWidth( ) ), static_cast< INT >( bitmap.GetHeight( ) ) );
			if ( bitmap.GetLastStatus( ) == Gdiplus::Ok && rect.Width > 0 && rect.Height > 0 &&
			     bitmap.LockBits( &rect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bits ) == Gdiplus::Ok ) {
				std::vector< std::uint32_t > pixels( static_cast< std::size_t >( rect.Width ) * rect.Height );
				for ( int y = 0; y < rect.Height; ++y )
					std::memcpy( &pixels[ static_cast< std::size_t >( y ) * rect.Width ], static_cast< const BYTE* >( bits.Scan0 ) + y * bits.Stride,
					             static_cast< std::size_t >( rect.Width ) * 4 );
				bitmap.UnlockBits( &bits );
				for ( auto& p : pixels )
					if ( !( p >> 24 ) )
						p = 0;

				D3D11_TEXTURE2D_DESC desc{ };
				desc.Width            = static_cast< UINT >( rect.Width );
				desc.Height           = static_cast< UINT >( rect.Height );
				desc.MipLevels        = 1;
				desc.ArraySize        = 1;
				desc.Format           = DXGI_FORMAT_B8G8R8A8_UNORM;
				desc.SampleDesc.Count = 1;
				desc.Usage            = D3D11_USAGE_DEFAULT;
				desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
				const D3D11_SUBRESOURCE_DATA data{ pixels.data( ), static_cast< UINT >( rect.Width * 4 ), 0 };
				ID3D11Texture2D* texture = nullptr;
				if ( SUCCEEDED( dev->CreateTexture2D( &desc, &data, &texture ) ) && texture ) {
					if ( FAILED( dev->CreateShaderResourceView( texture, nullptr, &view ) ) )
						view = nullptr;
					texture->Release( );
				}
			}
		}
		stream->Release( );
		return view;
	}

	ID3D11ShaderResourceView* texture( int sprite )
	{
		if ( sprite < 0 || sprite >= sprite_max )
			return nullptr;
		texture_t& t = g_textures[ sprite ];
		if ( !t.m_tried ) {
			t.m_tried = true;
			t.m_view  = load_png( k_sprites[ sprite ] );
			if ( !t.m_view )
				MESSAGE_ERROR( "[f_chud] MC: texture %d failed", sprite );
		}
		return t.m_view;
	}

	/* gui units -> screen px, scale = MC gui scale ( integer, every texel on whole pixels ) */
	struct canvas_t {
		ImDrawList* m_list = nullptr;
		float m_s          = 1.f;
		ImVec2 p( float x, float y ) const { return ImVec2( x * m_s, y * m_s ); }
	};

	ImU32 argb( int alpha, std::uint32_t rgb ) { return IM_COL32( ( rgb >> 16 ) & 0xFF, ( rgb >> 8 ) & 0xFF, rgb & 0xFF, std::clamp( alpha, 0, 255 ) ); }

	void blit( const canvas_t& c, int sprite, float x, float y, float w, float h, ImU32 tint = IM_COL32_WHITE, float u0 = 0.f, float v0 = 0.f,
	           float u1 = 1.f, float v1 = 1.f )
	{
		ID3D11ShaderResourceView* const t = texture( sprite );
		if ( !t )
			return;
		c.m_list->AddImage( t, c.p( x, y ), c.p( x + w, y + h ), ImVec2( u0, v0 ), ImVec2( u1, v1 ), tint );
	}

	void fill( const canvas_t& c, float x0, float y0, float x1, float y1, ImU32 color ) { c.m_list->AddRectFilled( c.p( x0, y0 ), c.p( x1, y1 ), color ); }

	/* Font.drawInBatch: shadow first at +1 with rgb * 0.25, then the glyphs */
	void text( const canvas_t& c, const text_t& t, float x, float y, int alpha, bool shadow )
	{
		for ( int pass = shadow ? 0 : 1; pass < 2; ++pass ) {
			const float offset = pass == 0 ? 1.f : 0.f;
			float pen          = x + offset;
			for ( size_t i = 0; i < t.size( ); ++i ) {
				const std::uint32_t cp = t.m_cp[ i ];
				const int advance      = n_mc_logic::advance( cp );
				if ( cp != ' ' && advance > 0 ) {
					if ( const glyph_t* const g = n_mc_logic::glyph( cp ) ) {
						std::uint32_t rgb = t.m_rgb[ i ];
						if ( pass == 0 )
							rgb = ( ( rgb >> 16 & 0xFF ) / 4 ) << 16 | ( ( rgb >> 8 & 0xFF ) / 4 ) << 8 | ( rgb & 0xFF ) / 4;
						const sprite_t& sheet = k_sprites[ g->m_sprite ];
						blit( c, g->m_sprite, pen, y + offset + g->m_top, g->m_w * g->m_scale, g->m_h * g->m_scale, argb( alpha, rgb ),
						      static_cast< float >( g->m_x ) / sheet.m_w, static_cast< float >( g->m_y ) / sheet.m_h,
						      static_cast< float >( g->m_x + g->m_w ) / sheet.m_w, static_cast< float >( g->m_y + g->m_h ) / sheet.m_h );
					}
				}
				pen += static_cast< float >( advance );
			}
		}
	}

	void item( const canvas_t& c, const slot_t& slot, float x, float y )
	{
		if ( slot.m_sprite < 0 )
			return;

		if ( slot.m_sprite == sprite_tnt_top ) {
			for ( const face_t& face : k_tnt_faces ) {
				ID3D11ShaderResourceView* const t = texture( face.m_sprite );
				if ( !t )
					continue;
				const int shade = static_cast< int >( face.m_shade * 255.f + 0.5f );
				const auto at   = [ & ]( int k ) { return c.p( x + face.m_corner[ k ][ 0 ], y + face.m_corner[ k ][ 1 ] ); };
				const auto uv   = [ & ]( int k ) { return ImVec2( face.m_corner[ k ][ 2 ], face.m_corner[ k ][ 3 ] ); };
				c.m_list->AddImageQuad( t, at( 0 ), at( 1 ), at( 2 ), at( 3 ), uv( 0 ), uv( 1 ), uv( 2 ), uv( 3 ), IM_COL32( shade, shade, shade, 255 ) );
			}
		}
		else if ( slot.m_sprite == sprite_splash_potion ) {
			/* splash_potion.json: layer0 potion_overlay tinted, layer1 bottle */
			blit( c, sprite_potion_overlay, x, y, 16.f, 16.f, argb( 255, slot.m_tint ) );
			blit( c, sprite_splash_potion, x, y, 16.f, 16.f );
		}
		else
			blit( c, slot.m_sprite, x, y, 16.f, 16.f );

		/* GuiGraphics.renderItemCount: only when count != 1 */
		if ( slot.m_count > 1 ) {
			const text_t count = n_mc_logic::plain( std::to_string( slot.m_count ) );
			text( c, count, x + 19 - 2 - n_mc_logic::width( count ), y + 6 + 3, 255, true );
		}
	}

	void cb_point( const ImDrawList*, const ImDrawCmd* )
	{
		ID3D11Device* const dev        = device( );
		ID3D11DeviceContext* const ctx = context( );
		if ( !dev || !ctx )
			return;
		if ( !g_point ) {
			D3D11_SAMPLER_DESC desc{ };
			desc.Filter         = D3D11_FILTER_MIN_MAG_MIP_POINT;
			desc.AddressU       = desc.AddressV = desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			desc.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
			if ( FAILED( dev->CreateSamplerState( &desc, &g_point ) ) )
				g_point = nullptr;
		}
		if ( g_point )
			ctx->PSSetSamplers( 0, 1, &g_point );
	}

	/* RenderPipelines CROSSHAIR: blend ONE_MINUS_DST_COLOR, ONE_MINUS_SRC_COLOR ( clear texels are rgb 0 = no change ) */
	void cb_invert( const ImDrawList*, const ImDrawCmd* )
	{
		ID3D11Device* const dev        = device( );
		ID3D11DeviceContext* const ctx = context( );
		if ( !dev || !ctx )
			return;
		if ( !g_invert ) {
			D3D11_BLEND_DESC desc{ };
			auto& rt                 = desc.RenderTarget[ 0 ];
			rt.BlendEnable           = TRUE;
			rt.SrcBlend              = D3D11_BLEND_INV_DEST_COLOR;
			rt.DestBlend             = D3D11_BLEND_INV_SRC_COLOR;
			rt.BlendOp               = D3D11_BLEND_OP_ADD;
			rt.SrcBlendAlpha         = D3D11_BLEND_ZERO;
			rt.DestBlendAlpha        = D3D11_BLEND_ONE;
			rt.BlendOpAlpha          = D3D11_BLEND_OP_ADD;
			rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
			if ( FAILED( dev->CreateBlendState( &desc, &g_invert ) ) )
				g_invert = nullptr;
		}
		if ( g_invert ) {
			const float factor[ 4 ]{ };
			ctx->OMSetBlendState( g_invert, factor, 0xFFFFFFFF );
		}
	}

	/* ---- game thread helpers ---- */

	std::string localized( const std::string& short_name )
	{
		std::string token = "#SFUI_WPNHUD_" + short_name;
		std::transform( token.begin( ), token.end( ), token.begin( ), []( unsigned char c ) { return static_cast< char >( std::toupper( c ) ); } );
		const char* const name = n_skins_econ::localize( token.c_str( ) );
		return name && *name && *name != '#' ? std::string( name ) : short_name;
	}

	/* MobEffects colours, splash_potion.json default -13083194 ( water ) for anything else */
	std::uint32_t potion_tint( std::string_view name )
	{
		if ( name == "hegrenade" )
			return 0xA9656A;
		if ( name == "flashbang" )
			return 0xF6F6F6;
		if ( name == "smokegrenade" )
			return 0x484D48;
		if ( name == "molotov" || name == "incgrenade" )
			return 0xFF9900;
		return 0x385DC6;
	}

	/* the game's grenade cycle order, the stack shows the first one when no grenade is held */
	int grenade_rank( std::string_view name )
	{
		static constexpr std::string_view k_order[] = { "hegrenade", "flashbang", "smokegrenade", "decoy", "molotov", "incgrenade" };
		for ( int i = 0; i < static_cast< int >( std::size( k_order ) ); ++i )
			if ( k_order[ i ] == name )
				return i;
		return 50;
	}

	int convar_int( const char* name, const int fallback )
	{
		CConVar* const convar = Interfaces::pConVar ? Interfaces::pConVar->FindVar( name ) : nullptr;
		if ( !convar )
			return fallback;
		/* EConVarType 0 = bool, else int ( crosshair.cpp reads it the same way ) */
		return convar->nType == 0 ? ( convar->value.i1 ? 1 : 0 ) : convar->value.i32;
	}

	bool g_crosshair_hidden = false;
	int g_saved_crosshair   = 1;

	/* `crosshair 0` while the mc crosshair draws. custom crosshair ( f_hud ) owns the same convar: it holds it then, we stand down */
	void crosshair_hold( const bool want )
	{
		const bool custom = ( GET_VARIABLE( g_variables.m_custom_crosshair, bool ) || GET_VARIABLE( g_variables.m_csgo_crosshair, bool ) ) && !ejecting( );
		const bool hide   = want && !custom;
		if ( hide == g_crosshair_hidden )
			return;

		if ( hide ) {
			const int current = convar_int( "crosshair", 1 );
			/* ponytail: crosshair is archived, a 0 here is our own leftover from quitting while on, put back 1 */
			g_saved_crosshair = current ? current : 1;
			n_misc_impl::exec_now( "crosshair 0" );
			MESSAGE_INFO( "[f_chud] MC: crosshair 0 ( saved %d )", g_saved_crosshair );
		}
		else if ( !custom )
			n_misc_impl::exec_now( g_saved_crosshair ? "crosshair 1" : "crosshair 0" );
		g_crosshair_hidden = hide;
	}
}

bool n_chud_impl::mc_enabled( ) { return GET_VARIABLE( g_variables.m_mc_hud, bool ) && !ejecting( ); }

/* ---- game thread ---- */

void n_chud_impl::mc_paint( const bool off )
{
	const bool on      = mc_enabled( ) && !off;
	const bool ingame  = in_game( );
	C_CSPlayerPawn* const local = ingame ? C_CSPlayerPawn::GetLocalPlayer( ) : nullptr;

	crosshair_hold( ingame && on && local && GET_VARIABLE( g_variables.m_mc_hud_crosshair, bool ) );

	snapshot_t s{ };
	static bool drawhud_logged = false;
	const int draw_hud         = convar_int( "cl_drawhud", 1 );
	if ( !drawhud_logged && on ) {
		drawhud_logged = true;
		MESSAGE_INFO( "[f_chud] MC: cl_drawhud %s = %d", Interfaces::pConVar && Interfaces::pConVar->FindVar( "cl_drawhud" ) ? "found" : "missing", draw_hud );
	}
	s.m_in_game = on && local && draw_hud != 0;

	if ( s.m_in_game ) {
		CCSPlayerController* const controller = CCSPlayerController::GetLocalPlayer( );
		const bool* pawn_alive                = field< bool >( controller, "CCSPlayerController", "m_bPawnIsAlive" );

		s.m_alive  = local->GetHealth( ) > 0 && ( !pawn_alive || *pawn_alive );
		s.m_health = n_mc_logic::to_mc( std::clamp( local->GetHealth( ), 0, 100 ) );
		s.m_armor  = n_mc_logic::to_mc( std::clamp( local->GetArmor( ), 0, 100 ) );
		if ( const bool* scoped = field< bool >( local, "C_CSPlayerPawn", "m_bIsScoped" ) )
			s.m_scoped = *scoped;
		void** money_services = field< void* >( controller, "CCSPlayerController", "m_pInGameMoneyServices" );
		if ( const int* account = money_services && *money_services ? field< int >( *money_services, "CCSPlayerController_InGameMoneyServices", "m_iAccount" )
		                                                             : nullptr )
			s.m_money = std::max( *account, 0 );
		s.m_weapon_handle = active_weapon_handle( local );

		CPlayer_WeaponServices* const services = local->GetWeaponServices( );
		const std::uint16_t* ammo              = field< std::uint16_t >( services, "CPlayer_WeaponServices", "m_iAmmo" );

		static int last_selected = 0;
		s.m_selected             = last_selected;

		int grenades = 0, grenade_shown = 99;
		C_BaseEntity* active_weapon = nullptr;
		std::string active_name{ };
		void* active_vdata = nullptr;

		std::uint32_t handles[ 64 ]{ };
		const int count = weapon_handles( local, handles, 64 );
		for ( int i = 0; i < count; ++i ) {
			C_BaseEntity* const weapon = handles[ i ] && handles[ i ] != 0xFFFFFFFFu ? EntitySystem::GetEntityByHandle( C_BaseHandle( handles[ i ] ) ) : nullptr;
			void* const vdata          = weapon ? weapon_vdata( weapon ) : nullptr;
			if ( !vdata )
				continue;
			const std::string name = weapon_short_name( weapon, vdata );
			const bool active      = handles[ i ] == s.m_weapon_handle;
			const int slot         = weapon_gear_slot( vdata );

			switch ( slot ) {
			case 0: s.m_slots[ 0 ].m_sprite = weapon_clip( weapon ) > 0 ? sprite_crossbow_arrow : sprite_crossbow_standby; break;
			case 1: s.m_slots[ 1 ].m_sprite = sprite_bow; break;
			case 2: s.m_slots[ 2 ].m_sprite = sprite_diamond_sword; break;
			case 3: {
				/* m_iAmmo uint16[] by CBasePlayerWeaponVData m_nPrimaryAmmoType ( int8, 0xff none; client 0x180a7faec movzx [rdi+rbx*2+68h] ) */
				int n = 1;
				const std::int8_t* type = field< std::int8_t >( vdata, "CBasePlayerWeaponVData", "m_nPrimaryAmmoType" );
				if ( ammo && type && *type >= 0 && *type < 32 )
					n = std::max( 1, static_cast< int >( ammo[ *type ] ) );
				grenades += n;

				const int rank = active ? -1 : grenade_rank( name );
				if ( rank < grenade_shown ) {
					grenade_shown           = rank;
					s.m_slots[ 3 ].m_tint   = potion_tint( name );
					s.m_slots[ 3 ].m_sprite = sprite_splash_potion;
				}
				break;
			}
			case 4: s.m_slots[ 4 ].m_sprite = sprite_tnt_top; break;
			default: break;
			}

			if ( active ) {
				active_weapon = weapon;
				active_vdata  = vdata;
				active_name   = name;
				if ( slot >= 0 && slot <= 4 )
					s.m_selected = last_selected = slot;
			}
		}
		s.m_slots[ 3 ].m_count = grenades;

		if ( active_weapon && active_vdata ) {
			s.m_item_name = localized( active_name );
			if ( weapon_max_clip( active_vdata ) > 0 ) {
				/* slot 9 = clip, offhand = reserve, both arrows */
				if ( const int clip = weapon_clip( active_weapon ); clip > 0 )
					s.m_slots[ 8 ] = { sprite_arrow, clip, 0 };
				if ( const int reserve = weapon_reserve( active_weapon ); reserve > 0 )
					s.m_offhand = { sprite_arrow, reserve, 0 };
			}
		}
	}

	std::lock_guard< std::mutex > lock( g_lock );
	g_snapshot = std::move( s );
	if ( !on )
		g_lines.clear( );
}

void n_chud_impl::mc_on_death( const int attacker_index, const int victim_index, const char* weapon )
{
	if ( !mc_enabled( ) )
		return;
	const std::string victim = player_name( victim_index );
	if ( victim.empty( ) )
		return;

	const std::string_view event_weapon = weapon ? weapon : "";
	const std::string attacker          = attacker_index != victim_index ? player_name( attacker_index ) : std::string( );

	/* "[AK-47]": the killer's held weapon when it is the one in the event ( thrown grenades never are ) */
	std::string item = std::string( event_weapon );
	C_BaseEntity* const killer_controller = attacker.empty( ) ? nullptr : EntitySystem::GetEntityByIndex( attacker_index );
	if ( killer_controller && killer_controller->IsEntityPlayerController( ) ) {
		const C_BaseHandle pawn_handle = reinterpret_cast< CCSPlayerController* >( killer_controller )->GetPawnHandle( );
		auto* const pawn               = reinterpret_cast< C_CSPlayerPawn* >( EntitySystem::GetEntityByHandle( pawn_handle ) );
		const std::uint32_t held       = pawn ? active_weapon_handle( pawn ) : 0xFFFFFFFFu;
		C_BaseEntity* const weapon_ent = held != 0xFFFFFFFFu ? EntitySystem::GetEntityByHandle( C_BaseHandle( held ) ) : nullptr;
		if ( void* const vdata = weapon_ent ? weapon_vdata( weapon_ent ) : nullptr ) {
			const std::string held_name = weapon_short_name( weapon_ent, vdata );
			const bool melee            = event_weapon.substr( 0, 5 ) == "knife" || event_weapon == "bayonet";
			if ( held_name == event_weapon || ( melee && weapon_gear_slot( vdata ) == 2 && held_name != "taser" ) )
				item = localized( held_name );
		}
	}

	push_line( n_mc_logic::plain( n_mc_logic::death_message( victim, attacker, event_weapon, item ) ) );
}

/* ---- render thread ---- */

void n_chud_impl::mc_render( ImDrawList* list )
{
	if ( !mc_enabled( ) || !list )
		return;

	snapshot_t s{ };
	std::vector< line_t > lines{ };
	{
		std::lock_guard< std::mutex > lock( g_lock );
		if ( !g_snapshot.m_in_game )
			return;
		s                 = g_snapshot;
		const size_t keep = std::min< size_t >( g_lines.size( ), 20 );
		lines.assign( g_lines.end( ) - static_cast< std::ptrdiff_t >( keep ), g_lines.end( ) );
	}

	const ImVec2 display = ImGui::GetIO( ).DisplaySize;
	const int w = static_cast< int >( display.x ), h = static_cast< int >( display.y );
	if ( w <= 0 || h <= 0 )
		return;

	const int scale = n_mc_logic::gui_scale( w, h, std::max( GET_VARIABLE( g_variables.m_mc_hud_gui_scale, int ), 0 ) );
	const int sw = n_mc_logic::scaled( w, scale ), sh = n_mc_logic::scaled( h, scale );
	const int cx         = sw / 2;
	const long long tick = mc_tick( );
	const canvas_t c{ list, static_cast< float >( scale ) };

	list->AddCallback( cb_point, nullptr );

	static n_mc_logic::hearts_t s_hearts{ };
	static std::uint32_t s_highlight_handle = 0;
	static long long s_highlight_tick       = -1000;

	if ( s.m_alive ) {
		/* Gui.renderCrosshair */
		if ( GET_VARIABLE( g_variables.m_mc_hud_crosshair, bool ) && !s.m_scoped ) {
			list->AddCallback( cb_invert, nullptr );
			blit( c, sprite_crosshair, static_cast< float >( ( sw - 15 ) / 2 ), static_cast< float >( ( sh - 15 ) / 2 ), 15.f, 15.f );
			list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
			list->AddCallback( cb_point, nullptr );
		}

		/* Gui.renderItemHotbar */
		blit( c, sprite_hotbar, cx - 91.f, sh - 22.f, 182.f, 22.f );
		blit( c, sprite_hotbar_selection, cx - 91.f - 1.f + s.m_selected * 20.f, sh - 22.f - 1.f, 24.f, 23.f );
		if ( s.m_offhand.m_sprite >= 0 )
			blit( c, sprite_hotbar_offhand_left, cx - 91.f - 29.f, sh - 23.f, 29.f, 24.f );
		for ( int i = 0; i < 9; ++i )
			item( c, s.m_slots[ i ], cx - 90.f + i * 20.f + 2.f, sh - 16.f - 3.f );
		if ( s.m_offhand.m_sprite >= 0 )
			item( c, s.m_offhand, cx - 91.f - 26.f, sh - 16.f - 3.f );

		/* Gui.renderPlayerHealth, 20 max health -> one row, row height 11 */
		const bool blink = s_hearts.update( s.m_health, tick, now_ms( ) );
		const float left = cx - 91.f, right = cx + 91.f, top = sh - 39.f;

		if ( s.m_armor > 0 ) {
			for ( int i = 0; i < 10; ++i ) {
				const int value  = i * 2 + 1;
				const int sprite = value < s.m_armor ? sprite_armor_full : value == s.m_armor ? sprite_armor_half : sprite_armor_empty;
				blit( c, sprite, left + i * 8.f, top - 10.f, 9.f, 9.f );
			}
		}

		n_mc_logic::java_random_t random{ };
		random.set_seed( tick * 312871 );
		for ( int i = 9; i >= 0; --i ) {
			float y = top;
			if ( s.m_health <= 4 )
				y += static_cast< float >( random.next_int_pow2( 2 ) );
			const float x = left + i * 8.f;
			blit( c, blink ? sprite_heart_container_blinking : sprite_heart_container, x, y, 9.f, 9.f );
			if ( blink && i * 2 < s_hearts.m_display_health )
				blit( c, i * 2 + 1 == s_hearts.m_display_health ? sprite_heart_half_blinking : sprite_heart_full_blinking, x, y, 9.f, 9.f );
			if ( i * 2 < s.m_health )
				blit( c, i * 2 + 1 == s.m_health ? sprite_heart_half : sprite_heart_full, x, y, 9.f, 9.f );
		}

		/* food: always 20 ( decorative ), saturation > 0 so no jitter */
		for ( int i = 0; i < 10; ++i ) {
			const float x = right - i * 8.f - 9.f;
			blit( c, sprite_food_empty, x, top, 9.f, 9.f );
			blit( c, sprite_food_full, x, top, 9.f, 9.f );
		}

		/* ExperienceBarRenderer: money / 16000 as progress */
		const float bar_x = static_cast< float >( ( sw - 182 ) / 2 ), bar_y = sh - 24.f - 5.f;
		const int filled  = std::min( static_cast< int >( std::min( s.m_money, 16000 ) / 16000.f * 183.f ), 182 );
		blit( c, sprite_experience_bar_background, bar_x, bar_y, 182.f, 5.f );
		if ( filled > 0 )
			blit( c, sprite_experience_bar_progress, bar_x, bar_y, static_cast< float >( filled ), 5.f, IM_COL32_WHITE, 0.f, 0.f, filled / 182.f, 1.f );

		/* ContextualBarRenderer level: money, 4 black copies then 0x80FF20 */
		if ( s.m_money > 0 ) {
			const text_t level = n_mc_logic::plain( std::to_string( s.m_money ) );
			const float lx = static_cast< float >( ( sw - n_mc_logic::width( level ) ) / 2 ), ly = sh - 24.f - 9.f - 2.f;
			text_t black = level;
			std::fill( black.m_rgb.begin( ), black.m_rgb.end( ), 0u );
			text( c, black, lx + 1.f, ly, 255, false );
			text( c, black, lx - 1.f, ly, 255, false );
			text( c, black, lx, ly + 1.f, 255, false );
			text( c, black, lx, ly - 1.f, 255, false );
			text_t green = level;
			std::fill( green.m_rgb.begin( ), green.m_rgb.end( ), 0x80FF20u );
			text( c, green, lx, ly, 255, false );
		}

		/* Gui.renderSelectedItemName: 40 ticks on switch */
		if ( s.m_weapon_handle != s_highlight_handle ) {
			s_highlight_handle = s.m_weapon_handle;
			s_highlight_tick   = tick;
		}
		const int remaining = 40 - static_cast< int >( tick - s_highlight_tick );
		if ( remaining > 0 && !s.m_item_name.empty( ) ) {
			if ( const int alpha = n_mc_logic::highlight_alpha( remaining ); alpha > 0 ) {
				const text_t name = n_mc_logic::plain( s.m_item_name );
				text( c, name, static_cast< float >( ( sw - n_mc_logic::width( name ) ) / 2 ), sh - 59.f, alpha, true );
			}
		}
	}
	else
		s_hearts = { };

	/* ChatComponent.render: line 9, width 320 ( +4 left pad, +8 right ), bottom ( h - 40 ), 10 lines */
	{
		const int bottom = sh - 40;
		const int shown  = std::min( 10, static_cast< int >( lines.size( ) ) );
		const auto fade  = [ & ]( const line_t& line ) { return n_mc_logic::chat_fade( static_cast< int >( tick - line.m_tick ) ); };

		for ( int row = shown - 1; row >= 0; --row ) {
			const line_t& line = lines[ lines.size( ) - 1 - row ];
			const float alpha  = fade( line );
			if ( alpha <= 1e-5f )
				continue;
			const float y = static_cast< float >( bottom - row * 9 );
			fill( c, 0.f, y - 9.f, 4.f + 320.f + 8.f, y, IM_COL32( 0, 0, 0, static_cast< int >( alpha * 0.5f * 255.f ) ) );
		}
		for ( int row = shown - 1; row >= 0; --row ) {
			const line_t& line = lines[ lines.size( ) - 1 - row ];
			const int alpha    = static_cast< int >( fade( line ) * 255.f );
			if ( alpha <= 3 )
				continue;
			text( c, line.m_text, 4.f, static_cast< float >( bottom - row * 9 - 8 ), alpha, true );
		}
	}

	list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
}

void n_chud_impl::mc_release( )
{
	for ( auto& t : g_textures ) {
		if ( t.m_view )
			t.m_view->Release( );
		t = { };
	}
	if ( g_point )
		g_point->Release( );
	if ( g_invert )
		g_invert->Release( );
	g_point  = nullptr;
	g_invert = nullptr;
	if ( g_gdiplus ) {
		Gdiplus::GdiplusShutdown( g_gdiplus );
		g_gdiplus = 0;
	}
}
