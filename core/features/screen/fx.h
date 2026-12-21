#pragma once
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <d3d11.h>

#include <atomic>
#include <initializer_list>
#include <mutex>
#include <string>

#include "gun_sample.h"
#include "../world/vp_sky.h"

/* d3d11 screen pass plumbing. every call below: render thread, under n_fx::g_lock, n_fx::g_dead false */
namespace n_fx
{
	inline std::mutex g_lock{ };
	inline bool g_dead = false;

	/* t0..t7 = prelude Texture2D s0..s7, t8 / t9 free for typed views ( Texture2DMS ) a pass declares itself */
	inline constexpr UINT k_srv_slots = 10;

	struct frame_t {
		ID3D11Device* m_device         = nullptr;
		ID3D11DeviceContext* m_context = nullptr;
		ID3D11RenderTargetView* m_rtv  = nullptr;
		ID3D11Texture2D* m_back        = nullptr;
		UINT m_width = 0, m_height = 0;
		float m_delta = 0.f;
		/* hud point with aa on: the game's x2 .. x8 target, m_rtv / m_back are our resolved 1x copy then. end_frame writes it back */
		ID3D11RenderTargetView* m_msaa = nullptr;
		UINT m_samples                 = 0;
	};

	struct target_t {
		ID3D11Texture2D* m_texture    = nullptr;
		ID3D11RenderTargetView* m_rtv = nullptr;
		ID3D11ShaderResourceView* m_srv = nullptr;
		UINT m_width = 0, m_height = 0;
		DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;

		bool ensure( ID3D11Device* device, UINT width, UINT height, DXGI_FORMAT format );
		void release( );
	};

	/* full d3d11 pipeline snapshot: the game's renderer caches its bindings, so every pass puts all of it back */
	struct state_guard_t {
		explicit state_guard_t( ID3D11DeviceContext* context );
		~state_guard_t( );

		state_guard_t( const state_guard_t& )            = delete;
		state_guard_t& operator=( const state_guard_t& ) = delete;

	private:
		ID3D11DeviceContext* m_context;
		ID3D11RenderTargetView* m_rtvs[ D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT ]{ };
		ID3D11DepthStencilView* m_dsv = nullptr;
		ID3D11BlendState* m_blend     = nullptr;
		float m_blend_factor[ 4 ]{ };
		UINT m_sample_mask           = 0;
		ID3D11DepthStencilState* m_depth = nullptr;
		UINT m_stencil_ref               = 0;
		ID3D11RasterizerState* m_raster  = nullptr;
		UINT m_viewport_count = 0, m_scissor_count = 0;
		D3D11_VIEWPORT m_viewports[ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE ]{ };
		D3D11_RECT m_scissors[ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE ]{ };
		ID3D11VertexShader* m_vs   = nullptr;
		ID3D11PixelShader* m_ps    = nullptr;
		ID3D11GeometryShader* m_gs = nullptr;
		ID3D11HullShader* m_hs     = nullptr;
		ID3D11DomainShader* m_ds   = nullptr;
		ID3D11Buffer* m_ps_cb      = nullptr;
		ID3D11ShaderResourceView* m_ps_srv[ k_srv_slots ]{ };
		ID3D11SamplerState* m_ps_sampler[ 2 ]{ };
		ID3D11InputLayout* m_layout = nullptr;
		D3D11_PRIMITIVE_TOPOLOGY m_topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
		ID3D11Buffer* m_vb = nullptr;
		UINT m_vb_stride = 0, m_vb_offset = 0;
		ID3D11Buffer* m_ib = nullptr;
		DXGI_FORMAT m_ib_format = DXGI_FORMAT_UNKNOWN;
		UINT m_ib_offset        = 0;
	};

	/* device from the imgui font view ( Renderer keeps its own private ). false = no device yet */
	bool acquire( );
	ID3D11Device* device( );
	ID3D11DeviceContext* context( );

	/* bound rtv = back buffer ( Renderer::Render binds it ). false = nothing usable this frame */
	bool begin_frame( frame_t& frame );
	/* game's target mid frame ( hud_point.cpp ), takes over the rtv ref. m_delta stays 0 */
	bool begin_frame( frame_t& frame, ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv );
	void end_frame( frame_t& frame );

	/* context every draw / grab below records into: the frame's, immediate outside a frame */
	ID3D11DeviceContext* pass_context( );

	/* gpu ms per effect: mark( name ) closes the zone opened by the previous mark ( or frame begin ).
	   disjoint query lives on the immediate context, present( ) brackets frames + logs averages every 5 s */
	void gpu_mark( const char* name );
	void gpu_present( );

	/* LoadLibrary d3dcompiler_47 D3DCompile, nullptr = missing */
	using compile_fn = HRESULT( WINAPI* )( LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob** );
	compile_fn compiler( );

	/* back buffer -> shared copy, re-grabbed per pass ( the pass before changed it ) */
	ID3D11ShaderResourceView* grab( frame_t& frame );
	ID3D11ShaderResourceView* grab( ID3D11DeviceContext* context, ID3D11Texture2D* source, target_t& copy );

	/* async D3DCompile ( worker thread ), body gets the shared prelude. nullptr while compiling or after a failure */
	void prefetch( const std::string& body );
	ID3D11PixelShader* pixel_shader( const std::string& body );

	enum class e_blend { none, add_src_alpha, alpha };

	/* fullscreen triangle into target, constants = c0.. float4 rows */
	void draw( ID3D11PixelShader* shader, ID3D11RenderTargetView* target, UINT width, UINT height, std::initializer_list< ID3D11ShaderResourceView* > srvs,
	           const float* constants, UINT rows, e_blend blend = e_blend::none );

	/* every screen pass in order ( screen.cpp ), one shared frame copy. caller holds g_lock + a state_guard_t */
	void run_chain( frame_t& frame );

	/* game thread: override view seen recently = a live map */
	void mark_in_game( );
	bool in_game( );

	/* render thread writes, game thread reads */
	inline std::atomic< float > g_aspect{ 16.f / 9.f };

	void release( );
}

namespace n_color_correction
{
	void preload( );
	void run( n_fx::frame_t& frame );
	void release( );
}

namespace n_bloom
{
	void preload( );
	void run( n_fx::frame_t& frame );
	void release( );
}

/* motion_blur.cpp: true motion blur, drawn at the hud point only = never on the hud */
namespace n_motion_blur
{
	void preload( );
	bool wanted( );
	/* true motion blur with the depth streak on */
	bool wants_depth( );
	/* game thread, after the original OverrideView */
	void on_override_view( const float origin[ 3 ], const float angles[ 3 ] );
	/* game thread, arms motion hook ( camera.cpp ): viewmodel bones for the gun streak, only read when this says so */
	bool wants_bones( );
	/* stamps sample.m_time with the blur clock */
	void on_arms( n_motion_blur_math::gun_sample_t& sample );
	/* same bone build seen again in one frame: counted for the log */
	void on_arms_repeat( );
	/* game thread: the fov the game draws the viewmodel with ( GetViewModelOffsets out ) */
	void on_viewmodel_fov( float fov );
	/* render thread at the hud point, before run: view proj recorded with this frame, nullptr = read it live */
	void set_view_proj( const float ( *view_proj )[ 4 ] );
	/* true = something drawn */
	bool run( n_fx::frame_t& frame );
	/* history weight of the last frame blend, log only */
	float last_weight( );
	void release( );
}

/* ambient_occlusion.cpp: botox csgo ao at the hud point */
namespace n_ambient_occlusion
{
	void preload( );
	bool wanted( );
	/* game thread: engine ssao off while ours draws + fog / smoke snapshot, restore_only = put the game's value back */
	void update( bool restore_only );
	/* render thread at the hud point. view_proj recorded with this frame, nullptr = live. true = drawn */
	bool run( n_fx::frame_t& frame, const float ( *view_proj )[ 4 ] );
	void release( );
}

/* reflections.cpp: screen space reflections at the hud point */
namespace n_reflections
{
	void preload( );
	bool wanted( );
	/* render thread, right before the game draws its crosshair into the 3d picture: keep that picture. takes over the rtv ref */
	void before_crosshair( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv );
	/* render thread at the hud point, before any pass touched the picture: which pixels are crosshair */
	void find_crosshair( n_fx::frame_t& frame );
	/* render thread at the hud point. view_proj recorded with this frame, nullptr = live. true = drawn */
	bool run( n_fx::frame_t& frame, const float ( *view_proj )[ 4 ], const n_vp_sky::scope_t& scope );
	void release( );
}

/* depth_fx.cpp: botox csgo emphasize + show depth, adaptive fog, depth distort + depth based channel shift */
namespace n_depth_fx
{
	/* run order, view first every frame: it drops the last frame's depth */
	enum class e_pass { view, fog, warp };

	void preload( );
	/* any of them */
	bool wanted( );
	/* game thread: clock for the animated ones */
	void on_override_view( );
	/* render thread at the hud point, does nothing while its effect is off. view_proj recorded with this frame, nullptr = live. true = drawn */
	bool run( n_fx::frame_t& frame, const float ( *view_proj )[ 4 ], e_pass pass );
	void release( );
}

/* scene_depth.cpp: main scene depth copy for the depth streak */
namespace n_scene_depth
{
	struct view_t {
		ID3D11ShaderResourceView* m_srv = nullptr; /* caller releases */
		UINT m_width = 0, m_height = 0, m_samples = 0;
	};

	/* which depth is the world: aa on = the msaa one ( panorama keeps a 1x depth and can out-draw the world ), then most draws */
	constexpr bool prefer( const UINT samples, const int draws, const UINT best_samples, const int best_draws )
	{
		return ( samples > 1 ) != ( best_samples > 1 ) ? samples > 1 : draws > best_draws;
	}

	/* render thread, lock held. first call hooks */
	bool install( );
	/* shared draw hook, any recording thread */
	void on_draw( ID3D11DeviceContext* context );
	/* render thread, lock held: picks next frame's main ( size = hud target ), logs every 5 s */
	void on_present( UINT width, UINT height );
	/* render thread at the hud point. false = no copy this frame */
	bool get( view_t& out );
	/* get hands this 1x copy out instead ( sniper lens, scene_cover.cpp ), nullptr = the real one */
	void replace( ID3D11ShaderResourceView* srv, UINT width, UINT height );
	/* slice of the depth buffer the world is drawn into ( viewport min / max depth ) */
	void range( float& low, float& high );
	/* the viewmodel's own slice: gun pixels sit in 0 .. this. 0 = not seen yet */
	float gun_slice( );
	/* our own pass on the immediate context: its binds are not the game's */
	void own( bool on );
	/* unload thread, lock NOT held */
	void shutdown( );
}

/* hud_point.cpp */
namespace n_hud_point
{
	/* render thread, every Present, lock held */
	void on_present( );
	/* this frame's picture was mirrored at the hud point ( flip world ). read before on_present */
	bool flipped( );
	/* module setup: crosshair layer hook */
	void setup( );
	void on_override_view( );
	/* unload thread, lock NOT held */
	void shutdown( );
}

namespace n_screen_blur
{
	void preload( );
	void release( );
}
