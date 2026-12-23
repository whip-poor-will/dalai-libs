// tfi 2026
#include "tier1/timeutils.h"

#include <cmath>
#include <limits>

template < class T >
static int LimitToInt( T flValue )
{
	if ( std::isnan( flValue ) )
		return 0;
	// INT_MAX itself is not a float
	if ( flValue >= -static_cast< T >( INT_MIN ) )
		return INT_MAX;
	return flValue <= static_cast< T >( INT_MIN ) ? INT_MIN : static_cast< int >( flValue );
}

int DmeTime_t::RoundSecondsToTMS( float sec )
{
	return LimitToInt( std::floor( 10000.0f * sec + 0.5f ) );
}

int DmeTime_t::RoundSecondsToTMS( double sec )
{
	return LimitToInt( std::floor( 10000.0 * sec + 0.5 ) );
}

DmeTime_t DmeTime_t::operator*=( float f )
{
	m_tms = LimitToInt( std::floor( m_tms * f + 0.5f ) );
	return *this;
}

DmeTime_t DmeTime_t::operator/=( float f )
{
	m_tms = LimitToInt( std::floor( m_tms / f + 0.5f ) );
	return *this;
}
