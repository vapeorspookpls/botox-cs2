#pragma once
#include "fx.h"
#include "../world/map_geo/geometry_view.h"

#include <algorithm>
#include <cstring>
#include <vector>

/* gpu half of blind_wire.cpp, apart so checks\blind_wire_test.cpp can run it */
namespace n_blind_wire
{
	struct look_t {
		float m_rgb[ 3 ]{ };
		float m_alpha = 0.f;
	};

	/* 0 below low, 1 above high, nan = 0 */
	inline float ramp( const float v, const float low, const float high ) { return v > low ? std::min( ( v - low ) / ( high - low ), 1.f ) : 0.f; }

	/* the game lets its smoke alpha drop by 1.0 a second at most ( cl_smoke_lower_speed ), so it trails ~1 s behind after you walk out.
	   dropping at that cap = out already: lines go in k_fade instead of riding it down */
	struct smoke_fade_t {
		static constexpr float k_fade = 0.15f;
		float m_last = 0.f, m_since = 0.f, m_out = 0.f;
		bool m_leaving = false;

		float step( float alpha, const float delta )
		{
			alpha = alpha > 0.f ? std::min( alpha, 1.f ) : 0.f;
			m_since += delta;
			/* the game may move it less often than we paint: an unchanged value says nothing until it stays */
			if ( alpha != m_last ) {
				m_leaving = m_last - alpha > 0.7f * m_since;
				m_last    = alpha;
				m_since   = 0.f;
			} else if ( m_since > 0.05f )
				m_leaving = false;
			const float target = m_leaving ? 0.f : ramp( alpha, 0.4f, 0.8f );
			m_out              = std::clamp( target, m_out - delta / k_fade, m_out + delta / k_fade );
			return m_out;
		}
	};

	inline constexpr float k_flash_low = 0.15f;

	/* true = lines have to wait for Present: the white is drawn after the hud */
	inline bool wait_for_white( const bool post_hud, const float flash ) { return post_hud && flash > k_flash_low; }

	/* smoke = smoke_fade_t's output, flash = the game's overlay alpha, both 0..1. colours rgba 0..1, alpha 0 = that one off.
	   the flash lies over the smoke, its colour wins as it gets white */
	inline look_t look( const float smoke, const float flash, const float ( &smoke_color )[ 4 ], const float ( &flash_color )[ 4 ] )
	{
		const float a      = ramp( smoke, 0.f, 1.f ) * smoke_color[ 3 ];
		const float b      = ramp( flash, k_flash_low, 0.6f ) * flash_color[ 3 ];
		const float weight = b <= 0.f ? 0.f : a <= 0.f ? 1.f : ramp( flash, 0.f, 1.f );
		look_t out{ };
		for ( int i = 0; i < 3; ++i )
			out.m_rgb[ i ] = smoke_color[ i ] + ( flash_color[ i ] - smoke_color[ i ] ) * weight;
		out.m_alpha = std::max( a, b );
		return out;
	}

	/* z = 1 -> depth = 1 / w: reversed, precise far out, no need for the game's near / far */
	inline constexpr char k_vertex[] = "cbuffer cb:register(b13){float4 r0,r1,r2,r3;};"
	                                   "float4 main(float3 p:POSITION):SV_Position{float4 v=float4(p,1);return float4(dot(r0,v),dot(r1,v),1,dot(r3,v));}";

	/* c4 = colour, c5.xy = target px -> depth px, c5.z = gun's depth slice ( 0 = gun unknown, no mask ). gun pixels keep no lines.
	   SV_Position.w = view distance: far lines thin out, else they clump into a solid patch */
	inline const std::string k_pixel = "#ifdef MS\nTexture2DMS<float> depth_t:register(t8);\n#define LOAD(p) depth_t.Load(p,0)\n#else\n"
	                                   "Texture2D<float> depth_t:register(t8);\n#define LOAD(p) depth_t.Load(int3(p,0))\n#endif\n"
	                                   "float4 main(float4 pos:SV_Position):SV_Target{"
	                                   "if(c5.z>0&&LOAD(int2(pos.xy*c5.xy))<c5.z)discard;"
	                                   "return float4(c4.rgb,c4.a*lerp(1,0.35,saturate((pos.w-800)/2400)));}";
	inline const std::string k_pixel_ms = "#define MS 1\n" + k_pixel;

	struct pass_t {
		ID3D11VertexShader* m_vs          = nullptr;
		ID3D11InputLayout* m_layout       = nullptr;
		ID3D11Buffer* m_constants         = nullptr;
		ID3D11RasterizerState* m_fill     = nullptr;
		ID3D11RasterizerState* m_line     = nullptr;
		ID3D11DepthStencilState* m_write  = nullptr;
		ID3D11DepthStencilState* m_test   = nullptr;
		ID3D11BlendState* m_blend         = nullptr;
		ID3D11Texture2D* m_depth          = nullptr;
		ID3D11DepthStencilView* m_dsv     = nullptr;
		UINT m_width = 0, m_height = 0;

		/* triangles first, line ends behind them */
		ID3D11Buffer* m_map = nullptr;
		UINT m_triangle_vertices = 0, m_line_vertices = 0;

		template< class T >
		static void drop( T*& object )
		{
			if ( object )
				object->Release( );
			object = nullptr;
		}

		bool create( ID3D11Device* device )
		{
			if ( m_blend )
				return true;
			const n_fx::compile_fn compile = n_fx::compiler( );
			ID3DBlob *code = nullptr, *errors = nullptr;
			if ( !compile || FAILED( compile( k_vertex, sizeof( k_vertex ) - 1, "blind_wire_vs", nullptr, nullptr, "main", "vs_5_0", 0, 0, &code, &errors ) ) ) {
				drop( errors );
				drop( code );
				return false;
			}
			drop( errors );
			const D3D11_INPUT_ELEMENT_DESC element{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 };
			bool ok = SUCCEEDED( device->CreateVertexShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, &m_vs ) ) &&
			          SUCCEEDED( device->CreateInputLayout( &element, 1, code->GetBufferPointer( ), code->GetBufferSize( ), &m_layout ) );
			drop( code );

			const D3D11_BUFFER_DESC constants{ 6 * 16, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE };

			D3D11_RASTERIZER_DESC fill{ };
			fill.FillMode        = D3D11_FILL_SOLID;
			fill.CullMode        = D3D11_CULL_NONE;
			fill.DepthClipEnable = TRUE;
			D3D11_RASTERIZER_DESC line = fill;
			/* walls pushed back a touch, else they eat half of their own edges */
			fill.DepthBias             = -4096;
			fill.SlopeScaledDepthBias  = -1.5f;
			line.AntialiasedLineEnable = TRUE;

			D3D11_DEPTH_STENCIL_DESC write{ };
			write.DepthEnable    = TRUE;
			write.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
			write.DepthFunc      = D3D11_COMPARISON_GREATER_EQUAL;
			D3D11_DEPTH_STENCIL_DESC test = write;
			test.DepthWriteMask           = D3D11_DEPTH_WRITE_MASK_ZERO;

			D3D11_BLEND_DESC blend{ };
			auto& target                 = blend.RenderTarget[ 0 ];
			target.BlendEnable           = TRUE;
			target.SrcBlend              = D3D11_BLEND_SRC_ALPHA;
			target.DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
			target.SrcBlendAlpha         = D3D11_BLEND_ZERO;
			target.DestBlendAlpha        = D3D11_BLEND_ONE;
			target.BlendOp               = target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
			target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

			ok = ok && SUCCEEDED( device->CreateBuffer( &constants, nullptr, &m_constants ) ) && SUCCEEDED( device->CreateRasterizerState( &fill, &m_fill ) ) &&
			     SUCCEEDED( device->CreateRasterizerState( &line, &m_line ) ) && SUCCEEDED( device->CreateDepthStencilState( &write, &m_write ) ) &&
			     SUCCEEDED( device->CreateDepthStencilState( &test, &m_test ) ) && SUCCEEDED( device->CreateBlendState( &blend, &m_blend ) );
			if ( !ok )
				release( );
			return ok;
		}

		void drop_map( )
		{
			drop( m_map );
			m_triangle_vertices = m_line_vertices = 0;
		}

		/* player clips and triggers stay out: nothing to see there */
		bool upload( ID3D11Device* device, const n_vp_mapgeo::PreparedGeometry& map )
		{
			drop_map( );
			if ( !map.geometry )
				return false;
			const auto& g = *map.geometry;
			std::vector< n_vp_mapgeo::Vec3 > points;
			points.reserve( g.triangles.size( ) * 3 + map.lines.size( ) * 2 );
			for ( const auto& t : g.triangles )
				if ( t.flags & n_vp_mapgeo::Solid )
					points.insert( points.end( ), { g.vertices[ t.a ], g.vertices[ t.b ], g.vertices[ t.c ] } );
			const std::size_t triangles = points.size( );
			for ( const auto& l : map.lines )
				if ( l.flags & n_vp_mapgeo::Solid )
					points.insert( points.end( ), { l.a, l.b } );
			if ( !triangles || points.size( ) > 0x7fffffffu / sizeof( points[ 0 ] ) )
				return false;

			const D3D11_BUFFER_DESC desc{ static_cast< UINT >( points.size( ) * sizeof( points[ 0 ] ) ), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER };
			const D3D11_SUBRESOURCE_DATA data{ points.data( ) };
			if ( FAILED( device->CreateBuffer( &desc, &data, &m_map ) ) )
				return false;
			m_triangle_vertices = static_cast< UINT >( triangles );
			m_line_vertices     = static_cast< UINT >( points.size( ) - triangles );
			return true;
		}

		bool ensure_depth( ID3D11Device* device, const UINT width, const UINT height )
		{
			if ( m_dsv && m_width == width && m_height == height )
				return true;
			drop( m_dsv );
			drop( m_depth );
			const D3D11_TEXTURE2D_DESC desc{ width, height, 1, 1, DXGI_FORMAT_D32_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL };
			if ( FAILED( device->CreateTexture2D( &desc, nullptr, &m_depth ) ) || FAILED( device->CreateDepthStencilView( m_depth, nullptr, &m_dsv ) ) )
				return false;
			m_width  = width;
			m_height = height;
			return true;
		}

		/* caller holds a state_guard_t. rows = r0..r3, c4, c5. Draw, not DrawIndexed: our own indexed draw hooks stay out of it */
		bool draw( ID3D11Device* device, ID3D11DeviceContext* context, ID3D11PixelShader* pixel, ID3D11RenderTargetView* target, const UINT width, const UINT height,
		           ID3D11ShaderResourceView* scene_depth, const float ( &rows )[ 6 ][ 4 ] )
		{
			if ( !m_map || !pixel || !ensure_depth( device, width, height ) )
				return false;
			D3D11_MAPPED_SUBRESOURCE mapped{ };
			if ( FAILED( context->Map( m_constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) )
				return false;
			std::memcpy( mapped.pData, rows, sizeof( rows ) );
			context->Unmap( m_constants, 0 );

			/* the guard does not know vs constants: last slot, put back below */
			constexpr UINT k_slot = 13;
			ID3D11Buffer* before  = nullptr;
			context->VSGetConstantBuffers( k_slot, 1, &before );

			const UINT stride = sizeof( n_vp_mapgeo::Vec3 ), offset = 0;
			const D3D11_VIEWPORT viewport{ 0.f, 0.f, static_cast< float >( width ), static_cast< float >( height ), 0.f, 1.f };
			ID3D11RenderTargetView* const none = nullptr;
			context->IASetInputLayout( m_layout );
			context->IASetVertexBuffers( 0, 1, &m_map, &stride, &offset );
			context->VSSetShader( m_vs, nullptr, 0 );
			context->VSSetConstantBuffers( k_slot, 1, &m_constants );
			context->GSSetShader( nullptr, nullptr, 0 );
			context->HSSetShader( nullptr, nullptr, 0 );
			context->DSSetShader( nullptr, nullptr, 0 );
			context->RSSetViewports( 1, &viewport );
			context->OMSetBlendState( m_blend, nullptr, 0xffffffff );

			context->ClearDepthStencilView( m_dsv, D3D11_CLEAR_DEPTH, 0.f, 0 );
			context->OMSetRenderTargets( 1, &none, m_dsv );
			context->OMSetDepthStencilState( m_write, 0 );
			context->RSSetState( m_fill );
			context->PSSetShader( nullptr, nullptr, 0 );
			context->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
			context->Draw( m_triangle_vertices, 0 );

			context->OMSetRenderTargets( 1, &target, m_dsv );
			context->OMSetDepthStencilState( m_test, 0 );
			context->RSSetState( m_line );
			context->PSSetShader( pixel, nullptr, 0 );
			context->PSSetConstantBuffers( 0, 1, &m_constants );
			context->PSSetShaderResources( 8, 1, &scene_depth );
			context->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_LINELIST );
			context->Draw( m_line_vertices, m_triangle_vertices );

			ID3D11ShaderResourceView* const no_depth = nullptr;
			context->PSSetShaderResources( 8, 1, &no_depth );
			context->VSSetConstantBuffers( k_slot, 1, &before );
			drop( before );
			return true;
		}

		void release( )
		{
			drop_map( );
			drop( m_dsv );
			drop( m_depth );
			drop( m_blend );
			drop( m_test );
			drop( m_write );
			drop( m_line );
			drop( m_fill );
			drop( m_constants );
			drop( m_layout );
			drop( m_vs );
			m_width = m_height = 0;
		}
	};
}
