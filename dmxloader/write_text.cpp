// tfi 2026
#include "file.h"
#include "file_output.h"
#include "value_text.h"
#include "warning.h"

#include <array>
#include <set>

class CTextWriter
{
public:
	explicit CTextWriter( CDmxElement *pRoot );

	std::expected< std::string, Problem_t > Write( const char *pszFile );

private:
	void WriteAttribute( const CDmxAttribute *pAttribute );
	template < class T >
	std::string FormatItem( const T &value, bool bInArray ) const;

	CFileOutput m_Out;
	const std::vector< CDmxElement * > m_Elements;
	std::map< const CDmxElement *, std::string > m_Ids;
	const char *m_pszWithoutValue = nullptr;
	bool m_bHasTimes = false;
};

static std::string EscapedString( std::string_view text )
{
	std::string quoted = "\"";
	for ( const char ch : text )
	{
		const size_t nEscape = k_EscapedCharacters.find( ch );
		// These two are fine as they are
		if ( nEscape == std::string_view::npos || ch == '?' || ch == '\'' )
			quoted += ch;
		else
			( quoted += '\\' ) += k_EscapeLetters[nEscape];
	}
	return quoted + '"';
}

// References need an id that no other element has
CTextWriter::CTextWriter( CDmxElement *pRoot ) : m_Elements( ReachableFrom( pRoot ) )
{
	const std::string zero = FormatId( {} );
	std::set< std::string > used { zero };
	for ( const CDmxElement *pElement : m_Elements )
	{
		std::string id = FormatId( pElement->GetId() );
		while ( !used.insert( id ).second )
			id = FormatId( RandomId() );
		m_Ids.emplace( pElement, id );
	}
}

template < class T >
std::string CTextWriter::FormatItem( const T &value, bool bInArray ) const
{
	if constexpr ( std::is_same_v< T, CDmxElement * > )
		return ( bInArray ? "\"element\" " : "" ) + EscapedString( value ? m_Ids.at( value ) : "" );
	else
		return EscapedString( FormatValue( value ) );
}

void CTextWriter::WriteAttribute( const CDmxAttribute *pAttribute )
{
	if ( pAttribute->GetType() == AT_UNKNOWN )
	{
		m_pszWithoutValue = pAttribute->GetName();
		return;
	}
	m_Out.Add( std::format( "\t{} \"{}\" ", EscapedString( pAttribute->GetName() ), pAttribute->GetTypeString() ) );
	WithValueType( pAttribute->GetType(), [&]< class T >()
	{
		m_bHasTimes |= std::is_same_v< T, DmeTime_t >;
		if ( !IsArrayType( pAttribute->GetType() ) )
			return m_Out.Add( FormatItem( pAttribute->GetValue< T >(), false ) );
		const char *pszSeparator = "[ ";
		for ( const T &value : pAttribute->GetArray< T >() )
		{
			m_Out.Add( pszSeparator + FormatItem( value, true ) );
			pszSeparator = ", ";
		}
		m_Out.Add( pAttribute->GetArrayCount() ? " ]" : "[ ]" );
	} );
	m_Out.Add( "\n" );
}

std::expected< std::string, Problem_t > CTextWriter::Write( const char *pszFile )
{
	m_Out.Add( "<!-- dmx encoding keyvalues2 1 format dmx 1 -->\n" );
	// On top level any depth and any name of a type can be read
	for ( const CDmxElement *pElement : m_Elements )
	{
		m_Out.Add( std::format( "{}\n{{\n\t\"id\" \"elementid\" \"{}\"\n", EscapedString( pElement->GetTypeString() ), m_Ids.at( pElement ) ) );
		for ( int i = 0; i < pElement->AttributeCount() && !m_Out.IsFull(); i++ )
			WriteAttribute( pElement->GetAttribute( i ) );
		m_Out.Add( "}\n" );
	}
	if ( m_pszWithoutValue )
		Warn( std::format( "DMX file \"{}\" is written without attribute \"{}\", because it has no value", pszFile, m_pszWithoutValue ) );
	if ( m_bHasTimes )
		Warn( std::format( "DMX file \"{}\" has values of type time, which older loaders cannot read", pszFile ) );
	return m_Out.Finish();
}

std::expected< std::string, Problem_t > WriteText( CDmxElement *pRoot, const char *pszFile )
{
	return CTextWriter( pRoot ).Write( pszFile );
}
