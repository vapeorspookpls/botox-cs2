#pragma once
#include <cstdint>

#include "../screen/draw_hook.h"

/* amphs grenade colors: smoke tint ( smoke_volume.vmat copy ), molotov tint ( C_Inferno effect name -> tintable copy, cp 16 ),
   he explosion tint ( stock vpcf binding data -> tintable copy ), smoke transparency + flash color ( d3d11 around one scene layer draw ) */
namespace n_vp_grenadefx
{
	/* f_world::setup: CRenderBatchList::Begin hook + shader prefetch */
	void setup( );
	/* f_world::on_frame_stage, first line ( handles m_unloading itself ): stage 7 = smoke material, molotov, explosion */
	void on_frame_stage( int stage );
	/* f_world::on_level_shutdown: stock data back before the resource system unloads the map */
	void on_level_shutdown( );
	/* f_world::shutdown, unload thread: vtable slot / bindings back if the game thread never ran the restore */
	void shutdown( );

	/* view.cpp hk_draw_flash, right before each call of the original: reads the view pawn flash alphas */
	void on_draw_flash( );

	/* f_screen::on_render, render thread, n_fx::g_lock held, after n_fx::acquire */
	void on_present( );
	/* draw_hook.cpp dispatch ( DrawIndexed / DrawIndexedInstanced ) + own Draw / DrawInstanced hooks, any recording thread */
	void before_draw( ID3D11DeviceContext* context );
	void after_draw( ID3D11DeviceContext* context, const n_draw_hook::redraw_t& redraw );
	/* f_screen::shutdown, unload thread, BEFORE it takes n_fx::g_lock */
	void render_shutdown( );

	/* ---- internal ---- */
	/* vtable of a class by its RTTI name ( offset 0 locator ), 0 = not found */
	std::uintptr_t rtti_vtable( const char* module_name, const char* type_name );
	/* CRenderBatchList::Begin once our hook is on ( prologue patched: rescanning it fails ), 0 = not hooked */
	std::uintptr_t begin_address( );

	/* render thread ( vp_grenadefx_layers.cpp drives these ) */
	namespace smoke_alpha
	{
		bool is_final_layer( const char* name );
		void preload( );
		void on_present( );
		bool wants( );
		/* how much of the smoke stays on screen, 1 = all */
		float opacity( );
		void on_layer( bool final_pass );
		void before_draw( ID3D11DeviceContext* context );
		void after_draw( ID3D11DeviceContext* context );
		void release( );
	}

	namespace flash_color
	{
		bool is_overlay_layer( const char* name );
		void preload( );
		void set_alphas( float overlay, float screenshot );
		void note_layer_view( bool main );
		bool wants_layer_dump( );
		void on_present( );
		bool wants( );
		void on_layer( bool overlay );
		void before_draw( ID3D11DeviceContext* context );
		void after_draw( ID3D11DeviceContext* context );
		void release( );
	}
}
