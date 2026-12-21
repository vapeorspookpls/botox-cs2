/* sun angle: turned sun must throw live shadows. rules below = scenesystem.dll 1.42.0.2 light binner
   ( prefilter 0x18019f506, record 0x1801a14fe / 0x1801a17ff, static cut 0x1801a6bd6 ) + client CLightComponent update 0x1801c3c10 */
#include "../core/features/world/sun_shadow.h"

#include <cstdio>

using namespace n_sun_shadow;

#define CHECK( x ) do { if ( !( x ) ) { std::printf( "FAIL line %d: %s\n", __LINE__, #x ); return 1; } } while ( 0 )

struct drawn_t { bool m_sun, m_lightmap_shadow, m_live_shadow, m_world_in_cascades; };

static drawn_t game( const state_t& s )
{
	const bool baked_flag = s.m_direct == 1, masked = s.m_baked != -1, mixed = s.m_mixed != 0;
	const bool sun = !baked_flag || masked;
	return { sun, sun && masked, sun && ( !masked || mixed ), sun && !mixed };
}

int main( )
{
	const offsets_t at{ 0x124, 0x114, 0x19d };
	alignas( 8 ) std::uint8_t light[ 0x200 ];
	std::memset( light, 0xAB, sizeof( light ) );
	const state_t map{ 1, 0, 1 };	/* de_mirage */
	write( light, at, map );
	std::uint8_t before[ sizeof( light ) ];
	std::memcpy( before, light, sizeof( light ) );

	/* the bug: angles alone left this */
	CHECK( game( map ).m_lightmap_shadow && !game( map ).m_world_in_cascades );
	/* trap: index alone = no sun */
	CHECK( !game( { 1, -1, 0 } ).m_sun );

	const state_t old = read( light, at );
	write( light, at, k_live );
	const drawn_t now = game( read( light, at ) );
	CHECK( now.m_sun && !now.m_lightmap_shadow && now.m_live_shadow && now.m_world_in_cascades );

	write( light, at, old );
	CHECK( !std::memcmp( before, light, sizeof( light ) ) );

	CHECK( at.valid( ) && !offsets_t( { 0x124, 0, 0x19d } ).valid( ) );
	std::printf( "ok\n" );
	return 0;
}
