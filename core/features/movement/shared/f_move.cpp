#include "feature_api.h"
#include "f_move_compat.h"
#include "../head_surf/head_lips.h"

#include "../../../menu/menu_deps.h"
#include "../../practice/practice.h"

#include <optional>

/* f_move: botox module around the movement ( Movement::Run / RunPost / RunLast / NoteSent per cmd, Paint on the game
   thread into the render stack, trick sound file names synced on the render thread ) + the trace practice still uses */
namespace
{
	std::atomic< bool > s_unload_done{ false };

	struct filter_cache_t {
		std::optional< CTraceFilter > filter{ };
		C_CSPlayerPawn* pawn     = nullptr;
		std::uint64_t mask       = 0;
		unsigned long long built = 0;

		CTraceFilter* get( const std::uint64_t want )
		{
			const unsigned long long now = GetTickCount64( );
			if ( !filter || pawn != Globals::LocalPlayerPawn || mask != want || now - built > 2000 ) {
				filter.emplace( Globals::LocalPlayerPawn, want, 3, static_cast< std::uint16_t >( 15 ) );
				pawn  = Globals::LocalPlayerPawn;
				mask  = want;
				built = now;
			}
			return &*filter;
		}
	};
	filter_cache_t s_filters[ 2 ];

	bool seh_trace( const Vector3D* from, const Vector3D* to, CHullRay* ray, CTraceFilter* filter, CGameTrace* out, bool* hit )
	{
		__try {
			*hit = TraceManager::TraceShape( *from, *to, reinterpret_cast< CRay* >( ray ), filter, out );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool shape( const Vector3D& from, const Vector3D& to, CHullRay& ray, CGameTrace& out, const std::uint64_t mask )
	{
		out = CGameTrace{ };
		if ( !Globals::LocalPlayerPawn ) {
			out.Fraction = 1.f;
			return false;
		}
		CTraceFilter* filter = s_filters[ mask == MASK_PLAYERSOLID_BRUSHONLY ? 0 : 1 ].get( mask );
		bool hit             = false;
		if ( !seh_trace( &from, &to, &ray, filter, &out, &hit ) ) {
			out          = CGameTrace{ };
			out.Fraction = 1.f;
			return false;
		}
		/* the engine returns "hit something", not "worked": false = clear path */
		if ( !hit ) {
			out          = CGameTrace{ };
			out.Fraction = 1.f;
			out.Start    = from;
			out.End      = to;
			return false;
		}
		/* start solid lives at +0xbb ( 0x180a19cc8: hit = fraction < 1 || [trace+0xbb] ), CGameTrace::AllSolid +0xb6 is not it */
		out.AllSolid = reinterpret_cast< const std::uint8_t* >( &out )[ 0xBB ] != 0;
		return true;
	}
}

void f_move::setup( )
{
	MESSAGE_INFO( "[movement] movement up: AirMove hook %p, trials %s", reinterpret_cast< void* >( AirProbe::oAirMove ),
	              AirProbe::oAirMove ? "with the air probe" : "without the air probe (texturebug wide search off)" );
}

void f_move::shutdown( )
{
	/* the game thread puts cl_tickpacket_desired_queuelength back on its next on_paint ( risebug ) */
	for ( int i = 0; i < 100 && !s_unload_done; i++ )
		Sleep( 10 );
	Movement::StopTrickSounds( );
}

void f_move::on_frame_stage( int ) { }
void f_move::on_override_view( CViewSetup* ) { }

void f_move::on_paint( )
{
	if ( g_ctx.m_unloading ) {
		if ( !s_unload_done ) {
			Variables::Misc::RiseBug = false;
			s_unload_done = true;
		}
		return;
	}

	MoveVars::Sync( );
	Movement::Paint( );
}

void f_move::on_render( ImDrawList* )
{
	if ( g_ctx.m_unloading )
		return;
	Movement::SyncTrickSoundFiles( );
}

void f_move::on_create_move( CUserCmd* cmd )
{
	if ( g_ctx.m_unloading || !cmd )
		return;

	/* recorder live replay: binds read in here come from a playing route, and are noted while recording */
	n_practice::rec_feat_scope_t feat_scope;
	MoveVars::Sync( );
	HeadLips::TickBake( );
	Movement::Run( cmd );
	Movement::RunPost( cmd );
	Movement::RunLast( cmd );
}

void f_move::on_event( void*, const char* ) { }
void f_move::on_level_init( const char* ) { MovementInternal::CornerStuckLevelInit( ); }
void f_move::on_level_shutdown( ) { }

/* ---- practice compat ---- */

bool f_move::trace_line( const Vector3D& from, const Vector3D& to, CGameTrace& out, const std::uint64_t mask )
{
	CHullRay ray{ };
	return shape( from, to, ray, out, mask );
}

