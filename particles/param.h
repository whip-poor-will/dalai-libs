// tfi 2026
#pragma once

#include "tier0/platform.h"
#include "particles/particles.h"

#include <algorithm>
#include <charconv>
#include <meta>
#include <optional>
#include <string_view>
#include <vector>
#ifdef __clang__
#include "clang.h"
#else
#include <experimental/scope>
#include <inplace_vector>
#include <simd>
#endif

struct Param_t
{
	const char *m_pszName;
	const char *m_pszDefault;
	const char *m_pszEditorHint = nullptr;

	consteval Param_t( std::string_view name, std::string_view defaultText )
		: m_pszName( std::define_static_string( name ) ), m_pszDefault( std::define_static_string( defaultText ) ) {}

	consteval Param_t( std::string_view name, std::string_view defaultText, std::string_view editorHint )
		: Param_t( name, defaultText )
	{
		m_pszEditorHint = std::define_static_string( editorHint );
	}
};

struct Clamp_t
{
	float m_flMin;
	float m_flMax;
};

struct Operator_t
{
	const char *m_pszName;
	ParticleOperatorId_t m_nId;

	consteval Operator_t( std::string_view name, ParticleOperatorId_t nId = OPERATOR_GENERIC )
		: m_pszName( std::define_static_string( name ) ), m_nId( nId ) {}
};

// Parameters that are plain ints in files but mean something more
struct IntParam_t
{
	int m_nValue;
};

struct ControlPoint_t : IntParam_t
{
	explicit operator bool() const { return m_nValue >= 0; }
	uint64 Mask() const { return *this ? 1ull << m_nValue : 0; }
};

// Control point whose position is really just three numbers
struct NumericControlPoint_t : ControlPoint_t
{
};

// A name in the file that the game turns into a number
template < auto lookup >
struct NamedIndex_t
{
	char m_szName[128];
	int m_nIndex;
};
using CollisionGroup_t = NamedIndex_t< &IParticleSystemQuery::GetCollisionGroupFromName >;
using RayTraceEnvironment_t = NamedIndex_t< &IParticleSystemQuery::GetRayTraceEnvironmentFromName >;

enum FieldAccess_t
{
	FIELD_READ,
	FIELD_WRITE = 1,
	FIELD_INITIAL = 2,
	FIELD_KEEP_VELOCITY = 4,
	FIELD_STAND_STILL = 8,
};

template < int nAccess, bool bVector >
struct Field_t : IntParam_t
{
	static constexpr bool k_bVector = bVector;
	static constexpr bool k_bWritten = nAccess & FIELD_WRITE;
	static constexpr bool k_bInitial = nAccess & FIELD_INITIAL;
	static constexpr bool k_bStandStill = nAccess & FIELD_STAND_STILL;
	static constexpr uint32 k_nWrongType = bVector ? ATTRIBUTES_WHICH_ARE_INTS : ATTRIBUTES_WHICH_ARE_VEC3S_MASK | ( nAccess ? ATTRIBUTES_WHICH_ARE_INTS : 0 );
	// fields of the wrong kind end up here
	static constexpr int k_nUnused = bVector ? PARTICLE_ATTRIBUTE_TRACE_P0 : PARTICLE_ATTRIBUTE_TRACE_HIT_T;

	uint32 Mask() const { return 1u << m_nValue; }
	bool HoldsVector() const { return Mask() & ATTRIBUTES_WHICH_ARE_VEC3S_MASK; }
	bool MovesPrevious() const { return nAccess & ( FIELD_KEEP_VELOCITY | FIELD_STAND_STILL ) && m_nValue == PARTICLE_ATTRIBUTE_XYZ; }
	uint32 WrittenMask() const { return k_bWritten ? Mask() | ( MovesPrevious() ? PARTICLE_ATTRIBUTE_PREV_XYZ_MASK : 0 ) : 0; }
	bool IsZeroToOne() const { return ( ATTRIBUTES_WHICH_ARE_0_TO_1 | PARTICLE_ATTRIBUTE_TINT_RGB_MASK | PARTICLE_ATTRIBUTE_GLOW_RGB_MASK ) & Mask(); }
	float Limit( float flValue ) const { return IsZeroToOne() ? std::clamp( flValue, 0.0f, 1.0f ) : flValue; }
};

template < int nAccess >
using ScalarField_t = Field_t< nAccess, false >;
template < int nAccess >
using VectorField_t = Field_t< nAccess, true >;

consteval std::span< const std::meta::info > MembersOf( std::meta::info type )
{
	return std::define_static_array( std::meta::nonstatic_data_members_of( type, std::meta::access_context::unchecked() ) );
}

consteval std::span< const std::meta::info > BasesOf( std::meta::info type )
{
	return std::define_static_array( std::meta::bases_of( type, std::meta::access_context::unchecked() ) );
}

consteval std::meta::info MemberNamed( std::meta::info type, std::string_view name )
{
	return *std::ranges::find( MembersOf( type ), name, std::meta::identifier_of );
}

template < class T >
consteval std::optional< T > FindAnnotation( std::meta::info item )
{
	const auto found = std::meta::annotations_of_with_type( item, ^^T );
	if ( found.empty() )
		return std::nullopt;
	return std::meta::extract< T >( found.front() );
}

consteval bool IsNamedIndex( std::meta::info type )
{
	return std::meta::has_template_arguments( type ) && std::meta::template_of( type ) == ^^NamedIndex_t;
}

// A plain struct of parameters that several operators have in common
consteval bool IsParamGroup( std::meta::info type )
{
	return std::meta::is_class_type( type )
		&& std::ranges::any_of( MembersOf( type ), []( auto member ) { return FindAnnotation< Param_t >( member ).has_value(); } );
}

consteval DmAttributeType_t DmxTypeOf( std::meta::info type )
{
	if ( IsNamedIndex( type ) || ( std::meta::is_array_type( type ) && std::meta::remove_extent( type ) == ^^char ) )
		return AT_STRING;
	if ( std::meta::is_base_of_type( ^^IntParam_t, type ) )
		return AT_INT;
	template for ( constexpr auto candidate : { ^^int, ^^float, ^^bool, ^^Color, ^^Vector, ^^Vector4D } )
	{
		if ( type == candidate )
			return DmAttributeType_t( CDmAttributeInfo< typename [: candidate :] >::ATTRIBUTE_TYPE );
	}
	throw std::meta::exception( u8"This type cannot be a parameter", type );
}

consteval int DefaultInt( Param_t param )
{
	int nValue = 0;
	const std::string_view text = param.m_pszDefault;
	std::from_chars( text.data(), text.data() + text.size(), nValue );
	return nValue;
}

consteval DmxElementUnpackStructure_t UnpackField( std::meta::info member, Param_t param )
{
	const auto type = std::meta::type_of( member );
	const auto nSize = std::meta::size_of( IsNamedIndex( type ) ? std::meta::type_of( MembersOf( type ).front() ) : type );
	DmxElementUnpackStructure_t field { param.m_pszName, param.m_pszDefault, DmxTypeOf( type ), int( std::meta::offset_of( member ).bytes ), int( nSize ) };
	field.m_pUserData = param.m_pszEditorHint;
	field.m_nBitOffset = NO_BIT_OFFSET;
	return field;
}

consteval std::vector< DmxElementUnpackStructure_t > CommonOperatorFields()
{
	using Op = CParticleOperatorInstance;
	return {
		UnpackField( ^^Op::m_flOpStartFadeInTime, { "operator start fadein", "0" } ),
		UnpackField( ^^Op::m_flOpEndFadeInTime, { "operator end fadein", "0" } ),
		UnpackField( ^^Op::m_flOpStartFadeOutTime, { "operator start fadeout", "0" } ),
		UnpackField( ^^Op::m_flOpEndFadeOutTime, { "operator end fadeout", "0" } ),
		UnpackField( ^^Op::m_flOpFadeOscillatePeriod, { "operator fade oscillate", "0" } ),
		UnpackField( ^^Op::m_nOpTimeOffsetSeed, { "operator time offset seed", "0" } ), // ASW, won't appear in TF2 PET
		UnpackField( ^^Op::m_flOpTimeOffsetMin, { "operator time offset min", "0" } ), // ASW, won't appear in TF2 PET
		UnpackField( ^^Op::m_flOpTimeOffsetMax, { "operator time offset max", "0" } ), // ASW, won't appear in TF2 PET
		UnpackField( ^^Op::m_nOpTimeScaleSeed, { "operator time scale seed", "0" } ), // ASW, won't appear in TF2 PET
		UnpackField( ^^Op::m_flOpTimeScaleMin, { "operator time scale min", "1" } ), // ASW, won't appear in TF2 PET
		UnpackField( ^^Op::m_flOpTimeScaleMax, { "operator time scale max", "1" } ), // ASW, won't appear in TF2 PET
		UnpackField( ^^Op::m_flOpStrengthMaxScale, { "operator time strength random scale max", "1" } ), // ASW, won't appear in TF2 PET
		UnpackField( ^^Op::m_nOpStrengthScaleSeed, { "operator strength scale seed", "0" } ), // ASW, won't appear in TF2 PET
		UnpackField( ^^Op::m_flOpStrengthMinScale, { "operator strength random scale min", "1" } ), // ASW, won't appear in TF2 PET
		UnpackField( ^^Op::m_flOpStrengthMaxScale, { "operator strength random scale max", "1" } ), // ASW, won't appear in TF2 PET
		UnpackField( ^^Op::m_nOpEndCapState, { "operator end cap state", "-1" } ), // ASW, won't appear in TF2 PET
	};
}

consteval std::vector< DmxElementUnpackStructure_t > VisibilityFields()
{
	using In = CParticleVisibilityInputs;
	std::vector fields {
		UnpackField( ^^In::m_nCPin, { "Visibility Proxy Input Control Point Number", "-1" } ),
		UnpackField( ^^In::m_flProxyRadius, { "Visibility Proxy Radius", "1.0" } ),
		UnpackField( ^^In::m_flInputMin, { "Visibility input minimum", "0" } ),
		UnpackField( ^^In::m_flInputMax, { "Visibility input maximum", "1" } ),
		UnpackField( ^^In::m_flDotInputMin, { "Visibility input dot minimum", "0" } ), // ASW, won't appear in TF2 PET
		UnpackField( ^^In::m_flDotInputMax, { "Visibility input dot maximum", "0" } ), // ASW, won't appear in TF2 PET
		UnpackField( ^^In::m_flDistanceInputMin, { "Visibility input distance minimum", "0" } ), // ASW, won't appear in TF2 PET
		UnpackField( ^^In::m_flDistanceInputMax, { "Visibility input distance maximum", "0" } ), // ASW, won't appear in TF2 PET
		UnpackField( ^^In::m_flAlphaScaleMin, { "Visibility Alpha Scale minimum", "0" } ),
		UnpackField( ^^In::m_flAlphaScaleMax, { "Visibility Alpha Scale maximum", "1" } ),
		UnpackField( ^^In::m_flRadiusScaleMin, { "Visibility Radius Scale minimum", "1" } ),
		UnpackField( ^^In::m_flRadiusScaleMax, { "Visibility Radius Scale maximum", "1" } ),
		UnpackField( ^^In::m_flRadiusScaleFOVBase, { "Visibility Radius FOV Scale base", "0" } ), // ASW, won't appear in TF2 PET
#ifdef SDK2013
		UnpackField( ^^In::m_flCameraBias, { "Visibility Camera Depth Bias", "0" } ), // TF2, won't appear in ASW PET
#endif
	};
	for ( auto &field : fields )
		field.m_nOffset += int( std::meta::offset_of( ^^CParticleRenderOperatorInstance::VisibilityInputs ).bytes );
	return fields;
}

consteval std::vector< DmxElementUnpackStructure_t > FieldsOf( std::meta::info type )
{
	if ( type == ^^CParticleOperatorInstance )
		return CommonOperatorFields();

	std::vector< DmxElementUnpackStructure_t > fields;
	if ( type == ^^CParticleInitializerOperatorInstance )
	{
		fields = CommonOperatorFields();
		fields.push_back( UnpackField( ^^CParticleInitializerOperatorInstance::m_bRunForParentApplyKillList, { "run for killed parent particles", "1" } ) ); // ASW, won't appear in TF2 PET
		return fields;
	}
	for ( auto base : BasesOf( type ) )
		fields.append_range( FieldsOf( std::meta::type_of( base ) ) );
	if ( type == ^^CParticleRenderOperatorInstance )
		fields.append_range( VisibilityFields() );
	for ( auto member : MembersOf( type ) )
	{
		if ( const auto param = FindAnnotation< Param_t >( member ) )
			fields.push_back( UnpackField( member, *param ) );
		else if ( const auto group = std::meta::type_of( member ); IsParamGroup( group ) )
		{
			for ( auto field : FieldsOf( group ) )
			{
				field.m_nOffset += int( std::meta::offset_of( member ).bytes );
				fields.push_back( field );
			}
		}
	}
	return fields;
}

template < class T >
constinit auto g_UnpackFields = []
{
	std::array< DmxElementUnpackStructure_t, FieldsOf( ^^T ).size() + 1 > fields {};
	std::ranges::copy( FieldsOf( ^^T ), fields.begin() );
	return fields;
}();

template < class T >
DmxElementUnpackStructure_t *CParticleOperatorDefinition< T >::m_pUnpackParams = g_UnpackFields< T >.data();

template < class T, class F >
void ForEachParam( T &op, F callback )
{
	template for ( constexpr auto base : BasesOf( ^^T ) )
#ifdef __clang__
	{
		// bodge, remove when implemented in clang
		using Base_t = typename [: std::meta::type_of( base ) :];
		ForEachParam( static_cast< std::conditional_t< std::is_const_v< T >, const Base_t, Base_t > & >( op ), callback );
	}
#else
		ForEachParam( op.[: base :], callback );
#endif
	template for ( constexpr auto member : MembersOf( ^^T ) )
	{
		if constexpr ( constexpr auto param = FindAnnotation< Param_t >( member ) )
			callback( op.[: member :], [] { return member; } );
		else if constexpr ( IsParamGroup( std::meta::type_of( member ) ) )
			ForEachParam( op.[: member :], callback );
	}
}

bool SetFromText( void *pData, const DmxElementUnpackStructure_t &field, const char *pszText );

template < auto lookup >
int NameLookup( const NamedIndex_t< lookup > &name )
{
	return ( g_pParticleSystemMgr->Query()->*lookup )( name.m_szName );
}

template < class T >
void ValidateParams( T &op )
{
	ForEachParam( op, []< class Value_t >( Value_t &value, auto member )
	{
		static constexpr Param_t k_Param = *FindAnnotation< Param_t >( member() );
		static constexpr int k_nDefault = std::is_base_of_v< IntParam_t, Value_t > ? DefaultInt( k_Param ) : 0;
		if constexpr ( constexpr auto clamp = FindAnnotation< Clamp_t >( member() ) )
			value = value >= clamp->m_flMin ? std::min< float >( value, clamp->m_flMax ) : clamp->m_flMin;
		else if constexpr ( std::is_base_of_v< ControlPoint_t, Value_t > )
			value.m_nValue = std::clamp( value.m_nValue, std::min( k_nDefault, 0 ), MAX_PARTICLE_CONTROL_POINTS - 1 );
		else if constexpr ( IsNamedIndex( ^^Value_t ) )
			value.m_nIndex = NameLookup( value );
		else if constexpr ( std::is_base_of_v< IntParam_t, Value_t > )
		{
			const bool bExists = value.m_nValue >= 0 && value.m_nValue < MAX_PARTICLE_ATTRIBUTES;
			value.m_nValue = bExists ? value.m_nValue : k_nDefault;
			if ( value.Mask() & Value_t::k_nWrongType )
				value.m_nValue = Value_t::k_nUnused;
		}
	} );
}
