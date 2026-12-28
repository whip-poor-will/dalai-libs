// tfi 2026
#include "render.h"

#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialvar.h"
#include "materialsystem/imesh.h"
#include "tier1/KeyValues.h"
#include "tier2/tier2.h"

using namespace attributes;

static Vector CameraOf( IMatRenderContext *pRenderContext )
{
	Vector vecCamera;
	pRenderContext->GetWorldSpaceCameraPosition( &vecCamera );
	return vecCamera;
}

static Float4 AsBits( Int4 n )
{
	return std::bit_cast< Float4 >( n );
}

static Int4 AsBytes( Float4 fl )
{
	return static_cast< Int4 >( Clamp01( fl ) * 255.0f + 0.5f );
}

IMaterialVar *FindVar( IMaterial *pMaterial, const char *pszName )
{
	bool bFound = false;
	IMaterialVar *pVar = pMaterial->FindVar( pszName, &bFound, false );
	return bFound ? pVar : nullptr;
}

struct Look_t
{
	Float4 m_flDistanceSqr;
	Int4 m_nAlpha;
	Float4 m_flRadius;
};

static Look_t LookAt( CParticleCollection *pParticles, int nGroup, const Float4x3 &vecPosition,
	const Vector &vecCamera, const Vector *pForward, const CParticleVisibilityData *pVisibility )
{
	const bool bLimited = pVisibility && pVisibility->m_bUseVisibility;
	const Float4x3 vecOffset = vecPosition - vecCamera;
	const Mask4 born = Drawn( pParticles, nGroup, CREATION_TIME ) <= pParticles->m_flTargetDrawTime;
	const Mask4 seen = born && ( pForward ? Dot( vecOffset, *pForward ) >= 0.0f : Mask4( true ) );
	const Float4 flAlpha = Drawn( pParticles, nGroup, ALPHA ) * Drawn( pParticles, nGroup, ALPHA2 ) * ( bLimited ? pVisibility->m_flAlphaVisibility : 1 );
	const Float4 flDistanceSqr = Dot( vecOffset, vecOffset );
	return { Select( flDistanceSqr >= 0.0f, flDistanceSqr, Float4( 0.0f ) ), AsBytes( Select( seen, flAlpha, Float4( 0.0f ) ) ),
		Abs( Drawn( pParticles, nGroup, RADIUS ) ) * ( bLimited ? pVisibility->m_flRadiusVisibility : 1 ) };
}

static int ListParticles( CParticleCollection *pParticles, ParticleRenderData_t *pOut, const Vector &vecCamera,
	const Vector *pForward, const CParticleVisibilityData *pVisibility, bool bSorted )
{
	const std::span list( pOut, pParticles->m_nActiveParticles );
	Look_t look;
	for ( int i = 0; i < std::ssize( list ); i++ )
	{
		if ( i % 4 == 0 )
			look = LookAt( pParticles, i / 4, Drawn( pParticles, i / 4, XYZ ), vecCamera, pForward, pVisibility );
		list[i].m_flSortKey = look.m_flDistanceSqr[i % 4];
		list[i].m_nIndex = i;
		list[i].m_flRadius = look.m_flRadius[i % 4];
		list[i].m_nAlpha = look.m_nAlpha[i % 4];
	}
	if ( bSorted && pParticles->m_pDef->m_bShouldSort )
		std::ranges::sort( list, {}, &ParticleRenderData_t::m_flSortKey );
	return list.size();
}

int CParticleCollection::GenerateSortedIndexList( ParticleRenderData_t *pOut, Vector vecCamera, CParticleVisibilityData *pVisibility, bool bSorted )
{
	return ListParticles( this, pOut, vecCamera, nullptr, pVisibility, bSorted );
}

int CParticleCollection::GenerateCulledSortedIndexList( ParticleRenderData_t *pOut, Vector vecCamera, Vector vecForward,
	CParticleVisibilityData *pVisibility, bool bSorted )
{
	return ListParticles( this, pOut, vecCamera, &vecForward, pVisibility, bSorted );
}

const ParticleRenderData_t *CParticleCollection::GetRenderList( IMatRenderContext *pRenderContext, bool bSorted, int *pCount,
	CParticleVisibilityData *pVisibility )
{
	thread_local std::vector< ParticleRenderData_t > s_List;
	s_List.resize( m_nActiveParticles );
	Vector vecForward, vecRight, vecUp;
	pRenderContext->GetWorldSpaceCameraVectors( &vecForward, &vecRight, &vecUp );
	*pCount = GenerateCulledSortedIndexList( s_List.data(), CameraOf( pRenderContext ), vecForward, pVisibility, bSorted );
	return s_List.data() + *pCount;
}

template < class View_t >
struct GroupOf_t;
template <>
struct GroupOf_t< ParticleFullRenderData_Scalar_View > { using Type_t = ParticleFullRenderData_SIMD_View; };
template <>
struct GroupOf_t< ParticleRenderDataWithOutlineInformation_Scalar_View > { using Type_t = ParticleRenderDataWithOutlineInformation_SIMD_View; };
template <>
struct GroupOf_t< ParticleRenderDataWithNormal_Scalar_View > { using Type_t = ParticleRenderDataWithNormal_SIMD_View; };

static void FillGroup( auto &group, CParticleCollection *pParticles, int nGroup, const Vector &vecCamera,
	const Vector *pForward, const CParticleVisibilityData *pVisibility )
{
	const Float4x3 vecPosition = Drawn( pParticles, nGroup, XYZ ),
		vecColor = Drawn( pParticles, nGroup, TINT_RGB ),
		vecGlow = Drawn( pParticles, nGroup, GLOW_RGB ),
		vecNormal = Drawn( pParticles, nGroup, NORMAL );
	const Look_t look = LookAt( pParticles, nGroup, vecPosition, vecCamera, pForward, pVisibility );
	const auto Sequence = []( Float4 fl ) { return static_cast< Int4 >( std::simd::clamp( fl, Float4( 0.0f ), Float4( 255.0f ) ) ); };

	group.m_fl4SortKey = fltx4( look.m_flDistanceSqr );
	group.m_fl4XYZ = reinterpret_cast< const FourVectors & >( vecPosition );
	group.m_fl4Alpha = fltx4( AsBits( look.m_nAlpha ) );
	group.m_fl4Red = fltx4( AsBits( AsBytes( vecColor.x ) ) );
	group.m_fl4Green = fltx4( AsBits( AsBytes( vecColor.y ) ) );
	group.m_fl4Blue = fltx4( AsBits( AsBytes( vecColor.z ) ) );
	group.m_fl4Radius = fltx4( look.m_flRadius );
	group.m_fl4AnimationTimeValue = fltx4( pParticles->m_flTargetDrawTime - Drawn( pParticles, nGroup, CREATION_TIME ) );
	group.m_fl4SequenceID = fltx4( AsBits( Sequence( Drawn( pParticles, nGroup, SEQUENCE_NUMBER ) )
		| Sequence( Drawn( pParticles, nGroup, SEQUENCE_NUMBER1 ) ) << 8 ) );
	group.m_fl4Rotation = fltx4( Drawn( pParticles, nGroup, ROTATION ) );
	group.m_fl4Yaw = fltx4( Drawn( pParticles, nGroup, attributes::YAW ) );
	group.SetARGB2( fltx4( vecGlow.x ), fltx4( vecGlow.y ), fltx4( vecGlow.z ), fltx4( Drawn( pParticles, nGroup, GLOW_ALPHA ) ) );
	group.SetNormal( fltx4( vecNormal.x ), fltx4( vecNormal.y ), fltx4( vecNormal.z ) );
}

template < class View_t >
static const View_t *ViewOf( const typename GroupOf_t< View_t >::Type_t *pGroups, int nParticle )
{
	return reinterpret_cast< const View_t * >( reinterpret_cast< const float * >( &pGroups[nParticle / 4] ) + nParticle % 4 );
}

template < class View_t >
std::span< const Drawn_t< View_t > > DrawList( CParticleCollection *pParticles, IMatRenderContext *pRenderContext,
	bool bSorted, const CParticleVisibilityData *pVisibility )
{
	thread_local std::vector< typename GroupOf_t< View_t >::Type_t > s_Groups;
	thread_local std::vector< Drawn_t< View_t > > s_List;
	s_Groups.resize( pParticles->m_nPaddedActiveParticles );
	s_List.resize( pParticles->m_nActiveParticles );

	const Vector vecCamera = CameraOf( pRenderContext );
	for ( int nGroup = 0; nGroup < std::ssize( s_Groups ); nGroup++ )
		FillGroup( s_Groups[nGroup], pParticles, nGroup, vecCamera, nullptr, pVisibility );
	for ( int i = 0; i < std::ssize( s_List ); i++ )
		s_List[i] = { ViewOf< View_t >( s_Groups.data(), i ), i };
	if ( bSorted && pParticles->m_pDef->m_bShouldSort )
		std::ranges::sort( s_List, {}, []( const Drawn_t< View_t > &entry ) { return std::bit_cast< float >( entry.m_pView->m_nSortKey ); } );
	return s_List;
}

template std::span< const Drawn_t< ParticleFullRenderData_Scalar_View > >
	DrawList( CParticleCollection *, IMatRenderContext *, bool, const CParticleVisibilityData * );
template std::span< const Drawn_t< ParticleRenderDataWithOutlineInformation_Scalar_View > >
	DrawList( CParticleCollection *, IMatRenderContext *, bool, const CParticleVisibilityData * );
template std::span< const Drawn_t< ParticleRenderDataWithNormal_Scalar_View > >
	DrawList( CParticleCollection *, IMatRenderContext *, bool, const CParticleVisibilityData * );

// the game wants a pointer past the end and walks backwards, why
template < class View_t >
static View_t **EndOfList( CParticleCollection *pParticles, IMatRenderContext *pRenderContext, bool bSorted,
	int *pCount, const CParticleVisibilityData *pVisibility )
{
	thread_local std::vector< View_t * > s_Pointers;
	s_Pointers.assign_range( DrawList< View_t >( pParticles, pRenderContext, bSorted, pVisibility )
		| std::views::transform( []( const auto &entry ) { return const_cast< View_t * >( entry.m_pView ); } ) );
	*pCount = s_Pointers.size();
	return s_Pointers.data() + s_Pointers.size();
}

ParticleFullRenderData_Scalar_View **GetExtendedRenderList( CParticleCollection *pParticles, IMatRenderContext *pRenderContext,
	bool bSorted, int *pCount, CParticleVisibilityData *pVisibility )
{
	return EndOfList< ParticleFullRenderData_Scalar_View >( pParticles, pRenderContext, bSorted, pCount, pVisibility );
}

ParticleRenderDataWithOutlineInformation_Scalar_View **GetExtendedRenderListWithPerParticleGlow(
	CParticleCollection *pParticles, IMatRenderContext *pRenderContext, bool bSorted,
	int *pCount, CParticleVisibilityData *pVisibility )
{
	return EndOfList< ParticleRenderDataWithOutlineInformation_Scalar_View >( pParticles, pRenderContext, bSorted, pCount, pVisibility );
}

ParticleRenderDataWithNormal_Scalar_View **GetExtendedRenderListWithNormals(
	CParticleCollection *pParticles, IMatRenderContext *pRenderContext, bool bSorted,
	int *pCount, CParticleVisibilityData *pVisibility )
{
	return EndOfList< ParticleRenderDataWithNormal_Scalar_View >( pParticles, pRenderContext, bSorted, pCount, pVisibility );
}

int GenerateExtendedSortedIndexList( Vector vecCamera, Vector *pForward, CParticleVisibilityData *pVisibility,
	CParticleCollection *pParticles, bool bSorted, void *pOutBuf, ParticleFullRenderData_Scalar_View **pPointers )
{
	auto *pGroups = static_cast< ParticleFullRenderData_SIMD_View * >( pOutBuf );
	for ( int nGroup = 0; nGroup < pParticles->m_nPaddedActiveParticles; nGroup++ )
		FillGroup( pGroups[nGroup], pParticles, nGroup, vecCamera, pForward, pVisibility );
	const std::span pointers( pPointers, pParticles->m_nActiveParticles );
	for ( int i = 0; i < std::ssize( pointers ); i++ )
		pointers[i] = const_cast< ParticleFullRenderData_Scalar_View * >( ViewOf< ParticleFullRenderData_Scalar_View >( pGroups, i ) );
	if ( bSorted && pParticles->m_pDef->m_bShouldSort )
		std::ranges::sort( pointers, {}, []( const auto *pView ) { return std::bit_cast< float >( pView->m_nSortKey ); } );
	return pointers.size();
}

CParticleVisibilityData FindVisibility( const CParticleVisibilityInputs &in, int *pQueryHandle,
	const CParticleCollection *pParticles, IMatRenderContext *pRenderContext )
{
	CParticleVisibilityData out { 1, 1, in.m_nCPin >= 0 || in.m_flRadiusScaleFOVBase > 0 };
	if ( !out.m_bUseVisibility )
		return out;

	float flVisible = 1;
	const auto Limit = [&]( float flValue, float flMin, float flMax ) { flVisible *= flMin != flMax ? RemapValClamped( flValue, flMin, flMax, 0.0f, 1.0f ) : 1; };
	if ( in.m_nCPin >= 0 )
	{
		const CParticleControlPoint &controlPoint = pParticles->ControlPoint( in.m_nCPin );
		const Vector vecCamera = pParticles->m_pDef->IsScreenSpaceEffect() ? g_pParticleSystemMgr->Query()->GetCurrentViewOrigin() : CameraOf( pRenderContext );
		Vector vecToPoint = controlPoint.m_Position - vecCamera;
		const float flDistance = VectorNormalize( vecToPoint );
		if ( in.m_flInputMin != in.m_flInputMax )
			Limit( g_pParticleSystemMgr->Query()->GetPixelVisibility( pQueryHandle, controlPoint.m_Position, in.m_flProxyRadius ),
				in.m_flInputMin, in.m_flInputMax );
		Limit( DotProduct( controlPoint.m_ForwardVector, vecToPoint ), in.m_flDotInputMin, in.m_flDotInputMax );
		Limit( flDistance, in.m_flDistanceInputMin, in.m_flDistanceInputMax );
	}
	out.m_flAlphaVisibility = std::lerp( in.m_flAlphaScaleMin, in.m_flAlphaScaleMax, flVisible );
	out.m_flRadiusVisibility = std::lerp( in.m_flRadiusScaleMin, in.m_flRadiusScaleMax, flVisible );
	if ( in.m_flRadiusScaleFOVBase > 0 )
	{
		VMatrix projection;
		pRenderContext->GetMatrix( MATERIAL_PROJECTION, &projection );
		const float flBase = std::tan( DEG2RAD( std::min( in.m_flRadiusScaleFOVBase, 179.0f ) ) / 2 );
		if ( projection[0][0] != 0 )
			out.m_flRadiusVisibility /= std::abs( projection[0][0] ) * flBase;
	}
	return out;
}

static bool AnyInHierarchy( const CParticleCollection *pParticles, auto test )
{
	if ( pParticles->m_pDef && test( *pParticles, *pParticles->m_pDef() ) )
		return true;
	for ( const CParticleCollection *pChild = pParticles->m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
	{
		if ( AnyInHierarchy( pChild, test ) )
			return true;
	}
	return false;
}

bool CParticleCollection::UsesPowerOfTwoFrameBufferTexture( bool bThisFrame ) const
{
	return AnyInHierarchy( this, [&]( const CParticleCollection &particles, CParticleSystemDefinition &def )
	{
		return ( !bThisFrame || particles.m_nActiveParticles ) && def.UsesPowerOfTwoFrameBufferTexture();
	} );
}

bool CParticleCollection::UsesFullFrameBufferTexture( bool bThisFrame ) const
{
	return AnyInHierarchy( this, [&]( const CParticleCollection &particles, CParticleSystemDefinition &def )
	{
		return ( !bThisFrame || particles.m_nActiveParticles ) && def.UsesFullFrameBufferTexture();
	} );
}

static bool HasTranslucentMaterial( const CParticleCollection &, CParticleSystemDefinition &def )
{
	return def.GetMaterial() && def.GetMaterial()->IsTranslucent();
}

bool CParticleCollection::IsTranslucent() const
{
	return AnyInHierarchy( this, HasTranslucentMaterial );
}

bool CParticleCollection::IsTwoPass() const
{
	return IsTranslucent() && AnyInHierarchy( this, []( const CParticleCollection &particles, CParticleSystemDefinition &def )
	{
		return def.GetMaterial() && !HasTranslucentMaterial( particles, def );
	} );
}

bool CParticleCollection::IsBatchable() const
{
	return !AnyInHierarchy( this, []( const CParticleCollection &, CParticleSystemDefinition &def )
	{
		return !std::ranges::all_of( def.m_Renderers, &CParticleOperatorInstance::IsBatchable );
	} );
}

static void NoticeDrawing( CParticleCollection *pParticles )
{
	pParticles->m_flNextSleepTime = std::max( pParticles->m_flNextSleepTime,
		g_pParticleSystemMgr->GetLastSimulationTime() + pParticles->m_pDef->m_flNoDrawTimeToGoToSleep );
}

void CParticleCollection::Render( IMatRenderContext *pRenderContext, const Vector4D &vecModulation, bool bTranslucentOnly, void *pCameraObject )
{
	if ( !m_pDef )
		return;
	NoticeDrawing( this );
	m_nDrawnFrames++;

	const Vector4D vecOwn = vecModulation * m_pDef->m_vecMaterialModulation;
	const bool bWanted = !bTranslucentOnly || HasTranslucentMaterial( *this, *m_pDef() ) || vecOwn.w != 1;
	if ( m_nActiveParticles && m_pDef->GetMaterial() && bWanted )
	{
		const bool bOnScreen = m_pDef->IsScreenSpaceEffect();
		if ( bOnScreen )
		{
			pRenderContext->MatrixMode( MATERIAL_VIEW );
			pRenderContext->PushMatrix();
			pRenderContext->LoadIdentity();
			pRenderContext->MatrixMode( MATERIAL_PROJECTION );
			pRenderContext->PushMatrix();
			pRenderContext->LoadIdentity();
			pRenderContext->Ortho( -100, -100, 100, 100, -100, 100 );
		}
		for ( int i = 0; i < m_pDef->m_Renderers.Count(); i++ )
		{
			if ( float flStrength; CheckIfOperatorShouldRun( m_pDef->m_Renderers[i], &flStrength ) )
				m_pDef->m_Renderers[i]->Render( pRenderContext, this, vecOwn, GetRendererContext( i ) );
		}
		if ( bOnScreen )
		{
			pRenderContext->MatrixMode( MATERIAL_PROJECTION );
			pRenderContext->PopMatrix();
			pRenderContext->MatrixMode( MATERIAL_VIEW );
			pRenderContext->PopMatrix();
		}
	}
	for ( CParticleCollection *pChild = m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
		pChild->Render( pRenderContext, vecModulation, bTranslucentOnly, pCameraObject );
}

void CParticleSystemMgr::ResetRenderCache()
{
	m_RenderCache.RemoveAll();
}

void CParticleSystemMgr::AddToRenderCache( CParticleCollection *pParticles )
{
	if ( !pParticles->m_pDef )
		return;
	NoticeDrawing( pParticles );
	pParticles->m_nDrawnFrames++;
	if ( IMaterial *pMaterial = pParticles->m_pDef->GetMaterial(); pMaterial && pParticles->m_nActiveParticles )
	{
		const auto known = std::ranges::find( m_RenderCache, pMaterial, &RenderCache_t::m_pMaterial );
		RenderCache_t &cache = known != m_RenderCache.end() ? *known : m_RenderCache[m_RenderCache.AddToTail()];
		cache.m_pMaterial = pMaterial;
		cache.m_ParticleCollections.AddToTail( pParticles );
	}
	for ( CParticleCollection *pChild = pParticles->m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
		AddToRenderCache( pChild );
}

void CParticleSystemMgr::BuildBatchList( int nCache, IMatRenderContext *pRenderContext, CUtlVector< Batch_t > &batches )
{
	const RenderCache_t &cache = m_RenderCache[nCache];
	const int nMaxVertices = pRenderContext->GetMaxVerticesToRender( cache.m_pMaterial ), nMaxIndices = pRenderContext->GetMaxIndicesToRender();
	const auto StartBatch = [&]() -> Batch_t & { Batch_t &batch = batches[batches.AddToTail()]; batch.m_nVertCount = batch.m_nIndexCount = 0; return batch; };
	Batch_t *pBatch = &StartBatch();
	for ( CParticleCollection *pParticles : cache.m_ParticleCollections )
	{
		for ( int i = 0; i < pParticles->GetRendererCount(); i++ )
		{
			CParticleOperatorInstance *pOp = pParticles->GetRenderer( i );
			float flStrength;
			if ( !pParticles->CheckIfOperatorShouldRun( pOp, &flStrength ) )
				continue;
			for ( int nFirst = 0; nFirst < pParticles->m_nActiveParticles; )
			{
				int nVertices = 0, nIndices = 0;
				const int nCount = pOp->GetParticlesToRender( pParticles, pParticles->GetRendererContext( i ), nFirst,
					nMaxVertices - pBatch->m_nVertCount, nMaxIndices - pBatch->m_nIndexCount,
					&nVertices, &nIndices );
				if ( nCount > 0 )
				{
					pBatch->m_BatchStep.AddToTail( { pParticles, pOp, pParticles->GetRendererContext( i ), nFirst, nCount, nVertices } );
					pBatch->m_nVertCount += nVertices;
					pBatch->m_nIndexCount += nIndices;
					nFirst += nCount;
				}
				else if ( pBatch->m_BatchStep.IsEmpty() )
					break;
				else
					pBatch = &StartBatch();
			}
		}
	}
}

void CParticleSystemMgr::DrawRenderCache( bool bShadowDepth )
{
	if ( m_RenderCache.IsEmpty() )
		return;
	CMatRenderContextPtr pRenderContext( g_pMaterialSystem );
	if ( bShadowDepth && !m_pShadowDepthMaterial )
	{
		auto *pValues = new KeyValues( "SpriteCard" );
		pValues->SetInt( "$shadowdepth", 1 );
		m_pShadowDepthMaterial = g_pMaterialSystem->CreateMaterial( "particles/shared_shadow_depth", pValues );
	}
	for ( int i = 0; i < m_RenderCache.Count(); i++ )
	{
		CUtlVector< Batch_t > batches;
		BuildBatchList( i, pRenderContext, batches );
		IMaterial *pMaterial = bShadowDepth ? m_pShadowDepthMaterial : m_RenderCache[i].m_pMaterial;
		if ( IMaterialVar *pOrientation = FindVar( pMaterial, "$orientation" ) )
			pOrientation->SetIntValue( 0 );
		pRenderContext->Bind( pMaterial );
		for ( const Batch_t &batch : batches )
		{
			if ( !batch.m_nVertCount )
				continue;
			IMesh *pMesh = pRenderContext->GetDynamicMesh( true );
			CMeshBuilder meshBuilder;
			meshBuilder.Begin( pMesh, MATERIAL_TRIANGLES, batch.m_nVertCount, batch.m_nIndexCount );
			int nVertexOffset = 0;
			for ( const BatchStep_t &step : batch.m_BatchStep )
			{
				step.m_pRenderer->RenderUnsorted( step.m_pParticles, step.m_pContext, pRenderContext, meshBuilder, nVertexOffset,
					step.m_nFirstParticle, step.m_nParticleCount );
				nVertexOffset += step.m_nVertCount;
			}
			meshBuilder.End();
			pMesh->Draw();
#ifdef SDK2013
			TallyParticlesRendered( batch.m_nVertCount, batch.m_nIndexCount );
#endif
		}
	}
	ResetRenderCache();
}
