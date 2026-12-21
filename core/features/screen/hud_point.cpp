#include "blind_wire.h"
#include "draw_hook.h"
#include "fx.h"
#include "scene_cover.h"
#include "motion_blur_math.h"
#include "../world/vp_sky.h"
#include "../world/vp_rain.h"

#include "../../hooks/hooks.h"
#include "../../utils/utils.h"
#include "../../../valve/math/math.h"

#include "../../../ext/minhook/minhook.h"

#include <chrono>
#include <cstring>

bool view_flip_wanted( );                         // view/screen_pass.cpp
bool view_flip_hud_point( n_fx::frame_t& frame ); // view/screen_pass.cpp

/* exact spot between the finished 3d picture and the panorama hud ( RE 12-13, 1.42.0.1 ):
   engine2 CGameUIService builds the "GameUI" view as pre ui callbacks -> panorama -> final callbacks. our pre ui callback runs while command lists
   are recorded: it keeps the layer's render target ( the game binds lazily at its first draw, so it is not bound yet ) and records one impossible
   scissor rect. rendersystemdx11 replays that 1:1 as RSSetScissorRects on the immediate context, our hook swallows it and draws there.
   tools/hud_point_sig_check.py checks the slots */
namespace
{
	constexpr int k_slot_add_callback     = 35; /* CGameUIService ( int list, callback*, int order ) */
	constexpr int k_slot_remove_callback  = 36; /* CGameUIService ( int list, callback* ) */
	constexpr int k_list_pre_ui           = 0;
	constexpr int k_slot_context_scissors = 16; /* IRenderContext ( int count, rect_t* ) */
	constexpr int k_slot_context_target   = 3;  /* IRenderContext, reads its bound rtv list: cmp qword [ r14 + rcx + disp32 ], 0 at + 0x20 */
	constexpr int k_slot_d3d_scissors     = 45; /* ID3D11DeviceContext::RSSetScissorRects */

	constexpr std::uint8_t k_add_bytes[]     = { 0x48, 0x83, 0xEC, 0x38, 0x83, 0xFA, 0x03, 0x0F, 0x87 };
	constexpr std::uint8_t k_remove_bytes[]  = { 0x83, 0xFA, 0x03, 0x0F, 0x87 };
	constexpr std::uint8_t k_scissor_bytes[] = { 0x40, 0x55, 0x48, 0x81, 0xEC, 0xC0, 0x00, 0x00, 0x00, 0x48, 0x8D, 0x6C, 0x24, 0x20 };

	constexpr std::uint8_t k_target_bytes[]  = { 0x49, 0x83, 0xBC, 0x0E };
	constexpr int k_target_code           = 0x20;

	/* game side rect = x, y, w, h. y = k_mark_y - target slot */
	struct rect_t {
		int x, y, w, h;
	};
	constexpr int k_mark_x = -31337, k_mark_y = -4242, k_mark_w = 777, k_mark_h = 77;

	/* recorded targets, one ref each until their mark replays. hud point ones first, then the ones from right before the game's crosshair */
	constexpr int k_targets = 4;
	std::atomic< ID3D11RenderTargetView* > g_targets[ k_targets * 2 ]{ };
	/* view proj read while this frame records ( the hud point replays later, the game thread may be on the next frame by then ) */
	float g_view_proj[ k_targets ][ 4 ][ 4 ]{ };
	bool g_view_proj_ok[ k_targets ]{ };
	n_vp_sky::scope_t g_scope[ k_targets ]{ };
	std::atomic< unsigned > g_next{ 0 }, g_next_crosshair{ 0 };

	int mark_slot( const D3D11_RECT& r )
	{
		const long slot = k_mark_y - r.top;
		return r.left == k_mark_x && r.right == k_mark_x + k_mark_w && r.bottom - r.top == k_mark_h && slot >= 0 && slot < k_targets * 2 ? static_cast< int >( slot ) : -1;
	}

	void put_target( const int slot, ID3D11RenderTargetView* rtv )
	{
		if ( ID3D11RenderTargetView* const old = g_targets[ slot ].exchange( rtv ) )
			old->Release( );
	}

	using scissors_fn = void( STDMETHODCALLTYPE* )( ID3D11DeviceContext*, UINT, const D3D11_RECT* );
	scissors_fn g_original[ 2 ]{ };
	void* g_hooked_fn[ 2 ]{ };
	std::atomic< int > g_hook{ 0 }; /* 0 not tried, 1 on, -1 failed */
	std::atomic< int > g_in_flight{ 0 };

	std::atomic< bool > g_stop{ false }, g_removed{ false };
	std::atomic< int > g_asked{ 0 }, g_recorded{ 0 }, g_no_target{ 0 };
	int g_registered = 0; /* game thread: 0 not tried, 1 on, -1 failed */
	void* g_service  = nullptr;

	bool wanted( ) { return n_vp_sky::wanted( ) || n_motion_blur::wanted( ) || view_flip_wanted( ) || n_reflections::wanted( ) || n_ambient_occlusion::wanted( ) || n_depth_fx::wanted( ) || n_vp_rain::droplets_wanted( ) || n_blind_wire::wanted( ); }

	/* blind wire: callback + hook in place before the first flash, its frames only cost something while blind */
	bool armed( ) { return wanted( ) || n_blind_wire::enabled( ); }

	/* render thread */
	bool g_done = false, g_flipped = false;
	int g_presents = 0, g_seen = 0, g_drawn = 0, g_refused = 0;
	D3D11_TEXTURE2D_DESC g_desc{ };
	double g_last_log = 0.0;

	double seconds( )
	{
		return std::chrono::duration< double >( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
	}

	void* slot( void* object, const int index )
	{
		return ( *static_cast< void*** >( object ) )[ index ];
	}

	/* recording thread: target bound in this render context, with a ref. nullptr = none, or the context is not the one we know */
	ID3D11RenderTargetView* bound_target( void* context )
	{
		static std::atomic< void* > s_good{ nullptr };
		static std::atomic< int > s_offset{ 0 };
		static std::atomic< bool > s_logged{ false };

		void* const scissors = slot( context, k_slot_context_scissors );
		if ( scissors != s_good.load( ) ) {
			const auto* const code = static_cast< const std::uint8_t* >( slot( context, k_slot_context_target ) ) + k_target_code;
			if ( std::memcmp( scissors, k_scissor_bytes, sizeof( k_scissor_bytes ) ) != 0 || std::memcmp( code, k_target_bytes, sizeof( k_target_bytes ) ) != 0 ) {
				if ( !s_logged.exchange( true ) )
					MESSAGE_ERROR( "[f_screen] hud point: render context slots changed ( %p ), screen passes off", scissors );
				return nullptr;
			}
			int offset = 0;
			std::memcpy( &offset, code + sizeof( k_target_bytes ), sizeof( offset ) );
			s_offset = offset;
			s_good   = scissors;
		}

		auto* const rtv = *reinterpret_cast< ID3D11RenderTargetView** >( static_cast< std::uint8_t* >( context ) + s_offset.load( ) );
		if ( !rtv ) {
			++g_no_target;
			return nullptr;
		}
		rtv->AddRef( );
		return rtv;
	}

	void record_mark( void* context, const int index )
	{
		rect_t mark{ k_mark_x, k_mark_y - index, k_mark_w, k_mark_h };
		reinterpret_cast< void( __fastcall* )( void*, int, rect_t* ) >( slot( context, k_slot_context_scissors ) )( context, 1, &mark );
	}

	/* CCsgoCrosshairTileRenderer vtable[ 0 ] ( client 0x1213f30, 1.42.0.1 ), recording thread, same arguments as callback_t::render. its layer comes
	   from CRenderingPipelineCsgo::AddLayersToView = the crosshair is in the picture long before the hud point */
	using crosshair_fn = void( __fastcall* )( void*, void*, void*, void* );
	crosshair_fn o_crosshair = nullptr;

	void __fastcall hk_crosshair( void* self, void* view, void* context, void* layer )
	{
		if ( context && !g_stop && g_hook.load( ) == 1 && n_reflections::wanted( ) && n_fx::in_game( ) )
			if ( ID3D11RenderTargetView* const rtv = bound_target( context ) ) {
				const int index = k_targets + static_cast< int >( g_next_crosshair.fetch_add( 1 ) % k_targets );
				put_target( index, rtv );
				record_mark( context, index );
			}
		o_crosshair( self, view, context, layer );
	}

	struct callback_t {
		/* 0 = draw this frame, 1 = skip, 2 = engine drops us from its list */
		virtual int status( )
		{
			if ( g_stop ) {
				g_removed = true;
				return 2;
			}
			++g_asked;
			return g_hook.load( ) == 1 && wanted( ) && n_fx::in_game( ) ? 0 : 1;
		}

		/* recording thread */
		virtual void render( void*, void* context, void* )
		{
			ID3D11RenderTargetView* const rtv = bound_target( context );
			if ( !rtv )
				return;
			const int index = static_cast< int >( g_next.fetch_add( 1 ) % k_targets );
			const auto* const matrix = Math::ViewMatrix( );
			if ( matrix )
				std::memcpy( g_view_proj[ index ], *matrix, sizeof( g_view_proj[ index ] ) );
			g_view_proj_ok[ index ] = matrix != nullptr;
			g_scope[ index ]        = n_vp_sky::take_scope( );
			put_target( index, rtv ); /* publishes the matrix + scope above */

			record_mark( context, index );
			++g_recorded;
		}
	} g_callback;

	void on_mark( ID3D11DeviceContext* context, const int slot )
	{
		ID3D11RenderTargetView* const rtv = g_targets[ slot ].exchange( nullptr );
		if ( !rtv )
			return;

		std::lock_guard lock( n_fx::g_lock );
		if ( slot >= k_targets ) {
			if ( n_fx::g_dead || g_done || context != n_fx::context( ) )
				rtv->Release( );
			else
				n_reflections::before_crosshair( context, rtv );
			return;
		}
		++g_seen;
		if ( n_fx::g_dead || g_done || context != n_fx::context( ) ) {
			rtv->Release( );
			return;
		}
		g_done = true;

		const n_fx::state_guard_t guard( context );
		n_fx::frame_t frame{ };
		if ( !n_fx::begin_frame( frame, context, rtv ) ) {
			++g_refused;
			return;
		}
		frame.m_back->GetDesc( &g_desc );
		g_desc.SampleDesc.Count = frame.m_samples; /* m_back is the 1x copy with aa on, log the game's */

		n_fx::gpu_mark( "scene" );
		n_scene_depth::own( true );
		n_reflections::find_crosshair( frame );
		/* smoke, flash white and sniper lens are in the picture, depth has none of them: depth passes run under them */
		const n_vp_sky::scope_t& scope = g_scope[ slot ];
		n_scene_cover::open( frame, scope, false );
		/* live sky first: the back of the scene, every later pass takes it along */
		if ( n_vp_sky::wanted( ) )
			n_vp_sky::run( frame, g_view_proj_ok[ slot ] ? g_view_proj[ slot ] : nullptr, scope );
		n_fx::gpu_mark( "live sky" );
		/* everything below rebuilds world points from depth */
		if ( g_view_proj_ok[ slot ] ) {
			float low = 0.f, high = 1.f;
			n_scene_depth::range( low, high );
			n_motion_blur_math::fold_depth_range( g_view_proj[ slot ], low, high );
		}
		const float( *const view_proj )[ 4 ] = g_view_proj_ok[ slot ] ? g_view_proj[ slot ] : nullptr;
		const auto reflections = [ & ] {
			if ( n_reflections::wanted( ) )
				n_reflections::run( frame, view_proj, scope );
			n_fx::gpu_mark( "reflections" );
		};
		/* live sky + reflections know the lens, the others get a picture and depth they need not know it for */
		const bool lens = scope.m_on && ( n_ambient_occlusion::wanted( ) || n_depth_fx::wanted( ) );
		if ( lens ) {
			reflections( );
			n_scene_cover::close( frame );
			n_scene_cover::bend_depth( frame, scope );
			n_scene_cover::open( frame, scope, true );
		}
		n_depth_fx::run( frame, view_proj, n_depth_fx::e_pass::view );
		n_fx::gpu_mark( "depth view" );
		/* reflections + ao: part of the scene, blur takes them along */
		if ( !lens )
			reflections( );
		if ( n_ambient_occlusion::wanted( ) )
			n_ambient_occlusion::run( frame, view_proj );
		n_fx::gpu_mark( "ao" );
		/* fog before distort: it bends with the picture its depth belongs to */
		n_depth_fx::run( frame, view_proj, n_depth_fx::e_pass::fog );
		n_fx::gpu_mark( "adaptive fog" );
		n_depth_fx::run( frame, view_proj, n_depth_fx::e_pass::warp );
		n_fx::gpu_mark( "depth distort" );
		n_scene_cover::close( frame );
		n_scene_cover::unbend_depth( );
		n_fx::gpu_mark( "cover" );
		n_motion_blur::set_view_proj( view_proj );
		if ( n_motion_blur::wanted( ) && n_motion_blur::run( frame ) )
			++g_drawn;
		n_fx::gpu_mark( "motion blur" );
		/* after the blur: lines stay sharp, blur history never sees them */
		if ( n_blind_wire::wanted( ) )
			n_blind_wire::run( frame, view_proj );
		n_scene_depth::own( false );
		n_fx::gpu_mark( "blind wire" );
		/* lens rain after the blur: drops stay sharp */
		if ( n_vp_rain::droplets_wanted( ) )
			n_vp_rain::droplets_run( frame );
		n_fx::gpu_mark( "rain droplets" );
		/* last: blur history stays in game space */
		g_flipped = view_flip_hud_point( frame );
		n_fx::gpu_mark( "flip world" );
		n_fx::end_frame( frame );
	}

	template< int k >
	void STDMETHODCALLTYPE hk_scissors( ID3D11DeviceContext* context, const UINT count, const D3D11_RECT* rects )
	{
		g_in_flight.fetch_add( 1, std::memory_order_acquire );
		if ( const int slot = count == 1 && rects ? mark_slot( *rects ) : -1; slot >= 0 )
			on_mark( context, slot );
		else
			g_original[ k ]( context, count, rects );
		g_in_flight.fetch_sub( 1, std::memory_order_release );
	}

	bool hook( const int k, void* target, void* detour )
	{
		g_hooked_fn[ k ] = target;
		return MH_CreateHook( target, detour, reinterpret_cast< void** >( &g_original[ k ] ) ) == MH_OK && MH_EnableHook( target ) == MH_OK;
	}
}

void n_hud_point::setup( )
{
	HooksManager::CreateHook( "CrosshairTileRender", "client.dll",
	                          "4C 89 4C 24 ? 4C 89 44 24 ? 48 89 4C 24 ? 55 56 41 55 48 8D 6C 24 ? 48 81 EC ? ? ? ? 83 79 10 00", false, &o_crosshair,
	                          reinterpret_cast< void* >( hk_crosshair ) );
}

bool n_hud_point::flipped( ) { return g_flipped; }

void n_hud_point::on_present( )
{
	g_done = g_flipped = false;
	n_blind_wire::on_present( );
	if ( !armed( ) || !n_fx::in_game( ) )
		return;

	if ( ( n_vp_sky::wanted( ) || n_motion_blur::wants_depth( ) || n_reflections::wanted( ) || n_ambient_occlusion::wanted( ) || n_depth_fx::wanted( ) || n_blind_wire::wanted( ) ) && n_draw_hook::install( ) && n_scene_depth::install( ) )
		n_scene_depth::on_present( g_desc.Width, g_desc.Height );

	if ( !g_hook.load( ) ) {
		void* const immediate         = slot( n_fx::context( ), k_slot_d3d_scissors );
		void* deferred                = nullptr;
		ID3D11DeviceContext* recorder = nullptr;
		if ( SUCCEEDED( n_fx::device( )->CreateDeferredContext( 0, &recorder ) ) && recorder ) {
			deferred = slot( recorder, k_slot_d3d_scissors );
			recorder->Release( );
		}

		const bool ok = hook( 0, immediate, reinterpret_cast< void* >( &hk_scissors< 0 > ) ) &&
		                ( !deferred || deferred == immediate || hook( 1, deferred, reinterpret_cast< void* >( &hk_scissors< 1 > ) ) );
		MESSAGE_INFO( "[f_screen] hud point: RSSetScissorRects hook %s", ok ? "on" : "FAILED" );
		g_hook = ok ? 1 : -1;
	}

	++g_presents;
	const double now = seconds( );
	if ( now - g_last_log < 5.0 )
		return;
	g_last_log = now;
	MESSAGE_INFO( "[f_screen] hud point: %d presents | engine asked %d, no target %d, recorded %d, reached d3d %d, refused %d, blur drawn %d | target %ux%u fmt %d x%u | blend weight %.2f",
	              g_presents, g_asked.exchange( 0 ), g_no_target.exchange( 0 ), g_recorded.exchange( 0 ), g_seen, g_refused, g_drawn, g_desc.Width, g_desc.Height, static_cast< int >( g_desc.Format ),
	              g_desc.SampleDesc.Count, n_motion_blur::last_weight( ) );
	g_presents = g_seen = g_drawn = g_refused = 0;
}

/* game thread = the one that walks the callback list */
void n_hud_point::on_override_view( )
{
	if ( g_registered || g_stop || !armed( ) )
		return;

	g_registered         = -1;
	const HMODULE engine = GetModuleHandleA( "engine2.dll" );
	const auto create    = engine ? reinterpret_cast< void* ( * )( const char*, int* ) >( GetProcAddress( engine, "CreateInterface" ) ) : nullptr;
	g_service            = create ? create( "GameUIService_001", nullptr ) : nullptr;
	if ( !g_service || std::memcmp( slot( g_service, k_slot_add_callback ), k_add_bytes, sizeof( k_add_bytes ) ) != 0 ||
	     std::memcmp( slot( g_service, k_slot_remove_callback ), k_remove_bytes, sizeof( k_remove_bytes ) ) != 0 ) {
		MESSAGE_ERROR( "[f_screen] hud point: GameUIService_001 %p callback slots changed, motion blur off", g_service );
		return;
	}

	reinterpret_cast< void( __fastcall* )( void*, int, callback_t*, int ) >( slot( g_service, k_slot_add_callback ) )( g_service, k_list_pre_ui, &g_callback, 0 );
	g_registered = 1;
	MESSAGE_INFO( "[f_screen] hud point: pre ui callback added" );
}

/* unload thread, n_fx::g_lock NOT held: a mark in flight takes it */
void n_hud_point::shutdown( )
{
	g_stop = true;
	if ( g_registered == 1 ) {
		for ( int i = 0; i < 50 && !g_removed; ++i )
			Sleep( 10 );
		if ( !g_removed )
			reinterpret_cast< void( __fastcall* )( void*, int, callback_t* ) >( slot( g_service, k_slot_remove_callback ) )( g_service, k_list_pre_ui, &g_callback );
		Sleep( 100 ); /* frames already recorded still carry marks */
	}

	if ( g_hook.exchange( -1 ) == 1 ) {
		for ( void* const target : g_hooked_fn )
			if ( target )
				MH_DisableHook( target );
		for ( int i = 0; i < 1000 && g_in_flight.load( ) > 0; ++i )
			Sleep( 1 );
		Sleep( 5 );
	}

	for ( int i = 0; i < k_targets * 2; ++i )
		put_target( i, nullptr );
}
