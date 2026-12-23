// tfi 2026
#include "warning.h"

#include "tier0/dbg.h"

#include <mutex>
#include <set>

void Warn( const std::string &message )
{
	// The console has a fixed buffer, and files can put very long names into a message
	Warning( "%.1000s\n", message.c_str() );
}

void WarnOnce( const std::string &message )
{
	// Threads that load at the same time share this
	static std::mutex s_Mutex;
	static std::set< std::string > s_Printed;
	{
		const std::scoped_lock lock( s_Mutex );
		if ( !s_Printed.insert( message ).second )
			return;
	}
	Warn( message );
}
