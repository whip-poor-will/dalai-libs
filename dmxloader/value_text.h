// tfi 2026
#pragma once

#include "value.h"

#include <charconv>
#include <cmath>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>

inline constexpr std::string_view k_WhiteSpace = " \t\n\v\f\r";

// What may follow a backslash in a string, and what it stands for
inline constexpr std::string_view k_EscapeLetters = "ntvbrfa\\\"?'";
inline constexpr std::string_view k_EscapedCharacters = "\n\t\v\b\r\f\a\\\"?'";

// Groups of floats such as vectors
template < class T >
auto FloatsOf( T &value ) requires requires { value.Base(); }
{
	return std::span( value.Base(), sizeof( T ) / sizeof( float ) );
}

inline std::string_view SkipWhiteSpace( std::string_view text )
{
	return text.substr( std::min( text.find_first_not_of( k_WhiteSpace ), text.size() ) );
}

// Takes one number from the front. What does not fit becomes the nearest limit, or infinity
template < class T >
std::optional< T > TakeNumber( std::string_view &text )
{
	text = SkipWhiteSpace( text );
	if ( text.starts_with( '+' ) && !text.starts_with( "+-" ) )
		text.remove_prefix( 1 );
	T value {};
	const auto [pEnd, error] = std::from_chars( text.data(), text.data() + text.size(), value );
	if ( error == std::errc::invalid_argument )
		return std::nullopt;
	if ( error == std::errc::result_out_of_range )
	{
		if constexpr ( std::is_integral_v< T > )
			value = text.starts_with( '-' ) ? std::numeric_limits< T >::min() : std::numeric_limits< T >::max();
		else
			// from_chars does not tell too large from too small
			value = static_cast< T >( std::strtod( std::string( text.data(), pEnd ).c_str(), nullptr ) );
	}
	text.remove_prefix( pEnd - text.data() );
	return value;
}

template < class T >
struct ParsedValue_t
{
	T m_Value = DefaultValue< T >();
	// False if something was missing or wrong. What was read before that is in the value
	bool m_bComplete = false;
};

inline ParsedValue_t< CUtlBinaryBlock > ParseHex( std::string_view text )
{
	std::string bytes;
	for ( text = SkipWhiteSpace( text ); !text.empty(); text = SkipWhiteSpace( text.substr( 2 ) ) )
	{
		unsigned char nByte = 0;
		if ( text.size() < 2 || std::from_chars( text.data(), text.data() + 2, nByte, 16 ).ptr != text.data() + 2 )
			return {};
		bytes += static_cast< char >( nByte );
	}
	ParsedValue_t< CUtlBinaryBlock > parsed { .m_bComplete = true };
	parsed.m_Value.Set( bytes.data(), bytes.size() );
	return parsed;
}

// False if there are not enough, the rest of them stay as they were
template < class Number_t >
bool TakeNumbers( std::string_view &text, auto numbers )
{
	for ( auto &number : numbers )
	{
		const std::optional< Number_t > taken = TakeNumber< Number_t >( text );
		if ( !taken )
			return false;
		number = *taken;
	}
	return true;
}

// Strings are taken as they are. Elements have no text of their own
template < class T >
ParsedValue_t< T > ParseValue( const char *pszText )
{
	std::string_view text = pszText;
	ParsedValue_t< T > parsed;
	if constexpr ( std::is_same_v< T, CUtlString > )
		parsed = { CUtlString( pszText ), true };
	else if constexpr ( std::is_same_v< T, CUtlBinaryBlock > )
		parsed = ParseHex( text );
	else if constexpr ( std::is_same_v< T, bool > || std::is_same_v< T, int > )
		parsed.m_bComplete = TakeNumbers< int >( text, std::span( &parsed.m_Value, 1 ) );
	else if constexpr ( std::is_same_v< T, float > )
		parsed.m_bComplete = TakeNumbers< float >( text, std::span( &parsed.m_Value, 1 ) );
	else if constexpr ( std::is_same_v< T, Color > )
		parsed.m_bComplete = TakeNumbers< int >( text, std::span( &parsed.m_Value[0], 4 ) );
	else if constexpr ( std::is_same_v< T, DmeTime_t > )
	{
		const double flTicks = std::floor( TakeNumber< double >( text ).value_or( NAN ) * 10000 + 0.5 );
		if ( flTicks >= INT_MIN && flTicks <= INT_MAX )
			parsed = { DmeTime_t( static_cast< int >( flTicks ) ), true };
	}
	else if constexpr ( !std::is_same_v< T, CDmxElement * > )
		parsed.m_bComplete = TakeNumbers< float >( text, FloatsOf( parsed.m_Value ) );
	return parsed;
}

template < class T >
std::string FormatValue( const T &value )
{
	if constexpr ( std::is_same_v< T, CUtlString > )
		return value.Get();
	else if constexpr ( std::is_same_v< T, CUtlBinaryBlock > )
	{
		std::string text;
		for ( int i = 0; i < value.Length(); i++ )
			std::format_to( std::back_inserter( text ), "{:02x}", value[i] );
		return text;
	}
	else if constexpr ( std::is_same_v< T, bool > )
		return value ? "1" : "0";
	else if constexpr ( std::is_same_v< T, int > )
		return std::to_string( value );
	else if constexpr ( std::is_same_v< T, float > )
		return std::isnan( value ) ? "nan" : std::format( "{}", value );
	else if constexpr ( std::is_same_v< T, Color > )
		return std::format( "{} {} {} {}", value.r(), value.g(), value.b(), value.a() );
	else if constexpr ( std::is_same_v< T, DmeTime_t > )
		return std::format( "{:.4f}", value.GetTenthsOfMS() / 10000.0 );
	else if constexpr ( std::is_same_v< T, CDmxElement * > )
		return "";
	else
	{
		std::string text;
		for ( const float flPart : FloatsOf( value ) )
			text += ( text.empty() ? "" : " " ) + FormatValue( flPart );
		return text;
	}
}

// The first three groups have their low byte first
inline constexpr int k_IdByteOrder[] = { 3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15 };

inline bool IsBlank( std::string_view text )
{
	return SkipWhiteSpace( text ).empty();
}

inline std::optional< DmObjectId_t > ParseId( std::string_view text )
{
	text = SkipWhiteSpace( text );
	text = text.substr( 0, text.find_last_not_of( k_WhiteSpace ) + 1 );
	std::string digits( text );
	std::erase( digits, '-' );
	const CUtlBinaryBlock bytes = ParseHex( digits ).m_Value;
	DmObjectId_t id;
	if ( text.size() != 36 || text[8] != '-' || text[13] != '-' || text[18] != '-' || text[23] != '-' || bytes.Length() != sizeof( id ) )
		return std::nullopt;
	for ( int i = 0; i < 16; i++ )
		id.m_Value[k_IdByteOrder[i]] = bytes[i];
	return id;
}

inline std::string FormatId( const DmObjectId_t &id )
{
	std::string text;
	for ( int i = 0; i < 16; i++ )
	{
		if ( i == 4 || i == 6 || i == 8 || i == 10 )
			text += '-';
		std::format_to( std::back_inserter( text ), "{:02x}", id.m_Value[k_IdByteOrder[i]] );
	}
	return text;
}
