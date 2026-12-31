// tfi 2026
#include "shared.h"

#include "bitmap/psheet.h"

#include <array>
#include <random>

namespace initializers
{
	using namespace attributes;
	using attributes::YAW;

	Float4x3 RandomInSphere( const auto &p, std::source_location where = std::source_location::current() )
	{
		return p.RandomDirection( where ) * p.Random( 0, 1, 1 / 3.0f );
	}

	Float4x3 BiasedDirection( const auto &p, const Vector &vecOnlyPositive, const Vector &vecBias,
		std::source_location where = std::source_location::current() )
	{
		const auto Biased = []( Float4 fl, Float4 flOnlyPositive, Float4 flBias ) { return Select( flOnlyPositive != 0.0f, Abs( fl ), fl ) * flBias; };
		return ForEachAxis( Biased, p.RandomDirection( where ), Float4x3( vecOnlyPositive ), Float4x3( vecBias ) ).Normalized();
	}

	// Marks particles that should never be seen
	void Discard( const auto &p, Mask4 unwanted )
	{
		p[LIFE_DURATION] = Select( unwanted, Float4( -1.0f ), p[LIFE_DURATION] );
	}

	void PickHitboxPoints( const auto &p, const CStep &step, const auto &op, Int4 nHitboxes, Float4x3 *pPositions )
	{
		const Mask4 live = p.Live();
		std::array< CStep::ModelPoint_t, 4 > points {};
		for ( int i = 0; i < 4; i++ )
		{
			if ( live[i] )
				points[i] = step.RandomPointOnModel( op.m_ControlPoint, op.m_nTries, op.m_flScale, op.m_vecBias, nHitboxes[i] );
		}
		p[HITBOX_INDEX] = Int4( [&]( int i ) { return points[i].m_nHitbox; } );
		p[HITBOX_RELATIVE_XYZ] = Float4x3( [&]( int i ) { return points[i].m_vecRelative; } );
		if ( pPositions )
			*pPositions = Float4x3( [&]( int i ) { return points[i].m_vecPosition; } );
	}

	Float4x3 NoisePlace( const auto &p, const auto &op )
	{
		const Float4 flTime = ( p[CREATION_TIME] + op.m_flTimeOffset ) * op.m_flTimeScale;
		return ( p[XYZ] + op.m_vecSpaceOffset ) * op.m_flSpaceScale + Float4x3( flTime, flTime, flTime );
	}

	Vector LimitLight( const Vector &vecLight, const auto &op )
	{
		return vecLight.Min( ToVector( op.m_TintMax ) ).Max( ToVector( op.m_TintMin ) ) * op.m_flAmplify;
	}

	Float4x3 Tint( const Float4x3 &vecBase, const Float4x3 &vecLight, float flAmount, int nBlendMode )
	{
		return ForEachAxis( [=]( Float4 flBase, Float4 flLight ) -> Float4
		{
			const auto Blended = [=] -> Float4
			{
				switch ( nBlendMode )
				{
				case 1: return Select( flLight < 0.5f, 2.0f * flBase * flLight, 1.0f - 2.0f * ( 1.0f - flBase ) * ( 1.0f - flLight ) );
				case 2: return std::simd::min( flBase, flLight );
				case 3: return std::simd::max( flBase, flLight );
				case 4: return flBase * flLight;
				default: return flLight;
				}
			};
			return Clamp01( Lerp( flBase, Blended(), flAmount ) );
		}, vecBase, vecLight );
	}

	class [[=Operator_t { "Position Along Ring", OPERATOR_PI_POSITION }, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { CREATION_TIME, PARTICLE_ID }]]
		CPositionAlongRing : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "control point number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "initial radius", "0" }]] float m_flRadius;
		[[=Param_t { "thickness", "0" }]] float m_flThickness;
		[[=Param_t { "min initial speed", "0" }]] float m_flSpeedMin;
		[[=Param_t { "max initial speed", "0" }]] float m_flSpeedMax;
		[[=Param_t { "roll", "0" }]] float m_flRoll;
		[[=Param_t { "pitch", "0" }]] float m_flPitch;
		[[=Param_t { "even distribution", "0" }]] bool m_bEven;
		[[=Param_t { "even distribution count", "-1" }]] float m_flEvenCount;
		[[=Param_t { "XY velocity only", "1" }]] bool m_bFlatVelocity;
		[[=Param_t { "Override CP (X/Y/Z *= Radius/Thickness/Speed)", "-1" }]] NumericControlPoint_t m_Override;

		struct State_t
		{
			float m_flServed = 0;
		};

		void Run( auto particles, const CStep &step, State_t &state ) const
		{
			const Vector vecScale = m_Override ? step.ControlPoint( m_Override ).m_Position : Vector( 1, 1, 1 );
			for ( auto p : particles )
			{
				const float flPerTurn = m_flEvenCount == -1 ? p.BatchSize() : std::max( m_flEvenCount, 1.0f );
				const Float4 flTurn = m_bEven ? Float4( [&]( int i ) { return ( state.m_flServed + p.Order( i ) ) / flPerTurn; } ) : p.Random( 0, 1 );
				const Float4x3 vecCircle = Float4x3( Cos( flTurn * ( 2 * M_PI_F ) ), Sin( flTurn * ( 2 * M_PI_F ) ), 0.0f ) * ( m_flRadius * vecScale.x );
				const Float4x3 vecTilted = RotateAbout( RotateAbout( vecCircle, Vector( 0, 1, 0 ), DEG2RAD( m_flPitch ) ),
					Vector( 1, 0, 0 ), DEG2RAD( m_flRoll ) );
				const Float4x3 vecOffset = step.FrameAt( m_ControlPoint, p[CREATION_TIME] ).Rotate( vecTilted )
					+ RandomInSphere( p ) * ( m_flThickness * vecScale.y );
				Float4x3 vecVelocity = vecOffset.Normalized() * p.Random( m_flSpeedMin, m_flSpeedMax ) * vecScale.z;
				if ( m_bFlatVelocity )
					vecVelocity.z = 0.0f;
				p[XYZ] = step.FrameAt( m_ControlPoint, p[CREATION_TIME] ).m_vecOrigin + vecOffset;
				p[PREV_XYZ] = p[XYZ] - vecVelocity * step.m_flPreviousDt;
				if ( p.Order( 3 ) >= p.BatchSize() - 1 )
					state.m_flServed += p.BatchSize();
			}
		}
	};

	class [[=Operator_t { "Position Along Path Random", OPERATOR_PI_POSITION }, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { CREATION_TIME, PARTICLE_ID }]]
		CPositionAlongPath : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "maximum distance", "0" }]] float m_flMaxDistance;
		[[=Param_t { "bulge", "0" }]] float m_flBulge;
		Path_t<> m_Path;
		[[=Param_t { "randomly select sequential CP pairs between start and end points", "0" }]] bool m_bPairs;

		uint64 GetReadControlPointMask() const override { return m_bPairs ? m_Path.MaskOfChain() : 0; }

		void Run( auto particles, const CStep &step ) const
		{
			const auto [nLow, nHigh] = std::minmax( m_Path.m_Start.m_nValue, m_Path.m_End.m_nValue );
			for ( auto p : particles )
			{
				const Float4 flAlong = p.Random( 0, 1 );
				const Int4 nFirst = p.RandomInt( nLow, std::max( nLow, nHigh - 1 ) );
				const Float4x3 vecOnPath( [&]( int i )
				{
					const CPathParameters path = m_bPairs
						? m_Path.Between( nFirst[i], std::min( nFirst[i] + 1, nHigh ), m_flBulge )
						: m_Path.Whole( m_flBulge );
					return step.PointOnPath( path, p[CREATION_TIME][i], flAlong[i] );
				} );
				p[XYZ] = p[PREV_XYZ] = vecOnPath
					+ p.Random( Vector( -m_flMaxDistance, -m_flMaxDistance, -m_flMaxDistance ),
						Vector( m_flMaxDistance, m_flMaxDistance, m_flMaxDistance ) );
			}
		}
	};

	class [[=Operator_t { "Move Particles Between 2 Control Points" }, =SetsVelocity_t {}, =Writes_t { XYZ, PREV_XYZ, LIFE_DURATION }, =Reads_t { TRAIL_LENGTH, PARTICLE_ID }]]
		CMoveBetweenControlPoints : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "minimum speed", "1" }]] float m_flSpeedMin;
		[[=Param_t { "maximum speed", "1" }]] float m_flSpeedMax;
		[[=Param_t { "end spread", "0" }]] float m_flSpread;
		[[=Param_t { "start offset", "0" }]] float m_flStartOffset;
		[[=Param_t { "end offset", "0" }]] float m_flEndOffset;
		[[=Param_t { "bias lifetime by trail length", "0" }]] bool m_bAddTrailLength;
		[[=Param_t { "end control point", "1" }]] ControlPoint_t m_End;

		bool IsLayered() const { return m_bAddTrailLength; }

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4x3 vecTarget = Float4x3( step.ControlPoint( m_End ).m_Position ) + RandomInSphere( p ) * m_flSpread;
				const Float4x3 vecDirection = ( vecTarget - p[XYZ] ).Normalized();
				const Float4x3 vecStart = p[XYZ] + vecDirection * m_flStartOffset;
				const Float4 flSpeed = std::simd::max( p.Random( m_flSpeedMin, m_flSpeedMax ), Float4( 0.001f ) );
				p[LIFE_DURATION] = ( vecTarget + vecDirection * m_flEndOffset - vecStart ).Length() / flSpeed
					+ ( m_bAddTrailLength ? p[TRAIL_LENGTH] : Float4( 0.0f ) );
				p[XYZ] = vecStart;
				p[PREV_XYZ] = vecStart - vecDirection * flSpeed * step.m_flPreviousDt;
			}
		}
	};

	class [[=Operator_t { "Position Within Sphere Random", OPERATOR_PI_POSITION }, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { CREATION_TIME, PARTICLE_ID }]]
		CPositionWithinSphere : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "distance_min", "0" }]] float m_flDistanceMin;
		[[=Param_t { "distance_max", "0" }]] float m_flDistanceMax;
		[[=Param_t { "distance_bias", "1 1 1" }]] Vector m_vecBias;
		[[=Param_t { "distance_bias_absolute_value", "0 0 0" }]] Vector m_vecOnlyPositive;
		[[=Param_t { "bias in local system", "0" }]] bool m_bLocalBias;
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "speed_min", "0" }]] float m_flSpeedMin;
		[[=Param_t { "speed_max", "0" }]] float m_flSpeedMax;
		[[=Param_t { "speed_random_exponent", "1" }]] float m_flSpeedExponent;
		[[=Param_t { "speed_in_local_coordinate_system_min", "0 0 0" }]] Vector m_vecLocalSpeedMin;
		[[=Param_t { "speed_in_local_coordinate_system_max", "0 0 0" }]] Vector m_vecLocalSpeedMax;
		[[=Param_t { "randomly distribute to highest supplied Control Point", "0" }]] bool m_bAnyControlPoint;
		[[=Param_t { "randomly distribution growth time", "0" }]] float m_flGrowthTime;
		[[=Param_t { "create in model", "0" }]] int m_nCreateInModel;

		uint64 GetReadControlPointMask() const override { return m_bAnyControlPoint ? k_nAllControlPoints << m_ControlPoint.m_nValue : 0; }

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Int4 nControlPoints = PickControlPoints( p, step );
				const Frame4_t frame = m_bAnyControlPoint ? step.FrameAt( nControlPoints, p[CREATION_TIME] ) : step.FrameAt( m_ControlPoint, p[CREATION_TIME] );

				const Float4x3 vecDirection = Direction( p, frame );
				p[XYZ] = frame.m_vecOrigin + vecDirection * Distance( p );
				if ( m_nCreateInModel )
					p[XYZ] = InsideModel( p, step, frame, nControlPoints );

				Float4x3 vecVelocity = frame.AlongAxes( p.Random( m_vecLocalSpeedMin, m_vecLocalSpeedMax ) );
				if ( m_flSpeedMax > 0 )
					vecVelocity += vecDirection * p.Random( m_flSpeedMin, m_flSpeedMax, m_flSpeedExponent );
				p[PREV_XYZ] = p[XYZ] - vecVelocity * step.m_flPreviousDt;
			}
		}

	private:
		Int4 PickControlPoints( const auto &p, const CStep &step ) const
		{
			if ( !m_bAnyControlPoint )
				return m_ControlPoint.m_nValue;
			const float flGrown = m_flGrowthTime > 0 ? std::min( step.m_flTime / m_flGrowthTime, 1.0f ) : 1.0f;
			const int nLast = std::max( m_ControlPoint.m_nValue, int( step.HighestControlPoint() * flGrown ) );
			return p.RandomInt( m_ControlPoint.m_nValue, nLast );
		}

		Float4x3 Direction( const auto &p, const Frame4_t &frame ) const
		{
			const Float4x3 vecDirection = BiasedDirection( p, m_vecOnlyPositive, m_vecBias );
			return m_bLocalBias ? frame.Rotate( vecDirection ) : vecDirection;
		}

		// An exponent of a third spreads particles evenly through the volume
		Float4 Distance( const auto &p ) const { return p.Random( m_flDistanceMin, m_flDistanceMax, 1 / 3.0f ); }

		Float4x3 InsideModel( const auto &p, const CStep &step, const Frame4_t &frame, Int4 nControlPoints ) const
		{
			return Float4x3( [&]( int i )
			{
				Vector vecPoint = p[XYZ].Lane( i );
				for ( int nTry = 1; !step.MoveInsideObject( nControlPoints[i], &vecPoint ) && nTry < 10; nTry++ )
				{
					const auto again = p.Redraw( nTry );
					vecPoint = ( frame.m_vecOrigin + Direction( again, frame ) * Distance( again ) ).Lane( i );
				}
				return vecPoint;
			} );
		}
	};

	class [[=Operator_t { "Velocity Random" }, =Layered_t {}, =Writes_t { PREV_XYZ }, =Reads_t { CREATION_TIME, PARTICLE_ID }]]
		CVelocityRandom : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "random_speed_min", "0" }]] float m_flSpeedMin;
		[[=Param_t { "random_speed_max", "0" }]] float m_flSpeedMax;
		[[=Param_t { "speed_in_local_coordinate_system_min", "0 0 0" }]] Vector m_vecLocalMin;
		[[=Param_t { "speed_in_local_coordinate_system_max", "0 0 0" }]] Vector m_vecLocalMax;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				Float4x3 vecVelocity = step.FrameAt( m_ControlPoint, p[CREATION_TIME] ).Rotate( p.Random( m_vecLocalMin, m_vecLocalMax ) );
				if ( m_flSpeedMax > 0 )
					vecVelocity += p.Random( Vector( m_flSpeedMin, m_flSpeedMin, m_flSpeedMin ), Vector( m_flSpeedMax, m_flSpeedMax, m_flSpeedMax ) );
				p[PREV_XYZ] += vecVelocity * -step.m_flPreviousDt;
			}
		}
	};

	class [[=Operator_t { "Position on Model Random", OPERATOR_PI_POSITION }, =Writes_t { XYZ, PREV_XYZ, HITBOX_INDEX, HITBOX_RELATIVE_XYZ }]]
		CPositionOnModel : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "force to be inside model", "0" }]] int m_nTries;
		[[=Param_t { "model hitbox scale", "1.0" }]] float m_flScale;
		[[=Param_t { "direction bias", "0 0 0" }]] Vector m_vecBias;
		[[=Param_t { "desired hitbox", "-1" }]] int m_nHitbox;
		[[=Param_t { "hitbox scale", "1.0" }]] int m_nIgnored;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				PickHitboxPoints( p, step, *this, m_nHitbox, &p[XYZ] );
				p[PREV_XYZ] = p[XYZ];
			}
		}
	};

	class [[=Operator_t { "Position Within Box Random", OPERATOR_PI_POSITION }, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { CREATION_TIME, PARTICLE_ID }]]
		CPositionWithinBox : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "min", "0 0 0" }]] Vector m_vecMin;
		[[=Param_t { "max", "0 0 0" }]] Vector m_vecMax;
		[[=Param_t { "control point number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "use local space", "0" }]] bool m_bLocal;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Frame4_t frame = step.FrameAt( m_ControlPoint, p[CREATION_TIME] );
				const Float4x3 vecOffset = p.Random( m_vecMin, m_vecMax );
				p[XYZ] = p[PREV_XYZ] = m_bLocal ? frame.Place( vecOffset ) : frame.m_vecOrigin + vecOffset;
			}
		}
	};

	class [[=Operator_t { "Rotation Speed Random" }, =Layered_t {}, =Writes_t { ROTATION_SPEED }, =Reads_t { PARTICLE_ID }]]
		CRotationSpeedRandom : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "rotation_speed_constant", "0" }]] float m_flConstant;
		[[=Param_t { "rotation_speed_random_min", "0" }]] float m_flMin;
		[[=Param_t { "rotation_speed_random_max", "360" }]] float m_flMax;
		[[=Param_t { "rotation_speed_random_exponent", "1" }]] float m_flExponent;
		[[=Param_t { "randomly_flip_direction", "1" }]] bool m_bFlip;

		void Run( auto particles, const CStep & ) const
		{
			for ( auto p : particles )
			{
				const Float4 flSpeed = ( m_flConstant + p.Random( m_flMin, m_flMax, m_flExponent ) ) * k_flRadiansPerDegree;
				p[ROTATION_SPEED] += Select( Mask4( m_bFlip ) && p.Random( 0, 1 ) < 0.5f, -flSpeed, flSpeed );
			}
		}
	};

	class [[=Operator_t { "Lifetime Random" }, =Writes_t { LIFE_DURATION }, =Reads_t { PARTICLE_ID }]] CLifetimeRandom : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "lifetime_min", "0" }]] float m_flMin;
		[[=Param_t { "lifetime_max", "0" }]] float m_flMax;
		[[=Param_t { "lifetime_random_exponent", "1" }]] float m_flExponent;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p[LIFE_DURATION] = p.Random( m_flMin, m_flMax, m_flExponent ) * step.m_flStrength;
		}
	};

	class [[=Operator_t { "Alpha Random", OPERATOR_PI_ALPHA }, =Writes_t { ALPHA }, =Reads_t { PARTICLE_ID }]] CAlphaRandom : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "alpha_min", "255" }]] int m_nMin;
		[[=Param_t { "alpha_max", "255" }]] int m_nMax;
		[[=Param_t { "alpha_random_exponent", "1" }]] float m_flExponent;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p[ALPHA] = p.Random( m_nMin / 255.0f, m_nMax / 255.0f, m_flExponent ) * step.m_flStrength;
		}
	};

	class [[=Operator_t { "Radius Random", OPERATOR_PI_RADIUS }, =Writes_t { RADIUS }, =Reads_t { PARTICLE_ID }]] CRadiusRandom : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "radius_min", "1" }]] float m_flMin;
		[[=Param_t { "radius_max", "1" }]] float m_flMax;
		[[=Param_t { "radius_random_exponent", "1" }]] float m_flExponent;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p[RADIUS] = p.Random( m_flMin, m_flMax, m_flExponent ) * step.m_flStrength;
		}
	};

	class [[=Operator_t { "Rotation Random", OPERATOR_PI_ROTATION }, =Writes_t { ROTATION }, =Reads_t { PARTICLE_ID }]]
		CRotationRandom : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "rotation_initial", "0" }]] float m_flInitial;
		[[=Param_t { "rotation_offset_min", "0" }]] float m_flMin;
		[[=Param_t { "rotation_offset_max", "360" }]] float m_flMax;
		[[=Param_t { "rotation_random_exponent", "1" }]] float m_flExponent;

		void Run( auto particles, const CStep & ) const
		{
			for ( auto p : particles )
				p[ROTATION] = ( m_flInitial + p.Random( m_flMin, m_flMax, m_flExponent ) ) * k_flRadiansPerDegree;
		}
	};

	class [[=Operator_t { "Rotation Yaw Random", OPERATOR_PI_YAW }, =Writes_t { YAW }, =Reads_t { PARTICLE_ID }]] CRotationYawRandom : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "yaw_initial", "0" }]] float m_flInitial;
		[[=Param_t { "yaw_offset_min", "0" }]] float m_flMin;
		[[=Param_t { "yaw_offset_max", "360" }]] float m_flMax;
		[[=Param_t { "yaw_random_exponent", "1" }]] float m_flExponent;

		void Run( auto particles, const CStep & ) const
		{
			for ( auto p : particles )
				p[YAW] = ( m_flInitial + p.Random( m_flMin, m_flMax, m_flExponent ) ) * k_flRadiansPerDegree;
		}
	};

	class [[=Operator_t { "Color Random" }, =Reads_t { PARTICLE_ID }]] CColorRandom : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "color1", "255 255 255 255" }]] Color m_Color1;
		[[=Param_t { "color2", "255 255 255 255" }]] Color m_Color2;
		[[=Param_t { "tint_perc", "0.0" }]] float m_flTint;
		[[=Param_t { "tint control point", "0" }]] ControlPoint_t m_TintControlPoint;
		[[=Param_t { "tint clamp min", "0 0 0 0" }]] Color m_TintMin;
		[[=Param_t { "tint clamp max", "255 255 255 255" }]] Color m_TintMax;
		[[=Param_t { "tint update movement threshold", "32" }]] float m_flTintTolerance;
		[[=Param_t { "tint blend mode", "0" }]] int m_nBlendMode;
		[[=Param_t { "light amplification amount", "1" }]] float m_flAmplify;
		[[=Param_t { "output field", "6", "intchoice particlefield_vector" }]] VectorField_t< FIELD_WRITE > m_Output;

		struct State_t
		{
			std::optional< Vector > m_LightSampledAt;
		};

		void Run( auto particles, const CStep &step, State_t &state ) const
		{
			const Vector vecLight = m_flTint != 0
				? LimitLight( step.LightAt( m_TintControlPoint, m_flTintTolerance, state.m_LightSampledAt ), *this )
				: Vector( 0, 0, 0 );
			for ( auto p : particles )
				p.Set( m_Output, Tint( Lerp( ToVector( m_Color1 ), ToVector( m_Color2 ), p.Random( 0, 1 ) ), vecLight, m_flTint, m_nBlendMode ) );
		}
	};

	class [[=Operator_t { "Color Lit Per Particle", OPERATOR_PI_TINT_RGB }, =Writes_t { TINT_RGB }, =Reads_t { XYZ, PARTICLE_ID }]]
		CColorLitPerParticle : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "color1", "255 255 255 255" }]] Color m_Color1;
		[[=Param_t { "color2", "255 255 255 255" }]] Color m_Color2;
		[[=Param_t { "light bias", "0.0" }]] float m_flTint;
		[[=Param_t { "tint clamp min", "0 0 0 0" }]] Color m_TintMin;
		[[=Param_t { "tint clamp max", "255 255 255 255" }]] Color m_TintMax;
		[[=Param_t { "tint blend mode", "0" }]] int m_nBlendMode;
		[[=Param_t { "light amplification amount", "1" }]] float m_flAmplify;

		void Run( auto particles, const CStep & ) const
		{
			for ( auto p : particles )
			{
				const Mask4 live = p.Live();
				const Float4x3 vecLight( [&]( int i )
				{
					Color light( 0, 0, 0, 0 );
					if ( live[i] && m_flTint != 0 )
						g_pParticleSystemMgr->Query()->GetLightingAtPoint( p[XYZ].Lane( i ), light );
					return LimitLight( ToVector( light ), *this );
				} );
				p[TINT_RGB] = Tint( Lerp( ToVector( m_Color1 ), ToVector( m_Color2 ), p.Random( 0, 1 ) ), vecLight, m_flTint, m_nBlendMode );
			}
		}
	};

	class [[=Operator_t { "Trail Length Random" }, =Writes_t { TRAIL_LENGTH }, =Reads_t { PARTICLE_ID }]] CTrailLengthRandom : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "length_min", "0.1" }]] float m_flMin;
		[[=Param_t { "length_max", "0.1" }]] float m_flMax;
		[[=Param_t { "length_random_exponent", "1" }]] float m_flExponent;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p[TRAIL_LENGTH] = p.Random( m_flMin, m_flMax, m_flExponent ) * step.m_flStrength;
		}
	};

	class [[=Operator_t { "Sequence Random" }, =Writes_t { SEQUENCE_NUMBER }, =Reads_t { PARTICLE_ID }]] CSequenceRandom : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "sequence_min", "0", "sheetsequencepicker" }, =Clamp_t { 0, 1024 }]] int m_nMin;
		[[=Param_t { "sequence_max", "0", "sheetsequencepicker" }, =Clamp_t { 0, 1024 }]] int m_nMax;
		[[=Param_t { "shuffle", "0" }]] bool m_bShuffle;
		[[=Param_t { "linear", "0" }]] bool m_bLinear;

		static constexpr int k_nMaxShuffled = 64;

		struct State_t
		{
			uint32 m_nServed = 0;
			std::array< uint16, k_nMaxShuffled > m_Order;
		};

		void Run( auto particles, const CStep &, State_t &state ) const
		{
			const auto [nMin, nMax] = std::minmax( { m_nMin, m_nMax } );
			const uint32 nCount = nMax - nMin + 1;
			const bool bShuffle = m_bShuffle && nCount <= k_nMaxShuffled;
			for ( auto p : particles )
			{
				const Int4 nRandom = p.RandomInt( nMin, nMax );
				const Int4 nSeeds = p.RandomInt( 0, 1 << 24 );
				const Mask4 live = p.Live();
				p[SEQUENCE_NUMBER] = Float4( [&]( int i ) -> float
				{
					if ( !( m_bLinear || bShuffle ) || !live[i] )
						return nRandom[i];
					const uint32 nPlace = state.m_nServed++ % nCount;
					if ( m_bLinear )
						return nMin + nPlace;
					const auto order = std::span( state.m_Order ).first( nCount );
					if ( nPlace == 0 )
					{
						std::ranges::iota( order, nMin );
						std::ranges::shuffle( order, std::minstd_rand( nSeeds[i] ) );
					}
					return order[nPlace];
				} );
			}
		}
	};

	class [[=Operator_t { "Position Modify Offset Random" }, =Layered_t {}, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { CREATION_TIME, RADIUS, PARTICLE_ID }]]
		CPositionOffset : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "offset min", "0 0 0" }]] Vector m_vecMin;
		[[=Param_t { "offset max", "0 0 0" }]] Vector m_vecMax;
		[[=Param_t { "offset in local space 0/1", "0" }]] bool m_bLocal;
		[[=Param_t { "offset proportional to radius 0/1", "0" }]] bool m_bByRadius;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4x3 vecOffset = p.Random( m_vecMin, m_vecMax ) * ( m_bByRadius ? p[RADIUS] : Float4( 1.0f ) );
				p.Shift( m_bLocal ? step.FrameAt( m_ControlPoint, p[CREATION_TIME] ).Rotate( vecOffset ) : vecOffset );
			}
		}
	};

	class [[=Operator_t { "Position Modify Warp Random" }, =Layered_t {}, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { CREATION_TIME, PARTICLE_ID }]]
		CPositionWarp : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "control point number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "warp min", "1 1 1" }]] Vector m_vecMin;
		[[=Param_t { "warp max", "1 1 1" }]] Vector m_vecMax;
		[[=Param_t { "warp transition time (treats min/max as start/end sizes)", "0" }]] float m_flTransition;
		[[=Param_t { "warp transition start time", "0" }]] float m_flStart;
		[[=Param_t { "reverse warp (0/1)", "0" }]] bool m_bReverse;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4 flPart = Fraction( p[CREATION_TIME], m_flStart, m_flStart + m_flTransition );
				const Float4x3 vecWarp = m_flTransition != 0 ? Lerp( m_vecMin, m_vecMax, m_bReverse ? 1.0f - flPart : flPart ) : p.Random( m_vecMin, m_vecMax );
				const Frame4_t frame = step.FrameAt( m_ControlPoint, p[CREATION_TIME] );
				for ( Float4x3 *pPoint : { &p[XYZ], &p[PREV_XYZ] } )
					*pPoint = frame.m_vecOrigin + frame.AlongAxes( frame.AxesOf( *pPoint - frame.m_vecOrigin ) * vecWarp );
			}
		}
	};

	class [[=Operator_t { "Position Modify Place On Ground" }, =Layered_t {}, =Writes_t { XYZ, PREV_XYZ, LIFE_DURATION }]]
		CPositionPlaceOnGround : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "offset", "0" }]] float m_flOffset;
		[[=Param_t { "kill on no collision", "0" }]] bool m_bKill;
		[[=Param_t { "include water", "0" }]] bool m_bWater;
		[[=Param_t { "max trace length", "128" }]] float m_flLength;
		[[=Param_t { "collision group", "NONE" }]] CollisionGroup_t m_Group;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Ground4_t ground = FindGround( p, step, *this, 0 );
				p.Shift( ground.m_vecPosition - p[XYZ] );
				Discard( p, ground.m_Missed && Mask4( m_bKill ) );
			}
		}
	};

	class [[=Operator_t { "Remap Noise to Scalar" }, =OrderFree_t {}, =Reads_t { XYZ, CREATION_TIME }]] CRemapNoise : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "time noise coordinate scale", "0.1" }]] float m_flTimeScale;
		[[=Param_t { "spatial noise coordinate scale", "0.001" }]] float m_flSpaceScale;
		[[=Param_t { "output field", "3", "intchoice particlefield_scalar" }]] ScalarField_t< FIELD_WRITE > m_Output;
		[[=Param_t { "time coordinate offset", "0" }]] float m_flTimeOffset;
		[[=Param_t { "spatial coordinate offset", "0 0 0" }]] Vector m_vecSpaceOffset;
		[[=Param_t { "absolute value", "0" }]] bool m_bAbsolute;
		[[=Param_t { "invert absolute value", "0" }]] bool m_bInvert;
		[[=Param_t { "output minimum", "0" }]] float m_flMin;
		[[=Param_t { "output maximum", "1" }]] float m_flMax;
		[[=Param_t { "world time noise coordinate scale", "0" }]] float m_flWorldTimeScale;

		void Run( auto particles, const CStep & ) const
		{
			const float flWorldTime = m_flWorldTimeScale != 0 ? float( Plat_FloatTime() * m_flWorldTimeScale ) : 0;
			for ( auto p : particles )
			{
				const Float4x3 vecWhere = NoisePlace( p, *this ) + Vector( flWorldTime, flWorldTime, flWorldTime );
				p.Set( m_Output,
					Lerp( Float4( AuthoredAngle( m_Output, m_flMin ) ), Float4( AuthoredAngle( m_Output, m_flMax ) ),
						NoiseFraction( Noise( vecWhere ), m_bAbsolute, m_bInvert ) ) );
			}
		}
	};

	class [[=Operator_t { "Velocity Noise" }, =Layered_t {}, =Writes_t { PREV_XYZ }, =Reads_t { XYZ, CREATION_TIME }]] CVelocityNoise : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "Control Point Number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "Time Noise Coordinate Scale", "1" }]] float m_flTimeScale;
		[[=Param_t { "Spatial Noise Coordinate Scale", "0.01" }]] float m_flSpaceScale;
		[[=Param_t { "Time Coordinate Offset", "0" }]] float m_flTimeOffset;
		[[=Param_t { "Spatial Coordinate Offset", "0 0 0" }]] Vector m_vecSpaceOffset;
		[[=Param_t { "Absolute Value", "0 0 0" }]] Vector m_vecAbsolute;
		[[=Param_t { "Invert Abs Value", "0 0 0" }]] Vector m_vecInvert;
		[[=Param_t { "output minimum", "0 0 0" }]] Vector m_vecMin;
		[[=Param_t { "output maximum", "1 1 1" }]] Vector m_vecMax;
		[[=Param_t { "Apply Velocity in Local Space (0/1)", "0" }]] bool m_bLocal;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4x3 vecNoise = VectorNoise( NoisePlace( p, *this ) );
				const Float4x3 vecPart(
					NoiseFraction( vecNoise.x, m_vecAbsolute.x != 0, m_vecInvert.x != 0 ),
					NoiseFraction( vecNoise.y, m_vecAbsolute.y != 0, m_vecInvert.y != 0 ),
					NoiseFraction( vecNoise.z, m_vecAbsolute.z != 0, m_vecInvert.z != 0 ) );
				const Float4x3 vecVelocity = Float4x3( m_vecMin ) + Float4x3( m_vecMax - m_vecMin ) * vecPart;
				p[PREV_XYZ] += ( m_bLocal ? step.FrameAt( m_ControlPoint, p[CREATION_TIME] ).Rotate( vecVelocity ) : vecVelocity ) * -step.m_flPreviousDt;
			}
		}
	};

	class [[=Operator_t { "Remap Initial Scalar" }, =Layered_t {}, =Reads_t { CREATION_TIME }]] CRemapInitialScalar : public CParticleInitializerOperatorInstance
	{
	public:
		BirthWindow_t m_Born;
		[[=Param_t { "input field", "8", "intchoice particlefield_scalar" }]] ScalarField_t< FIELD_READ > m_Input;
		[[=Param_t { "input minimum", "0" }]] float m_flInputMin;
		[[=Param_t { "input maximum", "1" }]] float m_flInputMax;
		ScalarOutput_t< FIELD_WRITE > m_Output;
		ScaleCurrent_t m_Scale;
		[[=Param_t { "only active within specified input range", "0" }]] bool m_bOnlyInside;

		void Run( auto particles, const CStep & ) const
		{
			for ( auto p : particles )
			{
				const Float4 flInput = p.AsFloat( m_Input );
				const Mask4 inside = Mask4( !m_bOnlyInside ) || ( flInput >= m_flInputMin && flInput <= m_flInputMax );
				m_Scale.Write( p, m_Output.m_Field, m_Output.At( Fraction( flInput, m_flInputMin, m_flInputMax ) ), inside && m_Born.Has( p[CREATION_TIME] ) );
			}
		}
	};

	class [[=Operator_t { "Velocity Inherit from Control Point" }, =Layered_t {}, =Writes_t { PREV_XYZ }]] CVelocityInherit : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "control point number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "velocity scale", "1" }]] float m_flScale;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p[PREV_XYZ] += step.ControlPointOffset( m_ControlPoint ) * -( m_flScale * step.PreviousPerCurrentDt() );
		}
	};

	class [[=Operator_t { "Lifetime Pre-Age Noise" }, =Layered_t {}, =Writes_t { CREATION_TIME }, =Reads_t { XYZ, LIFE_DURATION }]]
		CPreAgeNoise : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "time noise coordinate scale", "1.0" }]] float m_flTimeScale;
		[[=Param_t { "spatial noise coordinate scale", "1.0" }]] float m_flSpaceScale;
		[[=Param_t { "time coordinate offset", "0" }]] float m_flTimeOffset;
		[[=Param_t { "spatial coordinate offset", "0 0 0" }]] Vector m_vecSpaceOffset;
		[[=Param_t { "absolute value", "0" }]] bool m_bAbsolute;
		[[=Param_t { "invert absolute value", "0" }]] bool m_bInvert;
		[[=Param_t { "start age minimum", "0" }]] float m_flMin;
		[[=Param_t { "start age maximum", "1" }]] float m_flMax;

		void Run( auto particles, const CStep & ) const
		{
			for ( auto p : particles )
				p[CREATION_TIME] -= p[LIFE_DURATION]
					* Clamp01( Lerp( Float4( m_flMin ), Float4( m_flMax ),
						NoiseFraction( Noise( NoisePlace( p, *this ) ), m_bAbsolute, m_bInvert ) ) );
		}
	};

	class [[=Operator_t { "Lifetime From Sequence" }, =Layered_t {}, =Writes_t { LIFE_DURATION }, =Reads_t { SEQUENCE_NUMBER }]]
		CLifetimeFromSequence : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "Frames Per Second", "30" }]] float m_flFramesPerSecond;

		void Run( auto particles, const CStep &step ) const
		{
			if ( !step.Sheet() || m_flFramesPerSecond == 0 )
				return;
			for ( auto p : particles )
				p[LIFE_DURATION] = Float4( [&]( int i ) { return step.SequenceSeconds( p[SEQUENCE_NUMBER][i], m_flFramesPerSecond ); } );
		}
	};

	class [[=Operator_t { "Position In CP Hierarchy", OPERATOR_PI_POSITION }, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { CREATION_TIME, PARTICLE_ID }]]
		CPositionInHierarchy : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "maximum distance", "0" }]] float m_flMaxDistance;
		[[=Param_t { "bulge", "0" }]] float m_flBulge;
		Path_t< '1' > m_Path;
		[[=Param_t { "growth time", "0.0" }]] float m_flGrowthTime;
		[[=Param_t { "use highest supplied end point", "0" }]] bool m_bToHighest;
		[[=Param_t { "distance_bias", "1 1 1" }]] Vector m_vecBias;
		[[=Param_t { "distance_bias_absolute_value", "0 0 0" }]] Vector m_vecOnlyPositive;

		uint64 GetReadControlPointMask() const override { return k_nAllControlPoints; }

		void Run( auto particles, const CStep &step ) const
		{
			const int nStart = m_Path.m_Start.m_nValue;
			const int nSegments = std::max( ( m_bToHighest ? step.HighestControlPoint() : m_Path.m_End.m_nValue ) - nStart, 1 );
			const float flGrown = nSegments * ( m_flGrowthTime > 0 ? std::clamp( step.m_flTime / m_flGrowthTime, 0.0f, 1.0f ) : 1 );
			for ( auto p : particles )
			{
				const Int4 nSegment = p.RandomInt( 0, std::max( int( std::ceil( flGrown ) ) - 1, 0 ) );
				const Float4 flAlong = p.Random( 0, 1 );
				const Float4x3 vecOnPath( [&]( int i )
				{
					const ControlPoint_t end { std::min( nStart + 1 + nSegment[i], MAX_PARTICLE_CONTROL_POINTS - 1 ) };
					const int nParent = std::clamp( step.ControlPoint( end ).m_nParent, 0, MAX_PARTICLE_CONTROL_POINTS - 1 );
					return step.PointOnPath( m_Path.Between( nParent, end.m_nValue, m_flBulge ),
						p[CREATION_TIME][i], flAlong[i] * std::min( flGrown - nSegment[i], 1.0f ) );
				} );
				p[XYZ] = p[PREV_XYZ] = vecOnPath + BiasedDirection( p, m_vecOnlyPositive, m_vecBias ) * p.Random( 0, m_flMaxDistance, 1 / 3.0f );
			}
		}
	};

	class [[=Operator_t { "Remap Scalar to Vector" }, =Layered_t {}, =Reads_t { CREATION_TIME }]] CRemapScalarToVector : public CParticleInitializerOperatorInstance
	{
	public:
		BirthWindow_t m_Born;
		[[=Param_t { "input field", "8", "intchoice particlefield_scalar" }]] ScalarField_t< FIELD_READ > m_Input;
		[[=Param_t { "input minimum", "0" }]] float m_flInputMin;
		[[=Param_t { "input maximum", "1" }]] float m_flInputMax;
		VectorOutput_t< FIELD_WRITE | FIELD_STAND_STILL, '0', '1' > m_Output;
		ScaleCurrent_t m_Scale;
		[[=Param_t { "use local system", "1" }]] bool m_bLocal;
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				Float4x3 vecValue = m_Output.At( Fraction( p.AsFloat( m_Input ), m_flInputMin, m_flInputMax ) );
				if ( m_Output.m_Field.m_nValue == PARTICLE_ATTRIBUTE_XYZ )
				{
					const Frame4_t frame = step.FrameAt( m_ControlPoint, p[CREATION_TIME] );
					vecValue = m_bLocal ? frame.Place( vecValue ) : frame.m_vecOrigin + vecValue;
				}
				m_Scale.Write( p, m_Output.m_Field, vecValue, m_Born.Has( p[CREATION_TIME] ) );
			}
		}
	};

	class [[=Operator_t { "Offset Vector to Vector" }, =Layered_t {}, =Reads_t { PARTICLE_ID }]] COffsetVector : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "input field", "0", "intchoice particlefield_vector" }]] VectorField_t< FIELD_READ > m_Input;
		[[=Param_t { "output field", "0", "intchoice particlefield_vector" }]] VectorField_t< FIELD_WRITE | FIELD_KEEP_VELOCITY > m_Output;
		[[=Param_t { "output offset minimum", "0 0 0" }]] Vector m_vecMin;
		[[=Param_t { "output offset maximum", "1 1 1" }]] Vector m_vecMax;

		void Run( auto particles, const CStep & ) const
		{
			for ( auto p : particles )
				p.Set( m_Output, p[m_Input] + p.Random( m_vecMin, m_vecMax ) );
		}
	};

	class [[=Operator_t { "Position Along Path Sequential", OPERATOR_PI_POSITION }, =SetsVelocity_t {}, =Writes_t { XYZ, PREV_XYZ, HITBOX_RELATIVE_XYZ }, =Reads_t { CREATION_TIME, PARTICLE_ID }]]
		CPositionAlongPathSequential : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "maximum distance", "0" }]] float m_flMaxDistance;
		[[=Param_t { "bulge", "0" }]] float m_flBulge;
		Path_t<> m_Path;
		[[=Param_t { "particles to map from start to end", "100" }, =Clamp_t { 1, FLT_MAX }]] float m_flSlots;
		[[=Param_t { "restart behavior (0 = bounce, 1 = loop )", "1" }]] bool m_bLoop;
		[[=Param_t { "Use sequential CP pairs between start and end point", "0" }]] bool m_bPairs;
		[[=Param_t { "Save Offset", "0" }]] bool m_bSave;

		struct State_t
		{
			float m_flServed = 0;
		};

		uint64 GetReadControlPointMask() const override { return m_bPairs ? m_Path.MaskOfChain() : 0; }
		uint32 AdjustWritten( uint32 nMask ) const { return m_bSave ? nMask : nMask & ~PARTICLE_ATTRIBUTE_HITBOX_RELATIVE_XYZ_MASK; }

		void Run( auto particles, const CStep &step, State_t &state ) const
		{
			const int nSegments = std::abs( m_Path.m_End.m_nValue - m_Path.m_Start.m_nValue );
			const int nDirection = m_Path.m_End.m_nValue >= m_Path.m_Start.m_nValue ? 1 : -1;
			for ( auto p : particles )
			{
				const Mask4 live = p.Live();
				const Float4x3 vecSaved( [&]( int i )
				{
					const float flAlong = StepAlong( state.m_flServed, m_flSlots - 1, m_bLoop );
					state.m_flServed += live[i];
					if ( !m_bPairs || !nSegments )
						return Vector( flAlong, m_Path.m_Start.m_nValue, m_Path.m_End.m_nValue );
					const int nSegment = std::min( int( flAlong * nSegments ), nSegments - 1 );
					const int nFirst = m_Path.m_Start.m_nValue + nSegment * nDirection;
					return Vector( flAlong * nSegments - nSegment, nFirst, nFirst + nDirection );
				} );
				const Float4x3 vecOnPath( [&]( int i )
				{
					const auto [flAlong, flFirst, flSecond] = vecSaved.Lane( i );
					return step.PointOnPath( m_Path.Between( flFirst, flSecond, m_flBulge ), p[CREATION_TIME][i], flAlong );
				} );
				p[XYZ] = p[PREV_XYZ] = vecOnPath
					+ p.Random( Vector( -m_flMaxDistance, -m_flMaxDistance, -m_flMaxDistance ),
						Vector( m_flMaxDistance, m_flMaxDistance, m_flMaxDistance ) );
				if ( m_bSave )
					p[HITBOX_RELATIVE_XYZ] = vecSaved;
			}
		}
	};

	class [[=Operator_t { "Velocity Repulse from World" }, =Layered_t {}, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { RADIUS }]]
		CVelocityRepulse : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "minimum velocity", "0 0 0" }]] Vector m_vecMin;
		[[=Param_t { "maximum velocity", "1 1 1" }]] Vector m_vecMax;
		[[=Param_t { "collision group", "NONE" }]] CollisionGroup_t m_Group;
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "Per Particle World Collision Tests", "0" }]] bool m_bPerParticle;
		[[=Param_t { "Use radius for Per Particle Trace Length", "0" }]] bool m_bRadiusAsLength;
		[[=Param_t { "Offset instead of accelerate", "0" }]] bool m_bOffset;
		[[=Param_t { "Offset proportional to radius 0/1", "0" }]] bool m_bByRadius;
		[[=Param_t { "Trace Length", "64.0" }]] float m_flLength;
		[[=Param_t { "Inherit from Parent", "0" }]] bool m_bInherit;
		[[=Param_t { "control points to broadcast to children (n + 1)", "-1" }]] NumericControlPoint_t m_Broadcast;
		[[=Param_t { "Child Group ID to affect", "0" }]] int m_nChildGroup;

		uint64 GetReadControlPointMask() const override { return m_bInherit && m_Broadcast ? ControlPointsBetween( m_Broadcast, Second() ) : 0; }

		void Run( auto particles, const CStep &step ) const
		{
			const Push_t shared = m_bPerParticle ? Push_t {} : SharedPush( step );
			for ( auto p : particles )
			{
				const Mask4 live = p.Live();
				const Float4x3 vecPush( [&]( int i )
				{
					if ( !live[i] )
						return Vector( 0, 0, 0 );
					const Push_t push = m_bPerParticle ? PushAt( step, p[XYZ].Lane( i ), m_bRadiusAsLength ? p[RADIUS][i] : m_flLength ) : shared;
					const Vector vecAmount = VectorLerp( m_vecMin, m_vecMax, push.m_flWeight ) * push.m_vecDirection;
					return vecAmount * ( ( m_bInherit ? 1 : push.m_flWeight ) * ( m_bByRadius ? p[RADIUS][i] : 1 ) );
				} );
				p[XYZ] += vecPush;
				if ( m_bOffset )
					p[PREV_XYZ] += vecPush;
			}
		}

	private:
		struct Push_t
		{
			Vector m_vecDirection { 0, 0, 1 };
			float m_flWeight = 0;
		};

		NumericControlPoint_t Second() const { return { std::min( m_Broadcast.m_nValue + 1, MAX_PARTICLE_CONTROL_POINTS - 1 ) }; }

		Push_t SharedPush( const CStep &step ) const
		{
			if ( m_bInherit )
				return m_Broadcast
					? Push_t { step.ControlPoint( m_Broadcast ).m_Position, step.ControlPoint( Second() ).m_Position.x }
					: Push_t { Vector( 0, 0, 0 ) };
			const Push_t push = PushAt( step, step.ControlPoint( m_ControlPoint ).m_Position, m_flLength );
			if ( m_Broadcast )
			{
				step.ForEachChild( m_nChildGroup, [&]( CParticleCollection &child )
				{
					child.SetControlPoint( m_Broadcast.m_nValue, push.m_vecDirection );
					child.SetControlPoint( Second().m_nValue, Vector( push.m_flWeight, 0, 0 ) );
				} );
			}
			return push;
		}

		Push_t PushAt( const CStep &step, const Vector &vecFrom, float flLength ) const
		{
			Push_t push { Vector( 0, 0, 0 ) };
			for ( const Vector &vecSide : { Vector( 1, 0, 0 ), Vector( -1, 0, 0 ), Vector( 0, 1, 0 ), Vector( 0, -1, 0 ), Vector( 0, 0, 1 ), Vector( 0, 0, -1 ) } )
			{
				const float flNear = 1 - step.Trace( vecFrom, vecFrom + vecSide * flLength, m_Group.m_nIndex ).m_flFraction;
				push.m_vecDirection -= vecSide * flNear;
				push.m_flWeight += flNear;
			}
			return VectorNormalize( push.m_vecDirection ) > 0 ? push : Push_t {};
		}
	};

	class [[=Operator_t { "Rotation Yaw Flip Random" }, =Layered_t {}, =Writes_t { YAW }, =Reads_t { PARTICLE_ID }]] CRotationYawFlip : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "Flip Percentage", ".5" }]] float m_flChance;

		void Run( auto particles, const CStep & ) const
		{
			for ( auto p : particles )
				p[YAW] += Select( p.Random( 0, 1 ) < m_flChance, Float4( M_PI_F ), Float4( 0.0f ) );
		}
	};

	class [[=Operator_t { "Sequence Two Random" }, =Writes_t { SEQUENCE_NUMBER1 }, =Reads_t { PARTICLE_ID }]] CSequenceTwoRandom : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "sequence_min", "0", "sheetsequencepicker_second" }, =Clamp_t { 0, 1024 }]] int m_nMin;
		[[=Param_t { "sequence_max", "0", "sheetsequencepicker_second" }, =Clamp_t { 0, 1024 }]] int m_nMax;

		void Run( auto particles, const CStep & ) const
		{
			for ( auto p : particles )
				p[SEQUENCE_NUMBER1] = static_cast< Float4 >( p.RandomInt( std::min( m_nMin, m_nMax ), std::max( m_nMin, m_nMax ) ) );
		}
	};

	class [[=Operator_t { "Remap Control Point to Scalar" }, =Layered_t {}, =Reads_t { CREATION_TIME }]] CInitFromControlPoint : public CParticleInitializerOperatorInstance
	{
	public:
		BirthWindow_t m_Born;
		[[=Param_t { "input control point number", "0" }]] NumericControlPoint_t m_Input;
		[[=Param_t { "input minimum", "0" }]] float m_flInputMin;
		[[=Param_t { "input maximum", "1" }]] float m_flInputMax;
		[[=Param_t { "input field 0-2 X/Y/Z", "0" }, =Clamp_t { 0, 2 }]] int m_nComponent;
		ScalarOutput_t< FIELD_WRITE > m_Output;
		ScaleCurrent_t m_Scale;

		void Run( auto particles, const CStep &step ) const
		{
			const Float4 flValue = m_Output.At( Fraction( step.ControlPoint( m_Input ).m_Position[m_nComponent], m_flInputMin, m_flInputMax ) );
			for ( auto p : particles )
				m_Scale.Write( p, m_Output.m_Field, flValue, m_Born.Has( p[CREATION_TIME] ) );
		}
	};

	class [[=Operator_t { "Remap Control Point to Vector" }, =Layered_t {}, =Reads_t { CREATION_TIME }]] CInitVectorFromControlPoint : public CParticleInitializerOperatorInstance
	{
	public:
		BirthWindow_t m_Born;
		[[=Param_t { "input control point number", "0" }]] NumericControlPoint_t m_Input;
		[[=Param_t { "input minimum", "0 0 0" }]] Vector m_vecInputMin;
		[[=Param_t { "input maximum", "0 0 0" }]] Vector m_vecInputMax;
		VectorOutput_t< FIELD_WRITE | FIELD_KEEP_VELOCITY, '0', '0' > m_Output;
		ScaleCurrent_t m_Scale;
		[[=Param_t { "offset position", "0" }]] bool m_bOffset;
		[[=Param_t { "accelerate position", "0" }]] bool m_bAccelerate;
		[[=Param_t { "local space CP", "-1" }]] ControlPoint_t m_LocalSpace;

		void Run( auto particles, const CStep &step ) const
		{
			const Float4x3 vecPart = ForEachAxis( []( Float4 fl, Float4 flMin, Float4 flMax ) { return Fraction( fl, flMin, flMax ); },
				Float4x3( step.ControlPoint( m_Input ).m_Position ), Float4x3( m_vecInputMin ), Float4x3( m_vecInputMax ) );
			const Float4x3 vecValue = step.FrameOrWorld( m_LocalSpace ).Rotate( m_Output.At( vecPart ) );
			for ( auto p : particles )
				WriteOrOffset( p, m_Output.m_Field, m_Scale.Scaled( p, m_Output.m_Field, vecValue ),
					m_bOffset, m_bAccelerate, step.m_flPreviousDt, m_Born.Has( p[CREATION_TIME] ) );
		}
	};

	class [[=Operator_t { "Remap Speed to Scalar" }, =Layered_t {}, =Reads_t { XYZ, PREV_XYZ }]] CInitFromSpeed : public CParticleInitializerOperatorInstance
	{
	public:
		BirthWindow_t m_Active;
		[[=Param_t { "control point number (ignored if per particle)", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "per particle", "0" }]] bool m_bPerParticle;
		[[=Param_t { "input minimum", "0" }, =Clamp_t { 0.001f, FLT_MAX }]] float m_flInputMin;
		[[=Param_t { "input maximum", "1" }, =Clamp_t { 0.001f, FLT_MAX }]] float m_flInputMax;
		ScalarOutput_t< FIELD_WRITE > m_Output;
		ScaleCurrent_t m_Scale;

		void Run( auto particles, const CStep &step ) const
		{
			const float flControlPointSpeed = step.ControlPointOffset( m_ControlPoint ).Length() * step.PreviousPerCurrentDt() / step.m_flPreviousDt;
			for ( auto p : particles )
			{
				const Float4 flSpeed = m_bPerParticle ? VelocityOf( p, step.m_flPreviousDt ).Length() : Float4( flControlPointSpeed );
				m_Scale.Write( p, m_Output.m_Field, m_Output.At( Fraction( flSpeed, m_flInputMin, m_flInputMax ) ), m_Active.Has( step.m_flTime ) );
			}
		}
	};

	class [[=Operator_t { "Position From Parent Particles", OPERATOR_PI_POSITION }, =Writes_t { XYZ, PREV_XYZ, LIFE_DURATION }, =Reads_t { CREATION_TIME, PARTICLE_ID }]]
		CPositionFromParent : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "Inherited Velocity Scale", "0" }]] float m_flInherit;
		[[=Param_t { "Random Parent Particle Distribution", "0" }]] bool m_bRandom;

		struct State_t
		{
			uint32 m_nServed = 0;
		};

		void Run( auto particles, const CStep &step, State_t &state ) const
		{
			const CParticleCollection *pParent = step.Parent();
			const int nParents = pParent ? pParent->m_nActiveParticles : 0;
			for ( auto p : particles )
			{
				if ( !nParents )
				{
					p[XYZ] = p[PREV_XYZ] = Vector( 0, 0, 0 );
					p[LIFE_DURATION] = pParent ? Float4( 0.0f ) : p[LIFE_DURATION];
					continue;
				}
				const Mask4 live = p.Live();
				const Int4 nRandom = p.RandomInt( 0, nParents - 1 );
				const Int4 nChosen( [&]( int i ) { return m_bRandom || !live[i] ? nRandom[i] : int( state.m_nServed++ % nParents ); } );
				const auto Of = [&]( int nAttribute ) { return Float4x3( [&]( int i ) { return pParent->GetVectorAttributeValue( nAttribute, nChosen[i] ); } ); };
				const Float4x3 vecPosition = Of( PARTICLE_ATTRIBUTE_XYZ );
				const Float4x3 vecBack = Of( PARTICLE_ATTRIBUTE_PREV_XYZ ) - vecPosition;
				p[XYZ] = vecPosition + vecBack * ( step.m_flDt > 0 ? Clamp01( AgeOf( p, step ) / step.m_flDt ) : Float4( 0.0f ) );
				p[PREV_XYZ] = Lerp( p[XYZ], vecPosition + vecBack, m_flInherit );
			}
		}
	};

	class [[=Operator_t { "Remap Initial Distance to Control Point to Scalar" }, =Layered_t {}, =Reads_t { XYZ }]] CInitFromDistance : public CParticleInitializerOperatorInstance
	{
	public:
		DistanceRange_t m_Input;
		ScalarOutput_t< FIELD_WRITE > m_Output;
		[[=Param_t { "control point", "0" }]] ControlPoint_t m_ControlPoint;
		LineOfSight_t<> m_LineOfSight;
		ScaleCurrent_t m_Scale;
		[[=Param_t { "only active within specified distance", "0" }]] bool m_bOnlyInside;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4 flDistance = m_LineOfSight.Distance( step, step.ControlPoint( m_ControlPoint ).m_Position, p );
				m_Scale.Write( p, m_Output.m_Field, m_Output.At( m_Input.PartOf( flDistance ) ), Mask4( !m_bOnlyInside ) || m_Input.Has( flDistance ) );
			}
		}
	};

	class [[=Operator_t { "Lifetime from Time to Impact" }, =Layered_t {}, =Writes_t { LIFE_DURATION }, =Reads_t { XYZ, PREV_XYZ }]]
		CLifetimeToImpact : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "trace collision group", "NONE" }]] CollisionGroup_t m_Group;
		[[=Param_t { "maximum trace length", "1024" }]] float m_flLength;
		[[=Param_t { "trace offset", "0" }]] float m_flOffset;
		[[=Param_t { "trace recycle tolerance", "64" }]] float m_flTolerance;
		[[=Param_t { "maximum points to cache", "16" }, =Clamp_t { 0, 1024 }]] int m_nMaxCached;
		[[=Param_t { "bias distance", "1 1 1" }]] Vector m_vecBias;
		[[=Param_t { "collide with water", "1" }]] bool m_bWater;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Mask4 live = p.Live();
				const Float4x3 vecVelocity = VelocityOf( p, step.m_flPreviousDt );
				p[LIFE_DURATION] = Float4( [&]( int i )
				{
					const float flLife = p[LIFE_DURATION][i];
					return live[i] && flLife >= 0 ? SecondsToImpact( step, p[XYZ].Lane( i ), vecVelocity.Lane( i ) ) : flLife;
				} );
			}
		}

	private:
		float SecondsToImpact( const CStep &step, const Vector &vecPosition, Vector vecDirection ) const
		{
			const float flSpeed = VectorNormalize( vecDirection );
			if ( flSpeed <= 0 )
				return -1;
			const Impact_t impact = FindImpact( step, vecPosition + vecDirection * m_flOffset, vecPosition + vecDirection * m_flLength );
			return impact.m_bHit ? ( ( impact.m_vecHit - vecPosition ) * m_vecBias ).Length() / flSpeed : -1;
		}

		Impact_t FindImpact( const CStep &step, const Vector &vecStart, const Vector &vecEnd ) const
		{
			auto &[impacts, nOldest] = *step.Impacts( false );
			const auto known = std::ranges::find_if( impacts, [&]( const Impact_t &impact )
			{
				return impact.m_vecStart.DistTo( vecStart ) <= m_flTolerance && impact.m_vecEnd.DistTo( vecEnd ) <= m_flTolerance;
			} );
			if ( known != impacts.end() )
				return *known;

			const Trace_t trace = step.Trace( vecStart, vecEnd, m_Group.m_nIndex, MASK_SOLID | ( m_bWater ? MASK_WATER : 0 ) );
			const Impact_t impact { vecStart, vecEnd, trace.m_vecEnd, trace.m_vecNormal, trace.DidHit() && !trace.m_bStartedInside };
			if ( std::ssize( impacts ) < m_nMaxCached )
				impacts.push_back( impact );
			else if ( !impacts.empty() )
				impacts[nOldest++ % impacts.size()] = impact;
			return impact;
		}
	};

	class [[=Operator_t { "Position from Parent Cache", OPERATOR_PI_POSITION }, =Writes_t { XYZ, PREV_XYZ, LIFE_DURATION, NORMAL }, =Reads_t { PARTICLE_ID }]]
		CPositionFromCache : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "Local Offset Min", "0 0 0" }]] Vector m_vecOffsetMin;
		[[=Param_t { "Local Offset Max", "0 0 0" }]] Vector m_vecOffsetMax;
		[[=Param_t { "Set Normal", "0" }]] bool m_bSetNormal;

		uint32 AdjustWritten( uint32 nMask ) const { return m_bSetNormal ? nMask : nMask & ~PARTICLE_ATTRIBUTE_NORMAL_MASK; }

		void Run( auto particles, const CStep &step ) const
		{
			const ImpactCache_t *pCache = step.Impacts( true );
			for ( auto p : particles )
			{
				if ( !pCache || pCache->m_Impacts.empty() )
				{
					p[XYZ] = p[PREV_XYZ] = Vector( 0, 0, 0 );
					continue;
				}
				const Int4 nChosen = p.RandomInt( 0, pCache->m_Impacts.size() - 1 );
				const auto Of = [&]( Vector Impact_t::*pMember ) { return Float4x3( [&]( int i ) { return pCache->m_Impacts[nChosen[i]].*pMember; } ); };
				const Float4x3 vecNormal = Of( &Impact_t::m_vecNormal );
				const Float4x3 vecSide = Cross( vecNormal, Select( Abs( vecNormal.z ) < 0.9f, Vector( 0, 0, 1 ), Vector( 1, 0, 0 ) ) ).Normalized();
				const Float4x3 vecOffset = p.Random( m_vecOffsetMin, m_vecOffsetMax );
				p[XYZ] = p[PREV_XYZ] = Of( &Impact_t::m_vecHit ) + vecSide * vecOffset.x + Cross( vecNormal, vecSide ) * vecOffset.y + vecNormal * vecOffset.z;
				Discard( p, Mask4( [&]( int i ) { return !pCache->m_Impacts[nChosen[i]].m_bHit; } ) );
				if ( m_bSetNormal )
					p[NORMAL] = vecNormal;
			}
		}
	};

	class [[=Operator_t { "Position From Chaotic Attractor", OPERATOR_PI_POSITION }, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { CREATION_TIME, PARTICLE_ID }]]
		CPositionFromAttractor : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "Pickover A Parameter", "-0.9629629" }]] float m_flA;
		[[=Param_t { "Pickover B Parameter", "2.791139" }]] float m_flB;
		[[=Param_t { "Pickover C Parameter", "1.85185185" }]] float m_flC;
		[[=Param_t { "Pickover D Parameter", "1.5" }]] float m_flD;
		[[=Param_t { "Speed Min", "0" }]] float m_flSpeedMin;
		[[=Param_t { "Speed Max", "0" }]] float m_flSpeedMax;
		[[=Param_t { "Uniform speed", "0" }]] bool m_bUniform;
		[[=Param_t { "Relative Control point number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "Scale", "1" }]] float m_flScale;

		struct State_t
		{
			Vector m_vecOrbit { 0, 0, 0 };
		};

		void Run( auto particles, const CStep &step, State_t &state ) const
		{
			for ( auto p : particles )
			{
				const Mask4 live = p.Live();
				Vector next[4];
				const Float4x3 vecHere( [&]( int i )
				{
					const Vector vecNow = state.m_vecOrbit;
					next[i] = After( vecNow );
					if ( live[i] )
						state.m_vecOrbit = next[i];
					return vecNow;
				} );
				const Frame4_t frame = step.FrameAt( m_ControlPoint, p[CREATION_TIME] );
				p[XYZ] = p[PREV_XYZ] = frame.m_vecOrigin + frame.RightForwardUp( vecHere * m_flScale );
				if ( m_flSpeedMax != 0 )
				{
					const Float4x3 vecOnward = frame.RightForwardUp( Float4x3( [&]( int i ) { return next[i]; } ) - vecHere );
					p[PREV_XYZ] += ( m_bUniform ? vecOnward.Normalized() : vecOnward ) * p.Random( m_flSpeedMin, m_flSpeedMax ) * -step.m_flPreviousDt;
				}
			}
		}

	private:
		Vector After( const Vector &v ) const
		{
			return Vector( std::sin( m_flA * v.y ) - v.z * std::cos( m_flB * v.x ), v.z * std::sin( m_flC * v.x ) - std::cos( m_flD * v.y ), std::sin( v.x ) );
		}
	};

	class [[=Operator_t { "Cull relative to model" }, =Layered_t {}, =Writes_t { LIFE_DURATION }, =Reads_t { XYZ }]] CDiscardByModel : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "use only bounding box", "0" }]] bool m_bOnlyBounds;
		[[=Param_t { "cull outside instead of inside", "0" }]] bool m_bOutside;

		void Run( auto particles, const CStep &step ) const
		{
			if ( !step.KnowsHitboxes( m_ControlPoint ) )
				return;
			for ( auto p : particles )
			{
				const Mask4 live = p.Live();
				Discard( p, Mask4( [&]( int i ) { return live[i] && step.IsInsideModel( m_ControlPoint, p[XYZ].Lane( i ), m_bOnlyBounds ) != m_bOutside; } ) );
			}
		}
	};

	class [[=Operator_t { "Cull relative to Ray Trace Environment" }, =Layered_t {}, =Writes_t { LIFE_DURATION }, =Reads_t { XYZ, PREV_XYZ }]]
		CDiscardByRay : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "cull on miss", "0" }]] bool m_bOnMiss;
		[[=Param_t { "velocity test adjust lifespan", "0" }]] bool m_bAdjustLife;
		[[=Param_t { "use velocity for test direction", "0" }]] bool m_bAlongVelocity;
		[[=Param_t { "test direction", "0 0 1" }]] Vector m_vecDirection;
		[[=Param_t { "cull normal", "0 0 0" }]] Vector m_vecNormal;
		[[=Param_t { "ray trace environment name", "PRECIPITATION" }]] RayTraceEnvironment_t m_Environment;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4x3 vecVelocity = VelocityOf( p, step.m_flPreviousDt );
				const Float4 flSpeed = vecVelocity.Length();
				const Float4x3 vecDirection = m_bAlongVelocity ? vecVelocity.Normalized() : Float4x3( m_vecDirection.Normalized() );
				const Float4 flReach = m_bAlongVelocity ? std::simd::max( flSpeed * p[LIFE_DURATION], Float4( 0.0f ) ) : Float4( 1e6f );

				const FourRays rays { reinterpret_cast< const FourVectors & >( p[XYZ] ), reinterpret_cast< const FourVectors & >( vecDirection ) };
				RayTracingResult result;
				g_pParticleSystemMgr->Query()->TraceAgainstRayTraceEnv( m_Environment.m_nIndex, rays, Four_Zeros, fltx4( flReach ), &result, -1 );

				const auto &vecNormal = reinterpret_cast< const Float4x3 & >( result.surface_normal );
				const Mask4 facing = Mask4( m_vecNormal.IsZero() ) || ( vecNormal - m_vecNormal ).Length() < 0.01f;
				const Mask4 hit = facing && Mask4( [&]( int i ) { return result.HitIds[i] != -1; } );
				const Mask4 alive = p[LIFE_DURATION] > 0.0f;
				const bool bShorten = m_bAlongVelocity && m_bAdjustLife;
				if ( bShorten )
					p[LIFE_DURATION] = Select( alive && hit && flSpeed > 0.0f, Float4( result.HitDistance ) / flSpeed, p[LIFE_DURATION] );
				Discard( p, alive && ( m_bOnMiss ? !hit : hit && Mask4( !bShorten ) ) );
			}
		}
	};

	class [[=Operator_t { "Normal Align to CP" }, =Writes_t { NORMAL }]] CNormalAlign : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p[NORMAL] = step.ControlPoint( m_ControlPoint ).m_ForwardVector;
		}
	};

	class [[=Operator_t { "Normal Modify Offset Random" }, =Layered_t {}, =Writes_t { NORMAL }, =Reads_t { PARTICLE_ID }]]
		CNormalOffset : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "offset min", "0 0 0" }]] Vector m_vecMin;
		[[=Param_t { "offset max", "0 0 0" }]] Vector m_vecMax;
		[[=Param_t { "offset in local space 0/1", "0" }]] bool m_bLocal;
		[[=Param_t { "normalize output 0/1", "0" }]] bool m_bNormalize;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4x3 vecOffset = p.Random( m_vecMin, m_vecMax );
				p[NORMAL] += m_bLocal ? step.FrameNow( m_ControlPoint ).Rotate( vecOffset ) : vecOffset;
				if ( m_bNormalize )
					p[NORMAL] = p[NORMAL].Normalized();
			}
		}
	};

	class [[=Operator_t { "Velocity Set from Control Point" }, =Layered_t {}, =Writes_t { PREV_XYZ }]] CVelocityFromControlPoint : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "control point number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "velocity scale", "1" }]] float m_flScale;
		[[=Param_t { "comparison control point number", "-1" }]] ControlPoint_t m_Comparison;
		[[=Param_t { "local space control point number", "-1" }]] ControlPoint_t m_LocalSpace;
		[[=Param_t { "direction only", "0" }]] bool m_bDirectionOnly;

		void Run( auto particles, const CStep &step ) const
		{
			const Vector vecBase = m_Comparison ? step.ControlPoint( m_Comparison ).m_Position : Vector( 0, 0, 0 );
			const Float4x3 vecVelocity = step.FrameOrWorld( m_LocalSpace ).Rotate( step.ControlPoint( m_ControlPoint ).m_Position - vecBase );
			for ( auto p : particles )
				p[PREV_XYZ] += ( m_bDirectionOnly ? vecVelocity.Normalized() : vecVelocity ) * ( -m_flScale * step.m_flPreviousDt );
		}
	};

	class [[=Operator_t { "Sequence From Control Point" }, =Layered_t {}, =Writes_t { SEQUENCE_NUMBER, LIFE_DURATION, XYZ, PREV_XYZ }, =Reads_t { RADIUS }]]
		CSequenceFromControlPoint : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "control point", "1" }]] NumericControlPoint_t m_ControlPoint;
		[[=Param_t { "per particle spatial offset", "0 0 0" }]] Vector m_vecOffset;
		// not our typo
		[[=Param_t { "offset propotional to radius", "0" }]] bool m_bByRadius;

		uint32 AdjustWritten( uint32 nMask ) const
		{
			return m_vecOffset.IsZero() ? nMask & ~( PARTICLE_ATTRIBUTE_XYZ_MASK | PARTICLE_ATTRIBUTE_PREV_XYZ_MASK ) : nMask;
		}

		void Run( auto particles, const CStep &step ) const
		{
			// The last digit of z comes first
			std::inplace_vector< int, 3 * std::numeric_limits< int >::digits10 + 3 > digits;
			for ( const int nComponent : { 2, 1, 0 } )
			{
				const float flValue = step.ControlPoint( m_ControlPoint ).m_Position[nComponent];
				for ( int n = flValue >= 1 ? int( std::min( flValue, 1e9f ) ) : 0; n > 0; n /= 10 )
					digits.push_back( n % 10 + 10 * nComponent );
			}
			for ( auto p : particles )
			{
				const Mask4 shown( [&]( int i ) { return p.Order( i ) >= 0 && p.Order( i ) < std::ssize( digits ); } );
				p[SEQUENCE_NUMBER] = Float4( [&]( int i ) { return shown[i] ? float( digits[p.Order( i )] ) : 0; } );
				Discard( p, !shown );
				if ( m_vecOffset.IsZero() )
					continue;
				const Float4 flPlace( [&]( int i ) { return p.Order( i ) - ( std::min< int >( digits.size(), p.BatchSize() ) - 1 ) * 0.5f; } );
				p.Shift( Float4x3( m_vecOffset ) * ( flPlace * ( m_bByRadius ? p[RADIUS] : Float4( 1.0f ) ) ) );
			}
		}
	};

	class [[=Operator_t { "Init From CP Snapshot" }]] CInitFromSnapshot : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "snapshot control point number", "0" }]] int m_nControlPoint;
		[[=Param_t { "field to write", "0", "intchoice particlefield" }]] int m_nFieldToWrite;
		[[=Param_t { "field to read", "-1", "intchoice particlefield" }]] int m_nFieldToRead;
		[[=Param_t { "local space control point number", "-1" }]] int m_nLocalSpace;

		void Run( auto, const CStep & ) const {}
	};

	class [[=Operator_t { "Init From Killed Parent Particle" }]] CInitFromKilledParent : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "field to init", "-1", "intchoice particlefield" }, =Clamp_t { -1, MAX_PARTICLE_ATTRIBUTES - 1 }]] int m_nField;

		bool ShouldRun( bool bApplyingParentKillList ) const override { return bApplyingParentKillList && m_nField >= 0; }
		uint32 AdjustWritten( uint32 ) const { return m_nField >= 0 ? 1u << m_nField : 0; }

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				for ( int i = 0; i < 4; i++ )
				{
					if ( const int nParent = p.Live()[i] ? step.KilledParent( p.Order( i ) ) : -1; nParent >= 0 )
						p.Copy( i, m_nField, *step.Parent(), nParent );
				}
			}
		}
	};

	class [[=Operator_t { "Set Hitbox Position on Model" }, =Writes_t { HITBOX_INDEX, HITBOX_RELATIVE_XYZ }]] CHitboxOnModel : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "force to be inside model", "0" }]] int m_nTries;
		[[=Param_t { "model hitbox scale", "1.0" }]] float m_flScale;
		[[=Param_t { "direction bias", "0 0 0" }]] Vector m_vecBias;
		[[=Param_t { "desired hitbox", "-1" }]] int m_nHitbox;
		[[=Param_t { "maintain existing hitbox", "0" }]] bool m_bKeepHitbox;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				PickHitboxPoints( p, step, *this, m_bKeepHitbox ? p[HITBOX_INDEX] : Int4( m_nHitbox ), nullptr );
		}
	};

#ifdef SDK2013
	class [[=Operator_t { "Assign target CP" }, =OrderFree_t {}, =Writes_t { CONTROL_POINT_INDEX }]] CAssignTarget : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "starting control point", "0" }]] ControlPoint_t m_First;
		[[=Param_t { "maximum end control point", "10" }]] ControlPoint_t m_Last;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p[CONTROL_POINT_INDEX] = std::clamp( step.TargetControlPoint(), m_First.m_nValue, std::max( m_First.m_nValue, m_Last.m_nValue ) );
		}
	};

	class [[=Operator_t { "Lifetime From Control Point Life Time" }, =Layered_t {}, =OrderFree_t {}, =Writes_t { LIFE_DURATION }, =Reads_t { CONTROL_POINT_INDEX }]]
		CLifetimeFromControlPoint : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "starting control point", "0" }]] ControlPoint_t m_First;
		[[=Param_t { "maximum end control point", "10" }]] ControlPoint_t m_Last;

		uint64 GetReadControlPointMask() const override { return ControlPointsBetween( m_First, m_Last ); }

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				p[LIFE_DURATION] = Float4( [&]( int i )
				{
					return step.ControlPoint( { std::clamp( p[CONTROL_POINT_INDEX][i],
						m_First.m_nValue, std::max( m_First.m_nValue, m_Last.m_nValue ) ) } ).m_flDuration;
				} );
			}
		}
	};

	class [[=Operator_t { "Random position within a curved cylinder" }, =OrderFree_t {}, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { PARTICLE_ID }]]
		CPositionWithinCylinder : public CParticleInitializerOperatorInstance
	{
	public:
		[[=Param_t { "starting control point for cylinder", "0" }]] ControlPoint_t m_First;
		[[=Param_t { "maximum end control point for cylinder", "10" }]] ControlPoint_t m_Last;
		[[=Param_t { "min scale factor for mapping cp velocity to particle velocity", "0" }]] float m_flInheritMin;
		[[=Param_t { "max scale factor for mapping cp velocity to particle velocity", "0" }]] float m_flInheritMax;
		[[=Param_t { "min scale factor for particle velocity along path", "0" }]] float m_flSpeedMin;
		[[=Param_t { "max scale factor for particle velocity along path", "0" }]] float m_flSpeedMax;

		uint64 GetReadControlPointMask() const override { return ControlPointsBetween( m_First, m_Last ); }

		void Run( auto particles, const CStep &step ) const
		{
			const int nFirst = m_First.m_nValue;
			const int nLast = std::max( nFirst, std::min( m_Last.m_nValue, step.HighestControlPoint() ) );
			std::inplace_vector< float, MAX_PARTICLE_CONTROL_POINTS > weightUpTo;
			for ( int i = nFirst; i < nLast; i++ )
				weightUpTo.push_back( ( weightUpTo.empty() ? 0 : weightUpTo.back() ) + Weight( step.ControlPoint( { i } ), step.ControlPoint( { i + 1 } ) ) );

			for ( auto p : particles )
			{
				const Float4 flPick = p.Random( 0, weightUpTo.empty() ? 0 : weightUpTo.back() );
				const Int4 nSection( [&]( int i )
				{
					return nFirst + int( std::min< size_t >( std::ranges::upper_bound( weightUpTo, flPick[i] ) - weightUpTo.begin(),
						nLast - nFirst - ( nLast > nFirst ) ) );
				} );
				const auto At = [&]( auto pMember, int nNext )
				{
					return [&, pMember, nNext]( int i ) { return step.ControlPoint( { std::min( nSection[i] + nNext, nLast ) } ).*pMember; };
				};
				const Float4x3 vecStart( At( &CParticleControlPoint::m_Position, 0 ) ), vecEnd( At( &CParticleControlPoint::m_Position, 1 ) );
				const Float4x3 vecAxis = ( vecEnd - vecStart ).Normalized();
				const Float4x3 vecSide = Cross( vecAxis, Select( Abs( vecAxis.z ) < 0.9f, Vector( 0, 0, 1 ), Vector( 1, 0, 0 ) ) ).Normalized();
				const Float4x3 vecOut = RotateAbout( vecSide, vecAxis, p.Random( 0, 2 * M_PI_F ) ) * p.Random( 0, 1 );
				const Float4x3 vecStartRim = vecStart
					+ vecOut * std::simd::max( Float4( At( &CParticleControlPoint::m_flRadius, 0 ) ), Float4( k_flMinRadius ) );
				const Float4x3 vecEndRim = vecEnd + vecOut * std::simd::max( Float4( At( &CParticleControlPoint::m_flRadius, 1 ) ), Float4( k_flMinRadius ) );

				const Float4 flAlong = p.Random( 0, 1 );
				const Float4x3 vecCarried = Lerp( Float4x3( At( &CParticleControlPoint::m_vVelocity, 0 ) ),
					Float4x3( At( &CParticleControlPoint::m_vVelocity, 1 ) ), flAlong );
				const Float4x3 vecVelocity = vecCarried * p.Random( m_flInheritMin, m_flInheritMax )
					+ ( vecEndRim - vecStartRim ).Normalized() * p.Random( m_flSpeedMin, m_flSpeedMax );
				p[XYZ] = Lerp( vecStartRim, vecEndRim, flAlong );
				p[PREV_XYZ] = p[XYZ] - vecVelocity * step.m_flPreviousDt;
			}
		}

	private:
		static constexpr float k_flMinRadius = 0.1f;

		// Volume of the piece of a cone times how dense it is
		static float Weight( const CParticleControlPoint &a, const CParticleControlPoint &b )
		{
			const float r1 = std::max( a.m_flRadius, k_flMinRadius ), r2 = std::max( b.m_flRadius, k_flMinRadius );
			const float flWeight = a.m_Position.DistTo( b.m_Position ) * ( r1 * r1 + r1 * r2 + r2 * r2 ) * ( a.m_flDensity + b.m_flDensity );
			return std::isfinite( flWeight ) ? std::max( flWeight, 0.0f ) : 0;
		}
	};
#endif

	class [[=Operator_t { "Remap Distance to Control Point to Vector" }, =Layered_t {}, =Reads_t { XYZ }]] CInitVectorFromDistance : public CParticleInitializerOperatorInstance
	{
	public:
		DistanceRange_t m_Input;
		VectorOutput_t< FIELD_WRITE | FIELD_KEEP_VELOCITY, '3', '0' > m_Output;
		[[=Param_t { "control point", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "only active within specified distance", "0" }]] bool m_bOnlyInside;
		[[=Param_t { "local space CP", "-1" }]] ControlPoint_t m_LocalSpace;

		void Run( auto particles, const CStep &step ) const
		{
			const Frame4_t frame = step.FrameOrWorld( m_LocalSpace );
			for ( auto p : particles )
			{
				const Float4 flDistance = ( p[XYZ] - step.ControlPoint( m_ControlPoint ).m_Position ).Length();
				p.Set( m_Output.m_Field, frame.Rotate( m_Output.At( m_Input.PartOf( flDistance ) ) ), Mask4( !m_bOnlyInside ) || m_Input.Has( flDistance ) );
			}
		}
	};
}

void RegisterInitializers( CParticleSystemMgr *pManager )
{
	RegisterOperators< CBuiltinInitializer >( pManager, FUNCTION_INITIALIZER, [] { return ^^initializers; } );
}
