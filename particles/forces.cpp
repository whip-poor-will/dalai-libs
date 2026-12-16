// tfi 2026
#include "shared.h"

namespace forces
{
	using namespace attributes;
	using attributes::YAW;

	class [[=Operator_t { "random force" }, =Reads_t { PARTICLE_ID }]] CRandomForce : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "min force", "0 0 0" }]] Vector m_vecMin;
		[[=Param_t { "max force", "0 0 0" }]] Vector m_vecMax;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p.Push( p.Redraw( std::bit_cast< uint32 >( step.m_flTime ) ).Random( m_vecMin, m_vecMax ) );
		}
	};

	Float4x3 Twist( const Float4x3 &vecFromCenter, const Float4x3 &vecAxis )
	{
		// gets weaker along the axis, effects rely on it
		return Cross( vecFromCenter.Normalized(), vecAxis );
	}

	class [[=Operator_t { "twist around axis" }, =Reads_t { XYZ }]] CTwistAroundAxis : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "amount of force", "0" }]] float m_flAmount;
		[[=Param_t { "twist axis", "0 0 1" }]] Vector m_vecAxis;
		[[=Param_t { "object local space axis 0/1", "0" }]] bool m_bLocal;

		static constexpr ControlPoint_t k_Center { 0 };

		uint64 GetReadControlPointMask() const override { return k_Center.Mask(); }

		void Run( auto particles, const CStep &step ) const
		{
			const Frame4_t frame = step.FrameNow( k_Center );
			const Float4x3 vecAxis = ( m_bLocal ? frame.RightForwardUp( m_vecAxis ) : m_vecAxis ).Normalized();
			for ( auto p : particles )
				p.Push( Twist( p[XYZ] - frame.m_vecOrigin, vecAxis ) * m_flAmount );
		}
	};

	class [[=Operator_t { "Create vortices from parent particles" }, =Reads_t { XYZ }]] CVorticesFromParent : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "amount of force", "0" }]] float m_flAmount;
		[[=Param_t { "twist axis", "0 0 1" }]] Vector m_vecAxis;
		[[=Param_t { "flip twist axis with yaw", "0" }]] bool m_bFlipWithYaw;

		void Run( auto particles, const CStep &step ) const
		{
			const CParticleCollection *pParent = step.Parent();
			const Vector vecAxis = m_vecAxis.Normalized();
			for ( int i = 0; pParent && i < pParent->m_nActiveParticles; i++ )
			{
				const Vector vecCenter = pParent->GetVectorAttributeValue( PARTICLE_ATTRIBUTE_XYZ, i );
				const float flRadius = std::abs( *pParent->GetFloatAttributePtr( PARTICLE_ATTRIBUTE_RADIUS, i ) );
				const bool bFlip = m_bFlipWithYaw && *pParent->GetFloatAttributePtr( PARTICLE_ATTRIBUTE_YAW, i ) >= M_PI_F;
				const float flAmount = m_flAmount * *pParent->GetFloatAttributePtr( PARTICLE_ATTRIBUTE_ALPHA, i ) * ( bFlip ? -1 : 1 );
				if ( !( flRadius > 0 ) )
					continue;
				for ( auto p : particles )
				{
					const Float4x3 vecAway = p[XYZ] - vecCenter;
					p.Push( Twist( vecAway, vecAxis ) * ( Clamp01( 1.0f - Dot( vecAway, vecAway ) / ( flRadius * flRadius ) ) * flAmount ) );
				}
			}
		}
	};

	class [[=Operator_t { "Pull towards control point" }, =Reads_t { XYZ }]] CPullTowardsControlPoint : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "amount of force", "0" }]] float m_flAmount;
		[[=Param_t { "falloff power", "2" }]] float m_flFalloff;
		[[=Param_t { "control point number", "0" }]] ControlPoint_t m_ControlPoint;

		void Run( auto particles, const CStep &step ) const
		{
			// only whole quarters count so 0.4 is really 0.25
			const float flPower = std::trunc( m_flFalloff * 4 ) / 4;
			for ( auto p : particles )
			{
				const Float4x3 vecToCenter = Float4x3( step.ControlPoint( m_ControlPoint ).m_Position ) - p[XYZ];
				const Float4 flDistance = vecToCenter.Length();
				p.Push( vecToCenter.Normalized() * Select( flDistance > 0.0f, LimitHuge( m_flAmount * Pow( flDistance, -flPower ) ), Float4( 0.0f ) ) );
			}
		}
	};

	class [[=Operator_t { "time varying force" }, =Reads_t { CREATION_TIME }]] CTimeVaryingForce : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "time to start transition", "0" }]] float m_flStart;
		[[=Param_t { "starting force", "0 0 0" }]] Vector m_vecFirst;
		[[=Param_t { "time to end transition", "10" }]] float m_flEnd;
		[[=Param_t { "ending force", "0 0 0" }]] Vector m_vecLast;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p.Push( Lerp( m_vecFirst, m_vecLast, Fraction( AgeOf( p, step ), m_flStart, m_flEnd ) ) );
		}
	};

	// Gradient of the noise
	Float4x3 NoiseSlope( const Float4x3 &v )
	{
		constexpr float k_flReach = 0.5f;
		const auto Along = [&]( const Vector &vecAxis ) { return Noise( v + vecAxis * k_flReach ) - Noise( v - vecAxis * k_flReach ); };
		return Float4x3( Along( Vector( 1, 0, 0 ) ), Along( Vector( 0, 1, 0 ) ), Along( Vector( 0, 0, 1 ) ) ) * ( 0.5f / k_flReach );
	}

	template < char chNumber >
	struct Octave_t
	{
		static constexpr std::string_view k_Amounts[] = { "1 1 1", ".5 .5 .5", ".25 .25 .25", ".125 .125 .125" };

		[[=Param_t { std::string( "Noise scale " ) + chNumber, chNumber == '0' ? "1" : "0" }]] float m_flScale;
		[[=Param_t { std::string( "Noise amount " ) + chNumber, k_Amounts[chNumber - '0'] }]] Vector m_vecAmount;

		Float4x3 At( const Float4x3 &v ) const { return m_flScale != 0 ? NoiseSlope( v * m_flScale ) * m_vecAmount : Vector( 0, 0, 0 ); }
	};

	class [[=Operator_t { "turbulent force" }, =Reads_t { XYZ }]] CTurbulentForce : public CParticleOperatorInstance
	{
	public:
		Octave_t< '0' > m_First;
		Octave_t< '1' > m_Second;
		Octave_t< '2' > m_Third;
		Octave_t< '3' > m_Fourth;

		void Run( auto particles, const CStep & ) const
		{
			for ( auto p : particles )
				p.Push( m_First.At( p[XYZ] ) + m_Second.At( p[XYZ] ) + m_Third.At( p[XYZ] ) + m_Fourth.At( p[XYZ] ) );
		}
	};

	class [[=Operator_t { "Force based on distance from plane" }, =Reads_t { XYZ }]] CForceFromPlane : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Min distance from plane", "0" }]] float m_flMin;
		[[=Param_t { "Force at Min distance", "0 0 0" }]] Vector m_vecNear;
		[[=Param_t { "Max Distance from plane", "1" }]] float m_flMax;
		[[=Param_t { "Force at Max distance", "0 0 0" }]] Vector m_vecFar;
		[[=Param_t { "Plane Normal", "0 0 1" }]] Vector m_vecNormal;
		[[=Param_t { "Control point number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "Exponent", "1" }, =Clamp_t { 0, FLT_MAX }]] float m_flExponent;

		void Run( auto particles, const CStep &step ) const
		{
			const Vector vecNormal = m_vecNormal.Normalized();
			for ( auto p : particles )
			{
				const Float4 flDistance = Dot( p[XYZ] - step.ControlPoint( m_ControlPoint ).m_Position, vecNormal );
				p.Push( Lerp( m_vecNear, m_vecFar, Pow( Fraction( flDistance, m_flMin, m_flMax ), m_flExponent ) ) );
			}
		}
	};
}

void RegisterForces( CParticleSystemMgr *pManager )
{
	RegisterOperators< CBuiltinForce, ^^forces >( pManager, FUNCTION_FORCEGENERATOR );
}
