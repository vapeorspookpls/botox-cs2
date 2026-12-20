// WARP canvas for hud render checks: 900 x 420 target, fixed backdrop, raw rgba dump
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace canvas
{
	constexpr int W = 900, H = 420;
	using Microsoft::WRL::ComPtr;
	inline ComPtr< ID3D11Device > dev;
	inline ComPtr< ID3D11DeviceContext > ctx;
	inline ComPtr< ID3D11Texture2D > tex;
	inline ComPtr< ID3D11RenderTargetView > rtv;

	inline void check( const bool ok, const char* what )
	{
		std::printf( "%s %s\n", ok ? "ok  " : "FAIL", what );
		if ( !ok )
			std::exit( 1 );
	}

	inline std::vector< unsigned char > backdrop( )
	{
		std::vector< unsigned char > p( W * H * 4 );
		for ( int y = 0; y < H; y++ )
			for ( int x = 0; x < W; x++ ) {
				unsigned char* c = &p[ ( y * W + x ) * 4 ];
				const bool tile  = ( x / 12 + y / 12 ) & 1;
				c[ 0 ]           = static_cast< unsigned char >( tile ? 200 : 60 + x * 100 / W );
				c[ 1 ]           = static_cast< unsigned char >( tile ? 150 : 90 );
				c[ 2 ]           = static_cast< unsigned char >( tile ? 90 : 120 + y * 100 / H );
				c[ 3 ]           = 255;
			}
		return p;
	}

	inline void init( )
	{
		check( SUCCEEDED( D3D11CreateDevice( nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx ) ), "warp device" );
		D3D11_TEXTURE2D_DESC d{ W, H, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0 };
		dev->CreateTexture2D( &d, nullptr, &tex );
		check( SUCCEEDED( dev->CreateRenderTargetView( tex.Get( ), nullptr, &rtv ) ), "target" );
	}

	inline void begin( )
	{
		static const auto pixels = backdrop( );
		ctx->UpdateSubresource( tex.Get( ), 0, nullptr, pixels.data( ), W * 4, 0 );
		const D3D11_VIEWPORT vp{ 0.f, 0.f, static_cast< float >( W ), static_cast< float >( H ), 0.f, 1.f };
		ctx->OMSetRenderTargets( 1, rtv.GetAddressOf( ), nullptr );
		ctx->RSSetViewports( 1, &vp );
	}

	inline std::vector< unsigned char > save( const char* path )
	{
		D3D11_TEXTURE2D_DESC d{ };
		tex->GetDesc( &d );
		d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ComPtr< ID3D11Texture2D > read;
		dev->CreateTexture2D( &d, nullptr, &read );
		ctx->CopyResource( read.Get( ), tex.Get( ) );
		D3D11_MAPPED_SUBRESOURCE m{ };
		ctx->Map( read.Get( ), 0, D3D11_MAP_READ, 0, &m );
		std::vector< unsigned char > out;
		for ( int y = 0; y < H; y++ ) {
			const auto* row = static_cast< const unsigned char* >( m.pData ) + y * m.RowPitch;
			out.insert( out.end( ), row, row + W * 4 );
		}
		ctx->Unmap( read.Get( ), 0 );
		if ( FILE* f = path ? std::fopen( path, "wb" ) : nullptr ) {
			std::fwrite( out.data( ), 1, out.size( ), f );
			std::fclose( f );
		}
		return out;
	}
}
