// tfi 2026
#pragma once

#include "operator.h"

class IMaterialVar;
class IMatRenderContext;

IMaterialVar *FindVar( IMaterial *pMaterial, const char *pszName );

// Interpolation between the last two steps
inline std::optional< fltx4 > DrawFraction( const CParticleCollection *pParticles )
{
	if ( !pParticles->IsUsingInterpolatedRendering() )
		return std::nullopt;
	return ReplicateX4( ( pParticles->m_flTargetDrawTime - pParticles->m_flPrevSimTime ) / ( pParticles->m_flCurTime - pParticles->m_flPrevSimTime ) );
}

template < int N >
LaneType_t< N > Drawn( CParticleCollection *pParticles, int nGroup, Attribute_t< N > )
{
	const auto t = DrawFraction( pParticles );
	if constexpr ( IsVectorAttribute( N ) )
	{
		C4VAttributeIterator now( N, pParticles );
		now += nGroup;
		if ( !t )
			return { Float4( now->x ), Float4( now->y ), Float4( now->z ) };
		C4VInterpolatedAttributeIterator between( N, pParticles );
		between += nGroup;
		return { Float4( between.X( *t ) ), Float4( between.Y( *t ) ), Float4( between.Z( *t ) ) };
	}
	else if constexpr ( IsIntAttribute( N ) )
	{
		C4IAttributeIterator now( N, pParticles );
		now += nGroup;
		return std::bit_cast< Int4 >( *now );
	}
	else
	{
		CM128AttributeIterator now( N, pParticles );
		now += nGroup;
		constexpr bool k_bJumps = N == PARTICLE_ATTRIBUTE_SEQUENCE_NUMBER || N == PARTICLE_ATTRIBUTE_SEQUENCE_NUMBER1;
		if ( !t || k_bJumps )
			return Float4( *now );
		CM128InterpolatedAttributeIterator between( N, pParticles );
		between += nGroup;
		if ( !( 1u << N & ATTRIBUTES_WHICH_ARE_ANGLES ) )
			return Float4( between( *t ) );
		// Shortest way around, 350 to 10 degrees goes through 0
		const Float4 flBefore = Float4( between( Four_Zeros ) ), flTurned = Float4( *now ) - flBefore;
		constexpr float k_flTurn = 2 * M_PI_F;
		return flBefore + ( flTurned - Round( flTurned / k_flTurn ) * k_flTurn ) * Float4( *t );
	}
}

auto DrawnOne( CParticleCollection *pParticles, int nParticle, auto attribute )
{
	const auto group = Drawn( pParticles, nParticle / 4, attribute );
	if constexpr ( requires { group.Lane( 0 ); } )
		return group.Lane( nParticle % 4 );
	else
		return group[nParticle % 4];
}

template < class View_t >
struct Drawn_t
{
	const View_t *m_pView;
	int m_nParticle;
};

// Everything there is to draw from near to far or in the order it was made
template < class View_t >
std::span< const Drawn_t< View_t > > DrawList( CParticleCollection *pParticles, IMatRenderContext *pRenderContext,
	bool bSorted, const CParticleVisibilityData *pVisibility );

CParticleVisibilityData FindVisibility( const CParticleVisibilityInputs &inputs, int *pQueryHandle,
	const CParticleCollection *pParticles, IMatRenderContext *pRenderContext );
