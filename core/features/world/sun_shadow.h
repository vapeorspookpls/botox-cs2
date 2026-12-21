#pragma once

#include <cstdint>
#include <cstring>

/* map suns are "static + baked shadow": world shadows sit in the lightmap ( channel = m_nBakedShadowIndex ) and the cascades skip
   static props / world ( m_bMixedShadows ), so a turned sun kept its old shadows. live = plain dynamic light, every shadow from the
   cascades. all 3 fields or none: index -1 on a static light = the light binner drops the sun */
namespace n_sun_shadow
{
	struct offsets_t {
		std::uint32_t m_direct = 0, m_baked = 0, m_mixed = 0;
		bool valid( ) const { return m_direct && m_baked && m_mixed; }
	};

	struct state_t {
		std::int32_t m_direct = 0, m_baked = 0;
		std::uint8_t m_mixed = 0;
	};

	inline constexpr state_t k_live{ 2, -1, 0 };

	inline state_t read( const void* component, const offsets_t& at )
	{
		const auto* const base = static_cast< const std::uint8_t* >( component );
		state_t out{ };
		std::memcpy( &out.m_direct, base + at.m_direct, sizeof( out.m_direct ) );
		std::memcpy( &out.m_baked, base + at.m_baked, sizeof( out.m_baked ) );
		out.m_mixed = base[ at.m_mixed ];
		return out;
	}

	inline void write( void* component, const offsets_t& at, const state_t& state )
	{
		auto* const base = static_cast< std::uint8_t* >( component );
		std::memcpy( base + at.m_direct, &state.m_direct, sizeof( state.m_direct ) );
		std::memcpy( base + at.m_baked, &state.m_baked, sizeof( state.m_baked ) );
		base[ at.m_mixed ] = state.m_mixed;
	}
}
