#define NOMINMAX
#include "draw_hook.h"
#include "fx.h"
#include "../esp/inner_glow.h"
#include "../materials/sheen_draw.h"
#include "../world/vp_grenadefx.h"
#include "../../utils/utils.h"
#include "../../../ext/minhook/minhook.h"

#include <Windows.h>
#include <d3d11.h>

#include <atomic>

namespace
{
	using fn_draw_indexed_t           = void( STDMETHODCALLTYPE* )( ID3D11DeviceContext*, UINT, UINT, INT );
	using fn_draw_indexed_instanced_t = void( STDMETHODCALLTYPE* )( ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT );

	// [ 0 ] immediate context's functions, [ 1 ] a deferred context's when d3d11 gives those their own
	fn_draw_indexed_t g_draw_indexed[ 2 ]{ };
	fn_draw_indexed_instanced_t g_draw_indexed_instanced[ 2 ]{ };

	std::atomic< int > g_state{ 0 }; // 0 not tried, 1 hooked, -1 failed / released
	std::atomic< int > g_in_flight{ 0 };
	void* g_targets[ 4 ]{ };

	template< class F >
	void dispatch( ID3D11DeviceContext* context, const F& draw )
	{
		const n_draw_hook::redraw_t redraw{ []( const void* self ) { ( *static_cast< const F* >( self ) )( ); }, &draw };
		n_vp_grenadefx::before_draw( context );
		if ( !n_sheen_draw::replace( context, redraw ) )
			draw( );
		n_vp_grenadefx::after_draw( context, redraw );
		n_inner_glow::after_draw( context, redraw );
		n_scene_depth::on_draw( context );
	}

	template< int k >
	void STDMETHODCALLTYPE hk_draw_indexed( ID3D11DeviceContext* context, const UINT count, const UINT start, const INT base )
	{
		g_in_flight.fetch_add( 1, std::memory_order_acquire );
		dispatch( context, [ & ] { g_draw_indexed[ k ]( context, count, start, base ); } );
		g_in_flight.fetch_sub( 1, std::memory_order_release );
	}

	template< int k >
	void STDMETHODCALLTYPE hk_draw_indexed_instanced( ID3D11DeviceContext* context, const UINT count, const UINT instances, const UINT start, const INT base,
	                                                  const UINT first_instance )
	{
		g_in_flight.fetch_add( 1, std::memory_order_acquire );
		dispatch( context, [ & ] { g_draw_indexed_instanced[ k ]( context, count, instances, start, base, first_instance ); } );
		g_in_flight.fetch_sub( 1, std::memory_order_release );
	}

	bool hook( void* target, void* detour, void** original, const char* name )
	{
		const bool ok = MH_CreateHook( target, detour, original ) == MH_OK && MH_EnableHook( target ) == MH_OK;
		MESSAGE_INFO( "[draw hook] %s %p %s", name, target, ok ? "ok" : "FAILED" );
		return ok;
	}
}

/* d3d11 vtable: [ 12 ] DrawIndexed, [ 20 ] DrawIndexedInstanced ( d3d11.h ID3D11DeviceContextVtbl ) */
bool n_draw_hook::install( )
{
	if ( const int state = g_state.load( ) )
		return state > 0;

	ID3D11Device* const device           = n_fx::device( );
	ID3D11DeviceContext* const immediate = n_fx::context( );
	if ( !device || !immediate )
		return false;

	void** const vt         = *reinterpret_cast< void*** >( immediate );
	void* targets[ 2 ][ 2 ] = { { vt[ 12 ], vt[ 20 ] }, { nullptr, nullptr } };

	ID3D11DeviceContext* deferred = nullptr;
	if ( SUCCEEDED( device->CreateDeferredContext( 0, &deferred ) ) && deferred ) {
		void** const dvt  = *reinterpret_cast< void*** >( deferred );
		targets[ 1 ][ 0 ] = dvt[ 12 ] != vt[ 12 ] ? dvt[ 12 ] : nullptr;
		targets[ 1 ][ 1 ] = dvt[ 20 ] != vt[ 20 ] ? dvt[ 20 ] : nullptr;
		deferred->Release( );
	}

	for ( int i = 0; i < 2; ++i )
		for ( int j = 0; j < 2; ++j )
			g_targets[ i * 2 + j ] = targets[ i ][ j ];

	const bool ok = hook( targets[ 0 ][ 0 ], reinterpret_cast< void* >( &hk_draw_indexed< 0 > ), reinterpret_cast< void** >( &g_draw_indexed[ 0 ] ), "DrawIndexed" ) &&
	                hook( targets[ 0 ][ 1 ], reinterpret_cast< void* >( &hk_draw_indexed_instanced< 0 > ),
	                      reinterpret_cast< void** >( &g_draw_indexed_instanced[ 0 ] ), "DrawIndexedInstanced" );
	if ( ok && targets[ 1 ][ 0 ] )
		hook( targets[ 1 ][ 0 ], reinterpret_cast< void* >( &hk_draw_indexed< 1 > ), reinterpret_cast< void** >( &g_draw_indexed[ 1 ] ), "deferred DrawIndexed" );
	if ( ok && targets[ 1 ][ 1 ] )
		hook( targets[ 1 ][ 1 ], reinterpret_cast< void* >( &hk_draw_indexed_instanced< 1 > ), reinterpret_cast< void** >( &g_draw_indexed_instanced[ 1 ] ),
		      "deferred DrawIndexedInstanced" );

	g_state.store( 1 );
	if ( !ok )
		release( ); // DrawIndexed in, DrawIndexedInstanced not: back out of it
	return ok;
}

/* these fire thousands of times a frame on every recording thread: off first, then wait out any detour still running before the
   trampolines / this dll can go */
void n_draw_hook::release( )
{
	if ( g_state.exchange( -1 ) <= 0 )
		return;
	for ( void* const target : g_targets )
		if ( target )
			MH_DisableHook( target );
	for ( int i = 0; i < 2000 && g_in_flight.load( ) > 0; ++i ) // a sheen detour runs 3 draws: wait it out, objects go next
		Sleep( 1 );
	Sleep( 5 ); // a thread between the patched entry and its in flight count
}
