// tfi 2026
#include "file.h"
#include "memory.h"
#include "value_text.h"
#include "warning.h"

#include "dmxloader/dmxloader.h"
#include "filesystem.h"
#include "tier1/utlbuffer.h"
#include "tier2/tier2.h"

#include <utility>

struct Header_t
{
	std::string_view m_Encoding;
	std::string_view m_Version;
	bool m_bOldForm;
	size_t m_nSize;
};

static std::string_view TakeWord( std::string_view &text )
{
	text = SkipWhiteSpace( text );
	const std::string_view word = text.substr( 0, text.find_first_of( k_WhiteSpace ) );
	text.remove_prefix( word.size() );
	return word;
}

static bool SameWord( std::string_view a, std::string_view b )
{
	return a.size() == b.size() && !V_strnicmp( a.data(), b.data(), a.size() );
}

// <!-- dmx encoding binary 2 format dmx 1 --> or, older, <!-- DMXVersion binary_v2 -->
static std::optional< Header_t > ReadHeader( std::string_view file )
{
	std::string_view text = SkipWhiteSpace( file );
	const size_t nEnd = text.find( "-->" );
	if ( !text.starts_with( "<!--" ) || nEnd == std::string_view::npos )
		return std::nullopt;
	const size_t nSize = text.data() + nEnd + 3 - file.data();
	text = text.substr( 4, nEnd - 4 );

	const std::string_view first = TakeWord( text );
	if ( SameWord( first, "dmxversion" ) )
	{
		const std::string_view name = TakeWord( text );
		const size_t nVersion = name.find_last_of( "vV" );
		if ( nVersion == std::string_view::npos || nVersion < 1 || name[nVersion - 1] != '_' )
			return std::nullopt;
		return Header_t { name.substr( 0, nVersion - 1 ), name.substr( nVersion + 1 ), true, nSize };
	}
	if ( !SameWord( first, "dmx" ) || !SameWord( TakeWord( text ), "encoding" ) )
		return std::nullopt;
	const std::string_view encoding = TakeWord( text );
	const std::string_view version = TakeWord( text );
	const bool bFormat = SameWord( TakeWord( text ), "format" );
	TakeWord( text );
	// The name of the format and its number mean nothing, but have to be there
	if ( !bFormat || TakeWord( text ).empty() )
		return std::nullopt;
	return Header_t { encoding, version, false, nSize };
}

static bool IsText( const Header_t &header )
{
	if ( header.m_bOldForm )
		return ( SameWord( header.m_Encoding, "keyvalues2" ) || SameWord( header.m_Encoding, "keyvalues2_flat" ) ) && header.m_Version == "1";
	return SameWord( header.m_Encoding, "keyvalues2" );
}

static std::optional< int > BinaryVersion( const Header_t &header )
{
	if ( !SameWord( header.m_Encoding, "binary" ) || header.m_Version.size() != 1 )
		return std::nullopt;
	const int nVersion = header.m_Version[0] - '0';
	if ( header.m_bOldForm )
		return nVersion == 1 || nVersion == 2 ? std::optional( 0 ) : std::nullopt;
	return nVersion >= 0 && nVersion <= 5 ? std::optional( nVersion ) : std::nullopt;
}

static std::expected< FileTree_t, Problem_t > ReadFile( std::string_view file, const char *pszFile )
{
	const std::optional< Header_t > header = ReadHeader( file );
	if ( !header )
		return std::unexpected( "is not a DMX file" );
	if ( IsText( *header ) )
		return ReadText( file, header->m_nSize );
	if ( const std::optional< int > nVersion = BinaryVersion( *header ) )
		return ReadBinary( file, header->m_nSize, *nVersion, pszFile );
	return std::unexpected( std::format( "has the encoding {:.100?} in version {:.100?}, which is not supported", header->m_Encoding, header->m_Version ) );
}

static const char *NameForMessages( const char *pFileName )
{
	return pFileName ? pFileName : "<no file>";
}

static void WarnAboutFile( const char *pszFile, const Problem_t &problem )
{
	Warn( std::format( "DMX file \"{}\" {}", pszFile, problem ) );
}

// Null after a message
static CDmxElement *Load( CUtlBuffer &buf, const char *pszFile )
{
	const std::string_view file( static_cast< const char * >( std::as_const( buf ).Base() ) + buf.TellGet(), std::max( buf.TellMaxPut() - buf.TellGet(), 0 ) );
	const auto tree = ReadFile( file, pszFile );
	if ( !tree )
	{
		WarnAboutFile( pszFile, tree.error() );
		return nullptr;
	}
	// Callers may keep something of their own behind the tree
	buf.SeekGet( CUtlBuffer::SEEK_CURRENT, tree->m_nEnd );
	return tree->m_pRoot;
}

static std::optional< std::string > Write( CDmxElement *pRoot, bool bText, const char *pszFile )
{
	std::expected< std::string, Problem_t > file = std::unexpected( "cannot be written: there is no root element" );
	if ( pRoot )
		file = bText ? WriteText( pRoot, pszFile ) : WriteBinary( pRoot, pszFile );
	if ( file )
		return std::move( *file );
	WarnAboutFile( pszFile, file.error() );
	return std::nullopt;
}

bool UnserializeDMX( CUtlBuffer &buf, CDmxElement **ppRoot, const char *pFileName )
{
	WarnWithoutContext( "UnserializeDMX" );
	*ppRoot = Load( buf, NameForMessages( pFileName ) );
	return *ppRoot;
}

bool SerializeDMX( CUtlBuffer &buf, CDmxElement *pRoot, const char *pFileName )
{
	const char *pszFile = NameForMessages( pFileName );
	const std::optional< std::string > file = Write( pRoot, buf.IsText(), pszFile );
	if ( !file )
		return false;
	const int nStart = buf.TellPut();
	if ( file->size() <= k_nMaxFileSize - nStart )
	{
		// The buffer would never get past 1 GB by growing on its own
		buf.EnsureCapacity( nStart + file->size() );
		buf.Put( file->data(), file->size() );
	}
	if ( buf.TellPut() != nStart )
		return true;
	WarnAboutFile( pszFile, "does not fit into the buffer" );
	return false;
}

static std::string FullName( const char *pszFile, const char *pszPathId )
{
	char szDirectory[MAX_PATH];
	if ( pszPathId || V_IsAbsolutePath( pszFile ) || !g_pFullFileSystem->GetCurrentDirectory( szDirectory, sizeof( szDirectory ) ) )
		return pszFile;
	return std::format( "{}/{}", szDirectory, pszFile );
}

bool UnserializeDMX( const char *pFileName, const char *pPathID, bool, CDmxElement **ppRoot )
{
	WarnWithoutContext( "UnserializeDMX" );
	*ppRoot = nullptr;
	CUtlBuffer buf;
	if ( pFileName && g_pFullFileSystem && g_pFullFileSystem->ReadFile( FullName( pFileName, pPathID ).c_str(), pPathID, buf ) )
		*ppRoot = Load( buf, pFileName );
	else
		WarnAboutFile( NameForMessages( pFileName ), "cannot be opened" );
	return *ppRoot;
}

bool SerializeDMX( const char *pFileName, const char *pPathID, bool bTextMode, CDmxElement *pRoot )
{
	const std::optional< std::string > file = Write( pRoot, bTextMode, NameForMessages( pFileName ) );
	if ( !file )
		return false;
	// Never a text buffer, that would change the line ends on Windows
	CUtlBuffer buf( file->data(), file->size(), CUtlBuffer::READ_ONLY );
	if ( pFileName && g_pFullFileSystem && g_pFullFileSystem->WriteFile( FullName( pFileName, pPathID ).c_str(), pPathID, buf ) )
		return true;
	WarnAboutFile( NameForMessages( pFileName ), "cannot be written" );
	return false;
}
