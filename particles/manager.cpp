// tfi 2026
#include "render.h"
#include "warning.h"

#include "bitmap/psheet.h"
#include "dmxloader/dmxloader.h"
#include "filesystem.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialvar.h"
#include "materialsystem/itexture.h"
#include "tier1/KeyValues.h"
#include "tier1/utlbuffer.h"
#include "tier2/tier2.h"
#include "vtf/vtf.h"

#include <cstring>
#include <experimental/scope>
#include <memory>
#include <random>
#include <set>

class CNullParticleSystemQuery final : public CBaseAppSystem< IParticleSystemQuery >
{
public:
	bool IsEditor() override { return false; }
	void GetLightingAtPoint( const Vector &, Color &tint ) override { tint.SetColor( 255, 255, 255, 255 ); }

	void TraceLine( const Vector &vecStart, const Vector &vecEnd, unsigned int, const IHandleEntity *, int, CBaseTrace *pTrace ) override
	{
		std::memset( static_cast< void * >( pTrace ), 0, sizeof( *pTrace ) );
		pTrace->startpos = vecStart;
		pTrace->endpos = vecEnd;
		pTrace->fraction = 1.0f;
	}

	bool IsPointInControllingObjectHitBox( CParticleCollection *, int, Vector, bool ) override { return false; }

	void GetRandomPointsOnControllingObjectHitBox( CParticleCollection *pParticles, int nControlPoint, int nCount, float, int,
		Vector *pPoints, Vector, Vector *pRelativePoints, int *pHitBoxes, int ) override
	{
		std::fill_n( pPoints, nCount, pParticles->ControlPoint( nControlPoint ).m_Position );
		if ( pRelativePoints )
			std::fill_n( pRelativePoints, nCount, Vector( 0, 0, 0 ) );
		if ( pHitBoxes )
			std::fill_n( pHitBoxes, nCount, -1 );
	}

	void TraceAgainstRayTraceEnv( int, const FourRays &, fltx4, fltx4, RayTracingResult *pResult, int32 ) const override
	{
		std::memset( static_cast< void * >( pResult ), 0, sizeof( *pResult ) );
		std::ranges::fill( pResult->HitIds, -1 );
		pResult->HitDistance = ReplicateX4( FLT_MAX );
	}

	void GetLocalPlayerEyeVectors( Vector *pForward, Vector *pRight, Vector *pUp ) override
	{
		pForward->Init( 1, 0, 0 );
		if ( pRight )
			pRight->Init( 0, -1, 0 );
		if ( pUp )
			pUp->Init( 0, 0, 1 );
	}

	int GetActivityCount() override { return 0; }
	float GetPixelVisibility( int *, const Vector &, float ) override { return 0; }
	void PreSimulate() override {}
	void PostSimulate() override {}
	void DebugDrawLine( const Vector &, const Vector &, int, int, int, bool, float ) override {}
	void DrawModel( void *, const matrix3x4_t &, CParticleCollection *, int, int, int, int, float, float, float, float, float ) override {}
	void UpdateProjectedTexture( const int, IMaterial *, Vector &, float, float, float, float, float, float, void *& ) override {}
};

// Lets editors treat the children of an effect like operators
class CChildParams final : public IParticleOperatorDefinition
{
public:
	const char *GetName() const override { return nullptr; }
	CParticleOperatorInstance *CreateInstance( const DmObjectId_t & ) const override { return nullptr; }
	ParticleOperatorId_t GetId() const override { return OPERATOR_GENERIC; }
	uint32 GetFilter() const override { return 0; }
	bool IsObsolete() const override { return false; }
	size_t GetClassSize() const { return sizeof( ParticleChildrenInfo_t ); }

	const DmxElementUnpackStructure_t *GetUnpackStructure() const override
	{
		static constinit DmxElementUnpackStructure_t s_Fields[] = {
			UnpackField( ^^ParticleChildrenInfo_t::m_flDelay, { "delay", "0.0" } ),
			UnpackField( ^^ParticleChildrenInfo_t::m_bEndCap, { "end cap effect", "0" } ),
			{},
		};
		return s_Fields;
	}
};

class CParticleSystemDictionary
{
public:
	CUtlStringMap< std::unique_ptr< CParticleSystemDefinition > > m_ByName;
	std::vector< std::unique_ptr< CParticleSystemDefinition > > m_ById;
};

static bool WriteDefinition( CParticleSystemDefinition *pDefinition, CUtlBuffer &buf, bool bPreventNameBasedLookup )
{
	if ( !pDefinition )
		return false;
	const CDMXContextHelper context( true );
	CDmxElement *pRoot = pDefinition->Write();
	pRoot->SetValue( "preventNameBasedLookup", bPreventNameBasedLookup );
	for ( const CDmxElement *pChild : pRoot->GetArray< CDmxElement * >( "children" ) )
		pChild->GetValue< CDmxElement * >( "child" )->SetValue( "preventNameBasedLookup", bPreventNameBasedLookup );
	const bool bWritten = SerializeDMX( buf, pRoot );
	CleanupDMX( pRoot );
	return bWritten;
}

void WarnOnce( std::string message )
{
	static std::set< std::string > s_Printed;
	const std::scoped_lock lock( g_SharedMutex );
	if ( s_Printed.insert( message ).second )
		Warning( "%s\n", message.c_str() );
}

// other static initialisers might want the manager so it goes first
[[gnu::init_priority( 101 )]] static CNullParticleSystemQuery s_NullQuery;
[[gnu::init_priority( 102 )]] static CParticleSystemMgr s_ParticleSystemMgr;
CParticleSystemMgr *g_pParticleSystemMgr = &s_ParticleSystemMgr;

CParticleSystemMgr::CParticleSystemMgr()
	: m_pParticleSystemDictionary( new CParticleSystemDictionary ), m_pQuery( &s_NullQuery ), m_bUsingDefaultQuery( true )
{
	m_bDidInit = false;
	m_bAllowPrecache = false;
	m_bShouldLoadSheets = true;
	m_pVisualizedParticles = nullptr;
	m_pShadowDepthMaterial = nullptr;
	m_flLastSimulationTime = 0;
	m_flLastSimulationDuration = 0;
	m_flFallbackBase = 0;
	m_flFallbackMultiplier = 1;
	m_flSimFallbackBaseMultiplier = 1;
	m_flSimThresholdMs = std::numeric_limits< float >::infinity();
	m_nCPULevel = m_nGPULevel = 0;
#ifdef SDK2013
	m_nParticleIndexCount = m_nParticleVertexCount = 0;
	m_fParticleCountScaling = 1;
	m_bFrameWarningNeeded = false;
	std::ranges::fill( m_nParticleVertexCountHistory, 0 );
#endif
}

CParticleSystemMgr::~CParticleSystemMgr()
{
	FlushAllSheets();
	delete m_pParticleSystemDictionary;
}

bool CParticleSystemMgr::Init( IParticleSystemQuery *pQuery, bool bAllowPrecache )
{
	if ( m_bUsingDefaultQuery && pQuery )
	{
		m_pQuery = pQuery;
		m_bUsingDefaultQuery = false;
	}
	m_bAllowPrecache = bAllowPrecache;
	m_bDidInit = true;
	return true;
}

void CParticleSystemMgr::AddBuiltinSimulationOperators()
{
	if ( m_ParticleOperators[FUNCTION_OPERATOR].IsEmpty() )
	{
		RegisterSimulationOperators( this );
		RegisterEmitters( this );
		RegisterInitializers( this );
		RegisterForces( this );
		RegisterConstraints( this );
		static CChildParams s_Children;
		AddParticleOperator( FUNCTION_CHILDREN, &s_Children );
	}
}

void CParticleSystemMgr::AddBuiltinRenderingOperators()
{
	if ( m_ParticleOperators[FUNCTION_RENDERER].IsEmpty() )
		RegisterRenderers( this );
}

void CParticleSystemMgr::AddParticleOperator( ParticleFunctionType_t nType, IParticleOperatorDefinition *pDefinition )
{
	m_ParticleOperators[nType].AddToTail( pDefinition );
}

CUtlVector< IParticleOperatorDefinition * > &CParticleSystemMgr::GetAvailableParticleOperatorList( ParticleFunctionType_t nType )
{
	return m_ParticleOperators[nType];
}

static bool ForEachDefinition( CUtlBuffer &buf, const char *pFileName, bool bDecommitTempMemory, auto callback )
{
	const CDMXContextHelper context( bDecommitTempMemory );
	CDmxElement *pRoot = nullptr;
	if ( !UnserializeDMX( buf, &pRoot, pFileName ) || !pRoot )
	{
		Warning( "%s is not a particle file\n", pFileName );
		return false;
	}
	const std::experimental::scope_exit cleanup( [&] { CleanupDMX( pRoot ); } );

	std::vector< CDmxElement * > pending;
	if ( !V_stricmp( pRoot->GetTypeString(), "DmeParticleSystemDefinition" ) )
		pending.push_back( pRoot );
	else if ( const CDmxAttribute *pList = pRoot->GetAttribute( "particleSystemDefinitions" ); pList && pList->GetType() == AT_ELEMENT_ARRAY )
		pending.append_range( pList->GetArray< CDmxElement * >() );
	else
	{
		Warning( "%s contains no particle systems\n", pFileName );
		return false;
	}

	std::set< CDmxElement * > seen;
	while ( !pending.empty() )
	{
		CDmxElement *pElement = pending.back();
		pending.pop_back();
		if ( !pElement || V_stricmp( pElement->GetTypeString(), "DmeParticleSystemDefinition" ) || !seen.insert( pElement ).second )
			continue;

		callback( pElement );
		for ( const CDmxElement *pChild : pElement->GetArray< CDmxElement * >( "children" ) )
		{
			if ( pChild )
				pending.push_back( pChild->GetValue< CDmxElement * >( "child" ) );
		}
	}
	return true;
}

static bool ReadGameFile( const char *pFileName, CUtlBuffer &buf )
{
	if ( pFileName && g_pFullFileSystem && g_pFullFileSystem->ReadFile( pFileName, "GAME", buf ) )
		return true;
	Warning( "Particle file %s cannot be read\n", pFileName ? pFileName : "" );
	return false;
}

bool CParticleSystemMgr::ReadParticleConfigFile( const char *pFileName, bool bPrecache, bool bDecommitTempMemory )
{
	const bool bPrecacheAll = pFileName && *pFileName == '!';
	CUtlBuffer buf;
	return ReadGameFile( pFileName + bPrecacheAll, buf )
		&& ReadParticleDefinitions( buf, pFileName + bPrecacheAll, bPrecache || bPrecacheAll, bDecommitTempMemory );
}

bool CParticleSystemMgr::ReadParticleConfigFile( CUtlBuffer &buf, bool bPrecache, bool bDecommitTempMemory, const char *pFileName )
{
	return ReadParticleDefinitions( buf, pFileName ? pFileName : "<buffer>", bPrecache, bDecommitTempMemory );
}

bool CParticleSystemMgr::ReadParticleDefinitions( CUtlBuffer &buf, const char *pFileName, bool bPrecache, bool bDecommitTempMemory )
{
	std::vector< CUtlString > names;
	const bool bRead = ForEachDefinition( buf, pFileName, bDecommitTempMemory, [&]( CDmxElement *pElement )
	{
		AddParticleSystem( pElement );
		if ( !pElement->GetValue< bool >( "preventNameBasedLookup" ) )
			names.push_back( pElement->GetName() );
	} );
	for ( const CUtlString &name : names )
	{
		CParticleSystemDefinition *pDefinition = FindParticleSystem( name );
		if ( !bPrecache || !pDefinition )
			continue;
		pDefinition->m_bAlwaysPrecache = true;
		if ( m_bAllowPrecache )
			pDefinition->Precache();
	}
	return bRead;
}

void CParticleSystemMgr::DecommitTempMemory()
{
	DecommitDMXMemory();
}

void CParticleSystemMgr::GetParticleSystemsInBuffer( CUtlBuffer &buf, CUtlVector< CUtlString > *pNames )
{
	ForEachDefinition( buf, "<buffer>", true, [&]( const CDmxElement *pElement ) { pNames->AddToTail( pElement->GetName() ); } );
}

void CParticleSystemMgr::GetParticleSystemsInFile( const char *pFileName, CUtlVector< CUtlString > *pNames )
{
	CUtlBuffer buf;
	if ( ReadGameFile( pFileName, buf ) )
		GetParticleSystemsInBuffer( buf, pNames );
}

void GetParticleManifest( CUtlVector< CUtlString > &list )
{
	GetParticleManifest( list, "particles/particles_manifest.txt" );
}

void GetParticleManifest( CUtlVector< CUtlString > &list, const char *pFile )
{
	KeyValuesAD manifest( "manifest" );
	if ( !g_pFullFileSystem || !manifest->LoadFromFile( g_pFullFileSystem, pFile, "GAME" ) )
	{
		Warning( "Particle manifest %s cannot be read\n", pFile );
		return;
	}
	FOR_EACH_SUBKEY( manifest, pKey )
	{
		if ( !V_stricmp( pKey->GetName(), "file" ) )
			list.AddToTail( pKey->GetString() );
		else
			Warning( "Particle manifest %s has an unknown key %s\n", pFile, pKey->GetName() );
	}
}

bool CParticleSystemMgr::WriteParticleConfigFile( const char *pName, CUtlBuffer &buf, bool bPreventNameBasedLookup )
{
	return WriteDefinition( FindParticleSystem( pName ), buf, bPreventNameBasedLookup );
}

bool CParticleSystemMgr::WriteParticleConfigFile( const DmObjectId_t &id, CUtlBuffer &buf, bool bPreventNameBasedLookup )
{
	return WriteDefinition( FindParticleSystem( id ), buf, bPreventNameBasedLookup );
}

void CParticleSystemMgr::AddParticleSystem( CDmxElement *pElement )
{
	auto pDefinition = std::make_unique< CParticleSystemDefinition >();
	pDefinition->Read( pElement );
	if ( pElement->GetValue< bool >( "preventNameBasedLookup" ) )
	{
		auto &definitions = m_pParticleSystemDictionary->m_ById;
		const auto old = std::ranges::find_if( definitions, [&]( auto &p ) { return p->GetId() == pDefinition->GetId(); } );
		if ( old != definitions.end() )
			*old = std::move( pDefinition );
		else
			definitions.push_back( std::move( pDefinition ) );
	}
	else
		m_pParticleSystemDictionary->m_ByName[pDefinition->GetName()] = std::move( pDefinition );
}

const DmxElementUnpackStructure_t *CParticleSystemMgr::GetParticleSystemDefinitionUnpackStructure()
{
	using Def = CParticleSystemDefinition;
	static constinit DmxElementUnpackStructure_t s_Fields[] = {
		UnpackField( ^^Def::m_nMaxParticles, { "max_particles", "1000" } ),
		UnpackField( ^^Def::m_nInitialParticles, { "initial_particles", "0" } ),
		UnpackField( ^^Def::m_pszMaterialName, { "material", "vgui/white", "vmtPicker" } ),
		UnpackField( ^^Def::m_BoundingBoxMin, { "bounding_box_min", "-10 -10 -10" } ),
		UnpackField( ^^Def::m_BoundingBoxMax, { "bounding_box_max", "10 10 10" } ),
		UnpackField( ^^Def::m_flCullRadius, { "cull_radius", "0" } ),
		UnpackField( ^^Def::m_flCullFillCost, { "cull_cost", "1" } ),
		UnpackField( ^^Def::m_nCullControlPoint, { "cull_control_point", "0" } ),
		UnpackField( ^^Def::m_pszCullReplacementName, { "cull_replacement_definition", "" } ),
		UnpackField( ^^Def::m_pszFallbackReplacementName, { "fallback replacement definition", "" } ),
		UnpackField( ^^Def::m_nFallbackMaxCount, { "fallback max count", "-1" } ),
		UnpackField( ^^Def::m_flConstantRadius, { "radius", "5" } ),
		UnpackField( ^^Def::m_ConstantColor, { "color", "255 255 255 255" } ),
		UnpackField( ^^Def::m_flConstantRotation, { "rotation", "0" } ),
		UnpackField( ^^Def::m_flConstantRotationSpeed, { "rotation_speed", "0" } ),
		UnpackField( ^^Def::m_ConstantNormal, { "normal", "0 0 1" } ),
		UnpackField( ^^Def::m_nConstantSequenceNumber, { "sequence_number", "0", "sheetsequencepicker" } ),
		UnpackField( ^^Def::m_nConstantSequenceNumber1, { "sequence_number 1", "0", "sheetsequencepicker_second" } ),
		UnpackField( ^^Def::m_nGroupID, { "group id", "0" } ),
		UnpackField( ^^Def::m_flMaximumTimeStep, { "maximum time step", "0.1" } ),
		UnpackField( ^^Def::m_flMaximumSimTime, { "maximum sim tick rate", "0.0" } ),
		UnpackField( ^^Def::m_flMinimumSimTime, { "minimum sim tick rate", "0.0" } ),
		UnpackField( ^^Def::m_nMinimumFrames, { "minimum rendered frames", "0" } ),
		UnpackField( ^^Def::m_nSkipRenderControlPoint, { "control point to disable rendering if it is the camera", "-1" } ),
		UnpackField( ^^Def::m_nAllowRenderControlPoint, { "control point to only enable rendering if it is the camera", "-1" } ),
		UnpackField( ^^Def::m_flMaxDrawDistance, { "maximum draw distance", "100000.0" } ),
		UnpackField( ^^Def::m_flNoDrawTimeToGoToSleep, { "time to sleep when not drawn", "8" } ),
		UnpackField( ^^Def::m_bShouldSort, { "Sort particles", "1" } ),
		UnpackField( ^^Def::m_bShouldBatch, { "batch particle systems", "0" } ),
		UnpackField( ^^Def::m_bViewModelEffect, { "view model effect", "0" } ),
		UnpackField( ^^Def::m_bScreenSpaceEffect, { "screen space effect", "0" } ),
		UnpackField( ^^Def::m_bDrawThroughLeafSystem, { "draw through leafsystem", "1" } ),
		UnpackField( ^^Def::m_flAggregateRadius, { "aggregation radius", "0" } ),
		UnpackField( ^^Def::m_nAggregationMinAvailableParticles, { "minimum free particles to aggregate", "0" } ),
		UnpackField( ^^Def::m_flMinimumTimeStep, { "minimum simulation time step", "0" } ),
		UnpackField( ^^Def::m_nMinCPULevel, { "minimum CPU level", "0" } ),
		UnpackField( ^^Def::m_nMinGPULevel, { "minimum GPU level", "0" } ),
		UnpackField( ^^Def::m_flStopSimulationAfterTime, { "freeze simulation after time", "1000000000" } ),
		{},
	};
	return s_Fields;
}

int CParticleSystemMgr::GetParticleSystemCount()
{
	return m_pParticleSystemDictionary->m_ByName.GetNumStrings();
}

const char *CParticleSystemMgr::GetParticleSystemNameFromIndex( ParticleSystemHandle_t hSystem )
{
	return hSystem >= 0 && hSystem < GetParticleSystemCount() ? m_pParticleSystemDictionary->m_ByName.String( hSystem ) : "Unknown";
}

ParticleSystemHandle_t CParticleSystemMgr::GetParticleSystemIndex( const char *pName )
{
	// looking for a name writes to the table... ????????
	const std::scoped_lock lock( g_SharedMutex );
	return pName ? m_pParticleSystemDictionary->m_ByName.Find( pName ) : UTL_INVAL_SYMBOL;
}

ParticleSystemHandle_t CParticleSystemMgr::FindOrAddParticleSystemIndex( const char *pName )
{
	return pName ? m_pParticleSystemDictionary->m_ByName.AddString( pName ) : UTL_INVAL_SYMBOL;
}

CParticleSystemDefinition *CParticleSystemMgr::FindParticleSystem( ParticleSystemHandle_t hSystem )
{
	return hSystem >= 0 && hSystem < GetParticleSystemCount() ? m_pParticleSystemDictionary->m_ByName[UtlSymId_t( hSystem )].get() : nullptr;
}

CParticleSystemDefinition *CParticleSystemMgr::FindParticleSystem( const char *pName )
{
	return FindParticleSystem( GetParticleSystemIndex( pName ) );
}

CParticleSystemDefinition *CParticleSystemMgr::FindParticleSystem( const DmObjectId_t &id )
{
	for ( auto &pDefinition : m_pParticleSystemDictionary->m_ById )
	{
		if ( pDefinition->GetId() == id )
			return pDefinition.get();
	}
	return nullptr;
}

CParticleCollection *CParticleSystemMgr::CreateParticleCollection( const char *pName, float flDelay, int nRandomSeed )
{
	const ParticleSystemHandle_t hSystem = GetParticleSystemIndex( pName );
	if ( !FindParticleSystem( hSystem ) )
	{
		WarnOnce( std::format( "Particle system \"{}\" does not exist", pName ? pName : "" ) );
		return nullptr;
	}
	return CreateParticleCollection( hSystem, flDelay, nRandomSeed );
}

CParticleCollection *CParticleSystemMgr::CreateParticleCollection( ParticleSystemHandle_t hSystem, float flDelay, int nRandomSeed )
{
	CParticleSystemDefinition *pDefinition = FindParticleSystem( hSystem );
	if ( !pDefinition )
	{
		WarnOnce( std::format( "Particle system \"{}\" does not exist", GetParticleSystemNameFromIndex( hSystem ) ) );
		return nullptr;
	}
	auto *pParticles = new CParticleCollection;
	pParticles->Init( pDefinition, flDelay, nRandomSeed );
	return pParticles;
}

CParticleCollection *CParticleSystemMgr::CreateParticleCollection( const DmObjectId_t &id, float flDelay, int nRandomSeed )
{
	CParticleSystemDefinition *pDefinition = FindParticleSystem( id );
	if ( !pDefinition )
	{
		WarnOnce( "A particle system that was asked for by id does not exist" );
		return nullptr;
	}
	auto *pParticles = new CParticleCollection;
	pParticles->Init( pDefinition, flDelay, nRandomSeed );
	return pParticles;
}

bool CParticleSystemMgr::IsParticleSystemDefined( const char *pName )
{
	return FindParticleSystem( pName );
}

bool CParticleSystemMgr::IsParticleSystemDefined( const DmObjectId_t &id )
{
	return FindParticleSystem( id );
}

// Negative numbers count down from -1 in the list of the client
static ParticleSystemHandle_t *PrecachedHandle( CUtlVector< ParticleSystemHandle_t > &shared, CUtlVector< ParticleSystemHandle_t > &client, int nIndex )
{
	auto &list = nIndex >= 0 ? shared : client;
	const int nPlace = nIndex >= 0 ? nIndex : ~nIndex;
	return list.IsValidIndex( nPlace ) ? &list[nPlace] : nullptr;
}

void CParticleSystemMgr::PrecacheParticleSystem( int nIndex, const char *pName )
{
	if ( !pName || !*pName )
		return;
	if ( !FindParticleSystem( pName ) )
	{
		Warning( "Particle system \"%s\" cannot be precached because it does not exist\n", pName );
		pName = "error";
	}
	auto &list = nIndex >= 0 ? m_PrecacheLookup : m_ClientPrecacheLookup;
	while ( !PrecachedHandle( m_PrecacheLookup, m_ClientPrecacheLookup, nIndex ) )
		list.AddToTail( UTL_INVAL_SYMBOL );
	*PrecachedHandle( m_PrecacheLookup, m_ClientPrecacheLookup, nIndex ) = GetParticleSystemIndex( pName );
	if ( CParticleSystemDefinition *pDefinition = FindParticleSystem( pName ); pDefinition && m_bAllowPrecache )
		pDefinition->Precache();
}

CParticleSystemDefinition *CParticleSystemMgr::FindPrecachedParticleSystem( int nIndex )
{
	const ParticleSystemHandle_t *pHandle = PrecachedHandle( m_PrecacheLookup, m_ClientPrecacheLookup, nIndex );
	return pHandle ? FindParticleSystem( *pHandle ) : nullptr;
}

void CParticleSystemMgr::UncacheAllParticleSystems()
{
	m_PrecacheLookup.RemoveAll();
	m_ClientPrecacheLookup.RemoveAll();
	for ( int i = 0; i < GetParticleSystemCount(); i++ )
	{
		if ( CParticleSystemDefinition *pDefinition = FindParticleSystem( ParticleSystemHandle_t( i ) ) )
			pDefinition->Uncache();
	}
	for ( auto &pDefinition : m_pParticleSystemDictionary->m_ById )
		pDefinition->Uncache();
	FlushAllSheets();
}

void CParticleSystemMgr::RecreateDictionary()
{
	UncacheAllParticleSystems();
	delete std::exchange( m_pParticleSystemDictionary, new CParticleSystemDictionary );
}

void CParticleSystemMgr::LevelShutdown()
{
	ResetRenderCache();
}

void CParticleSystemMgr::FrameUpdate()
{
}

void CParticleSystemMgr::ShouldLoadSheets( bool bLoadSheets )
{
	m_bShouldLoadSheets = bLoadSheets;
}

CSheet *CParticleSystemMgr::FindOrLoadSheet( CParticleSystemDefinition *pDefinition )
{
	if ( pDefinition->IsSheetSymbolCached() )
		return pDefinition->GetSheetSymbol().IsValid() ? m_SheetList[pDefinition->GetSheetSymbol()] : nullptr;

	IMaterial *pMaterial = pDefinition->GetMaterial();
	if ( !m_bShouldLoadSheets || !pMaterial )
		return nullptr;
	IMaterialVar *pVar = FindVar( pMaterial, "$basetexture" );
	ITexture *pTexture = pVar && pVar->IsTexture() ? pVar->GetTextureValue() : nullptr;
	if ( !pTexture || pTexture->IsError() )
	{
		pDefinition->CacheSheetSymbol( UTL_INVAL_SYMBOL );
		return nullptr;
	}

	if ( !m_SheetList.Defined( pTexture->GetName() ) )
	{
		size_t nBytes = 0;
		const void *pData = pTexture->GetResourceData( VTF_RSRC_SHEET, &nBytes );
		CUtlBuffer buf( pData, nBytes, CUtlBuffer::READ_ONLY );
		m_SheetList[pTexture->GetName()] = pData ? new CSheet( buf ) : nullptr;
	}
	pDefinition->CacheSheetSymbol( m_SheetList.Find( pTexture->GetName() ) );
	return m_SheetList[pTexture->GetName()];
}

void CParticleSystemMgr::FlushAllSheets()
{
	m_SheetList.PurgeAndDeleteElements();
	for ( int i = 0; i < GetParticleSystemCount(); i++ )
	{
		if ( CParticleSystemDefinition *pDefinition = FindParticleSystem( ParticleSystemHandle_t( i ) ) )
			pDefinition->InvalidateSheetSymbol();
	}
	for ( auto &pDefinition : m_pParticleSystemDictionary->m_ById )
		pDefinition->InvalidateSheetSymbol();
}

bool CParticleSystemMgr::OverrideEffectParameter( const char *pEffect, const char *pOperator, const char *pParameter, const char *pValue )
{
	const auto Fail = []( const char *pszWhat, const char *pszName )
	{
		Warning( "Cannot override a particle parameter: there is no %s \"%s\"\n", pszWhat, pszName );
		return false;
	};
	CParticleSystemDefinition *pDefinition = FindParticleSystem( pEffect );
	if ( !pDefinition )
		return Fail( "effect", pEffect );
	CParticleOperatorInstance *pOp = pDefinition->FindOperatorByName( pOperator );
	if ( !pOp )
		return Fail( "operator", pOperator );
	const DmxElementUnpackStructure_t *pField = pOp->GetDefinition()->GetUnpackStructure();
	while ( pField->m_pAttributeName && V_stricmp( pField->m_pAttributeName, pParameter ) )
		pField++;
	if ( !pField->m_pAttributeName )
		return Fail( "parameter", pParameter );
	if ( !SetFromText( pOp, *pField, pValue ) )
		return Fail( "way to read the value", pValue );
	pOp->InitParams( pDefinition );
	return true;
}

static constexpr const char *k_AttributeNames[] = {
	"XYZ", "LIFE_DURATION", "PREV_XYZ", "RADIUS", "ROTATION", "ROTATION_SPEED", "TINT_RGB", "ALPHA", "CREATION_TIME",
	"SEQUENCE_NUMBER", "TRAIL_LENGTH", "PARTICLE_ID", "YAW", "SEQUENCE_NUMBER1", "HITBOX_INDEX", "HITBOX_RELATIVE_XYZ",
	"ALPHA2", "TRACE_P0", "TRACE_P1", "TRACE_HIT_T", "TRACE_HIT_NORMAL", "NORMAL", "GLOW_RGB", "GLOW_ALPHA",
	"CONTROL_POINT_INDEX",
};

int CParticleSystemMgr::GetParticleAttributeByName( const char *pName ) const
{
	for ( int i = 0; pName && i < MAX_PARTICLE_ATTRIBUTES; i++ )
	{
		if ( !V_stricmp( k_AttributeNames[i], pName ) )
			return i;
	}
	return -1;
}

const char *CParticleSystemMgr::GetParticleAttributeName( int nAttribute ) const
{
	return nAttribute >= 0 && nAttribute < MAX_PARTICLE_ATTRIBUTES ? k_AttributeNames[nAttribute] : "unknown";
}

EAttributeDataType CParticleSystemMgr::GetParticleAttributeDataType( int nAttribute ) const
{
	contract_assert( nAttribute >= 0 && nAttribute < MAX_PARTICLE_ATTRIBUTES );
	return IsVectorAttribute( nAttribute ) ? ATTRDATATYPE_4V : IsIntAttribute( nAttribute ) ? ATTRDATATYPE_INT : ATTRDATATYPE_FLOAT;
}

const char *CParticleSystemMgr::GetParticleFieldName( int nField ) const
{
	static constexpr const char *k_Labels[MAX_PARTICLE_ATTRIBUTES] = { "Position", "Life Duration", "Position Previous", "Radius", "Roll", "Roll Speed", "Color", "Alpha",
		"Creation Time", "Sequence Number", "Trail Length", "Particle ID", "Yaw", "Sequence Number 1", "Hitbox Index", nullptr, "Alpha Alternate",
		nullptr, nullptr, nullptr, nullptr, "Normal", "Glow RGB", "Glow Alpha" }; // Normal and Glow are ASW, won't appear in TF2 PET
	return nField >= 0 && nField < MAX_PARTICLE_ATTRIBUTES ? k_Labels[nField] : nullptr;
}

const char *CParticleSystemMgr::GetFilterName( ParticleFilterType_t nFilter ) const
{
	static constexpr const char *k_Labels[FILTER_COUNT] = { "All", "Position and Velocity", "Life Duration", "Parameter Remapping", "Rotation", "Size", "Color and Opacity",
		"Animation Sequence", "Hitbox", "Normal", "Control Points" };
	return nFilter >= 0 && nFilter < FILTER_COUNT ? k_Labels[nFilter] : "";
}

void CParticleSystemMgr::DumpParticleList( const char *pNameSubstring )
{
	for ( int i = 0; i < GetParticleSystemCount(); i++ )
	{
		CParticleSystemDefinition *pDefinition = FindParticleSystem( ParticleSystemHandle_t( i ) );
		if ( !pDefinition || ( pNameSubstring && !V_stristr( pDefinition->GetName(), pNameSubstring ) ) )
			continue;
		for ( CParticleCollection *p = pDefinition->FirstCollection(); p; p = p->GetNextCollectionUsingSameDef() )
			Msg( "%s: age %.2f, %d particles around %.0f %.0f %.0f\n",
				pDefinition->GetName(), p->m_flCurTime, p->m_nActiveParticles, p->m_Center.x, p->m_Center.y, p->m_Center.z );
	}
}

void CParticleSystemMgr::CommitProfileInformation( bool )
{
}

void CParticleSystemMgr::DumpProfileInformation()
{
}

static constexpr int k_nTooManyVertices = 50000;
static constexpr int k_nThrottleFrom = 20000;
static constexpr int k_nThrottleTo = 40000;

void CParticleSystemMgr::SetLastSimulationTime( float flTime )
{
	m_flLastSimulationTime = flTime;
#ifdef SDK2013
	std::shift_right( std::begin( m_nParticleVertexCountHistory ), std::end( m_nParticleVertexCountHistory ), 1 );
	m_nParticleVertexCountHistory[0] = std::exchange( m_nParticleVertexCount, 0 );
	m_nParticleIndexCount = 0;
	const float flOver = float( Debug_GetTotalParticleCount() - k_nThrottleFrom ) / ( k_nThrottleTo - k_nThrottleFrom );
	m_fParticleCountScaling = 1 - std::clamp( flOver, 0.0f, 1.0f );
#endif
}

float CParticleSystemMgr::GetLastSimulationTime() const
{
	return m_flLastSimulationTime;
}

#ifdef SDK2013
int CParticleSystemMgr::Debug_GetTotalParticleCount() const
{
	return std::ranges::max( m_nParticleVertexCountHistory );
}

bool CParticleSystemMgr::Debug_FrameWarningNeededTestAndReset()
{
	return std::exchange( m_bFrameWarningNeeded, false );
}

float CParticleSystemMgr::ParticleThrottleScaling() const
{
	return m_fParticleCountScaling;
}

bool CParticleSystemMgr::ParticleThrottleRandomEnable() const
{
	thread_local std::minstd_rand s_Random;
	return std::generate_canonical< float, 24 >( s_Random ) < m_fParticleCountScaling;
}

void CParticleSystemMgr::TallyParticlesRendered( int nVertices, int nIndices )
{
	m_nParticleVertexCount += nVertices;
	m_nParticleIndexCount += nIndices;
	m_bFrameWarningNeeded |= m_nParticleVertexCount > k_nTooManyVertices;
}
#endif

void CParticleSystemMgr::SetLastSimulationDuration( float flDuration )
{
	m_flLastSimulationDuration = flDuration;
}

float CParticleSystemMgr::GetLastSimulationDuration() const
{
	return m_flLastSimulationDuration;
}

void CParticleSystemMgr::SetFallbackParameters( float flBase, float flMultiplier, float flSimFallbackBaseMultiplier, float flSimThresholdMs )
{
	m_flFallbackBase = flBase;
	m_flFallbackMultiplier = flMultiplier;
	m_flSimFallbackBaseMultiplier = flSimFallbackBaseMultiplier;
	m_flSimThresholdMs = flSimThresholdMs;
}

float CParticleSystemMgr::GetFallbackBase() const
{
	return m_flFallbackBase;
}

float CParticleSystemMgr::GetFallbackMultiplier() const
{
	return m_flFallbackMultiplier;
}

float CParticleSystemMgr::GetSimFallbackThresholdMs() const
{
	return m_flSimThresholdMs;
}

float CParticleSystemMgr::GetSimFallbackBaseMultiplier() const
{
	return m_flSimFallbackBaseMultiplier;
}

void CParticleSystemMgr::SetSystemLevel( int nCPULevel, int nGPULevel )
{
	m_nCPULevel = nCPULevel;
	m_nGPULevel = nGPULevel;
}

int CParticleSystemMgr::GetParticleCPULevel() const
{
	return m_nCPULevel;
}

int CParticleSystemMgr::GetParticleGPULevel() const
{
	return m_nGPULevel;
}
