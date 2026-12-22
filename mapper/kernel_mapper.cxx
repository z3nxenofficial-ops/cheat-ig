#include <impl/include.hxx>
#include <channel/channel_protocol.hxx>

#include <cstring>
#include <cstdio>
#include <fstream>
#include <sstream>

// Mapper entry point. Legacy channel-handshake blocks are inactive.

bool callback( ULONG64* param_one, ULONG64* param_two, ULONG64 allocation_pointer, ULONG64 allocation_size )
{
	UNREFERENCED_PARAMETER( param_two );
	UNREFERENCED_PARAMETER( allocation_size );
	/* Legacy channel-handshake update is inactive. */
	return true;
};

std::wstring get_exe_directory( void );

std::wstring get_exe_directory( void )
{
	wchar_t path[ MAX_PATH ];
	GetModuleFileNameW( NULL, path, MAX_PATH );
	return std::filesystem::path( path ).parent_path( );
};

// ---------------------------------------------------------------------------
// Payload state
// ---------------------------------------------------------------------------

// The payload publishes one channel section per boot, named from the boot id.
// Its presence is the only externally visible mark the payload makes; there is
// no device object, no DOS link and no registry value to probe.
static ULONG channel_token( ULONG boot_id )
{
	ULONG key = boot_id ^ 0x8F2A9C4BUL;
	key ^= key << 13;
	key ^= key >> 17;
	key ^= key << 5;
	return key ? key : 0xA5A5A5A5UL;
};

static ULONG read_boot_id( )
{
	DWORD value = 0;
	DWORD size = sizeof( value );
	const LSTATUS status = RegGetValueW(
		HKEY_LOCAL_MACHINE,
		L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management\\PrefetchParameters",
		L"BootId", RRF_RT_REG_DWORD, nullptr, &value, &size );
	return status == ERROR_SUCCESS ? (ULONG)value : 0;
};

static bool channel_present( )
{
	const ULONG boot_id = read_boot_id( );
	if ( !boot_id )
		return false;

	wchar_t name[ 64 ]{};
	swprintf_s( name, 64, skCrypt( L"Global\\%08X" ), channel_token( boot_id ) );

	const HANDLE handle = OpenFileMappingW( FILE_MAP_READ, FALSE, name );
	if ( !handle )
		return false;

	CloseHandle( handle );
	return true;
};

// A second mapping this boot is refused by the payload (section name collision),
// so the count is either zero or one.
static unsigned count_payload_instances( )
{
	return channel_present( ) ? 1u : 0u;
};

int main( int argc, char* argv[] )
{
	// Accept --auto at any argument position so scripted launches do not pause.
	// The positional driver argument is separate from this flag check.
	// Without --auto, the console may wait for user input.
	bool auto_mode = false;
	bool status_mode = false;
	bool force_mode = false;
	for ( int i = 1; i < argc; ++i )
	{
		if ( !argv[ i ] )
			continue;
		if ( std::strcmp( argv[ i ], skCrypt( "--auto" ) ) == 0 )
			auto_mode = true;
		else if ( std::strcmp( argv[ i ], skCrypt( "--status" ) ) == 0 )
			status_mode = true;
		else if ( std::strcmp( argv[ i ], skCrypt( "--force" ) ) == 0 )
			force_mode = true;
	};

	// Read-only report: answers whether it is safe to start the game right now.
	if ( status_mode )
	{
		const bool vulnerable_driver_present = intel_driver::is_running( );
		const unsigned payload_instances = count_payload_instances( );
		const bool payload_present = payload_instances != 0;

		if ( vulnerable_driver_present )
			util::log_error( skCrypt( "vulnerable driver: RESIDENT" ) );
		else
			util::log( skCrypt( "vulnerable driver: not resident" ) );

		if ( payload_present )
		{
			std::ostringstream stream;
			stream << skCrypt( "mapped payload: " ) << payload_instances << skCrypt( " instance(s) (SmxCh channel)" );
			util::log( stream.str( ) );
		}
		else
		{
			util::log( skCrypt( "mapped payload: not mapped" ) );
		};

		if ( vulnerable_driver_present )
			util::log( skCrypt( "state: reboot, then map once before starting the game" ) );
		else if ( payload_instances > 1 )
			util::log( skCrypt( "state: reboot, then map once (multiple payload instances)" ) );
		else if ( payload_present )
			util::log( skCrypt( "state: safe to start the game" ) );
		else
			util::log( skCrypt( "state: run the mapper once before starting the game" ) );

		return 0;
	};

	// Idempotent mapping: the payload stays in kernel memory until reboot, so a
	// second run would only add another instance (and another keeper thread).
	if ( !force_mode )
	{
		const unsigned payload_instances = count_payload_instances( );
		if ( payload_instances != 0 )
		{
			if ( intel_driver::is_running( ) )
				util::log_error( skCrypt( "vulnerable driver is still resident - reboot before starting the game" ) );

			std::ostringstream stream;
			stream << skCrypt( "payload already mapped (" ) << payload_instances
				   << skCrypt( " instance(s)), skipping" );
			util::log( stream.str( ) );
			util::log( skCrypt( "state: safe to start the game" ) );
			util::log( skCrypt( "this boot keeps the mapped image; for a rebuilt driver.sys reboot first" ) );
			util::log( skCrypt( "use --force to map again (adds another instance until reboot)" ) );
			if ( !auto_mode )
				std::cin.get( );
			return 0;
		};
	};

	if ( !NT_SUCCESS( intel_driver::load( ) ) )
	{
		util::log_error( skCrypt( "Vulnerable driver load failed" ) );
		if ( !auto_mode )
			std::cin.get( );
		return 1;
	};
	util::log( skCrypt( "Vulnerable driver loaded" ) );
	intel_driver::cache_trace_cleanup_context( );
	util::log( skCrypt( "Cleaning driver traces" ) );
	// The CI hook call is disabled in this build.
	// The earlier implementation patched ci.dll code and was associated with
	// CRITICAL_STRUCTURE_CORRUPTION crashes on the tested Windows build.
	intel_driver::perform_load_trace_cleanup( false );
	std::wstring driver_path;
	std::wstring local_path = get_exe_directory( ) + std::wstring( skCrypt( L"\\RobRunDriver.sys" ) );
	if ( std::filesystem::exists( local_path ) )
		driver_path = local_path;
	else
	{
		util::log_error( skCrypt( "RobRunDriver.sys is missing" ) );
		if ( !auto_mode )
			std::cin.get( );
		intel_driver::unload( );
		return 1;
	};
	std::vector< uint8_t > raw_image;
	if ( !util::read_file_to_memory( driver_path, &raw_image ) )
	{
		util::log_error( skCrypt( "Failed to read driver image" ) );
		if ( !auto_mode )
			std::cin.get( );
		intel_driver::unload( );
		return 1;
	};
	mapper::allocation_mode mode = mapper::allocation_mode::allocate_pool;
	std::uint32_t client_pid = GetCurrentProcessId( );
	/* Legacy channel target-file and handshake setup is inactive. */
	util::log( skCrypt( "Mapping kernel driver" ) );
	NTSTATUS exit_code = 0;
	const ULONG64 mapped_base = mapper::map_driver(
		raw_image.data( ),
		0, // No channel-handshake pointer is passed.
		0,
		false,
		true,
		mode,
		false,
		callback,
		&exit_code );
	if ( !mapped_base )
	{
		util::log_error( skCrypt( "map_driver failed" ) );
		if ( !auto_mode )
			std::cin.get( );
		intel_driver::unload( );
		return 1;
	};
	{
		std::ostringstream stream;
		stream << skCrypt( "DriverEntry " ) << util::ntstatus_to_string( exit_code ) << skCrypt( " (0x" ) << std::hex << exit_code << std::dec << ')';
		util::log( stream.str( ) );
    };
	/* Legacy channel session logging is inactive. */
	util::log( skCrypt( "Cleaning driver traces" ) );
	intel_driver::cache_trace_cleanup_context( );
	intel_driver::perform_load_trace_cleanup( false );
	const NTSTATUS unload_status = intel_driver::unload( );
	if ( !NT_SUCCESS( unload_status ) )
	{
		std::ostringstream stream;
		stream << skCrypt( "Vulnerable driver unload failed (0x" ) << std::hex << unload_status << std::dec << ')';
		util::log_error( stream.str( ) );
	}
	else
		util::log( skCrypt( "Vulnerable driver unloaded" ) );
	if ( intel_driver::is_running( ) )
	{
		util::log_error( skCrypt( "Vulnerable driver is still resident" ) );
		util::log_error( skCrypt( "Do not start the game until the next reboot" ) );
	}
	else
	{
		util::log( skCrypt( "Post-map check: vulnerable driver not resident, safe to start the game" ) );
	}
	if ( !auto_mode )
		std::cin.get( );
	return 0;
};
