// tfi 2026
#include "element.h"
#include "memory.h"
#include "value_text.h"
#include "warning.h"

#include "mathlib/ssemath.h"

#include <algorithm>
#include <cstring>

// Text fields are plain characters in the structure
static void CopyText( char *pszField, int nSize, std::string_view text )
{
	if ( nSize > 0 )
		pszField[text.copy( pszField, nSize - 1 )] = 0;
}

template < class T >
static void CopyToField( const DmxElementUnpackStructure_t &field, void *pField, const T &value )
{
	if constexpr ( std::is_same_v< T, CUtlString > )
		CopyText( static_cast< char * >( pField ), field.m_nSize, value.Get() );
	else if constexpr ( std::is_same_v< T, float > )
		std::fill_n( static_cast< float * >( pField ), field.m_nSize == sizeof( fltx4 ) ? 4 : 1, value );
	else
		std::memcpy( pField, static_cast< const void * >( &value ), std::clamp< int >( field.m_nSize, 0, sizeof( value ) ) );
}

template < class T >
static T CopyFromField( const DmxElementUnpackStructure_t &field, const void *pField )
{
	if constexpr ( std::is_same_v< T, CUtlString > )
	{
		const char *pszField = static_cast< const char * >( pField );
		return CUtlString( pszField, std::find( pszField, pszField + std::max( field.m_nSize, 0 ), 0 ) - pszField );
	}
	else
	{
		T value = DefaultValue< T >();
		std::memcpy( static_cast< void * >( &value ), pField, std::clamp< int >( field.m_nSize, 0, sizeof( value ) ) );
		return value;
	}
}

// Calls it for every field that can be in a structure. Blocks, arrays and elements cannot
template < class Callback >
static void ForEachField( const DmxElementUnpackStructure_t *pFields, Callback callback )
{
	for ( ; pFields->m_AttributeType != AT_UNKNOWN; pFields++ )
	{
		if ( !IsValueType( pFields->m_AttributeType ) )
			continue;
		WithValueType( pFields->m_AttributeType, [&]< class T >()
		{
			if constexpr ( !std::is_same_v< T, CUtlBinaryBlock > && !std::is_same_v< T, CDmxElement * > )
				callback.template operator()< T >( *pFields );
		} );
	}
}

void CDmxElement::UnpackIntoStructure( void *pData, const DmxElementUnpackStructure_t *pUnpack ) const
{
	ForEachField( pUnpack, [&]< class T >( const DmxElementUnpackStructure_t &field )
	{
		void *pField = static_cast< std::byte * >( pData ) + field.m_nOffset;
		const CDmxAttribute *pAttribute = GetAttribute( field.m_pAttributeName );
		if ( !pAttribute )
		{
			if ( field.m_pDefaultString )
				CopyToField( field, pField, ParseValue< T >( field.m_pDefaultString ).m_Value );
		}
		else if ( pAttribute->GetType() == field.m_AttributeType )
			CopyToField( field, pField, pAttribute->GetValue< T >() );
		else
			WarnOnce( std::format( "Attribute \"{}\" has the type {} instead of {}", pAttribute->GetName(), pAttribute->GetTypeString(),
				CDmxAttribute::s_pAttributeTypeName[field.m_AttributeType] ) );
	} );
}

void CDmxElement::AddAttributesFromStructure( const void *pData, const DmxElementUnpackStructure_t *pUnpack )
{
	ForEachField( pUnpack, [&]< class T >( const DmxElementUnpackStructure_t &field )
	{
		if ( !HasAttribute( field.m_pAttributeName ) )
			AddAttribute( field.m_pAttributeName )->SetValue( CopyFromField< T >( field, static_cast< const std::byte * >( pData ) + field.m_nOffset ) );
	} );
}
