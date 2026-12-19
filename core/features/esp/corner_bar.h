#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace n_esp
{
	struct corner_bar_t {
		std::vector< ImVec2 > track, outer, fill;
		ImVec2 text_tip{ };
		bool flip_x = false, flip_y = false;
	};

	// csgo players.cpp corner bar path. pick: 0 bottom left, 1 bottom right, 2 top left, 3 top right ( menu order )
	inline corner_bar_t build_corner_bar( const int left, const int top, const int right, const int bottom, const float arm_x, const float arm_y,
	                                      const float thickness, const bool outline, const float base_rounding, const int pick, const float factor )
	{
		corner_bar_t bar;
		const int corner = std::clamp( pick, 0, 3 );
		bar.flip_x       = corner & 1;
		bar.flip_y       = corner >= 2;

		const float off    = 3.f + thickness * 0.5f;
		const float radius = base_rounding > 0.f ? ( std::min )( base_rounding, ( std::min )( arm_x, arm_y ) ) + off : 0.f;
		const float cx = static_cast< float >( left ) - off, cy = static_cast< float >( bottom ) + off;

		const auto place = [ & ]( ImVec2 p ) {
			if ( bar.flip_x )
				p.x = static_cast< float >( left + right ) - p.x;
			if ( bar.flip_y )
				p.y = static_cast< float >( top + bottom ) - p.y;
			return p;
		};

		const auto build_path = [ & ]( const float ext ) {
			std::vector< ImVec2 > path{ ImVec2( cx, static_cast< float >( bottom ) - arm_y - ext ) };

			const auto push = [ &path ]( const ImVec2& p ) {
				if ( std::abs( p.x - path.back( ).x ) + std::abs( p.y - path.back( ).y ) > 0.01f )
					path.push_back( p );
			};

			const int segments = radius > 0.f ? 12 : 0;
			for ( int i = 0; i <= segments; i++ ) {
				const float angle = 3.14159265f - 1.57079633f * ( segments ? static_cast< float >( i ) / segments : 0.f );
				push( ImVec2( cx + radius + radius * std::cos( angle ), cy - radius + radius * std::sin( angle ) ) );
			}

			push( ImVec2( static_cast< float >( left ) + arm_x + ext, cy ) );
			for ( auto& p : path )
				p = place( p );
			return path;
		};

		bar.track = build_path( 0.f );
		bar.outer = build_path( 1.f );

		float total = 0.f;
		for ( std::size_t i = 1; i < bar.track.size( ); i++ )
			total += std::hypot( bar.track[ i ].x - bar.track[ i - 1 ].x, bar.track[ i ].y - bar.track[ i - 1 ].y );

		bar.fill.push_back( bar.track.back( ) );
		float keep = total * std::clamp( factor, 0.f, 1.f );
		for ( std::size_t i = bar.track.size( ) - 1; i > 0 && keep > 0.f; i-- ) {
			const ImVec2 a = bar.track[ i ], b = bar.track[ i - 1 ];
			const float segment = std::hypot( b.x - a.x, b.y - a.y );

			if ( segment >= keep ) {
				bar.fill.emplace_back( a.x + ( b.x - a.x ) * ( keep / segment ), a.y + ( b.y - a.y ) * ( keep / segment ) );
				break;
			}

			bar.fill.push_back( b );
			keep -= segment;
		}

		const float reach = radius + thickness * 0.5f + ( outline ? 1.f : 0.f ) + 2.f;
		bar.text_tip      = place( ImVec2( cx + radius - reach * 0.70710678f, cy - radius + reach * 0.70710678f ) );
		return bar;
	}
} // namespace n_esp
