// tfi 2026
#include "file.h"
#include "memory.h"
#include "value_text.h"

#include <algorithm>
#include <array>

struct Token_t
{
	// A quotation mark for strings, 0 at the end of the file, else the character itself
	char m_chKind;
	size_t m_nStart;
	std::string m_Text;

	bool IsString() const { return m_chKind == '"'; }
};

struct TextType_t
{
	DmAttributeType_t m_Type;
	// Object ids are read as binary blocks
	bool m_bObjectId;
};

// An element or an array that has not ended yet
struct Open_t
{
	CDmxElement *m_pElement;
	CDmxAttribute *m_pArray = nullptr;
	bool m_bObjectIds = false;
};

struct Reference_t
{
	CDmxAttribute *m_pAttribute;
	int m_nIndex;
	DmObjectId_t m_Id;
};

static std::string ForMessage( std::string_view text )
{
	return std::format( "{:.100?}", text );
}

static bool IsName( const Token_t &token, const char *pszName )
{
	return token.IsString() && !V_stricmp( token.m_Text.c_str(), pszName );
}

class CTextReader
{
public:
	CTextReader( std::string_view file, size_t nHeaderSize ) : m_File( file ), m_nPosition( nHeaderSize ) {}

	std::expected< FileTree_t, Problem_t > Read();

private:
	void Fail( const Token_t &token, const std::string &problem );
	void FailExpected( const Token_t &token, std::string_view expected );
	bool Failed() const { return !m_Problem.empty(); }

	void SkipToToken();
	Token_t Next();
	Token_t RestOfString( size_t nStart );

	CDmxElement *OpenElement( const std::string &type );
	void ReadTopLevel();
	void ReadAttribute( CDmxElement *pElement );
	void ReadArrayItem( const Open_t &array );
	void ReadOwnId( CDmxElement *pElement, const Token_t &value );
	void ReadValue( CDmxAttribute *pAttribute, TextType_t type, const Token_t &value );
	void ReadReference( CDmxAttribute *pAttribute, const Token_t &value );
	void ConnectReferences();

	const std::string_view m_File;
	// first problem moves this to the end of the file
	size_t m_nPosition;
	Problem_t m_Problem;
	CFileTree m_Tree;
	// Not recursive, a file can go as deep as it wants
	std::vector< Open_t > m_Open;
	std::vector< Reference_t > m_References;
};

void CTextReader::Fail( const Token_t &token, const std::string &problem )
{
	if ( !Failed() )
		m_Problem = std::format( "line {}: {}", 1 + std::ranges::count( m_File.substr( 0, token.m_nStart ), '\n' ), problem );
	m_nPosition = m_File.size();
}

void CTextReader::FailExpected( const Token_t &token, std::string_view expected )
{
	const std::string found = token.IsString() ? ForMessage( token.m_Text ) : token.m_chKind ? ForMessage( { &token.m_chKind, 1 } ) : "the end of the file";
	Fail( token, std::format( "{} expected, but there is {}", expected, found ) );
}

void CTextReader::SkipToToken()
{
	while ( true )
	{
		m_nPosition = std::min( m_File.find_first_not_of( k_WhiteSpace, m_nPosition ), m_File.size() );
		if ( !m_File.substr( m_nPosition ).starts_with( "//" ) )
			return;
		m_nPosition = std::min( m_File.find( '\n', m_nPosition ), m_File.size() );
	}
}

Token_t CTextReader::RestOfString( size_t nStart )
{
	Token_t token { '"', nStart, "" };
	while ( m_nPosition < m_File.size() )
	{
		const char ch = m_File[m_nPosition++];
		if ( ch == '"' )
			return token;
		if ( ch == 0 )
		{
			Fail( token, "a string contains a zero byte" );
			return token;
		}
		const size_t nEscape = ch == '\\' && m_nPosition < m_File.size() ? k_EscapeLetters.find( m_File[m_nPosition] ) : std::string_view::npos;
		if ( nEscape == std::string_view::npos )
			token.m_Text += ch;
		else
		{
			token.m_Text += k_EscapedCharacters[nEscape];
			m_nPosition++;
		}
	}
	Fail( token, "a string does not end" );
	return token;
}

Token_t CTextReader::Next()
{
	SkipToToken();
	const size_t nStart = m_nPosition;
	if ( nStart == m_File.size() )
		return { 0, nStart, "" };
	m_nPosition++;
	if ( m_File[nStart] == '"' )
		return RestOfString( nStart );
	return { m_File[nStart], nStart, "" };
}

static std::optional< TextType_t > FindType( const Token_t &name )
{
	if ( IsName( name, "elementid" ) )
		return TextType_t { AT_VOID, true };
	if ( IsName( name, "elementid_array" ) )
		return TextType_t { AT_VOID_ARRAY, true };
	for ( int i = AT_FIRST_VALUE_TYPE; i < AT_TYPE_COUNT; i++ )
	{
		if ( IsName( name, CDmxAttribute::s_pAttributeTypeName[i] ) )
			return TextType_t { static_cast< DmAttributeType_t >( i ), false };
	}
	return std::nullopt;
}

CDmxElement *CTextReader::OpenElement( const std::string &type )
{
	CDmxElement *pElement = m_Tree.AddElement( MakeSymbol( type ) );
	CDmxSerializer::SetId( pElement, RandomId() );
	m_Open.push_back( { pElement } );
	return pElement;
}

void CTextReader::ReadTopLevel()
{
	const Token_t type = Next();
	if ( !type.m_chKind )
		return;
	if ( !type.IsString() )
		return FailExpected( type, "the type of an element" );
	if ( const Token_t brace = Next(); brace.m_chKind != '{' )
		return FailExpected( brace, "{" );
	OpenElement( type.m_Text );
}

void CTextReader::ReadOwnId( CDmxElement *pElement, const Token_t &value )
{
	const auto id = IsBlank( value.m_Text ) ? RandomId() : ParseId( value.m_Text );
	if ( !id )
		return Fail( value, std::format( "{} is not an id", ForMessage( value.m_Text ) ) );
	CDmxSerializer::SetId( pElement, *id );
}

void CTextReader::ReadAttribute( CDmxElement *pElement )
{
	const Token_t name = Next();
	if ( name.m_chKind == '}' )
		return m_Open.pop_back();
	if ( !name.IsString() )
		return FailExpected( name, "an attribute or }" );
	const Token_t typeName = Next();
	if ( !typeName.IsString() )
		return FailExpected( typeName, std::format( "the type of attribute {}", ForMessage( name.m_Text ) ) );
	const Token_t value = Next();
	if ( value.IsString() && IsName( name, "id" ) && IsName( typeName, "elementid" ) )
		return ReadOwnId( pElement, value );

	CDmxAttribute *pAttribute = m_Tree.AddAttribute( pElement, MakeSymbol( name.m_Text ) );
	if ( pAttribute->GetType() != AT_UNKNOWN )
		return Fail( name, std::format( "attribute {} comes twice", ForMessage( name.m_Text ) ) );
	// Any type can be that of an element, also "int"
	if ( value.m_chKind == '{' )
		return pAttribute->SetValue( OpenElement( typeName.m_Text ) );
	const std::optional< TextType_t > type = FindType( typeName );
	if ( !type )
		return Fail( typeName, std::format( "attribute {} has the unknown type {}", ForMessage( name.m_Text ), ForMessage( typeName.m_Text ) ) );
	const char chExpected = IsArrayType( type->m_Type ) ? '[' : '"';
	if ( value.m_chKind != chExpected )
		return FailExpected( value, std::format( "{} of attribute {}", chExpected == '[' ? "[ and the values" : "the value", ForMessage( name.m_Text ) ) );
	if ( value.IsString() )
		return ReadValue( pAttribute, *type, value );
	WithValueType( type->m_Type, [&]< class T >() { pAttribute->GetArrayForEdit< T >(); } );
	m_Open.push_back( { pElement, pAttribute, type->m_bObjectId } );
}

void CTextReader::ReadArrayItem( const Open_t &array )
{
	CDmxAttribute *pArray = array.m_pArray;
	Token_t token = Next();
	if ( token.m_chKind == ']' )
		return m_Open.pop_back();
	if ( pArray->GetArrayCount() )
	{
		if ( token.m_chKind != ',' )
			return FailExpected( token, std::format( "a comma or ] in attribute {}", ForMessage( pArray->GetName() ) ) );
		token = Next();
	}
	if ( !token.IsString() )
		return FailExpected( token, std::format( "a value of attribute {}", ForMessage( pArray->GetName() ) ) );
	if ( pArray->GetType() != AT_ELEMENT_ARRAY )
		return ReadValue( pArray, { pArray->GetType(), array.m_bObjectIds }, token );

	const Token_t value = Next();
	if ( value.m_chKind == '{' )
		pArray->GetArrayForEdit< CDmxElement * >().AddToTail( OpenElement( token.m_Text ) );
	else if ( value.IsString() && IsName( token, "element" ) )
		ReadValue( pArray, { AT_ELEMENT_ARRAY, false }, value );
	else
		FailExpected( value, std::format( "an element of attribute {}", ForMessage( pArray->GetName() ) ) );
}

// The element may come later in the file, ConnectReferences sets it
void CTextReader::ReadReference( CDmxAttribute *pAttribute, const Token_t &value )
{
	if ( IsBlank( value.m_Text ) )
		return;
	const std::optional< DmObjectId_t > id = ParseId( value.m_Text );
	if ( !id )
		return Fail( value, std::format( "attribute {} refers to {}, which is not an id", ForMessage( pAttribute->GetName() ), ForMessage( value.m_Text ) ) );
	m_References.push_back( { pAttribute, std::max( pAttribute->GetArrayCount() - 1, 0 ), *id } );
}

static ParsedValue_t< CUtlBinaryBlock > ParseObjectId( std::string_view text )
{
	const std::optional< DmObjectId_t > id = IsBlank( text ) ? DmObjectId_t {} : ParseId( text );
	ParsedValue_t< CUtlBinaryBlock > parsed { .m_bComplete = id.has_value() };
	if ( id )
		parsed.m_Value.Set( id->m_Value, sizeof( id->m_Value ) );
	return parsed;
}

void CTextReader::ReadValue( CDmxAttribute *pAttribute, TextType_t type, const Token_t &value )
{
	WithValueType( type.m_Type, [&]< class T >()
	{
		ParsedValue_t< T > parsed = ParseValue< T >( value.m_Text.c_str() );
		if constexpr ( std::is_same_v< T, CUtlBinaryBlock > )
		{
			if ( type.m_bObjectId )
				parsed = ParseObjectId( value.m_Text );
		}
		constexpr bool bReference = std::is_same_v< T, CDmxElement * >;
		if ( !bReference && !parsed.m_bComplete )
			return Fail( value, std::format( "attribute {} cannot have the value {}", ForMessage( pAttribute->GetName() ), ForMessage( value.m_Text ) ) );
		if ( IsArrayType( type.m_Type ) )
			pAttribute->GetArrayForEdit< T >().AddToTail( parsed.m_Value );
		else
			pAttribute->SetValue( parsed.m_Value );
		if ( bReference )
			ReadReference( pAttribute, value );
	} );
}

using IdKey_t = std::array< unsigned char, sizeof( DmObjectId_t ) >;

void CTextReader::ConnectReferences()
{
	std::map< IdKey_t, CDmxElement * > elements;
	// Of several elements with one id the first stays
	for ( CDmxElement *pElement : m_Tree.Elements() )
		elements.emplace( std::to_array( pElement->GetId().m_Value ), pElement );
	for ( const Reference_t &reference : m_References )
	{
		const auto found = elements.find( std::to_array( reference.m_Id.m_Value ) );
		if ( found == elements.end() )
			continue;
		if ( reference.m_pAttribute->GetType() == AT_ELEMENT )
			reference.m_pAttribute->SetValue( found->second );
		else
			reference.m_pAttribute->GetArrayForEdit< CDmxElement * >()[reference.m_nIndex] = found->second;
	}
}

std::expected< FileTree_t, Problem_t > CTextReader::Read()
{
	do
	{
		ReadTopLevel();
		while ( !m_Open.empty() && !Failed() )
		{
			const Open_t open = m_Open.back();
			if ( open.m_pArray )
				ReadArrayItem( open );
			else
				ReadAttribute( open.m_pElement );
		}
		SkipToToken();
	} while ( m_nPosition < m_File.size() );

	if ( !Failed() && m_Tree.Elements().empty() )
		m_Problem = "contains no elements";
	if ( Failed() )
		return std::unexpected( m_Problem );
	ConnectReferences();
	return FileTree_t { m_Tree.Finish(), m_File.size() };
}

std::expected< FileTree_t, Problem_t > ReadText( std::string_view file, size_t nHeaderSize )
{
	return CTextReader( file, nHeaderSize ).Read();
}
