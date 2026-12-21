#include "../features.h"
#include "fx.h"
#include "blind_wire.h"
#include "scene_cover.h"
#include "../world/vp_rain.h"
#include "../world/vp_grenadefx.h"
#include "../esp/inner_glow.h"
#include "../materials/sheen_draw.h"
#include "../world/vp_sky.h"

#include "../../../valve/structs/c_view_setup.h"

bool view_flip_image( n_fx::frame_t& frame, int slot ); // view/screen_pass.cpp

void f_screen::setup( )
{
	/* heavy shaders compile off thread now, never on the frame a pass turns on */
	n_motion_blur::preload( );
	n_reflections::preload( );
	n_ambient_occlusion::preload( );
	n_depth_fx::preload( );
	n_blind_wire::preload( );
	n_scene_cover::preload( );
	n_vp_sky::preload( );
	n_bloom::preload( );
	n_color_correction::preload( );
	n_screen_blur::preload( );
	n_vp_rain::droplets_preload( );
	n_hud_point::setup( );
}

/* unload thread, Present can be mid pass: the lock waits it out, g_dead stops the next one */
void f_screen::shutdown( )
{
	n_vp_grenadefx::render_shutdown( );
	n_hud_point::shutdown( );
	n_scene_depth::shutdown( );

	std::lock_guard lock( n_fx::g_lock );
	n_fx::g_dead = true;

	n_motion_blur::release( );
	n_reflections::release( );
	n_ambient_occlusion::release( );
	n_depth_fx::release( );
	n_scene_cover::release( );
	n_blind_wire::release( );
	n_vp_sky::release( );
	n_vp_rain::droplets_release( );
	n_color_correction::release( );
	n_bloom::release( );
	n_screen_blur::release( );
	n_sheen_draw::release( );
	n_inner_glow::release( );
	n_fx::release( );
}

void f_screen::on_frame_stage( int ) { }

void f_screen::on_override_view( CViewSetup* setup )
{
	if ( !setup )
		return;

	n_fx::mark_in_game( );

	const float origin[ 3 ] = { setup->Origin.x, setup->Origin.y, setup->Origin.z };
	const float angles[ 3 ] = { setup->Angles.x, setup->Angles.y, setup->Angles.z };
	n_motion_blur::on_override_view( origin, angles );
	n_depth_fx::on_override_view( );
	n_hud_point::on_override_view( );
}

void f_screen::on_paint( ) { }

/* csgo order ( do_post_screen_space_effects ): player glow passes, bloom, colour last */
void n_fx::run_chain( frame_t& frame )
{
	gpu_mark( "start" );

	n_sheen_draw::run( frame );

	n_inner_glow::run( frame );
	gpu_mark( "inner glow" );

	n_bloom::run( frame );
	gpu_mark( "bloom" );
	n_color_correction::run( frame );
	gpu_mark( "color" );
	/* last: the game's flash white is in the picture by now */
	n_blind_wire::run_late( frame );
	gpu_mark( "blind wire late" );
}

/* render thread, inside the imgui frame before RenderDrawData */
void f_screen::on_render( ImDrawList* )
{
	std::lock_guard lock( n_fx::g_lock );
	if ( n_fx::g_dead || !n_fx::acquire( ) )
		return;

	n_fx::gpu_present( );
	const bool flipped = n_hud_point::flipped( );
	n_hud_point::on_present( );
	n_vp_grenadefx::on_present( );

	const n_fx::state_guard_t guard( n_fx::context( ) );

	n_fx::frame_t frame{ };
	if ( !n_fx::begin_frame( frame ) )
		return;
	if ( n_fx::in_game( ) ) {
		/* glow / sheen masks are game space: unmirror around them, the double flip leaves the hud as drawn */
		const bool unflip = flipped && view_flip_image( frame, 1 );
		n_fx::run_chain( frame );
		if ( unflip )
			view_flip_image( frame, 1 );
	}
	n_fx::end_frame( frame );
}

void f_screen::on_create_move( CUserCmd* ) { }
void f_screen::on_event( void*, const char* ) { }
void f_screen::on_level_init( const char* ) { }
void f_screen::on_level_shutdown( ) { }
