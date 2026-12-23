// tfi 2026
#include "element.h"
#include "memory.h"
#include "value_text.h"

const char *CDmxAttribute::s_pAttributeTypeName[AT_TYPE_COUNT] = {
	"unknown",
	"element", "int", "float", "bool", "string", "binary", "time", "color",
	"vector2", "vector3", "vector4", "qangle", "quaternion", "matrix",
	"element_array", "int_array", "float_array", "bool_array", "string_array", "binary_array", "time_array", "color_array",
	"vector2_array", "vector3_array", "vector4_array", "qangle_array", "quaternion_array", "matrix_array",
};

CDmxAttribute::CDmxAttribute( CUtlSymbolLarge attributeName ) : m_Type( AT_UNKNOWN ), m_Name( attributeName ), m_pData( nullptr )
{
}

CDmxAttribute::~CDmxAttribute()
{
	FreeDataMemory();
}

const char *CDmxAttribute::GetTypeString() const
{
	return s_pAttributeTypeName[m_Type];
}

const char *CDmxAttribute::GetName() const
{
	return m_Name.String();
}

// The attribute does not know its element, so two of the same name are possible here
void CDmxAttribute::SetName( const char *pName )
{
	m_Name = MakeSymbol( OrEmpty( pName ) );
}

void CDmxAttribute::AllocateDataMemory( DmAttributeType_t type )
{
	const int nOldSize = AttributeDataSize( m_Type );
	FreeDataMemory();
	if ( !m_pData || AttributeDataSize( type ) > nOldSize )
		m_pData = Allocate( AttributeDataSize( type ) );
	m_Type = type;
}

// Only destroys the value, the memory itself goes when the context ends
void CDmxAttribute::FreeDataMemory()
{
	WithValueType( m_Type, [&]< class T >()
	{
		if ( IsArrayType( m_Type ) )
			std::destroy_at( static_cast< CUtlVector< T > * >( m_pData ) );
		else
			std::destroy_at( static_cast< T * >( m_pData ) );
	} );
	m_Type = AT_UNKNOWN;
}

void CDmxAttribute::SetValue( const char *pString )
{
	SetValue( CUtlString( pString ) );
}

void CDmxAttribute::SetValue( char *pString )
{
	SetValue( CUtlString( pString ) );
}

void CDmxAttribute::SetValue( const void *pBuffer, size_t nLen )
{
	CUtlBinaryBlock value;
	value.Set( pBuffer, nLen );
	SetValue( value );
}

void CDmxAttribute::SetValue( const CDmxAttribute *pAttribute )
{
	if ( pAttribute == this )
		return;
	if ( pAttribute->m_Type == AT_UNKNOWN )
		return SetValue( DmUnknownAttribute_t() );
	WithValueType( pAttribute->m_Type, [&]< class T >()
	{
		if ( IsArrayType( pAttribute->m_Type ) )
			GetArrayForEdit< T >() = pAttribute->GetArray< T >();
		else
			SetValue( pAttribute->GetValue< T >() );
	} );
}

void CDmxAttribute::SetToDefaultValue()
{
	WithValueType( m_Type, [&]< class T >()
	{
		if ( IsArrayType( m_Type ) )
			GetArrayForEdit< T >().RemoveAll();
		else
			SetValue( DefaultValue< T >() );
	} );
}

void CDmxAttribute::SetValueFromString( const char *pValue )
{
	if ( IsArrayType( m_Type ) )
		return SetToDefaultValue();
	WithValueType( m_Type, [&]< class T >() { SetValue( ParseValue< T >( OrEmpty( pValue ) ).m_Value ); } );
}

const char *CDmxAttribute::GetValueAsString( char *pBuffer, size_t nBufLen ) const
{
	std::string text;
	WithValueType( m_Type, [&]< class T >()
	{
		if ( !IsArrayType( m_Type ) )
			text = FormatValue( GetValue< T >() );
		for ( const T &value : GetArray< T >() )
			text += ( &value == GetArray< T >().Base() ? "" : "\n" ) + FormatValue( value );
	} );
	if ( nBufLen )
		pBuffer[text.copy( pBuffer, nBufLen - 1 )] = 0;
	return pBuffer;
}

int CDmxAttribute::GetArrayCount() const
{
	int nCount = 0;
	WithValueType( m_Type, [&]< class T >() { nCount = GetArray< T >().Count(); } );
	return nCount;
}

int CDmxAttribute::AttributeDataSize( DmAttributeType_t type )
{
	int nSize = 0;
	WithValueType( type, [&]< class T >() { nSize = IsArrayType( type ) ? sizeof( CUtlVector< T > ) : sizeof( T ); } );
	return nSize;
}

DmAttributeType_t CDmxAttribute::ArrayAttributeBasicType( DmAttributeType_t type )
{
	return IsArrayType( type ) ? ArrayTypeToValueType( type ) : type;
}
