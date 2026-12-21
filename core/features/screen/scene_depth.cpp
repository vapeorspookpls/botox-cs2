#include "fx.h"

#include "../../utils/utils.h"

#include "../../../ext/minhook/minhook.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iterator>

/* main scene depth for the motion blur depth streak. ID3D11DeviceContextVtbl ( Windows SDK 10.0.22621 d3d11.h ): 33 OMSetRenderTargets,
   34 OMSetRenderTargetsAndUnorderedAccessViews, 53 ClearDepthStencilView, 58 ExecuteCommandList, 110 ClearState, 114 FinishCommandList.
   draws come from the shared draw hook. main = depth with the most draws last frame, hud target size ( or its aspect under a render scale ).
   copied when a binding of it ends with draws in it ( other depth bound, clear, list end, hud point ), on whatever context records it:
   the copy lands in the game's own order */
namespace
{
	constexpr int k_slot_targets     = 33;
	constexpr int k_slot_targets_uav = 34;
	constexpr int k_slot_clear_depth = 53;
	constexpr int k_slot_execute     = 58;
	constexpr int k_slot_clear_state = 110;
	constexpr int k_slot_finish_list = 114;

	using targets_fn     = void( STDMETHODCALLTYPE* )( ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView* );
	using targets_uav_fn = void( STDMETHODCALLTYPE* )( ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*, UINT, UINT,
	                                                   ID3D11UnorderedAccessView* const*, const UINT* );
	using clear_depth_fn = void( STDMETHODCALLTYPE* )( ID3D11DeviceContext*, ID3D11DepthStencilView*, UINT, FLOAT, UINT8 );
	using execute_fn     = void( STDMETHODCALLTYPE* )( ID3D11DeviceContext*, ID3D11CommandList*, BOOL );
	using clear_state_fn = void( STDMETHODCALLTYPE* )( ID3D11DeviceContext* );
	using finish_list_fn = HRESULT( STDMETHODCALLTYPE* )( ID3D11DeviceContext*, BOOL, ID3D11CommandList** );

	/* [ 0 ] immediate body, [ 1 ] deferred body when d3d11 gives deferred contexts their own. each body has its own detour */
	targets_fn g_targets[ 2 ]{ };
	targets_uav_fn g_targets_uav[ 2 ]{ };
	clear_depth_fn g_clear_depth[ 2 ]{ };
	execute_fn g_execute[ 2 ]{ };
	clear_state_fn g_clear_state[ 2 ]{ };
	finish_list_fn g_finish_list[ 2 ]{ };
	void* g_hooked[ 12 ]{ };
	int g_hooked_count = 0;

	std::atomic< int > g_state{ 0 }; /* 0 not tried, 1 on, -1 failed / off */
	std::atomic< int > g_in_flight{ 0 };
	std::atomic< bool > g_own{ false }; /* render thread inside our own pass */
	ID3D11DeviceContext* g_immediate = nullptr;

	/* ---- per context: depth bound + draws into it. one recording thread per context at a time, so the fields need no lock ---- */

	/* m_bound holds a ref. a nullptr depth bind only pauses it ( sheen / inner glow / post passes bind none mid scene ): no copy per pause */
	struct context_state_t {
		std::atomic< ID3D11DeviceContext* > m_context{ nullptr };
		ID3D11Resource* m_bound = nullptr;
		bool m_paused           = false;
		int m_draws             = 0;
	};

	/* ponytail: contexts are never dropped, a game making > 64 contexts over a session loses tracking on the extra ones */
	constexpr int k_contexts = 64;
	context_state_t g_contexts[ k_contexts ]{ };

	context_state_t* state_of( ID3D11DeviceContext* context )
	{
		const std::size_t start = ( reinterpret_cast< std::uintptr_t >( context ) >> 4 ) % k_contexts;
		for ( int i = 0; i < k_contexts; ++i ) {
			context_state_t& state       = g_contexts[ ( start + i ) % k_contexts ];
			ID3D11DeviceContext* current = state.m_context.load( std::memory_order_acquire );
			if ( current == context )
				return &state;
			if ( !current && ( state.m_context.compare_exchange_strong( current, context ) || current == context ) )
				return &state;
		}
		return nullptr;
	}

	ID3D11Resource* resource_of( ID3D11View* view )
	{
		if ( !view )
			return nullptr;
		ID3D11Resource* resource = nullptr;
		view->GetResource( &resource );
		if ( resource )
			resource->Release( ); /* bound / being bound: alive for this call */
		return resource;
	}

	/* ---- candidates: every depth that took draws this frame ---- */

	struct candidate_t {
		ID3D11Resource* m_resource = nullptr;
		D3D11_TEXTURE2D_DESC m_desc{ };
		int m_draws = 0, m_binds = 0;
	};

	constexpr int k_candidates = 16;
	std::mutex g_candidate_lock{ };
	candidate_t g_candidates[ k_candidates ]{ };
	int g_dropped = 0;

	std::atomic< ID3D11Resource* > g_main{ nullptr };
	D3D11_TEXTURE2D_DESC g_main_desc{ };
	bool g_main_scaled = false;

	/* frame counters ( reset at present ), summed over the log window */
	std::atomic< int > g_copies{ 0 }, g_clears{ 0 }, g_mid_clears{ 0 }, g_immediate_draws{ 0 }, g_other_draws{ 0 }, g_frozen_skips{ 0 };
	/* main cleared after it was copied this frame = something restarts depth over the world ( viewmodel? ): keep the world copy */
	std::atomic< bool > g_frozen{ false };
	std::atomic< float > g_clear_value{ -1.f };
	struct totals_t {
		int m_frames = 0, m_copies = 0, m_clears = 0, m_mid_clears = 0, m_immediate = 0, m_other = 0, m_used = 0, m_missing = 0, m_frozen = 0;
		long long m_main_draws = 0;
	} g_totals{ };
	double g_last_log = 0.0;

	/* ---- viewport depth range of main's draws ---- */

	struct range_t {
		float m_low = 0.f, m_high = 1.f;
		int m_draws = 0;
		bool same( const range_t& o ) const { return std::fabs( m_low - o.m_low ) < 1e-4f && std::fabs( m_high - o.m_high ) < 1e-4f; }
	};
	range_t g_ranges[ 6 ]{ }; /* g_candidate_lock */
	range_t g_range{ }, g_range_next{ };
	int g_range_frames = 0;
	bool g_range_known = false;
	float g_gun_slice  = 0.f; /* viewmodel viewport 0 .. 0.1, kept while no gun is drawn */
	float g_gun_next   = 0.f;
	int g_gun_frames   = 0;

	void note_range( ID3D11DeviceContext* context )
	{
		UINT count = 1;
		D3D11_VIEWPORT viewport{ };
		context->RSGetViewports( &count, &viewport );
		if ( !count )
			return;
		const range_t now{ viewport.MinDepth, viewport.MaxDepth, 1 };
		std::lock_guard lock( g_candidate_lock );
		for ( range_t& range : g_ranges ) {
			if ( range.m_draws && !range.same( now ) )
				continue;
			const int draws = range.m_draws + 1;
			range           = now;
			range.m_draws   = draws;
			return;
		}
	}

	/* world = the slice nearest the camera, most draws among those ( 3d skybox has the far one ). a new one has to hold 20 frames */
	void pick_range( )
	{
		range_t list[ std::size( g_ranges ) ];
		{
			std::lock_guard lock( g_candidate_lock );
			std::copy( std::begin( g_ranges ), std::end( g_ranges ), list );
			std::fill( std::begin( g_ranges ), std::end( g_ranges ), range_t{ } );
		}
		const bool reversed = g_clear_value.load( ) >= 0.f && g_clear_value.load( ) < 0.5f;
		const range_t* best = nullptr;
		/* viewmodel = most draws among the thin near slices, has to hold 20 frames it is drawn in */
		const range_t* gun = nullptr;
		for ( const range_t& range : list )
			if ( !reversed && range.m_draws && std::fabs( range.m_low ) < 1e-4f && range.m_high > 0.01f && range.m_high < 0.5f && ( !gun || range.m_draws > gun->m_draws ) )
				gun = &range;
		if ( gun ) {
			g_gun_frames = std::fabs( gun->m_high - g_gun_next ) < 1e-4f ? g_gun_frames + 1 : 1;
			g_gun_next   = gun->m_high;
			if ( g_gun_frames >= 20 && std::fabs( g_gun_next - g_gun_slice ) > 1e-4f ) {
				g_gun_slice = g_gun_next;
				MESSAGE_INFO( "[f_screen] depth: viewmodel slice 0 .. %.4f ( %d draws )", g_gun_slice, gun->m_draws );
			}
		}
		for ( const range_t& range : list ) {
			if ( range.m_draws < 3 || range.m_low < 0.f || range.m_high > 1.f || range.m_high < range.m_low + 0.01f )
				continue;
			const float nearer = !best ? 1.f : reversed ? range.m_high - best->m_high : best->m_low - range.m_low;
			if ( nearer > 1e-4f || ( nearer > -1e-4f && range.m_draws > best->m_draws ) )
				best = &range;
		}
		if ( !best || ( g_range_known && best->same( g_range ) ) ) {
			g_range_frames = 0;
			return;
		}
		g_range_frames = best->same( g_range_next ) ? g_range_frames + 1 : 1;
		g_range_next   = *best;
		if ( g_range_known && g_range_frames < 20 )
			return;
		g_range       = *best;
		g_range_known = true;
		MESSAGE_INFO( "[f_screen] depth: world range %.4f .. %.4f ( %d draws )", g_range.m_low, g_range.m_high, g_range.m_draws );
	}

	void note_draws( ID3D11Resource* resource, const int draws )
	{
		std::lock_guard lock( g_candidate_lock );
		candidate_t* empty = nullptr;
		for ( candidate_t& candidate : g_candidates ) {
			if ( candidate.m_resource == resource ) {
				candidate.m_draws += draws;
				++candidate.m_binds;
				return;
			}
			if ( !empty && !candidate.m_resource )
				empty = &candidate;
		}
		if ( !empty ) {
			++g_dropped;
			return;
		}

		ID3D11Texture2D* texture = nullptr;
		if ( FAILED( resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &texture ) ) ) || !texture )
			return;
		empty->m_resource = resource;
		texture->GetDesc( &empty->m_desc );
		texture->Release( );
		empty->m_draws = draws;
		empty->m_binds = 1;
	}

	/* ---- the copy ---- */

	DXGI_FORMAT typeless( const DXGI_FORMAT format )
	{
		switch ( format ) {
		case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
		case DXGI_FORMAT_R32G8X24_TYPELESS:
		case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS: return DXGI_FORMAT_R32G8X24_TYPELESS;
		case DXGI_FORMAT_D32_FLOAT:
		case DXGI_FORMAT_R32_FLOAT:
		case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_TYPELESS;
		case DXGI_FORMAT_D24_UNORM_S8_UINT:
		case DXGI_FORMAT_R24G8_TYPELESS:
		case DXGI_FORMAT_R24_UNORM_X8_TYPELESS: return DXGI_FORMAT_R24G8_TYPELESS;
		case DXGI_FORMAT_D16_UNORM:
		case DXGI_FORMAT_R16_TYPELESS:
		case DXGI_FORMAT_R16_UNORM: return DXGI_FORMAT_R16_TYPELESS;
		default: return DXGI_FORMAT_UNKNOWN;
		}
	}

	DXGI_FORMAT read_view( const DXGI_FORMAT group )
	{
		switch ( group ) {
		case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
		case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
		case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
		case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_UNORM;
		default: return DXGI_FORMAT_UNKNOWN;
		}
	}

	std::mutex g_copy_lock{ };
	ID3D11Texture2D* g_copy         = nullptr;
	ID3D11ShaderResourceView* g_srv = nullptr;
	D3D11_TEXTURE2D_DESC g_copy_desc{ };
	bool g_copy_failed_logged = false;
	n_scene_depth::view_t g_replaced{ }; /* render thread, no ref: owner takes it back the same frame */

	void release_copy( )
	{
		if ( g_srv )
			g_srv->Release( );
		if ( g_copy )
			g_copy->Release( );
		g_srv       = nullptr;
		g_copy      = nullptr;
		g_copy_desc = { };
	}

	/* g_copy_lock held. CopyResource needs the same size, samples and mip count ( a hi-z chain has mips ) */
	bool ensure_copy( ID3D11Resource* source )
	{
		ID3D11Texture2D* texture = nullptr;
		if ( FAILED( source->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &texture ) ) ) || !texture )
			return false;
		D3D11_TEXTURE2D_DESC desc{ };
		texture->GetDesc( &desc );
		ID3D11Device* device = nullptr;
		texture->GetDevice( &device );
		texture->Release( );

		const DXGI_FORMAT group = typeless( desc.Format );
		if ( g_copy && g_copy_desc.Width == desc.Width && g_copy_desc.Height == desc.Height && g_copy_desc.SampleDesc.Count == desc.SampleDesc.Count &&
		     g_copy_desc.SampleDesc.Quality == desc.SampleDesc.Quality && g_copy_desc.MipLevels == desc.MipLevels && g_copy_desc.Format == group ) {
			device->Release( );
			return true;
		}

		release_copy( );
		if ( group == DXGI_FORMAT_UNKNOWN || desc.ArraySize != 1 ) {
			if ( !g_copy_failed_logged ) {
				g_copy_failed_logged = true;
				MESSAGE_ERROR( "[f_screen] depth: main depth fmt %d array %u not copyable", static_cast< int >( desc.Format ), desc.ArraySize );
			}
			device->Release( );
			return false;
		}

		D3D11_TEXTURE2D_DESC own{ };
		own.Width      = desc.Width;
		own.Height     = desc.Height;
		own.MipLevels  = desc.MipLevels;
		own.ArraySize  = 1;
		own.Format     = group;
		own.SampleDesc = desc.SampleDesc;
		own.Usage      = D3D11_USAGE_DEFAULT;
		own.BindFlags  = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DEPTH_STENCIL; /* msaa needs a target bind */

		D3D11_SHADER_RESOURCE_VIEW_DESC srv{ };
		srv.Format = read_view( group );
		if ( desc.SampleDesc.Count > 1 )
			srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
		else {
			srv.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE2D;
			srv.Texture2D.MipLevels = 1;
		}

		const bool ok = SUCCEEDED( device->CreateTexture2D( &own, nullptr, &g_copy ) ) && SUCCEEDED( device->CreateShaderResourceView( g_copy, &srv, &g_srv ) );
		device->Release( );
		if ( !ok ) {
			release_copy( );
			if ( !g_copy_failed_logged ) {
				g_copy_failed_logged = true;
				MESSAGE_ERROR( "[f_screen] depth: copy create failed ( %ux%u fmt %d x%u mips %u )", desc.Width, desc.Height, static_cast< int >( desc.Format ),
				               desc.SampleDesc.Count, desc.MipLevels );
			}
			return false;
		}

		g_copy_desc = own;
		MESSAGE_INFO( "[f_screen] depth: copy target %ux%u fmt %d -> %d x%u mips %u", own.Width, own.Height, static_cast< int >( desc.Format ),
		              static_cast< int >( group ), own.SampleDesc.Count, own.MipLevels );
		return true;
	}

	/* the binding of state ends now: credit its draws, copy main */
	void end_binding( ID3D11DeviceContext* context, context_state_t& state )
	{
		ID3D11Resource* const bound = state.m_bound;
		const int draws             = state.m_draws;
		state.m_draws               = 0;
		if ( !bound || !draws )
			return;

		note_draws( bound, draws );
		if ( bound != g_main.load( std::memory_order_relaxed ) )
			return;
		if ( g_frozen.load( std::memory_order_relaxed ) ) {
			++g_frozen_skips;
			return;
		}

		std::lock_guard lock( g_copy_lock );
		if ( !ensure_copy( bound ) )
			return;
		context->CopyResource( g_copy, bound );
		++g_copies;
	}

	/* binding gone without a new one ( clear state, list end, command list run ) */
	void drop_binding( context_state_t& state )
	{
		if ( state.m_bound )
			state.m_bound->Release( );
		state.m_bound  = nullptr;
		state.m_paused = false;
		state.m_draws  = 0;
	}

	bool skip( ID3D11DeviceContext* context )
	{
		return g_state.load( std::memory_order_relaxed ) != 1 || ( context == g_immediate && g_own.load( std::memory_order_relaxed ) );
	}

	void on_bind( ID3D11DeviceContext* context, ID3D11DepthStencilView* dsv )
	{
		if ( skip( context ) )
			return;
		context_state_t* const state = state_of( context );
		if ( !state )
			return;
		ID3D11Resource* const next = resource_of( dsv );
		if ( !next ) {
			state->m_paused = state->m_bound != nullptr;
			return;
		}
		state->m_paused = false;
		if ( next == state->m_bound )
			return;
		end_binding( context, *state );
		next->AddRef( );
		if ( state->m_bound )
			state->m_bound->Release( );
		state->m_bound = next;
	}

	void on_clear_depth( ID3D11DeviceContext* context, ID3D11DepthStencilView* dsv, const UINT flags, const float depth )
	{
		if ( skip( context ) || !( flags & D3D11_CLEAR_DEPTH ) )
			return;
		ID3D11Resource* const resource = resource_of( dsv );
		if ( !resource )
			return;
		if ( context_state_t* const state = state_of( context ); state && resource == state->m_bound )
			end_binding( context, *state );
		if ( resource == g_main.load( std::memory_order_relaxed ) ) {
			++g_clears;
			g_clear_value = depth;
			if ( g_copies.load( std::memory_order_relaxed ) > 0 ) {
				++g_mid_clears;
				g_frozen = true;
			}
		}
	}

	void on_list_end( ID3D11DeviceContext* context, const BOOL keep_state )
	{
		if ( skip( context ) )
			return;
		if ( context_state_t* const state = state_of( context ) ) {
			end_binding( context, *state );
			if ( !keep_state )
				drop_binding( *state );
		}
	}

	/* ---- detours ( k = which body ) ---- */

	struct flight_t {
		flight_t( ) { g_in_flight.fetch_add( 1, std::memory_order_acquire ); }
		~flight_t( ) { g_in_flight.fetch_sub( 1, std::memory_order_release ); }
	};

	template< int k >
	void STDMETHODCALLTYPE hk_targets( ID3D11DeviceContext* context, UINT count, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv )
	{
		const flight_t flight{ };
		on_bind( context, dsv );
		g_targets[ k ]( context, count, rtvs, dsv );
	}

	template< int k >
	void STDMETHODCALLTYPE hk_targets_uav( ID3D11DeviceContext* context, UINT count, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv, UINT uav_start,
	                                       UINT uav_count, ID3D11UnorderedAccessView* const* uavs, const UINT* initial )
	{
		const flight_t flight{ };
		if ( count != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL )
			on_bind( context, dsv );
		g_targets_uav[ k ]( context, count, rtvs, dsv, uav_start, uav_count, uavs, initial );
	}

	template< int k >
	void STDMETHODCALLTYPE hk_clear_depth( ID3D11DeviceContext* context, ID3D11DepthStencilView* dsv, UINT flags, FLOAT depth, UINT8 stencil )
	{
		const flight_t flight{ };
		on_clear_depth( context, dsv, flags, depth );
		g_clear_depth[ k ]( context, dsv, flags, depth, stencil );
	}

	/* immediate: the list runs over its bindings, restore false leaves them cleared */
	template< int k >
	void STDMETHODCALLTYPE hk_execute( ID3D11DeviceContext* context, ID3D11CommandList* list, BOOL restore )
	{
		const flight_t flight{ };
		on_list_end( context, restore );
		g_execute[ k ]( context, list, restore );
	}

	template< int k >
	void STDMETHODCALLTYPE hk_clear_state( ID3D11DeviceContext* context )
	{
		const flight_t flight{ };
		on_list_end( context, FALSE );
		g_clear_state[ k ]( context );
	}

	template< int k >
	HRESULT STDMETHODCALLTYPE hk_finish_list( ID3D11DeviceContext* context, BOOL restore, ID3D11CommandList** list )
	{
		const flight_t flight{ };
		on_list_end( context, restore );
		return g_finish_list[ k ]( context, restore, list );
	}

	bool hook_one( void* target, void* detour, void** original, const char* name, const int k )
	{
		const bool ok = MH_CreateHook( target, detour, original ) == MH_OK && MH_EnableHook( target ) == MH_OK;
		if ( ok && g_hooked_count < 12 )
			g_hooked[ g_hooked_count++ ] = target;
		MESSAGE_INFO( "[f_screen] depth: %s%s hook %s ( %p )", k ? "deferred " : "", name, ok ? "on" : "FAILED", target );
		return ok;
	}

	/* immediate body always ( except FinishCommandList: never valid there ), deferred body when it is its own */
	template< int slot, class fn_t, class detour_t >
	bool hook_slot( void** vt, void** dvt, fn_t( &original )[ 2 ], detour_t immediate_detour, detour_t deferred_detour, const char* name, const bool immediate = true )
	{
		if ( immediate && !hook_one( vt[ slot ], reinterpret_cast< void* >( immediate_detour ), reinterpret_cast< void** >( &original[ 0 ] ), name, 0 ) )
			return false;
		if ( dvt && ( !immediate || dvt[ slot ] != vt[ slot ] ) )
			return hook_one( dvt[ slot ], reinterpret_cast< void* >( deferred_detour ), reinterpret_cast< void** >( &original[ 1 ] ), name, 1 );
		return true;
	}

	void unhook( )
	{
		for ( int i = 0; i < g_hooked_count; ++i )
			MH_DisableHook( g_hooked[ i ] );
		for ( int i = 0; i < 2000 && g_in_flight.load( ) > 0; ++i )
			Sleep( 1 );
		Sleep( 5 );
	}
}

/* render thread, n_fx::g_lock held */
bool n_scene_depth::install( )
{
	if ( const int state = g_state.load( ) )
		return state > 0;
	g_state = -1;

	ID3D11Device* const device = n_fx::device( );
	g_immediate                = n_fx::context( );
	if ( !device || !g_immediate )
		return false;

	void** const vt               = *reinterpret_cast< void*** >( g_immediate );
	void** dvt                    = nullptr;
	ID3D11DeviceContext* deferred = nullptr;
	if ( SUCCEEDED( device->CreateDeferredContext( 0, &deferred ) ) && deferred )
		dvt = *reinterpret_cast< void*** >( deferred );

	/* a deferred body identical to the immediate one goes through hk_*< 0 > and g_*[ 0 ]: same code, same trampoline */
	const bool ok = hook_slot< k_slot_targets >( vt, dvt, g_targets, &hk_targets< 0 >, &hk_targets< 1 >, "OMSetRenderTargets" ) &&
	                hook_slot< k_slot_targets_uav >( vt, dvt, g_targets_uav, &hk_targets_uav< 0 >, &hk_targets_uav< 1 >, "OMSetRenderTargetsAndUAVs" ) &&
	                hook_slot< k_slot_clear_depth >( vt, dvt, g_clear_depth, &hk_clear_depth< 0 >, &hk_clear_depth< 1 >, "ClearDepthStencilView" ) &&
	                hook_slot< k_slot_clear_state >( vt, dvt, g_clear_state, &hk_clear_state< 0 >, &hk_clear_state< 1 >, "ClearState" ) &&
	                hook_slot< k_slot_execute >( vt, nullptr, g_execute, &hk_execute< 0 >, &hk_execute< 0 >, "ExecuteCommandList" ) &&
	                ( !dvt || hook_slot< k_slot_finish_list >( vt, dvt, g_finish_list, &hk_finish_list< 1 >, &hk_finish_list< 1 >, "FinishCommandList", false ) );
	if ( deferred )
		deferred->Release( );

	if ( !ok ) {
		unhook( );
		return false;
	}
	g_state = 1;
	return true;
}

/* draw hook, any recording thread */
void n_scene_depth::on_draw( ID3D11DeviceContext* context )
{
	if ( skip( context ) )
		return;
	if ( context_state_t* const state = state_of( context ); state && state->m_bound && !state->m_paused ) {
		++state->m_draws;
		if ( state->m_bound == g_main.load( std::memory_order_relaxed ) )
			note_range( context );
		++( context == g_immediate ? g_immediate_draws : g_other_draws );
	}
}

/* render thread, n_fx::g_lock held: main for next frame + log */
void n_scene_depth::on_present( const UINT width, const UINT height )
{
	if ( g_state.load( ) != 1 || !width || !height )
		return;

	/* exact hud target size first, else same aspect ( render scale / fsr draws 3d smaller ): the shader reads depth by uv */
	const auto fits = [ & ]( const D3D11_TEXTURE2D_DESC& desc, const bool exact ) {
		if ( exact )
			return desc.Width == width && desc.Height == height;
		const float aspect = static_cast< float >( width ) / static_cast< float >( height );
		return desc.Height >= height / 4 && desc.Width <= width * 2 &&
		       std::fabs( static_cast< float >( desc.Width ) / static_cast< float >( std::max( desc.Height, 1u ) ) - aspect ) < aspect * 0.01f;
	};

	candidate_t best{ }, scaled{ };
	candidate_t list[ k_candidates ]{ };
	int dropped = 0;
	{
		std::lock_guard lock( g_candidate_lock );
		for ( int i = 0; i < k_candidates; ++i ) {
			list[ i ]                    = g_candidates[ i ];
			const candidate_t& candidate = g_candidates[ i ];
			if ( candidate.m_resource && candidate.m_desc.ArraySize == 1 ) {
				const auto beats = [ & ]( const candidate_t& other ) {
					return n_scene_depth::prefer( candidate.m_desc.SampleDesc.Count, candidate.m_draws, other.m_desc.SampleDesc.Count, other.m_draws );
				};
				if ( fits( candidate.m_desc, true ) && beats( best ) )
					best = candidate;
				else if ( fits( candidate.m_desc, false ) && beats( scaled ) )
					scaled = candidate;
			}
			g_candidates[ i ] = { };
		}
		dropped   = g_dropped;
		g_dropped = 0;
	}

	g_main_scaled = scaled.m_resource && ( !best.m_resource || ( scaled.m_desc.SampleDesc.Count > 1 && best.m_desc.SampleDesc.Count == 1 ) );
	if ( g_main_scaled )
		best = scaled;
	if ( best.m_resource ) {
		g_main      = best.m_resource;
		g_main_desc = best.m_desc;
	}

	pick_range( );

	++g_totals.m_frames;
	g_totals.m_copies += g_copies.exchange( 0 );
	g_totals.m_clears += g_clears.exchange( 0 );
	g_totals.m_mid_clears += g_mid_clears.exchange( 0 );
	g_totals.m_immediate += g_immediate_draws.exchange( 0 );
	g_totals.m_other += g_other_draws.exchange( 0 );
	g_totals.m_frozen += g_frozen_skips.exchange( 0 );
	g_totals.m_main_draws += best.m_draws;
	g_frozen = false;

	const double now = std::chrono::duration< double >( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
	if ( now - g_last_log < 5.0 )
		return;
	g_last_log = now;

	const float frames = static_cast< float >( g_totals.m_frames );
	MESSAGE_INFO( "[f_screen] depth: main %p %ux%u%s fmt %d x%u mips %u bind 0x%x | per frame: main draws %.0f, copies %.2f, skipped after mid clear %.2f, "
	              "clears %.2f, mid clears %.2f ( value %.3f ), draws immediate %.0f other %.0f | blur used %d missing %d | target %ux%u",
	              static_cast< void* >( g_main.load( ) ), g_main_desc.Width, g_main_desc.Height, g_main_scaled ? " ( scaled )" : "",
	              static_cast< int >( g_main_desc.Format ), g_main_desc.SampleDesc.Count, g_main_desc.MipLevels, g_main_desc.BindFlags, g_totals.m_main_draws / frames,
	              g_totals.m_copies / frames, g_totals.m_frozen / frames, g_totals.m_clears / frames, g_totals.m_mid_clears / frames, g_clear_value.load( ),
	              g_totals.m_immediate / frames, g_totals.m_other / frames, g_totals.m_used, g_totals.m_missing, width, height );
	for ( const candidate_t& candidate : list )
		if ( candidate.m_resource && candidate.m_draws > 20 )
			MESSAGE_INFO( "[f_screen] depth:   seen %p %ux%u fmt %d x%u draws %d binds %d", static_cast< void* >( candidate.m_resource ), candidate.m_desc.Width,
			              candidate.m_desc.Height, static_cast< int >( candidate.m_desc.Format ), candidate.m_desc.SampleDesc.Count, candidate.m_draws, candidate.m_binds );
	if ( dropped )
		MESSAGE_INFO( "[f_screen] depth:   %d depths past the %d slot list", dropped, k_candidates );
	g_totals = { };
}

/* render thread at the hud point, n_fx::g_lock held. srv has its own ref */
bool n_scene_depth::get( view_t& out )
{
	out = { };
	if ( g_state.load( ) != 1 )
		return false;
	if ( g_replaced.m_srv ) {
		g_replaced.m_srv->AddRef( );
		out = g_replaced;
		return true;
	}

	/* main may still be bound on the immediate context: its last draws only reach the copy now */
	if ( context_state_t* const state = state_of( g_immediate ) )
		end_binding( g_immediate, *state );

	std::lock_guard lock( g_copy_lock );
	if ( !g_srv || g_copies.load( ) == 0 ) {
		++g_totals.m_missing;
		return false;
	}
	++g_totals.m_used;
	g_srv->AddRef( );
	out.m_srv     = g_srv;
	out.m_width   = g_copy_desc.Width;
	out.m_height  = g_copy_desc.Height;
	out.m_samples = g_copy_desc.SampleDesc.Count;
	return true;
}

void n_scene_depth::replace( ID3D11ShaderResourceView* srv, const UINT width, const UINT height )
{
	g_replaced = { srv, width, height, 1 };
}

void n_scene_depth::range( float& low, float& high )
{
	low  = g_range.m_low;
	high = g_range.m_high;
}

float n_scene_depth::gun_slice( )
{
	return g_gun_slice;
}

void n_scene_depth::own( const bool on )
{
	g_own = on;
}

/* unload thread. the state flip waits out an install running under the lock */
void n_scene_depth::shutdown( )
{
	int was = 0;
	{
		std::lock_guard lock( n_fx::g_lock );
		was = g_state.exchange( -1 );
	}
	if ( was == 1 )
		unhook( );
	g_main = nullptr;
	for ( context_state_t& state : g_contexts )
		drop_binding( state );
	std::lock_guard lock( g_copy_lock );
	release_copy( );
}
