// tfi 2026
#include "memory.h"
#include "element.h"
#include "warning.h"

#include "dmxloader/dmxloader.h"
#include "mathlib/ssemath.h"

#include <algorithm>
#include <list>
#include <memory>
#include <memory_resource>
#include <set>
#include <unordered_set>
#include <vector>

struct Arena_t
{
	std::pmr::monotonic_buffer_resource m_Memory;
	// Those that came up here first
	std::vector< std::string_view > m_NewNames;
};

class CThreadMemory
{
public:
	CThreadMemory() : m_Arenas( 1 ) {}

	~CThreadMemory()
	{
		for ( CDmxElement *pElement : m_Elements )
			CDmxSerializer::Destroy( pElement );
	}

	// Every file has one of its own, which goes away if the file is refused
	std::list< Arena_t > m_Arenas;
	// Not hashed, a file could choose names that all collide
	std::set< std::string_view > m_Names;
	std::unordered_set< CDmxElement * > m_Elements;
};

// Each thread has its own, nothing here needs a lock
static thread_local int s_nContexts;
static thread_local std::unique_ptr< CThreadMemory > s_pMemory;

static CThreadMemory &ThreadMemory()
{
	if ( !s_pMemory )
		s_pMemory = std::make_unique< CThreadMemory >();
	return *s_pMemory;
}

void *Allocate( size_t nSize )
{
	// max_align_t is only 8 on Windows, too little for fltx4
	return ThreadMemory().m_Arenas.back().m_Memory.allocate( std::max< size_t >( nSize, 1 ), alignof( fltx4 ) );
}

CUtlSymbolLarge MakeSymbol( std::string_view name )
{
	CThreadMemory &memory = ThreadMemory();
	auto known = memory.m_Names.find( name );
	if ( known == memory.m_Names.end() )
	{
		char *pszCopy = static_cast< char * >( Allocate( name.size() + 1 ) );
		*std::ranges::copy( name, pszCopy ).out = 0;
		known = memory.m_Names.emplace( pszCopy, name.size() ).first;
		memory.m_Arenas.back().m_NewNames.push_back( *known );
	}
	return reinterpret_cast< UtlSymLargeId_t >( known->data() );
}

void RememberNewest()
{
	ThreadMemory().m_Arenas.emplace_back();
}

void ForgetNewest()
{
	CThreadMemory &memory = ThreadMemory();
	for ( const std::string_view name : memory.m_Arenas.back().m_NewNames )
		memory.m_Names.erase( name );
	memory.m_Arenas.pop_back();
}

void Register( CDmxElement *pElement )
{
	ThreadMemory().m_Elements.insert( pElement );
}

bool Unregister( CDmxElement *pElement )
{
	return ThreadMemory().m_Elements.erase( pElement );
}

void WarnWithoutContext( const char *pszFunction )
{
	if ( !s_nContexts )
		WarnOnce( std::format( "{} was called without a DMX context", pszFunction ) );
}

void BeginDMXContext()
{
	s_nContexts++;
}

void EndDMXContext( bool )
{
	if ( !s_nContexts )
		return Warn( "EndDMXContext was called without a DMX context" );
	if ( !--s_nContexts )
		s_pMemory.reset();
}

void DecommitDMXMemory()
{
	if ( !s_nContexts )
		s_pMemory.reset();
}

void *DMXAlloc( size_t nSize )
{
	WarnWithoutContext( "DMXAlloc" );
	return Allocate( nSize );
}
