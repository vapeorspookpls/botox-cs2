#define NOMINMAX
#include "vp_grenadefx.h"
#include "../features.h"
#include "../screen/fx.h"
#include "../screen/draw_hook.h"
#include "../screen/scene_cover.h"
#include "../../utils/utils.h"
#include "../../../ext/minhook/minhook.h"

#include <Windows.h>
#include <d3d11.h>

#include <atomic>
#include <cstdio>
#include <cstring>

/* amphs features/world/impl/scene_layers.cpp, smoke + flash parts only. RE on the installed build ( 12-14 ):
   - scenesystem CRenderBatchList::Begin 0x1800a2d30 ( amphs scene_batch_begin pattern, 1 hit, same rva as amphs' build ):
     + 0x12F layer name site ( name offset 0x4B8 at + 0x13A ), + 0x15B batch context site ( offset 0x20 at + 0x161 ), both bytes match
   - rendersystemdx11 IRenderContext::QueueRenderThreadCallback 0x180021a30 ( amphs render_queue_callback pattern, 1 hit ) = vtable [ 142 ] of
     CRenderContextDx11_SoftwareCommandLists ( 0x1803efaa0 ) AND of CRenderContextDx11 ( 0x1803eeda8 ): the software one is found by RTTI
   - CSceneView vtable [ 0 ] = lea rax, [ rcx + 3C28h ] ( name ), layer list at + 3484h / 3488h / 3490h / 3496h ( scenesystem reads them ) */
namespace
{
	constexpr int k_queue_slot              = 142;
	constexpr std::uintptr_t k_view_name    = 0x3C28;
	constexpr std::uintptr_t k_layer_type   = 0x2C;
	constexpr std::uintptr_t k_layer_flags  = 0x48;
	constexpr std::uintptr_t k_list_mem     = 0x3484;
	constexpr std::uintptr_t k_list_base    = 0x3488;
	constexpr std::uintptr_t k_list_head    = 0x3490;
	constexpr std::uintptr_t k_list_count   = 0x3496;
	constexpr std::uintptr_t k_elem_next    = 0xA;
	constexpr std::uintptr_t k_elem_size    = 16;

	constexpr char k_begin_pattern[] =
		"48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 54 41 55 41 56 41 57 48 81 EC ? ? ? ? 0F B6 81 ? ? ? ? 48 8B D9 4C 8B FA 45 33 F6 45 8B E1";
	constexpr char k_queue_pattern[] = "40 53 48 83 EC 40 8B 81 ? ? ? ? 48 8B D9 2B 81 ? ? ? ? 83 E8 10 C7 44 24 30 14 80 10 00";

	/* the interpreter runs obj->vtable[ 0 ]( obj ) and frees nothing. objects + vtables live in a leaked page, at unload every vtable entry
	   is pointed at a leaked "ret" stub: a display list recorded before unload stays callable after the dll is gone */
	struct render_cb_t {
		const void* const* m_vtable;
	};
	enum e_cb : int { cb_smoke_open, cb_smoke_close, cb_flash_open, cb_flash_close, cb_cover_inside, cb_cover_white, cb_count };
	struct cb_page_t {
		const void* m_vtables[ cb_count ];
		render_cb_t m_objects[ cb_count ];
	};
	cb_page_t* g_page = nullptr;

	using queue_fn = void( __fastcall* )( std::uintptr_t, render_cb_t* );
	using begin_fn = std::uintptr_t( __fastcall* )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uint32_t, const char* );

	begin_fn o_begin               = nullptr;
	std::uintptr_t g_queue         = 0;
	std::uintptr_t g_sw_vtable     = 0;
	std::atomic< std::uintptr_t > g_begin_address{ 0 };
	std::uintptr_t g_ctx_offset    = 0x20;
	std::uintptr_t g_layer_name    = 0x4B8;

	std::atomic< bool > g_installed{ false }, g_layout_ok{ false }, g_want_smoke{ false }, g_want_flash{ false }, g_want_cover{ false }, g_disabled{ false };
	std::atomic< std::uintptr_t > g_seen_view{ 0 };
	std::atomic< unsigned > g_presents{ 0 }, g_deferred{ 0 };
	unsigned g_validate_failures = 0;
	bool g_list_logged = false, g_deferred_logged = false;

	/* own Draw [ 13 ] / DrawInstanced [ 21 ] on the immediate context ( draw_hook.cpp has 12 / 20 ) */
	using fn_draw_t           = void( STDMETHODCALLTYPE* )( ID3D11DeviceContext*, UINT, UINT );
	using fn_draw_instanced_t = void( STDMETHODCALLTYPE* )( ID3D11DeviceContext*, UINT, UINT, UINT, UINT );
	fn_draw_t o_draw                     = nullptr;
	fn_draw_instanced_t o_draw_instanced = nullptr;
	void* g_draw_targets[ 2 ]{ };
	std::atomic< int > g_draw_state{ 0 }; /* 0 not tried, 1 on, -1 failed / released */
	std::atomic< int > g_in_flight{ 0 };
	std::atomic< bool > g_stop{ false };

	bool name_eq( const char* s, const char* literal ) { return !std::memcmp( s, literal, std::strlen( literal ) + 1 ); }

	/* render thread ( display list replay ) */
	template< e_cb k >
	void __fastcall cb_exec( render_cb_t* )
	{
		g_in_flight.fetch_add( 1 );
		if ( !g_disabled.load( ) ) {
			if constexpr ( k == cb_smoke_open || k == cb_smoke_close ) {
				n_vp_grenadefx::smoke_alpha::on_layer( k == cb_smoke_open );
				n_scene_cover::on_layer( k == cb_smoke_open && g_want_cover.load( ) ? n_scene_cover::e_layer::smoke : n_scene_cover::e_layer::none );
			} else if constexpr ( k == cb_cover_inside )
				n_scene_cover::on_layer( n_scene_cover::e_layer::inside_smoke );
			else if constexpr ( k == cb_cover_white )
				n_scene_cover::on_layer( n_scene_cover::e_layer::white );
			else
				n_vp_grenadefx::flash_color::on_layer( k == cb_flash_open );
		}
		g_in_flight.fetch_sub( 1 );
	}

	render_cb_t* cb( const e_cb k ) { return &g_page->m_objects[ k ]; }

	bool alloc_page( )
	{
		g_page = static_cast< cb_page_t* >( VirtualAlloc( nullptr, sizeof( cb_page_t ), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE ) );
		if ( !g_page )
			return false;
		g_page->m_vtables[ cb_smoke_open ]  = reinterpret_cast< const void* >( &cb_exec< cb_smoke_open > );
		g_page->m_vtables[ cb_smoke_close ] = reinterpret_cast< const void* >( &cb_exec< cb_smoke_close > );
		g_page->m_vtables[ cb_flash_open ]  = reinterpret_cast< const void* >( &cb_exec< cb_flash_open > );
		g_page->m_vtables[ cb_flash_close ] = reinterpret_cast< const void* >( &cb_exec< cb_flash_close > );
		g_page->m_vtables[ cb_cover_inside ] = reinterpret_cast< const void* >( &cb_exec< cb_cover_inside > );
		g_page->m_vtables[ cb_cover_white ]  = reinterpret_cast< const void* >( &cb_exec< cb_cover_white > );
		for ( int i = 0; i < cb_count; ++i )
			g_page->m_objects[ i ].m_vtable = &g_page->m_vtables[ i ];
		return true;
	}

	/* unload: every recorded callback becomes a bare "ret" in a page that is never freed */
	bool neuter_page( )
	{
		if ( !g_page )
			return true;
		auto* const stub = static_cast< std::uint8_t* >( VirtualAlloc( nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE ) );
		DWORD old        = 0;
		if ( !stub )
			return false;
		stub[ 0 ] = 0xC3;
		if ( !VirtualProtect( stub, 16, PAGE_EXECUTE_READ, &old ) )
			return false;
		FlushInstructionCache( GetCurrentProcess( ), stub, 16 );
		for ( const void*& entry : g_page->m_vtables )
			reinterpret_cast< std::atomic< const void* >& >( entry ).store( stub );
		return true;
	}

	template< class T >
	bool seh_read( const std::uintptr_t at, T& out )
	{
		__try {
			out = *reinterpret_cast< const T* >( at );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool seh_string( const std::uintptr_t at, char* out, const std::size_t size )
	{
		__try {
			for ( std::size_t i = 0; i < size; ++i ) {
				out[ i ] = reinterpret_cast< const char* >( at )[ i ];
				if ( !out[ i ] )
					return true;
			}
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
		return false;
	}

	/* job thread: no seh, no allocation, no lock, no log. layout read raw only after the present thread validated it */
	/* opens = false queues the closing callbacks, true the opening ones ( closes before opens on the same layer ) */
	void on_layer_begin( const std::uintptr_t batch, const std::uintptr_t view, const std::uintptr_t layer, const bool opens )
	{
		const bool smoke = g_want_smoke.load( std::memory_order_relaxed );
		const bool flash = g_want_flash.load( std::memory_order_relaxed );
		const bool cover = g_want_cover.load( std::memory_order_relaxed );
		if ( !g_installed.load( std::memory_order_relaxed ) || ( !smoke && !flash && !cover ) || g_disabled.load( std::memory_order_relaxed ) || !batch || !view || !layer )
			return;
		using name_fn          = const char*( __fastcall* )( std::uintptr_t );
		const auto view_vt     = *reinterpret_cast< name_fn* const* >( view );
		const char* const name = view_vt ? view_vt[ 0 ]( view ) : nullptr; /* Begin calls this itself */
		if ( !name )
			return;
		const bool main        = name_eq( name, "Player 0" );
		const char* layer_name = reinterpret_cast< const char* >( layer + g_layer_name );
		/* amphs: the flashbang overlay layer is taken in any view */
		const bool flash_layer = flash && n_vp_grenadefx::flash_color::is_overlay_layer( layer_name );
		if ( !main && !flash_layer )
			return;
		if ( main )
			g_seen_view.store( view, std::memory_order_relaxed );
		if ( !g_layout_ok.load( std::memory_order_relaxed ) )
			return;

		const std::uintptr_t ctx = *reinterpret_cast< const std::uintptr_t* >( batch + g_ctx_offset );
		if ( !ctx )
			return;
		if ( *reinterpret_cast< const std::uintptr_t* >( ctx ) != g_sw_vtable ) {
			/* r_dx11_software_cmd_lists 0: draws go into a command list run before the stream, the callback would land after the whole layer */
			g_deferred.fetch_add( 1, std::memory_order_relaxed );
			return;
		}
		const auto queue = reinterpret_cast< queue_fn >( g_queue );
		if ( ( smoke || cover ) && main && n_vp_grenadefx::smoke_alpha::is_final_layer( layer_name ) == opens )
			queue( ctx, cb( opens ? cb_smoke_open : cb_smoke_close ) );
		/* main view only: white drawn after the hud lies over our passes by itself */
		if ( cover && main && opens ) {
			if ( n_scene_cover::is_inside_layer( layer_name ) )
				queue( ctx, cb( cb_cover_inside ) );
			else if ( n_vp_grenadefx::flash_color::is_overlay_layer( layer_name ) )
				queue( ctx, cb( cb_cover_white ) );
		}
		if ( flash_layer ) {
			if ( opens ) {
				n_vp_grenadefx::flash_color::note_layer_view( main );
				queue( ctx, cb( cb_flash_open ) );
			}
		}
		else if ( flash && main && !opens )
			queue( ctx, cb( cb_flash_close ) );
	}

	std::uintptr_t __fastcall hk_begin( const std::uintptr_t batch, const std::uintptr_t view, const std::uintptr_t layer, const std::uint32_t flags,
	                                    const char* suffix )
	{
		const std::uintptr_t result = o_begin( batch, view, layer, flags, suffix );
		if ( ( flags & 3u ) != 0u ) { /* first batch of the layer */
			on_layer_begin( batch, view, layer, false );
			on_layer_begin( batch, view, layer, true );
		}
		return result;
	}

	void log_layer_list( const std::uintptr_t view, const char* label )
	{
		std::uintptr_t base = 0;
		std::uint16_t head = 0, count = 0;
		if ( !seh_read( view + k_list_base, base ) || !seh_read( view + k_list_head, head ) || !seh_read( view + k_list_count, count ) || !base || !count ||
		     count > 512 )
			return;
		MESSAGE_INFO( "[vp_grenadefx] layers of view \"%s\": %u", label, static_cast< unsigned >( count ) );
		std::uint16_t index = head;
		for ( int i = 0; index != 0xFFFF && i <= count && i < 512 && index < 4096; ++i ) {
			const std::uintptr_t element = base + k_elem_size * index;
			std::uintptr_t layer         = 0;
			std::uint16_t next           = 0;
			char name[ 64 ]{ };
			if ( !seh_read( element, layer ) || !layer || !seh_read( element + k_elem_next, next ) || !seh_string( layer + g_layer_name, name, sizeof( name ) ) )
				return;
			MESSAGE_INFO( "[vp_grenadefx]  %3d %s", i, name );
			index = next;
		}
	}

	/* present thread: walks the main view's layer list with safe reads */
	bool validate_layout( const std::uintptr_t view )
	{
		char view_name[ 16 ]{ };
		if ( !seh_string( view + k_view_name, view_name, sizeof( view_name ) ) || std::strcmp( view_name, "Player 0" ) != 0 )
			return false;
		std::uint32_t mem = 0;
		std::uintptr_t base = 0;
		std::uint16_t head = 0, count = 0;
		if ( !seh_read( view + k_list_mem, mem ) || !seh_read( view + k_list_base, base ) || !seh_read( view + k_list_head, head ) ||
		     !seh_read( view + k_list_count, count ) )
			return false;
		if ( !( mem & 0x7FFFFFFFu ) || !base || !count || count > 512 )
			return false;

		int walked          = 0;
		bool final_seen     = false;
		std::uint16_t index = head;
		for ( int guard = 0; index != 0xFFFF && guard <= count && guard < 512; ++guard ) {
			if ( index >= 4096 )
				return false;
			const std::uintptr_t element = base + k_elem_size * index;
			std::uintptr_t layer         = 0;
			std::uint16_t next           = 0;
			std::uint32_t type           = 0;
			std::uint64_t flags          = 0;
			char name[ 64 ]{ };
			if ( !seh_read( element, layer ) || !layer || !seh_read( element + k_elem_next, next ) || !seh_string( layer + g_layer_name, name, sizeof( name ) ) ||
			     !seh_read( layer + k_layer_type, type ) || !seh_read( layer + k_layer_flags, flags ) )
				return false;
			if ( type > 16 )
				return false;
			final_seen = final_seen || n_vp_grenadefx::smoke_alpha::is_final_layer( name );
			++walked;
			index = next;
		}
		const bool ok = walked == count;
		if ( !g_list_logged ) {
			g_list_logged = true;
			MESSAGE_INFO( "[vp_grenadefx] view \"Player 0\": %d layers ( count %u ) MboitFinalPass %s layout %s", walked, static_cast< unsigned >( count ),
			              final_seen ? "found" : "missing", ok ? "ok" : "INVALID" );
		}
		return ok;
	}

	bool install_begin( )
	{
		std::uint8_t* const begin = Utils::Memory::SignatureScan( "scenesystem.dll", k_begin_pattern );
		if ( !begin ) {
			MESSAGE_ERROR( "[vp_grenadefx] CRenderBatchList::Begin pattern missing, smoke transparency + flash color + depth fx cover off" );
			return false;
		}
		constexpr std::uint8_t k_name_site[]{ 0x49, 0x8B, 0x07, 0x49, 0x8B, 0xCF, 0xFF, 0x10, 0x48, 0x8D, 0x8F };
		constexpr std::uint8_t k_ctx_site[]{ 0x41, 0xFF, 0xD5, 0x48, 0x89, 0x43 };
		std::int32_t name_offset = 0;
		std::memcpy( &name_offset, begin + 0x13A, sizeof( name_offset ) );
		const std::uint8_t ctx_offset = begin[ 0x161 ];
		if ( std::memcmp( begin + 0x12F, k_name_site, sizeof( k_name_site ) ) != 0 || std::memcmp( begin + 0x15B, k_ctx_site, sizeof( k_ctx_site ) ) != 0 ||
		     name_offset < 0x100 || name_offset > 0x2000 || ctx_offset < 0x8 || ctx_offset > 0x80 ) {
			MESSAGE_ERROR( "[vp_grenadefx] CRenderBatchList::Begin layout changed ( name %#x ctx %#x ), smoke transparency + flash color + depth fx cover off", name_offset, ctx_offset );
			return false;
		}
		g_layer_name = static_cast< std::uintptr_t >( name_offset );
		g_ctx_offset = ctx_offset;

		g_queue     = reinterpret_cast< std::uintptr_t >( Utils::Memory::SignatureScan( "rendersystemdx11.dll", k_queue_pattern ) );
		g_sw_vtable = n_vp_grenadefx::rtti_vtable( "rendersystemdx11.dll", "CRenderContextDx11_SoftwareCommandLists" );
		const std::uintptr_t slot = g_sw_vtable ? reinterpret_cast< const std::uintptr_t* >( g_sw_vtable )[ k_queue_slot ] : 0;
		if ( !g_queue || !slot || slot != g_queue ) {
			MESSAGE_ERROR( "[vp_grenadefx] queue callback %p software ctx vtable %p slot 142 %p mismatch, smoke transparency + flash color + depth fx cover off",
			               reinterpret_cast< void* >( g_queue ), reinterpret_cast< void* >( g_sw_vtable ), reinterpret_cast< void* >( slot ) );
			return false;
		}

		if ( !alloc_page( ) ) {
			MESSAGE_ERROR( "[vp_grenadefx] callback page alloc failed, smoke transparency + flash color + depth fx cover off" );
			return false;
		}
		if ( !HooksManager::CreateHook( "vp_grenadefx CRenderBatchList::Begin", "scenesystem.dll", k_begin_pattern, false, &o_begin, reinterpret_cast< void* >( &hk_begin ) ) )
			return false;
		g_begin_address = reinterpret_cast< std::uintptr_t >( begin );
		MESSAGE_INFO( "[vp_grenadefx] layer trigger installed: layer name +%#llx, batch ctx +%#llx, queue %p", static_cast< unsigned long long >( g_layer_name ),
		              static_cast< unsigned long long >( g_ctx_offset ), reinterpret_cast< void* >( g_queue ) );
		return true;
	}

	/* ---- own draw hooks ---- */

	template< class F >
	n_draw_hook::redraw_t redraw_of( const F& draw )
	{
		return { []( const void* self ) { ( *static_cast< const F* >( self ) )( ); }, &draw };
	}

	void STDMETHODCALLTYPE hk_draw( ID3D11DeviceContext* context, const UINT count, const UINT start )
	{
		g_in_flight.fetch_add( 1 );
		n_vp_grenadefx::before_draw( context );
		const auto draw = [ & ] { o_draw( context, count, start ); };
		draw( );
		n_vp_grenadefx::after_draw( context, redraw_of( draw ) );
		g_in_flight.fetch_sub( 1 );
	}

	void STDMETHODCALLTYPE hk_draw_instanced( ID3D11DeviceContext* context, const UINT count, const UINT instances, const UINT start, const UINT first )
	{
		g_in_flight.fetch_add( 1 );
		n_vp_grenadefx::before_draw( context );
		const auto draw = [ & ] { o_draw_instanced( context, count, instances, start, first ); };
		draw( );
		n_vp_grenadefx::after_draw( context, redraw_of( draw ) );
		g_in_flight.fetch_sub( 1 );
	}

	bool install_draw( )
	{
		if ( const int state = g_draw_state.load( ) )
			return state > 0;
		ID3D11DeviceContext* const immediate = n_fx::context( );
		if ( !immediate )
			return false;
		void** const vt     = *reinterpret_cast< void*** >( immediate );
		g_draw_targets[ 0 ] = vt[ 13 ];
		g_draw_targets[ 1 ] = vt[ 21 ];
		const bool ok = MH_CreateHook( g_draw_targets[ 0 ], reinterpret_cast< void* >( &hk_draw ), reinterpret_cast< void** >( &o_draw ) ) == MH_OK &&
		                MH_EnableHook( g_draw_targets[ 0 ] ) == MH_OK &&
		                MH_CreateHook( g_draw_targets[ 1 ], reinterpret_cast< void* >( &hk_draw_instanced ), reinterpret_cast< void** >( &o_draw_instanced ) ) == MH_OK &&
		                MH_EnableHook( g_draw_targets[ 1 ] ) == MH_OK;
		MESSAGE_INFO( "[vp_grenadefx] Draw %p / DrawInstanced %p hooks %s", g_draw_targets[ 0 ], g_draw_targets[ 1 ], ok ? "on" : "FAILED" );
		if ( !ok )
			for ( void* const target : g_draw_targets )
				MH_DisableHook( target );
		g_draw_state = ok ? 1 : -1;
		return ok;
	}
}

std::uintptr_t n_vp_grenadefx::begin_address( ) { return g_begin_address.load( ); }

void n_vp_grenadefx::setup( )
{
	g_installed = install_begin( );
	/* shaders compile off thread now, never on the frame a pass turns on */
	smoke_alpha::preload( );
	flash_color::preload( );
}

/* every caller pairs before_draw / after_draw around the draw: in flight spans the whole window, so unload never releases mid draw.
   only arming stops at unload, a swap already armed is always put back by its own after_draw */
void n_vp_grenadefx::before_draw( ID3D11DeviceContext* context )
{
	g_in_flight.fetch_add( 1 );
	if ( !g_stop.load( ) ) {
		smoke_alpha::before_draw( context );
		flash_color::before_draw( context );
	}
}

void n_vp_grenadefx::after_draw( ID3D11DeviceContext* context, const n_draw_hook::redraw_t& redraw )
{
	/* first: needs the draw's own pipeline ( or the flash colour swap ) still bound */
	if ( !g_stop.load( ) )
		n_scene_cover::after_draw( context, redraw );
	flash_color::after_draw( context );
	smoke_alpha::after_draw( context );
	g_in_flight.fetch_sub( 1 );
}

void n_vp_grenadefx::on_present( )
{
	if ( g_stop.load( ) )
		return;
	g_presents.fetch_add( 1, std::memory_order_relaxed );

	smoke_alpha::on_present( );
	flash_color::on_present( );
	n_scene_cover::on_present( );
	const bool want_cover = n_scene_cover::wants( );
	const bool want_smoke = smoke_alpha::wants( );
	const bool want_flash = flash_color::wants( );

	if ( ( want_smoke || want_flash || want_cover ) && g_installed.load( ) ) {
		n_draw_hook::install( );
		install_draw( );
	}

	if ( !g_installed.load( std::memory_order_relaxed ) ) {
		g_want_smoke = g_want_flash = g_want_cover = false;
		return;
	}
	if ( !g_layout_ok.load( std::memory_order_relaxed ) ) {
		const std::uintptr_t view = g_seen_view.load( std::memory_order_relaxed );
		if ( view && g_validate_failures < 600 ) {
			if ( validate_layout( view ) )
				g_layout_ok = true;
			else if ( ++g_validate_failures == 600 )
				MESSAGE_ERROR( "[vp_grenadefx] layer list layout never validated, smoke transparency + flash color + depth fx cover off" );
		}
	}
	else if ( !g_deferred_logged && g_deferred.load( std::memory_order_relaxed ) ) {
		g_deferred_logged = true;
		MESSAGE_ERROR( "[vp_grenadefx] layers recorded on a non software context ( r_dx11_software_cmd_lists 0? ), callbacks skipped" );
	}
	if ( g_layout_ok.load( std::memory_order_relaxed ) && flash_color::wants_layer_dump( ) )
		if ( const std::uintptr_t view = g_seen_view.load( std::memory_order_relaxed ) )
			log_layer_list( view, "Player 0 ( flashed )" );

	g_want_smoke = want_smoke;
	g_want_flash = want_flash;
	g_want_cover = want_cover;
}

/* unload thread, n_fx::g_lock NOT held */
void n_vp_grenadefx::render_shutdown( )
{
	g_want_smoke = g_want_flash = g_want_cover = false;
	g_disabled = true;
	/* recorded display lists keep our callback objects for 1-2 frames: wait 3 presents, up to 10 s ( minimized / loading stall present ) */
	const unsigned start = g_presents.load( );
	int waited           = 0;
	for ( ; waited < 2000 && g_presents.load( ) - start < 3; ++waited )
		Sleep( 5 );
	if ( g_presents.load( ) - start < 3 )
		MESSAGE_ERROR( "[vp_grenadefx] unload: only %u of 3 presents in %d ms, recorded callbacks unconfirmed ( neutered to a leaked ret stub )",
		               g_presents.load( ) - start, waited * 5 );
	/* safe either way: queued callbacks now run a ret in leaked memory */
	if ( !neuter_page( ) )
		MESSAGE_ERROR( "[vp_grenadefx] unload: callback stub FAILED, a display list recorded before unload can still call into the freed dll" );

	g_stop = true;
	if ( g_draw_state.exchange( -1 ) == 1 )
		for ( void* const target : g_draw_targets )
			if ( target )
				MH_DisableHook( target );
	for ( int i = 0; i < 1000 && g_in_flight.load( ) > 0; ++i )
		Sleep( 1 );
	Sleep( 5 );

	std::lock_guard lock( n_fx::g_lock );
	smoke_alpha::release( );
	flash_color::release( );
}
