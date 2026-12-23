// tfi 2026
#include "file.h"
#include "file_output.h"
#include "value.h"
#include "warning.h"

#include <cstring>
#include <map>

// Old loaders refuse more
static constexpr size_t k_nMaxNamesInVersion2 = 32767;

class CBinaryWriter
{
public:
	explicit CBinaryWriter( CDmxElement *pRoot );

	std::expected< std::string, Problem_t > Write( const char *pszFile );

private:
	void AddString( const char *pszText );
	void CollectNames();
	void CollectValues();
	void ChooseVersion( const char *pszFile );

	template < class T >
	void Put( const T &value );
	void PutText( const char *pszText );
	void PutName( const char *pszName );
	void PutSharedText( const char *pszText );
	template < class T >
	void PutValue( const T &value, bool bInArray );
	void PutStrings();
	void PutAttributes( const CDmxElement *pElement );

	CFileOutput m_Out;
	const std::vector< CDmxElement * > m_Elements;
	std::map< const CDmxElement *, int > m_Indices;
	std::map< std::string_view, int > m_StringIndices;
	std::vector< const char * > m_Strings;
	bool m_bHasTimes = false;
	int m_nVersion = 2;
};

// The name of an element is not in its list of attributes
static bool IsElementName( const CDmxAttribute *pAttribute )
{
	return pAttribute->GetType() == AT_STRING && !std::strcmp( pAttribute->GetName(), "name" );
}

template < class Callback >
static void ForEachListedAttribute( const CDmxElement *pElement, Callback callback )
{
	for ( int i = 0; i < pElement->AttributeCount(); i++ )
	{
		if ( !IsElementName( pElement->GetAttribute( i ) ) )
			callback( pElement->GetAttribute( i ) );
	}
}

CBinaryWriter::CBinaryWriter( CDmxElement *pRoot ) : m_Elements( ReachableFrom( pRoot ) )
{
	for ( const CDmxElement *pElement : m_Elements )
		m_Indices.emplace( pElement, m_Indices.size() );
}

void CBinaryWriter::AddString( const char *pszText )
{
	if ( m_StringIndices.emplace( pszText, m_Strings.size() ).second )
		m_Strings.push_back( pszText );
}

void CBinaryWriter::CollectNames()
{
	for ( const CDmxElement *pElement : m_Elements )
	{
		AddString( pElement->GetTypeString() );
		ForEachListedAttribute( pElement, [&]( const CDmxAttribute *pAttribute )
		{
			AddString( pAttribute->GetName() );
			m_bHasTimes |= CDmxAttribute::ArrayAttributeBasicType( pAttribute->GetType() ) == AT_TIME;
		} );
	}
}

void CBinaryWriter::CollectValues()
{
	for ( const CDmxElement *pElement : m_Elements )
	{
		AddString( pElement->GetName() );
		ForEachListedAttribute( pElement, [&]( const CDmxAttribute *pAttribute )
		{
			if ( pAttribute->GetType() == AT_STRING )
				AddString( pAttribute->GetValueString() );
		} );
	}
}

void CBinaryWriter::ChooseVersion( const char *pszFile )
{
	const bool bTooManyNames = m_Strings.size() > k_nMaxNamesInVersion2;
	if ( !m_bHasTimes && !bTooManyNames )
		return;
	m_nVersion = 5;
	Warn( std::format( "DMX file \"{}\" is written in version 5, which older loaders cannot read, because it has {}", pszFile,
		m_bHasTimes ? "values of type time" : "too many different names" ) );
}

template < class T >
void CBinaryWriter::Put( const T &value )
{
	m_Out.Add( { reinterpret_cast< const char * >( &value ), sizeof( value ) } );
}

void CBinaryWriter::PutText( const char *pszText )
{
	m_Out.Add( { pszText, std::strlen( pszText ) + 1 } );
}

void CBinaryWriter::PutName( const char *pszName )
{
	const int nIndex = m_StringIndices.at( pszName );
	if ( m_nVersion >= 5 )
		Put( nIndex );
	else
		Put( static_cast< uint16 >( nIndex ) );
}

// The name of an element or the value of a string
void CBinaryWriter::PutSharedText( const char *pszText )
{
	if ( m_nVersion >= 5 )
		Put( m_StringIndices.at( pszText ) );
	else
		PutText( pszText );
}

template < class T >
void CBinaryWriter::PutValue( const T &value, bool bInArray )
{
	if constexpr ( std::is_same_v< T, CDmxElement * > )
		Put( value ? m_Indices.at( value ) : -1 );
	else if constexpr ( std::is_same_v< T, CUtlString > )
	{
		if ( bInArray )
			PutText( value );
		else
			PutSharedText( value );
	}
	else if constexpr ( std::is_same_v< T, CUtlBinaryBlock > )
	{
		Put( value.Length() );
		m_Out.Add( { static_cast< const char * >( value.Get() ), static_cast< size_t >( value.Length() ) } );
	}
	else
		Put( value );
}

void CBinaryWriter::PutStrings()
{
	if ( m_nVersion >= 5 )
		Put( static_cast< int >( m_Strings.size() ) );
	else
		Put( static_cast< uint16 >( m_Strings.size() ) );
	for ( const char *pszText : m_Strings )
		PutText( pszText );
}

void CBinaryWriter::PutAttributes( const CDmxElement *pElement )
{
	int nCount = 0;
	ForEachListedAttribute( pElement, [&]( const CDmxAttribute * ) { nCount++; } );
	Put( nCount );
	ForEachListedAttribute( pElement, [&]( const CDmxAttribute *pAttribute )
	{
		PutName( pAttribute->GetName() );
		Put( static_cast< unsigned char >( pAttribute->GetType() ) );
		WithValueType( pAttribute->GetType(), [&]< class T >()
		{
			if ( !IsArrayType( pAttribute->GetType() ) )
				return PutValue( pAttribute->GetValue< T >(), false );
			Put( pAttribute->GetArrayCount() );
			for ( const T &value : pAttribute->GetArray< T >() )
				PutValue( value, true );
		} );
	} );
}

std::expected< std::string, Problem_t > CBinaryWriter::Write( const char *pszFile )
{
	CollectNames();
	ChooseVersion( pszFile );
	if ( m_nVersion >= 5 )
		CollectValues();

	m_Out.Add( std::format( "<!-- dmx encoding binary {} format dmx 1 -->\n", m_nVersion ) );
	Put( '\0' );
	PutStrings();
	Put( static_cast< int >( m_Elements.size() ) );
	for ( const CDmxElement *pElement : m_Elements )
	{
		PutName( pElement->GetTypeString() );
		PutSharedText( pElement->GetName() );
		Put( pElement->GetId() );
	}
	for ( const CDmxElement *pElement : m_Elements )
		PutAttributes( pElement );
	return m_Out.Finish();
}

std::expected< std::string, Problem_t > WriteBinary( CDmxElement *pRoot, const char *pszFile )
{
	return CBinaryWriter( pRoot ).Write( pszFile );
}
