#pragma once
#include "draw_hook.h"

namespace n_fx { struct frame_t; }
namespace n_vp_sky { struct scope_t; }

/* what the game lays over the 3d picture before the hud point and depth knows nothing of: smoke, the view inside smoke, flash white, sniper lens.
   every pass that reads depth runs between open and close */
namespace n_scene_cover
{
	enum class e_layer { none, smoke, inside_smoke, white };

	void preload( );
	/* a pass that reads depth is on */
	bool wants( );
	bool is_inside_layer( const char* name );
	/* render thread, vp_grenadefx_layers.cpp: scene layer whose draws come next */
	void on_layer( e_layer layer );
	/* render thread, game pipeline still bound: same draw once more into our masks */
	void after_draw( ID3D11DeviceContext* context, const n_draw_hook::redraw_t& redraw );
	void on_present( );

	/* render thread at the hud point, lock held. open: flash white ( + lens darkness with undo_lens ) taken off the picture.
	   close: what the passes changed goes back under smoke, lens and white. nothing over the scene = both free */
	void open( n_fx::frame_t& frame, const n_vp_sky::scope_t& scope, bool undo_lens );
	void close( n_fx::frame_t& frame );
	/* scene depth as seen through the lens for every n_scene_depth::get until unbend */
	void bend_depth( n_fx::frame_t& frame, const n_vp_sky::scope_t& scope );
	void unbend_depth( );
	void release( );
}
