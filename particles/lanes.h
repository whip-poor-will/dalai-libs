// tfi 2026
#pragma once

#include "param.h"

#include <array>
#include <bit>
#include <cstring>
#include <inplace_vector>
#include <numbers>
#include <ranges>
#include <simd>
#include <source_location>

template < int N >
struct Attribute_t
{
};

namespace attributes
{
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_XYZ > XYZ;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_LIFE_DURATION > LIFE_DURATION;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_PREV_XYZ > PREV_XYZ;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_RADIUS > RADIUS;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_ROTATION > ROTATION;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_ROTATION_SPEED > ROTATION_SPEED;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_TINT_RGB > TINT_RGB;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_ALPHA > ALPHA;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_CREATION_TIME > CREATION_TIME;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_SEQUENCE_NUMBER > SEQUENCE_NUMBER;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_TRAIL_LENGTH > TRAIL_LENGTH;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_PARTICLE_ID > PARTICLE_ID;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_YAW > YAW;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_SEQUENCE_NUMBER1 > SEQUENCE_NUMBER1;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_HITBOX_INDEX > HITBOX_INDEX;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_HITBOX_RELATIVE_XYZ > HITBOX_RELATIVE_XYZ;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_ALPHA2 > ALPHA2;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_TRACE_P0 > TRACE_P0;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_TRACE_P1 > TRACE_P1;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_TRACE_HIT_T > TRACE_HIT_T;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_TRACE_HIT_NORMAL > TRACE_HIT_NORMAL;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_NORMAL > NORMAL;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_GLOW_RGB > GLOW_RGB;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_GLOW_ALPHA > GLOW_ALPHA;
	constexpr Attribute_t< PARTICLE_ATTRIBUTE_CONTROL_POINT_INDEX > CONTROL_POINT_INDEX;
}

struct AttributeSet_t
{
	uint32 m_nMask = 0;

	AttributeSet_t() = default;
	template < int... N >
	consteval AttributeSet_t( Attribute_t< N >... ) : m_nMask( ( ( 1u << N ) | ... ) ) {}
	consteval bool Has( int nAttribute ) const { return m_nMask >> nAttribute & 1; }
};

// An operator can only touch what it declares here
struct Writes_t : AttributeSet_t { using AttributeSet_t::AttributeSet_t; };
struct Reads_t : AttributeSet_t { using AttributeSet_t::AttributeSet_t; };
struct ReadsInitial_t : AttributeSet_t { using AttributeSet_t::AttributeSet_t; };

struct Access_t
{
	Writes_t m_Writes;
	Reads_t m_Reads;
	ReadsInitial_t m_ReadsInitial;
};

consteval Access_t AccessOf( std::meta::info op )
{
	return { FindAnnotation< Writes_t >( op ).value_or( Writes_t {} ), FindAnnotation< Reads_t >( op ).value_or( Reads_t {} ),
		FindAnnotation< ReadsInitial_t >( op ).value_or( ReadsInitial_t {} ) };
}

using Float4 = std::simd::vec< float, 4 >;
using Mask4 = Float4::mask_type;
using Int4 = std::simd::vec< int, 4 >;
using UInt4 = std::simd::vec< uint32, 4 >;

// bodge, remove when available in std::simd
#include <experimental/simd>
using OldFloat4 = std::experimental::simd< float, std::experimental::simd_abi::deduce_t< float, 4 > >;
inline OldFloat4 ToOld( Float4 fl ) { return OldFloat4( fltx4( fl ) ); }
inline Float4 ToNew( OldFloat4 fl ) { return Float4( fltx4( fl ) ); }

[[gnu::always_inline]] inline Float4 Abs( Float4 fl ) { return ToNew( abs( ToOld( fl ) ) ); }
inline Float4 Sqrt( Float4 fl ) { return ToNew( sqrt( ToOld( fl ) ) ); }
inline Float4 Pow( Float4 fl, Float4 flExponent ) { return ToNew( pow( ToOld( fl ), ToOld( flExponent ) ) ); }
inline Float4 Round( Float4 fl ) { return ToNew( round( ToOld( fl ) ) ); }
inline Float4 Trunc( Float4 fl ) { return ToNew( trunc( ToOld( fl ) ) ); }
inline Float4 Sin( Float4 fl ) { return ToNew( sin( ToOld( fl ) ) ); }
inline Float4 Cos( Float4 fl ) { return ToNew( cos( ToOld( fl ) ) ); }
inline Float4 Atan2( Float4 y, Float4 x ) { return ToNew( atan2( ToOld( y ), ToOld( x ) ) ); }
inline Float4 Pow( Float4 fl, float flExponent ) { return flExponent == 1 ? fl : Pow( fl, Float4( flExponent ) ); }

// NaN becomes 0
[[gnu::always_inline]] inline Float4 Clamp01( Float4 fl ) { return std::simd::select( fl > 0.0f, std::simd::min( fl, Float4( 1.0f ) ), Float4( 0.0f ) ); }
[[gnu::always_inline]] inline Float4 Lerp( const auto &a, const auto &b, Float4 t )
	requires std::convertible_to< decltype( a ), Float4 > { return a + ( b - a ) * t; }

// Approximation of sin( pi * x ), error is about 0.001
inline Float4 SinPi( Float4 fl )
{
	const Float4 flTurn = fl - 2.0f * Round( fl * 0.5f );
	const Float4 flCurve = 4.0f * flTurn * ( 1.0f - Abs( flTurn ) );
	return flCurve * ( 0.775f + 0.225f * Abs( flCurve ) );
}

// Caps huge values, NaN becomes 0
constexpr float k_flFarAway = 1e8f;
[[gnu::always_inline]] inline Float4 LimitHuge( Float4 fl )
{
	return std::simd::select( Abs( fl ) < k_flFarAway, fl,
		std::simd::select( fl > 0.0f, Float4( k_flFarAway ),
		std::simd::select( fl < 0.0f, Float4( -k_flFarAway ), Float4( 0.0f ) ) ) );
}

[[gnu::always_inline]] inline Float4 Fraction( Float4 fl, Float4 flStart, Float4 flEnd )
{
	return std::simd::select( flStart == flEnd,
		std::simd::select( fl >= flEnd, Float4( 1.0f ), Float4( 0.0f ) ),
		Clamp01( ( fl - flStart ) / ( flEnd - flStart ) ) );
}

[[gnu::always_inline]] inline Float4 Fraction( Float4 fl, float flStart, float flEnd )
{
	return flStart == flEnd ? std::simd::select( fl >= flEnd, Float4( 1.0f ), Float4( 0.0f ) ) : Clamp01( ( fl - flStart ) * ( 1 / ( flEnd - flStart ) ) );
}

[[gnu::always_inline]] inline Float4 Ease( Float4 t ) { return t * t * ( 3.0f - 2.0f * t ); }

// Schlicks curve where a half is a straight line
[[gnu::always_inline]] inline Float4 Bias( Float4 t, float flBias )
{
	if ( flBias == 0.5f )
		return t;
	if ( flBias >= 1 )
		return 1.0f;
	const float flCurve = 1 / ( flBias > 0 ? flBias : 0.5f ) - 2;
	return t / ( flCurve * ( 1.0f - t ) + 1.0f );
}

struct Float4x3
{
	Float4 x, y, z;

	Float4x3() = default;
	Float4x3( Float4 x_, Float4 y_, Float4 z_ ) : x( x_ ), y( y_ ), z( z_ ) {}
	Float4x3( const Vector &v ) : x( v.x ), y( v.y ), z( v.z ) {}
	explicit Float4x3( auto perLane ) requires requires { { perLane( 0 ) } -> std::convertible_to< Vector >; }
	{
		const Vector lanes[] = { perLane( 0 ), perLane( 1 ), perLane( 2 ), perLane( 3 ) };
		x = Float4( [&]( int i ) { return lanes[i].x; } );
		y = Float4( [&]( int i ) { return lanes[i].y; } );
		z = Float4( [&]( int i ) { return lanes[i].z; } );
	}

	Vector Lane( int i ) const { return Vector( x[i], y[i], z[i] ); }
	Float4 Length() const { return Sqrt( x * x + y * y + z * z ); }
	Float4x3 Normalized() const { return *this * std::simd::select( Length() > 0.0f, 1.0f / Length(), Float4( 0.0f ) ); }

	Float4x3 &operator+=( const Float4x3 &v ) { return *this = *this + v; }

	friend Float4x3 operator+( const Float4x3 &a, const Float4x3 &b ) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
	friend Float4x3 operator-( const Float4x3 &a, const Float4x3 &b ) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	friend Float4x3 operator*( const Float4x3 &a, Float4 fl ) { return { a.x * fl, a.y * fl, a.z * fl }; }
	friend Float4x3 operator*( const Float4x3 &a, const Float4x3 &b ) { return { a.x * b.x, a.y * b.y, a.z * b.z }; }
};
static_assert( sizeof( Float4x3 ) == sizeof( FourVectors ) );

inline Float4 Dot( const Float4x3 &a, const Float4x3 &b ) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Float4x3 Cross( const Float4x3 &a, const Float4x3 &b ) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
[[gnu::always_inline]] inline Float4x3 Lerp( const Float4x3 &a, const Float4x3 &b, Float4 t ) { return a + ( b - a ) * t; }
inline Float4x3 Lerp( const Vector &a, const Vector &b, Float4 t ) { return Lerp( Float4x3( a ), Float4x3( b ), t ); }

[[gnu::always_inline]] inline Float4 Select( Mask4 mask, Float4 a, Float4 b ) { return std::simd::select( mask, a, b ); }
[[gnu::always_inline]] inline Float4x3 Select( Mask4 mask, const Float4x3 &a, const Float4x3 &b )
{
	return { std::simd::select( mask, a.x, b.x ), std::simd::select( mask, a.y, b.y ), std::simd::select( mask, a.z, b.z ) };
}

inline Float4x3 ForEachAxis( auto function, const auto &...args )
{
	return { function( args.x... ), function( args.y... ), function( args.z... ) };
}

// Turns around a unit axis by an angle in radians
inline Float4x3 RotateAbout( const Float4x3 &v, const Float4x3 &vecAxis, Float4 flAngle )
{
	const Float4 flCos = Cos( flAngle );
	return v * flCos + Cross( vecAxis, v ) * Sin( flAngle ) + vecAxis * ( Dot( vecAxis, v ) * ( 1.0f - flCos ) );
}
static_assert( alignof( fltx4 ) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__ );

constexpr bool IsVectorAttribute( int nAttribute )
{
	return ATTRIBUTES_WHICH_ARE_VEC3S_MASK >> nAttribute & 1;
}

constexpr bool IsIntAttribute( int nAttribute )
{
	return ATTRIBUTES_WHICH_ARE_INTS >> nAttribute & 1;
}

template < int N >
using LaneType_t = std::conditional_t< IsVectorAttribute( N ), Float4x3, std::conditional_t< IsIntAttribute( N ), Int4, Float4 > >;

template < class Field_t >
using FieldLanes_t = std::conditional_t< Field_t::k_bVector, Float4x3, Float4 >;

constexpr float k_flRadiansPerDegree = DEG2RAD( 1.0f );

// Hash without collisions
template < class T >
constexpr T Mix( T n )
{
	n = ( n ^ n >> 16 ) * 0x7FEB352Du;
	n = ( n ^ n >> 15 ) * 0x846CA68Bu;
	return n ^ n >> 16;
}

// rounding can land one past the end
constexpr Int4 PickWhole( Float4 flUnit, int nFirst, int nLast )
{
	const int nCount = nLast - nFirst + 1;
	return nFirst + std::simd::min( static_cast< Int4 >( flUnit * float( nCount ) ), Int4( nCount - 1 ) );
}

// Four particles side by side
template < Access_t access >
class CLanes
{
public:
	CLanes( CParticleCollection *pParticles, uint32 nStream, int nGroup ) : m_pParticles( pParticles ), m_nStream( nStream ), m_nFirst( 4 * nGroup ) {}

	template < int N > requires ( access.m_Writes.Has( N ) )
	LaneType_t< N > &operator[]( Attribute_t< N > ) const { return *Current< LaneType_t< N > >( N ); }

	template < int N > requires ( !access.m_Writes.Has( N ) && access.m_Reads.Has( N ) )
	const LaneType_t< N > &operator[]( Attribute_t< N > ) const { return *Current< LaneType_t< N > >( N ); }

	template < int N >
	void operator[]( Attribute_t< N > ) const = delete( "Declare this attribute with Reads_t or Writes_t" );

	template < class Field_t > requires ( Field_t::k_bWritten )
	void Set( Field_t field, const FieldLanes_t< Field_t > &value, Mask4 changed = Mask4( true ) ) const
	{
		const auto old = ( *this )[field];
		const auto current = Select( changed, Limited( field, value ), old );
		Store( field, current );
		if constexpr ( Field_t::k_bVector )
		{
			if ( field.MovesPrevious() )
			{
				Float4x3 &vecPrevious = *Current< Float4x3 >( PARTICLE_ATTRIBUTE_PREV_XYZ );
				vecPrevious = Field_t::k_bStandStill ? Select( changed, current, vecPrevious ) : vecPrevious + ( current - old );
			}
		}
	}

	template < class Field_t > requires ( Field_t::k_bWritten )
	void Add( Field_t field, const FieldLanes_t< Field_t > &amount, Mask4 changed = Mask4( true ) ) const
	{
		auto sum = ( *this )[field] + amount;
		if constexpr ( !Field_t::k_bVector )
			sum = field.Mask() & PARTICLE_ATTRIBUTE_TRAIL_LENGTH_MASK ? std::simd::max( sum, Float4( 0.0f ) ) : sum;
		Set( field, sum, changed );
	}

	// Leaves PREV_XYZ alone, which adds velocity
	template < class Field_t > requires ( Field_t::k_bWritten && Field_t::k_bVector )
	void Place( Field_t field, const Float4x3 &vecValue, Mask4 changed ) const
	{
		Store( field, Select( changed, Limited( field, vecValue ), ( *this )[field] ) );
	}

	template < int nAccess >
	Float4 AsFloat( ScalarField_t< nAccess > field ) const
	{
		return IsIntAttribute( field.m_nValue ) ? static_cast< Float4 >( *Current< Int4 >( field.m_nValue ) ) : ( *this )[field];
	}

	// Moves without changing velocity
	void Shift( const Float4x3 &vecOffset ) const
		requires ( access.m_Writes.Has( PARTICLE_ATTRIBUTE_XYZ ) && access.m_Writes.Has( PARTICLE_ATTRIBUTE_PREV_XYZ ) )
	{
		( *this )[attributes::XYZ] += vecOffset;
		( *this )[attributes::PREV_XYZ] += vecOffset;
	}

	int Index( int nLane ) const { return m_nFirst + nLane; }
	Int4 Indices() const { return m_nFirst + Int4( std::identity {} ); }
	Mask4 Live() const { return Indices() < m_pParticles->m_nActiveParticles; }

	void Kill( Mask4 dead ) const
	{
		const Mask4 killed = dead && Live();
		if ( std::simd::none_of( killed ) )
			return;
		for ( int i = 0; i < 4; i++ )
		{
			if ( killed[i] )
				m_pParticles->KillParticle( Index( i ) );
		}
	}

	template < int nAccess, bool bVector >
	auto operator[]( Field_t< nAccess, bVector > field ) const { return Load( field, *Current< Float4x3 >( field.m_nValue ) ); }

	template < int N > requires ( access.m_ReadsInitial.Has( N ) )
	const LaneType_t< N > &Initial( Attribute_t< N > ) const { return *First< LaneType_t< N > >( N ); }

	template < int N >
	void Initial( Attribute_t< N > ) const = delete( "Declare this attribute with ReadsInitial_t" );

	template < class Field_t > requires ( Field_t::k_bInitial )
	auto Initial( Field_t field ) const { return Load( field, *First< Float4x3 >( field.m_nValue ) ); }

	template < class Field_t > requires ( !Field_t::k_bInitial )
	void Initial( Field_t ) const = delete( "Give this field FIELD_INITIAL" );

	// Seeded by the calling line, helpers need to pass theirs on
	Float4 Random( float flMin, float flMax, std::source_location where = std::source_location::current() ) const
		requires ( access.m_Reads.Has( PARTICLE_ATTRIBUTE_PARTICLE_ID ) )
	{
		return flMin == flMax ? Float4( flMin ) : flMin + Unit( where, 0 ) * ( flMax - flMin );
	}

	Float4 Random( float flMin, float flMax, float flExponent, std::source_location where = std::source_location::current() ) const
		requires ( access.m_Reads.Has( PARTICLE_ATTRIBUTE_PARTICLE_ID ) )
	{
		return flMin == flMax ? Float4( flMin ) : flMin + Pow( Unit( where, 0 ), std::max( flExponent, 0.0f ) ) * ( flMax - flMin );
	}

	Int4 RandomInt( int nFirst, int nLast, std::source_location where = std::source_location::current() ) const
		requires ( access.m_Reads.Has( PARTICLE_ATTRIBUTE_PARTICLE_ID ) )
		pre( nFirst <= nLast )
	{
		return PickWhole( Unit( where, 0 ), nFirst, nLast );
	}

	Float4x3 Random( const Vector &vecMin, const Vector &vecMax, std::source_location where = std::source_location::current() ) const
		requires ( access.m_Reads.Has( PARTICLE_ATTRIBUTE_PARTICLE_ID ) )
	{
		if ( vecMin == vecMax )
			return vecMin;
		const Vector vecRange = vecMax - vecMin;
		return Float4x3( vecMin ) + Float4x3( Unit( where, 0 ) * vecRange.x, Unit( where, 1 ) * vecRange.y, Unit( where, 2 ) * vecRange.z );
	}

	Float4x3 RandomDirection( std::source_location where = std::source_location::current() ) const
		requires ( access.m_Reads.Has( PARTICLE_ATTRIBUTE_PARTICLE_ID ) )
	{
		const Float4 flUp = Unit( where, 0 ) * 2.0f - 1.0f;
		const Float4 flAround = Unit( where, 1 ) * ( 2 * std::numbers::pi_v< float > );
		const Float4 flAcross = Sqrt( 1.0f - flUp * flUp );
		return { flAcross * Cos( flAround ), flAcross * Sin( flAround ), flUp };
	}

	CLanes Redraw( uint32 nTry ) const
	{
		CLanes lanes = *this;
		lanes.m_nStream = Mix( m_nStream ^ nTry );
		return lanes;
	}

	void Random( auto... ) const
		requires ( !access.m_Reads.Has( PARTICLE_ATTRIBUTE_PARTICLE_ID ) ) = delete( "Declare PARTICLE_ID with Reads_t to use random numbers" );

protected:
	template < class T >
	T *Current( int nAttribute ) const
	{
		return reinterpret_cast< T * >( const_cast< float * >( m_pParticles->GetFloatAttributePtr( nAttribute, m_nFirst ) ) );
	}
	template < class T >
	const T *First( int nAttribute ) const { return reinterpret_cast< const T * >( m_pParticles->GetInitialFloatAttributePtr( nAttribute, m_nFirst ) ); }

	Float4 Unit( const std::source_location &where, uint32 nComponent ) const
	{
		const uint32 nStream = Mix( Mix( where.line() << 16 | where.column() << 2 | nComponent ) ^ m_nStream );
		const UInt4 nHash = Mix( *Current< UInt4 >( PARTICLE_ATTRIBUTE_PARTICLE_ID ) ^ nStream );
		return static_cast< Float4 >( static_cast< Int4 >( nHash >> 8 ) ) * 0x1p-24f;
	}

	// a plain number gets the x of the vector
	template < class Field_t >
	static FieldLanes_t< Field_t > Load( Field_t field, const Float4x3 &stored )
	{
		if constexpr ( Field_t::k_bVector )
			return field.HoldsVector() ? stored : Float4x3( stored.x, 0.0f, 0.0f );
		else
			return stored.x;
	}

	template < class Field_t >
	void Store( Field_t field, const FieldLanes_t< Field_t > &value ) const
	{
		if constexpr ( Field_t::k_bVector )
		{
			if ( field.HoldsVector() )
				*Current< Float4x3 >( field.m_nValue ) = value;
			else
				*Current< Float4 >( field.m_nValue ) = value.x;
		}
		else
			*Current< Float4 >( field.m_nValue ) = value;
	}

	static Float4 Limited( auto field, Float4 fl ) { return field.IsZeroToOne() ? Clamp01( fl ) : LimitHuge( fl ); }
	static Float4x3 Limited( auto field, const Float4x3 &v ) { return ForEachAxis( [=]( Float4 fl ) { return Limited( field, fl ); }, v ); }

	CParticleCollection *m_pParticles;
	uint32 m_nStream;
	int m_nFirst;
};

void ForEachAttribute( uint32 nMask, auto callback )
{
	for ( ; nMask; nMask &= nMask - 1 )
		callback( std::countr_zero( nMask ) );
}

using GroupBackup_t = std::array< Float4x3, MAX_PARTICLE_ATTRIBUTES >;

// Restores older particles that share a group with new ones
template < Access_t access >
class CNewLanes : public CLanes< access >
{
public:
	CNewLanes( CParticleCollection *pParticles, uint32 nStream, int nGroup, int nFirstNew, int nEndNew, uint32 nWritten, uint32 nUnset, GroupBackup_t &backup )
		: CLanes< access >( pParticles, nStream, nGroup ), m_nFirstNew( nFirstNew ), m_nEndNew( nEndNew ), m_nLocked( nWritten & k_nOnlyIfUnset & ~nUnset ),
		m_nKept( 4 * nGroup < nFirstNew ? nWritten : m_nLocked ), m_Backup( backup )
	{
		ForEachKept( []( Float4 &current, Float4 &kept, bool ) { kept = current; } );
	}

	CNewLanes( const CNewLanes & ) = delete;

	~CNewLanes()
	{
		ForEachKept( [isNew = Live()]( Float4 &current, Float4 &kept, bool bLocked ) { current = Select( isNew && Mask4( !bLocked ), current, kept ); } );
	}

	Mask4 Live() const { return this->Indices() >= m_nFirstNew && this->Indices() < m_nEndNew; }
	int BatchSize() const { return m_nEndNew - m_nFirstNew; }
	int Order( int nLane ) const { return this->Index( nLane ) - m_nFirstNew; }

	void Copy( int nLane, int nAttribute, const CParticleCollection &from, int nParticle ) const
	{
		const float *pFrom = from.GetFloatAttributePtr( nAttribute, nParticle );
		float *pTo = this->m_pParticles->GetFloatAttributePtrForWrite( nAttribute, this->Index( nLane ) );
		for ( int i = 0; i < ( IsVectorAttribute( nAttribute ) ? 3 : 1 ); i++ )
			std::memcpy( &pTo[4 * i], &pFrom[4 * i], sizeof( float ) );
	}

private:
	static constexpr uint32 k_nOnlyIfUnset = PARTICLE_ATTRIBUTE_PREV_XYZ_MASK
		| PARTICLE_ATTRIBUTE_HITBOX_INDEX_MASK | PARTICLE_ATTRIBUTE_HITBOX_RELATIVE_XYZ_MASK;

	void ForEachKept( auto callback ) const
	{
		ForEachAttribute( m_nKept, [&]( int nAttribute )
		{
			for ( int i = 0; i < ( IsVectorAttribute( nAttribute ) ? 3 : 1 ); i++ )
				callback( this->template Current< Float4 >( nAttribute )[i], ( &m_Backup[nAttribute].x )[i], m_nLocked >> nAttribute & 1 );
		} );
	}

	int m_nFirstNew, m_nEndNew;
	uint32 m_nLocked, m_nKept;
	GroupBackup_t &m_Backup;
};
