#pragma once
/* Mori map surface effects 1:1 ( Features\CSkins\source2_data.h + Features\CMapVisuals\material_policy.h ):
   bounded VPK / resource / binary KV3 readers, material name policy, archive worker.
   lz4 / zstd = tier0 V_ exports ( same lib Mori vendors ). formats per ValveResourceFormat ( MIT ) */
#include <Windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <variant>
#include <vector>

namespace n_vp_surface::src
{
	/* ---- material_policy.h ---- */

	inline std::string normalize( std::string_view value )
	{
		if ( value.empty( ) || value.size( ) > 1024 )
			return { };
		std::string result( value );
		for ( auto& c : result )
			c = c == '\\' ? '/' : char( std::tolower( static_cast< unsigned char >( c ) ) );
		return result;
	}

	inline bool resource_path( std::string_view value )
	{
		return value.starts_with( "materials/" ) && value.size( ) < 1024 && value.find_first_of( "\"\r\n:" ) == value.npos && value.find( ".." ) == value.npos;
	}

	/* name policy pairs with an owner check at the call site: actors using a map material never get a world override */
	inline bool eligible_material( std::string_view name, bool has_entity_owner )
	{
		if ( has_entity_owner || !resource_path( name ) || ( !name.ends_with( ".vmat" ) && !name.ends_with( ".vmat_c" ) ) )
			return false;
		constexpr std::string_view excluded[]{ "models/", "characters/", "weapons/", "viewmodel", "arms/", "gloves/", "sky", "cloud", "sun", "particle",
			                                   "effects/", "sprites/", "water", "glass", "decal", "overlay", "sprays", "stickers", "patches", "blood",
			                                   "tools/", "foliage", "vegetation", "compmat_", "_ignorez", "botox/" };
		return std::none_of( std::begin( excluded ), std::end( excluded ), [ & ]( auto word ) { return name.find( word ) != name.npos; } );
	}

	inline bool eligible_prop_material( std::string_view name )
	{
		if ( !resource_path( name ) )
			return false;
		if ( !name.starts_with( "materials/models/props" ) && !name.starts_with( "materials/props" ) )
			return false;
		auto world_name = std::string( name );
		if ( const auto at = world_name.find( "models/" ); at != world_name.npos )
			world_name.erase( at, 7 );
		return eligible_material( world_name, false );
	}

	/* ---- source2_data.h ---- */

	using Bytes = std::vector< std::uint8_t >;
	using Span  = std::span< const std::uint8_t >;
	constexpr std::size_t byte_limit = 128 * 1024 * 1024;

	inline void check( bool condition, const char* message )
	{
		if ( !condition )
			throw std::runtime_error( message );
	}

	inline std::size_t bounded( std::int64_t value, std::size_t maximum = byte_limit )
	{
		check( value >= 0 && std::uint64_t( value ) <= maximum, "Resource count/size exceeds its limit" );
		return std::size_t( value );
	}

	struct Cursor {
		Span bytes;
		std::size_t pos{ };
		Span take( std::size_t n )
		{
			check( pos <= bytes.size( ) && n <= bytes.size( ) - pos, "Truncated resource data" );
			auto r = bytes.subspan( pos, n );
			pos += n;
			return r;
		}
		template< class T >
		T read( )
		{
			T v;
			const auto b = take( sizeof( T ) );
			std::memcpy( &v, b.data( ), sizeof( v ) );
			return v;
		}
		void align( std::size_t n ) { take( ( n - pos % n ) % n ); }
		std::string string( std::size_t maximum = 4096 )
		{
			const auto start = pos;
			while ( pos < bytes.size( ) && bytes[ pos ] && pos - start < maximum )
				++pos;
			check( pos < bytes.size( ) && pos - start < maximum, "Unterminated resource string" );
			std::string value( reinterpret_cast< const char* >( bytes.data( ) + start ), pos - start );
			++pos;
			return value;
		}
	};

	inline Span slice( Span bytes, std::size_t offset, std::size_t length )
	{
		Cursor c{ bytes, offset };
		return c.take( length );
	}

	inline Bytes read_file( const std::filesystem::path& path, std::uint64_t offset, std::size_t length )
	{
		check( length <= byte_limit, "Resource file exceeds its limit" );
		std::ifstream f( path, std::ios::binary | std::ios::ate );
		check( bool( f ), "Could not open the installed game archive" );
		const auto size = f.tellg( );
		check( size >= 0 && offset <= std::uint64_t( size ) && length <= std::uint64_t( size ) - offset, "Resource extends beyond its archive" );
		f.seekg( std::streamoff( offset ) );
		Bytes data( length );
		check( bool( f.read( reinterpret_cast< char* >( data.data( ) ), std::streamsize( length ) ) ), "Could not read the installed game archive" );
		return data;
	}

	inline std::string path( std::string value )
	{
		check( !value.empty( ) && value.size( ) <= 1024, "Invalid resource path" );
		std::replace( value.begin( ), value.end( ), '\\', '/' );
		std::transform( value.begin( ), value.end( ), value.begin( ), []( unsigned char c ) { return char( std::tolower( c ) ); } );
		check( value.front( ) != '/' && value.find( ':' ) == value.npos && value.find( ".." ) == value.npos, "Unsafe resource path" );
		return value;
	}

	struct Entry {
		std::uint16_t archive{ };
		std::uint32_t offset{ }, length{ }, crc{ };
		Bytes preload;
	};

	/* pak01_dir.vpk, materials/ rows only ( Mori also keeps weapons/ models/ items_game for its skin editor ) */
	class Archive
	{
		std::filesystem::path directory_;
		std::uint64_t data_offset_{ };
		std::map< std::string, Entry, std::less<> > entries_;

	public:
		explicit Archive( const std::filesystem::path& game ) : directory_( game / "pak01_dir.vpk" )
		{
			auto header = read_file( directory_, 0, 12 );
			Cursor h{ header };
			check( h.read< std::uint32_t >( ) == 0x55aa1234, "Invalid VPK signature" );
			const auto version = h.read< std::uint32_t >( );
			check( version == 1 || version == 2, "Unsupported VPK version" );
			const auto tree_size   = bounded( h.read< std::uint32_t >( ) );
			const auto header_size = version == 2 ? 28 : 12;
			data_offset_           = header_size + tree_size;
			const auto tree        = read_file( directory_, header_size, tree_size );
			Cursor c{ tree };
			std::size_t count{ };
			for ( auto extension = c.string( ); !extension.empty( ); extension = c.string( ) )
				for ( auto folder = c.string( ); !folder.empty( ); folder = c.string( ) )
					for ( auto name = c.string( ); !name.empty( ); name = c.string( ) ) {
						check( ++count <= 2000000, "Too many VPK entries" );
						Entry e;
						e.crc              = c.read< std::uint32_t >( );
						const auto preload = c.read< std::uint16_t >( );
						e.archive          = c.read< std::uint16_t >( );
						e.offset           = c.read< std::uint32_t >( );
						e.length           = c.read< std::uint32_t >( );
						check( c.read< std::uint16_t >( ) == 0xffff, "Invalid VPK entry terminator" );
						const auto prefix = c.take( preload );
						if ( !folder.starts_with( "materials/" ) )
							continue;
						auto key = path( folder + "/" + name + "." + extension );
						check( entries_.size( ) < 400000, "Too many material resources" );
						e.preload.assign( prefix.begin( ), prefix.end( ) );
						entries_.insert_or_assign( std::move( key ), std::move( e ) );
					}
		}
		bool contains( const std::string& name ) const { return entries_.contains( path( name ) ); }
		Bytes read( const std::string& name ) const
		{
			const auto found = entries_.find( path( name ) );
			if ( found == entries_.end( ) )
				throw std::runtime_error( "Required material resource missing: " + name );
			const auto& e = found->second;
			check( e.length <= byte_limit - e.preload.size( ), "VPK entry is too large" );
			auto file            = directory_;
			std::uint64_t offset = e.offset;
			if ( e.archive == 0x7fff )
				offset += data_offset_;
			else {
				char suffix[ 32 ];
				std::snprintf( suffix, sizeof( suffix ), "pak01_%03u.vpk", unsigned( e.archive ) );
				file = directory_.parent_path( ) / suffix;
			}
			auto data = read_file( file, offset, e.length );
			data.insert( data.begin( ), e.preload.begin( ), e.preload.end( ) );
			return data;
		}
	};

	struct Block {
		std::string type;
		std::size_t offset{ }, size{ };
	};

	struct Resource {
		Bytes bytes;
		std::vector< Block > blocks;
		explicit Resource( Bytes data ) : bytes( std::move( data ) )
		{
			Cursor h{ bytes };
			const auto declared = h.read< std::uint32_t >( );
			check( declared <= bytes.size( ) && h.read< std::uint16_t >( ) == 12, "Unsupported Source 2 resource header" );
			h.read< std::uint16_t >( );
			const auto table = std::size_t( 8 ) + h.read< std::uint32_t >( );
			const auto count = bounded( h.read< std::uint32_t >( ), 2048 );
			Cursor c{ bytes, table };
			for ( std::size_t i = 0; i < count; ++i ) {
				const auto type        = c.take( 4 );
				const auto relative_at = c.pos;
				const auto relative    = c.read< std::uint32_t >( );
				const auto size        = c.read< std::uint32_t >( );
				const auto offset      = relative_at + relative;
				slice( bytes, offset, size );
				blocks.push_back( { std::string( reinterpret_cast< const char* >( type.data( ) ), 4 ), offset, size } );
			}
		}
		Span block( std::size_t index ) const
		{
			check( index < blocks.size( ), "Invalid resource block index" );
			const auto& b = blocks[ index ];
			return slice( bytes, b.offset, b.size );
		}
		std::size_t index( const char* type ) const
		{
			for ( std::size_t i = 0; i < blocks.size( ); ++i )
				if ( blocks[ i ].type == type )
					return i;
			throw std::runtime_error( std::string( "Missing resource block: " ) + type );
		}
	};

	struct Node {
		using Array  = std::vector< Node >;
		using Object = std::map< std::string, Node, std::less<> >;
		std::variant< std::monostate, bool, std::int64_t, std::uint64_t, double, std::string, Bytes, Array, Object > value;
		const Node& get( std::string_view name ) const
		{
			static const Node empty;
			const auto* o = std::get_if< Object >( &value );
			if ( o )
				if ( auto it = o->find( name ); it != o->end( ) )
					return it->second;
			return empty;
		}
		bool has( std::string_view name ) const
		{
			const auto* o = std::get_if< Object >( &value );
			return o && o->contains( name );
		}
		const Array& array( ) const
		{
			static const Array empty;
			const auto* a = std::get_if< Array >( &value );
			return a ? *a : empty;
		}
		std::string text( ) const
		{
			const auto* s = std::get_if< std::string >( &value );
			return s ? *s : std::string{ };
		}
		std::int64_t integer( std::int64_t fallback = 0 ) const
		{
			if ( const auto* n = std::get_if< std::int64_t >( &value ) )
				return *n;
			if ( const auto* n = std::get_if< std::uint64_t >( &value ) ) {
				check( *n <= INT64_MAX, "Integer overflows its resource field" );
				return std::int64_t( *n );
			}
			if ( const auto* b = std::get_if< bool >( &value ) )
				return *b;
			return fallback;
		}
	};

	/* tier0 exports ( installed tier0.dll export table: V_LZ4_decompress_safe, V_LZ4_decompress_safe_continue, V_ZSTD_decompress, V_ZSTD_isError ) */
	struct codecs_t {
		int( __cdecl* lz4 )( const char*, char*, int, int ) = nullptr;
		int( __cdecl* lz4_continue )( void*, const char*, char*, int, int ) = nullptr;
		std::size_t( __cdecl* zstd )( void*, std::size_t, const void*, std::size_t ) = nullptr;
		unsigned( __cdecl* zstd_error )( std::size_t ) = nullptr;
	};

	inline const codecs_t& codecs( )
	{
		static const codecs_t c = [] {
			codecs_t out{ };
			if ( const HMODULE tier0 = GetModuleHandleA( "tier0.dll" ) ) {
				out.lz4          = reinterpret_cast< decltype( out.lz4 ) >( GetProcAddress( tier0, "V_LZ4_decompress_safe" ) );
				out.lz4_continue = reinterpret_cast< decltype( out.lz4_continue ) >( GetProcAddress( tier0, "V_LZ4_decompress_safe_continue" ) );
				out.zstd         = reinterpret_cast< decltype( out.zstd ) >( GetProcAddress( tier0, "V_ZSTD_decompress" ) );
				out.zstd_error   = reinterpret_cast< decltype( out.zstd_error ) >( GetProcAddress( tier0, "V_ZSTD_isError" ) );
			}
			return out;
		}( );
		return c;
	}

	inline Bytes decompress( Span input, std::size_t size, unsigned method )
	{
		check( size <= byte_limit, "Decompressed resource exceeds its limit" );
		Bytes out( size );
		const codecs_t& c = codecs( );
		if ( !method ) {
			check( input.size( ) == size, "Invalid uncompressed resource size" );
			std::copy( input.begin( ), input.end( ), out.begin( ) );
		} else if ( method == 1 ) {
			check( c.lz4 && c.lz4( reinterpret_cast< const char* >( input.data( ) ), reinterpret_cast< char* >( out.data( ) ), int( input.size( ) ), int( size ) ) == int( size ),
			       "Invalid LZ4 resource" );
		} else if ( method == 2 ) {
			check( c.zstd && c.zstd_error, "Zstandard decoder unavailable" );
			const auto n = c.zstd( out.data( ), out.size( ), input.data( ), input.size( ) );
			check( !c.zstd_error( n ) && n == size, "Invalid Zstandard resource" );
		} else
			throw std::runtime_error( "Unsupported resource compression" );
		return out;
	}

	class KV3
	{
		struct Lanes {
			Cursor b1, b2, b4, b8;
		} main_, auxiliary_;
		Lanes* aux_{ };
		Cursor types_, objects_;
		unsigned version_{ };
		std::size_t nodes_{ }, next_blob_{ };
		std::vector< std::string > strings_;
		std::vector< Bytes > blobs_;
		Bytes first_, second_;

		unsigned type( )
		{
			auto t = types_.read< std::uint8_t >( );
			if ( t & 0x80 )
				types_.take( 1 );
			if ( version_ >= 3 && ( t & 0x40 ) )
				types_.take( 1 );
			return t & ( version_ >= 3 ? 0x3f : 0x7f );
		}
		std::string string( std::int32_t i ) const { return i >= 0 && std::size_t( i ) < strings_.size( ) ? strings_[ i ] : std::string{ }; }
		Node value( unsigned t, Lanes& lane, unsigned depth )
		{
			check( depth < 64 && ++nodes_ <= 1000000, "KV3 nesting/node limit exceeded" );
			Node n;
			switch ( t ) {
			case 1: break;
			case 2: n.value = lane.b1.read< std::uint8_t >( ) != 0; break;
			case 3: n.value = lane.b8.read< std::int64_t >( ); break;
			case 4: n.value = lane.b8.read< std::uint64_t >( ); break;
			case 5: n.value = lane.b8.read< double >( ); break;
			case 6: n.value = string( main_.b4.read< std::int32_t >( ) ); break;
			case 7:
				if ( version_ >= 2 ) {
					check( next_blob_ < blobs_.size( ), "KV3 blob index out of range" );
					n.value = std::move( blobs_[ next_blob_++ ] );
				} else {
					const auto b = main_.b1.take( bounded( main_.b4.read< std::int32_t >( ) ) );
					n.value      = Bytes( b.begin( ), b.end( ) );
				}
				break;
			case 8:
			case 10:
			case 24:
			case 25: {
				const auto count   = bounded( ( t == 24 || t == 25 ) ? main_.b1.read< std::uint8_t >( ) : main_.b4.read< std::int32_t >( ), 1000000 );
				const auto subtype = t == 8 ? 0 : type( );
				Node::Array a;
				a.reserve( count );
				for ( std::size_t i = 0; i < count; ++i )
					a.push_back( value( t == 8 ? type( ) : subtype, t == 25 ? *aux_ : main_, depth + 1 ) );
				n.value = std::move( a );
				break;
			}
			case 9: {
				const auto count = bounded( version_ >= 5 ? objects_.read< std::int32_t >( ) : main_.b4.read< std::int32_t >( ), 100000 );
				Node::Object object;
				for ( std::size_t i = 0; i < count; ++i ) {
					const auto field_type = type( );
					auto name             = string( main_.b4.read< std::int32_t >( ) );
					object.insert_or_assign( std::move( name ), value( field_type, main_, depth + 1 ) );
				}
				n.value = std::move( object );
				break;
			}
			case 11: n.value = std::int64_t( lane.b4.read< std::int32_t >( ) ); break;
			case 12: n.value = std::uint64_t( lane.b4.read< std::uint32_t >( ) ); break;
			case 13:
			case 14: n.value = t == 13; break;
			case 15:
			case 16: n.value = std::int64_t( t == 16 ); break;
			case 17:
			case 18: n.value = double( t == 18 ); break;
			case 19: n.value = double( lane.b4.read< float >( ) ); break;
			case 20: n.value = std::int64_t( lane.b2.read< std::int16_t >( ) ); break;
			case 21: n.value = std::uint64_t( lane.b2.read< std::uint16_t >( ) ); break;
			case 22: n.value = std::int64_t( lane.b1.read< std::int8_t >( ) ); break;
			case 23: n.value = std::uint64_t( lane.b1.read< std::uint8_t >( ) ); break;
			case 26:
			case 27: n.value = std::uint64_t( t == 27 ); break;
			default: throw std::runtime_error( "Unsupported KV3 node type" );
			}
			return n;
		}
		static Lanes lanes( Cursor& c, std::array< std::size_t, 4 > counts, bool old )
		{
			Lanes l;
			Cursor* dst[]{ &l.b1, &l.b2, &l.b4, &l.b8 };
			const std::size_t widths[]{ 1, 2, 4, 8 };
			for ( int i = 0; i < 4; ++i )
				if ( counts[ i ] ) {
					c.align( widths[ i ] );
					dst[ i ]->bytes = c.take( bounded( counts[ i ] * widths[ i ] ) );
				}
			if ( old && !counts[ 3 ] )
				c.align( 8 );
			return l;
		}

	public:
		Node read( Span block )
		{
			Cursor r{ block };
			const auto magic = r.read< std::uint32_t >( );
			version_         = magic & 255;
			check( ( magic & 0xffffff00 ) == 0x4b563300 && version_ >= 1 && version_ <= 5, "Unsupported binary KV3 format" );
			r.take( 16 );
			const auto compression = r.read< std::uint32_t >( );
			check( compression <= 2, "Unsupported KV3 compression" );
			std::size_t frame{ }, types{ }, blocks{ }, blob_size{ }, blob_sizes{ }, uncomp{ }, comp{ };
			std::array< std::size_t, 4 > counts{ };
			if ( version_ >= 2 ) {
				check( r.read< std::uint16_t >( ) == 0, "Unsupported KV3 dictionary" );
				frame = r.read< std::uint16_t >( );
			}
			counts[ 0 ] = bounded( r.read< std::int32_t >( ) );
			counts[ 2 ] = bounded( r.read< std::int32_t >( ) );
			counts[ 3 ] = bounded( r.read< std::int32_t >( ) );
			if ( version_ >= 2 ) {
				types = bounded( r.read< std::int32_t >( ) );
				r.take( 4 );
			}
			uncomp = bounded( r.read< std::int32_t >( ) );
			if ( version_ >= 2 ) {
				comp      = bounded( r.read< std::int32_t >( ) );
				blocks    = bounded( r.read< std::int32_t >( ), 100000 );
				blob_size = bounded( r.read< std::int32_t >( ) );
			} else
				comp = block.size( ) - r.pos;
			if ( version_ >= 4 ) {
				counts[ 1 ] = bounded( r.read< std::int32_t >( ) );
				blob_sizes  = bounded( r.read< std::int32_t >( ) );
			}
			auto size1 = uncomp, compressed1 = comp;
			std::size_t size2{ }, compressed2{ }, object_count{ };
			std::array< std::size_t, 4 > counts2{ };
			if ( version_ >= 5 ) {
				size1       = bounded( r.read< std::int32_t >( ) );
				compressed1 = bounded( r.read< std::int32_t >( ) );
				size2       = bounded( r.read< std::int32_t >( ) );
				compressed2 = bounded( r.read< std::int32_t >( ) );
				for ( auto& n : counts2 )
					n = bounded( r.read< std::int32_t >( ) );
				r.take( 4 );
				object_count = bounded( r.read< std::int32_t >( ), 100000 );
				r.take( 8 );
				check( size1 + size2 == uncomp && compressed1 + compressed2 <= comp, "Invalid KV3 split buffer sizes" );
			}
			first_ = decompress( r.take( compression ? compressed1 : size1 ), bounded( size1 + ( ( version_ < 5 && compression == 2 ) ? blob_size : 0 ) ), compression );
			Cursor b1{ slice( first_, 0, size1 ) };
			auxiliary_              = lanes( b1, counts, version_ < 5 );
			aux_                    = &auxiliary_;
			const auto string_count = bounded( auxiliary_.b4.read< std::int32_t >( ), 1000000 );
			strings_.reserve( string_count );
			if ( version_ >= 5 )
				for ( std::size_t i = 0; i < string_count; ++i )
					strings_.push_back( auxiliary_.b1.string( ) );
			else {
				main_            = auxiliary_;
				aux_             = &main_;
				const auto start = b1.pos;
				for ( std::size_t i = 0; i < string_count; ++i )
					strings_.push_back( b1.string( ) );
				const auto length = version_ == 1 ? size1 - b1.pos - 4 : types - ( b1.pos - start );
				types_.bytes      = b1.take( length );
			}
			Cursor tail = b1;
			if ( version_ >= 5 ) {
				second_ = decompress( r.take( compression ? compressed2 : size2 ), size2, compression );
				Cursor b2{ second_ };
				objects_.bytes = b2.take( object_count * 4 );
				main_          = lanes( b2, counts2, false );
				types_.bytes   = b2.take( types );
				tail           = b2;
			}
			std::vector< std::size_t > lengths;
			std::size_t total{ };
			for ( std::size_t i = 0; i < blocks; ++i ) {
				const auto n = bounded( tail.read< std::int32_t >( ) );
				check( n <= blob_size - total, "Invalid KV3 blob length" );
				lengths.push_back( n );
				total += n;
			}
			check( total == blob_size && tail.read< std::uint32_t >( ) == 0xffeedd00, "Invalid KV3 blob table/trailer" );
			if ( blocks ) {
				Bytes decoded;
				if ( compression == 2 && version_ >= 5 )
					decoded = decompress( r.take( comp - compressed1 - compressed2 ), blob_size, 2 );
				else if ( compression == 2 ) {
					const auto raw = slice( first_, size1, blob_size );
					decoded.assign( raw.begin( ), raw.end( ) );
				} else if ( !compression ) {
					const auto raw = r.take( blob_size );
					decoded.assign( raw.begin( ), raw.end( ) );
				} else {
					check( frame == 16384 && codecs( ).lz4_continue, "Unsupported KV3 LZ4 frame size" );
					decoded.resize( blob_size );
					/* zeroed LZ4_streamDecode_t ( 32 bytes on x64 ) = fresh stream; frames land back to back, so the continue
					   decoder sees the same <= 64 KiB prefix dictionary Mori passes to LZ4_decompress_safe_usingDict */
					alignas( 8 ) std::uint8_t stream[ 64 ]{ };
					std::size_t offset{ };
					for ( auto length : lengths )
						for ( std::size_t written = 0; written < length; ) {
							const auto packed   = r.take( tail.read< std::uint16_t >( ) );
							const auto capacity = ( std::min )( frame, length - written );
							const auto n = codecs( ).lz4_continue( stream, reinterpret_cast< const char* >( packed.data( ) ), reinterpret_cast< char* >( decoded.data( ) + offset ),
							                                       int( packed.size( ) ), int( capacity ) );
							check( n > 0 && std::size_t( n ) <= capacity, "Invalid KV3 LZ4 blob frame" );
							written += n;
							offset += n;
						}
				}
				std::size_t offset{ };
				for ( auto length : lengths ) {
					const auto raw = slice( decoded, offset, length );
					blobs_.emplace_back( raw.begin( ), raw.end( ) );
					offset += length;
				}
				check( r.read< std::uint32_t >( ) == 0xffeedd00, "Invalid KV3 blob trailer" );
			}
			return value( type( ), main_, 0 );
		}
	};

	/* ---- which materials take the wireframe ---- */

	inline constexpr std::size_t material_limit = 256;

	struct Definition {
		std::string key;
		bool opaque_world{ };
	};

	inline double number( const Node& node )
	{
		if ( const auto* value = std::get_if< double >( &node.value ) )
			return *value;
		if ( const auto* value = std::get_if< std::int64_t >( &node.value ) )
			return double( *value );
		if ( const auto* value = std::get_if< std::uint64_t >( &node.value ) )
			return double( *value );
		throw std::runtime_error( "Unexpected material number" );
	}

	inline bool opaque_world_material( const Node& material )
	{
		constexpr std::string_view shaders[]{ "csgo_environment.vfx", "csgo_environment_blend.vfx", "csgo_complex.vfx",         "csgo_simple.vfx",
			                                  "csgo_simple_2way_blend.vfx", "csgo_simple_3layer_parallax.vfx", "csgo_lightmappedgeneric.vfx", "csgo_lightmapped_4wayblend.vfx" };
		const auto shader = material.get( "m_shaderName" ).text( );
		if ( std::find( std::begin( shaders ), std::end( shaders ), shader ) == std::end( shaders ) )
			return false;
		for ( const auto& entry : material.get( "m_intParams" ).array( ) ) {
			if ( !entry.get( "m_nValue" ).integer( ) )
				continue;
			const auto name = normalize( entry.get( "m_name" ).text( ) );
			constexpr std::string_view special[]{ "transluc", "alpha_test", "alphatest", "decal", "water", "glass", "disable_z", "overlay", "additive", "particle" };
			if ( std::any_of( std::begin( special ), std::end( special ), [ & ]( auto part ) { return name.find( part ) != name.npos; } ) )
				return false;
		}
		for ( const auto& entry : material.get( "m_floatParams" ).array( ) ) {
			const auto name = normalize( entry.get( "m_name" ).text( ) );
			if ( ( name == "g_flopacity" || name == "g_flopacityscale" ) && number( entry.get( "m_flValue" ) ) < 1.0 )
				return false;
		}
		return true;
	}

	/* map VPK: same format, own directory name ( ar_pool_day.vpk ships 85 vmat_c ) */
	class MapArchive
	{
		std::filesystem::path file_;
		std::uint64_t data_offset_{ };
		std::map< std::string, Entry, std::less<> > entries_;

	public:
		explicit MapArchive( std::filesystem::path file ) : file_( std::move( file ) )
		{
			const auto header = read_file( file_, 0, 12 );
			Cursor h{ header };
			check( h.read< std::uint32_t >( ) == 0x55aa1234, "Invalid map VPK" );
			const auto version = h.read< std::uint32_t >( );
			check( version == 1 || version == 2, "Unsupported map VPK" );
			const auto tree_size   = bounded( h.read< std::uint32_t >( ), 32 * 1024 * 1024 );
			const auto header_size = version == 2 ? 28u : 12u;
			data_offset_           = header_size + tree_size;
			const auto tree        = read_file( file_, header_size, tree_size );
			Cursor c{ tree };
			std::size_t count{ };
			for ( auto extension = c.string( ); !extension.empty( ); extension = c.string( ) )
				for ( auto folder = c.string( ); !folder.empty( ); folder = c.string( ) )
					for ( auto name = c.string( ); !name.empty( ); name = c.string( ) ) {
						check( ++count < 1000000, "Map VPK entry limit" );
						Entry entry;
						entry.crc          = c.read< std::uint32_t >( );
						const auto preload = c.read< std::uint16_t >( );
						entry.archive      = c.read< std::uint16_t >( );
						entry.offset       = c.read< std::uint32_t >( );
						entry.length       = c.read< std::uint32_t >( );
						check( c.read< std::uint16_t >( ) == 0xffff, "Invalid map VPK entry" );
						const auto prefix = c.take( preload );
						if ( !folder.starts_with( "materials/" ) )
							continue;
						entry.preload.assign( prefix.begin( ), prefix.end( ) );
						entries_.emplace( path( folder + "/" + name + "." + extension ), std::move( entry ) );
					}
		}
		bool contains( const std::string& name ) const { return entries_.contains( name ); }
		Bytes read( const std::string& name ) const
		{
			const auto& entry = entries_.at( name );
			check( entry.length <= byte_limit - entry.preload.size( ), "Map resource limit" );
			auto file   = file_;
			auto offset = std::uint64_t( entry.offset );
			if ( entry.archive == 0x7fff )
				offset += data_offset_;
			else {
				auto stem = file_.stem( ).string( );
				if ( stem.ends_with( "_dir" ) )
					stem.resize( stem.size( ) - 4 );
				char suffix[ 24 ];
				std::snprintf( suffix, sizeof( suffix ), "_%03u.vpk", unsigned( entry.archive ) );
				file = file_.parent_path( ) / ( stem + suffix );
			}
			auto result = read_file( file, offset, entry.length );
			result.insert( result.begin( ), entry.preload.begin( ), entry.preload.end( ) );
			return result;
		}
	};

	inline std::string map_path( std::string_view name )
	{
		auto result = normalize( name );
		if ( result.starts_with( "maps/" ) )
			result.erase( 0, 5 );
		if ( result.ends_with( ".vpk" ) )
			result.resize( result.size( ) - 4 );
		check( !result.empty( ) && result.size( ) < 256 && result.find( ".." ) == result.npos && result.find_first_of( "\\:\"\r\n" ) == result.npos && result.front( ) != '/',
		       "Invalid map name" );
		return result;
	}

	/* one worker thread: archive reads, decompression, kv3 decode. never touches native game state */
	class Preparation
	{
		struct Request {
			std::string key, material, map;
		};
		std::mutex mutex_;
		std::condition_variable cv_;
		bool stop_{ };
		std::deque< Request > requests_;
		std::deque< Definition > ready_;
		std::set< std::string > seen_;
		std::filesystem::path game_;
		std::thread worker_;

		void work( )
		{
			std::unique_ptr< Archive > archive;
			std::unique_ptr< MapArchive > map;
			std::string selected_map;
			for ( ;; ) {
				Request request;
				{
					std::unique_lock lock( mutex_ );
					cv_.wait( lock, [ & ] { return stop_ || !requests_.empty( ); } );
					if ( stop_ )
						return;
					request = std::move( requests_.front( ) );
					requests_.pop_front( );
				}
				Definition definition;
				definition.key = request.key;
				try {
					if ( !archive )
						archive = std::make_unique< Archive >( game_ );
					if ( request.map != selected_map ) {
						map.reset( );
						selected_map = request.map;
						if ( !request.map.empty( ) ) {
							const auto file = game_ / "maps" / ( map_path( request.map ) + ".vpk" );
							if ( std::filesystem::is_regular_file( file ) )
								map = std::make_unique< MapArchive >( file );
						}
					}
					auto name = request.material;
					if ( !name.ends_with( "_c" ) )
						name += "_c";
					Bytes bytes;
					if ( map && map->contains( name ) )
						bytes = map->read( name );
					else if ( archive->contains( name ) )
						bytes = archive->read( name );
					else
						throw std::runtime_error( "Original surface resource is unavailable" );
					Resource resource{ std::move( bytes ) };
					auto original           = KV3{ }.read( resource.block( resource.index( "DATA" ) ) );
					definition.opaque_world = opaque_world_material( original );
				} catch ( const std::exception& ) {
					/* unreadable = not opaque, keeps its plain draw */
				}
				{
					std::scoped_lock lock( mutex_ );
					if ( stop_ )
						return;
					ready_.push_back( std::move( definition ) );
				}
			}
		}

	public:
		explicit Preparation( std::filesystem::path game ) : game_( std::move( game ) ), worker_( [ this ] { work( ); } ) { }
		~Preparation( )
		{
			{
				std::scoped_lock lock( mutex_ );
				stop_ = true;
			}
			cv_.notify_all( );
			if ( worker_.joinable( ) )
				worker_.join( );
		}
		void request( const std::string& key, const std::string& material, const std::string& map )
		{
			std::scoped_lock lock( mutex_ );
			if ( seen_.size( ) >= material_limit || !seen_.insert( key ).second )
				return;
			requests_.push_back( { key, material, map } );
			cv_.notify_one( );
		}
		std::vector< Definition > take_ready( std::size_t limit )
		{
			std::scoped_lock lock( mutex_ );
			std::vector< Definition > result;
			while ( !ready_.empty( ) && result.size( ) < limit ) {
				result.push_back( std::move( ready_.front( ) ) );
				ready_.pop_front( );
			}
			return result;
		}
	};
}
