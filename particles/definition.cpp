// tfi 2026
#include "operator.h"
#include "warning.h"

#include "materialsystem/imaterial.h"
#include "tier2/tier2.h"

#include <charconv>
#include <cmath>
#include <cstring>
#include <map>
#include <ranges>

// Older files still use these names
static constexpr std::pair< const char *, const char * > k_RenamedOperators[] = {
	{ "alpha_fade", "Alpha Fade and Decay" },
	{ "alpha_fade_in_random", "Alpha Fade In Random" },
	{ "alpha_fade_out_random", "Alpha Fade Out Random" },
	{ "basic_movement", "Movement Basic" },
	{ "color_fade", "Color Fade" },
	{ "controlpoint_light", "Color Light From Control Point" },
	{ "Dampen Movement Relative to Control Point", "Movement Dampen Relative to Control Point" },
	{ "Distance Between Control Points Scale", "Remap Distance Between Two Control Points to Scalar" },
	{ "Distance to Control Points Scale", "Remap Distance to Control Point to Scalar" },
	{ "lifespan_decay", "Lifespan Decay" },
	{ "lock to bone", "Movement Lock to Bone" },
	// not our typo
	{ "postion_lock_to_controlpoint", "Movement Lock to Control Point" },
	{ "maintain position along path", "Movement Maintain Position Along Path" },
	{ "Match Particle Velocities", "Movement Match Particle Velocities" },
	{ "Max Velocity", "Movement Max Velocity" },
	{ "noise", "Noise Scalar" },
	{ "vector noise", "Noise Vector" },
	{ "oscillate_scalar", "Oscillate Scalar" },
	{ "oscillate_vector", "Oscillate Vector" },
	{ "Orient Rotation to 2D Direction", "Rotation Orient to 2D Direction" },
	{ "radius_scale", "Radius Scale" },
	{ "Random Cull", "Cull Random" },
	{ "remap_scalar", "Remap Scalar" },
	{ "rotation_movement", "Rotation Basic" },
	{ "rotation_spin", "Rotation Spin Roll" },
	{ "rotation_spin yaw", "Rotation Spin Yaw" },
	{ "alpha_random", "Alpha Random" },
	{ "color_random", "Color Random" },
	{ "create from parent particles", "Position From Parent Particles" },
	{ "Create In Hierarchy", "Position In CP Hierarchy" },
	{ "random position along path", "Position Along Path Random" },
	{ "random position on model", "Position on Model Random" },
	{ "sequential position along path", "Position Along Path Sequential" },
	{ "position_offset_random", "Position Modify Offset Random" },
	{ "position_warp_random", "Position Modify Warp Random" },
	{ "position_within_box", "Position Within Box Random" },
	{ "position_within_sphere", "Position Within Sphere Random" },
	{ "Inherit Velocity", "Velocity Inherit from Control Point" },
	{ "Initial Repulsion Velocity", "Velocity Repulse from World" },
	{ "Initial Velocity Noise", "Velocity Noise" },
	{ "Initial Scalar Noise", "Remap Noise to Scalar" },
	{ "Lifespan from distance to world", "Lifetime from Time to Impact" },
	{ "Pre-Age Noise", "Lifetime Pre-Age Noise" },
	{ "lifetime_random", "Lifetime Random" },
	{ "radius_random", "Radius Random" },
	{ "random yaw", "Rotation Yaw Random" },
	{ "Randomly Flip Yaw", "Rotation Yaw Flip Random" },
	{ "rotation_random", "Rotation Random" },
	{ "rotation_speed_random", "Rotation Speed Random" },
	{ "sequence_random", "Sequence Random" },
	{ "second_sequence_random", "Sequence Two Random" },
	{ "trail_length_random", "Trail Length Random" },
	{ "velocity_random", "Velocity Random" },
};

static constexpr const char k_szStrengthMax[] = "operator strength random scale max";
static constexpr const char k_szStrengthMaxAlias[] = "operator time strength random scale max";

static const char *CurrentOperatorName( const char *pszName )
{
	for ( const auto &[pszOld, pszNew] : k_RenamedOperators )
	{
		if ( !V_stricmp( pszName, pszOld ) )
			return pszNew;
	}
	return pszName;
}

template < class T >
static T ParseText( const char *pszText )
{
	std::array< double, 4 > values {};
	for ( auto [flValue, word] : std::views::zip( values, std::views::split( std::string_view( pszText ), ' ' ) ) )
		std::from_chars( word.data(), word.data() + word.size(), flValue );
	const auto [x, y, z, w] = values;
	if constexpr ( std::is_arithmetic_v< T > )
		return T( x );
	else if constexpr ( std::is_same_v< T, Vector > )
		return Vector( x, y, z );
	else
		return T( x, y, z, w );
}

template < class T >
static T OnlyFinite( T value )
{
	if constexpr ( requires { value.IsValid(); } )
		return value.IsValid() ? value : T( ParseText< T >( "" ) );
	else if constexpr ( std::is_same_v< T, float > )
		return std::isfinite( value ) ? value : 0;
	else
		return value;
}

bool SetFromText( void *pData, const DmxElementUnpackStructure_t &field, const char *pszText )
{
	void *pField = static_cast< std::byte * >( pData ) + field.m_nOffset;
	if ( field.m_AttributeType == AT_STRING )
	{
		*std::format_to_n( static_cast< char * >( pField ), field.m_nSize - 1, "{}", pszText ).out = 0;
		return true;
	}
	if ( !std::ranges::all_of( std::string_view( pszText ), []( char ch ) { return std::string_view( "0123456789+-.eE " ).contains( ch ); } ) || !*pszText )
		return false;
	template for ( constexpr auto type : { ^^int, ^^float, ^^bool, ^^Color, ^^Vector, ^^Vector4D } )
	{
		using Value_t = [: type :];
		if ( field.m_AttributeType == DmxTypeOf( type ) )
			std::fill_n( static_cast< Value_t * >( pField ), field.m_nSize / sizeof( Value_t ), OnlyFinite( ParseText< Value_t >( pszText ) ) );
	}
	return true;
}

static void Pack( CDmxElement *pElement, const void *pData, const DmxElementUnpackStructure_t *pFields )
{
	for ( ; pFields->m_pAttributeName; pFields++ )
	{
		const void *pField = static_cast< const std::byte * >( pData ) + pFields->m_nOffset;
		if ( pFields->m_AttributeType == AT_STRING )
			pElement->SetValue( pFields->m_pAttributeName, static_cast< const char * >( pField ) );
		template for ( constexpr auto type : { ^^int, ^^float, ^^bool, ^^Color, ^^Vector, ^^Vector4D } )
		{
			if ( pFields->m_AttributeType == DmxTypeOf( type ) )
				pElement->SetValue( pFields->m_pAttributeName, *static_cast< const typename [: type :] * >( pField ) );
		}
	}
}

// capital letters differ between files
static const CDmxAttribute *FindAttribute( const CDmxElement *pElement, const DmxElementUnpackStructure_t &field )
{
	const auto Fits = [&]( const CDmxAttribute *pAttribute ) { return pAttribute && pAttribute->GetType() == field.m_AttributeType; };
	if ( const CDmxAttribute *pAttribute = pElement->GetAttribute( field.m_pAttributeName ) )
		return Fits( pAttribute ) ? pAttribute : nullptr;
	for ( int i = 0; i < pElement->AttributeCount(); i++ )
	{
		if ( Fits( pElement->GetAttribute( i ) ) && !V_stricmp( pElement->GetAttribute( i )->GetName(), field.m_pAttributeName ) )
			return pElement->GetAttribute( i );
	}
	return nullptr;
}

static void Unpack( const CDmxElement *pElement, void *pData, const DmxElementUnpackStructure_t *pFields )
{
	for ( ; pFields->m_pAttributeName; pFields++ )
	{
		void *pField = static_cast< std::byte * >( pData ) + pFields->m_nOffset;
		const CDmxAttribute *pAttribute = FindAttribute( pElement, *pFields );
		if ( pFields->m_AttributeType == AT_STRING )
			*std::format_to_n( static_cast< char * >( pField ), pFields->m_nSize - 1, "{}",
				pAttribute ? pAttribute->GetValueString() : pFields->m_pDefaultString ).out = 0;
		template for ( constexpr auto type : { ^^int, ^^float, ^^bool, ^^Color, ^^Vector, ^^Vector4D } )
		{
			using Value_t = [: type :];
			if ( pFields->m_AttributeType == DmxTypeOf( type ) )
			{
				const Value_t value = pAttribute ? pAttribute->GetValue< Value_t >() : ParseText< Value_t >( pFields->m_pDefaultString );
				std::fill_n( static_cast< Value_t * >( pField ), pFields->m_nSize / sizeof( Value_t ), OnlyFinite( value ) );
			}
		}
	}
}

static CParticleSystemDefinition *FindChild( const ParticleChildrenInfo_t &info )
{
	return info.m_bUseNameBasedLookup ? g_pParticleSystemMgr->FindParticleSystem( info.m_Name ) : g_pParticleSystemMgr->FindParticleSystem( info.m_Id );
}

void CParticleSystemDefinition::Read( CDmxElement *pElement )
{
	m_Name = pElement->GetName();
	m_Id = pElement->GetId();
	Unpack( pElement, this, g_pParticleSystemMgr->GetParticleSystemDefinitionUnpackStructure() );
	m_nMaxParticles = std::clamp( m_nMaxParticles, 1, MAX_PARTICLES_IN_A_SYSTEM );
	m_nInitialParticles = std::clamp( m_nInitialParticles, 0, m_nMaxParticles );
	m_nCullControlPoint = std::clamp( m_nCullControlPoint, 0, MAX_PARTICLE_CONTROL_POINTS - 1 );

	for ( const OperatorList_t &list : k_OperatorLists )
		ParseOperators( list.m_pszName, list.m_nType, pElement, this->*list.m_pOperators );
	ParseChildren( pElement );
	SetupContextData();
}

void CParticleSystemDefinition::ParseOperators( const char *pszList, ParticleFunctionType_t nType, CDmxElement *pElement,
	CUtlVector< CParticleOperatorInstance * > &operators )
{
	const auto &known = g_pParticleSystemMgr->GetAvailableParticleOperatorList( nType );
	if ( known.IsEmpty() )
		return;

	for ( const CDmxElement *pOperator : pElement->GetArray< CDmxElement * >( pszList ) )
	{
		if ( operators.Count() >= 256 )
			break;
		if ( !pOperator )
			continue;
		const char *pszName = CurrentOperatorName( pOperator->GetValueString( "functionName" ) );
		const auto definition = std::ranges::find_if( known, [&]( auto *p ) { return !V_stricmp( p->GetName(), pszName ); } );
		if ( definition == known.end() )
		{
			WarnOnce( std::format( "Particle system \"{}\" uses unknown operator \"{}\"", GetName(), pszName ) );
			continue;
		}

		CParticleOperatorInstance *pInstance = ( *definition )->CreateInstance( pOperator->GetId() );
		Unpack( pOperator, pInstance, ( *definition )->GetUnpackStructure() );
		if ( !pOperator->HasAttribute( k_szStrengthMax ) )
			pInstance->m_flOpStrengthMaxScale = pOperator->GetValue( k_szStrengthMaxAlias, 1.0f );
		pInstance->InitParams( this );
		operators.AddToTail( pInstance );
	}
}

void CParticleSystemDefinition::ParseChildren( CDmxElement *pElement )
{
	for ( const CDmxElement *pReference : pElement->GetArray< CDmxElement * >( "children" ) )
	{
		const CDmxElement *pChild = pReference ? pReference->GetValue< CDmxElement * >( "child" ) : nullptr;
		if ( !pChild || V_stricmp( pChild->GetTypeString(), "DmeParticleSystemDefinition" ) )
			continue;

		ParticleChildrenInfo_t &info = m_Children[m_Children.AddToTail()];
		info.m_Id = pChild->GetId();
		info.m_bUseNameBasedLookup = !pChild->GetValue< bool >( "preventNameBasedLookup" );
		info.m_Name = info.m_bUseNameBasedLookup ? g_pParticleSystemMgr->FindOrAddParticleSystemIndex( pChild->GetName() ) : UTL_INVAL_SYMBOL;
		info.m_flDelay = pReference->GetValue( "delay", 0.0f );
		info.m_flDelay = std::isfinite( info.m_flDelay ) ? info.m_flDelay : 0;
		info.m_bEndCap = pReference->GetValue( "end cap effect", false );
	}
}

void CParticleSystemDefinition::SetupContextData()
{
	m_nContextDataSize = 0;
	for ( const OperatorList_t &list : k_OperatorLists )
	{
		for ( const CParticleOperatorInstance *pOp : this->*list.m_pOperators )
		{
			( this->*list.m_pContextOffsets ).AddToTail( m_nContextDataSize );
			m_nContextDataSize += AlignValue( pOp->GetRequiredContextBytes(), 16 );
			this->*list.m_pWritten |= pOp->GetWrittenAttributes();
			m_nAttributeReadMask |= pOp->GetReadAttributes();
			m_nInitialAttributeReadMask |= pOp->GetReadInitialAttributes();
			m_nControlPointReadMask |= pOp->GetReadControlPointMask();
			m_nControlPointNonPositionalMask |= pOp->GetNonPositionalControlPointMask();
		}
	}

	if ( m_flCullRadius > 0 )
		m_nControlPointReadMask |= 1ull << m_nCullControlPoint;
	if ( m_nAttributeReadMask & PARTICLE_ATTRIBUTE_PARTICLE_ID_MASK )
	{
		m_nPerParticleInitializedAttributeMask |= PARTICLE_ATTRIBUTE_PARTICLE_ID_MASK;
		m_nInitialAttributeReadMask |= PARTICLE_ATTRIBUTE_PARTICLE_ID_MASK;
	}
}

const char *CParticleSystemDefinition::GetName() const
{
	return m_Name.Get();
}

CParticleSystemDefinition *CParticleSystemDefinition::GetFallbackReplacementDefinition() const
{
	return HasFallback() ? g_pParticleSystemMgr->FindParticleSystem( m_pszFallbackReplacementName ) : nullptr;
}

CUtlVector< CParticleOperatorInstance * > *CParticleSystemDefinition::GetOperatorList( ParticleFunctionType_t nType )
{
	const auto list = std::ranges::find( k_OperatorLists, nType, &OperatorList_t::m_nType );
	return list != std::end( k_OperatorLists ) ? &( this->*list->m_pOperators ) : nullptr;
}

CParticleOperatorInstance *CParticleSystemDefinition::FindOperatorByName( const char *pName )
{
	// This order matters if two have the same name
	for ( auto *pList : { &m_Operators, &m_Renderers, &m_Initializers, &m_Emitters, &m_ForceGenerators, &m_Constraints } )
	{
		for ( CParticleOperatorInstance *pOp : *pList )
		{
			if ( !V_stricmp( pOp->GetDefinition()->GetName(), pName ) )
				return pOp;
		}
	}
	return nullptr;
}

using WrittenEffects_t = std::map< const CParticleSystemDefinition *, CDmxElement * >;

static CDmxElement *WriteOnce( const CParticleSystemDefinition *pDef, WrittenEffects_t &written )
{
	if ( const auto known = written.find( pDef ); known != written.end() )
		return known->second;
	CDmxElement *pElement = written[pDef] = CreateDmxElement( "DmeParticleSystemDefinition" );
	pElement->[: MemberNamed( ^^CDmxElement, "m_Id" ) :] = pDef->m_Id;
	const CDmxElementModifyScope modify( pElement );
	pElement->SetValue( "name", pDef->GetName() );
	Pack( pElement, pDef, g_pParticleSystemMgr->GetParticleSystemDefinitionUnpackStructure() );

	const auto List = [&]( const char *pszList, const auto &items, auto fill )
	{
		auto &elements = pElement->AddAttribute( pszList )->GetArrayForEdit< CDmxElement * >();
		for ( const auto &item : items )
		{
			if ( CDmxElement *pItem = fill( item ) )
				elements.AddToTail( pItem );
		}
	};
	const auto Operator = []( CParticleOperatorInstance *pOp )
	{
		CDmxElement *pItem = CreateDmxElement( "DmeParticleOperator" );
		const CDmxElementModifyScope modify( pItem );
		pItem->SetValue( "name", pOp->GetDefinition()->GetName() );
		pItem->SetValue( "functionName", pOp->GetDefinition()->GetName() );
		Pack( pItem, pOp, pOp->GetDefinition()->GetUnpackStructure() );
		return pItem;
	};
	for ( const OperatorList_t &list : k_OperatorLists )
		List( list.m_pszName, pDef->*list.m_pOperators, Operator );
	List( "children", pDef->m_Children, [&]( const ParticleChildrenInfo_t &info ) -> CDmxElement *
	{
		const CParticleSystemDefinition *pChildDef = FindChild( info );
		if ( !pChildDef )
			return nullptr;
		CDmxElement *pItem = CreateDmxElement( "DmeParticleChild" );
		CDmxElement *pChild = WriteOnce( pChildDef, written );
		pChild->SetValue( "preventNameBasedLookup", !info.m_bUseNameBasedLookup );
		const CDmxElementModifyScope modify( pItem );
		pItem->SetValue( "name", pChildDef->GetName() );
		pItem->SetValue( "child", pChild );
		pItem->SetValue( "delay", info.m_flDelay );
		pItem->SetValue( "end cap effect", info.m_bEndCap );
		return pItem;
	} );
	return pElement;
}

CDmxElement *CParticleSystemDefinition::Write()
{
	WrittenEffects_t written;
	return WriteOnce( this, written );
}

bool CParticleSystemDefinition::IsPrecached()
{
	return m_bIsPrecached;
}

static void ForEachRelated( const CParticleSystemDefinition &def, auto callback )
{
	if ( CParticleSystemDefinition *pFallback = def.GetFallbackReplacementDefinition() )
		callback( pFallback );
	for ( const ParticleChildrenInfo_t &info : def.m_Children )
	{
		if ( CParticleSystemDefinition *pChild = FindChild( info ) )
			callback( pChild );
	}
}

void CParticleSystemDefinition::Precache()
{
	if ( m_bIsPrecached )
		return;
	m_bIsPrecached = true;
	if ( g_pMaterialSystem && *m_pszMaterialName )
	{
		m_Material.Init( m_pszMaterialName, TEXTURE_GROUP_OTHER, true );
		if ( m_Material.IsValid() )
		{
			m_Material->GetColorModulation( &m_vecMaterialModulation.x, &m_vecMaterialModulation.y, &m_vecMaterialModulation.z );
			m_vecMaterialModulation.w = m_Material->GetAlphaModulation();
			g_pParticleSystemMgr->FindOrLoadSheet( this );
		}
	}
	for ( CParticleOperatorInstance *pOp : m_Renderers )
		pOp->Precache();
	ForEachRelated( *this, []( CParticleSystemDefinition *pDef ) { pDef->Precache(); } );
}

void CParticleSystemDefinition::Uncache()
{
	if ( !m_bIsPrecached )
		return;
	m_bIsPrecached = false;
	m_Material.Shutdown();
	m_vecMaterialModulation.Init( 1, 1, 1, 1 );
	InvalidateSheetSymbol();
	for ( CParticleOperatorInstance *pOp : m_Renderers )
		pOp->Uncache();
	ForEachRelated( *this, []( CParticleSystemDefinition *pDef ) { pDef->Uncache(); } );
}

IMaterial *CParticleSystemDefinition::GetMaterial()
{
	return m_Material;
}

bool CParticleSystemDefinition::UsesPowerOfTwoFrameBufferTexture()
{
	return GetMaterial() && GetMaterial()->NeedsPowerOfTwoFrameBufferTexture( false );
}

bool CParticleSystemDefinition::UsesFullFrameBufferTexture()
{
	return GetMaterial() && GetMaterial()->NeedsFullFrameBufferTexture( false );
}

bool CParticleSystemDefinition::ShouldAlwaysPrecache() const
{
	return m_bAlwaysPrecache;
}

void CParticleSystemDefinition::InvalidateSheetSymbol()
{
	m_bSheetSymbolCached = false;
}

void CParticleSystemDefinition::CacheSheetSymbol( CUtlSymbol sheetSymbol )
{
	m_SheetSymbol = sheetSymbol;
	m_bSheetSymbolCached = true;
}

bool CParticleSystemDefinition::IsSheetSymbolCached() const
{
	return m_bSheetSymbolCached;
}

CUtlSymbol CParticleSystemDefinition::GetSheetSymbol() const
{
	return m_SheetSymbol;
}

void CParticleSystemDefinition::UnlinkAllCollections()
{
	while ( m_pFirstCollection )
	{
		CParticleCollection *pParticles = m_pFirstCollection;
		pParticles->UnlinkFromDefList();
		pParticles->m_pDef = nullptr;
	}
}

// 32-bit Windows only aligns to 8
static constexpr std::align_val_t k_OperatorAlignment { alignof( fltx4 ) };

void *CParticleOperatorInstance::operator new( size_t nSize )
{
	return std::memset( ::operator new( nSize, k_OperatorAlignment ), 0, nSize );
}

void *CParticleOperatorInstance::operator new( size_t nSize, int, const char *, int )
{
	return operator new( nSize );
}

void CParticleOperatorInstance::operator delete( void *pData )
{
	::operator delete( pData, k_OperatorAlignment );
}

void CParticleOperatorInstance::operator delete( void *pData, int, const char *, int )
{
	operator delete( pData );
}

void CParticleOperatorInstance::CheckForFastPath()
{
	m_bStrengthFastPath = m_flOpStartFadeInTime <= 0 && m_flOpEndFadeInTime <= 0 && m_flOpStartFadeOutTime == 0 && m_flOpEndFadeOutTime == 0
		&& m_flOpFadeOscillatePeriod == 0 && !m_nOpTimeOffsetSeed && !m_nOpTimeScaleSeed && !m_nOpStrengthScaleSeed && m_nOpEndCapState == -1;
}

bool CParticleOperatorInstance::HasAttribute( CParticleCollection *pParticles, int nAttribute ) const
{
	return pParticles->m_ParticleAttributes.Stride( nAttribute ) != 0;
}

KillListItem_t *CParticleOperatorInstance::GetParentKillList( CParticleCollection *pParticles, int &nCount ) const
{
	const CParticleCollection *pParent = pParticles->m_pParent;
	nCount = pParent ? pParent->m_nNumParticlesToKill : 0;
	return pParent ? pParent->m_pParticleKillList : nullptr;
}

void CParticleOperatorInstance::InitScalarAttributeRandomRangeExpScalar( int nAttribute, float flMin, float flMax, float flExponent,
	CParticleCollection *pParticles, int nFirst, int nCount ) const
{
	for ( int i = nFirst; i < nFirst + nCount; i++ )
		*pParticles->GetFloatAttributePtrForWrite( nAttribute, i ) = pParticles->RandomFloatExp( flMin, flMax, flExponent );
}

void CParticleOperatorInstance::InitScalarAttributeRandomRangeExpBlock( int nAttribute, float flMin, float flMax, float flExponent,
	CParticleCollection *pParticles, int nFirstBlock, int nBlocks ) const
{
	InitScalarAttributeRandomRangeExpScalar( nAttribute, flMin, flMax, flExponent, pParticles, 4 * nFirstBlock, 4 * nBlocks );
}

void CParticleOperatorInstance::AddScalarAttributeRandomRangeBlock( int nAttribute, float flMin, float flMax, float flExponent,
	CParticleCollection *pParticles, int nFirstBlock, int nBlocks, bool bRandomlyInvert ) const
{
	for ( int i = 4 * nFirstBlock; i < 4 * ( nFirstBlock + nBlocks ); i++ )
	{
		const float flAmount = pParticles->RandomFloatExp( flMin, flMax, flExponent );
		*pParticles->GetFloatAttributePtrForWrite( nAttribute, i ) += bRandomlyInvert && pParticles->RandomFloat( 0.0f, 1.0f ) < 0.5f ? -flAmount : flAmount;
	}
}
