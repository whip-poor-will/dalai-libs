// tfi 2026
#include "operator.h"

#include "bitmap/psheet.h"

Motion_t CStep::Motion( ControlPoint_t controlPoint, Turn_t &last ) const
{
	Motion_t motion { FrameAt( controlPoint, m_flTime - m_flDt ), FrameNow( controlPoint ) };
	if ( last.m_flTime >= m_flTime - 1.5f * m_flDt )
	{
		last.m_Frame.m_vecOrigin = motion.m_From.m_vecOrigin;
		motion.m_From = last.m_Frame;
	}
	last = { m_flTime, motion.m_To };
	return motion;
}

Curve_t CStep::Curve( const CPathParameters &path, float flTime ) const
{
	contract_assert( Declared() >> path.m_nStartControlPointNumber & Declared() >> path.m_nEndControlPointNumber & 1 );
	Curve_t curve;
	m_pParticles->CalculatePathValues( path, flTime, &curve.m_vecStart, &curve.m_vecMiddle, &curve.m_vecEnd );
	return curve;
}

HitboxMotion_t CStep::Hitboxes( ControlPoint_t controlPoint, Int4 nHitboxes, const Float4x3 &vecRelative ) const
{
	m_pParticles->UpdateHitBoxInfo( controlPoint.m_nValue );
	const CModelHitBoxesInfo &info = m_pParticles->ControlPointHitBox( controlPoint.m_nValue );
	const Mask4 valid( [&]( int i ) { return info.CurAndPrevValid() && nHitboxes[i] >= 0 && nHitboxes[i] < info.m_nNumHitBoxes; } );
	const auto PointIn = [&]( const ModelHitBoxInfo_t *pBoxes )
	{
		return Float4x3( [&]( int i )
		{
			if ( !valid[i] )
				return Vector( 0, 0, 0 );
			const ModelHitBoxInfo_t &box = pBoxes[nHitboxes[i]];
			Vector vecPoint;
			VectorTransform( box.m_vecBoxMins + vecRelative.Lane( i ) * ( box.m_vecBoxMaxes - box.m_vecBoxMins ), box.m_Transform, vecPoint );
			return vecPoint;
		} );
	};
	return { PointIn( info.m_pPrevBoxes ), PointIn( info.m_pHitBoxes ), valid };
}

bool CStep::IsInsideModel( ControlPoint_t controlPoint, const Vector &vecPoint, bool bOnlyBounds ) const
{
	return g_pParticleSystemMgr->Query()->IsPointInControllingObjectHitBox( m_pParticles, controlPoint.m_nValue, vecPoint, bOnlyBounds );
}

Vector CStep::ModelSize( ControlPoint_t controlPoint ) const
{
	Vector vecMin( 0, 0, 0 ), vecMax( 0, 0, 0 );
	g_pParticleSystemMgr->Query()->GetControllingObjectOBBox( m_pParticles, controlPoint.m_nValue, vecMin, vecMax );
	return vecMax - vecMin;
}

CStep::ModelPoint_t CStep::RandomPointOnModel( ControlPoint_t controlPoint, int nTries, float flScale, const Vector &vecBias, int nHitbox ) const
{
	ModelPoint_t point;
	g_pParticleSystemMgr->Query()->GetRandomPointsOnControllingObjectHitBox( m_pParticles, controlPoint.m_nValue, 1, flScale, nTries,
		&point.m_vecPosition, vecBias, &point.m_vecRelative, &point.m_nHitbox, nHitbox );
	return point;
}

bool CStep::KnowsHitboxes( ControlPoint_t controlPoint ) const
{
	m_pParticles->UpdateHitBoxInfo( controlPoint.m_nValue );
	return m_pParticles->ControlPointHitBox( controlPoint.m_nValue ).CurAndPrevValid();
}

const CSheet *CStep::Sheet() const
{
	return m_pParticles->m_Sheet.GetObject();
}

float CStep::SequenceSeconds( int nSequence, float flFramesPerSecond ) const
{
	const CSheet *pSheet = Sheet();
	const bool bKnown = pSheet && nSequence >= 0 && nSequence < pSheet->m_SheetInfo.Count();
	const float flFrames = bKnown ? pSheet->m_SheetInfo[nSequence].m_flFrameSpan : 0;
	return flFrames > 0 ? flFrames / flFramesPerSecond : 1;
}

int CStep::KilledParentParticleCount() const
{
	return Parent() ? Parent()->m_nNumParticlesToKill : 0;
}

int CStep::KilledParent( int nOrder ) const
{
	return nOrder < KilledParentParticleCount() ? int( Parent()->m_pParticleKillList[nOrder].nIndex ) : -1;
}

ImpactCache_t *CStep::Impacts( bool bOfParent ) const
{
	return m_pParticles->m_pParent || !bOfParent ? &SharedCache( m_pParticles ).m_Impacts : nullptr;
}

Trace_t CStep::Trace( const Vector &vecStart, const Vector &vecEnd, int nCollisionGroup, unsigned int nMask ) const
{
	CBaseTrace trace;
	g_pParticleSystemMgr->Query()->TraceLine( vecStart, vecEnd, nMask, nullptr, nCollisionGroup, &trace );
	return { trace.fraction, trace.endpos, trace.plane.normal, trace.startsolid };
}

bool CStep::Bounds( Vector *pMin, Vector *pMax ) const
{
	m_pParticles->RecomputeBounds();
	m_pParticles->GetBounds( pMin, pMax );
	return m_pParticles->m_nActiveParticles > 0;
}

void CStep::AddForces( std::span< Float4x3 > forces ) const
{
	const CParticleSystemDefinition &def = *m_pParticles->m_pDef;
	for ( int i = 0; i < def.m_ForceGenerators.Count(); i++ )
	{
		if ( float flStrength; m_pParticles->CheckIfOperatorShouldRun( def.m_ForceGenerators[i], &flStrength ) )
			def.m_ForceGenerators[i]->AddForces( reinterpret_cast< FourVectors * >( forces.data() ), m_pParticles, forces.size(), flStrength,
				m_pParticles->m_pOperatorContextData + def.m_nForceGeneratorsCtxOffsets[i] );
	}
}

// Loops until nothing moves anymore or it runs out of passes
void CStep::ApplyConstraints( int nMaxPasses ) const
{
	const CParticleSystemDefinition &def = *m_pParticles->m_pDef;
	const int nCount = def.m_Constraints.Count();
	const auto Context = [&]( int i ) { return m_pParticles->m_pOperatorContextData + def.m_nConstraintsCtxOffsets[i]; };
	const auto Enforce = [&]( int i, bool bFinal )
	{
		float flStrength;
		return def.m_Constraints[i]->IsFinalConstaint() == bFinal && m_pParticles->CheckIfOperatorShouldRun( def.m_Constraints[i], &flStrength )
			&& def.m_Constraints[i]->EnforceConstraint( 0, m_pParticles->m_nPaddedActiveParticles, m_pParticles,
				Context( i ), ( m_pParticles->m_nActiveParticles - 1 ) % 4 + 1 );
	};

	for ( int i = 0; i < nCount; i++ )
		def.m_Constraints[i]->SetupConstraintPerFrameData( m_pParticles, Context( i ) );
	for ( int nRun = 0, nUnmoved = 0; nRun < nCount * nMaxPasses && nUnmoved < nCount; nRun++ )
		nUnmoved = Enforce( nRun % nCount, false ) ? 1 : nUnmoved + 1;
	for ( int i = 0; i < nCount; i++ )
		Enforce( i, true );
}
