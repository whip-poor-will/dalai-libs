// tfi 2026
#include "file.h"
#include "memory.h"
#include "value.h"
#include "warning.h"

#include <algorithm>
#include <cstring>

struct TableString_t
{
	CUtlSymbolLarge m_Symbol;
	size_t m_nLength;
};

class CBinaryReader
{
public:
	CBinaryReader( std::string_view file, size_t nHeaderSize, int nVersion )
		: m_nFileSize( file.size() ), m_Rest( file.substr( nHeaderSize ) ), m_nVersion( nVersion ) {}

	std::expected< FileTree_t, Problem_t > Read();
	bool HasOutsideElements() const { return m_bOutsideElements; }

private:
	void Fail( Problem_t problem );
	bool Failed() const { return !m_Problem.empty(); }

	std::string_view TakeBytes( size_t nCount );
	std::string_view TakeText();
	int TakeCount( size_t nLeastBytes );
	template < class T >
	T Take();
	template < class T >
	T TakeValue( bool bInArray, bool bObjectId );

	TableString_t TakeTableString( bool bWide );
	CUtlSymbolLarge TakeName();
	CUtlString TakeSharedText();
	CDmxElement *TakeElement();

	void ReadStrings();
	void ReadElement();
	void ReadAttributes( CDmxElement *pElement );
	void ReadValue( CDmxAttribute *pAttribute );

	const size_t m_nFileSize;
	// Empty after an error, so reading on just gives zeros
	std::string_view m_Rest;
	const int m_nVersion;
	Problem_t m_Problem;
	CFileTree m_Tree;
	std::vector< TableString_t > m_Strings;
	size_t m_nCopiedBytes = 0;
	bool m_bOutsideElements = false;
};

void CBinaryReader::Fail( Problem_t problem )
{
	if ( !Failed() )
		m_Problem = std::move( problem );
	m_Rest = {};
}

std::string_view CBinaryReader::TakeBytes( size_t nCount )
{
	if ( nCount > m_Rest.size() )
	{
		Fail( "ends too early" );
		return {};
	}
	const std::string_view bytes = m_Rest.substr( 0, nCount );
	m_Rest.remove_prefix( nCount );
	return bytes;
}

std::string_view CBinaryReader::TakeText()
{
	const std::string_view text = TakeBytes( std::min( m_Rest.find( '\0' ), m_Rest.size() ) );
	TakeBytes( 1 );
	return text;
}

template < class T >
T CBinaryReader::Take()
{
	T value {};
	if ( const std::string_view bytes = TakeBytes( sizeof( T ) ); !bytes.empty() )
		std::memcpy( static_cast< void * >( &value ), bytes.data(), sizeof( T ) );
	return value;
}

int CBinaryReader::TakeCount( size_t nLeastBytes )
{
	const int nCount = Take< int >();
	if ( nCount >= 0 && nCount * nLeastBytes <= m_Rest.size() )
		return nCount;
	Fail( std::format( "is damaged: there cannot be {} of something in the rest of the file", nCount ) );
	return 0;
}

TableString_t CBinaryReader::TakeTableString( bool bWide )
{
	const size_t nIndex = bWide ? Take< uint32 >() : Take< uint16 >();
	if ( nIndex < m_Strings.size() )
		return m_Strings[nIndex];
	Fail( std::format( "is damaged: it uses string {} of {}", nIndex, m_Strings.size() ) );
	return { MakeSymbol( "" ), 0 };
}

// Of a type or an attribute
CUtlSymbolLarge CBinaryReader::TakeName()
{
	return m_nVersion < 2 ? MakeSymbol( TakeText() ) : TakeTableString( m_nVersion >= 5 ).m_Symbol;
}

// The name of an element or the value of a string
CUtlString CBinaryReader::TakeSharedText()
{
	if ( m_nVersion < 4 )
	{
		const std::string_view text = TakeText();
		return CUtlString( text.data(), text.size() );
	}
	const TableString_t text = TakeTableString( m_nVersion >= 5 );
	m_nCopiedBytes += text.m_nLength;
	if ( !TooManyCopies( m_nCopiedBytes, m_nFileSize ) )
		return CUtlString( text.m_Symbol.String(), text.m_nLength );
	Fail( "is damaged: it uses the same long strings too often" );
	return {};
}

CDmxElement *CBinaryReader::TakeElement()
{
	const int nIndex = Take< int >();
	if ( nIndex == -2 )
	{
		m_bOutsideElements = true;
		// The id of an element in another file
		TakeText();
	}
	if ( nIndex < 0 || Failed() )
		return nullptr;
	if ( static_cast< size_t >( nIndex ) < m_Tree.Elements().size() )
		return m_Tree.Elements()[nIndex];
	Fail( std::format( "is damaged: it uses element {} of {}", nIndex, m_Tree.Elements().size() ) );
	return nullptr;
}

template < class T >
T CBinaryReader::TakeValue( bool bInArray, bool bObjectId )
{
	if constexpr ( std::is_same_v< T, CDmxElement * > )
		return TakeElement();
	else if constexpr ( std::is_same_v< T, bool > )
		return Take< char >() != 0;
	else if constexpr ( std::is_same_v< T, CUtlString > )
	{
		if ( !bInArray )
			return TakeSharedText();
		const std::string_view text = TakeText();
		return CUtlString( text.data(), text.size() );
	}
	else if constexpr ( std::is_same_v< T, CUtlBinaryBlock > )
	{
		const std::string_view bytes = TakeBytes( bObjectId ? sizeof( DmObjectId_t ) : TakeCount( 1 ) );
		CUtlBinaryBlock block;
		block.Set( bytes.data(), bytes.size() );
		return block;
	}
	else
		return Take< T >();
}

void CBinaryReader::ReadStrings()
{
	const int nCount = m_nVersion >= 4 ? TakeCount( 1 ) : Take< uint16 >();
	for ( int i = 0; i < nCount && !Failed(); i++ )
	{
		const std::string_view text = TakeText();
		m_Strings.push_back( { MakeSymbol( text ), text.size() } );
	}
}

void CBinaryReader::ReadElement()
{
	CDmxElement *pElement = m_Tree.AddElement( TakeName() );
	m_Tree.AddAttribute( pElement, MakeSymbol( "name" ) )->SetValue( TakeSharedText() );
	CDmxSerializer::SetId( pElement, Take< DmObjectId_t >() );
}

void CBinaryReader::ReadAttributes( CDmxElement *pElement )
{
	// At least a name and a type
	const int nCount = TakeCount( 2 );
	for ( int i = 0; i < nCount && !Failed(); i++ )
	{
		const CUtlSymbolLarge name = TakeName();
		ReadValue( m_Tree.AddAttribute( pElement, name ) );
	}
}

template < class T >
static constexpr size_t LeastBytes()
{
	if ( std::is_same_v< T, CUtlString > )
		return 1;
	return std::is_same_v< T, CUtlBinaryBlock > || std::is_same_v< T, CDmxElement * > ? sizeof( int ) : sizeof( T );
}

void CBinaryReader::ReadValue( CDmxAttribute *pAttribute )
{
	const int nType = Take< unsigned char >();
	if ( nType >= AT_TYPE_COUNT )
		return Fail( std::format( "is damaged: attribute {:.100?} has the type number {}", pAttribute->GetName(), nType ) );
	if ( nType == AT_UNKNOWN )
		return pAttribute->SetValue( DmUnknownAttribute_t() );

	// type 7 used to be object ids and then they just reused it for times, suicide imminent
	const bool bObjectId = m_nVersion < 3 && ( nType == AT_TIME || nType == AT_TIME_ARRAY );
	const DmAttributeType_t type = static_cast< DmAttributeType_t >( bObjectId ? nType - AT_TIME + AT_VOID : nType );
	WithValueType( type, [&]< class T >()
	{
		if ( !IsArrayType( type ) )
			return pAttribute->SetValue( TakeValue< T >( false, bObjectId ) );
		const int nCount = TakeCount( bObjectId ? sizeof( DmObjectId_t ) : LeastBytes< T >() );
		CUtlVector< T > &values = pAttribute->GetArrayForEdit< T >();
		// Another attribute of the same name may have been here before
		values.RemoveAll();
		values.EnsureCapacity( nCount );
		for ( int i = 0; i < nCount && !Failed(); i++ )
			values.AddToTail( TakeValue< T >( true, bObjectId ) );
	} );
}

std::expected< FileTree_t, Problem_t > CBinaryReader::Read()
{
	// There may be anything in front of the first zero
	TakeText();
	if ( m_nVersion >= 2 )
		ReadStrings();
	// The smallest possible element has two empty names, an id and no attributes
	const int nElements = TakeCount( 2 + sizeof( DmObjectId_t ) + sizeof( int ) );
	for ( int i = 0; i < nElements && !Failed(); i++ )
		ReadElement();
	for ( CDmxElement *pElement : m_Tree.Elements() )
	{
		if ( !Failed() )
			ReadAttributes( pElement );
	}
	if ( !Failed() && !nElements )
		Fail( "contains no elements" );
	if ( Failed() )
		return std::unexpected( m_Problem );
	return FileTree_t { m_Tree.Finish(), m_nFileSize - m_Rest.size() };
}

std::expected< FileTree_t, Problem_t > ReadBinary( std::string_view file, size_t nHeaderSize, int nVersion, const char *pszFile )
{
	CBinaryReader reader( file, nHeaderSize, nVersion );
	const auto tree = reader.Read();
	if ( tree && reader.HasOutsideElements() )
		Warn( std::format( "DMX file \"{}\" refers to elements in other files, these are left out", pszFile ) );
	return tree;
}
