#define _CRT_SECURE_NO_WARNINGS

#include "extras.h"
#include "media.h"
#include "media_audio_bands.h"
#include "media_kopuz.h"
#include "media_file.h"
#include "../../../ext/json/json.hpp"

#pragma comment( lib, "windowsapp" )

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/base.h>

#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <audiopolicy.h>
#include <appmodel.h>
#include <d3d11.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <optional>
#include <sstream>
#include <thread>
#include <tuple>
#include <unordered_map>

#pragma comment( lib, "shell32" )
#pragma comment( lib, "ole32" )
#pragma comment( lib, "mmdevapi" )
#pragma comment( lib, "winhttp.lib" )

/* f_hud ( hud/spectator_shim.h ) owns these: same declarations, same entities */
namespace n_misc
{
	struct media_look_t {
		bool m_box     = true;
		ImU32 m_title  = IM_COL32( 255, 255, 255, 255 );
		ImU32 m_artist = IM_COL32( 146, 144, 145, 255 );
		int m_fx       = 0;
	};

	bool media_player_donor_look( int style, media_look_t& look );
	void media_player_donor_frame( ImDrawList* list, ImVec2 min, ImVec2 max, int style );

	inline ImVec4 g_watermark_box{ };
}

namespace
{
	using namespace winrt::Windows::Graphics::Imaging;
	using namespace winrt::Windows::Media::Control;
	using namespace winrt::Windows::Storage::Streams;

	constexpr int k_art_side = 128;

	std::atomic< bool > s_stop{ false };
	std::thread s_media_thread{ }, s_lyrics_thread{ }, s_visualizer_thread{ };

	bool debug_log( ) { return GET_VARIABLE( g_variables.m_debug_log, bool ); }

	std::string to_utf8( const std::wstring_view text )
	{
		if ( text.empty( ) )
			return { };

		const int size = WideCharToMultiByte( CP_UTF8, 0, text.data( ), static_cast< int >( text.size( ) ), nullptr, 0, nullptr, nullptr );
		if ( size <= 0 )
			return { };

		std::string out( size, '\0' );
		WideCharToMultiByte( CP_UTF8, 0, text.data( ), static_cast< int >( text.size( ) ), out.data( ), size, nullptr, nullptr );
		return out;
	}

	template< typename t >
	void safe_release( t*& pointer )
	{
		if ( pointer ) {
			pointer->Release( );
			pointer = nullptr;
		}
	}

	std::wstring lower( std::wstring text )
	{
		for ( auto& c : text )
			c = static_cast< wchar_t >( std::towlower( c ) );
		return text;
	}

	std::wstring exe_stem( std::wstring name )
	{
		name = lower( std::move( name ) );
		if ( const auto slash = name.find_last_of( L"\\/" ); slash != std::wstring::npos )
			name.erase( 0, slash + 1 );
		if ( name.size( ) > 4 && name.ends_with( L".exe" ) )
			name.resize( name.size( ) - 4 );
		return name;
	}

	std::wstring strip_album( std::wstring artist )
	{
		const auto dash = artist.find( L'\x2014' );
		if ( dash == std::wstring::npos )
			return artist;

		artist.resize( dash );
		while ( !artist.empty( ) && std::iswspace( artist.back( ) ) )
			artist.pop_back( );

		return artist;
	}

	template< typename op_t >
	auto await_for( const op_t& op ) -> decltype( op.GetResults( ) )
	{
		if ( op.wait_for( std::chrono::seconds( 2 ) ) == winrt::Windows::Foundation::AsyncStatus::Completed )
			return op.GetResults( );

		op.Cancel( );
		return nullptr;
	}

	bool is_playing( const GlobalSystemMediaTransportControlsSession& session )
	{
		try {
			const auto info = session.GetPlaybackInfo( );
			return info && info.PlaybackStatus( ) == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
		} catch ( ... ) {
			return false;
		}
	}

	GlobalSystemMediaTransportControlsSession pick_session( const GlobalSystemMediaTransportControlsSessionManager& manager )
	{
		const auto current = manager.GetCurrentSession( );
		if ( current && is_playing( current ) )
			return current;

		const auto sessions = manager.GetSessions( );
		for ( const auto& session : sessions )
			if ( is_playing( session ) )
				return session;

		if ( current )
			return current;

		return sessions.Size( ) ? sessions.GetAt( 0 ) : nullptr;
	}

	std::vector< unsigned char > read_thumbnail( const GlobalSystemMediaTransportControlsSessionMediaProperties& info )
	{
		try {
			const auto reference = info.Thumbnail( );
			if ( !reference )
				return { };

			const auto stream = await_for( reference.OpenReadAsync( ) );
			if ( !stream || !stream.Size( ) || stream.Size( ) > 16u * 1024u * 1024u )
				return { };

			Buffer buffer( static_cast< uint32_t >( stream.Size( ) ) );
			const auto read = await_for( stream.ReadAsync( buffer, buffer.Capacity( ), InputStreamOptions::ReadAhead ) );
			if ( !read )
				return { };

			return { read.data( ), read.data( ) + read.Length( ) };
		} catch ( ... ) {
			return { };
		}
	}

	/* csgo d3dx loaded jpg / png / bmp at 128 x 128: here windows' decoders ( + webp, avif, gif ) straight to 128 x 128 bgra, empty = none */
	std::vector< unsigned char > decode_art( const std::vector< unsigned char >& bytes )
	{
		if ( bytes.empty( ) )
			return { };

		try {
			Buffer buffer( static_cast< uint32_t >( bytes.size( ) ) );
			std::copy( bytes.begin( ), bytes.end( ), buffer.data( ) );
			buffer.Length( static_cast< uint32_t >( bytes.size( ) ) );

			InMemoryRandomAccessStream stream{ };
			stream.WriteAsync( buffer ).get( );
			stream.Seek( 0 );

			const auto decoder = await_for( BitmapDecoder::CreateAsync( stream ) );
			if ( !decoder )
				return { };

			BitmapTransform transform{ };
			transform.ScaledWidth( k_art_side );
			transform.ScaledHeight( k_art_side );
			transform.InterpolationMode( BitmapInterpolationMode::Fant );

			const auto provider = await_for( decoder.GetPixelDataAsync( BitmapPixelFormat::Bgra8, BitmapAlphaMode::Straight, transform,
			                                                            ExifOrientationMode::IgnoreExifOrientation, ColorManagementMode::DoNotColorManage ) );
			if ( !provider )
				return { };

			const auto pixels = provider.DetachPixelData( );
			constexpr std::size_t k_bytes = k_art_side * k_art_side * 4;
			if ( pixels.size( ) < k_bytes )
				return { };
			return { pixels.begin( ), pixels.begin( ) + k_bytes };
		} catch ( ... ) {
			return { };
		}
	}

	std::wstring process_path( const DWORD pid )
	{
		const HANDLE process = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid );
		if ( !process )
			return { };

		wchar_t path[ MAX_PATH ]{ };
		DWORD size    = MAX_PATH;
		const bool ok = QueryFullProcessImageNameW( process, 0, path, &size );
		CloseHandle( process );
		return ok ? lower( path ) : std::wstring{ };
	}

	std::vector< std::wstring > session_apps( IMMDeviceEnumerator* enumerator, const EDataFlow flow, const bool sounding )
	{
		std::vector< std::wstring > out{ };
		IMMDevice* device                 = nullptr;
		IAudioSessionManager2* manager    = nullptr;
		IAudioSessionEnumerator* sessions = nullptr;
		int count                         = 0;

		if ( SUCCEEDED( enumerator->GetDefaultAudioEndpoint( flow, eConsole, &device ) ) &&
		     SUCCEEDED( device->Activate( __uuidof( IAudioSessionManager2 ), CLSCTX_ALL, nullptr, reinterpret_cast< void** >( &manager ) ) ) &&
		     SUCCEEDED( manager->GetSessionEnumerator( &sessions ) ) && SUCCEEDED( sessions->GetCount( &count ) ) ) {
			for ( int i = 0; i < count; i++ ) {
				IAudioSessionControl* control   = nullptr;
				IAudioSessionControl2* control2 = nullptr;
				IAudioMeterInformation* meter   = nullptr;
				AudioSessionState state         = AudioSessionStateInactive;
				DWORD pid                       = 0;
				float peak                      = 0.f;

				if ( SUCCEEDED( sessions->GetSession( i, &control ) ) && SUCCEEDED( control->GetState( &state ) ) && state == AudioSessionStateActive &&
				     SUCCEEDED( control->QueryInterface( IID_PPV_ARGS( &control2 ) ) ) && control2->IsSystemSoundsSession( ) == S_FALSE &&
				     SUCCEEDED( control2->GetProcessId( &pid ) ) && pid &&
				     ( !sounding || ( SUCCEEDED( control->QueryInterface( IID_PPV_ARGS( &meter ) ) ) && SUCCEEDED( meter->GetPeakValue( &peak ) ) && peak > 0.001f ) ) ) {
					if ( auto path = process_path( pid ); !path.empty( ) )
						out.push_back( std::move( path ) );
				}

				safe_release( meter );
				safe_release( control2 );
				safe_release( control );
			}
		}

		safe_release( sessions );
		safe_release( manager );
		safe_release( device );
		return out;
	}

	std::wstring steam_title( const std::wstring& path )
	{
		struct search_t {
			const std::wstring* m_path;
			std::vector< std::wstring > m_titles;
		} search{ &path, { } };

		EnumWindows(
			[]( HWND window, LPARAM param ) -> BOOL {
				auto& search = *reinterpret_cast< search_t* >( param );

				DWORD pid = 0;
				GetWindowThreadProcessId( window, &pid );
				wchar_t text[ 512 ]{ };
				if ( pid == GetCurrentProcessId( ) || !GetWindowTextW( window, text, 512 ) || process_path( pid ) != *search.m_path )
					return TRUE;

				static constexpr const wchar_t* k_ui[]{ L"menu", L"default ime", L"msctfime ui", L"temp window", L"friends list" };
				const auto low = lower( text );
				if ( !low.starts_with( L"steam" ) && std::find( std::begin( k_ui ), std::end( k_ui ), low ) == std::end( k_ui ) )
					search.m_titles.emplace_back( text );
				return TRUE;
			},
			reinterpret_cast< LPARAM >( &search ) );

		/* media thread only */
		static std::wstring s_logged{ };
		std::wstring all{ };
		for ( const auto& title : search.m_titles )
			all += title + L" | ";
		if ( all != s_logged ) {
			s_logged = all;
			n_extras::log( "MEDIA: steam titles %s", to_utf8( all ).c_str( ) );
		}

		const auto song = std::find_if( search.m_titles.begin( ), search.m_titles.end( ), []( const std::wstring& t ) { return t.find( L" - " ) != std::wstring::npos; } );
		if ( song != search.m_titles.end( ) )
			return *song;
		return search.m_titles.empty( ) ? L"Steam overlay browser" : search.m_titles.front( );
	}

	std::wstring window_title( const std::wstring& path )
	{
		if ( exe_stem( path ) == L"steamwebhelper" )
			return steam_title( path );

		struct search_t {
			const std::wstring* m_path;
			std::wstring m_title;
		} search{ &path, { } };

		EnumWindows(
			[]( HWND window, LPARAM param ) -> BOOL {
				auto& search = *reinterpret_cast< search_t* >( param );

				/* own windows skipped before GetWindowText: same-process text is a SendMessage to the game thread */
				DWORD pid = 0;
				GetWindowThreadProcessId( window, &pid );
				if ( !IsWindowVisible( window ) || GetWindow( window, GW_OWNER ) || pid == GetCurrentProcessId( ) )
					return TRUE;

				wchar_t text[ 512 ]{ };
				if ( !GetWindowTextW( window, text, 512 ) || process_path( pid ) != *search.m_path )
					return TRUE;

				search.m_title = text;
				return FALSE;
			},
			reinterpret_cast< LPARAM >( &search ) );

		return search.m_title;
	}

	void split_title( std::wstring text, const std::wstring& stem, std::wstring& artist, std::wstring& title )
	{
		std::size_t last = 0;
		for ( const wchar_t* cut : { L" - ", L" [", L" | " } )
			if ( const auto at = text.rfind( cut ); at != std::wstring::npos )
				last = ( std::max )( last, at );
		if ( const auto tail = lower( text.substr( last ) );
		     last && ( tail.find( stem ) != std::wstring::npos || tail.find( L"youtube" ) != std::wstring::npos || tail.find( L"soundcloud" ) != std::wstring::npos ) )
			text.resize( last );

		if ( text.starts_with( L"(" ) )
			if ( const auto close = text.find( L") " ); close != std::wstring::npos && close > 1 && close <= 3 &&
			                                            std::all_of( text.begin( ) + 1, text.begin( ) + close, []( wchar_t c ) { return std::iswdigit( c ); } ) )
				text.erase( 0, close + 2 );

		std::size_t digits = 0;
		while ( digits < text.size( ) && std::iswdigit( text[ digits ] ) )
			digits++;
		if ( digits && text.compare( digits, 2, L". " ) == 0 )
			text.erase( 0, digits + 2 );

		if ( const auto dot = text.rfind( L'.' ); dot != std::wstring::npos ) {
			static constexpr const wchar_t* k_media[]{ L".mp3", L".flac", L".wav", L".ogg", L".opus", L".m4a", L".aac", L".wma", L".mp4", L".mkv", L".webm" };
			const auto ext = lower( text.substr( dot ) );
			if ( std::find_if( std::begin( k_media ), std::end( k_media ), [ & ]( const wchar_t* e ) { return ext == e; } ) != std::end( k_media ) )
				text.resize( dot );
		}

		const auto at = text.find( L" - " );
		artist        = at != std::wstring::npos ? text.substr( 0, at ) : std::wstring{ };
		title         = at != std::wstring::npos ? text.substr( at + 3 ) : text;
	}

	bool find_audio_app( std::wstring& path, std::wstring& window, std::vector< std::wstring >& files )
	{
		IMMDeviceEnumerator* enumerator = nullptr;
		if ( FAILED( CoCreateInstance( __uuidof( MMDeviceEnumerator ), nullptr, CLSCTX_ALL, __uuidof( IMMDeviceEnumerator ), reinterpret_cast< void** >( &enumerator ) ) ) )
			return false;

		const auto playing = session_apps( enumerator, eRender, true );
		const auto talking = session_apps( enumerator, eCapture, false );
		enumerator->Release( );

		const std::wstring self = process_path( GetCurrentProcessId( ) );
		std::vector< std::wstring > titled{ };
		for ( const auto& app : playing ) {
			if ( app == self || exe_stem( app ).starts_with( L"discord" ) || std::find( talking.begin( ), talking.end( ), app ) != talking.end( ) ||
			     std::find( titled.begin( ), titled.end( ), app ) != titled.end( ) )
				continue;

			if ( files = n_media_file::open_media( app ); !files.empty( ) ) {
				path   = app;
				window = window_title( app );
				return true;
			}

			if ( !window_title( app ).empty( ) )
				titled.push_back( app );
		}

		if ( titled.empty( ) )
			return false;

		path   = titled.front( );
		window = window_title( path );
		return true;
	}

	struct lyric_line_t {
		double m_start_ms;
		std::string m_text;
	};

	class media_t
	{
	public:
		enum e_command : int { command_none, command_previous, command_toggle, command_next };

		bool init( );
		void on_update( );
		void shutdown( );

		~media_t( )
		{
			/* game quit: releasing the out-of-proc proxy in a static dtor does RPC after the thread pool is gone, leak it */
			if ( this->m_session_manager.has_value( ) )
				winrt::detach_abi( *this->m_session_manager );
		}

		std::string get_title( );
		std::string get_artist( );
		std::wstring get_source_app( );

		float get_progress( );
		double get_position_ms( );
		long long get_total_ms( );

		void request( const e_command command ) { this->m_command = command; }
		bool run_command( );

		void update_lyrics( bool wanted, int youtube );
		int get_lyrics( std::vector< lyric_line_t >& out, int have_generation );

		void visualizer_thread( bool ( *wanted )( ) );
		void get_bands( float* out );

		/* render thread: true = new art pixels ( empty = none ) */
		bool take_art( std::vector< unsigned char >& out );

		std::atomic< bool > m_has_media{ };
		std::atomic< bool > m_is_playing{ };

	private:
		std::mutex m_bands_mutex{ };
		float m_bands[ 64 ]{ };
		std::mutex m_mutex{ };
		std::string m_title{ }, m_artist{ };
		std::wstring m_source_app{ };
		enum e_source : int { source_none, source_session, source_kopuz, source_app } m_source_kind{ };
		std::atomic< int > m_command{ };
		bool m_app_paused{ };
		std::chrono::steady_clock::time_point m_app_paused_at{ };
		std::vector< unsigned char > m_thumbnail{ };
		bool m_thumbnail_dirty{ };
		std::wstring m_thumbnail_key{ };
		int m_thumbnail_wait{ };
		long long m_total_ms{ }, m_current_ms{ };
		double m_rate{ 1.0 };
		std::chrono::steady_clock::time_point m_position_stamp{ };

		std::mutex m_lyrics_mutex{ };
		std::vector< lyric_line_t > m_lyrics{ };
		std::string m_lyrics_key{ };
		int m_lyrics_generation{ };

		std::optional< GlobalSystemMediaTransportControlsSessionManager > m_session_manager{ };
	};

	media_t s_media{ };

	static_assert( n_audio_bands::k_bands == 64, "m_bands size" );

	bool media_t::init( )
	{
		try {
			this->m_session_manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync( ).get( );
		} catch ( ... ) {
			return false;
		}

		return this->m_session_manager.has_value( );
	}

	void media_t::shutdown( )
	{
		try {
			this->m_session_manager.reset( );
		} catch ( ... ) {
		}
	}

	void media_t::on_update( )
	{
		if ( !this->m_session_manager.has_value( ) )
			return;

		const auto clear = [ this ]( ) {
			this->m_has_media  = false;
			this->m_is_playing = false;
			std::lock_guard< std::mutex > lock( this->m_mutex );
			this->m_source_app.clear( );
			this->m_source_kind = source_none;
		};

		struct now_t {
			std::string m_title{ }, m_artist{ };
			std::wstring m_source{ };
			e_source m_kind{ };
			std::optional< std::vector< unsigned char > > m_thumbnail{ };
			long long m_total_ms{ }, m_current_ms{ };
			std::chrono::steady_clock::time_point m_stamp{ std::chrono::steady_clock::now( ) };
			double m_rate{ 1.0 };
			bool m_playing{ };
		};

		const auto publish = [ this ]( now_t& now ) {
			{
				std::lock_guard< std::mutex > lock( this->m_mutex );

				if ( now.m_source != this->m_source_app || now.m_kind != this->m_source_kind )
					n_extras::log( "MEDIA: source kind=%d app=%s", static_cast< int >( now.m_kind ), to_utf8( now.m_source ).c_str( ) );

				this->m_title       = std::move( now.m_title );
				this->m_artist      = std::move( now.m_artist );
				this->m_source_app  = std::move( now.m_source );
				this->m_source_kind = now.m_kind;
				if ( now.m_kind != source_app )
					this->m_app_paused = false;

				if ( now.m_thumbnail && *now.m_thumbnail != this->m_thumbnail ) {
					this->m_thumbnail       = std::move( *now.m_thumbnail );
					this->m_thumbnail_dirty = true;
				}

				this->m_total_ms       = now.m_total_ms;
				this->m_current_ms     = now.m_current_ms;
				this->m_position_stamp = now.m_stamp;
				this->m_rate           = now.m_rate;
			}

			this->m_is_playing = now.m_playing;
			this->m_has_media  = true;
		};

		/* art on track change, again the next 5 updates, then every 3rd while still missing. a failed re-read never wipes shown art */
		const auto thumbnail = [ this ]( const std::wstring& key, const auto& read, const bool retry = true ) -> std::optional< std::vector< unsigned char > > {
			if ( key != this->m_thumbnail_key ) {
				this->m_thumbnail_key  = key;
				this->m_thumbnail_wait = 0;
				auto art               = decode_art( read( ) );
				if ( debug_log( ) )
					n_extras::log( "MEDIA: art %s", art.empty( ) ? "none / undecodable" : "decoded 128x128" );
				return art;
			}

			const int wait = ++this->m_thumbnail_wait;
			if ( !retry || ( wait > 5 && ( !this->m_thumbnail.empty( ) || wait % 3 ) ) )
				return std::nullopt;

			auto art = decode_art( read( ) );
			if ( art.empty( ) && !this->m_thumbnail.empty( ) )
				return std::nullopt;
			return art;
		};

		const auto from_session = [ & ]( const GlobalSystemMediaTransportControlsSession& session ) {
			const auto info = await_for( session.TryGetMediaPropertiesAsync( ) );
			if ( !info )
				return;

			now_t now{ };
			now.m_source    = session.SourceAppUserModelId( );
			now.m_kind      = source_session;
			now.m_title     = to_utf8( info.Title( ) );
			now.m_artist    = to_utf8( strip_album( std::wstring{ info.Artist( ) } ) );
			now.m_thumbnail = thumbnail( now.m_source + L'\n' + std::wstring{ info.Title( ) } + L'\n' + std::wstring{ info.Artist( ) },
			                             [ & ] { return read_thumbnail( info ); } );

			const auto timeline = session.GetTimelineProperties( );

			/* Position is at LastUpdatedTime, not now: zero or future stamp = never filled, fresh */
			auto age = winrt::clock::now( ) - timeline.LastUpdatedTime( );
			if ( timeline.LastUpdatedTime( ).time_since_epoch( ).count( ) == 0 || age.count( ) < 0 )
				age = { };

			now.m_total_ms   = std::chrono::duration_cast< std::chrono::milliseconds >( timeline.EndTime( ) - timeline.StartTime( ) ).count( );
			now.m_current_ms = std::chrono::duration_cast< std::chrono::milliseconds >( timeline.Position( ) - timeline.StartTime( ) ).count( );
			now.m_stamp -= std::chrono::duration_cast< std::chrono::steady_clock::duration >( age );

			if ( const auto playback = session.GetPlaybackInfo( ) ) {
				now.m_playing = playback.PlaybackStatus( ) == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
				if ( const auto rate = playback.PlaybackRate( ); rate && rate.Value( ) > 0.0 )
					now.m_rate = rate.Value( );
			}

			publish( now );
		};

		const auto from_kopuz = [ & ]( n_kopuz::state_t& kopuz ) {
			now_t now{ };
			now.m_source     = kopuz.m_app;
			now.m_kind       = source_kopuz;
			now.m_title      = std::move( kopuz.m_title );
			now.m_artist     = std::move( kopuz.m_artist );
			now.m_total_ms   = kopuz.m_total_ms;
			now.m_current_ms = kopuz.m_position_ms;
			now.m_playing    = kopuz.m_playing;
			now.m_thumbnail  = thumbnail( L"kopuz\n" + std::to_wstring( kopuz.m_art_version ) + L'\n' + std::wstring( kopuz.m_art_request.begin( ), kopuz.m_art_request.end( ) ),
			                              [ & ] { return n_kopuz::get_artwork( kopuz.m_art_request ); } );
			publish( now );
		};

		const auto from_audio = [ & ]( ) {
			static std::wstring s_app{ }, s_file{ };
			static n_media_file::tags_t s_tags{ };
			static std::chrono::steady_clock::time_point s_file_start{ };
			static bool s_file_timed{ }, s_watching{ };
			static int s_quiet{ };

			std::wstring path{ }, window{ };
			std::vector< std::wstring > files{ };
			if ( !find_audio_app( path, window, files ) ) {
				if ( this->m_app_paused && !s_app.empty( ) && this->m_has_media && !window_title( s_app ).empty( ) )
					return true;

				if ( ++s_quiet > 3 )
					s_app.clear( );
				return !s_app.empty( ) && this->m_has_media;
			}

			s_quiet = 0;

			if ( this->m_app_paused && path == s_app && std::chrono::steady_clock::now( ) - this->m_app_paused_at > std::chrono::seconds( 2 ) )
				this->m_app_paused = false;
			if ( this->m_app_paused && path == s_app )
				return true;

			if ( path != s_app ) {
				s_app      = path;
				s_watching = false;
				s_file.clear( );
				return false;
			}

			if ( std::find( files.begin( ), files.end( ), s_file ) == files.end( ) ) {
				const std::wstring file = files.empty( ) ? std::wstring{ } : files.front( );
				s_file_timed            = s_watching && !file.empty( );
				s_file_start            = std::chrono::steady_clock::now( );
				s_file                  = file;
				s_tags                  = { };
				if ( !file.empty( ) )
					n_media_file::read_tags( file, s_tags );
			}
			s_watching = true;

			std::wstring artist{ }, title{ };
			if ( !s_file.empty( ) ) {
				artist = s_tags.m_artist;
				title  = s_tags.m_title;
				if ( title.empty( ) )
					split_title( s_file.substr( s_file.find_last_of( L"\\/" ) + 1 ), exe_stem( path ), artist, title );
			} else
				split_title( window, exe_stem( path ), artist, title );

			now_t now{ };
			now.m_source  = path;
			now.m_kind    = source_app;
			now.m_title   = to_utf8( title );
			now.m_artist  = to_utf8( artist );
			now.m_playing = true;
			if ( s_file_timed ) {
				now.m_total_ms = s_tags.m_total_ms;
				now.m_stamp    = s_file_start;
			}
			now.m_thumbnail = thumbnail( s_file, [ & ] { return s_file.empty( ) ? std::vector< unsigned char >{ } : n_media_file::read_cover( s_file ); }, false );
			publish( now );
			return true;
		};

		try {
			const auto session = pick_session( *this->m_session_manager );
			if ( session && is_playing( session ) )
				return from_session( session );

			n_kopuz::state_t kopuz{ };
			const bool has_kopuz = n_kopuz::get_state( kopuz );
			if ( has_kopuz && kopuz.m_playing )
				return from_kopuz( kopuz );

			if ( from_audio( ) )
				return;

			if ( has_kopuz )
				return from_kopuz( kopuz );

			if ( session )
				return from_session( session );

			clear( );
		} catch ( ... ) {
			clear( );
		}
	}

	bool media_t::take_art( std::vector< unsigned char >& out )
	{
		std::lock_guard< std::mutex > lock( this->m_mutex );
		if ( !this->m_thumbnail_dirty )
			return false;
		out                     = this->m_thumbnail;
		this->m_thumbnail_dirty = false;
		return true;
	}

	std::string media_t::get_title( )
	{
		std::lock_guard< std::mutex > lock( this->m_mutex );
		return this->m_title;
	}

	std::string media_t::get_artist( )
	{
		std::lock_guard< std::mutex > lock( this->m_mutex );
		return this->m_artist;
	}

	std::wstring media_t::get_source_app( )
	{
		std::lock_guard< std::mutex > lock( this->m_mutex );
		return this->m_source_app;
	}

	struct activate_handler_t : IActivateAudioInterfaceCompletionHandler, IAgileObject {
		std::atomic< ULONG > m_refs{ 1 };
		HANDLE m_done          = CreateEventW( nullptr, TRUE, FALSE, nullptr );
		IAudioClient* m_client = nullptr;

		virtual ~activate_handler_t( )
		{
			safe_release( this->m_client );
			if ( this->m_done )
				CloseHandle( this->m_done );
		}

		HRESULT STDMETHODCALLTYPE QueryInterface( REFIID riid, void** out ) override
		{
			if ( riid == __uuidof( IUnknown ) || riid == __uuidof( IActivateAudioInterfaceCompletionHandler ) )
				*out = static_cast< IActivateAudioInterfaceCompletionHandler* >( this );
			else if ( riid == __uuidof( IAgileObject ) )
				*out = static_cast< IAgileObject* >( this );
			else {
				*out = nullptr;
				return E_NOINTERFACE;
			}

			this->AddRef( );
			return S_OK;
		}

		ULONG STDMETHODCALLTYPE AddRef( ) override { return ++this->m_refs; }

		ULONG STDMETHODCALLTYPE Release( ) override
		{
			const ULONG refs = --this->m_refs;
			if ( refs == 0 )
				delete this;
			return refs;
		}

		HRESULT STDMETHODCALLTYPE ActivateCompleted( IActivateAudioInterfaceAsyncOperation* operation ) override
		{
			HRESULT result  = E_FAIL;
			IUnknown* added = nullptr;
			if ( SUCCEEDED( operation->GetActivateResult( &result, &added ) ) && SUCCEEDED( result ) && added )
				added->QueryInterface( __uuidof( IAudioClient ), reinterpret_cast< void** >( &this->m_client ) );
			safe_release( added );

			SetEvent( this->m_done );
			return S_OK;
		}
	};

	std::wstring window_aumid( HWND window )
	{
		static constexpr PROPERTYKEY k_aumid{ { 0x9F4C2855, 0x9F79, 0x4B39, { 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 } }, 5 };

		IPropertyStore* store = nullptr;
		if ( FAILED( SHGetPropertyStoreForWindow( window, IID_PPV_ARGS( &store ) ) ) || !store )
			return { };

		std::wstring out{ };
		PROPVARIANT value{ };
		if ( SUCCEEDED( store->GetValue( k_aumid, &value ) ) && value.vt == VT_LPWSTR && value.pwszVal )
			out = value.pwszVal;

		PropVariantClear( &value );
		store->Release( );
		return out;
	}

	/* AppUserModelId -> pid: exe name, packaged id, or a window's taskbar id, then climb same-exe parents to the root. 0 = no match */
	DWORD media_pid( const std::wstring& aumid )
	{
		if ( aumid.empty( ) )
			return 0;

		struct proc_t {
			DWORD m_parent;
			std::wstring m_exe;
		};
		std::unordered_map< DWORD, proc_t > procs{ };

		const HANDLE snapshot = CreateToolhelp32Snapshot( TH32CS_SNAPPROCESS, 0 );
		if ( snapshot == INVALID_HANDLE_VALUE )
			return 0;

		PROCESSENTRY32W entry{ sizeof( entry ) };
		for ( BOOL ok = Process32FirstW( snapshot, &entry ); ok; ok = Process32NextW( snapshot, &entry ) )
			procs[ entry.th32ProcessID ] = { entry.th32ParentProcessID, exe_stem( entry.szExeFile ) };
		CloseHandle( snapshot );

		const DWORD self = GetCurrentProcessId( );

		const auto root = [ & ]( DWORD pid ) {
			for ( int depth = 0; pid && depth < 16; depth++ ) {
				const auto child  = procs.find( pid );
				const auto parent = child != procs.end( ) ? procs.find( child->second.m_parent ) : procs.end( );
				if ( parent == procs.end( ) || parent->first == pid || parent->first == self || parent->second.m_exe != child->second.m_exe )
					break;
				pid = parent->first;
			}
			return pid;
		};

		const std::wstring want = lower( aumid );
		const std::wstring stem = exe_stem( aumid );

		std::unordered_map< DWORD, int > roots{ };
		for ( const auto& [ pid, proc ] : procs )
			if ( pid && pid != self && proc.m_exe == stem )
				roots[ root( pid ) ]++;

		DWORD found = 0;
		int best    = 0;
		for ( const auto& [ pid, count ] : roots ) {
			if ( count > best || ( count == best && pid < found ) ) {
				found = pid;
				best  = count;
			}
		}

		if ( found )
			return found;

		if ( want.find( L'!' ) != std::wstring::npos ) {
			for ( const auto& [ pid, proc ] : procs ) {
				if ( !pid || pid == self )
					continue;

				const HANDLE process = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid );
				if ( !process )
					continue;

				wchar_t id[ APPLICATION_USER_MODEL_ID_MAX_LENGTH ]{ };
				UINT32 size      = APPLICATION_USER_MODEL_ID_MAX_LENGTH;
				const bool match = GetApplicationUserModelId( process, &size, id ) == ERROR_SUCCESS && lower( id ) == want;
				CloseHandle( process );

				if ( match ) {
					found = pid;
					break;
				}
			}
		}

		if ( !found ) {
			struct search_t {
				const std::wstring* m_want;
				DWORD m_pid;
			} search{ &want, 0 };

			EnumWindows(
				[]( HWND window, LPARAM param ) -> BOOL {
					auto& search = *reinterpret_cast< search_t* >( param );
					if ( !IsWindowVisible( window ) || lower( window_aumid( window ) ) != *search.m_want )
						return TRUE;

					GetWindowThreadProcessId( window, &search.m_pid );
					return FALSE;
				},
				reinterpret_cast< LPARAM >( &search ) );

			found = search.m_pid == self ? 0 : search.m_pid;
		}

		return root( found );
	}

	/* process loopback ( win10 20348+ / win11 ): the media app's tree, or ( app not found ) everything but the game's tree. 48k stereo pcm16 */
	struct loopback_t {
		IMMDeviceEnumerator* m_enumerator = nullptr;
		IAudioClient* m_client            = nullptr;
		IAudioCaptureClient* m_capture    = nullptr;
		HANDLE m_event                    = nullptr;
		WAVEFORMATEX m_format{ WAVE_FORMAT_PCM, 2, 48000, 48000 * 4, 4, 16, 0 };
		std::wstring m_device_id{ };
		std::wstring m_source{ };
		DWORD m_target = 0;

		void close( )
		{
			if ( this->m_client )
				this->m_client->Stop( );

			safe_release( this->m_capture );
			safe_release( this->m_client );

			if ( this->m_event ) {
				CloseHandle( this->m_event );
				this->m_event = nullptr;
			}

			this->m_device_id.clear( );
			this->m_source.clear( );
			this->m_target = 0;
		}

		std::wstring default_id( )
		{
			IMMDevice* device = nullptr;
			if ( !this->m_enumerator || FAILED( this->m_enumerator->GetDefaultAudioEndpoint( eRender, eConsole, &device ) ) || !device )
				return { };

			std::wstring out{ };
			LPWSTR id = nullptr;
			if ( SUCCEEDED( device->GetId( &id ) ) && id ) {
				out = id;
				CoTaskMemFree( id );
			}

			device->Release( );
			return out;
		}

		bool open( const std::wstring& source, const DWORD target )
		{
			this->close( );

			if ( !this->m_enumerator && FAILED( CoCreateInstance( __uuidof( MMDeviceEnumerator ), nullptr, CLSCTX_ALL, __uuidof( IMMDeviceEnumerator ),
			                                                      reinterpret_cast< void** >( &this->m_enumerator ) ) ) )
				return false;

			this->m_device_id = this->default_id( );
			this->m_source    = source;
			this->m_target    = target;

			AUDIOCLIENT_ACTIVATION_PARAMS params{ };
			params.ActivationType                            = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
			params.ProcessLoopbackParams.TargetProcessId     = target ? target : GetCurrentProcessId( );
			params.ProcessLoopbackParams.ProcessLoopbackMode = target ? PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE : PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE;

			PROPVARIANT activation{ };
			activation.vt             = VT_BLOB;
			activation.blob.cbSize    = sizeof( params );
			activation.blob.pBlobData = reinterpret_cast< BYTE* >( &params );

			auto* handler                                  = new activate_handler_t{ };
			IActivateAudioInterfaceAsyncOperation* pending = nullptr;

			if ( handler->m_done &&
			     SUCCEEDED( ActivateAudioInterfaceAsync( VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof( IAudioClient ), &activation, handler, &pending ) ) &&
			     WaitForSingleObject( handler->m_done, 5000 ) == WAIT_OBJECT_0 ) {
				this->m_client    = handler->m_client;
				handler->m_client = nullptr;
			}

			safe_release( pending );
			handler->Release( );

			this->m_event = CreateEventW( nullptr, FALSE, FALSE, nullptr );

			constexpr DWORD k_flags = AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM;
			if ( !this->m_client || !this->m_event ||
			     FAILED( this->m_client->Initialize( AUDCLNT_SHAREMODE_SHARED, k_flags, 2000000, 0, &this->m_format, nullptr ) ) ||
			     FAILED( this->m_client->SetEventHandle( this->m_event ) ) ||
			     FAILED( this->m_client->GetService( __uuidof( IAudioCaptureClient ), reinterpret_cast< void** >( &this->m_capture ) ) ) ||
			     FAILED( this->m_client->Start( ) ) ) {
				this->close( );
				return false;
			}

			return true;
		}

		static float sample( const BYTE* frame )
		{
			const auto* pcm = reinterpret_cast< const short* >( frame );
			return ( static_cast< float >( pcm[ 0 ] ) + static_cast< float >( pcm[ 1 ] ) ) / 65536.f;
		}
	};

	void media_t::visualizer_thread( bool ( *wanted )( ) )
	{
		using steady                 = std::chrono::steady_clock;
		constexpr std::size_t k_size = n_audio_bands::k_fft_size;

		const bool com = SUCCEEDED( CoInitializeEx( nullptr, COINIT_MULTITHREADED ) );

		loopback_t loopback{ };
		std::array< float, k_size > ring{ };
		std::array< float, k_size > ordered{ };
		std::size_t write = 0;
		float fresh[ n_audio_bands::k_bands ]{ };
		float levels[ n_audio_bands::k_bands ]{ };

		auto last_step   = steady::now( );
		auto last_audio  = steady::now( );
		auto last_device = steady::now( );
		bool failed_logged = false;

		const auto publish = [ & ]( ) {
			std::lock_guard< std::mutex > lock( this->m_bands_mutex );
			std::copy( std::begin( levels ), std::end( levels ), std::begin( this->m_bands ) );
		};

		while ( !s_stop.load( std::memory_order_relaxed ) && !g_ctx.m_unloading ) {
			const std::wstring source = this->get_source_app( );

			if ( !wanted( ) || source.empty( ) ) {
				loopback.close( );
				std::fill( std::begin( levels ), std::end( levels ), 0.f );
				publish( );
				std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );
				last_step = steady::now( );
				continue;
			}

			if ( !loopback.m_client ) {
				const DWORD target = media_pid( source );
				if ( !loopback.open( source, target ) ) {
					if ( !failed_logged )
						n_extras::log( "MEDIA: loopback open failed pid=%lu ( needs win10 20348+ )", target );
					failed_logged = true;
					std::this_thread::sleep_for( std::chrono::milliseconds( 1000 ) );
					continue;
				}
				failed_logged = false;
				n_extras::log( "MEDIA: loopback %s pid=%lu app=%s", target ? "include" : "exclude game", target, to_utf8( source ).c_str( ) );
				last_device = steady::now( );
			}

			const auto now = steady::now( );

			if ( source != loopback.m_source ) {
				loopback.close( );
				continue;
			}

			if ( now - last_device > std::chrono::seconds( 2 ) ) {
				last_device = now;
				if ( loopback.default_id( ) != loopback.m_device_id || media_pid( source ) != loopback.m_target ) {
					loopback.close( );
					continue;
				}
			}

			UINT32 packet  = 0;
			HRESULT result = loopback.m_capture->GetNextPacketSize( &packet );

			while ( SUCCEEDED( result ) && packet > 0 ) {
				BYTE* data   = nullptr;
				UINT32 count = 0;
				DWORD flags  = 0;

				result = loopback.m_capture->GetBuffer( &data, &count, &flags, nullptr, nullptr );
				if ( FAILED( result ) )
					break;

				const bool silent = ( flags & AUDCLNT_BUFFERFLAGS_SILENT ) != 0 || !data;
				for ( UINT32 frame = 0; frame < count; frame++ ) {
					ring[ write ] = silent ? 0.f : loopback_t::sample( data + frame * loopback.m_format.nBlockAlign );
					write         = ( write + 1 ) % k_size;
				}

				loopback.m_capture->ReleaseBuffer( count );
				last_audio = now;
				result     = loopback.m_capture->GetNextPacketSize( &packet );
			}

			if ( FAILED( result ) ) {
				loopback.close( );
				std::this_thread::sleep_for( std::chrono::milliseconds( 250 ) );
				continue;
			}

			if ( now - last_audio > std::chrono::milliseconds( 100 ) )
				ring.fill( 0.f );

			for ( std::size_t i = 0; i < k_size; i++ )
				ordered[ i ] = ring[ ( write + i ) % k_size ];

			n_audio_bands::compute( ordered.data( ), static_cast< float >( loopback.m_format.nSamplesPerSec ), fresh );

			const float dt = std::chrono::duration< float >( now - last_step ).count( );
			last_step      = now;
			for ( std::size_t band = 0; band < n_audio_bands::k_bands; band++ )
				levels[ band ] = ( std::max )( fresh[ band ], levels[ band ] - 2.5f * dt );

			publish( );
			std::this_thread::sleep_for( std::chrono::milliseconds( 15 ) );
		}

		loopback.close( );
		safe_release( loopback.m_enumerator );

		if ( com )
			CoUninitialize( );
	}

	void media_t::get_bands( float* out )
	{
		std::lock_guard< std::mutex > lock( this->m_bands_mutex );
		std::copy( std::begin( this->m_bands ), std::end( this->m_bands ), out );
	}

	double media_t::get_position_ms( )
	{
		std::lock_guard< std::mutex > lock( this->m_mutex );

		auto current = static_cast< double >( this->m_current_ms );

		if ( this->m_is_playing )
			current += this->m_rate * static_cast< double >(
				std::chrono::duration_cast< std::chrono::milliseconds >( std::chrono::steady_clock::now( ) - this->m_position_stamp ).count( ) );

		return current;
	}

	float media_t::get_progress( )
	{
		long long total_ms = 0;
		{
			std::lock_guard< std::mutex > lock( this->m_mutex );
			total_ms = this->m_total_ms;
		}

		if ( total_ms <= 0 )
			return 0.f;

		return std::clamp( static_cast< float >( this->get_position_ms( ) / static_cast< double >( total_ms ) ), 0.f, 1.f );
	}

	long long media_t::get_total_ms( )
	{
		std::lock_guard< std::mutex > lock( this->m_mutex );
		return this->m_total_ms;
	}

	bool session_command( const GlobalSystemMediaTransportControlsSessionManager& manager, const std::wstring& source, const std::wstring& title, const int command,
	                      bool& found )
	{
		/* browsers share one id across tabs: the shown title picks the tab */
		GlobalSystemMediaTransportControlsSession pick{ nullptr };
		for ( const auto& session : manager.GetSessions( ) ) {
			if ( std::wstring_view{ session.SourceAppUserModelId( ) } != source )
				continue;

			const auto info = await_for( session.TryGetMediaPropertiesAsync( ) );
			if ( !pick || ( info && std::wstring_view{ info.Title( ) } == title ) )
				pick = session;
		}

		found = static_cast< bool >( pick );
		if ( !pick )
			return false;

		const auto run = []( const auto& op ) {
			if ( op.wait_for( std::chrono::seconds( 2 ) ) == winrt::Windows::Foundation::AsyncStatus::Completed )
				return op.GetResults( );
			op.Cancel( );
			return false;
		};

		if ( command == media_t::command_previous )
			return run( pick.TrySkipPreviousAsync( ) );
		if ( command == media_t::command_next )
			return run( pick.TrySkipNextAsync( ) );

		return run( pick.TryTogglePlayPauseAsync( ) ) || run( is_playing( pick ) ? pick.TryPauseAsync( ) : pick.TryPlayAsync( ) );
	}

	bool app_command( const std::wstring& path, const int command )
	{
		static constexpr short k_commands[]{ 0, APPCOMMAND_MEDIA_PREVIOUSTRACK, APPCOMMAND_MEDIA_PLAY_PAUSE, APPCOMMAND_MEDIA_NEXTTRACK };

		struct search_t {
			const std::wstring* m_path;
			std::vector< HWND > m_windows;
		} search{ &path, { } };

		EnumWindows(
			[]( HWND window, LPARAM param ) -> BOOL {
				auto& search = *reinterpret_cast< search_t* >( param );

				DWORD pid = 0;
				GetWindowThreadProcessId( window, &pid );
				if ( IsWindowVisible( window ) && !GetWindow( window, GW_OWNER ) && pid != GetCurrentProcessId( ) && process_path( pid ) == *search.m_path )
					search.m_windows.push_back( window );
				return TRUE;
			},
			reinterpret_cast< LPARAM >( &search ) );

		for ( const HWND window : search.m_windows ) {
			DWORD_PTR handled = 0;
			if ( SendMessageTimeoutW( window, WM_APPCOMMAND, reinterpret_cast< WPARAM >( window ), MAKELPARAM( 0, k_commands[ command ] ), SMTO_ABORTIFHUNG, 500,
			                          &handled ) &&
			     handled )
				return true;
		}

		return false;
	}

	void media_key( const int command )
	{
		static constexpr WORD k_keys[]{ 0, VK_MEDIA_PREV_TRACK, VK_MEDIA_PLAY_PAUSE, VK_MEDIA_NEXT_TRACK };

		INPUT input[ 2 ]{ };
		for ( int i = 0; i < 2; i++ ) {
			input[ i ].type       = INPUT_KEYBOARD;
			input[ i ].ki.wVk     = k_keys[ command ];
			input[ i ].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | ( i ? KEYEVENTF_KEYUP : 0 );
		}
		SendInput( 2, input, sizeof( INPUT ) );
	}

	bool media_t::run_command( )
	{
		const int command = this->m_command.exchange( command_none );
		if ( command < command_previous || command > command_next )
			return false;

		std::wstring source{ }, title{ };
		e_source kind{ };
		{
			std::lock_guard< std::mutex > lock( this->m_mutex );
			source = this->m_source_app;
			kind   = this->m_source_kind;
			title  = winrt::to_hstring( this->m_title ).c_str( );
		}

		static constexpr const char* k_kopuz[]{ "", "Previous", "Toggle", "Next" };

		bool sent = false;
		try {
			bool found = false;
			sent       = ( kind == source_session && this->m_session_manager.has_value( ) &&
                     ( session_command( *this->m_session_manager, source, title, command, found ) || found ) ) ||
			       ( kind == source_kopuz && !n_kopuz::detail::call( k_kopuz[ command ], { } ).empty( ) ) || ( kind == source_app && app_command( source, command ) );
			if ( !sent )
				media_key( command );
		} catch ( ... ) {
			media_key( command );
		}
		if ( debug_log( ) )
			n_extras::log( "MEDIA: command %d kind=%d %s", command, static_cast< int >( kind ), sent ? "sent" : "media key" );

		if ( kind == source_app ) {
			this->m_app_paused = command == command_toggle && this->m_is_playing;
			if ( this->m_app_paused ) {
				const auto frozen = static_cast< long long >( this->get_position_ms( ) );
				std::lock_guard< std::mutex > lock( this->m_mutex );
				this->m_current_ms     = frozen;
				this->m_position_stamp = std::chrono::steady_clock::now( );
				this->m_app_paused_at  = this->m_position_stamp;
				this->m_is_playing     = false;
			}
		}

		return true;
	}

	std::wstring url_encode( const std::string& text )
	{
		std::wstring out{ };
		for ( const unsigned char c : text ) {
			if ( isalnum( c ) || c == '-' || c == '_' || c == '.' || c == '~' )
				out += static_cast< wchar_t >( c );
			else {
				wchar_t hex[ 4 ]{ };
				swprintf_s( hex, L"%%%02X", c );
				out += hex;
			}
		}
		return out;
	}

	/* body empty = GET, else POST json */
	std::string https_get( const wchar_t* host, const std::wstring& path, const std::string& body = { } )
	{
		std::string out{ };

		HINTERNET session = WinHttpOpen( L"botox", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 );
		if ( !session )
			return out;

		WinHttpSetTimeouts( session, 5000, 5000, 10000, 10000 );

		HINTERNET connection = WinHttpConnect( session, host, INTERNET_DEFAULT_HTTPS_PORT, 0 );
		HINTERNET request    = connection ? WinHttpOpenRequest( connection, body.empty( ) ? L"GET" : L"POST", path.c_str( ), nullptr, WINHTTP_NO_REFERER,
		                                                        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE )
		                                  : nullptr;

		const DWORD body_size = static_cast< DWORD >( body.size( ) );
		if ( request &&
		     WinHttpSendRequest( request, body.empty( ) ? WINHTTP_NO_ADDITIONAL_HEADERS : L"Content-Type: application/json", body.empty( ) ? 0 : static_cast< DWORD >( -1 ),
		                         body.empty( ) ? WINHTTP_NO_REQUEST_DATA : const_cast< char* >( body.data( ) ), body_size, body_size, 0 ) &&
		     WinHttpReceiveResponse( request, nullptr ) ) {
			DWORD status = 0, status_size = sizeof( status );

			if ( WinHttpQueryHeaders( request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
			                          WINHTTP_NO_HEADER_INDEX ) &&
			     status == 200 ) {
				char buffer[ 8192 ]{ };
				DWORD read = 0;

				while ( WinHttpReadData( request, buffer, sizeof( buffer ), &read ) && read && out.size( ) < 1024u * 1024u )
					out.append( buffer, read );
			}
		}

		if ( request )
			WinHttpCloseHandle( request );
		if ( connection )
			WinHttpCloseHandle( connection );
		WinHttpCloseHandle( session );

		return out;
	}

	std::vector< lyric_line_t > parse_lrc( const std::string& lrc )
	{
		std::vector< lyric_line_t > out{ };
		std::istringstream stream( lrc );
		std::string line{ };

		while ( std::getline( stream, line ) ) {
			if ( !line.empty( ) && line.back( ) == '\r' )
				line.pop_back( );

			std::vector< double > stamps{ };
			std::size_t at = 0;
			while ( at < line.size( ) && line[ at ] == '[' ) {
				const auto close = line.find( ']', at );
				if ( close == std::string::npos )
					break;

				int minutes   = 0;
				float seconds = 0.f;
				if ( sscanf_s( line.substr( at + 1, close - at - 1 ).c_str( ), "%d:%f", &minutes, &seconds ) == 2 )
					stamps.push_back( ( minutes * 60.0 + seconds ) * 1000.0 );

				at = close + 1;
			}

			std::string text = line.substr( at );
			if ( !text.empty( ) && text.front( ) == ' ' )
				text.erase( 0, 1 );

			for ( const double stamp : stamps )
				out.push_back( { stamp, text } );
		}

		std::stable_sort( out.begin( ), out.end( ), []( const auto& a, const auto& b ) { return a.m_start_ms < b.m_start_ms; } );
		return out;
	}

	std::vector< lyric_line_t > fetch_lyrics( const std::string& title, const std::string& artist, const long long total_ms )
	{
		const std::wstring base = L"/api/get?artist_name=" + url_encode( artist ) + L"&track_name=" + url_encode( title );

		std::string body{ };
		if ( total_ms > 0 )
			body = https_get( L"lrclib.net", base + L"&duration=" + std::to_wstring( ( total_ms + 500 ) / 1000 ) );
		if ( body.empty( ) )
			body = https_get( L"lrclib.net", base );

		const auto json = nlohmann::json::parse( body, nullptr, false );
		if ( !json.is_object( ) )
			return { };

		const auto synced = json.find( "syncedLyrics" );
		if ( synced == json.end( ) || !synced->is_string( ) )
			return { };

		return parse_lrc( synced->get< std::string >( ) );
	}

	const nlohmann::json k_json_null{ };

	const nlohmann::json& child( const nlohmann::json& j, const char* key )
	{
		if ( !j.is_object( ) )
			return k_json_null;
		const auto it = j.find( key );
		return it != j.end( ) ? *it : k_json_null;
	}

	std::string str_of( const nlohmann::json& j, const char* key )
	{
		const auto& value = child( j, key );
		return value.is_string( ) ? value.get< std::string >( ) : std::string{ };
	}

	/* youtube internal api, no key ( csgo tools/youtube_subs_check.py ): when it fails youtube broke a client, swap name / version */
	std::string youtube_post( const wchar_t* endpoint, nlohmann::json body, nlohmann::json client )
	{
		client[ "hl" ]    = "en";
		body[ "context" ] = { { "client", std::move( client ) } };
		return https_get( L"www.youtube.com", std::wstring( endpoint ) + L"?prettyPrint=false", body.dump( -1, ' ', false, nlohmann::json::error_handler_t::replace ) );
	}

	std::string json_string_at( const std::string& text, const std::size_t at )
	{
		if ( at >= text.size( ) || text[ at ] != '"' )
			return { };

		std::size_t end = at + 1;
		while ( end < text.size( ) && text[ end ] != '"' )
			end += text[ end ] == '\\' ? 2 : 1;
		if ( end >= text.size( ) )
			return { };

		const auto value = nlohmann::json::parse( text.substr( at, end - at + 1 ), nullptr, false );
		return value.is_string( ) ? value.get< std::string >( ) : std::string{ };
	}

	struct video_t {
		std::string m_id, m_title, m_channel;
	};

	/* search reply ~0.6 mb: scan the text, not a json tree */
	std::vector< video_t > find_videos( const std::string& reply )
	{
		constexpr std::string_view k_renderer = "\"videoRenderer\":{";

		std::vector< video_t > out{ };
		for ( auto at = reply.find( k_renderer ); at != std::string::npos && out.size( ) < 5; ) {
			const auto next  = reply.find( k_renderer, at + k_renderer.size( ) );
			const auto field = [ & ]( const std::string_view key ) {
				const auto hit = reply.find( key, at );
				return hit < next ? json_string_at( reply, hit + key.size( ) ) : std::string{ };
			};

			video_t video{ field( "\"videoId\":" ), field( "\"title\":{\"runs\":[{\"text\":" ), field( "\"ownerText\":{\"runs\":[{\"text\":" ) };
			if ( !video.m_id.empty( ) )
				out.push_back( std::move( video ) );
			at = next;
		}
		return out;
	}

	std::vector< lyric_line_t > parse_json3( const std::string& body )
	{
		struct cue_t {
			double m_start, m_end;
			std::string m_text;
		};
		std::vector< cue_t > cues{ };

		const auto json    = nlohmann::json::parse( body, nullptr, false );
		const auto& events = child( json, "events" );
		if ( !events.is_array( ) )
			return { };

		for ( const auto& event : events ) {
			const auto &start = child( event, "tStartMs" ), &length = child( event, "dDurationMs" ), &segs = child( event, "segs" );
			if ( !start.is_number( ) || !segs.is_array( ) )
				continue;

			std::string text{ };
			for ( const auto& seg : segs )
				text += str_of( seg, "utf8" );

			for ( std::size_t at; ( at = text.find( "\xE2\x99\xAA" ) ) != std::string::npos; )
				text.erase( at, 3 );
			std::replace( text.begin( ), text.end( ), '\n', ' ' );
			text.erase( 0, text.find_first_not_of( ' ' ) );
			text.erase( text.find_last_not_of( ' ' ) + 1 );

			if ( text.empty( ) || ( text.front( ) == '[' && text.back( ) == ']' ) )
				continue;

			const double from = start.get< double >( );
			cues.push_back( { from, from + ( length.is_number( ) ? length.get< double >( ) : 0.0 ), std::move( text ) } );
		}

		std::stable_sort( cues.begin( ), cues.end( ), []( const auto& a, const auto& b ) { return a.m_start < b.m_start; } );

		std::vector< lyric_line_t > out{ };
		for ( std::size_t i = 0; i < cues.size( ); i++ ) {
			out.push_back( { cues[ i ].m_start, cues[ i ].m_text } );
			if ( i + 1 == cues.size( ) || cues[ i + 1 ].m_start > cues[ i ].m_end + 2000.0 )
				out.push_back( { cues[ i ].m_end, std::string{ } } );
		}
		return out;
	}

	std::vector< std::size_t > caption_order( const nlohmann::json& renderer )
	{
		const auto& tracks      = child( renderer, "captionTracks" );
		const std::size_t count = tracks.is_array( ) ? tracks.size( ) : 0;

		std::vector< std::size_t > out{ };
		const auto &audio = child( renderer, "audioTracks" ), &index = child( renderer, "defaultAudioTrackIndex" );
		if ( audio.is_array( ) && index.is_number_unsigned( ) && index.get< std::size_t >( ) < audio.size( ) ) {
			const auto& picks = child( audio[ index.get< std::size_t >( ) ], "captionTrackIndices" );
			if ( picks.is_array( ) )
				for ( const auto& pick : picks )
					if ( pick.is_number_unsigned( ) && pick.get< std::size_t >( ) < count && std::find( out.begin( ), out.end( ), pick.get< std::size_t >( ) ) == out.end( ) )
						out.push_back( pick.get< std::size_t >( ) );
		}

		for ( std::size_t i = 0; i < count; i++ )
			if ( std::find( out.begin( ), out.end( ), i ) == out.end( ) )
				out.push_back( i );
		return out;
	}

	std::vector< lyric_line_t > fetch_youtube_subs( const std::string& title, const std::string& artist, const long long total_ms, const bool allow_auto )
	{
		auto videos = find_videos( youtube_post( L"/youtubei/v1/search", { { "query", artist.empty( ) ? title : artist + ' ' + title } },
		                                         { { "clientName", "WEB" }, { "clientVersion", "2.20250101.00.00" } } ) );
		std::stable_partition( videos.begin( ), videos.end( ), [ & ]( const video_t& video ) { return video.m_title == title && video.m_channel == artist; } );
		if ( videos.size( ) > 3 )
			videos.resize( 3 );

		for ( const auto& video : videos ) {
			const std::string& id = video.m_id;

			const nlohmann::json k_player_clients[] = {
				{ { "clientName", "IOS" }, { "clientVersion", "20.10.4" }, { "deviceMake", "Apple" }, { "deviceModel", "iPhone16,2" }, { "osName", "iPhone" }, { "osVersion", "18.3.2.22D82" } },
				{ { "clientName", "ANDROID" }, { "clientVersion", "20.10.38" }, { "androidSdkVersion", 30 } },
			};

			nlohmann::json player{ };
			for ( const auto& client : k_player_clients ) {
				player = nlohmann::json::parse( youtube_post( L"/youtubei/v1/player", { { "videoId", id } }, client ), nullptr, false );
				if ( str_of( child( player, "playabilityStatus" ), "status" ) == "OK" )
					break;
			}

			const long long length_ms = std::atoll( str_of( child( player, "videoDetails" ), "lengthSeconds" ).c_str( ) ) * 1000;
			if ( std::llabs( length_ms - total_ms ) > 3000 )
				continue;

			const auto& renderer = child( child( player, "captions" ), "playerCaptionsTracklistRenderer" );
			const auto& tracks   = child( renderer, "captionTracks" );
			const auto order     = caption_order( renderer );

			for ( int pass = 0; pass < ( allow_auto ? 2 : 1 ); pass++ ) {
				for ( const std::size_t at : order ) {
					const auto& track                 = tracks[ at ];
					std::string url                   = str_of( track, "baseUrl" );
					constexpr std::string_view k_host = "https://www.youtube.com";
					if ( ( str_of( track, "kind" ) == "asr" ) != ( pass == 1 ) || url.compare( 0, k_host.size( ), k_host ) != 0 )
						continue;

					if ( const auto fmt = url.find( "fmt=srv3" ); fmt != std::string::npos )
						url.replace( fmt, 8, "fmt=json3" );
					else
						url += "&fmt=json3";

					const std::string path = url.substr( k_host.size( ) );
					if ( auto lines = parse_json3( https_get( L"www.youtube.com", std::wstring( path.begin( ), path.end( ) ) ) ); !lines.empty( ) )
						return lines;
				}
			}
		}
		return { };
	}

	void media_t::update_lyrics( const bool wanted, const int youtube )
	{
		std::string title{ }, artist{ };
		long long total_ms = 0;
		{
			std::lock_guard< std::mutex > lock( this->m_mutex );
			title    = this->m_title;
			artist   = this->m_artist;
			total_ms = this->m_total_ms;
		}

		/* no timeline = position unknown, synced lines would be wrong */
		const std::string key = wanted && this->m_has_media && !title.empty( ) && total_ms > 0 ? title + '\n' + artist + '\n' + std::to_string( youtube ) : std::string{ };
		if ( key == this->m_lyrics_key )
			return;

		this->m_lyrics_key = key;

		{
			std::lock_guard< std::mutex > lock( this->m_lyrics_mutex );
			this->m_lyrics.clear( );
			++this->m_lyrics_generation;
		}

		if ( key.empty( ) )
			return;

		auto lines        = fetch_lyrics( title, artist, total_ms );
		const char* where = lines.empty( ) ? "none" : "lrclib";
		if ( lines.empty( ) && youtube > 0 ) {
			lines = fetch_youtube_subs( title, artist, total_ms, youtube > 1 );
			if ( !lines.empty( ) )
				where = "youtube";
		}
		n_extras::log( "MEDIA: lyrics %s ( %zu lines )", where, lines.size( ) );

		std::lock_guard< std::mutex > lock( this->m_lyrics_mutex );
		this->m_lyrics = std::move( lines );
		++this->m_lyrics_generation;
	}

	int media_t::get_lyrics( std::vector< lyric_line_t >& out, const int have_generation )
	{
		std::lock_guard< std::mutex > lock( this->m_lyrics_mutex );

		if ( have_generation != this->m_lyrics_generation )
			out = this->m_lyrics;

		return this->m_lyrics_generation;
	}

	void media_thread( )
	{
		SetThreadPriority( GetCurrentThread( ), THREAD_PRIORITY_BELOW_NORMAL );

		try {
			winrt::init_apartment( winrt::apartment_type::multi_threaded );
		} catch ( ... ) {
		}

		if ( !s_media.init( ) ) {
			n_extras::log( "MEDIA: SMTC session manager failed, media player off" );
			return;
		}
		n_extras::log( "MEDIA: SMTC session manager ok" );

		while ( !s_stop && !g_ctx.m_unloading ) {
			if ( GET_VARIABLE( g_variables.m_media_player, bool ) ||
			     ( GET_VARIABLE( g_variables.m_clantag, bool ) && GET_VARIABLE( g_variables.m_clantag_animation, int ) == 4 ) )
				s_media.on_update( );

			/* a control click refreshes 250 ms later, the app needs that long to switch track */
			for ( int i = 0; i < 20 && !s_stop && !g_ctx.m_unloading; i++ ) {
				if ( s_media.run_command( ) ) {
					std::this_thread::sleep_for( std::chrono::milliseconds( 250 ) );
					break;
				}
				std::this_thread::sleep_for( std::chrono::milliseconds( 50 ) );
			}
		}

		s_media.shutdown( );
	}

	void lyrics_thread( )
	{
		SetThreadPriority( GetCurrentThread( ), THREAD_PRIORITY_BELOW_NORMAL );

		while ( !s_stop && !g_ctx.m_unloading ) {
			s_media.update_lyrics( GET_VARIABLE( g_variables.m_media_player, bool ) && GET_VARIABLE( g_variables.m_media_player_lyrics, bool ),
			                       GET_VARIABLE( g_variables.m_media_player_lyrics_youtube, bool ) ? 1 + GET_VARIABLE( g_variables.m_media_player_lyrics_youtube_auto, bool )
			                                                                                     : 0 );
			std::this_thread::sleep_for( std::chrono::milliseconds( 250 ) );
		}
	}

	void visualizer_thread( )
	{
		SetThreadPriority( GetCurrentThread( ), THREAD_PRIORITY_BELOW_NORMAL );

		s_media.visualizer_thread( []( ) {
			return GET_VARIABLE( g_variables.m_media_player, bool ) && GET_VARIABLE( g_variables.m_media_player_visualizer, bool ) &&
			       !GET_VARIABLE( g_variables.m_media_player_simple, bool );
		} );
	}

	/* ---- render thread ---- */

	ID3D11Texture2D* s_art_texture     = nullptr;
	ID3D11ShaderResourceView* s_art    = nullptr;
	std::atomic< bool > s_art_released{ false };

	void release_art( )
	{
		safe_release( s_art );
		safe_release( s_art_texture );
	}

	void update_art( )
	{
		std::vector< unsigned char > pixels{ };
		if ( !s_media.take_art( pixels ) )
			return;

		release_art( );
		if ( pixels.size( ) == static_cast< std::size_t >( k_art_side * k_art_side * 4 ) &&
		     !n_extras::create_texture( k_art_side, k_art_side, false, pixels.data( ), k_art_side * 4, &s_art_texture, &s_art ) )
			n_extras::log( "MEDIA: art texture create failed" );
	}

	constexpr media_t::e_command k_media_commands[ 3 ]{ media_t::command_previous, media_t::command_toggle, media_t::command_next };

	std::tuple< ImFont*, ImFont*, float > media_player_fonts( )
	{
		ImFont* title  = nullptr;
		ImFont* artist = nullptr;
		float size     = 0.f;

		const auto pick = [ & ]( const e_font_names bold, const e_font_names regular ) {
			title  = g_render.m_fonts[ bold ];
			artist = g_render.m_fonts[ regular ];
		};

		switch ( GET_VARIABLE( g_variables.m_watermark_style, int ) ) {
		case 1: pick( e_font_names::font_name_kamibebra_bold_13, e_font_names::font_name_kamibebra_13 ); break;
		case 3: pick( e_font_names::font_name_clarity_inter_semibold_14, e_font_names::font_name_clarity_inter_semibold_14 ); break;
		case 4:
		case 7: pick( e_font_names::font_name_tahoma_12, e_font_names::font_name_tahoma_12 ); break;
		case 5: pick( e_font_names::font_name_interwebz_calibri, e_font_names::font_name_interwebz_calibri ); break;
		case 6: pick( e_font_names::font_name_havoc_tahoma_13, e_font_names::font_name_havoc_tahoma_13 ); break;
		case 8: pick( e_font_names::font_name_airflow_14, e_font_names::font_name_airflow_14 ); break;
		case 9: pick( e_font_names::font_name_evolve_bold_16, e_font_names::font_name_evolve_16 ); break;
		case 10: pick( e_font_names::font_name_legendware_verdana_12, e_font_names::font_name_legendware_verdana_12 ); break;
		case 11:
			pick( e_font_names::font_name_interium_droid_24, e_font_names::font_name_interium_droid_24 );
			size = 16.f;
			break;
		case 12: pick( e_font_names::font_name_skebob_arial_12, e_font_names::font_name_skebob_arial_12 ); break;
		case 13: pick( e_font_names::font_name_cumidere_tahoma_16, e_font_names::font_name_cumidere_tahoma_16 ); break;
		case 14:
			pick( e_font_names::font_name_illusory_tahoma_13, e_font_names::font_name_illusory_tahoma_13 );
			size = 12.f;
			break;
		case 15: pick( e_font_names::font_name_lumi_rubik_16, e_font_names::font_name_lumi_rubik_16 ); break;
		case 16: pick( e_font_names::font_name_tahoma_bd_12, e_font_names::font_name_tahoma_bd_12 ); break;
		case 17: pick( e_font_names::font_name_dna_montserrat_15, e_font_names::font_name_dna_montserrat_15 ); break;
		case 18: pick( e_font_names::font_name_dna_pt_root_bold_15, e_font_names::font_name_dna_pt_root_bold_15 ); break;
		case 19: pick( e_font_names::font_name_cucumber_tahoma_14, e_font_names::font_name_cucumber_tahoma_14 ); break;
		case 20: pick( e_font_names::font_name_howeweware_minecraft_14, e_font_names::font_name_howeweware_minecraft_14 ); break;
		case 21:
			pick( e_font_names::font_name_gamesense_sf_bold_15, e_font_names::font_name_gamesense_sf_bold_15 );
			size = 13.f;
			break;
		case 22: pick( e_font_names::font_name_millionware_tahoma_11, e_font_names::font_name_millionware_tahoma_11 ); break;
		case 23: pick( e_font_names::font_name_lobotomy_bold_13, e_font_names::font_name_lobotomy_bold_13 ); break;
		case 24: pick( e_font_names::font_name_grimoire_tahoma_bd_11, e_font_names::font_name_grimoire_tahoma_bd_11 ); break;
		case 25: pick( e_font_names::font_name_datashell_verdana_bd_12, e_font_names::font_name_datashell_verdana_bd_12 ); break;
		case 26: pick( e_font_names::font_name_tahoma_12, e_font_names::font_name_tahoma_12 ); break;
		case 27: pick( e_font_names::font_name_primordial_tahoma_13, e_font_names::font_name_primordial_tahoma_13 ); break;
		case 28: pick( e_font_names::font_name_celerity_geist_17, e_font_names::font_name_celerity_geist_17 ); break;
		case 29: pick( e_font_names::font_name_velocity_inter_15, e_font_names::font_name_velocity_inter_15 ); break;
		case 30: pick( e_font_names::font_name_tahoma_12, e_font_names::font_name_tahoma_12 ); break;
		case 31: pick( e_font_names::font_name_nonagon_verdana_15, e_font_names::font_name_nonagon_verdana_15 ); break;
		default: break;
		}

		if ( !title || !artist ) {
			pick( e_font_names::font_name_verdana_bd_11, e_font_names::font_name_verdana_11 );
			size = 0.f;
		}

		return { title, artist, size };
	}

	n_misc::media_look_t media_player_look( const int style )
	{
		constexpr ImU32 white = IM_COL32( 255, 255, 255, 255 );

		const ImVec4 accent_v = ImGui::GetStyleColorVec4( ImGuiCol_::ImGuiCol_Accent );
		const ImU32 accent    = ImGui::ColorConvertFloat4ToU32( ImVec4( accent_v.x, accent_v.y, accent_v.z, 1.f ) );

		switch ( style ) {
		case 1: {
			const c_color& stroke = GET_VARIABLE( g_variables.m_watermark_kami_outline_color, c_color );
			const ImU32 main =
				GET_VARIABLE( g_variables.m_watermark_kami_text_color_like_stroke, bool ) ? IM_COL32( stroke[ 0 ], stroke[ 1 ], stroke[ 2 ], 255 ) : white;
			return { true, main, IM_COL32( 146, 144, 145, 255 ), 0 };
		}
		case 2: return { false, white, white, 1 };
		case 3: return { true, accent, IM_COL32( 255, 255, 255, 150 ), 0 };
		case 4: return { true, white, white, 1 };
		case 5: return { false, white, white, 2 };
		case 7: return { true, IM_COL32( 255, 255, 255, 150 ), IM_COL32( 255, 255, 255, 150 ), 0 };
		default: {
			n_misc::media_look_t look{ true, white, accent, 0 };
			n_misc::media_player_donor_look( style, look );
			return look;
		}
		}
	}

	void media_player_frame( ImDrawList* list, const ImVec2 min, const ImVec2 max, const int style )
	{
		switch ( style ) {
		case 0:
			list->AddRectFilled( min, max, IM_COL32( 25, 25, 25, 255 ), ImGui::GetStyle( ).WindowRounding );
			list->AddRect( ImVec2( min.x + 1.f, min.y + 1.f ), ImVec2( max.x - 1.f, max.y - 1.f ), IM_COL32( 50, 50, 50, 255 ), ImGui::GetStyle( ).WindowRounding );
			break;
		case 1: {
			const float rounding =
				GET_VARIABLE( g_variables.m_watermark_kami_rounding, bool ) ? GET_VARIABLE( g_variables.m_watermark_kami_rounding_value, float ) : 4.f;

			list->AddRectFilled( min, max, IM_COL32( 16, 16, 16, 255 ), rounding );

			/* ponytail: rgb mode cycles in watermark.cpp ( file static ), here the plain outline colour */
			if ( GET_VARIABLE( g_variables.m_watermark_kami_outline, bool ) ) {
				const c_color outline = GET_VARIABLE( g_variables.m_watermark_kami_outline_color, c_color );
				list->AddRect( min, max, IM_COL32( outline[ 0 ], outline[ 1 ], outline[ 2 ], outline[ 3 ] ), rounding, ImDrawFlags_RoundCornersAll, 1.f );
			}
			break;
		}
		case 3: {
			list->AddRectFilled( min, max, IM_COL32( 25, 25, 25, 255 ), 5.f );

			const ImU32 rings[] = { IM_COL32( 0, 0, 0, 255 ), IM_COL32( 50, 50, 50, 255 ), IM_COL32( 0, 0, 0, 255 ) };
			for ( int grow = 0; grow < 3; ++grow ) {
				const float inset = static_cast< float >( 3 - grow );
				list->AddRect( ImVec2( min.x + inset, min.y + inset ), ImVec2( max.x - inset, max.y - inset ), rings[ grow ], 5.f );
			}
			break;
		}
		case 4: {
			const ImVec4 accent = ImGui::GetStyleColorVec4( ImGuiCol_::ImGuiCol_Accent );
			const ImU32 top = ImColor( accent.x, accent.y, accent.z, 1.f ), bottom = ImColor( accent.x, accent.y, accent.z, 0.f );

			list->AddRectFilledMultiColor( min, max, top, top, bottom, bottom );
			list->AddRectFilled( ImVec2( min.x + 1.f, min.y + 1.f ), ImVec2( max.x - 1.f, max.y - 1.f ), ImColor( 0.08f, 0.08f, 0.08f, 1.f ) );
			break;
		}
		case 7: list->AddRectFilled( min, max, IM_COL32( 185, 90, 105, 160 ) ); break;
		default: n_misc::media_player_donor_frame( list, min, max, style ); break;
		}
	}

	std::string media_time_text( )
	{
		const long long total = s_media.get_total_ms( );
		if ( total <= 0 )
			return { };

		const auto format = []( const double ms ) {
			const long long s = static_cast< long long >( ms / 1000.0 );
			char out[ 32 ]{ };
			if ( s >= 3600 )
				snprintf( out, sizeof( out ), "%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60 );
			else
				snprintf( out, sizeof( out ), "%lld:%02lld", s / 60, s % 60 );
			return std::string( out );
		};

		const double total_ms = static_cast< double >( total );
		return format( std::clamp( s_media.get_position_ms( ), 0.0, total_ms ) ) + " / " + format( total_ms );
	}

	/* game thread. fires on press; a tap shorter than one poll only shows in the async low bit */
	void media_player_binds( )
	{
		struct bind_t {
			int m_key;
			bool m_down;
		};
		static bind_t binds[ 3 ]{ };

		const key_bind_t* keys[ 3 ]{ &GET_VARIABLE( g_variables.m_media_player_previous_key, key_bind_t ),
			                         &GET_VARIABLE( g_variables.m_media_player_toggle_key, key_bind_t ),
			                         &GET_VARIABLE( g_variables.m_media_player_next_key, key_bind_t ) };

		const bool on      = GET_VARIABLE( g_variables.m_media_player, bool ) && GET_VARIABLE( g_variables.m_media_player_ingame_control, bool );
		const bool focused = n_extras::game_focused( );
		const bool blocked = g_menu.m_opened || !focused;

		for ( int i = 0; i < 3; i++ ) {
			auto& bind    = binds[ i ];
			const int key = keys[ i ]->m_key;

			/* media keys already reach the player through windows, firing too would skip twice */
			if ( !on || key <= 0 || key > 255 || ( key >= VK_MEDIA_NEXT_TRACK && key <= VK_MEDIA_PLAY_PAUSE ) ) {
				bind.m_key = 0;
				continue;
			}

			const SHORT state = focused ? GetAsyncKeyState( key ) : 0;
			const bool down   = ( state & 0x8000 ) != 0;
			const bool tapped = ( state & 1 ) != 0;

			if ( bind.m_key != key ) {
				bind = { key, down };
				continue;
			}

			const bool fire = ( down && !bind.m_down ) || ( tapped && !down && !bind.m_down );
			bind.m_down     = down;

			if ( fire && !blocked )
				s_media.request( k_media_commands[ i ] );
		}
	}

	void draw_media_player( )
	{
		if ( !GET_VARIABLE( g_variables.m_media_player, bool ) )
			return;

		if ( g_ctx.m_width <= 0 || g_ctx.m_height <= 0 )
			return;

		update_art( );

		if ( !s_media.m_has_media )
			return;

		const auto [ title_font, artist_font, size_override ] = media_player_fonts( );
		if ( !title_font || !artist_font )
			return;

		/* interwebz vgui raster lives in f_hud watermark.cpp: imgui calibri ( csgo's own gdi fallback ) */
		const int style = GET_VARIABLE( g_variables.m_watermark_style, int );

		const float title_px  = size_override > 0.f ? size_override : title_font->FontSize;
		const float artist_px = size_override > 0.f ? size_override : artist_font->FontSize;

		const auto measure = [ & ]( ImFont* font, const float px, const std::string& text ) { return font->CalcTextSizeA( px, FLT_MAX, 0.f, text.c_str( ) ); };

		/* 0 tr 1 tl 2 tc 3 bc 4 bl 5 br 6 cl 7 cr. lumi = 10 px edge, 2 px under the watermark */
		const bool lumi        = GET_VARIABLE( g_variables.m_media_player_lumi, bool );
		const int position     = std::clamp( GET_VARIABLE( g_variables.m_media_player_position, int ), 0, 7 );
		const bool from_bottom = position >= 3 && position <= 5;
		const bool centered    = position >= 6;
		const int align        = position == 0 || position == 5 || position == 7 ? 2 : position == 1 || position == 4 || position == 6 ? 0 : 1;
		const float margin     = lumi ? 10.f : 8.f;
		const float screen_w = static_cast< float >( g_ctx.m_width ), mid_x = screen_w * 0.5f;
		const ImVec4 wm_box  = n_misc::g_watermark_box;
		const bool wm_column = wm_box.z > wm_box.x && wm_box.y < g_ctx.m_height * 0.5f &&
		                       ( align == 2 ? wm_box.z > mid_x : align == 0 ? wm_box.x < mid_x : wm_box.x < mid_x && wm_box.z > mid_x );
		const bool under_wm  = !from_bottom && !centered && wm_column;
		const float anchor_x = align == 1 ? mid_x : align == 2 ? ( under_wm ? wm_box.z : screen_w - margin ) : ( under_wm ? wm_box.x : margin );
		const float anchor_y = from_bottom ? g_ctx.m_height - margin : centered ? g_ctx.m_height * 0.5f : under_wm ? wm_box.w + ( lumi ? 2.f : 4.f ) : margin;
		const auto left_of   = [ & ]( const float w ) { return align == 0 ? anchor_x : align == 1 ? anchor_x - w * 0.5f : anchor_x - w; };
		const auto top_of    = [ & ]( const float h ) { return from_bottom ? anchor_y - h : centered ? std::floor( anchor_y - h * 0.5f ) : anchor_y; };

		const auto title  = g_utilities.truncate_utf8( s_media.get_title( ), 64 );
		const auto artist = g_utilities.truncate_utf8( s_media.get_artist( ), 64 );

		if ( title.empty( ) )
			return;

		const n_misc::media_look_t look = media_player_look( style );
		const bool background           = GET_VARIABLE( g_variables.m_media_player_background, bool );
		const int frame_style           = look.m_box ? style : 0;
		const int bare_fx               = look.m_fx == 2 || look.m_fx == 3 ? look.m_fx : 1;
		const int fx                    = background ? look.m_fx : bare_fx;

		static constexpr ImVec2 outline[ 8 ] = { { -1.f, -1.f }, { 0.f, -1.f }, { 1.f, -1.f }, { -1.f, 0.f }, { 1.f, 0.f }, { -1.f, 1.f }, { 0.f, 1.f }, { 1.f, 1.f } };

		const auto put = [ & ]( ImDrawList* list, const int effect, ImFont* font, const float px, const ImVec2 pos, const ImU32 color, const std::string& text ) {
			const ImU32 black = color & IM_COL32_A_MASK;

			if ( effect == 1 )
				list->AddText( font, px, ImVec2( pos.x + 1.f, pos.y + 1.f ), black, text.c_str( ) );
			else if ( effect == 3 )
				list->AddText( font, px, ImVec2( pos.x - 1.f, pos.y + 1.f ), black, text.c_str( ) );
			else if ( effect == 2 )
				for ( const auto& offset : outline )
					list->AddText( font, px, ImVec2( pos.x + offset.x, pos.y + offset.y ), black, text.c_str( ) );

			list->AddText( font, px, pos, color, text.c_str( ) );
		};

		constexpr float art_size = 30.f, bar_height = 1.f, row_gap = 4.f;

		const auto draw_lyrics = [ & ]( ImDrawList* list, const float edge, const float player_w, const bool boxed, const int effect, ImRect& bounds ) {
			static std::vector< lyric_line_t > lines{ };
			static int generation = -1;
			static float scroll = 0.f, box_w = 0.f;

			const int fresh = s_media.get_lyrics( lines, generation );
			const bool snap = fresh != generation;
			generation      = fresh;

			if ( !GET_VARIABLE( g_variables.m_media_player_lyrics, bool ) || lines.empty( ) )
				return;

			const double now = s_media.get_position_ms( ) + GET_VARIABLE( g_variables.m_media_player_lyrics_offset, float );
			const auto next  = std::upper_bound( lines.begin( ), lines.end( ), now, []( const double t, const auto& line ) { return t < line.m_start_ms; } );

			const int count  = static_cast< int >( lines.size( ) );
			const int active = ( std::max )( 0, static_cast< int >( next - lines.begin( ) ) - 1 );
			const int rows   = std::clamp( GET_VARIABLE( g_variables.m_media_player_lyrics_rows, int ), 1, 9 );
			const int shown  = ( std::min )( rows, count );
			const int first  = std::clamp( active - ( rows - 1 ) / 2, 0, count - shown );

			const float pad  = boxed ? 10.f : 0.f;
			const float step = artist_px + row_gap;

			const float fade_step = 0.55f / static_cast< float >( ( std::max )( 1, rows / 2 ) );

			const auto text_at = [ & ]( const int k ) { return g_utilities.truncate_utf8( lines[ k ].m_text, 96 ); };

			float target_w = player_w;
			for ( int k = first; k < first + shown; k++ )
				target_w = ( std::max )( target_w, measure( artist_font, artist_px, text_at( k ) ).x + pad * 2.f );

			const float ease = 1.f - std::exp( -ImGui::GetIO( ).DeltaTime * 10.f );
			scroll           = snap ? static_cast< float >( first ) : scroll + ( static_cast< float >( first ) - scroll ) * ease;
			box_w            = snap || box_w <= 0.f ? target_w : box_w + ( target_w - box_w ) * ease;

			const float box_h = pad * 2.f + static_cast< float >( shown ) * artist_px + static_cast< float >( shown - 1 ) * row_gap;
			const float top   = from_bottom ? edge - box_h : edge;

			const ImVec2 min( left_of( box_w ), top );
			const ImVec2 max( min.x + box_w, top + box_h );
			bounds.Add( ImRect( min, max ) );

			if ( boxed )
				media_player_frame( list, min, max, frame_style );

			list->PushClipRect( min, max, true );

			for ( int k = ( std::max )( 0, first - 1 ); k <= ( std::min )( count - 1, first + shown ); k++ ) {
				const auto text = text_at( k );
				if ( text.empty( ) )
					continue;

				const float row  = static_cast< float >( k ) - scroll;
				const float edge = std::clamp( ( std::min )( row + 1.f, static_cast< float >( shown ) - row ), 0.f, 1.f );
				const float fade = ( std::max )( 0.f, 1.f - static_cast< float >( std::abs( k - active ) ) * fade_step ) * edge;

				const ImU32 alpha = static_cast< ImU32 >( static_cast< float >( ( look.m_title >> IM_COL32_A_SHIFT ) & 0xFF ) * fade );
				if ( !alpha )
					continue;

				const float text_w = measure( artist_font, artist_px, text ).x;
				const float text_x = align == 0 ? min.x + pad : align == 1 ? std::floor( ( min.x + max.x - text_w ) * 0.5f ) : max.x - pad - text_w;
				put( list, effect, artist_font, artist_px, ImVec2( text_x, min.y + pad + row * step ), ( look.m_title & ~IM_COL32_A_MASK ) | ( alpha << IM_COL32_A_SHIFT ),
				     text );
			}

			list->PopClipRect( );
		};

		/* prev / play-pause / next while the menu is open, drawn last: the hit test needs the whole block's bounds */
		const bool buttons         = g_menu.m_opened;
		const std::string time_now = GET_VARIABLE( g_variables.m_media_player_time, bool ) ? media_time_text( ) : std::string{ };
		const float icon           = std::clamp( std::floor( artist_px * 0.7f ), 7.f, 14.f );
		const float cell = lumi ? 22.f : std::floor( icon * 1.6f ), cell_gap = lumi ? 8.f : std::floor( icon * 0.4f );
		const float buttons_w = buttons ? cell * 3.f + cell_gap * 2.f : 0.f;
		const ImU32 accent    = ImGui::GetColorU32( ImGuiCol_::ImGuiCol_Accent );
		const bool playing    = s_media.m_is_playing;

		const auto draw_buttons = [ & ]( ImDrawList* list, const float x, const float mid_y, const int effect, const ImRect& bounds ) {
			const ImVec2 at  = g_render.panel_mouse( bounds.Min, bounds.GetSize( ) );
			const bool live  = !GImGui->HoveredWindow;
			const bool click = ImGui::IsMouseClicked( ImGuiMouseButton_::ImGuiMouseButton_Left );

			const ImU32 hover_color = look.m_title != look.m_artist ? look.m_title : accent;
			const float h           = icon * 0.5f;

			int hit = -1;
			for ( int b = 0; b < 3; b++ ) {
				const float cx     = x + static_cast< float >( b ) * ( cell + cell_gap ) + cell * 0.5f;
				const bool hovered = live && std::abs( at.x - cx ) <= cell * 0.5f + 1.f && std::abs( at.y - mid_y ) <= cell * 0.5f + 1.f;

				if ( hovered && click ) {
					hit = b;
					s_media.request( k_media_commands[ b ] );
				}

				const auto shape = [ & ]( const float sx, const float sy, const ImU32 color ) {
					if ( b == 0 ) {
						list->AddTriangleFilled( ImVec2( sx - h, sy ), ImVec2( sx, sy - h ), ImVec2( sx, sy + h ), color );
						list->AddTriangleFilled( ImVec2( sx, sy ), ImVec2( sx + h, sy - h ), ImVec2( sx + h, sy + h ), color );
					} else if ( b == 2 ) {
						list->AddTriangleFilled( ImVec2( sx + h, sy ), ImVec2( sx, sy + h ), ImVec2( sx, sy - h ), color );
						list->AddTriangleFilled( ImVec2( sx, sy ), ImVec2( sx - h, sy + h ), ImVec2( sx - h, sy - h ), color );
					} else if ( playing ) {
						list->AddRectFilled( ImVec2( sx - h * 0.8f, sy - h ), ImVec2( sx - h * 0.2f, sy + h ), color );
						list->AddRectFilled( ImVec2( sx + h * 0.2f, sy - h ), ImVec2( sx + h * 0.8f, sy + h ), color );
					} else
						list->AddTriangleFilled( ImVec2( sx - h * 0.7f, sy - h ), ImVec2( sx + h * 0.9f, sy ), ImVec2( sx - h * 0.7f, sy + h ), color );
				};

				const ImU32 color = hovered ? hover_color : look.m_artist;
				if ( effect )
					shape( cx + ( effect == 3 ? -1.f : 1.f ), mid_y + 1.f, color & IM_COL32_A_MASK );
				shape( cx, mid_y, color );
			}

			const bool by_block = at.x >= bounds.Min.x - 20.f && at.x <= bounds.Max.x + 20.f && at.y >= bounds.Min.y - 20.f && at.y <= bounds.Max.y + 20.f;
			if ( click && ( by_block || live ) && debug_log( ) )
				n_extras::log( "MEDIA: click hit=%d at=%.0f,%.0f row=%.0f..%.0f,%.0f win=%s", hit, at.x, at.y, x, x + buttons_w, mid_y,
				               live ? "-" : GImGui->HoveredWindow->Name );
		};

		const auto art = GET_VARIABLE( g_variables.m_media_player_cover_art, bool ) ? static_cast< ImTextureID >( s_art ) : ImTextureID{ };

		/* lumi.dll geometry. theme = watermark style: frame, text colours, text fx */
		if ( lumi ) {
			auto line = artist.empty( ) ? title : artist + " - " + title;
			if ( !time_now.empty( ) )
				line += "  " + time_now;
			const auto line_size    = measure( artist_font, artist_px, line );
			const bool progress_bar = GET_VARIABLE( g_variables.m_media_player_progress_bar, bool );
			const float progress    = s_media.get_progress( );

			const auto draw_list = ImGui::GetForegroundDrawList( );

			if ( GET_VARIABLE( g_variables.m_media_player_simple, bool ) ) {
				const float icon_w  = art ? 20.f : 0.f;
				const float line_w  = icon_w + line_size.x;
				const float total_w = line_w + ( buttons ? cell_gap * 2.f + buttons_w : 0.f );
				const float h       = line_size.y + ( progress_bar ? 4.f : 0.f );
				const float x = std::floor( left_of( total_w ) ), y = top_of( h );

				if ( art ) {
					const float iy = std::floor( y + ( line_size.y - 14.f ) * 0.5f );
					draw_list->AddImage( art, ImVec2( x + 1.f, iy + 1.f ), ImVec2( x + 15.f, iy + 15.f ), ImVec2( 0.f, 0.f ), ImVec2( 1.f, 1.f ), IM_COL32( 0, 0, 0, 128 ) );
					draw_list->AddImage( art, ImVec2( x, iy ), ImVec2( x + 14.f, iy + 14.f ) );
				}
				put( draw_list, bare_fx, artist_font, artist_px, ImVec2( x + icon_w, y ), look.m_title, line );

				if ( progress_bar ) {
					const float by = y + line_size.y + 2.f;
					draw_list->AddRectFilled( ImVec2( x, by ), ImVec2( x + line_w, by + 2.f ), IM_COL32( 60, 60, 60, 255 ) );
					draw_list->AddRectFilled( ImVec2( x, by ), ImVec2( x + line_w * progress, by + 2.f ), accent );
				}

				ImRect bounds( ImVec2( x, y ), ImVec2( x + total_w, y + h ) );
				draw_lyrics( draw_list, from_bottom ? y - row_gap : y + h + row_gap, total_w, false, bare_fx, bounds );
				if ( buttons )
					draw_buttons( draw_list, x + line_w + cell_gap * 2.f, std::floor( y + line_size.y * 0.5f ), bare_fx, bounds );
				return;
			}

			/* box 172 wide: 8 pad, 36 cover, 8, 22 bars 3 wide on a 5 pitch ( 112 ), 8. text under the cover, 22 x 16 buttons centred */
			constexpr float cover = 36.f, width = 172.f, column_w = 112.f;
			const float height = artist_px + 12.f + cover + 8.f + ( buttons ? 24.f : 0.f );
			const float x = std::floor( left_of( width ) ), y = top_of( height );
			const float col_x = x + 8.f + cover + 8.f;

			if ( background )
				media_player_frame( draw_list, ImVec2( x, y ), ImVec2( x + width, y + height ), frame_style );

			const ImVec2 c0( x + 8.f, y + 8.f ), c1( c0.x + cover, c0.y + cover );
			draw_list->AddRectFilled( c0, c1, IM_COL32( 30, 30, 30, 255 ), 3.f );
			draw_list->AddRect( c0, c1, IM_COL32( 0, 0, 0, 255 ), 3.f, 0, 1.f );
			if ( art )
				draw_list->AddImageRounded( art, c0, c1, ImVec2( 0.f, 0.f ), ImVec2( 1.f, 1.f ), IM_COL32_WHITE, 3.f );

			if ( GET_VARIABLE( g_variables.m_media_player_visualizer, bool ) ) {
				float bands[ n_audio_bands::k_bands ]{ };
				s_media.get_bands( bands );

				const ImU32 rgb = GET_VARIABLE( g_variables.m_media_player_visualizer_custom_color, bool )
				                      ? GET_VARIABLE( g_variables.m_media_player_visualizer_color, c_color ).get_u32( )
				                      : accent;
				const ImU32 top = ( rgb & ~IM_COL32_A_MASK ) | ( 45u << IM_COL32_A_SHIFT ), bottom = rgb | IM_COL32_A_MASK;
				const float base = y + 8.f + 31.f;

				for ( int bar = 0; bar < 22; bar++ ) {
					const float h  = std::clamp( n_audio_bands::bar_level( bands, static_cast< std::size_t >( bar ), 22 ), 0.f, 1.f ) * 27.f + 1.f;
					const float bx = col_x + static_cast< float >( bar ) * 5.f;
					draw_list->AddRectFilledMultiColor( ImVec2( bx, base - h ), ImVec2( bx + 3.f, base ), top, top, bottom, bottom );
				}
			}

			if ( progress_bar ) {
				static float eased = 0.f;
				if ( progress < eased )
					eased = progress;
				eased += ( progress - eased ) * 0.1f;

				const ImVec2 p0( col_x, y + 8.f + 34.f ), p1( col_x + column_w, p0.y + 3.f );
				draw_list->AddRectFilled( p0, p1, IM_COL32( 18, 18, 18, 255 ), 1.f );
				draw_list->AddRect( p0, p1, IM_COL32( 0, 0, 0, 255 ), 1.f, 0, 1.f );
				if ( eased > 0.f )
					draw_list->AddRectFilled( p0, ImVec2( col_x + column_w * eased, p1.y ), accent, 1.f );
			}

			/* marquee once wider than the box: scrolls 30 px / s over text + 40, drawn twice */
			const float text_y = c1.y + 4.f, clip_l = x + 8.f, clip_r = x + width - 8.f;
			draw_list->PushClipRect( ImVec2( clip_l, text_y ), ImVec2( clip_r, text_y + artist_px + 2.f ), true );
			if ( line_size.x <= clip_r - clip_l )
				put( draw_list, fx, artist_font, artist_px, ImVec2( clip_l, text_y ), look.m_title, line );
			else {
				/* drawn at one fixed spot, then slid: glyph snapping depends on x, a moving draw made letters jump */
				const float span   = std::ceil( line_size.x ) + 40.f;
				const float off    = static_cast< float >( std::fmod( ImGui::GetTime( ) * 30.0, static_cast< double >( span ) ) );
				const ImVec4 shown = draw_list->_CmdHeader.ClipRect;
				draw_list->PushClipRect( ImVec2( clip_l - 4.f, shown.y ), ImVec2( clip_l + span + 4.f, shown.w ), false );
				const ImVec4 wide = draw_list->_CmdHeader.ClipRect;
				const int cmd0 = draw_list->CmdBuffer.Size - 1, vtx0 = draw_list->VtxBuffer.Size;
				put( draw_list, fx, artist_font, artist_px, ImVec2( clip_l, text_y ), look.m_title, line );
				const int vtx1 = draw_list->VtxBuffer.Size;
				put( draw_list, fx, artist_font, artist_px, ImVec2( clip_l, text_y ), look.m_title, line );
				for ( int v = vtx0; v < draw_list->VtxBuffer.Size; v++ )
					draw_list->VtxBuffer[ v ].pos.x += ( v >= vtx1 ? span : 0.f ) - off;
				for ( int c = cmd0; c < draw_list->CmdBuffer.Size; c++ )
					if ( std::memcmp( &draw_list->CmdBuffer[ c ].ClipRect, &wide, sizeof( ImVec4 ) ) == 0 )
						draw_list->CmdBuffer[ c ].ClipRect = shown;
				draw_list->PopClipRect( );
			}
			draw_list->PopClipRect( );

			ImRect bounds( ImVec2( x, y ), ImVec2( x + width, y + height ) );
			draw_lyrics( draw_list, from_bottom ? y - row_gap : y + height + row_gap, width, background, fx, bounds );

			if ( buttons ) {
				const float row_y = c1.y + artist_px + 10.f, bx = x + ( width - buttons_w ) * 0.5f;
				for ( int b = 0; b < 3; b++ ) {
					const ImVec2 b0( bx + static_cast< float >( b ) * ( cell + cell_gap ), row_y ), b1( b0.x + cell, row_y + 16.f );
					draw_list->AddRectFilled( b0, b1, IM_COL32( 22, 22, 22, 255 ), 2.f );
					draw_list->AddRect( b0, b1, IM_COL32( 0, 0, 0, 255 ), 2.f, 0, 1.f );
				}
				draw_buttons( draw_list, bx, row_y + 8.f, fx, bounds );
			}
			return;
		}

		if ( GET_VARIABLE( g_variables.m_media_player_simple, bool ) ) {
			auto line = artist.empty( ) ? title : title + " - " + artist;
			if ( !time_now.empty( ) )
				line += "  " + time_now;
			const auto line_size = measure( artist_font, artist_px, line );
			const float total_w  = line_size.x + ( buttons ? cell_gap * 2.f + buttons_w : 0.f );

			const auto draw_list = ImGui::GetForegroundDrawList( );
			const float line_y   = top_of( line_size.y );
			const float line_x   = std::floor( left_of( total_w ) );
			put( draw_list, bare_fx, artist_font, artist_px, ImVec2( line_x, line_y ), look.m_title, line );

			ImRect bounds( ImVec2( line_x, line_y ), ImVec2( line_x + total_w, line_y + line_size.y ) );
			draw_lyrics( draw_list, from_bottom ? line_y - row_gap : line_y + line_size.y + row_gap, total_w, false, bare_fx, bounds );
			if ( buttons )
				draw_buttons( draw_list, line_x + line_size.x + cell_gap * 2.f, std::floor( line_y + line_size.y * 0.5f ), bare_fx, bounds );
			return;
		}

		const auto title_size  = measure( title_font, title_px, title );
		const auto artist_size = measure( artist_font, artist_px, artist );

		const float padding   = background ? 10.f : 0.f;
		const float min_width = background ? 140.f : 0.f;

		const bool progress_bar = GET_VARIABLE( g_variables.m_media_player_progress_bar, bool );

		const bool visualizer = GET_VARIABLE( g_variables.m_media_player_visualizer, bool );
		const float visual_h  = std::clamp( GET_VARIABLE( g_variables.m_media_player_visualizer_height, float ), 4.f, 64.f );

		const float art_gap      = ( std::max )( padding, 6.f );
		const float art_offset_x = art ? art_size + art_gap : 0.f;

		const float text_col_w = ( std::max )( title_size.x, artist_size.x );
		const float text_col_h = title_size.y + row_gap + artist_size.y;

		const float content_h = art ? ( std::max )( art_size, text_col_h ) : text_col_h;

		const float time_w     = time_now.empty( ) ? 0.f : measure( artist_font, artist_px, time_now ).x;
		const bool control_row = buttons || time_w > 0.f;
		const float control_h  = control_row ? ( std::max )( artist_size.y, cell ) : 0.f;
		const float control_w  = buttons_w + time_w + ( buttons && time_w > 0.f ? 8.f : 0.f );

		const float width  = ( std::max )( { text_col_w + art_offset_x + padding * 2.f, control_w + padding * 2.f, min_width } );
		const float height = padding + content_h + ( progress_bar || visualizer ? row_gap + bar_height : 0.f ) + ( control_row ? row_gap + control_h : 0.f ) + padding;

		const float pos_x = std::floor( left_of( width ) );
		const float pos_y = top_of( height );

		const auto draw_list = ImGui::GetForegroundDrawList( );

		if ( background )
			media_player_frame( draw_list, ImVec2( pos_x, pos_y ), ImVec2( pos_x + width, pos_y + height ), frame_style );

		const auto accent_color = static_cast< ImColor >( ImGui::GetColorU32( ImGuiCol_::ImGuiCol_Accent ) );

		if ( visualizer ) {
			float bands[ n_audio_bands::k_bands ]{ };
			s_media.get_bands( bands );

			const ImU32 rgb   = GET_VARIABLE( g_variables.m_media_player_visualizer_custom_color, bool )
			                        ? GET_VARIABLE( g_variables.m_media_player_visualizer_color, c_color ).get_u32( )
			                        : static_cast< ImU32 >( accent_color );
			const ImU32 color = ( rgb & ~IM_COL32_A_MASK ) | ( 185u << IM_COL32_A_SHIFT );

			const bool smooth   = GET_VARIABLE( g_variables.m_media_player_visualizer_smooth, bool );
			const float left    = pos_x + padding;
			const float right   = pos_x + width - padding;
			const float floor_y = pos_y + padding + content_h + row_gap;
			const float gap     = 1.f;
			const float bar_w   = static_cast< float >( std::clamp( GET_VARIABLE( g_variables.m_media_player_visualizer_bar_width, int ), 1, 12 ) );
			const int bars = smooth ? static_cast< int >( n_audio_bands::k_bands ) : ( std::max )( 1, static_cast< int >( ( right - left + gap ) / ( bar_w + gap ) ) );
			const float slot = ( right - left ) / static_cast< float >( bars );

			if ( smooth ) {
				const auto curve_top = [ & ]( const float x ) {
					const float u  = ( x - left ) / slot - 0.5f;
					const int i    = static_cast< int >( std::floor( u ) );
					const float t  = u - static_cast< float >( i );
					const auto at  = [ & ]( const int k ) { return bands[ std::clamp( k, 0, bars - 1 ) ]; };
					const float p0 = at( i - 1 ), p1 = at( i ), p2 = at( i + 1 ), p3 = at( i + 2 );
					const float level =
						0.5f * ( 2.f * p1 + ( p2 - p0 ) * t + ( 2.f * p0 - 5.f * p1 + 4.f * p2 - p3 ) * t * t + ( 3.f * ( p1 - p2 ) + p3 - p0 ) * t * t * t );
					const float h = std::clamp( level, 0.f, 1.f ) * visual_h;
					return floor_y - ( progress_bar ? h : ( std::max )( 1.f, h ) );
				};

				const auto old_flags = draw_list->Flags;
				draw_list->Flags &= ~ImDrawListFlags_AntiAliasedFill;
				for ( float x = left; x < right; x += 1.f ) {
					const float x2 = ( std::min )( x + 1.f, right );
					draw_list->AddQuadFilled( ImVec2( x, curve_top( x ) ), ImVec2( x2, curve_top( x2 ) ), ImVec2( x2, floor_y ), ImVec2( x, floor_y ), color );
				}
				draw_list->Flags = old_flags;

				for ( float x = left; x < right; x += 1.f )
					draw_list->PathLineTo( ImVec2( x, curve_top( x ) ) );
				draw_list->PathLineTo( ImVec2( right, curve_top( right ) ) );
				draw_list->PathStroke( color, ImDrawFlags_None, 1.f );
			}

			for ( int bar = 0; bar < bars && !smooth; bar++ ) {
				const float level = n_audio_bands::bar_level( bands, static_cast< std::size_t >( bar ), static_cast< std::size_t >( bars ) );
				const float bar_h = level * visual_h;
				if ( progress_bar && bar_h < 1.f )
					continue;
				const float top = floor_y - ( std::max )( 1.f, bar_h );
				const float x   = std::floor( left + slot * static_cast< float >( bar ) );
				const float x2  = bar == bars - 1 ? right : std::floor( left + slot * static_cast< float >( bar + 1 ) ) - gap;
				draw_list->AddRectFilled( ImVec2( x, top ), ImVec2( x2, floor_y ), color );
			}
		}

		const bool left_side = align == 0;
		const float art_x    = left_side ? pos_x + padding : pos_x + width - padding - art_size;
		const float art_y    = pos_y + padding + ( content_h - art_size ) * 0.5f;

		if ( art )
			draw_list->AddImageRounded( art, ImVec2( art_x, art_y ), ImVec2( art_x + art_size, art_y + art_size ), ImVec2( 0.f, 0.f ), ImVec2( 1.f, 1.f ), IM_COL32_WHITE,
			                            2.f );

		const float text_left  = art ? art_x + art_size + art_gap : pos_x + padding;
		const float text_right = art ? art_x - art_gap : pos_x + width - padding;
		const float text_top   = pos_y + padding + ( content_h - text_col_h ) * 0.5f;

		const ImVec2 title_pos( left_side ? text_left : text_right - title_size.x, text_top );
		const ImVec2 artist_pos( left_side ? text_left : text_right - artist_size.x, text_top + title_size.y + row_gap );

		put( draw_list, fx, title_font, title_px, title_pos, look.m_title, title );
		put( draw_list, fx, artist_font, artist_px, artist_pos, look.m_artist, artist );

		if ( progress_bar ) {
			const float bar_x     = pos_x + padding;
			const float bar_y     = pos_y + padding + content_h + row_gap;
			const float bar_width = pos_x + width - padding - bar_x;

			draw_list->AddRectFilled( ImVec2( bar_x, bar_y ), ImVec2( bar_x + bar_width, bar_y + bar_height ), IM_COL32( 60, 60, 60, 255 ), 1.f );
			draw_list->AddRectFilled( ImVec2( bar_x, bar_y ), ImVec2( bar_x + bar_width * s_media.get_progress( ), bar_y + bar_height ), accent_color, 1.f );
		}

		ImRect bounds( ImVec2( pos_x, pos_y ), ImVec2( pos_x + width, pos_y + height ) );
		draw_lyrics( draw_list, from_bottom ? pos_y - row_gap : pos_y + height + row_gap, width, background, fx, bounds );

		if ( control_row ) {
			const float row_y = pos_y + height - padding - control_h;

			if ( time_w > 0.f ) {
				const float time_x = left_side ? pos_x + width - padding - time_w : pos_x + padding;
				put( draw_list, fx, artist_font, artist_px, ImVec2( std::floor( time_x ), std::floor( row_y + ( control_h - artist_size.y ) * 0.5f ) ), look.m_artist,
				     time_now );
			}

			if ( buttons )
				draw_buttons( draw_list, left_side ? pos_x + padding : pos_x + width - padding - buttons_w, std::floor( row_y + control_h * 0.5f ), fx, bounds );
		}
	}

	void stop_threads( )
	{
		s_stop = true;
		for ( std::thread* thread : { &s_media_thread, &s_lyrics_thread, &s_visualizer_thread } )
			if ( thread->joinable( ) )
				thread->join( );
	}
}

bool extras_media_has_media( ) { return s_media.m_has_media; }
std::string extras_media_title( ) { return s_media.get_title( ); }
std::string extras_media_artist( ) { return s_media.get_artist( ); }

void n_extras_media::setup( )
{
	s_stop         = false;
	s_art_released = false;
	s_media_thread      = std::thread( media_thread );
	s_lyrics_thread     = std::thread( lyrics_thread );
	s_visualizer_thread = std::thread( visualizer_thread );
}

void n_extras_media::shutdown( )
{
	stop_threads( );

	/* the render thread frees the art inside Present ( draw data may still point at it ); fallback after 1 s */
	for ( int i = 0; i < 100 && !s_art_released; i++ )
		Sleep( 10 );
	if ( !s_art_released ) {
		release_art( );
		s_art_released = true;
	}
}

void n_extras_media::on_frame_stage( int ) { }
void n_extras_media::on_override_view( CViewSetup* ) { }

void n_extras_media::on_paint( )
{
	if ( g_ctx.m_unloading )
		return;
	media_player_binds( );
}

void n_extras_media::on_render( ImDrawList* )
{
	if ( g_ctx.m_unloading ) {
		if ( !s_art_released ) {
			release_art( );
			s_art_released = true;
		}
		return;
	}
	/* one panel = one stretch block: laid out in screen px, dpi scaled with "dpi scale panels" */
	const auto block = g_render.begin_stretch_block( ImGui::GetForegroundDrawList( ) );
	draw_media_player( );
	g_render.end_stretch_block( block );
}

void n_extras_media::on_create_move( CUserCmd* ) { }
void n_extras_media::on_event( void*, const char* ) { }
void n_extras_media::on_level_init( const char* ) { }
void n_extras_media::on_level_shutdown( ) { }
