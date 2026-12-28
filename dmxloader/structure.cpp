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

static int ReadBits( const DmxElementUnpackStructure_t &field, const void *pField )
{
	uint32 nValue = 0;
	for ( int i = 0; i < field.m_nSize; i++ )
	{
		const int nBit = field.m_nBitOffset + i;
		nValue |= uint32( static_cast< const uint8 * >( pField )[nBit / 8] >> nBit % 8 & 1 ) << i;
	}
	const bool bSigned = field.m_BitfieldType == BITFIELD_TYPE_CHAR || field.m_BitfieldType == BITFIELD_TYPE_SHORT || field.m_BitfieldType == BITFIELD_TYPE_INT;
	const int nUnused = 32 - field.m_nSize;
	return bSigned ? int( nValue << nUnused ) >> nUnused : int( nValue );
}

static void WriteBits( const DmxElementUnpackStructure_t &field, void *pField, int nValue )
{
	for ( int i = 0; i < field.m_nSize; i++ )
	{
		const int nBit = field.m_nBitOffset + i;
		uint8 &nByte = static_cast< uint8 * >( pField )[nBit / 8];
		nByte = nByte & ~( 1 << nBit % 8 ) | ( nValue >> i & 1 ) << nBit % 8;
	}
}

template < class T >
static void CopyToField( const DmxElementUnpackStructure_t &field, void *pField, const T &value )
{
	if constexpr ( std::is_same_v< T, int > )
	{
		if ( field.m_nBitOffset >= 0 )
		{
			WriteBits( field, pField, value );
			if ( ReadBits( field, pField ) != value )
			{
				WarnOnce( std::format( "The value {} is too large for the field of attribute \"{}\"", value, field.m_pAttributeName ) );
				WriteBits( field, pField, 0 );
			}
			return;
		}
	}
	if constexpr ( std::is_same_v< T, CUtlString > )
	{
		if ( field.m_nSize == UTL_STRING_SIZE )
			*static_cast< CUtlString * >( pField ) = value;
		else
			CopyText( static_cast< char * >( pField ), field.m_nSize, value.Get() );
	}
	else if constexpr ( std::is_same_v< T, float > )
		std::fill_n( static_cast< float * >( pField ), field.m_nSize == sizeof( fltx4 ) ? 4 : 1, value );
	else
		std::memcpy( pField, static_cast< const void * >( &value ), std::clamp< int >( field.m_nSize, 0, sizeof( value ) ) );
}

template < class T >
static T CopyFromField( const DmxElementUnpackStructure_t &field, const void *pField )
{
	if constexpr ( std::is_same_v< T, int > )
	{
		if ( field.m_nBitOffset >= 0 )
			return ReadBits( field, pField );
	}
	if constexpr ( std::is_same_v< T, CUtlString > )
	{
		if ( field.m_nSize == UTL_STRING_SIZE )
			return *static_cast< const CUtlString * >( pField );
		const char *pszField = static_cast< const char * >( pField );
		// the constructor with a length doesn't copy on ASW
		return CUtlString( std::string( pszField, std::find( pszField, pszField + std::max( field.m_nSize, 0 ), 0 ) ).c_str() );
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
static void ForEachField( const DmxElementUnpackStructure_t *pFields, Callback callback, int nStart = 0 )
{
	for ( ; pFields->m_AttributeType != AT_UNKNOWN; pFields++ )
	{
		DmxElementUnpackStructure_t field = *pFields;
		field.m_nOffset += nStart;
		// Valve writes these as child elements and then can't read them
		if ( field.m_pSub )
			ForEachField( field.m_pSub, callback, field.m_nOffset );
		if ( !IsValueType( field.m_AttributeType ) )
			continue;
		WithValueType( field.m_AttributeType, [&]< class T >()
		{
			if constexpr ( !std::is_same_v< T, CUtlBinaryBlock > && !std::is_same_v< T, CDmxElement * > )
				callback.template operator()< T >( field );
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
