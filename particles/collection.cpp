// tfi 2026
#include "operator.h"
#include "warning.h"

#include "bitmap/psheet.h"
#include "studio.h"

#include <bit>
#include <cmath>
#include <cstring>
#include <random>
#include <set>

static constexpr int k_nMaxCollectionsPerEffect = 1024;
static constexpr float k_flFirstPreviousDt = 0.05f;
static constexpr float k_flAwakeAfterStop = 10;
static constexpr float k_flBackFill = 4;

float s_pRandomFloats[MAX_RANDOM_FLOATS];

[[maybe_unused]] static const bool s_bRandomFloatsReady = []
{
	for ( int i = 0; i < MAX_RANDOM_FLOATS; i++ )
		s_pRandomFloats[i] = ( i + 0.5f ) / MAX_RANDOM_FLOATS;
	std::ranges::shuffle( s_pRandomFloats, std::minstd_rand( 2026 ) );
	return true;
}();

CParticleCollection::CParticleCollection()
{
	// Every member starts at zero, so new ones cannot be forgotten
	template for ( constexpr auto member : MembersOf( ^^CParticleCollection ) )
	{
		using Member_t = typename [: std::meta::type_of( member ) :];
		if constexpr ( std::is_array_v< Member_t > )
			std::ranges::fill( this->[: member :], nullptr );
		else if constexpr ( std::is_trivially_default_constructible_v< Member_t > )
			this->[: member :] = Member_t {};
	}
	m_LocalLightingCP = -1;
}

CParticleCollection::~CParticleCollection()
{
	while ( CParticleCollection *pChild = m_Children.RemoveHead() )
		delete pChild;
	{
		const std::scoped_lock lock( g_SharedMutex );
		UnlinkFromDefList();
		m_pDef = nullptr;
		m_Sheet.Set( nullptr );
	}
	delete[] m_pCPInfo;
	delete[] reinterpret_cast< fltx4 * >( m_pParticleMemory );
	delete[] reinterpret_cast< fltx4 * >( m_pParticleInitialMemory );
	delete[] reinterpret_cast< fltx4 * >( m_pConstantMemory );
	delete[] reinterpret_cast< fltx4 * >( m_pOperatorContextData );
	delete[] m_pParticleKillList;
	delete m_pCollisionCacheData[0];
}

CWorldCollideContextData &SharedCache( CParticleCollection *pParticles )
{
	while ( pParticles->m_pParent )
		pParticles = pParticles->m_pParent;
	if ( !pParticles->m_pCollisionCacheData[0] )
		pParticles->m_pCollisionCacheData[0] = new CWorldCollideContextData;
	return *pParticles->m_pCollisionCacheData[0];
}

void *CParticleCollection::operator new( size_t nSize )
{
	return ::operator new( nSize, std::align_val_t( alignof( CParticleCollection ) ) );
}

void *CParticleCollection::operator new( size_t nSize, int, const char *, int )
{
	return operator new( nSize );
}

void CParticleCollection::operator delete( void *pData )
{
	::operator delete( pData, std::align_val_t( alignof( CParticleCollection ) ) );
}

void CParticleCollection::operator delete( void *pData, int, const char *, int )
{
	operator delete( pData );
}

void CParticleCollection::LinkIntoDefList()
{
	m_pNextDef = m_pDef->m_pFirstCollection;
	if ( m_pNextDef )
		m_pNextDef->m_pPrevDef = this;
	m_pDef->m_pFirstCollection = this;
}

void CParticleCollection::UnlinkFromDefList()
{
	if ( !m_pDef )
		return;
	if ( m_pPrevDef )
		m_pPrevDef->m_pNextDef = m_pNextDef;
	else
		m_pDef->m_pFirstCollection = m_pNextDef;
	if ( m_pNextDef )
		m_pNextDef->m_pPrevDef = m_pPrevDef;
	m_pNextDef = m_pPrevDef = nullptr;
}

static void StayAwake( CParticleCollection *pParticles, float flSeconds = 0 )
{
	pParticles->m_flNextSleepTime = std::max( pParticles->m_flNextSleepTime,
		g_pParticleSystemMgr->GetLastSimulationTime() + std::max( flSeconds, pParticles->m_pDef->m_flNoDrawTimeToGoToSleep ) );
}

static bool IsInsideOwnEffect( const CParticleCollection *pParent, const CParticleSystemDefinition *pDef )
{
	for ( ; pParent; pParent = pParent->m_pParent )
	{
		if ( pParent->m_pDef.GetObject() == pDef )
			return true;
	}
	return false;
}

void CParticleCollection::Init( CParticleSystemDefinition *pDef, float flDelay, int nRandomSeed )
{
	const auto Start = []( CParticleCollection *p, CParticleSystemDefinition *pDef, float flDelay, int nSeed )
	{
		p->m_pDef = pDef;
		p->LinkIntoDefList();
		p->m_flCurTime = -flDelay;
		p->m_fl4CurTime = ReplicateX4( -flDelay );
		p->m_flPreviousDt = k_flFirstPreviousDt;
		p->m_nParticleFlags = PCFLAGS_FIRST_FRAME;
		p->m_flTargetDrawTime = p->m_flPrevSimTime = -flDelay;
		p->m_Sheet.Set( g_pParticleSystemMgr->FindOrLoadSheet( pDef ) );
		StayAwake( p );
		p->m_nRandomSeed = nSeed;
	};
	std::unique_lock lock( g_SharedMutex );
	Start( this, pDef, flDelay, nRandomSeed ? nRandomSeed : int( std::random_device {}() ) );

	std::vector< CParticleCollection * > hierarchy { this };
	for ( size_t i = 0; i < hierarchy.size(); i++ )
	{
		CParticleCollection *pParent = hierarchy[i];
		for ( const ParticleChildrenInfo_t &info : pParent->m_pDef->m_Children )
		{
			CParticleSystemDefinition *pChildDef = info.m_bUseNameBasedLookup
				? g_pParticleSystemMgr->FindParticleSystem( info.m_Name ) : g_pParticleSystemMgr->FindParticleSystem( info.m_Id );
			if ( !pChildDef )
				continue;
			if ( IsInsideOwnEffect( pParent, pChildDef ) || hierarchy.size() >= k_nMaxCollectionsPerEffect )
			{
				WarnOnce( std::format( "Particle system \"{}\" contains itself or has too many children", pChildDef->GetName() ) );
				continue;
			}
			auto *pChild = new CParticleCollection;
			const int nChildSeed = m_nRandomSeed + int( hierarchy.size() * 0x9E3779B9u );
			Start( pChild, pChildDef, info.m_flDelay - pParent->m_flCurTime, nChildSeed );
			pChild->m_bDormant = info.m_bEndCap;
			pChild->m_pParent = pParent;
			pParent->m_Children.AddToTail( pChild );
			hierarchy.push_back( pChild );
		}
	}

	lock.unlock();
	for ( CParticleCollection *pParticles : hierarchy | std::views::reverse )
		pParticles->InitStorage( pParticles->m_pDef );
}

int CParticleCollection::GetCurrentParticleDefCount( CParticleSystemDefinition *pDef )
{
	const std::scoped_lock lock( g_SharedMutex );
	int nCount = 0;
	std::set< const CParticleSystemDefinition * > seen;
	for ( ; pDef && seen.insert( pDef ).second; pDef = pDef->GetFallbackReplacementDefinition() )
	{
		for ( const CParticleCollection *p = pDef->m_pFirstCollection; p; p = p->m_pNextDef )
			nCount++;
	}
	return nCount;
}

bool CParticleCollection::Init( CParticleSystemDefinition *pDef )
{
	const CParticleSystemMgr &manager = *g_pParticleSystemMgr;
	const float flTooSlowMs = std::max( 0.0f, manager.m_flLastSimulationDuration * 1000 - manager.m_flSimThresholdMs );
	const float flBase = manager.m_flFallbackBase + flTooSlowMs * manager.m_flSimFallbackBaseMultiplier;

	CParticleSystemDefinition *pChosen = pDef;
	std::set< const CParticleSystemDefinition * > seen;
	while ( pChosen && pChosen->HasFallback() && seen.insert( pChosen ).second
		&& GetCurrentParticleDefCount( pChosen ) * manager.m_flFallbackMultiplier + flBase >= pChosen->m_nFallbackMaxCount )
		pChosen = pChosen->GetFallbackReplacementDefinition();

	if ( pDef && !pChosen )
	{
		WarnOnce( std::format( "Particle system \"{}\" has no fallback that is loaded", pDef->GetName() ) );
		pChosen = g_pParticleSystemMgr->FindParticleSystem( "error" );
	}
	if ( pChosen )
		Init( pChosen, 0, 0 );
	return pChosen;
}

bool CParticleCollection::Init( const char *pName )
{
	CParticleSystemDefinition *pDef = g_pParticleSystemMgr->FindParticleSystem( pName );
	if ( !pDef )
	{
		WarnOnce( std::format( "Particle system \"{}\" does not exist", pName ? pName : "" ) );
		pDef = g_pParticleSystemMgr->FindParticleSystem( "error" );
	}
	return Init( pDef );
}

static uint32 StoredAttributes( const CParticleCollection &particles )
{
	return particles.m_nPerParticleInitializedAttributeMask | particles.m_nPerParticleUpdatedAttributeMask;
}

void CParticleCollection::InitStorage( CParticleSystemDefinition *pDef )
{
	m_nMaxAllowedParticles = pDef->m_nMaxParticles;
	m_nAllocatedParticles = AlignValue( m_nMaxAllowedParticles + 1, 4 );
	m_nPerParticleInitializedAttributeMask = pDef->m_nPerParticleInitializedAttributeMask;
	m_nPerParticleUpdatedAttributeMask = pDef->m_nPerParticleUpdatedAttributeMask;
	m_nPerParticleReadInitialAttributeMask = pDef->m_nInitialAttributeReadMask;

	const auto Allocate = []( size_t nBytes ) { return reinterpret_cast< uint8 * >( new fltx4[nBytes / sizeof( fltx4 ) + 1]() ); };

	m_pConstantMemory = Allocate( MAX_PARTICLE_ATTRIBUTES * 3 * sizeof( fltx4 ) );
	m_pConstantAttributes = reinterpret_cast< float * >( m_pConstantMemory );
	SetAttributeToConstant( PARTICLE_ATTRIBUTE_LIFE_DURATION, 1 );
	SetAttributeToConstant( PARTICLE_ATTRIBUTE_RADIUS, pDef->m_flConstantRadius );
	SetAttributeToConstant( PARTICLE_ATTRIBUTE_ROTATION, pDef->m_flConstantRotation );
	SetAttributeToConstant( PARTICLE_ATTRIBUTE_ROTATION_SPEED, pDef->m_flConstantRotationSpeed );
	SetAttributeToConstant( PARTICLE_ATTRIBUTE_TINT_RGB,
		pDef->m_ConstantColor.r() / 255.0f, pDef->m_ConstantColor.g() / 255.0f, pDef->m_ConstantColor.b() / 255.0f );
	SetAttributeToConstant( PARTICLE_ATTRIBUTE_ALPHA, pDef->m_ConstantColor.a() / 255.0f );
	SetAttributeToConstant( PARTICLE_ATTRIBUTE_SEQUENCE_NUMBER, pDef->m_nConstantSequenceNumber );
	SetAttributeToConstant( PARTICLE_ATTRIBUTE_SEQUENCE_NUMBER1, pDef->m_nConstantSequenceNumber1 );
	SetAttributeToConstant( PARTICLE_ATTRIBUTE_TRAIL_LENGTH, 0.1f );
	SetAttributeToConstant( PARTICLE_ATTRIBUTE_ALPHA2, 1 );
	SetAttributeToConstant( PARTICLE_ATTRIBUTE_NORMAL, pDef->m_ConstantNormal.x, pDef->m_ConstantNormal.y, pDef->m_ConstantNormal.z );
	SetAttributeToConstant( PARTICLE_ATTRIBUTE_GLOW_RGB, 1, 1, 1 );
	SetAttributeToConstant( PARTICLE_ATTRIBUTE_GLOW_ALPHA, 1 );

	const auto Lay = [&]( CParticleAttributeAddressTable &table, uint32 nStored, int nCopies = 1 )
	{
		const auto FloatsPerParticle = []( int nAttribute ) { return IsVectorAttribute( nAttribute ) ? 3 : 1; };
		size_t nFloats = 0;
		for ( int i = 0; i < MAX_PARTICLE_ATTRIBUTES; i++ )
			nFloats += nStored >> i & 1 ? FloatsPerParticle( i ) * m_nAllocatedParticles : 0;

		uint8 *pMemory = Allocate( nCopies * nFloats * sizeof( float ) );
		auto *pNext = reinterpret_cast< float * >( pMemory );
		for ( int i = 0; i < MAX_PARTICLE_ATTRIBUTES; i++ )
		{
			const bool bStored = nStored >> i & 1;
			table.m_pAttributes[i] = bStored ? pNext : GetConstantAttributeMemory( i );
			table.m_nFloatStrides[i] = bStored ? 4 * FloatsPerParticle( i ) : 0;
			pNext += bStored ? FloatsPerParticle( i ) * m_nAllocatedParticles : 0;
		}
		m_nAttributeMemorySize = nFloats * sizeof( float );
		return pMemory;
	};
	const uint32 nStored = StoredAttributes( *this );
	m_pParticleInitialMemory = Lay( m_ParticleInitialAttributes, nStored & m_nPerParticleReadInitialAttributeMask );
	const bool bLowRate = pDef->m_flMinimumTimeStep > 0;
	m_pParticleMemory = Lay( m_ParticleAttributes, nStored, bLowRate ? 2 : 1 );
	m_PreviousFrameAttributes = m_ParticleAttributes;
	if ( bLowRate )
	{
		m_pPreviousAttributeMemory = m_pParticleMemory + m_nAttributeMemorySize;
		ForEachAttribute( nStored, [&]( int nAttribute ) { m_PreviousFrameAttributes.m_pAttributes[nAttribute] += m_nAttributeMemorySize / sizeof( float ); } );
	}
	m_pParticleKillList = new KillListItem_t[m_nAllocatedParticles];

	m_bIsOrderImportant = std::ranges::any_of( pDef->m_Renderers, &CParticleOperatorInstance::IsOrderImportant );
	m_bRunForParentApplyKillList = std::ranges::any_of( pDef->m_Emitters, []( auto *pOp ) { return pOp->ShouldRun( true ); } );

	m_nControlPointReadMask = pDef->m_nControlPointReadMask;
	m_nControlPointNonPositionalMask = pDef->m_nControlPointNonPositionalMask;
	for ( const CParticleCollection *pChild = m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
	{
		m_nControlPointReadMask |= pChild->m_nControlPointReadMask;
		m_nControlPointNonPositionalMask |= pChild->m_nControlPointNonPositionalMask;
		m_bIsOrderImportant |= pChild->m_bIsOrderImportant;
	}
	m_nNumControlPointsAllocated = std::clamp( std::bit_width( m_nControlPointReadMask ) + 1, 2, MAX_PARTICLE_CONTROL_POINTS );
	m_pCPInfo = new CParticleCPInfo[m_nNumControlPointsAllocated]();
	for ( CParticleCPInfo &info : std::span( m_pCPInfo, m_nNumControlPointsAllocated ) )
	{
		info.m_ControlPoint.m_ForwardVector.Init( 0, 1, 0 );
		info.m_ControlPoint.m_RightVector.Init( 1, 0, 0 );
		info.m_ControlPoint.m_UpVector.Init( 0, 0, 1 );
	}

	m_pOperatorContextData = Allocate( pDef->m_nContextDataSize );
	for ( const OperatorList_t &list : k_OperatorLists )
	{
		for ( int i = 0; i < ( pDef->*list.m_pOperators ).Count(); i++ )
			( pDef->*list.m_pOperators )[i]->InitializeContextData( this, m_pOperatorContextData + ( pDef->*list.m_pContextOffsets )[i] );
	}
}

static float Rise( float flTime, float flStart, float flEnd )
{
	return flTime >= flEnd ? 1 : flTime <= flStart ? 0 : ( flTime - flStart ) / ( flEnd - flStart );
}

static bool IsEnabled( const CParticleOperatorInstance *pOp, bool bInEndCap, bool bApplyingParentKillList )
{
	return pOp->ShouldRun( bApplyingParentKillList ) && ( pOp->m_nOpEndCapState == -1 || ( pOp->m_nOpEndCapState == 1 ) == bInEndCap );
}

bool CParticleCollection::CheckIfOperatorShouldRun( const CParticleOperatorInstance *pOp, float *pflStrength, bool bApplyingParentKillList )
{
	const float flFadeIn = pOp->m_flOpStartFadeInTime;
	const float flFull = std::max( flFadeIn, pOp->m_flOpEndFadeInTime );
	const float flFadeOut = std::max( flFull, pOp->m_flOpStartFadeOutTime );
	const float flGone = std::max( flFadeOut, pOp->m_flOpEndFadeOutTime );

	float flStrength = 1;
	if ( flFull > 0 || pOp->m_flOpEndFadeOutTime > 0 || m_flCurTime < 0 )
	{
		float flTime = m_flCurTime;
		if ( pOp->m_nOpTimeOffsetSeed )
			flTime = std::max( 0.0f, flTime + RandomFloat( pOp->m_nOpTimeOffsetSeed, pOp->m_flOpTimeOffsetMin, pOp->m_flOpTimeOffsetMax ) );
		if ( pOp->m_nOpTimeScaleSeed && flTime > flFadeIn )
			flTime = flFadeIn + ( flTime - flFadeIn )
				/ std::max( 0.0001f, RandomFloat( pOp->m_nOpTimeScaleSeed, pOp->m_flOpTimeScaleMin, pOp->m_flOpTimeScaleMax ) );
		if ( pOp->m_flOpFadeOscillatePeriod > 0 )
			flTime = std::fmod( flTime / pOp->m_flOpFadeOscillatePeriod, 1.0f );

		flStrength = Rise( flTime, flFadeIn, flFull );
		if ( pOp->m_flOpEndFadeOutTime > 0 )
			flStrength = std::min( flStrength, Rise( -flTime, -flGone, -flFadeOut ) );
	}
	if ( pOp->m_nOpStrengthScaleSeed )
		flStrength *= std::max( 0.0f, RandomFloat( pOp->m_nOpStrengthScaleSeed, pOp->m_flOpStrengthMinScale, pOp->m_flOpStrengthMaxScale ) );
	*pflStrength = flStrength;
	return flStrength > 0 && IsEnabled( pOp, m_bInEndCap, bApplyingParentKillList );
}

static void CopyParticle( const CParticleAttributeAddressTable &from, int nFrom, const CParticleAttributeAddressTable &to, int nTo, uint32 nStored )
{
	ForEachAttribute( nStored, [&]( int nAttribute )
	{
		for ( size_t i = 0; i < to.Stride( nAttribute ); i += 4 )
			to.FloatAttributePtr( nAttribute, nTo )[i] = from.FloatAttributePtr( nAttribute, nFrom )[i];
	} );
}

void CParticleCollection::InitializeNewParticles( int nFirstParticle, int nParticleCount, uint32 nInittedMask, bool bApplyingParentKillList )
{
	contract_assert( nFirstParticle >= 0 && nParticleCount >= 0 && nFirstParticle + nParticleCount <= m_nMaxAllowedParticles );
	if ( !nParticleCount )
		return;
	uint32 nUnset = StoredAttributes( *this ) & ~nInittedMask;
	ForEachAttribute( nUnset, [&]( int nAttribute )
	{
		const float *pConstant = GetConstantAttributeMemory( nAttribute );
		for ( int i = nFirstParticle; i < nFirstParticle + nParticleCount; i++ )
		{
			float *pValue = m_ParticleAttributes.FloatAttributePtr( nAttribute, i );
			for ( int nComponent = 0; nComponent < ( IsVectorAttribute( nAttribute ) ? 3 : 1 ); nComponent++ )
				pValue[4 * nComponent] = pConstant[4 * nComponent];
		}
	} );
	for ( int i = nFirstParticle; i < nFirstParticle + nParticleCount; i++ )
	{
		if ( nUnset & PARTICLE_ATTRIBUTE_CREATION_TIME_MASK )
			*m_ParticleAttributes.FloatAttributePtr( PARTICLE_ATTRIBUTE_CREATION_TIME, i ) = m_flCurTime;
		if ( nUnset & PARTICLE_ATTRIBUTE_PARTICLE_ID_MASK )
			*reinterpret_cast< int * >( m_ParticleAttributes.FloatAttributePtr( PARTICLE_ATTRIBUTE_PARTICLE_ID, i ) ) = m_nUniqueParticleId++;
	}

	for ( const bool bLayered : { false, true } )
	{
		for ( int i = 0; i < m_pDef->m_Initializers.Count(); i++ )
		{
			CParticleOperatorInstance *pOp = m_pDef->m_Initializers[i];
			const uint32 nWritten = pOp->GetWrittenAttributes();
			if ( pOp->InitMultipleOverride() != bLayered || !IsEnabled( pOp, m_bInEndCap, bApplyingParentKillList ) || !( bLayered || nWritten & nUnset ) )
				continue;
			pOp->InitNewParticles( this, nFirstParticle, nParticleCount, bLayered ? ~0u : nUnset,
				m_pOperatorContextData + m_pDef->m_nInitializersCtxOffsets[i] );
			nUnset &= bLayered ? ~0u : ~nWritten;
		}
	}
	CopyInitialAttributeValues( nFirstParticle, nParticleCount );
	if ( m_pPreviousAttributeMemory )
	{
		for ( int i = nFirstParticle; i < nFirstParticle + nParticleCount; i++ )
			CopyParticle( m_ParticleAttributes, i, m_PreviousFrameAttributes, i, StoredAttributes( *this ) );
	}
}

void CParticleCollection::CopyInitialAttributeValues( int nFirstParticle, int nParticleCount )
{
	for ( int i = nFirstParticle; i < nFirstParticle + nParticleCount; i++ )
		CopyParticle( m_ParticleAttributes, i, m_ParticleInitialAttributes, i, m_nPerParticleReadInitialAttributeMask );
}

static void RunOperators( CParticleCollection *pParticles, bool bBeforeEmitters, auto applyKillList )
{
	const CParticleSystemDefinition *pDef = pParticles->m_pDef;
	for ( int i = 0; i < pDef->m_Operators.Count(); i++ )
	{
		const CParticleOperatorInstance *pOp = pDef->m_Operators[i];
		if ( pOp->ShouldRunBeforeEmitters() != bBeforeEmitters )
			continue;
		if ( !bBeforeEmitters && !pParticles->m_nActiveParticles )
			return;
		if ( float flStrength; pParticles->CheckIfOperatorShouldRun( pOp, &flStrength ) )
		{
			pOp->Operate( pParticles, flStrength, pParticles->m_pOperatorContextData + pDef->m_nOperatorsCtxOffsets[i] );
			applyKillList();
		}
	}
}

void CParticleCollection::ApplyKillList()
{
	const std::span listed( m_pParticleKillList, m_nNumParticlesToKill );
	const auto ignored = std::ranges::remove_if( listed, [this]( KillListItem_t item )
	{
		return item.nIndex >= uint32( m_nActiveParticles ) || item.nFlags & KILL_LIST_FLAG_DONT_KILL;
	} );
	const std::span killed( listed.begin(), ignored.begin() );
	m_nNumParticlesToKill = killed.size();
	if ( killed.empty() )
		return;

	for ( CParticleCollection *pChild = m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
	{
		if ( pChild->ShouldRunForParentApplyKillList() && pChild->m_flCurTime >= 0 && !pChild->m_bDormant )
			EmitAndInit( pChild, true );
	}

	int nLive = m_nActiveParticles;
	if ( m_bIsOrderImportant )
	{
		nLive = killed.front().nIndex;
		for ( int i = nLive, nNext = 0; i < m_nActiveParticles; i++ )
		{
			if ( nNext < std::ssize( killed ) && int( killed[nNext].nIndex ) == i )
				nNext++;
			else
				MoveParticle( i, nLive++ );
		}
	}
	else
	{
		for ( const KillListItem_t item : killed | std::views::reverse )
			MoveParticle( --nLive, item.nIndex );
	}
	SetNActiveParticles( nLive );
	m_nNumParticlesToKill = 0;
}

void CParticleCollection::MoveParticle( int nFrom, int nTo )
{
	if ( nFrom == nTo )
		return;
	CopyParticle( m_ParticleAttributes, nFrom, m_ParticleAttributes, nTo, StoredAttributes( *this ) );
	CopyParticle( m_ParticleInitialAttributes, nFrom, m_ParticleInitialAttributes, nTo, m_nPerParticleReadInitialAttributeMask );
	if ( m_pPreviousAttributeMemory )
		CopyParticle( m_PreviousFrameAttributes, nFrom, m_PreviousFrameAttributes, nTo, StoredAttributes( *this ) );
}

void CParticleAttributeAddressTable::CopyParticleAttributes( int nFrom, int nTo ) const
{
	CopyParticle( *this, nFrom, *this, nTo, ( 1u << MAX_PARTICLE_ATTRIBUTES ) - 1 );
}

void CParticleCollection::CopyParticleAttributesToPreviousAttributes() const
{
	std::memcpy( m_pPreviousAttributeMemory, m_pParticleMemory, m_nAttributeMemorySize );
}

void C4VInterpolatedAttributeIterator::Init( int nAttribute, CParticleCollection *pParticles )
{
	C4VAttributeIterator::Init( nAttribute, pParticles );
	m_nOldDataOffset = pParticles->m_PreviousFrameAttributes.ByteAddress( nAttribute ) - pParticles->m_ParticleAttributes.ByteAddress( nAttribute );
}

bool CParticleCollection::ShouldRunForParentApplyKillList() const
{
	return m_bRunForParentApplyKillList;
}

bool CParticleCollection::IsOrderImportant() const
{
	return m_bIsOrderImportant;
}

void CParticleOperatorInstance::InitNewParticles( CParticleCollection *pParticles, int nFirst, int nCount, int nUnset, void *pContext ) const
{
	InitNewParticlesScalar( pParticles, nFirst, nCount, nUnset, pContext );
}

void CParticleCollection::EmitAndInit( CParticleCollection *pParticles, bool bApplyingParentKillList )
{
	const CParticleSystemDefinition *pDef = pParticles->m_pDef;
	for ( int i = 0; i < pDef->m_Emitters.Count(); i++ )
	{
		const CParticleOperatorInstance *pOp = pDef->m_Emitters[i];
		float flStrength;
		if ( !pParticles->CheckIfOperatorShouldRun( pOp, &flStrength, bApplyingParentKillList ) )
			continue;
		const int nFirst = pParticles->m_nActiveParticles;
		const uint32 nInitted = pOp->Emit( pParticles, flStrength, pParticles->m_pOperatorContextData + pDef->m_nEmittersCtxOffsets[i] );
		pParticles->InitializeNewParticles( nFirst, pParticles->m_nActiveParticles - nFirst, nInitted, bApplyingParentKillList );
	}
}

void CParticleCollection::CalculatePathValues( const CPathParameters &path, float flTime, Vector *pStart, Vector *pMiddle, Vector *pEnd )
{
	GetControlPointAtTime( path.m_nStartControlPointNumber, flTime, pStart );
	GetControlPointAtTime( path.m_nEndControlPointNumber, flTime, pEnd );
	*pMiddle = VectorLerp( *pStart, *pEnd, path.m_flMidPoint );
	if ( path.m_nBulgeControl == 0 )
	{
		Vector vecBulge;
		RandomVector( path.m_nStartControlPointNumber * MAX_PARTICLE_CONTROL_POINTS + path.m_nEndControlPointNumber,
			-path.m_flBulge, path.m_flBulge, &vecBulge );
		*pMiddle += vecBulge;
		return;
	}
	Vector vecLine = *pEnd - *pStart;
	const float flLength = VectorNormalize( vecLine );
	const Vector &vecAxis = ControlPoint( path.m_nBulgeControl == 2 ? path.m_nEndControlPointNumber : path.m_nStartControlPointNumber ).m_ForwardVector;
	*pMiddle += vecAxis * ( path.m_flBulge * flLength * ( 1 - std::abs( DotProduct( vecLine, vecAxis ) ) ) );
}

void CParticleCollection::GetControlPointAtTime( int nControlPoint, float flTime, Vector *pPosition )
{
	const CParticleControlPoint &controlPoint = ControlPoint( nControlPoint );
	const float flBack = m_flDt > 0 ? std::clamp( ( m_flCurTime - flTime ) / m_flDt, 0.0f, 1.0f ) : 0;
	*pPosition = VectorLerp( controlPoint.m_Position, controlPoint.m_PrevPosition, flBack );
}

void CParticleCollection::GetControlPointAtPrevTime( int nControlPoint, Vector *pPosition )
{
	*pPosition = ControlPoint( nControlPoint ).m_PrevPosition;
}

void CParticleCollection::UpdateHitBoxInfo( int nControlPoint )
{
	CModelHitBoxesInfo &info = ControlPointHitBox( nControlPoint );
	if ( info.m_flLastUpdateTime == m_flCurTime )
		return;
	std::swap( info.m_pHitBoxes, info.m_pPrevBoxes );
	info.m_nNumPrevHitBoxes = info.m_nNumHitBoxes;
	info.m_flPrevLastUpdateTime = info.m_flLastUpdateTime;
	info.m_flLastUpdateTime = m_flCurTime;
	if ( !info.m_pHitBoxes )
		info.m_pHitBoxes = new ModelHitBoxInfo_t[MAXSTUDIOBONES];
	info.m_nNumHitBoxes = g_pParticleSystemMgr->Query()->GetControllingObjectHitBoxInfo( this, nControlPoint, MAXSTUDIOBONES, info.m_pHitBoxes );
}

// Includes trails
void CParticleCollection::RecomputeBounds()
{
	Float4x3 vecMin = Vector( FLT_MAX, FLT_MAX, FLT_MAX ), vecMax = Vector( -FLT_MAX, -FLT_MAX, -FLT_MAX ), vecSum = Vector( 0, 0, 0 );
	const float flMaxTail = m_pDef ? m_pDef->GetMaxTailLength() : 0;
	const auto Cover = [&]( const Float4x3 &v, Mask4 live )
	{
		vecMin = ForEachAxis( [&]( Float4 a, Float4 b ) { return Select( live, std::simd::min( a, b ), a ); }, vecMin, v );
		vecMax = ForEachAxis( [&]( Float4 a, Float4 b ) { return Select( live, std::simd::max( a, b ), a ); }, vecMax, v );
		vecSum += Select( live, v, Vector( 0, 0, 0 ) );
	};
	for ( int nGroup = 0; nGroup < m_nPaddedActiveParticles; nGroup++ )
	{
		using namespace attributes;
		const CLanes< Access_t { {}, { XYZ, PREV_XYZ, TRAIL_LENGTH } } > p( this, 0, nGroup );
		Cover( p[XYZ], p.Live() );
		if ( flMaxTail > 0 )
		{
			const Float4x3 vecBack = p[PREV_XYZ] - p[XYZ];
			Cover( p[XYZ] + vecBack.Normalized() * std::simd::min( p[TRAIL_LENGTH] * vecBack.Length() / m_flPreviousDt, Float4( flMaxTail ) ), p.Live() );
		}
	}
	const auto Smallest = []( Float4 fl ) { return std::simd::reduce_min( fl ); };
	const auto Biggest = []( Float4 fl ) { return std::simd::reduce_max( fl ); };
	m_bBoundsValid = m_nActiveParticles > 0;
	m_MinBounds = Vector( Smallest( vecMin.x ), Smallest( vecMin.y ), Smallest( vecMin.z ) );
	m_MaxBounds = Vector( Biggest( vecMax.x ), Biggest( vecMax.y ), Biggest( vecMax.z ) );
	if ( m_bBoundsValid )
	{
		m_MinBounds += m_pDef->m_BoundingBoxMin;
		m_MaxBounds += m_pDef->m_BoundingBoxMax;
		m_Center = Vector( std::simd::reduce( vecSum.x ), std::simd::reduce( vecSum.y ), std::simd::reduce( vecSum.z ) )
			/ ( m_nActiveParticles * ( flMaxTail > 0 ? 2 : 1 ) );
	}
	else
		m_Center = ControlPoint( 0 ).m_Position;

	for ( CParticleCollection *pChild = m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
	{
		pChild->RecomputeBounds();
		if ( pChild->m_bBoundsValid )
		{
			m_MinBounds = m_MinBounds.Min( pChild->m_MinBounds );
			m_MaxBounds = m_MaxBounds.Max( pChild->m_MaxBounds );
			m_bBoundsValid = true;
		}
	}
}

void CParticleCollection::GetBounds( Vector *pMin, Vector *pMax )
{
	*pMin = m_MinBounds;
	*pMax = m_MaxBounds;
}

int CParticleCollection::GetHighestControlPoint() const
{
	return m_nHighestCP;
}

// Fixes values that overflowed to infinity or NaN
static void KeepFinite( CParticleCollection *pParticles )
{
	const auto ForEachValue = [&]( auto callback )
	{
		ForEachAttribute( StoredAttributes( *pParticles ) & ~ATTRIBUTES_WHICH_ARE_INTS, [&]( int nAttribute )
		{
			auto *pValues = reinterpret_cast< Float4 * >( pParticles->GetFloatAttributePtrForWrite( nAttribute, 0 ) );
			for ( Float4 &fl : std::span( pValues, pParticles->m_nPaddedActiveParticles * ( IsVectorAttribute( nAttribute ) ? 3 : 1 ) ) )
				callback( fl );
		} );
	};
	// Catches both infinity and NaN
	Int4 nLargest = 0;
	ForEachValue( [&]( Float4 fl ) { nLargest = std::simd::max( nLargest, std::bit_cast< Int4 >( Abs( fl ) ) ); } );
	if ( std::simd::any_of( nLargest >= std::bit_cast< int >( std::numeric_limits< float >::infinity() ) ) )
		ForEachValue( []( Float4 &fl ) { fl = Select( Abs( fl ) <= FLT_MAX, fl, LimitHuge( fl ) ); } );
}

void CParticleCollection::SimulateFirstFrame()
{
	m_nParticleFlags &= ~PCFLAGS_FIRST_FRAME;
	RunOperators( this, true, [this] { ApplyKillList(); } );
	UpdatePrevControlPoints( 0 );
	SetNActiveParticles( m_pDef->m_nInitialParticles );
	InitializeNewParticles( 0, m_nActiveParticles, 0 );
	KeepFinite( this );
}

void CParticleCollection::Simulate( float dt )
{
	Simulate( dt, false );
}

// Don't go past the stop time or below the minimum step
static float TimeToSimulate( CParticleCollection *pParticles, float dt, float flStopAt, float flLeast, float flMinStep )
{
	const float flRoom = flStopAt - pParticles->m_flCurTime;
	if ( flRoom > 0 && dt > flRoom )
		dt = std::max( flRoom, flLeast );
	pParticles->m_flTargetDrawTime += dt;
	if ( flMinStep <= 0 )
		return dt;
	const float flBehind = pParticles->m_flTargetDrawTime - pParticles->m_flCurTime;
	return flBehind > 0 ? std::max( flBehind, flMinStep ) : 0;
}

void CParticleCollection::Simulate( float dt, bool bUpdateBoundsOnly )
{
	if ( !( dt >= 0 ) || m_bFrozen || !m_pDef )
		return;

	const auto Advance = [this]( float dt )
	{
		m_flCurTime += dt;
		m_fl4CurTime = ReplicateX4( m_flCurTime );
	};

	m_bPendingRestart = false;
	if ( !( m_nParticleFlags & PCFLAGS_PREV_CONTROL_POINTS_INITIALIZED ) )
		UpdatePrevControlPoints( dt );

	if ( m_flCurTime < 0 )
	{
		Advance( dt );
		m_flTargetDrawTime = m_flCurTime;
	}
	else
	{
		if ( m_nParticleFlags & PCFLAGS_FIRST_FRAME )
			SimulateFirstFrame();

		const bool bFirstDrawing = m_nDrawnFrames <= m_pDef->m_nMinimumFrames;
		const float flTime = bUpdateBoundsOnly || dt == 0 ? 0
			: TimeToSimulate( this, dt, bFirstDrawing ? m_pDef->m_flMaximumSimTime : 0, m_pDef->m_flMinimumSimTime, m_pDef->m_flMinimumTimeStep );
		if ( flTime > 0 && m_pPreviousAttributeMemory )
			CopyParticleAttributesToPreviousAttributes();
		if ( flTime > 0 )
			m_flPrevSimTime = m_flCurTime;

		const float flMaxStep = m_pDef->m_flMaximumTimeStep > 0 ? m_pDef->m_flMaximumTimeStep : 0.1f;
		for ( float flRemaining = std::min( flTime, 10 * flMaxStep ); flRemaining > 0; flRemaining -= m_flDt )
		{
			m_flDt = std::min( flRemaining, flMaxStep );
			Advance( m_flDt );
			RunOperators( this, true, [this] { ApplyKillList(); } );
			EmitAndInit( this );
			RunOperators( this, false, [this] { ApplyKillList(); } );
			KeepFinite( this );
			for ( int i = 0; i < m_pDef->m_Renderers.Count(); i++ )
				m_pDef->m_Renderers[i]->PostSimulate( this, m_pOperatorContextData + m_pDef->m_nRenderersCtxOffsets[i] );
			m_flPreviousDt = m_flDt;
			UpdatePrevControlPoints( m_flDt );
		}
	}

	for ( CParticleCollection *pChild = m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
	{
		if ( !pChild->m_bDormant )
			pChild->Simulate( dt, bUpdateBoundsOnly );
	}
	if ( dt > 0 )
		UpdatePrevControlPoints( dt );
	if ( !m_pParent )
		RecomputeBounds();
	m_bFrozen = m_flCurTime > m_pDef->m_flStopSimulationAfterTime;
}

void CParticleCollection::UpdatePrevControlPoints( float )
{
	m_nParticleFlags |= PCFLAGS_PREV_CONTROL_POINTS_INITIALIZED;
	for ( CParticleCPInfo &info : std::span( m_pCPInfo, m_nNumControlPointsAllocated ) )
		info.m_ControlPoint.m_PrevPosition = info.m_ControlPoint.m_Position;
}

static void ForEachEmitter( CParticleCollection *pParticles, auto callback )
{
	const CParticleSystemDefinition &def = *pParticles->m_pDef;
	for ( int i = 0; i < def.m_Emitters.Count(); i++ )
		callback( def.m_Emitters[i], pParticles->m_pOperatorContextData + def.m_nEmittersCtxOffsets[i] );
}

// Skips end cap children that haven't started yet
static void ForEachAwakeChild( const CParticleCollection *pParticles, auto callback )
{
	for ( CParticleCollection *pChild = pParticles->m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
	{
		if ( !pChild->m_bDormant )
			callback( pChild );
	}
}

void CParticleCollection::StopEmission( bool bInfiniteOnly, bool bRemoveAllParticles, bool bWakeOnStop, bool bPlayEndCap )
{
	if ( !m_pDef )
		return;
	m_bEmissionStopped = true;
	ForEachEmitter( this, [&]( auto *pOp, void *pContext ) { pOp->StopEmission( this, pContext, bInfiniteOnly ); } );
	if ( bRemoveAllParticles )
		SetNActiveParticles( 0 );
	if ( bWakeOnStop )
		StayAwake( this, k_flAwakeAfterStop );
	ForEachAwakeChild( this, [&]( CParticleCollection *pChild ) { pChild->StopEmission( bInfiniteOnly, bRemoveAllParticles, bWakeOnStop, bPlayEndCap ); } );

	if ( !bPlayEndCap || m_bInEndCap )
		return;
	m_bInEndCap = true;
	for ( CParticleCollection *pChild = m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
	{
		if ( !pChild->m_bDormant )
			continue;
		pChild->m_bDormant = false;
		pChild->m_bInEndCap = true;
		pChild->m_flCurTime = pChild->m_flTargetDrawTime = 0;
	}
}

void CParticleCollection::StartEmission( bool bInfiniteOnly )
{
	if ( !m_pDef )
		return;
	m_bEmissionStopped = false;
	m_bInEndCap = false;
	StayAwake( this );
	ForEachEmitter( this, [&]( auto *pOp, void *pContext ) { pOp->StartEmission( this, pContext, bInfiniteOnly ); } );
	ForEachAwakeChild( this, [&]( CParticleCollection *pChild ) { pChild->StartEmission( bInfiniteOnly ); } );
}

void CParticleCollection::SetDormant( bool bDormant )
{
	if ( !m_pDef || m_bDormant == bDormant || ( bDormant && m_bEmissionStopped ) )
		return;
	if ( bDormant )
		StopEmission();
	else
		StayAwake( this );
	m_bDormant = bDormant;
	m_bQueuedStartEmission = !bDormant;
}

bool CParticleCollection::IsEmitting() const
{
	return !m_bEmissionStopped;
}

void CParticleCollection::Restart( EParticleRestartMode_t eMode )
{
	if ( !m_pDef )
		return;
	if ( eMode == RESTART_RESET_AND_MAKE_SURE_EMITS_HAPPEN && m_bPendingRestart )
		RunRestartedEmitters();
	m_bPendingRestart = true;
	StayAwake( this );
	ForEachEmitter( this, [&]( auto *pOp, void *pContext ) { pOp->Restart( this, pContext ); } );
	ForEachAwakeChild( this, [&]( CParticleCollection *pChild ) { pChild->Restart( eMode ); } );
}

// Zero length step for anything due after a restart
void CParticleCollection::RunRestartedEmitters()
{
	if ( m_flCurTime < 0 || m_nParticleFlags & PCFLAGS_FIRST_FRAME )
		return;
	const float flDt = std::exchange( m_flDt, 0 );
	EmitAndInit( this );
	m_flDt = flDt;
}

static void JumpAhead( CParticleCollection *pParticles, float flDistance )
{
	if ( flDistance <= 0 )
		return;
	pParticles->m_flCurTime += flDistance;
	pParticles->m_fl4CurTime = ReplicateX4( pParticles->m_flCurTime );
	pParticles->m_flTargetDrawTime = pParticles->m_flPrevSimTime = pParticles->m_flCurTime;
	ForEachEmitter( pParticles, [&]( auto *pOp, void *pContext ) { pOp->SkipToTime( pParticles->m_flCurTime, pParticles, pContext ); } );
	ForEachAwakeChild( pParticles, [&]( CParticleCollection *pChild ) { JumpAhead( pChild, flDistance ); } );
}

void CParticleCollection::SkipToTime( float flTime )
{
	if ( !m_pDef || !( flTime > m_flCurTime ) )
		return;
	const float flBackFill = std::min( k_flBackFill, std::max( m_pDef->m_flNoDrawTimeToGoToSleep, 0.0f ) );
	JumpAhead( this, flTime - flBackFill - m_flCurTime );

	constexpr float k_flStep = 0.1f;
	const int nSteps = std::ceil( std::min( flTime - m_flCurTime, k_flBackFill ) / k_flStep );
	const float flStep = ( flTime - m_flCurTime ) / nSteps;
	for ( int i = 0; i < nSteps; i++ )
		Simulate( flStep );
}

bool CParticleCollection::IsFinished() const
{
	if ( !m_pDef )
		return true;
	if ( m_nParticleFlags & PCFLAGS_FIRST_FRAME || m_nActiveParticles || m_bDormant )
		return false;
	for ( int i = 0; i < m_pDef->m_Emitters.Count(); i++ )
	{
		if ( m_pDef->m_Emitters[i]->MayCreateMoreParticles( this, m_pOperatorContextData + m_pDef->m_nEmittersCtxOffsets[i] ) )
			return false;
	}
	bool bFinished = true;
	ForEachAwakeChild( this, [&]( const CParticleCollection *pChild ) { bFinished &= pChild->IsFinished(); } );
	return bFinished;
}

bool CParticleCollection::IsFullyValid() const
{
	bool bValid = IsValid();
	for ( const CParticleCollection *pChild = m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
		bValid &= pChild->IsFullyValid();
	return bValid;
}

const char *CParticleCollection::GetName() const
{
	return m_pDef ? m_pDef->GetName() : "";
}

bool CParticleCollection::DependsOnSystem( const char *pName ) const
{
	bool bDepends = m_pDef && !V_stricmp( GetName(), pName );
	for ( const CParticleCollection *pChild = m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
		bDepends |= pChild->DependsOnSystem( pName );
	return bDepends;
}

bool CParticleCollection::HasMoved() const
{
	bool bMoved = false;
	for ( int i = 0; m_pDef && i < m_nNumControlPointsAllocated; i++ )
		bMoved |= m_pDef->ReadsControlPoint( i ) && ControlPoint( i ).m_Position != ControlPoint( i ).m_PrevPosition;
	for ( const CParticleCollection *pChild = m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
		bMoved |= pChild->HasMoved();
	return bMoved;
}

void CParticleCollection::SetRenderable( void *pRenderable )
{
	m_pRenderable = pRenderable;
	for ( CParticleCollection *pChild = m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
		pChild->SetRenderable( pRenderable );
}

void CParticleCollection::VisualizeOperator( const DmObjectId_t *pId )
{
	g_pParticleSystemMgr->m_pVisualizedParticles = pId ? this : nullptr;
	if ( pId )
		g_pParticleSystemMgr->m_VisualizedOperatorId = *pId;
}

int CParticleCollection::GetRendererCount() const
{
	return m_pDef ? m_pDef->m_Renderers.Count() : 0;
}

CParticleOperatorInstance *CParticleCollection::GetRenderer( int i )
{
	return m_pDef->m_Renderers[i];
}

void *CParticleCollection::GetRendererContext( int i )
{
	return m_pOperatorContextData + m_pDef->m_nRenderersCtxOffsets[i];
}

float CParticleCollection::RandomVectorInUnitSphere( int nRandomSampleId, Vector *pVector )
{
	const float flUp = RandomFloat( nRandomSampleId, -1, 1 );
	const float flAround = RandomFloat( nRandomSampleId + 1, 0, 2 * M_PI_F );
	const float flLength = std::cbrt( RandomFloat( nRandomSampleId + 2, 0, 1 ) );
	const float flAcross = std::sqrt( 1 - flUp * flUp );
	*pVector = Vector( flAcross * std::cos( flAround ), flAcross * std::sin( flAround ), flUp ) * flLength;
	return flLength;
}

void CParticleCollection::GetControlPointOrientationAtTime( int nControlPoint, float, Vector *pForward, Vector *pRight, Vector *pUp )
{
	const CParticleControlPoint &controlPoint = ControlPoint( nControlPoint );
	*pForward = controlPoint.m_ForwardVector;
	*pRight = controlPoint.m_RightVector;
	*pUp = controlPoint.m_UpVector;
}

void CParticleCollection::GetControlPointTransformAtTime( int nControlPoint, float flTime, matrix3x4_t *pMatrix )
{
	Vector vecPosition;
	GetControlPointAtTime( nControlPoint, flTime, &vecPosition );
	const CParticleControlPoint &controlPoint = ControlPoint( nControlPoint );
	pMatrix->Init( controlPoint.m_ForwardVector, -controlPoint.m_RightVector, controlPoint.m_UpVector, vecPosition );
}

void CParticleCollection::GetControlPointTransformAtTime( int nControlPoint, float flTime, VMatrix *pMatrix )
{
	matrix3x4_t matrix;
	GetControlPointTransformAtTime( nControlPoint, flTime, &matrix );
	pMatrix->Init( matrix );
}

void CParticleCollection::GetControlPointTransformAtTime( int nControlPoint, float flTime, CParticleSIMDTransformation *pTransform )
{
	Vector vecPosition;
	GetControlPointAtTime( nControlPoint, flTime, &vecPosition );
	const CParticleControlPoint &controlPoint = ControlPoint( nControlPoint );
	pTransform->m_v4Origin.DuplicateVector( vecPosition );
	pTransform->m_v4Fwd.DuplicateVector( controlPoint.m_ForwardVector );
	pTransform->m_v4Up.DuplicateVector( controlPoint.m_UpVector );
	pTransform->m_v4Right.DuplicateVector( controlPoint.m_RightVector );
}

void CParticleCollection::GetControlPointTransformAtCurrentTime( int nControlPoint, matrix3x4_t *pMatrix )
{
	GetControlPointTransformAtTime( nControlPoint, m_flCurTime, pMatrix );
}

void CParticleCollection::GetControlPointTransformAtCurrentTime( int nControlPoint, VMatrix *pMatrix )
{
	GetControlPointTransformAtTime( nControlPoint, m_flCurTime, pMatrix );
}

static void ForEachInHierarchy( const CParticleCollection *pParticles, auto callback )
{
	callback( pParticles );
	for ( const CParticleCollection *pChild = pParticles->m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
		ForEachInHierarchy( pChild, callback );
}

// Adds the bounding box around every control point in use
void CParticleCollection::BloatBoundsUsingControlPoint()
{
	RecomputeBounds();
	ForEachInHierarchy( this, [this]( const CParticleCollection *pParticles )
	{
		for ( int i = 0; pParticles->m_pDef && i < pParticles->m_nNumControlPointsAllocated; i++ )
		{
			if ( !pParticles->m_pDef->ReadsControlPoint( i ) || pParticles->m_pDef->IsNonPositionalControlPoint( i ) )
				continue;
			const Vector &vecPosition = pParticles->ControlPoint( i ).m_Position;
			m_MinBounds = m_MinBounds.Min( vecPosition + pParticles->m_pDef->m_BoundingBoxMin );
			m_MaxBounds = m_MaxBounds.Max( vecPosition + pParticles->m_pDef->m_BoundingBoxMax );
			m_bBoundsValid = true;
		}
	} );
}

#ifndef SDK2013
// ASW's client doesn't link without these
void CParticleSnapshot::Purge()
{
	m_pContainer = nullptr;
	std::ranges::fill( m_ParticleAttributeToContainerAttribute, -1 );
	std::ranges::fill( m_ContainerAttributeToParticleAttribute, -1 );
}

bool CParticleSnapshot::Unserialize( const char *pFullPath )
{
	Warning( "Particle snapshots are not supported, \"%s\" is not loaded\n", pFullPath );
	return false;
}
#endif
