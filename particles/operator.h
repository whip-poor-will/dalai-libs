// tfi 2026
#pragma once

#include "lanes.h"

#include "bspflags.h"

#include <cmath>
#include <limits>
#include <mutex>
#include <new>

constexpr uint64 k_nAllControlPoints = ~0ull;

inline Vector ToVector( Color color )
{
	return Vector( color.r(), color.g(), color.b() ) / 255.0f;
}

// Effects can come and go on any thread but they share lists and the table of names
inline std::recursive_mutex g_SharedMutex;

struct Frame4_t
{
	Float4x3 m_vecOrigin, m_vecForward, m_vecRight, m_vecUp;

	Float4x3 AlongAxes( const Float4x3 &v ) const { return m_vecForward * v.x + m_vecRight * v.y + m_vecUp * v.z; }
	Float4x3 Rotate( const Float4x3 &v ) const { return AlongAxes( { v.x, -v.y, v.z } ); }
	Float4x3 Place( const Float4x3 &v ) const { return m_vecOrigin + Rotate( v ); }
	// some operators have x to the right and y forward for some reason
	Float4x3 RightForwardUp( const Float4x3 &v ) const { return AlongAxes( { v.y, v.x, v.z } ); }
	Float4x3 AxesOf( const Float4x3 &v ) const { return { Dot( v, m_vecForward ), Dot( v, m_vecRight ), Dot( v, m_vecUp ) }; }
};

// Control point position and rotation from the last step
struct Turn_t
{
	float m_flTime = -1;
	Frame4_t m_Frame;
};

struct Motion_t
{
	Frame4_t m_From, m_To;

	Float4x3 Turn( const Float4x3 &v ) const { return m_To.AlongAxes( m_From.AxesOf( v ) ); }
	Float4x3 Carry( const Float4x3 &v ) const { return m_To.m_vecOrigin + Turn( v - m_From.m_vecOrigin ); }
	Float4x3 Offset() const { return m_To.m_vecOrigin - m_From.m_vecOrigin; }
};

// A curve that starts and ends at control points and bends towards a third point
struct Curve_t
{
	Vector m_vecStart, m_vecMiddle, m_vecEnd;

	Float4x3 At( Float4 t ) const { return Lerp( Lerp( m_vecStart, m_vecMiddle, t ), Lerp( m_vecMiddle, m_vecEnd, t ), t ); }
};

struct Trace_t
{
	float m_flFraction;
	Vector m_vecEnd, m_vecNormal;
	bool m_bStartedInside;

	bool DidHit() const { return m_flFraction < 1; }
};

struct Impact_t
{
	Vector m_vecStart, m_vecEnd, m_vecHit, m_vecNormal;
	bool m_bHit;
};

struct ImpactCache_t
{
	std::vector< Impact_t > m_Impacts;
	size_t m_nOldest = 0;
};

struct HitboxMotion_t
{
	Float4x3 m_vecFrom, m_vecTo;
	Mask4 m_Valid;
};

class CStep
{
public:
	CStep( CParticleCollection *pParticles, const CParticleOperatorInstance *pOp, float flStrength, uint32 nStream )
		: m_flTime( pParticles->m_flCurTime ), m_flDt( pParticles->m_flDt ), m_flPreviousDt( pParticles->m_flPreviousDt ),
		m_flStrength( flStrength ), m_pParticles( pParticles ), m_pOp( pOp ), m_nStream( nStream ) {}

	const CParticleControlPoint &ControlPoint( ControlPoint_t controlPoint ) const
		pre( controlPoint )
		pre( Declared() & controlPoint.Mask() )
	{
		return m_pParticles->ControlPoint( controlPoint.m_nValue );
	}

	// Where a control point was when each particle was born
	Frame4_t FrameAt( ControlPoint_t controlPoint, Float4 flTime ) const
		pre( controlPoint )
		pre( Declared() & controlPoint.Mask() )
	{
		return Frame( Int4( controlPoint.m_nValue ), flTime );
	}

	Frame4_t FrameAt( Int4 nControlPoints, Float4 flTime ) const
		pre( DeclaresEach( nControlPoints ) )
	{
		return Frame( nControlPoints, flTime );
	}

	bool MoveInsideObject( int nControlPoint, Vector *pPoint ) const
	{
		return g_pParticleSystemMgr->Query()->MovePointInsideControllingObject( m_pParticles, m_pParticles->ControlPoint( nControlPoint ).m_pObject, pPoint );
	}

	Vector LightAt( ControlPoint_t controlPoint, float flTolerance, std::optional< Vector > &sampledAt ) const
		pre( controlPoint )
	{
		const CParticleCollection *pParent = m_pParticles->m_pParent;
		const Vector &vecPosition = ControlPoint( controlPoint ).m_Position;
		if ( pParent && pParent->m_LocalLightingCP == controlPoint.m_nValue )
			m_pParticles->m_LocalLighting = pParent->m_LocalLighting;
		else if ( !sampledAt || sampledAt->DistToSqr( vecPosition ) > flTolerance * flTolerance )
		{
			g_pParticleSystemMgr->Query()->GetLightingAtPoint( vecPosition, m_pParticles->m_LocalLighting );
			sampledAt = vecPosition;
		}
		m_pParticles->m_LocalLightingCP = controlPoint.m_nValue;
		return ToVector( m_pParticles->m_LocalLighting );
	}

	Frame4_t FrameNow( ControlPoint_t controlPoint ) const { return FrameAt( controlPoint, m_flTime ); }

	Frame4_t FrameOrWorld( ControlPoint_t controlPoint ) const
	{
		return controlPoint ? FrameNow( controlPoint ) : Frame4_t { Vector( 0, 0, 0 ), Vector( 1, 0, 0 ), Vector( 0, -1, 0 ), Vector( 0, 0, 1 ) };
	}

	Vector ControlPointOffset( ControlPoint_t controlPoint ) const
	{
		return ControlPoint( controlPoint ).m_Position - ControlPoint( controlPoint ).m_PrevPosition;
	}

	// Never negative or broken so it is safe as a count or a rate
	float Component( NumericControlPoint_t controlPoint, int nComponent, float flWithout = 1 ) const
	{
		const float flValue = controlPoint ? ControlPoint( controlPoint ).m_Position[nComponent] : flWithout;
		return std::isfinite( flValue ) ? std::max( flValue, 0.0f ) : 0;
	}

	Motion_t Motion( ControlPoint_t controlPoint, Turn_t &last ) const;
	Curve_t Curve( const CPathParameters &path, float flTime ) const;
	Vector PointOnPath( const CPathParameters &path, float flTime, float flAlong ) const { return Curve( path, flTime ).At( flAlong ).Lane( 0 ); }
	// Velocity is based on the previous dt
	float PreviousPerCurrentDt() const { return m_flDt > 0 ? m_flPreviousDt / m_flDt : 0; }
	Curve_t CurveNow( const CPathParameters &path ) const { return Curve( path, m_flTime ); }
	HitboxMotion_t Hitboxes( ControlPoint_t controlPoint, Int4 nHitboxes, const Float4x3 &vecRelative ) const;
	bool IsInsideModel( ControlPoint_t controlPoint, const Vector &vecPoint, bool bOnlyBounds ) const;
	bool HasObject( ControlPoint_t controlPoint ) const { return ControlPoint( controlPoint ).m_pObject; }
	Vector ModelSize( ControlPoint_t controlPoint ) const;
	Trace_t Trace( const Vector &vecStart, const Vector &vecEnd, int nCollisionGroup, unsigned int nMask = MASK_SOLID ) const;

	void MoveControlPoint( ControlPoint_t controlPoint, const Vector &vecPosition ) const
		pre( Declared() & controlPoint.Mask() )
	{
		m_pParticles->SetControlPoint( controlPoint.m_nValue, vecPosition );
	}

	void TurnControlPoint( ControlPoint_t controlPoint, const Vector &vecForward, const Vector &vecRight, const Vector &vecUp ) const
		pre( Declared() & controlPoint.Mask() )
	{
		m_pParticles->SetControlPointOrientation( controlPoint.m_nValue, vecForward, vecRight, vecUp );
	}

	void SetControlPointParent( ControlPoint_t controlPoint, int nParent ) const
		pre( Declared() & controlPoint.Mask() )
	{
		m_pParticles->SetControlPointParent( controlPoint.m_nValue, nParent );
	}

	void AddForces( std::span< Float4x3 > forces ) const;
	void ApplyConstraints( int nMaxPasses ) const;

	struct ModelPoint_t
	{
		Vector m_vecPosition, m_vecRelative;
		int m_nHitbox;
	};
	ModelPoint_t RandomPointOnModel( ControlPoint_t controlPoint, int nTries, float flScale, const Vector &vecBias, int nHitbox ) const;
	bool KnowsHitboxes( ControlPoint_t controlPoint ) const;
	// Stays the same for as long as the effect lives
	int RandomInt( int nFirst, int nLast ) const { return PickWhole( ( Mix( m_nStream ) >> 8 ) * 0x1p-24f, nFirst, nLast )[0]; }
#ifdef SDK2013
	int TargetControlPoint() const { return m_pParticles->GetControlPointIndex(); }
#endif
	float SequenceSeconds( int nSequence, float flFramesPerSecond ) const;
	const CSheet *Sheet() const;
	ImpactCache_t *Impacts( bool bOfParent ) const;
	// The particle of the parent that this new one was made for
	int KilledParent( int nOrder ) const;

	bool Bounds( Vector *pMin, Vector *pMax ) const;
	void StopEffect( bool bRemoveParticles, bool bPlayEndCap ) const { m_pParticles->StopEmission( false, bRemoveParticles, true, bPlayEndCap ); }
	int ParticleCount() const { return m_pParticles->m_nActiveParticles; }

	void ForEachChild( int nGroup, auto callback ) const
	{
		for ( CParticleCollection *pChild = m_pParticles->m_Children.m_pHead; pChild; pChild = pChild->m_pNext )
		{
			if ( pChild->GetGroupID() == nGroup )
				callback( *pChild );
		}
	}

	const CParticleCollection *Parent() const { return m_pParticles->m_pParent; }

	int KilledParentParticleCount() const;

	int HighestControlPoint() const
	{
		return m_pParticles->GetHighestControlPoint();
	}

	int ParentParticleCount( int nWithoutParent ) const
	{
		return m_pParticles->m_pParent ? m_pParticles->m_pParent->m_nActiveParticles : nWithoutParent;
	}

	const float m_flTime;
	const float m_flDt;
	const float m_flPreviousDt;
	const float m_flStrength;

private:
	uint64 Declared() const noexcept { return m_pOp->GetReadControlPointMask(); }
	bool DeclaresEach( Int4 nControlPoints ) const noexcept
	{
		for ( int i = 0; i < 4; i++ )
		{
			if ( nControlPoints[i] < 0 || !( Declared() >> nControlPoints[i] & 1 ) )
				return false;
		}
		return true;
	}

	Frame4_t Frame( Int4 nControlPoints, Float4 flTime ) const
	{
		const auto PerLane = [&]( Vector CParticleControlPoint::*pMember )
		{
			return Float4x3( [&]( int i ) { return m_pParticles->ControlPoint( nControlPoints[i] ).*pMember; } );
		};
		const Float4 flBack = m_flDt > 0 ? std::simd::clamp( ( m_flTime - flTime ) / m_flDt, Float4( 0.0f ), Float4( 1.0f ) ) : Float4( 0.0f );
		const Float4x3 vecNow = PerLane( &CParticleControlPoint::m_Position );
		return { vecNow + ( PerLane( &CParticleControlPoint::m_PrevPosition ) - vecNow ) * flBack,
			PerLane( &CParticleControlPoint::m_ForwardVector ), PerLane( &CParticleControlPoint::m_RightVector ), PerLane( &CParticleControlPoint::m_UpVector ) };
	}

	CParticleCollection *m_pParticles;
	const CParticleOperatorInstance *m_pOp;
	uint32 m_nStream;
};

Float4 AgeOf( const auto &p, const CStep &step ) { return step.m_flTime - p[attributes::CREATION_TIME]; }
Float4x3 VelocityOf( const auto &p, float flDt ) { return ( p[attributes::XYZ] - p[attributes::PREV_XYZ] ) * ( 1 / flDt ); }

Float4 ShareOfStep( const auto &p, const CStep &step ) { return Clamp01( AgeOf( p, step ) / step.m_flDt ); }

// Age in seconds or fraction of lifetime, ignores dead particles
struct Clock_t
{
	Float4 m_flNow;

	Clock_t( const auto &p, const CStep &step, bool bPartOfLife = true )
	{
		const Float4 flUnit = bPartOfLife ? p[attributes::LIFE_DURATION] : Float4( 1.0f );
		m_flNow = Select( p[attributes::LIFE_DURATION] > 0.0f, AgeOf( p, step ) / flUnit, Float4( -FLT_MAX ) );
	}

	Mask4 IsBetween( Float4 flStart, Float4 flEnd ) const { return m_flNow >= flStart && m_flNow < flEnd; }
};

struct OperatorList_t
{
	const char *m_pszName;
	ParticleFunctionType_t m_nType;
	CUtlVector< CParticleOperatorInstance * > CParticleSystemDefinition::*m_pOperators;
	CUtlVector< size_t > CParticleSystemDefinition::*m_pContextOffsets;
	int CParticleSystemDefinition::*m_pWritten;
};

constexpr auto k_pUpdated = &CParticleSystemDefinition::m_nPerParticleUpdatedAttributeMask;
constexpr auto k_pInitialized = &CParticleSystemDefinition::m_nPerParticleInitializedAttributeMask;
constexpr OperatorList_t k_OperatorLists[] = {
	{ "renderers", FUNCTION_RENDERER, &CParticleSystemDefinition::m_Renderers, &CParticleSystemDefinition::m_nRenderersCtxOffsets, k_pUpdated },
	{ "operators", FUNCTION_OPERATOR, &CParticleSystemDefinition::m_Operators, &CParticleSystemDefinition::m_nOperatorsCtxOffsets, k_pUpdated },
	{ "initializers", FUNCTION_INITIALIZER, &CParticleSystemDefinition::m_Initializers, &CParticleSystemDefinition::m_nInitializersCtxOffsets, k_pInitialized },
	{ "emitters", FUNCTION_EMITTER, &CParticleSystemDefinition::m_Emitters, &CParticleSystemDefinition::m_nEmittersCtxOffsets, k_pInitialized },
	{ "forces", FUNCTION_FORCEGENERATOR, &CParticleSystemDefinition::m_ForceGenerators, &CParticleSystemDefinition::m_nForceGeneratorsCtxOffsets, k_pUpdated },
	{ "constraints", FUNCTION_CONSTRAINT, &CParticleSystemDefinition::m_Constraints, &CParticleSystemDefinition::m_nConstraintsCtxOffsets, k_pUpdated },
};

template < class T >
class CBuiltin : public T
{
protected:
	static constexpr Access_t k_Access = AccessOf( ^^T );

public:
	CBuiltin() : T() {}

	uint32 GetWrittenAttributes() const override
	{
		uint32 nMask = k_Access.m_Writes.m_nMask;
		ForEachField( [&]( auto field ) { nMask |= field.WrittenMask(); } );
		if constexpr ( requires { this->AdjustWritten( nMask ); } )
			nMask = this->AdjustWritten( nMask );
		return nMask;
	}

	uint32 GetReadAttributes() const override
	{
		uint32 nMask = GetWrittenAttributes() | k_Access.m_Reads.m_nMask;
		ForEachField( [&]( auto field ) { nMask |= field.Mask(); } );
		return nMask;
	}

	uint32 GetReadInitialAttributes() const override
	{
		uint32 nMask = k_Access.m_ReadsInitial.m_nMask;
		ForEachField( [&]( auto field ) { nMask |= field.k_bInitial ? field.Mask() : 0; } );
		return nMask;
	}

	uint64 GetReadControlPointMask() const override { return T::GetReadControlPointMask() | ControlPoints< ControlPoint_t >(); }
	uint64 GetNonPositionalControlPointMask() const override { return ControlPoints< NumericControlPoint_t >(); }

	void InitParams( CParticleSystemDefinition *pDef ) override
	{
		ValidateParams< T >( *this );
		if constexpr ( requires { this->Prepare(); } )
			this->Prepare();
		if ( m_nPlaceInDefinition )
			return;
		m_nPlaceInDefinition = 1;
		for ( const OperatorList_t &list : k_OperatorLists )
			m_nPlaceInDefinition += ( pDef->*list.m_pOperators ).Count();
	}

	size_t GetRequiredContextBytes() const override
	{
		if constexpr ( requires { typename T::State_t; } )
			return sizeof( typename T::State_t );
		return 0;
	}

	void InitializeContextData( CParticleCollection *, void *pContext ) const override
	{
		if constexpr ( requires { typename T::State_t; } )
		{
			static_assert( std::is_trivially_destructible_v< typename T::State_t > && alignof( typename T::State_t ) <= 16 );
			new ( pContext ) typename T::State_t {};
		}
	}

protected:
	auto RunOn( auto particles, const CStep &step, void *pContext ) const
	{
		if constexpr ( requires { typename T::State_t; } )
			return this->Run( particles, step, *static_cast< typename T::State_t * >( pContext ) );
		else
			return this->Run( particles, step );
	}

	uint32 Stream( const CParticleCollection *pParticles ) const
	{
		return Mix( Mix( uint32( pParticles->m_nRandomSeed ) ) ^ m_nPlaceInDefinition );
	}

	auto AllLanes( CParticleCollection *pParticles ) const
	{
		const uint32 nStream = Stream( pParticles );
		return std::views::iota( 0, pParticles->m_nPaddedActiveParticles )
			| std::views::transform( [=]( int nGroup ) { return CLanes< k_Access >( pParticles, nStream, nGroup ); } );
	}

private:
	uint32 m_nPlaceInDefinition = 0;

	void ForEachField( auto callback ) const
	{
		ForEachParam< const T >( *this, [&]< std::meta::info, class Value_t >( const Value_t &value )
		{
			if constexpr ( requires { value.k_bWritten; } )
				callback( value );
		} );
	}

	template < class Kind_t >
	uint64 ControlPoints() const
	{
		uint64 nMask = 0;
		ForEachParam< const T >( *this, [&]< std::meta::info, class Value_t >( const Value_t &value )
		{
			if constexpr ( std::is_base_of_v< Kind_t, Value_t > )
				nMask |= value.Mask();
		} );
		return nMask;
	}
};

// Changes control points before the emitters look at them
struct BeforeEmitters_t
{
};

template < class T >
class CBuiltinOperator final : public CBuiltin< T >
{
public:
	bool ShouldRunBeforeEmitters() const override { return FindAnnotation< BeforeEmitters_t >( ^^T ).has_value(); }

	void Operate( CParticleCollection *pParticles, float flStrength, void *pContext ) const override
	{
		contract_assert( pParticles->m_flPreviousDt > 0 );
		this->RunOn( this->AllLanes( pParticles ), CStep( pParticles, this, flStrength, this->Stream( pParticles ) ), pContext );
	}
};

template < Access_t access >
class CForceLanes : public CLanes< access >
{
public:
	CForceLanes( const CLanes< access > &lanes, Float4x3 &vecForce, float flStrength )
		: CLanes< access >( lanes ), m_vecForce( vecForce ), m_flStrength( flStrength ) {}
	void Push( const Float4x3 &vecAcceleration ) const { m_vecForce += vecAcceleration * m_flStrength; }

private:
	Float4x3 &m_vecForce;
	float m_flStrength;
};

template < class T >
class CBuiltinForce final : public CBuiltin< T >
{
public:
	void AddForces( FourVectors *pForces, CParticleCollection *pParticles, int nBlocks, float flStrength, void *pContext ) const override
	{
		const uint32 nStream = this->Stream( pParticles );
		this->RunOn( std::views::iota( 0, nBlocks ) | std::views::transform( [=]( int nGroup )
		{
			return CForceLanes( CLanes< CBuiltin< T >::k_Access >( pParticles, nStream, nGroup ), reinterpret_cast< Float4x3 * >( pForces )[nGroup], flStrength );
		} ), CStep( pParticles, this, flStrength, this->Stream( pParticles ) ), pContext );
	}
};

// Lanes that notice when a particle had to be moved
template < Access_t access >
class CConstrainedLanes : public CLanes< access >
{
public:
	CConstrainedLanes( const CLanes< access > &lanes, bool &bMoved ) : CLanes< access >( lanes ), m_bMoved( bMoved ) {}

	void MoveTo( const Float4x3 &vecPosition, Mask4 wrong ) const
	{
		const Mask4 moved = wrong && this->Live();
		( *this )[attributes::XYZ] = Select( moved, vecPosition, ( *this )[attributes::XYZ] );
		m_bMoved |= std::simd::any_of( moved );
	}

private:
	bool &m_bMoved;
};

// Constraints that change speeds too run once after the others
template < class T >
class CBuiltinConstraint final : public CBuiltin< T >
{
public:
	// also not our typo
	bool IsFinalConstaint() const override
	{
		if constexpr ( requires { this->ChangesSpeed(); } )
			return this->ChangesSpeed();
		return false;
	}

	bool EnforceConstraint( int nFirstBlock, int nBlocks, CParticleCollection *pParticles, void *pContext, int ) const override
	{
		bool bMoved = false;
		const uint32 nStream = this->Stream( pParticles );
		this->RunOn( std::views::iota( nFirstBlock, nFirstBlock + nBlocks ) | std::views::transform( [&, pParticles]( int nGroup )
		{
			return CConstrainedLanes( CLanes< CBuiltin< T >::k_Access >( pParticles, nStream, nGroup ), bMoved );
		} ), CStep( pParticles, this, 1, nStream ), pContext );
		return bMoved;
	}
};

// Runs after the others and changes what they made
struct Layered_t
{
};

// Always decides about the velocity even when another initializer had done so
struct SetsVelocity_t
{
};

// Gives the same result however particles are grouped
struct OrderFree_t
{
};

template < class T >
class CBuiltinInitializer final : public CBuiltin< T >
{
public:
	bool IsScrubSafe() override { return FindAnnotation< OrderFree_t >( ^^T ).has_value(); }

	bool InitMultipleOverride() override
	{
		if constexpr ( requires { this->IsLayered(); } )
			return this->IsLayered();
		return FindAnnotation< Layered_t >( ^^T ).has_value();
	}

	void InitNewParticlesScalar( CParticleCollection *pParticles, int nFirst, int nCount, int nUnset, void *pContext ) const override
	{
		float flStrength = 0;
		pParticles->CheckIfOperatorShouldRun( this, &flStrength );
		const uint32 nStream = this->Stream( pParticles );
		const uint32 nWritten = this->GetWrittenAttributes();
		if ( FindAnnotation< SetsVelocity_t >( ^^T ) )
			nUnset |= PARTICLE_ATTRIBUTE_PREV_XYZ_MASK;
		[[indeterminate]] GroupBackup_t backup;
		this->RunOn( std::views::iota( nFirst / 4, ( nFirst + nCount + 3 ) / 4 ) | std::views::transform( [=, &backup]( int nGroup )
		{
			return CNewLanes< CBuiltin< T >::k_Access >( pParticles, nStream, nGroup, nFirst, nFirst + nCount, nWritten, nUnset, backup );
		} ), CStep( pParticles, this, flStrength, this->Stream( pParticles ) ), pContext );
	}
};

template < class T >
class CBuiltinRenderer final : public CBuiltin< T >
{
public:
	void InitParams( CParticleSystemDefinition *pDef ) override
	{
		CBuiltin< T >::InitParams( pDef );
		if constexpr ( requires { this->VisibilityInputs; } )
			this->VisibilityInputs.m_nCPin = std::clamp( this->VisibilityInputs.m_nCPin, -1, MAX_PARTICLE_CONTROL_POINTS - 1 );
		if constexpr ( requires { this->Announce( pDef ); } )
			this->Announce( pDef );
	}

	uint64 GetReadControlPointMask() const override
	{
		uint64 nMask = CBuiltin< T >::GetReadControlPointMask();
		if constexpr ( requires { this->VisibilityInputs; } )
			nMask |= ControlPoint_t { this->VisibilityInputs.m_nCPin }.Mask();
		return nMask;
	}
};

struct Emission_t
{
	float m_flCount = 0;
	float m_flFrom = 0;
	float m_flTo = 0;
};

struct EmitterState_t
{
	float m_flRestartedAt = 0;
	bool m_bStopped = false;
	bool m_bDone = false;
};

// An emitter says how many and when and how long it goes on
template < class T >
class CBuiltinEmitter final : public CBuiltin< T >
{
	static EmitterState_t &State( void *pContext ) { return *static_cast< typename T::State_t * >( pContext ); }
	bool IsEndless() const { return this->EndTime() == std::numeric_limits< float >::infinity(); }

public:
	uint32 GetWrittenAttributes() const override { return PARTICLE_ATTRIBUTE_CREATION_TIME_MASK; }

	uint32 Emit( CParticleCollection *pParticles, float flStrength, void *pContext ) const override
	{
		if ( State( pContext ).m_bStopped )
			return 0;

		const Emission_t emission = this->Run( CStep( pParticles, this, flStrength, this->Stream( pParticles ) ),
			*static_cast< typename T::State_t * >( pContext ) );
		const int nFirst = pParticles->m_nActiveParticles;
		const int nFree = pParticles->m_nMaxAllowedParticles - nFirst;
		const int nCount = emission.m_flCount > 0 ? int( std::min( emission.m_flCount, float( nFree ) ) ) : 0;
		pParticles->SetNActiveParticles( nFirst + nCount );
		for ( int i = 0; i < nCount; i++ )
			*pParticles->GetFloatAttributePtrForWrite( PARTICLE_ATTRIBUTE_CREATION_TIME, nFirst + i )
				= std::lerp( emission.m_flFrom, emission.m_flTo, ( i + 1.0f ) / nCount );
		return PARTICLE_ATTRIBUTE_CREATION_TIME_MASK;
	}

	void StopEmission( CParticleCollection *, void *pContext, bool bEndlessOnly ) const override
	{
		State( pContext ).m_bStopped |= !bEndlessOnly || IsEndless();
	}

	void StartEmission( CParticleCollection *, void *pContext, bool bEndlessOnly ) const override
	{
		State( pContext ).m_bStopped &= bEndlessOnly && !IsEndless();
	}

	void Restart( CParticleCollection *pParticles, void *pContext ) override
	{
		if ( IsEndless() )
			return;
		*static_cast< typename T::State_t * >( pContext ) = {};
		State( pContext ).m_flRestartedAt = pParticles->m_flCurTime;
	}

	bool MayCreateMoreParticles( const CParticleCollection *pParticles, void *pContext ) const override
	{
		return !State( pContext ).m_bStopped && !State( pContext ).m_bDone && pParticles->m_flCurTime < State( pContext ).m_flRestartedAt + this->EndTime();
	}
};

consteval std::optional< Operator_t > OperatorAnnotation( std::meta::info member )
{
	return std::meta::is_type( member ) ? FindAnnotation< Operator_t >( member ) : std::nullopt;
}

template < template < class > class Wrapper, std::meta::info operators >
void RegisterOperators( CParticleSystemMgr *pManager, ParticleFunctionType_t nType )
{
	static constexpr auto k_Classes = std::define_static_array( std::meta::members_of( operators, std::meta::access_context::unchecked() ) );
	template for ( constexpr auto type : k_Classes )
	{
		if constexpr ( constexpr auto op = OperatorAnnotation( type ) )
		{
			static CParticleOperatorDefinition< Wrapper< typename [: type :] > > s_Definition( op->m_pszName, op->m_nId, false );
			pManager->AddParticleOperator( nType, &s_Definition );
		}
	}
}

// Collision cache shared by an effect and its children
struct CWorldCollideContextData
{
	ImpactCache_t m_Impacts;
};

CWorldCollideContextData &SharedCache( CParticleCollection *pParticles );

void RegisterSimulationOperators( CParticleSystemMgr *pManager );
void RegisterEmitters( CParticleSystemMgr *pManager );
void RegisterInitializers( CParticleSystemMgr *pManager );
void RegisterForces( CParticleSystemMgr *pManager );
void RegisterRenderers( CParticleSystemMgr *pManager );
void RegisterConstraints( CParticleSystemMgr *pManager );
