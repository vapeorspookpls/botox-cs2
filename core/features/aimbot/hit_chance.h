#pragma once
#include <algorithm>
#include <cmath>

// botox csgo aimbot.cpp ray_segment_distance_sq / capsules_t::hit / hit_chance, game free ( tools\hitchance_check.bat )
namespace n_hit_chance
{
	struct vec {
		float x = 0.f, y = 0.f, z = 0.f;
	};

	struct capsule {
		vec a{ }, b{ };
		float radius = 0.f;
		int group    = 0;
	};

	constexpr float k_ray_range = 8192.f;

	inline vec sub( const vec& a, const vec& b ) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	inline vec mad( const vec& a, const vec& d, const float s ) { return { a.x + d.x * s, a.y + d.y * s, a.z + d.z * s }; }
	inline float dot( const vec& a, const vec& b ) { return a.x * b.x + a.y * b.y + a.z * b.z; }

	inline vec normalized( const vec& v )
	{
		const float len = std::sqrt( dot( v, v ) );
		return len > 1e-6f ? vec{ v.x / len, v.y / len, v.z / len } : v;
	}

	// source AngleVectors, degrees, roll 0
	inline void basis( const float pitch, const float yaw, vec& forward, vec& right, vec& up )
	{
		constexpr float k_rad = 3.14159265358979323846f / 180.f;
		const float sp = std::sin( pitch * k_rad ), cp = std::cos( pitch * k_rad );
		const float sy = std::sin( yaw * k_rad ), cy = std::cos( yaw * k_rad );
		forward = { cp * cy, cp * sy, -sp };
		right   = { sy, -cy, 0.f };
		up      = { sp * cy, sp * sy, cp };
	}

	inline float ray_segment_distance_sq( const vec& eye, const vec& dir, const float range, const vec& a, const vec& b, float* along = nullptr )
	{
		const vec axis   = sub( b, a );
		const vec offset = sub( eye, a );

		const float e = dot( axis, axis ), f = dot( axis, offset ), c = dot( dir, offset ), d = dot( dir, axis );

		float s = 0.f, t = 0.f;

		if ( e <= 1e-4f )
			s = std::clamp( -c, 0.f, range );
		else {
			const float denom = e - d * d;

			s = denom > 1e-4f ? std::clamp( ( d * f - c * e ) / denom, 0.f, range ) : 0.f;
			t = ( d * s + f ) / e;

			if ( t < 0.f ) {
				t = 0.f;
				s = std::clamp( -c, 0.f, range );
			} else if ( t > 1.f ) {
				t = 1.f;
				s = std::clamp( d - c, 0.f, range );
			}
		}

		if ( along )
			*along = s;
		const vec gap = sub( mad( eye, dir, s ), mad( a, axis, t ) );
		return dot( gap, gap );
	}

	inline bool hit( const capsule* caps, const int count, const vec& eye, const vec& dir )
	{
		for ( int i = 0; i < count; i++ )
			if ( caps[ i ].radius > 0.f && ray_segment_distance_sq( eye, dir, k_ray_range, caps[ i ].a, caps[ i ].b ) <= caps[ i ].radius * caps[ i ].radius )
				return true;
		return false;
	}

	// capsule the ray enters first, -1 = none; depth = along the ray, inside it
	inline int first_hit( const capsule* caps, const int count, const vec& eye, const vec& dir, float& depth )
	{
		int best    = -1;
		float enter = k_ray_range;
		for ( int i = 0; i < count; i++ ) {
			float along      = 0.f;
			const float r2   = caps[ i ].radius * caps[ i ].radius;
			const float gap2 = ray_segment_distance_sq( eye, dir, k_ray_range, caps[ i ].a, caps[ i ].b, &along );
			if ( caps[ i ].radius <= 0.f || along <= 0.f || gap2 > r2 )
				continue;
			const float in = along - std::sqrt( r2 - gap2 );
			if ( in < enter ) {
				enter = in;
				depth = along;
				best  = i;
			}
		}
		return best;
	}

	// even angles, radius uniform like the game's roll ( more shots near the middle )
	inline void cone( const float total, float* xs, float* ys, const int samples )
	{
		for ( int i = 0; i < samples; i++ ) {
			const float r = total * ( static_cast< float >( i ) + 0.5f ) / static_cast< float >( samples );
			const float a = static_cast< float >( i ) * 2.39996323f;
			xs[ i ]       = std::cos( a ) * r;
			ys[ i ]       = std::sin( a ) * r;
		}
	}

	// share of bullets ( game FireBullets: forward + right * x + up * y ) landing on any capsule
	inline float share( const capsule* caps, const int count, const vec& eye, const float pitch, const float yaw, const float* xs, const float* ys, const int samples )
	{
		if ( samples <= 0 )
			return 1.f;
		vec forward{ }, right{ }, up{ };
		basis( pitch, yaw, forward, right, up );
		int hits = 0;
		for ( int i = 0; i < samples; i++ )
			if ( hit( caps, count, eye, normalized( mad( mad( forward, right, xs[ i ] ), up, ys[ i ] ) ) ) )
				hits++;
		return static_cast< float >( hits ) / static_cast< float >( samples );
	}
}
