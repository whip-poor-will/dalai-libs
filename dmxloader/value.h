// tfi 2026
#pragma once

#include "dmxloader/dmxelement.h"

#include <meta>

// Every type of value that an attribute can have, in the order of DmAttributeType_t
inline constexpr std::meta::info k_ValueTypes[] = { ^^CDmxElement *, ^^int, ^^float, ^^bool, ^^CUtlString, ^^CUtlBinaryBlock, ^^DmeTime_t, ^^Color,
	^^Vector2D, ^^Vector, ^^Vector4D, ^^QAngle, ^^Quaternion, ^^VMatrix };
static_assert( std::size( k_ValueTypes ) == AT_FIRST_ARRAY_TYPE - AT_FIRST_VALUE_TYPE );

// Calls it with the C++ type of a value, or of the values in an array. Not at all for types without one
template < class Callback >
void WithValueType( DmAttributeType_t type, Callback callback )
{
	int nCandidate = AT_FIRST_VALUE_TYPE;
	template for ( constexpr auto candidate : k_ValueTypes )
	{
		if ( nCandidate++ == CDmxAttribute::ArrayAttributeBasicType( type ) )
			callback.template operator()< typename [: candidate :] >();
	}
}

template < class T >
T DefaultValue()
{
	T value {};
	// These two have nothing to set, and only attributes may ask the header about them
	if constexpr ( !std::is_same_v< T, CUtlString > && !std::is_same_v< T, CDmxElement * > )
		CDmAttributeInfo< T >::SetDefaultValue( value );
	return value;
}
