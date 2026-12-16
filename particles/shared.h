// tfi 2026
#pragma once

#include "operator.h"

#include <string>

inline uint64 ControlPointsBetween( ControlPoint_t first, ControlPoint_t last )
{
	const auto [nLow, nHigh] = std::minmax( first.m_nValue, last.m_nValue );
	return ( k_nAllControlPoints << nLow ) & ( k_nAllControlPoints >> ( MAX_PARTICLE_CONTROL_POINTS - 1 - nHigh ) );
}

template < int nAccess >
struct ScalarOutput_t
{
	[[=Param_t { "output field", "3", "intchoice particlefield_scalar" }]] ScalarField_t< nAccess > m_Field;
	[[=Param_t { "output minimum", "0" }]] float m_flMin;
	[[=Param_t { "output maximum", "1" }]] float m_flMax;

	Float4 At( Float4 t ) const { return Lerp( Float4( m_Field.Limit( m_flMin ) ), Float4( m_Field.Limit( m_flMax ) ), t ); }
};

template < int nAccess, char chField, char chMax >
struct VectorOutput_t
{
	[[=Param_t { "output field", std::string( 1, chField ), "intchoice particlefield_vector" }]] VectorField_t< nAccess > m_Field;
	[[=Param_t { "output minimum", "0 0 0" }]] Vector m_vecMin;
	[[=Param_t { "output maximum", std::string { chMax, ' ', chMax, ' ', chMax } }]] Vector m_vecMax;

	Float4x3 At( const auto &t ) const { return Float4x3( m_vecMin ) + Float4x3( m_vecMax - m_vecMin ) * t; }
};

struct OutputScale_t
{
	[[=Param_t { "output is scalar of initial random range", "0" }]] bool m_bByInitial;
	[[=Param_t { "output is scalar of current value", "0" }]] bool m_bByCurrent;

	auto Scaled( const auto &p, auto field, auto value ) const
	{
		if ( m_bByInitial )
			value = value * p.Initial( field );
		if ( m_bByCurrent )
			value = value * p[field];
		return value;
	}

	void Write( const auto &p, auto field, const auto &value, Mask4 active = Mask4( true ), float flStrength = 1 ) const
	{
		p.Set( field, Lerp( p[field], Scaled( p, field, value ), flStrength ), active );
	}
};

// says initial but scales the current value, why
struct ScaleCurrent_t
{
	[[=Param_t { "output is scalar of initial random range", "0" }]] bool m_bByCurrent;

	auto Scaled( const auto &p, auto field, const auto &value ) const { return m_bByCurrent ? value * p[field] : value; }
	void Write( const auto &p, auto field, const auto &value, Mask4 active ) const { p.Set( field, Scaled( p, field, value ), active ); }
};

// Particles born in a certain part of the effect
struct BirthWindow_t
{
	[[=Param_t { "emitter lifetime start time (seconds)", "-1" }]] float m_flStart;
	[[=Param_t { "emitter lifetime end time (seconds)", "-1" }]] float m_flEnd;

	Mask4 Has( Float4 flTime ) const { return ( flTime >= m_flStart && flTime < m_flEnd ) || Mask4( m_flStart == -1 || m_flEnd == -1 ); }
};

struct DistanceRange_t
{
	[[=Param_t { "distance minimum", "0" }]] float m_flMin;
	[[=Param_t { "distance maximum", "128" }]] float m_flMax;

	Float4 PartOf( Float4 flDistance ) const { return Fraction( flDistance, m_flMin, m_flMax ); }
	Mask4 Has( Float4 flDistance ) const { return flDistance >= m_flMin && flDistance <= m_flMax; }
};

template < bool bOtherName = false >
struct LineOfSight_t
{
	[[=Param_t { "ensure line of sight", "0" }]] bool m_bEnsure;
	[[=Param_t { "LOS collision group", "NONE" }]] CollisionGroup_t m_Group;
	[[=Param_t { "Maximum Trace Length", "-1" }]] float m_flMaxLength;
	[[=Param_t { bOtherName ? "LOS Failure Scale" : "LOS Failure Scalar", "0" }]] float m_flBlockedScale;

	float Distance( const CStep &step, const Vector &vecFrom, const Vector &vecTo ) const
	{
		const float flDistance = vecFrom.DistTo( vecTo );
		if ( !m_bEnsure || flDistance <= 0 )
			return flDistance;
		const float flPart = m_flMaxLength >= 0 ? std::min( m_flMaxLength / flDistance, 1.0f ) : 1;
		const float flReached = step.Trace( vecFrom, vecFrom + ( vecTo - vecFrom ) * flPart, m_Group.m_nIndex ).m_flFraction;
		return flReached < 1 ? flDistance * m_flBlockedScale * flReached : flDistance;
	}

	Float4 Distance( const CStep &step, const Vector &vecFrom, const auto &p ) const
	{
		const Float4x3 &vecTo = p[attributes::XYZ];
		if ( !m_bEnsure )
			return ( vecTo - vecFrom ).Length();
		const Mask4 live = p.Live();
		return Float4( [&]( int i ) { return live[i] ? Distance( step, vecFrom, vecTo.Lane( i ) ) : 0; } );
	}
};

template < char chEnd = '0' >
struct Path_t
{
	[[=Param_t { "start control point number", "0" }]] ControlPoint_t m_Start;
	[[=Param_t { "end control point number", std::string( 1, chEnd ) }]] ControlPoint_t m_End;
	[[=Param_t { "bulge control 0=random 1=orientation of start pnt 2=orientation of end point", "0" }]] int m_nBulgeControl;
	[[=Param_t { "mid point position", "0.5" }]] float m_flMiddle;

	CPathParameters Between( int nStart, int nEnd, float flBulge ) const { return { nStart, nEnd, m_nBulgeControl, flBulge, m_flMiddle }; }
	CPathParameters Whole( float flBulge ) const { return Between( m_Start.m_nValue, m_End.m_nValue, flBulge ); }

	uint64 MaskOfChain() const { return ControlPointsBetween( m_Start, m_End ); }
};

// Even spacing, either looping or going back and forth
inline float StepAlong( float flStep, float flLastStep, bool bLoop )
{
	if ( flLastStep <= 0 )
		return 0;
	return bLoop ? std::min( std::fmod( flStep, flLastStep + 1 ) / flLastStep, 1.0f ) : 1 - std::abs( std::fmod( flStep / flLastStep, 2.0f ) - 1 );
}

inline Float4 Noise( const Float4x3 &v ) { return Float4( NoiseSIMD( fltx4( v.x ), fltx4( v.y ), fltx4( v.z ) ) ); }

// Offsets keep xyz from getting the same noise
inline Float4x3 VectorNoise( const Float4x3 &v )
{
	return { Noise( v ), Noise( v + Vector( 57.3f, -113.7f, 91.9f ) ), Noise( v + Vector( -141.1f, 83.3f, 37.7f ) ) };
}

inline Float4 NoiseFraction( Float4 flNoise, bool bAbsolute, bool bInvert )
{
	const Float4 flShaped = bAbsolute ? Abs( flNoise ) : flNoise;
	const Float4 flTurned = bInvert ? 1.0f - flShaped : flShaped;
	return bAbsolute ? flTurned : ( flTurned + 1.0f ) * 0.5f;
}

inline float AuthoredAngle( const auto &field, float flValue )
{
	return field.Mask() & ATTRIBUTES_WHICH_ARE_ANGLES ? DEG2RAD( flValue ) : flValue;
}

struct Ground4_t
{
	Float4x3 m_vecPosition;
	Mask4 m_Missed;
};

Ground4_t FindGround( const auto &p, const CStep &step, const auto &op, float flStartAbove )
{
	const Mask4 live = p.Live();
	Mask4 missed( false );
	const Float4x3 vecPosition( [&]( int i )
	{
		const Vector vecStart = p[attributes::XYZ].Lane( i ) + Vector( 0, 0, flStartAbove );
		if ( !live[i] )
			return vecStart;
		const Trace_t trace = step.Trace( vecStart, vecStart - Vector( 0, 0, op.m_flLength ),
			op.m_Group.m_nIndex, MASK_SOLID | ( op.m_bWater ? MASK_WATER : 0 ) );
		missed = missed || Mask4( [&]( int j ) { return i == j && !trace.DidHit(); } );
		return trace.m_vecEnd + Vector( 0, 0, trace.DidHit() ? op.m_flOffset : 0 );
	} );
	return { vecPosition, missed };
}

// Replaces a value or adds to it, accelerate turns it into speed
void WriteOrOffset( const auto &p, auto field, const Float4x3 &vecValue, bool bOffset, bool bAccelerate, float flDt, Mask4 active )
{
	if ( bOffset )
		p.Set( field, p[field] + vecValue, active );
	if ( bAccelerate )
		p.Place( field, bOffset ? p[field] + vecValue * flDt : vecValue * flDt, active );
	else if ( !bOffset )
		p.Set( field, vecValue, active );
}
