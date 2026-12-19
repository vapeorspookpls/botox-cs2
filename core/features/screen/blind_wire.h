#pragma once
#include <memory>

namespace n_vp_mapgeo { struct PreparedGeometry; }
namespace n_fx { struct frame_t; }

/* map edges over the picture while the view is inside a smoke or flashed. the smoke / flash itself stays.
   map collision only: no players, no doors */
namespace n_blind_wire
{
	/* either toggle on */
	bool enabled( );
	/* game thread, every paint: this map's geometry ( nullptr = none ) + the view pawn's smoke / flash alpha */
	void update( std::shared_ptr< const n_vp_mapgeo::PreparedGeometry > map );
	/* blind now and the map is on the gpu */
	bool wanted( );
	void preload( );
	/* render thread, lock held, every Present: map upload / release, never on the frame a flash hits */
	void on_present( );
	/* render thread at the hud point, lock held */
	bool run( n_fx::frame_t& frame, const float ( *view_proj )[ 4 ] );
	void release( );
}
