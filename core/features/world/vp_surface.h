#pragma once
#include <cstdint>
#include <functional>
#include <string>

/* Mori world: model wetness, model frosting, map wireframe */
namespace n_vp_surface
{
	/* f_world::setup: UpdateShaderParam + frost update detours */
	void setup( );
	/* f_world::on_frame_stage, first line ( handles m_unloading itself ): var snapshot, stage 7 = surface materials */
	void on_frame_stage( int stage );
	void on_level_init( const char* map );
	void on_level_shutdown( );
	/* unload thread, f_world::shutdown: joins the archive worker */
	void shutdown( );

	/* client UpdateShaderParam ( 0x18016a960 ) body, any thread: writes the 4-float value in place */
	void on_shader_param( std::uint32_t hash, float* value );

	/* scenesystem DrawArray hooks, render workers. submit( list, count ) = the hook's own original draw.
	   draws the list, then the wire-eligible runs again with the wire material */
	using submit_t = std::function< void( void* list, int count ) >;
	bool active( );
	void draw( void* list, int count, const submit_t& submit );

	/* menu text */
	std::string status( );
}
