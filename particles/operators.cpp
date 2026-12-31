// tfi 2026
#include "shared.h"

#include "mathlib/lightdesc.h"

#include <array>

namespace operators
{
	using namespace attributes;
	using attributes::YAW;

	Mask4 IsExpired( const auto &p, const CStep &step )
	{
		return AgeOf( p, step ) >= p[LIFE_DURATION] || p[LIFE_DURATION] <= 0.0f;
	}

	void FadeIn( const auto &p, const Clock_t &clock, Float4 flTime, float flExponent = 0 )
	{
		const Float4 flPart = Fraction( clock.m_flNow, 0.0f, flTime );
		p[ALPHA] = Select( clock.IsBetween( 0.0f, flTime ),
			p.Initial( ALPHA ) * ( flExponent != 0 ? Pow( flPart, std::max( flExponent, 0.0f ) ) : Ease( flPart ) ),
			p[ALPHA] );
	}

	Float4 SpinRate( const Clock_t &life, int nRate, float flStopTime, int nMinRate )
	{
		if ( flStopTime <= 0 )
			return nRate * k_flRadiansPerDegree;
		const Float4 flLeft = 1.0f - Fraction( life.m_flNow, 0.0f, flStopTime );
		return std::simd::max( std::abs( nRate * k_flRadiansPerDegree ) * flLeft, Float4( nMinRate * k_flRadiansPerDegree ) ) * ( nRate < 0 ? -1.0f : 1.0f );
	}

	Float4 WithinOneTurn( Float4 flAngle )
	{
		constexpr float k_flTurn = 2 * M_PI_F;
		return flAngle - Trunc( flAngle / k_flTurn ) * k_flTurn;
	}

	void FaceAlong( const auto &p, auto field, const Float4x3 &vecDirection, float flOffsetDegrees, float flSpin )
	{
		const Float4 flTarget = Atan2( vecDirection.y, vecDirection.x ) + ( M_PI_F + DEG2RAD( flOffsetDegrees ) );
		p.Set( field, Lerp( p[field], flTarget, flSpin ) );
	}

	Float4 WavePhase( const auto &op, bool bProportional, const Clock_t &life, float flTime, Float4 flFrequency )
	{
		return bProportional
			? life.m_flNow * flFrequency * op.m_flMultiplier + op.m_flStartPhase
			: ( flTime * op.m_flMultiplier + op.m_flStartPhase ) * flFrequency;
	}

	void SetComponent( const CStep &step, ControlPoint_t controlPoint, int nComponent, float flValue )
	{
		Vector vecValue = step.ControlPoint( controlPoint ).m_Position;
		vecValue[nComponent] = flValue;
		step.MoveControlPoint( controlPoint, vecValue );
	}

	void FaceControlPoint( const CStep &step, ControlPoint_t controlPoint, Vector vecForward )
	{
		if ( VectorNormalize( vecForward ) <= 0 )
			return;
		Vector vecRight, vecUp;
		VectorVectors( vecForward, vecRight, vecUp );
		step.TurnControlPoint( controlPoint, vecForward, vecRight, vecUp );
	}

	void RemapPlaceBetween( const auto &op, auto particles, const CStep &step )
	{
		const Vector vecStart = step.ControlPoint( op.m_Start ).m_Position;
		const Vector vecLine = step.ControlPoint( op.m_End ).m_Position - vecStart;
		for ( auto p : particles )
		{
			const Float4x3 vecOffset = p[XYZ] - vecStart;
			const Float4 flLength = vecLine.Length();
			const Float4 flAlong = op.m_bAsRadius ? vecOffset.Length() : Dot( vecOffset, vecLine ) / flLength;
			const Float4 flPart = Select( flLength > 0.0f, flAlong / flLength, Float4( 1.0f ) );
			op.m_Scale.Write( p, op.m_Output.m_Field,
				op.m_Output.At( Fraction( flPart, op.m_flMin, op.m_flMax ) ),
				Mask4( !op.m_bOnlyInside ) || ( flPart >= op.m_flMin && flPart <= op.m_flMax ) );
		}
	}

	void Climb( const auto &p, const CStep &step, auto field, Float4 flRate, bool bPartOfLife, Float4 flStart, Float4 flEnd, auto curve )
	{
		const Clock_t clock( p, step, bPartOfLife );
		p.Add( field, flRate * curve( Fraction( clock.m_flNow, flStart, flEnd ) ) * ( step.m_flDt * step.m_flStrength ), clock.IsBetween( flStart, flEnd ) );
	}

	struct RandomRamp_t
	{
		[[=Param_t { "ramp field", "3", "intchoice particlefield_scalar" }]] ScalarField_t< FIELD_WRITE > m_Field;
		[[=Param_t { "ramp rate min", "0" }]] float m_flRateMin;
		[[=Param_t { "ramp rate max", "0" }]] float m_flRateMax;
		[[=Param_t { "start time min", "0" }]] float m_flStartMin;
		[[=Param_t { "start time max", "0" }]] float m_flStartMax;
		[[=Param_t { "end time min", "1" }]] float m_flEndMin;
		[[=Param_t { "end time max", "1" }]] float m_flEndMax;
		[[=Param_t { "start/end proportional", "1" }]] bool m_bProportional;

		void Climb( const auto &p, const CStep &step, auto curve ) const
		{
			operators::Climb( p, step, m_Field, p.Random( m_flRateMin, m_flRateMax ), m_bProportional,
				p.Random( m_flStartMin, m_flStartMax ), p.Random( m_flEndMin, m_flEndMax ), curve );
		}
	};

	Float4 UpAndDown( Float4 t ) { return 1.0f - Abs( 2.0f * t - 1.0f ); }

	class [[=Operator_t { "Movement Basic" }, =Writes_t { XYZ, PREV_XYZ }]] CMovementBasic : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "gravity", "0 0 0" }]] Vector m_vecGravity;
		[[=Param_t { "drag", "0" }, =Clamp_t { 0, 1 }]] float m_flDrag;
		[[=Param_t { "max constraint passes", "3" }, =Clamp_t { 0, 100 }]] int m_nMaxConstraintPasses;

		void Run( auto particles, const CStep &step ) const
		{
			// Clearing all of it would take longer than everything else here
			[[indeterminate]] std::inplace_vector< Float4x3, ( MAX_PARTICLES_IN_A_SYSTEM + 3 ) / 4 > forces( particles.size(), m_vecGravity );
			step.AddForces( forces );
			const float flKeep = std::pow( 1 - m_flDrag, 30 * step.m_flDt ) * step.m_flDt / step.m_flPreviousDt;
			for ( auto [p, vecForce] : std::views::zip( particles, forces ) )
			{
				const Float4x3 vecOld = p[XYZ];
				p[XYZ] = ForEachAxis( LimitHuge, vecOld + ( vecOld - p[PREV_XYZ] ) * flKeep + vecForce * ( step.m_flDt * step.m_flDt ) );
				p[PREV_XYZ] = vecOld;
			}
			step.ApplyConstraints( m_nMaxConstraintPasses );
		}
	};

	class [[=Operator_t { "Lifespan Decay" }, =Reads_t { CREATION_TIME, LIFE_DURATION }]] CLifespanDecay : public CParticleOperatorInstance
	{
	public:
		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p.Kill( IsExpired( p, step ) );
		}
	};

	class [[=Operator_t { "Lifespan Maintain Count Decay" }, =Writes_t { LIFE_DURATION }, =Reads_t { CREATION_TIME }]] CLifespanMaintainCount : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "count to maintain", "100" }]] int m_nCount;
		[[=Param_t { "decay delay", "0" }]] float m_flDelay;
		[[=Param_t { "maintain count scale control point", "-1" }]] NumericControlPoint_t m_Scale;
		[[=Param_t { "maintain count scale control point field", "0" }, =Clamp_t { 0, 2 }]] int m_nScaleComponent;

		void Run( auto particles, const CStep &step ) const
		{
			const auto Leaving = [&]( auto p ) { return p[LIFE_DURATION] - AgeOf( p, step ) <= m_flDelay; };
			float flTooMany = step.ParticleCount() - std::floor( m_nCount * step.Component( m_Scale, m_nScaleComponent ) );
			for ( auto p : particles )
				flTooMany -= std::simd::reduce_count( Leaving( p ) && p.Live() );
			for ( auto p : particles )
			{
				const Mask4 staying = p.Live() && !Leaving( p );
				const Float4 flPlace( [&]( int i ) { return float( std::simd::reduce_count( staying && Mask4( [&]( int j ) { return j <= i; } ) ) ); } );
				p[LIFE_DURATION] = Select( staying && flPlace <= flTooMany, AgeOf( p, step ) + m_flDelay, p[LIFE_DURATION] );
				flTooMany -= std::simd::reduce_count( staying );
				p.Kill( IsExpired( p, step ) );
			}
		}
	};

	class [[=Operator_t { "Lifespan Minimum Velocity Decay" }, =Reads_t { XYZ, PREV_XYZ }]] CLifespanMinimumVelocity : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "minimum velocity", "1" }, =Clamp_t { 0.001f, FLT_MAX }]] float m_flMin;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p.Kill( VelocityOf( p, step.m_flDt ).Length() <= m_flMin );
		}
	};

	class [[=Operator_t { "Lifespan Minimum Alpha Decay" }, =Reads_t { ALPHA, ALPHA2 }]] CLifespanMinimumAlpha : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "minimum alpha", "0" }]] float m_flMin;

		void Run( auto particles, const CStep & ) const
		{
			for ( auto p : particles )
				p.Kill( p[ALPHA] * p[ALPHA2] <= m_flMin );
		}
	};

	class [[=Operator_t { "Alpha Fade and Decay" }, =Writes_t { ALPHA }, =ReadsInitial_t { ALPHA }, =Reads_t { CREATION_TIME, LIFE_DURATION }]]
		CAlphaFadeAndDecay : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "start_alpha", "1" }]] float m_flStartAlpha;
		[[=Param_t { "end_alpha", "0" }]] float m_flEndAlpha;
		[[=Param_t { "start_fade_in_time", "0" }]] float m_flStartFadeIn;
		[[=Param_t { "end_fade_in_time", "0.5" }]] float m_flEndFadeIn;
		[[=Param_t { "start_fade_out_time", "0.5" }]] float m_flStartFadeOut;
		[[=Param_t { "end_fade_out_time", "1" }]] float m_flEndFadeOut;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				Fade( p, step );
				p.Kill( IsExpired( p, step ) );
			}
		}

	protected:
		void Fade( const auto &p, const CStep &step ) const
		{
			const Clock_t life( p, step );
			const float flEndFadeOut = std::max( m_flEndFadeOut, m_flStartFadeOut );
			const float flEndFadeIn = std::min( m_flEndFadeIn, flEndFadeOut );
			const Float4 flIn = Lerp( Float4( m_flStartAlpha ), Float4( 1.0f ), Ease( Fraction( life.m_flNow, m_flStartFadeIn, flEndFadeIn ) ) );
			const Float4 flOut = Lerp( Float4( 1.0f ), Float4( m_flEndAlpha ), Ease( Fraction( life.m_flNow, m_flStartFadeOut, flEndFadeOut ) ) );
			const Mask4 leaving = life.IsBetween( m_flStartFadeOut, flEndFadeOut );
			const Float4 flAlpha = Clamp01( p.Initial( ALPHA ) * Select( leaving, flOut, flIn ) );
			p[ALPHA] = Select( leaving || life.IsBetween( m_flStartFadeIn, flEndFadeIn ), flAlpha, p[ALPHA] );
		}
	};

	class [[=Operator_t { "Alpha Fade and Decay for Tracers" }, =Writes_t { ALPHA, XYZ, TRAIL_LENGTH }, =ReadsInitial_t { ALPHA },
		=Reads_t { CREATION_TIME, LIFE_DURATION, PREV_XYZ }]] CAlphaFadeForTracers : public CAlphaFadeAndDecay
	{
	public:
		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				this->Fade( p, step );
				const Float4 flTooLong = ( AgeOf( p, step ) - p[LIFE_DURATION] ) / step.m_flDt;
				const Float4 flPart = Select( p[LIFE_DURATION] > 0.0f, 1.0f - Clamp01( flTooLong ), Float4( 0.0f ) );
				p[XYZ] = Lerp( p[PREV_XYZ], p[XYZ], flPart );
				p[TRAIL_LENGTH] *= flPart;
				p.Kill( flPart <= 0.0f );
			}
		}
	};

	class [[=Operator_t { "Alpha Fade In Random" }, =Writes_t { ALPHA }, =ReadsInitial_t { ALPHA }, =Reads_t { CREATION_TIME, LIFE_DURATION, PARTICLE_ID }]]
		CAlphaFadeInRandom : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "fade in time min", ".25" }]] float m_flMin;
		[[=Param_t { "fade in time max", ".25" }]] float m_flMax;
		[[=Param_t { "fade in time exponent", "1" }]] float m_flExponent;
		[[=Param_t { "proportional 0/1", "1" }]] bool m_bProportional;
		[[=Param_t { "fade in curve exponent", "0" }]] float m_flCurveExponent;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				FadeIn( p, Clock_t( p, step, m_bProportional ), p.Random( m_flMin, m_flMax, m_flExponent ), m_flCurveExponent );
		}
	};

	class [[=Operator_t { "Alpha Fade In Simple" }, =Writes_t { ALPHA }, =ReadsInitial_t { ALPHA }, =Reads_t { CREATION_TIME, LIFE_DURATION }]]
		CAlphaFadeInSimple : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "proportional fade in time", ".25" }]] float m_flTime;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				FadeIn( p, Clock_t( p, step ), m_flTime );
		}
	};

	// only fading out hides killed particles
	Float4 HideDead( const auto &p, Float4 flAlpha )
	{
		return Select( p[LIFE_DURATION] > 0.0f, flAlpha, Float4( 0.0f ) );
	}

	class [[=Operator_t { "Alpha Fade Out Random" }, =Writes_t { ALPHA }, =ReadsInitial_t { ALPHA }, =Reads_t { CREATION_TIME, LIFE_DURATION, PARTICLE_ID }]]
		CAlphaFadeOutRandom : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "fade out time min", ".25" }]] float m_flMin;
		[[=Param_t { "fade out time max", ".25" }]] float m_flMax;
		[[=Param_t { "fade out time exponent", "1" }]] float m_flExponent;
		[[=Param_t { "proportional 0/1", "1" }]] bool m_bProportional;
		[[=Param_t { "ease in and out", "1" }]] bool m_bEase;
		[[=Param_t { "fade bias", "0.5" }]] float m_flBias;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Clock_t clock( p, step, m_bProportional );
				const Float4 flEnd = m_bProportional ? Float4( 1.0f ) : p[LIFE_DURATION];
				const Float4 flStart = flEnd - p.Random( m_flMin, m_flMax, m_flExponent );
				const Float4 flGone = Fraction( clock.m_flNow, flStart, flEnd );
				p[ALPHA] = HideDead( p, Select( clock.m_flNow >= flStart,
					p.Initial( ALPHA ) * ( 1.0f - ( m_bEase ? Ease( flGone ) : Bias( flGone, m_flBias ) ) ),
					p[ALPHA] ) );
			}
		}
	};

	class [[=Operator_t { "Alpha Fade Out Simple" }, =Writes_t { ALPHA }, =ReadsInitial_t { ALPHA }, =Reads_t { CREATION_TIME, LIFE_DURATION }]]
		CAlphaFadeOutSimple : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "proportional fade out time", ".25" }]] float m_flTime;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4 flGone = Fraction( Clock_t( p, step ).m_flNow, 1 - m_flTime, 1.0f );
				p[ALPHA] = HideDead( p, std::simd::min( p[ALPHA], p.Initial( ALPHA ) * ( 1.0f - Ease( flGone ) ) ) );
			}
		}
	};

	class [[=Operator_t { "Rotation Spin Roll" }, =Writes_t { ROTATION }, =Reads_t { CREATION_TIME, LIFE_DURATION }]] CRotationSpinRoll : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "spin_rate_degrees", "0" }]] int m_nRate;
		[[=Param_t { "spin_stop_time", "0" }]] float m_flStopTime;
		[[=Param_t { "spin_rate_min", "0" }]] int m_nMinRate;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p[ROTATION] = WithinOneTurn( p[ROTATION] + SpinRate( Clock_t( p, step ), m_nRate, m_flStopTime, m_nMinRate )
					* ( step.m_flDt * step.m_flStrength ) );
		}
	};

	class [[=Operator_t { "Rotation Basic" }, =Writes_t { ROTATION }, =Reads_t { ROTATION_SPEED, CREATION_TIME }]] CRotationBasic : public CParticleOperatorInstance
	{
	public:
		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p[ROTATION] += p[ROTATION_SPEED] * ShareOfStep( p, step ) * ( step.m_flDt * step.m_flStrength );
		}
	};

	class [[=Operator_t { "Rotation Spin Yaw" }, =Writes_t { YAW }, =Reads_t { CREATION_TIME, LIFE_DURATION }]] CRotationSpinYaw : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "yaw_rate_degrees", "0" }]] int m_nRate;
		[[=Param_t { "yaw_stop_time", "0" }]] float m_flStopTime;
		[[=Param_t { "yaw_rate_min", "0" }]] int m_nMinRate;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p[YAW] = WithinOneTurn( p[YAW] + SpinRate( Clock_t( p, step ), m_nRate, m_flStopTime, m_nMinRate ) * ( step.m_flDt * step.m_flStrength ) );
		}
	};

	class [[=Operator_t { "Rotation Orient to 2D Direction" }, =Reads_t { XYZ, PREV_XYZ }]] CRotationOrientToDirection : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Rotation Offset", "0" }]] float m_flOffset;
		[[=Param_t { "Spin Strength", "1" }]] float m_flSpin;
		[[=Param_t { "rotation field", "4", "intchoice particlefield_rotation" }]] ScalarField_t< FIELD_WRITE > m_Field;

		void Run( auto particles, const CStep & ) const
		{
			for ( auto p : particles )
				FaceAlong( p, m_Field, p[XYZ] - p[PREV_XYZ], m_flOffset, m_flSpin );
		}
	};

	class [[=Operator_t { "Rotation Orient Relative to CP" }, =Reads_t { XYZ }]] CRotationOrientToControlPoint : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Rotation Offset", "0" }]] float m_flOffset;
		[[=Param_t { "Spin Strength", "1" }]] float m_flSpin;
		[[=Param_t { "Control Point", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "rotation field", "4", "intchoice particlefield_rotation" }]] ScalarField_t< FIELD_WRITE > m_Field;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				FaceAlong( p, m_Field, p[XYZ] - step.ControlPoint( m_ControlPoint ).m_Position, m_flOffset, m_flSpin );
		}
	};

	class [[=Operator_t { "Radius Scale" }, =Writes_t { RADIUS }, =ReadsInitial_t { RADIUS }, =Reads_t { CREATION_TIME, LIFE_DURATION }]]
		CRadiusScale : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "start_time", "0" }]] float m_flStart;
		[[=Param_t { "end_time", "1" }]] float m_flEnd;
		[[=Param_t { "radius_start_scale", "1" }]] float m_flStartScale;
		[[=Param_t { "radius_end_scale", "1" }]] float m_flEndScale;
		[[=Param_t { "ease_in_and_out", "0" }]] bool m_bEase;
		[[=Param_t { "scale_bias", "0.5" }]] float m_flBias;

		void Run( auto particles, const CStep &step ) const
		{
			if ( m_flStart >= m_flEnd )
				return;
			for ( auto p : particles )
			{
				const Clock_t life( p, step );
				const Float4 flPart = Fraction( life.m_flNow, m_flStart, m_flEnd );
				const Float4 flScale = Lerp( Float4( m_flStartScale ), Float4( m_flEndScale ), m_bEase ? Ease( flPart ) : Bias( flPart, m_flBias ) );
				p[RADIUS] = Select( life.IsBetween( m_flStart, m_flEnd ), p.Initial( RADIUS ) * flScale, p[RADIUS] );
			}
		}
	};

	class [[=Operator_t { "Color Fade" }, =Reads_t { CREATION_TIME, LIFE_DURATION }]] CColorFade : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "color_fade", "255 255 255 255" }]] Color m_Target;
		[[=Param_t { "fade_start_time", "0" }]] float m_flStart;
		[[=Param_t { "fade_end_time", "1" }]] float m_flEnd;
		[[=Param_t { "ease_in_and_out", "1" }]] bool m_bEase;
		[[=Param_t { "output field", "6", "intchoice particlefield_vector" }]] VectorField_t< FIELD_WRITE | FIELD_INITIAL > m_Output;

		void Run( auto particles, const CStep &step ) const
		{
			if ( m_flStart == m_flEnd )
				return;
			const Float4x3 vecTarget = ToVector( m_Target );
			for ( auto p : particles )
			{
				const Float4 flPart = Fraction( Clock_t( p, step ).m_flNow, m_flStart, m_flEnd );
				p.Set( m_Output, Lerp( p.Initial( m_Output ), vecTarget, m_bEase ? Ease( flPart ) : flPart ) );
			}
		}
	};

	class [[=Operator_t { "Oscillate Scalar" }, =Reads_t { CREATION_TIME, LIFE_DURATION, PARTICLE_ID }]] COscillateScalar : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "oscillation field", "7", "intchoice particlefield_scalar" }]] ScalarField_t< FIELD_WRITE > m_Field;
		[[=Param_t { "oscillation rate min", "0" }]] float m_flRateMin;
		[[=Param_t { "oscillation rate max", "0" }]] float m_flRateMax;
		[[=Param_t { "oscillation frequency min", "1" }]] float m_flFrequencyMin;
		[[=Param_t { "oscillation frequency max", "1" }]] float m_flFrequencyMax;
		[[=Param_t { "proportional 0/1", "1" }]] bool m_bProportional;
		[[=Param_t { "start time min", "0" }]] float m_flStartMin;
		[[=Param_t { "start time max", "0" }]] float m_flStartMax;
		[[=Param_t { "end time min", "1" }]] float m_flEndMin;
		[[=Param_t { "end time max", "1" }]] float m_flEndMax;
		[[=Param_t { "start/end proportional", "1" }]] bool m_bWindowProportional;
		[[=Param_t { "oscillation multiplier", "2" }]] float m_flMultiplier;
		[[=Param_t { "oscillation start phase", ".5" }]] float m_flStartPhase;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Clock_t clock( p, step );
				const auto active = Clock_t( p, step, m_bWindowProportional )
					.IsBetween( p.Random( m_flStartMin, m_flStartMax ), p.Random( m_flEndMin, m_flEndMax ) );
				const Float4 flPhase = WavePhase( *this, m_bProportional, clock, step.m_flTime, p.Random( m_flFrequencyMin, m_flFrequencyMax ) );
				p.Add( m_Field, SinPi( flPhase ) * p.Random( m_flRateMin, m_flRateMax ) * ( step.m_flDt * step.m_flStrength ), active );
			}
		}
	};

	class [[=Operator_t { "Oscillate Scalar Simple" }]] COscillateScalarSimple : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "oscillation field", "7", "intchoice particlefield_scalar" }]] ScalarField_t< FIELD_WRITE > m_Field;
		[[=Param_t { "oscillation rate", "0" }]] float m_flRate;
		[[=Param_t { "oscillation frequency", "1" }]] float m_flFrequency;
		[[=Param_t { "oscillation multiplier", "2" }]] float m_flMultiplier;
		[[=Param_t { "oscillation start phase", ".5" }]] float m_flStartPhase;

		void Run( auto particles, const CStep &step ) const
		{
			const Float4 flChange = SinPi( ( step.m_flTime * m_flMultiplier + m_flStartPhase ) * m_flFrequency )
				* ( m_flRate * step.m_flDt * step.m_flStrength );
			for ( auto p : particles )
				p.Add( m_Field, flChange );
		}
	};

	class [[=Operator_t { "Oscillate Vector" }, =Reads_t { CREATION_TIME, LIFE_DURATION, PARTICLE_ID }]] COscillateVector : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "oscillation field", "0", "intchoice particlefield_vector" }]] VectorField_t< FIELD_WRITE > m_Field;
		[[=Param_t { "oscillation rate min", "0 0 0" }]] Vector m_vecRateMin;
		[[=Param_t { "oscillation rate max", "0 0 0" }]] Vector m_vecRateMax;
		[[=Param_t { "oscillation frequency min", "1 1 1" }]] Vector m_vecFrequencyMin;
		[[=Param_t { "oscillation frequency max", "1 1 1" }]] Vector m_vecFrequencyMax;
		[[=Param_t { "proportional 0/1", "1" }]] bool m_bProportional;
		[[=Param_t { "start time min", "0" }]] float m_flStartMin;
		[[=Param_t { "start time max", "0" }]] float m_flStartMax;
		[[=Param_t { "end time min", "1" }]] float m_flEndMin;
		[[=Param_t { "end time max", "1" }]] float m_flEndMax;
		[[=Param_t { "start/end proportional", "1" }]] bool m_bWindowProportional;
		[[=Param_t { "oscillation multiplier", "2" }]] float m_flMultiplier;
		[[=Param_t { "oscillation start phase", ".5" }]] float m_flStartPhase;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Clock_t clock( p, step );
				const auto active = Clock_t( p, step, m_bWindowProportional )
					.IsBetween( p.Random( m_flStartMin, m_flStartMax ), p.Random( m_flEndMin, m_flEndMax ) );
				const Float4x3 vecWave = ForEachAxis(
					[&]( Float4 flFrequency ) { return SinPi( WavePhase( *this, m_bProportional, clock, step.m_flTime, flFrequency ) ); },
					p.Random( m_vecFrequencyMin, m_vecFrequencyMax ) );
				p.Add( m_Field, vecWave * p.Random( m_vecRateMin, m_vecRateMax ) * Float4( step.m_flDt * step.m_flStrength ), active );
			}
		}
	};

	class [[=Operator_t { "Oscillate Vector Simple" }]] COscillateVectorSimple : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "oscillation field", "0", "intchoice particlefield_vector" }]] VectorField_t< FIELD_WRITE > m_Field;
		[[=Param_t { "oscillation rate", "0 0 0" }]] Vector m_vecRate;
		[[=Param_t { "oscillation frequency", "1 1 1" }]] Vector m_vecFrequency;
		[[=Param_t { "oscillation multiplier", "2" }]] float m_flMultiplier;
		[[=Param_t { "oscillation start phase", ".5" }]] float m_flStartPhase;

		void Run( auto particles, const CStep &step ) const
		{
			const float flPhase = step.m_flTime * m_flMultiplier + m_flStartPhase;
			const Float4x3 vecChange = ForEachAxis( SinPi, Float4x3( m_vecFrequency * flPhase ) )
				* Float4x3( m_vecRate ) * Float4( step.m_flDt * step.m_flStrength );
			for ( auto p : particles )
				p.Add( m_Field, vecChange );
		}
	};

	class [[=Operator_t { "Movement Dampen Relative to Control Point" }, =Writes_t { XYZ }, =Reads_t { PREV_XYZ }]] CMovementDampen : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "falloff range", "100" }]] float m_flRange;
		[[=Param_t { "dampen scale", "1" }, =Clamp_t { 0, FLT_MAX }]] float m_flExponent;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4 flNear = Fraction( ( p[XYZ] - step.ControlPoint( m_ControlPoint ).m_Position ).Length(), 0.0f, std::max( m_flRange, 0.0f ) );
				p[XYZ] = Lerp( p[XYZ], Lerp( p[PREV_XYZ], p[XYZ], Pow( flNear, m_flExponent ) ), step.m_flStrength );
			}
		}
	};

	class [[=Operator_t { "Movement Lock to Control Point" }, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { CREATION_TIME, LIFE_DURATION, PARTICLE_ID }]]
		CMovementLockToControlPoint : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "start_fadeout_min", "1" }]] float m_flStartMin;
		[[=Param_t { "start_fadeout_max", "1" }]] float m_flStartMax;
		[[=Param_t { "start_fadeout_exponent", "1" }]] float m_flStartExponent;
		[[=Param_t { "end_fadeout_min", "1" }]] float m_flEndMin;
		[[=Param_t { "end_fadeout_max", "1" }]] float m_flEndMax;
		[[=Param_t { "end_fadeout_exponent", "1" }]] float m_flEndExponent;
		[[=Param_t { "distance fade range", "0" }]] float m_flFadeRange;
		[[=Param_t { "lock rotation", "0" }]] bool m_bLockRotation;

		using State_t = Turn_t;

		void Run( auto particles, const CStep &step, State_t &state ) const
		{
			const Motion_t motion = step.Motion( m_ControlPoint, state );
			for ( auto p : particles )
			{
				const Float4 flStart = p.Random( m_flStartMin, m_flStartMax, m_flStartExponent );
				const Float4 flEnd = p.Random( m_flEndMin, m_flEndMax, m_flEndExponent );
				Float4 flHold = Select( flStart >= 1.0f, Float4( 1.0f ), 1.0f - Fraction( Clock_t( p, step ).m_flNow, flStart, flEnd ) );
				if ( m_flFadeRange > 0 )
					flHold *= 1.0f - Bias( Clamp01( ( p[XYZ] - motion.m_To.m_vecOrigin ).Length() / m_flFadeRange ), 0.2f );
				flHold *= ShareOfStep( p, step ) * step.m_flStrength;
				for ( Float4x3 *pPoint : { &p[XYZ], &p[PREV_XYZ] } )
					*pPoint = Lerp( *pPoint, m_bLockRotation ? motion.Carry( *pPoint ) : *pPoint + motion.Offset(), flHold );
			}
		}
	};

	class [[=Operator_t { "Movement Lock to Bone" }, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { CREATION_TIME, HITBOX_INDEX, HITBOX_RELATIVE_XYZ }]]
		CMovementLockToBone : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "lifetime fade start", "0" }]] float m_flFadeStart;
		[[=Param_t { "lifetime fade end", "0" }]] float m_flFadeEnd;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4 flHold = m_flFadeEnd > 0 ? ( 1.0f - Fraction( AgeOf( p, step ), m_flFadeStart, m_flFadeEnd ) ) * step.m_flStrength : Float4( 1.0f );
				const HitboxMotion_t motion = step.Hitboxes( m_ControlPoint, p[HITBOX_INDEX], p[HITBOX_RELATIVE_XYZ] );
				p.Shift( ( motion.m_vecTo - motion.m_vecFrom ) * ( flHold * ShareOfStep( p, step ) ) );
			}
		}
	};

	class [[=Operator_t { "Remap Distance Between Two Control Points to Scalar" }]] CRemapControlPointDistanceToScalar : public CParticleOperatorInstance
	{
	public:
		DistanceRange_t m_Input;
		ScalarOutput_t< FIELD_WRITE | FIELD_INITIAL > m_Output;
		[[=Param_t { "starting control point", "0" }]] ControlPoint_t m_Start;
		[[=Param_t { "ending control point", "1" }]] ControlPoint_t m_End;
		LineOfSight_t<> m_LineOfSight;
		OutputScale_t m_Scale;

		void Run( auto particles, const CStep &step ) const
		{
			const Float4 flValue = m_Output.At( m_Input.PartOf(
				m_LineOfSight.Distance( step, step.ControlPoint( m_Start ).m_Position, step.ControlPoint( m_End ).m_Position ) ) );
			for ( auto p : particles )
				m_Scale.Write( p, m_Output.m_Field, flValue, Mask4( true ), step.m_flStrength );
		}
	};

	class [[=Operator_t { "Remap Distance Between Two Control Points to CP" }, =BeforeEmitters_t {}]] CRemapControlPointDistanceToControlPoint : public CParticleOperatorInstance
	{
	public:
		DistanceRange_t m_Input;
		[[=Param_t { "output control point", "2" }]] NumericControlPoint_t m_Output;
		[[=Param_t { "output control point field", "0" }, =Clamp_t { 0, 2 }]] int m_nComponent;
		[[=Param_t { "output minimum", "0" }]] float m_flOutputMin;
		[[=Param_t { "output maximum", "1" }]] float m_flOutputMax;
		[[=Param_t { "starting control point", "0" }]] ControlPoint_t m_Start;
		[[=Param_t { "ending control point", "1" }]] ControlPoint_t m_End;
		LineOfSight_t< true > m_LineOfSight;

		void Run( auto, const CStep &step ) const
		{
			const float flDistance = m_LineOfSight.Distance( step, step.ControlPoint( m_Start ).m_Position, step.ControlPoint( m_End ).m_Position );
			SetComponent( step, m_Output, m_nComponent, RemapValClamped( flDistance, m_Input.m_flMin, m_Input.m_flMax, m_flOutputMin, m_flOutputMax ) );
		}
	};

	class [[=Operator_t { "Remap Percentage Between Two Control Points to Scalar" }, =Reads_t { XYZ }]] CRemapPercentageToScalar : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "percentage minimum", "0" }]] float m_flMin;
		[[=Param_t { "percentage maximum", "1" }]] float m_flMax;
		ScalarOutput_t< FIELD_WRITE | FIELD_INITIAL > m_Output;
		[[=Param_t { "starting control point", "0" }]] ControlPoint_t m_Start;
		[[=Param_t { "ending control point", "1" }]] ControlPoint_t m_End;
		OutputScale_t m_Scale;
		[[=Param_t { "only active within input range", "0" }]] bool m_bOnlyInside;
		[[=Param_t { "treat distance between points as radius", "1" }]] bool m_bAsRadius;

		void Run( auto particles, const CStep &step ) const
		{
			RemapPlaceBetween( *this, particles, step );
		}
	};

	class [[=Operator_t { "Remap Percentage Between Two Control Points to Vector" }, =Reads_t { XYZ }]] CRemapPercentageToVector : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "percentage minimum", "0" }]] float m_flMin;
		[[=Param_t { "percentage maximum", "1" }]] float m_flMax;
		VectorOutput_t< FIELD_WRITE | FIELD_INITIAL, '6', '1' > m_Output;
		[[=Param_t { "starting control point", "0" }]] ControlPoint_t m_Start;
		[[=Param_t { "ending control point", "1" }]] ControlPoint_t m_End;
		OutputScale_t m_Scale;
		[[=Param_t { "only active within input range", "0" }]] bool m_bOnlyInside;
		[[=Param_t { "treat distance between points as radius", "1" }]] bool m_bAsRadius;

		void Run( auto particles, const CStep &step ) const
		{
			RemapPlaceBetween( *this, particles, step );
		}
	};

	class [[=Operator_t { "Remap Distance to Control Point to Scalar" }, =Reads_t { XYZ }]] CRemapDistanceToScalar : public CParticleOperatorInstance
	{
	public:
		DistanceRange_t m_Input;
		ScalarOutput_t< FIELD_WRITE | FIELD_INITIAL > m_Output;
		[[=Param_t { "control point", "0" }]] ControlPoint_t m_ControlPoint;
		LineOfSight_t<> m_LineOfSight;
		OutputScale_t m_Scale;
		[[=Param_t { "only active within specified distance", "0" }]] bool m_bOnlyInside;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4 flDistance = m_LineOfSight.Distance( step, step.ControlPoint( m_ControlPoint ).m_Position, p );
				m_Scale.Write( p, m_Output.m_Field, m_Output.At( m_Input.PartOf( flDistance ) ),
					Mask4( !m_bOnlyInside ) || m_Input.Has( flDistance ), step.m_flStrength );
			}
		}
	};

	class [[=Operator_t { "Set Control Point To Player" }, =BeforeEmitters_t {}]] CSetControlPointToPlayer : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Control Point Number", "1" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "Control Point Offset", "0 0 0" }]] Vector m_vecOffset;
		[[=Param_t { "Use Eye Orientation", "0" }]] bool m_bUseEyes;

		void Run( auto, const CStep &step ) const
		{
			IParticleSystemQuery *pQuery = g_pParticleSystemMgr->Query();
			step.MoveControlPoint( m_ControlPoint, pQuery->GetLocalPlayerPos() + m_vecOffset );
			Vector vecForward, vecRight, vecUp;
			pQuery->GetLocalPlayerEyeVectors( &vecForward, &vecRight, &vecUp );
			if ( !m_bUseEyes )
			{
				// The right side stays level even for someone who looks straight up
				vecRight.z = 0;
				vecUp.Init( 0, 0, 1 );
				if ( VectorNormalize( vecRight ) > 0 )
					vecForward = CrossProduct( vecUp, vecRight );
			}
			step.TurnControlPoint( m_ControlPoint, vecForward, vecRight, vecUp );
		}
	};

	class [[=Operator_t { "Set Control Point To Particles' Center" }, =BeforeEmitters_t {}]] CSetControlPointToCenter : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Control Point Number to Set", "1" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "Center Offset", "0 0 0" }]] Vector m_vecOffset;

		void Run( auto, const CStep &step ) const
		{
			if ( Vector vecMin, vecMax; step.Bounds( &vecMin, &vecMax ) )
				step.MoveControlPoint( m_ControlPoint, ( vecMin + vecMax ) * 0.5f + m_vecOffset );
		}
	};

	class [[=Operator_t { "Set child control points from particle positions" }, =Reads_t { XYZ, PREV_XYZ, ALPHA, RADIUS }]]
		CSetChildControlPoints : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Group ID to affect", "0" }]] int m_nGroup;
		[[=Param_t { "First control point to set", "0" }, =Clamp_t { 0, MAX_PARTICLE_CONTROL_POINTS - 1 }]] int m_nFirstControlPoint;
		[[=Param_t { "# of control points to set", "1" }, =Clamp_t { 0, MAX_PARTICLE_CONTROL_POINTS }]] int m_nCount;
		[[=Param_t { "first particle to copy", "0" }, =Clamp_t { 0, MAX_PARTICLES_IN_A_SYSTEM }]] int m_nFirstParticle;
		[[=Param_t { "set orientation", "0" }]] bool m_bOrientation;
		[[=Param_t { "Set cp orientation for particles", "0" }]] bool m_bOrientationToo;
#ifdef SDK2013
		[[=Param_t { "Set cp density for particles", "0" }]] bool m_bDensity;
		[[=Param_t { "Set cp velocity for particles", "0" }]] bool m_bVelocity;
		[[=Param_t { "Set cp radius for particles", "0" }]] bool m_bRadius;
#endif

		void Run( auto particles, const CStep &step ) const
		{
			const int nCount = std::min( { m_nCount, MAX_PARTICLE_CONTROL_POINTS - m_nFirstControlPoint, step.ParticleCount() - m_nFirstParticle } );
			step.ForEachChild( m_nGroup, [&]( CParticleCollection &child )
			{
				for ( int i = 0; i < nCount; i++ )
				{
					const auto p = particles[( m_nFirstParticle + i ) / 4];
					Copy( p, ( m_nFirstParticle + i ) % 4, step, child, m_nFirstControlPoint + i );
				}
			} );
		}

	private:
		void Copy( const auto &p, int nLane, const CStep &step, CParticleCollection &child, int nControlPoint ) const
		{
			child.SetControlPoint( nControlPoint, p[XYZ].Lane( nLane ) );
			Vector vecVelocity = VelocityOf( p, step.m_flDt ).Lane( nLane );
#ifdef SDK2013
			if ( m_bDensity )
				child.SetControlPointDensity( nControlPoint, p[ALPHA][nLane] );
			if ( m_bVelocity )
				child.SetControlPointVelocity( nControlPoint, vecVelocity );
			if ( m_bRadius )
				child.SetControlPointRadius( nControlPoint, p[RADIUS][nLane] );
#endif
			if ( ( m_bOrientation || m_bOrientationToo ) && VectorNormalize( vecVelocity ) > 0 )
			{
				Vector vecRight, vecUp;
				VectorVectors( vecVelocity, vecRight, vecUp );
				child.SetControlPointOrientation( nControlPoint, vecVelocity, vecRight, vecUp );
			}
		}
	};

	template < char chNumber >
	consteval std::string Ordinal( std::string_view rest )
	{
		constexpr std::string_view k_Names[] = { "First", "Second", "Third", "Fourth" };
		return std::string( k_Names[chNumber - '1'] ) + " Control Point " + std::string( rest );
	}

	template < char chNumber >
	struct PlacedPoint_t
	{
		static constexpr std::string_view k_Defaults[] = { "128 0 0", "0 128 0", "-128 0 0", "0 -128 0" };

		[[=Param_t { Ordinal< chNumber >( "Number" ), std::string( 1, chNumber ) }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { Ordinal< chNumber >( "Parent" ), "0" }]] ControlPoint_t m_Parent;
		[[=Param_t { Ordinal< chNumber >( "Location" ), k_Defaults[chNumber - '1'] }]] Vector m_vecLocation;
	};

	class [[=Operator_t { "Set Control Point Positions" }, =BeforeEmitters_t {}]] CSetControlPointPositions : public CParticleOperatorInstance
	{
	public:
		PlacedPoint_t< '1' > m_First;
		PlacedPoint_t< '2' > m_Second;
		PlacedPoint_t< '3' > m_Third;
		PlacedPoint_t< '4' > m_Fourth;
		[[=Param_t { "Set positions in world space", "0" }]] bool m_bWorld;
		[[=Param_t { "Control Point to offset positions from", "0" }]] ControlPoint_t m_Base;

		void Run( auto, const CStep &step ) const
		{
			const Frame4_t frame = step.FrameNow( m_Base );
			const auto PlaceOne = [&]( const auto &point )
			{
				step.MoveControlPoint( point.m_ControlPoint, m_bWorld ? point.m_vecLocation : frame.Place( point.m_vecLocation ).Lane( 0 ) );
				step.SetControlPointParent( point.m_ControlPoint, point.m_Parent.m_nValue );
			};
			PlaceOne( m_First );
			PlaceOne( m_Second );
			PlaceOne( m_Third );
			PlaceOne( m_Fourth );
		}
	};

	class [[=Operator_t { "Set Control Point to Impact Point" }, =BeforeEmitters_t {}]] CSetControlPointToImpact : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Control Point to Set", "1" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "Control Point to Trace From", "1" }]] ControlPoint_t m_From;
		[[=Param_t { "Trace Direction Override", "0 0 0" }]] Vector m_vecDirection;
		[[=Param_t { "Trace Update Rate", "0.5" }]] float m_flInterval;
		[[=Param_t { "Max Trace Length", "1024" }]] float m_flLength;
		[[=Param_t { "trace collision group", "NONE" }]] CollisionGroup_t m_Group;

		struct State_t
		{
			float m_flNext = 0;
		};

		void Run( auto, const CStep &step, State_t &state ) const
		{
			if ( step.m_flTime < state.m_flNext )
				return;
			state.m_flNext = step.m_flTime + m_flInterval;

			const CParticleControlPoint &from = step.ControlPoint( m_From );
			const Vector vecStart = from.m_Position;
			const Trace_t trace = step.Trace( vecStart,
				vecStart + ( m_vecDirection.IsZero() ? from.m_ForwardVector : m_vecDirection ) * m_flLength,
				m_Group.m_nIndex );
			step.MoveControlPoint( m_ControlPoint, trace.m_vecEnd );
			if ( trace.DidHit() )
				FaceControlPoint( step, m_ControlPoint, trace.m_vecNormal );
		}
	};

	class [[=Operator_t { "Cull when crossing plane" }, =Reads_t { XYZ }]] CCullBehindPlane : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Control Point for point on plane", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "Cull plane offset", "0" }]] float m_flOffset;
		[[=Param_t { "Plane Normal", "0 0 1" }]] Vector m_vecNormal;

		void Run( auto particles, const CStep &step ) const
		{
			const Vector vecNormal = m_vecNormal.Normalized();
			const Vector vecPoint = step.ControlPoint( m_ControlPoint ).m_Position - vecNormal * m_flOffset;
			for ( auto p : particles )
				p.Kill( Dot( p[XYZ] - vecPoint, vecNormal ) < 0.0f );
		}
	};

	class [[=Operator_t { "Cull relative to model" }, =Reads_t { XYZ }]] CCullByModel : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "use only bounding box", "0" }]] bool m_bOnlyBounds;
		[[=Param_t { "cull outside instead of inside", "0" }]] bool m_bOutside;

		void Run( auto particles, const CStep &step ) const
		{
			if ( !step.HasObject( m_ControlPoint ) || !step.KnowsHitboxes( m_ControlPoint ) )
				return;
			for ( auto p : particles )
			{
				const Mask4 live = p.Live();
				p.Kill( Mask4( [&]( int i ) { return live[i] && step.IsInsideModel( m_ControlPoint, p[XYZ].Lane( i ), m_bOnlyBounds ) != m_bOutside; } ) );
			}
		}
	};

	class [[=Operator_t { "Cull Random" }, =Reads_t { CREATION_TIME, LIFE_DURATION, PARTICLE_ID }]] CCullRandom : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Cull Start Time", "0" }]] float m_flStart;
		[[=Param_t { "Cull End Time", "1" }]] float m_flEnd;
		[[=Param_t { "Cull Time Exponent", "1" }]] float m_flExponent;
		[[=Param_t { "Cull Percentage", "0.5" }]] float m_flShare;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Mask4 chosen = p.Random( 0, 1 ) < m_flShare * step.m_flStrength;
				p.Kill( chosen && Clock_t( p, step ).m_flNow >= p.Random( m_flStart, m_flEnd, m_flExponent ) );
			}
		}
	};

	template < char chNumber >
	consteval std::string OfLight( std::string_view rest ) { return std::string( "Light " ) + chNumber + " " + std::string( rest ); }

	template < char chNumber >
	struct Light_t
	{
		[[=Param_t { OfLight< chNumber >( "Control Point" ), "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { OfLight< chNumber >( "Control Point Offset" ), "0 0 0" }]] Vector m_vecOffset;
		[[=Param_t { OfLight< chNumber >( "Type 0=Point 1=Spot" ), "0" }]] bool m_bSpot;
		[[=Param_t { OfLight< chNumber >( "Color" ), "0 0 0 255" }]] Color m_Color;
		[[=Param_t { OfLight< chNumber >( "Dynamic Light" ), "0" }]] bool m_bDynamic;
		[[=Param_t { OfLight< chNumber >( "Direction" ), "0 0 0" }]] Vector m_vecDirection;
		[[=Param_t { OfLight< chNumber >( "50% Distance" ), "100" }, =Clamp_t { 1, 1e6f }]] float m_flHalfDistance;
		[[=Param_t { OfLight< chNumber >( "0% Distance" ), "200" }, =Clamp_t { 1, 1e7f }]] float m_flZeroDistance;
		[[=Param_t { OfLight< chNumber >( "Spot Inner Cone" ), "30.0" }]] float m_flInnerCone;
		[[=Param_t { OfLight< chNumber >( "Spot Outer Cone" ), "45.0" }]] float m_flOuterCone;

		LightDesc_t Make() const
		{
			LightDesc_t light( Vector( 0, 0, 0 ), ToVector( m_Color ), m_vecDirection, DEG2RAD( m_flInnerCone ), DEG2RAD( m_flOuterCone ) );
			light.m_Type = m_bSpot ? MATERIAL_LIGHT_SPOT : MATERIAL_LIGHT_POINT;
			light.SetupNewStyleAttenuation( m_flHalfDistance, m_flZeroDistance > m_flHalfDistance ? m_flZeroDistance : 2 * m_flHalfDistance );
			light.RecalculateDerivedValues();
			return light;
		}
	};

	class [[=Operator_t { "Color Light from Control Point" }, =Writes_t { TINT_RGB }, =ReadsInitial_t { TINT_RGB }, =Reads_t { XYZ }]]
		CColorLight : public CParticleOperatorInstance
	{
	public:
		Light_t< '1' > m_First;
		Light_t< '2' > m_Second;
		Light_t< '3' > m_Third;
		Light_t< '4' > m_Fourth;
		[[=Param_t { "Initial Color Bias", "0.0" }]] float m_flInitialBias;
		[[=Param_t { "Clamp Minimum Light Value to Initial Color", "0" }]] bool m_bNoDarker;
		[[=Param_t { "Clamp Maximum Light Value to Initial Color", "0" }]] bool m_bNoLighter;
		[[=Param_t { "Compute Normals From Control Points", "0" }]] bool m_bNormals;
		[[=Param_t { "Half-Lambert Normals", "1" }]] bool m_bHalfLambert;

		LightDesc_t m_Lights[4];

		void Prepare()
		{
			m_Lights[0] = m_First.Make();
			m_Lights[1] = m_Second.Make();
			m_Lights[2] = m_Third.Make();
			m_Lights[3] = m_Fourth.Make();
		}

		void Run( auto particles, const CStep &step ) const
		{
			std::inplace_vector< LightDesc_t, 4 > lights;
			const auto AddLight = [&]( const auto &source, LightDesc_t light )
			{
				light.m_Position = step.ControlPoint( source.m_ControlPoint ).m_Position + source.m_vecOffset;
				if ( source.m_bDynamic )
				{
					Color color;
					g_pParticleSystemMgr->Query()->GetLightingAtPoint( light.m_Position, color );
					light.m_Color = ToVector( color );
				}
				if ( !light.m_Color.IsZero() )
					lights.push_back( light );
			};
			AddLight( m_First, m_Lights[0] );
			AddLight( m_Second, m_Lights[1] );
			AddLight( m_Third, m_Lights[2] );
			AddLight( m_Fourth, m_Lights[3] );
			for ( auto p : particles )
			{
				Float4x3 vecColor = p.Initial( TINT_RGB ) * m_flInitialBias;
				for ( const LightDesc_t &light : lights )
					Shine( light, p[XYZ], vecColor );
				p[TINT_RGB] = ForEachAxis( [&]( Float4 flColor, Float4 flInitial )
				{
					return std::simd::clamp( flColor, m_bNoDarker ? flInitial : Float4( 0.0f ), m_bNoLighter ? flInitial : Float4( 1.0f ) );
				}, vecColor, p.Initial( TINT_RGB ) );
			}
		}

	private:
		void Shine( const LightDesc_t &light, const Float4x3 &vecPosition, Float4x3 &vecColor ) const
		{
			const auto &position = reinterpret_cast< const FourVectors & >( vecPosition );
			auto &color = reinterpret_cast< FourVectors & >( vecColor );
			const Float4x3 vecNormal = ( vecPosition - light.m_Position ).Normalized();
			if ( m_bNormals )
				light.ComputeLightAtPoints( position, reinterpret_cast< const FourVectors & >( vecNormal ), color, m_bHalfLambert );
			else
				light.ComputeNonincidenceLightAtPoints( position, color );
		}
	};

	class [[=Operator_t { "Remap Scalar" }]] CRemapScalar : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "input field", "7", "intchoice particlefield_scalar" }]] ScalarField_t< FIELD_READ > m_Input;
		[[=Param_t { "input minimum", "0" }]] float m_flInputMin;
		[[=Param_t { "input maximum", "1" }]] float m_flInputMax;
		ScalarOutput_t< FIELD_WRITE > m_Output;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p.Set( m_Output.m_Field,
					Lerp( p[m_Output.m_Field], m_Output.At( Fraction( p.AsFloat( m_Input ), m_flInputMin, m_flInputMax ) ), step.m_flStrength ) );
		}
	};

	class [[=Operator_t { "Remap Speed to Scalar" }, =Reads_t { XYZ, PREV_XYZ }]] CRemapSpeedToScalar : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "input minimum", "0" }, =Clamp_t { 0.001f, FLT_MAX }]] float m_flInputMin;
		[[=Param_t { "input maximum", "1" }, =Clamp_t { 0.001f, FLT_MAX }]] float m_flInputMax;
		ScalarOutput_t< FIELD_WRITE | FIELD_INITIAL > m_Output;
		OutputScale_t m_Scale;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4 flSpeed = VelocityOf( p, step.m_flDt ).Length();
				m_Scale.Write( p, m_Output.m_Field, m_Output.At( Fraction( flSpeed, m_flInputMin, m_flInputMax ) ), Mask4( true ), step.m_flStrength );
			}
		}
	};

	class [[=Operator_t { "Remap CP Speed to CP" }, =BeforeEmitters_t {}]] CRemapControlPointSpeed : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "input control point", "0" }]] ControlPoint_t m_Input;
		[[=Param_t { "input minimum", "0" }]] float m_flInputMin;
		[[=Param_t { "input maximum", "1" }]] float m_flInputMax;
		[[=Param_t { "output control point", "-1" }]] NumericControlPoint_t m_Output;
		[[=Param_t { "Output field 0-2 X/Y/Z", "0" }, =Clamp_t { 0, 2 }]] int m_nComponent;
		[[=Param_t { "output minimum", "0" }]] float m_flOutputMin;
		[[=Param_t { "output maximum", "1" }]] float m_flOutputMax;

		void Run( auto, const CStep &step ) const
		{
			const float flSpeed = step.ControlPointOffset( m_Input ).Length() / step.m_flDt;
			if ( m_Output && m_Output.m_nValue != m_Input.m_nValue )
				SetComponent( step, m_Output, m_nComponent, RemapValClamped( flSpeed, m_flInputMin, m_flInputMax, m_flOutputMin, m_flOutputMax ) );
		}
	};

	class [[=Operator_t { "Noise Scalar" }, =Reads_t { XYZ }]] CNoiseScalar : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "noise coordinate scale", "0.1" }]] float m_flScale;
		ScalarOutput_t< FIELD_WRITE > m_Output;

		void Run( auto particles, const CStep & ) const
		{
			const float flUnit = AuthoredAngle( m_Output.m_Field, 1 );
			for ( auto p : particles )
				p.Set( m_Output.m_Field, m_Output.At( NoiseFraction( Noise( p[XYZ] * m_flScale ), false, false ) ) * flUnit );
		}
	};

	class [[=Operator_t { "Noise Vector" }, =Reads_t { XYZ }]] CNoiseVector : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "noise coordinate scale", "0.1" }]] float m_flScale;
		VectorOutput_t< FIELD_WRITE, '6', '1' > m_Output;
		[[=Param_t { "additive", "0" }]] bool m_bAdditive;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4x3 vecNoise = m_Output.At( ForEachAxis( []( Float4 fl ) { return NoiseFraction( fl, false, false ); },
					VectorNoise( p[XYZ] * m_flScale ) ) );
				if ( m_bAdditive )
					p.Add( m_Output.m_Field, vecNoise * step.m_flDt );
				else
					p.Set( m_Output.m_Field, vecNoise );
			}
		}
	};

	class [[=Operator_t { "Movement Match Particle Velocities" }, =Writes_t { XYZ }, =Reads_t { PREV_XYZ }]] CMovementMatchVelocities : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Direction Matching Strength", "0.25" }, =Clamp_t { 0, 1 }]] float m_flDirection;
		[[=Param_t { "Speed Matching Strength", "0.25" }, =Clamp_t { 0, 1 }]] float m_flSpeed;
		[[=Param_t { "Control Point to Broadcast Speed and Direction To", "-1" }]] ControlPoint_t m_Broadcast;

		void Run( auto particles, const CStep &step ) const
		{
			Vector vecDirections( 0, 0, 0 );
			float flSpeeds = 0;
			for ( auto p : particles )
			{
				const Mask4 live = p.Live();
				const Float4x3 vecStep = Select( live, p[XYZ] - p[PREV_XYZ], Vector( 0, 0, 0 ) );
				const Float4x3 vecDirection = vecStep.Normalized();
				vecDirections += Vector( std::simd::reduce( vecDirection.x ), std::simd::reduce( vecDirection.y ), std::simd::reduce( vecDirection.z ) );
				flSpeeds += std::simd::reduce( vecStep.Length() );
			}
			const float flAverage = flSpeeds / step.ParticleCount();
			vecDirections.NormalizeInPlace();
			for ( auto p : particles )
			{
				const Float4x3 vecStep = p[XYZ] - p[PREV_XYZ];
				const Float4x3 vecDirection = Lerp( vecStep.Normalized(), Float4x3( vecDirections ), m_flDirection ).Normalized();
				p[XYZ] = p[PREV_XYZ] + vecDirection * Lerp( vecStep.Length(), Float4( flAverage ), m_flSpeed );
			}
			if ( m_Broadcast )
			{
				const float flUnitsPerSecond = flAverage / step.m_flDt;
				step.MoveControlPoint( m_Broadcast, Vector( flUnitsPerSecond, flUnitsPerSecond, flUnitsPerSecond ) );
				FaceControlPoint( step, m_Broadcast, vecDirections );
			}
		}
	};

	class [[=Operator_t { "Movement Max Velocity" }, =Writes_t { XYZ }, =Reads_t { PREV_XYZ }]] CMovementMaxVelocity : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Maximum Velocity", "0" }, =Clamp_t { 0, FLT_MAX }]] float m_flMax;
		[[=Param_t { "Override Max Velocity from this CP", "-1" }]] NumericControlPoint_t m_Override;

		void Run( auto particles, const CStep &step ) const
		{
			const float flFarthest = ( m_Override ? std::abs( step.ControlPoint( m_Override ).m_Position.x ) : m_flMax ) * step.m_flDt;
			for ( auto p : particles )
			{
				const Float4x3 vecStep = p[XYZ] - p[PREV_XYZ];
				p[XYZ] = Select( vecStep.Length() > flFarthest, p[PREV_XYZ] + vecStep.Normalized() * flFarthest, p[XYZ] );
			}
		}
	};

	class [[=Operator_t { "Movement Maintain Position Along Path" }, =Writes_t { XYZ, PREV_XYZ }]] CMovementMaintainPath : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "maximum distance", "0" }, =Clamp_t { 0, FLT_MAX }]] float m_flMaxDistance;
		[[=Param_t { "bulge", "0" }]] float m_flBulge;
		Path_t<> m_Path;
		[[=Param_t { "particles to map from start to end", "100" }, =Clamp_t { 1, FLT_MAX }]] float m_flSlots;
		[[=Param_t { "restart behavior (0 = bounce, 1 = loop )", "1" }]] bool m_bLoop;
		[[=Param_t { "cohesion strength", "1" }]] float m_flCohesion;
		[[=Param_t { "use existing particle count", "0" }]] bool m_bCountParticles;
		[[=Param_t { "control point movement tolerance", "0" }]] float m_flTolerance;

		struct State_t
		{
			std::optional< std::pair< Vector, Vector > > m_LastEnds;
			float m_flServed = 0;
		};

		void Run( auto particles, const CStep &step, State_t &state ) const
		{
			const Curve_t curve = step.CurveNow( m_Path.Whole( m_flBulge ) );
			if ( m_flTolerance > 0 && state.m_LastEnds && state.m_LastEnds->first.DistTo( curve.m_vecStart ) < m_flTolerance
				&& state.m_LastEnds->second.DistTo( curve.m_vecEnd ) < m_flTolerance )
				return;
			state.m_LastEnds.emplace( curve.m_vecStart, curve.m_vecEnd );

			const float flLastSlot = ( m_bCountParticles ? step.ParticleCount() : m_flSlots ) - 1;
			for ( auto p : particles )
			{
				const Float4x3 vecSlot = curve.At( Float4( [&]( int i ) { return StepAlong( state.m_flServed + p.Index( i ), flLastSlot, m_bLoop ); } ) );
				for ( Float4x3 *pPoint : { &p[XYZ], &p[PREV_XYZ] } )
				{
					const Float4x3 vecAway = *pPoint - vecSlot;
					*pPoint = vecSlot + vecAway.Normalized() * ( std::simd::min( vecAway.Length(), Float4( m_flMaxDistance ) ) * ( 1 - m_flCohesion ) );
				}
			}
			// The next step goes on where this one ended
			state.m_flServed = std::fmod( state.m_flServed + step.ParticleCount(), m_bLoop ? flLastSlot + 1 : std::max( 2 * flLastSlot, 1.0f ) );
		}
	};

	class [[=Operator_t { "Movement Maintain Offset" }, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { RADIUS }]] CMovementMaintainOffset : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Local Space CP", "-1" }]] ControlPoint_t m_LocalSpace;
		[[=Param_t { "Desired Offset", "0 0 0" }]] Vector m_vecOffset;
		[[=Param_t { "Scale by Radius", "0" }]] bool m_bByRadius;

		void Run( auto particles, const CStep &step ) const
		{
			const Float4x3 vecOffset = step.FrameOrWorld( m_LocalSpace ).Rotate( m_vecOffset );
			LineUp( particles, step, vecOffset, XYZ );
			LineUp( particles, step, vecOffset, PREV_XYZ );
		}

	private:
		void LineUp( auto particles, const CStep &step, const Float4x3 &vecOffset, auto attribute ) const
		{
			Vector vecSum( 0, 0, 0 );
			for ( auto p : particles )
			{
				const Float4x3 v = Select( p.Live(), p[attribute], Vector( 0, 0, 0 ) );
				vecSum += Vector( std::simd::reduce( v.x ), std::simd::reduce( v.y ), std::simd::reduce( v.z ) );
			}
			const Float4x3 vecCenter = vecSum / step.ParticleCount();
			for ( auto p : particles )
			{
				const Float4 flPlace( [&]( int i ) { return ( step.ParticleCount() - 1 ) * 0.5f - p.Index( i ); } );
				p[attribute] = vecCenter + vecOffset * ( flPlace * ( m_bByRadius ? p[RADIUS] : Float4( 1.0f ) ) );
			}
		}
	};

	class [[=Operator_t { "Movement Place On Ground" }, =Writes_t { XYZ, PREV_XYZ }]] CMovementPlaceOnGround : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "offset", "0" }]] float m_flOffset;
		[[=Param_t { "kill on no collision", "0" }]] bool m_bKill;
		[[=Param_t { "include water", "0" }]] bool m_bWater;
		[[=Param_t { "max trace length", "128" }]] float m_flLength;
		[[=Param_t { "trace offset", "64" }]] float m_flTraceOffset;
		[[=Param_t { "collision group", "NONE" }]] CollisionGroup_t m_Group;
		[[=Param_t { "reference CP 1", "-1" }]] ControlPoint_t m_First;
		[[=Param_t { "reference CP 2", "-1" }]] ControlPoint_t m_Second;
		[[=Param_t { "CP movement tolerance", "32" }]] float m_flTolerance;

		struct State_t
		{
			std::optional< Vector > m_Seen[2];
		};

		void Run( auto particles, const CStep &step, State_t &state ) const
		{
			const ControlPoint_t points[] = { m_First, m_Second };
			bool bMoved = false;
			for ( int i = 0; i < 2; i++ )
				bMoved |= points[i] && ( !state.m_Seen[i] || state.m_Seen[i]->DistTo( step.ControlPoint( points[i] ).m_Position ) > m_flTolerance );
			if ( !bMoved )
				return;
			for ( int i = 0; i < 2; i++ )
			{
				if ( points[i] )
					state.m_Seen[i] = step.ControlPoint( points[i] ).m_Position;
			}
			for ( auto p : particles )
			{
				const Ground4_t ground = FindGround( p, step, *this, m_flTraceOffset );
				p[XYZ] = p[PREV_XYZ] = ground.m_vecPosition;
				p.Kill( ground.m_Missed && Mask4( m_bKill ) );
			}
		}
	};

	class [[=Operator_t { "Remap Dot Product to Scalar" }, =Reads_t { XYZ, PREV_XYZ }]] CRemapDotProduct : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "use particle velocity for first input", "0" }]] bool m_bUseVelocity;
		[[=Param_t { "first input control point", "0" }]] ControlPoint_t m_First;
		[[=Param_t { "second input control point", "0" }]] ControlPoint_t m_Second;
		[[=Param_t { "input minimum (-1 to 1)", "0" }]] float m_flInputMin;
		[[=Param_t { "input maximum (-1 to 1)", "1" }]] float m_flInputMax;
		ScalarOutput_t< FIELD_WRITE | FIELD_INITIAL > m_Output;
		OutputScale_t m_Scale;
		[[=Param_t { "only active within specified input range", "0" }]] bool m_bOnlyInside;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4x3 vecFirst = m_bUseVelocity ? ( p[XYZ] - p[PREV_XYZ] ).Normalized() : Float4x3( step.ControlPoint( m_First ).m_ForwardVector );
				const Float4 flDot = Dot( vecFirst, step.ControlPoint( m_Second ).m_ForwardVector );
				m_Scale.Write( p, m_Output.m_Field, m_Output.At( Fraction( flDot, m_flInputMin, m_flInputMax ) ),
					Mask4( !m_bOnlyInside ) || ( flDot >= m_flInputMin && flDot <= m_flInputMax ) );
			}
		}
	};

	class [[=Operator_t { "Remap Control Point to Scalar" }, =Reads_t { CREATION_TIME }]] CRemapControlPointToScalar : public CParticleOperatorInstance
	{
	public:
		BirthWindow_t m_Born;
		[[=Param_t { "input control point number", "0" }]] NumericControlPoint_t m_Input;
		[[=Param_t { "input minimum", "0" }]] float m_flInputMin;
		[[=Param_t { "input maximum", "1" }]] float m_flInputMax;
		[[=Param_t { "input field 0-2 X/Y/Z", "0" }, =Clamp_t { 0, 2 }]] int m_nComponent;
		ScalarOutput_t< FIELD_WRITE | FIELD_INITIAL > m_Output;
		OutputScale_t m_Scale;

		void Run( auto particles, const CStep &step ) const
		{
			const Float4 flValue = m_Output.At( Fraction( step.ControlPoint( m_Input ).m_Position[m_nComponent], m_flInputMin, m_flInputMax ) );
			for ( auto p : particles )
				m_Scale.Write( p, m_Output.m_Field, flValue, m_Born.Has( p[CREATION_TIME] ) );
		}
	};

	class [[=Operator_t { "Remap Control Point to Vector" }, =Reads_t { CREATION_TIME }]] CRemapControlPointToVector : public CParticleOperatorInstance
	{
	public:
		BirthWindow_t m_Born;
		[[=Param_t { "input control point number", "0" }]] NumericControlPoint_t m_Input;
		[[=Param_t { "input minimum", "0 0 0" }]] Vector m_vecInputMin;
		[[=Param_t { "input maximum", "0 0 0" }]] Vector m_vecInputMax;
		VectorOutput_t< FIELD_WRITE | FIELD_INITIAL | FIELD_KEEP_VELOCITY, '0', '0' > m_Output;
		OutputScale_t m_Scale;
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
					m_bOffset, m_bAccelerate, step.m_flDt, m_Born.Has( p[CREATION_TIME] ) );
		}
	};

	class [[=Operator_t { "Remap Direction to CP to Vector" }, =Reads_t { XYZ }]] CRemapDirectionToVector : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "control point", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "output field", "0", "intchoice particlefield_vector" }]] VectorField_t< FIELD_WRITE > m_Output;
		[[=Param_t { "normalize", "0" }]] bool m_bNormalize;
		[[=Param_t { "offset axis", "0 0 0" }]] Vector m_vecAxis;
		[[=Param_t { "offset rotation", "0" }]] float m_flDegrees;
		[[=Param_t { "scale factor", "1" }]] float m_flScale;

		void Run( auto particles, const CStep &step ) const
		{
			const Vector vecAxis = m_vecAxis.Normalized();
			for ( auto p : particles )
			{
				const Float4x3 vecAway = p[XYZ] - step.ControlPoint( m_ControlPoint ).m_Position;
				const Float4x3 vecTurned = m_vecAxis.IsZero() ? vecAway : RotateAbout( vecAway, vecAxis, DEG2RAD( m_flDegrees ) );
				p.Set( m_Output, ( m_bNormalize ? vecTurned.Normalized() : vecTurned ) * m_flScale );
			}
		}
	};

	struct VolumeToControlPoint_t
	{
		[[=Param_t { "input volume minimum in cubic units", "0" }]] float m_flInputMin;
		[[=Param_t { "input volume maximum in cubic units", "128" }]] float m_flInputMax;
		[[=Param_t { "output control point", "-1" }]] NumericControlPoint_t m_Output;
		[[=Param_t { "output minimum", "0" }]] float m_flOutputMin;
		[[=Param_t { "output maximum", "1" }]] float m_flOutputMax;

		void Write( const CStep &step, const Vector &vecSize ) const
		{
			const float flSide = std::cbrt( vecSize.x * vecSize.y * vecSize.z );
			step.MoveControlPoint( m_Output, Vector( RemapValClamped( flSide, m_flInputMin, m_flInputMax, m_flOutputMin, m_flOutputMax ), 0, 0 ) );
		}
	};

	class [[=Operator_t { "Remap Model Volume to CP" }, =BeforeEmitters_t {}]] CRemapModelVolume : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "input control point", "0" }]] ControlPoint_t m_Input;
		VolumeToControlPoint_t m_Volume;

		void Run( auto, const CStep &step ) const
		{
			if ( m_Volume.m_Output && m_Volume.m_Output.m_nValue != m_Input.m_nValue )
				m_Volume.Write( step, step.ModelSize( m_Input ) );
		}
	};

	class [[=Operator_t { "Remap Particle BBox Volume to CP" }, =BeforeEmitters_t {}]] CRemapBoundsVolume : public CParticleOperatorInstance
	{
	public:
		VolumeToControlPoint_t m_Volume;

		void Run( auto, const CStep &step ) const
		{
			if ( !m_Volume.m_Output )
				return;
			Vector vecMin, vecMax;
			const bool bValid = step.Bounds( &vecMin, &vecMax );
			m_Volume.Write( step, bValid ? vecMax - vecMin : Vector( 0, 0, 0 ) );
		}
	};

	class [[=Operator_t { "Remap Velocity to Vector" }, =Reads_t { XYZ, PREV_XYZ }]] CRemapVelocityToVector : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "output field", "0", "intchoice particlefield_vector" }]] VectorField_t< FIELD_WRITE > m_Output;
		[[=Param_t { "normalize", "0" }]] bool m_bNormalize;
		[[=Param_t { "scale factor", "1" }]] float m_flScale;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4x3 vecVelocity = VelocityOf( p, step.m_flDt );
				p.Set( m_Output, ( m_bNormalize ? vecVelocity.Normalized() : vecVelocity ) * m_flScale );
			}
		}
	};

	class [[=Operator_t { "Remap CP Velocity to Vector" }]] CRemapControlPointVelocity : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "output field", "0", "intchoice particlefield_vector" }]] VectorField_t< FIELD_WRITE > m_Output;
		[[=Param_t { "control point", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "normalize", "0" }]] bool m_bNormalize;
		[[=Param_t { "scale factor", "1" }]] float m_flScale;

		void Run( auto particles, const CStep &step ) const
		{
			const Vector vecVelocity = step.ControlPointOffset( m_ControlPoint ) / step.m_flDt;
			for ( auto p : particles )
				p.Set( m_Output, ( m_bNormalize ? vecVelocity.Normalized() : vecVelocity ) * m_flScale );
		}
	};

	class [[=Operator_t { "Remap Control Point Direction to Vector" }]] CRemapControlPointDirection : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "output field", "0", "intchoice particlefield_vector" }]] VectorField_t< FIELD_WRITE > m_Output;
		[[=Param_t { "control point number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "scale factor", "1" }]] float m_flScale;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				p.Set( m_Output, step.ControlPoint( m_ControlPoint ).m_ForwardVector * m_flScale );
		}
	};

	class [[=Operator_t { "Remap Average Scalar Value to CP" }, =BeforeEmitters_t {}]] CRemapAverageToControlPoint : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Scalar field", "3", "intchoice particlefield_scalar" }]] ScalarField_t< FIELD_READ > m_Input;
		[[=Param_t { "input volume minimum", "0" }]] float m_flInputMin;
		[[=Param_t { "input volume maximum", "1" }]] float m_flInputMax;
		[[=Param_t { "output control point", "1" }]] NumericControlPoint_t m_Output;
		[[=Param_t { "output minimum", "0" }]] float m_flOutputMin;
		[[=Param_t { "output maximum", "1" }]] float m_flOutputMax;

		void Run( auto particles, const CStep &step ) const
		{
			float flSum = 0;
			for ( auto p : particles )
				flSum += std::simd::reduce( Select( p.Live(), p.AsFloat( m_Input ), Float4( 0.0f ) ) );
			const float flAverage = flSum / std::max( step.ParticleCount(), 1 );
			step.MoveControlPoint( m_Output, Vector( RemapValClamped( flAverage, m_flInputMin, m_flInputMax, m_flOutputMin, m_flOutputMax ), 0, 0 ) );
		}
	};

	class [[=Operator_t { "Ramp Scalar Linear Random" }, =Reads_t { CREATION_TIME, LIFE_DURATION, PARTICLE_ID }]] CRampLinearRandom : public CParticleOperatorInstance
	{
	public:
		RandomRamp_t m_Ramp;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				m_Ramp.Climb( p, step, []( Float4 ) { return Float4( 1.0f ); } );
		}
	};

	class [[=Operator_t { "Ramp Scalar Spline Random" }, =Reads_t { CREATION_TIME, LIFE_DURATION, PARTICLE_ID }]] CRampSplineRandom : public CParticleOperatorInstance
	{
	public:
		RandomRamp_t m_Ramp;
		[[=Param_t { "ease out", "0" }]] bool m_bEaseOut;
		[[=Param_t { "bias", ".5" }]] float m_flBias;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				m_Ramp.Climb( p, step, [&]( Float4 t ) { return Bias( m_bEaseOut ? UpAndDown( t ) : t, m_flBias ); } );
		}
	};

	class [[=Operator_t { "Ramp Scalar Spline Simple" }, =Reads_t { CREATION_TIME, LIFE_DURATION }]] CRampSplineSimple : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "ramp field", "3", "intchoice particlefield_scalar" }]] ScalarField_t< FIELD_WRITE > m_Field;
		[[=Param_t { "ramp rate", "0" }]] float m_flRate;
		[[=Param_t { "start time", "0" }]] float m_flStart;
		[[=Param_t { "end time", "1" }]] float m_flEnd;
		[[=Param_t { "ease out", "0" }]] bool m_bEaseOut;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				Climb( p, step, m_Field, m_flRate, true, m_flStart, m_flEnd, [&]( Float4 t ) { return Ease( m_bEaseOut ? UpAndDown( t ) : t ); } );
		}
	};

	class [[=Operator_t { "Ramp Scalar Linear Simple" }, =Reads_t { CREATION_TIME, LIFE_DURATION }]] CRampLinearSimple : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "ramp field", "3", "intchoice particlefield_scalar" }]] ScalarField_t< FIELD_WRITE > m_Field;
		[[=Param_t { "ramp rate", "0" }]] float m_flRate;
		[[=Param_t { "start time", "0" }]] float m_flStart;
		[[=Param_t { "end time", "1" }]] float m_flEnd;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
				Climb( p, step, m_Field, m_flRate, true, m_flStart, m_flEnd, []( Float4 ) { return Float4( 1.0f ); } );
		}
	};

	class [[=Operator_t { "Normal Lock to Control Point" }, =Writes_t { NORMAL }, =Reads_t { CREATION_TIME }]] CNormalLock : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "control_point_number", "0" }]] ControlPoint_t m_ControlPoint;

		using State_t = Turn_t;

		void Run( auto particles, const CStep &step, State_t &state ) const
		{
			const Motion_t motion = step.Motion( m_ControlPoint, state );
			for ( auto p : particles )
				p[NORMAL] = Lerp( p[NORMAL], motion.Turn( p[NORMAL] ), ShareOfStep( p, step ) );
		}
	};

	class [[=Operator_t { "Normalize Vector" }]] CNormalizeVector : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "output field", "0", "intchoice particlefield_vector" }]] VectorField_t< FIELD_WRITE > m_Output;
		[[=Param_t { "scale factor", "1" }]] float m_flScale;

		void Run( auto particles, const CStep & ) const
		{
			for ( auto p : particles )
				p.Set( m_Output, p[m_Output].Normalized() * m_flScale );
		}
	};

	class [[=Operator_t { "Rotate Vector Random" }, =Reads_t { PARTICLE_ID }]] CRotateVectorRandom : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "output field", "21", "intchoice particlefield_vector" }]] VectorField_t< FIELD_WRITE > m_Output;
		[[=Param_t { "Rotation Axis Min", "0 0 1" }]] Vector m_vecAxisMin;
		[[=Param_t { "Rotation Axis Max", "0 0 1" }]] Vector m_vecAxisMax;
		[[=Param_t { "Rotation Rate Min", "180" }]] float m_flRateMin;
		[[=Param_t { "Rotation Rate Max", "180" }]] float m_flRateMax;
		[[=Param_t { "Normalize Ouput", "0" }]] float m_flNormalize;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4 flPick = p.Random( 0, 1 );
				const Float4x3 vecAxis = Lerp( m_vecAxisMin, m_vecAxisMax, flPick ).Normalized();
				const Float4 flRate = Lerp( Float4( m_flRateMin ), Float4( m_flRateMax ), flPick ) * k_flRadiansPerDegree;
				const Float4x3 vecTurned = RotateAbout( p[m_Output], vecAxis, flRate * ( step.m_flDt * step.m_flStrength ) );
				p.Set( m_Output, m_flNormalize != 0 ? vecTurned.Normalized() : vecTurned );
			}
		}
	};

	class [[=Operator_t { "Set Control Point Rotation" }, =BeforeEmitters_t {}]] CSetControlPointRotation : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Rotation Axis", "0 0 1" }]] Vector m_vecAxis;
		[[=Param_t { "Rotation Rate", "180" }]] float m_flRate;
		[[=Param_t { "Control Point", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "Local Space Control Point", "-1" }]] ControlPoint_t m_LocalSpace;

		void Run( auto, const CStep &step ) const
		{
			const Float4x3 vecAxis = step.FrameNow( m_LocalSpace ? m_LocalSpace : m_ControlPoint ).Rotate( m_vecAxis ).Normalized();
			const Frame4_t frame = step.FrameNow( m_ControlPoint );
			const auto Turned = [&]( const Float4x3 &v ) { return RotateAbout( v, vecAxis, DEG2RAD( m_flRate ) * step.m_flDt ).Normalized().Lane( 0 ); };
			step.TurnControlPoint( m_ControlPoint, Turned( frame.m_vecForward ), Turned( frame.m_vecRight ), Turned( frame.m_vecUp ) );
		}
	};

	class [[=Operator_t { "Set CP Orientation to CP Direction" }]] CSetControlPointToDirection : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "input control point", "0" }]] ControlPoint_t m_Input;
		[[=Param_t { "output control point", "0" }]] ControlPoint_t m_Output;

		void Run( auto, const CStep &step ) const { FaceControlPoint( step, m_Output, step.ControlPointOffset( m_Input ) ); }
	};

	class [[=Operator_t { "Stop Effect after Duration" }]] CStopEffect : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Duration at which to Stop", "1" }]] float m_flDuration;
		[[=Param_t { "Control Point to Scale Duration", "-1" }]] NumericControlPoint_t m_Scale;
		[[=Param_t { "Control Point Field X/Y/Z", "0" }, =Clamp_t { 0, 2 }]] int m_nScaleComponent;
		[[=Param_t { "Destroy All Particles Immediately", "0" }]] bool m_bRemoveParticles;
		[[=Param_t { "Play End Cap Effect", "1" }]] bool m_bPlayEndCap;

		struct State_t
		{
			bool m_bStopped = false;
		};

		void Run( auto, const CStep &step, State_t &state ) const
		{
			if ( !state.m_bStopped && step.m_flTime > m_flDuration * step.Component( m_Scale, m_nScaleComponent ) )
			{
				state.m_bStopped = true;
				step.StopEffect( m_bRemoveParticles, m_bPlayEndCap );
			}
		}
	};

	class [[=Operator_t { "Movement Lerp to Hitbox" }, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { CREATION_TIME, HITBOX_INDEX, HITBOX_RELATIVE_XYZ }]]
		CMovementLerpToHitbox : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "control point number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "lifetime lerp start", "0" }]] float m_flStart;
		[[=Param_t { "lifetime lerp end", "1" }]] float m_flEnd;

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Float4 flAge = AgeOf( p, step );
				const HitboxMotion_t motion = step.Hitboxes( m_ControlPoint, p[HITBOX_INDEX], p[HITBOX_RELATIVE_XYZ] );
				const Float4 flPull = Select( motion.m_Valid && flAge <= m_flEnd, Fraction( flAge, m_flStart, m_flEnd ) * step.m_flStrength, Float4( 0.0f ) );
				p[XYZ] = Lerp( p[XYZ], motion.m_vecTo, flPull );
				p[PREV_XYZ] = Lerp( p[PREV_XYZ], motion.m_vecTo, flPull );
			}
		}
	};

	class [[=Operator_t { "Movement Rotate Particle Around Axis" }, =Writes_t { XYZ, PREV_XYZ }]] CMovementRotateAroundAxis : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "Rotation Axis", "0 0 1" }]] Vector m_vecAxis;
		[[=Param_t { "Rotation Rate", "180" }]] float m_flRate;
		[[=Param_t { "Control Point", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "Use Local Space", "0" }]] bool m_bLocal;

		void Run( auto particles, const CStep &step ) const
		{
			const Frame4_t frame = step.FrameNow( m_ControlPoint );
			const Float4x3 vecAxis = ( m_bLocal ? frame.Rotate( m_vecAxis ) : m_vecAxis ).Normalized();
			const float flAngle = DEG2RAD( m_flRate ) * step.m_flDt * step.m_flStrength;
			for ( auto p : particles )
			{
				for ( Float4x3 *pPoint : { &p[XYZ], &p[PREV_XYZ] } )
					*pPoint = frame.m_vecOrigin + RotateAbout( *pPoint - frame.m_vecOrigin, vecAxis, flAngle );
			}
		}
	};

	class [[=Operator_t { "Remap Distance to Control Point to Vector" }, =Reads_t { XYZ }]] CRemapDistanceToVector : public CParticleOperatorInstance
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
				const Float4x3 vecValue = frame.Rotate( m_Output.At( m_Input.PartOf( flDistance ) ) );
				p.Set( m_Output.m_Field, Lerp( p[m_Output.m_Field], vecValue, step.m_flStrength ), Mask4( !m_bOnlyInside ) || m_Input.Has( flDistance ) );
			}
		}
	};

#ifdef SDK2013
	class [[=Operator_t { "Movement Follow CP" }, =Writes_t { XYZ, PREV_XYZ, RADIUS, LIFE_DURATION }, =Reads_t { CONTROL_POINT_INDEX }]]
		CMovementFollow : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "starting control point", "0" }]] ControlPoint_t m_First;
		[[=Param_t { "maximum end control point", "10" }]] ControlPoint_t m_Last;
		[[=Param_t { "catch up speed", "0" }]] float m_flCatchUp;
		[[=Param_t { "lerp to CP radius speed", "0" }, =Clamp_t { 0, FLT_MAX }]] float m_flRadiusSpeed;
		[[=Param_t { "update particle life time", "0" }]] bool m_bUpdateLife;

		uint64 GetReadControlPointMask() const override { return ControlPointsBetween( m_First, m_Last ); }

		void Run( auto particles, const CStep &step ) const
		{
			for ( auto p : particles )
			{
				const Int4 nTargets = std::simd::clamp( p[CONTROL_POINT_INDEX],
					Int4( m_First.m_nValue ), Int4( std::max( m_First.m_nValue, m_Last.m_nValue ) ) );
				const auto Of = [&]( auto pMember ) { return [&, pMember]( int i ) { return step.ControlPoint( ControlPoint_t { nTargets[i] } ).*pMember; }; };
				const Float4x3 vecVelocity( Of( &CParticleControlPoint::m_vVelocity ) );
				const Float4x3 vecAway = Float4x3( Of( &CParticleControlPoint::m_Position ) ) - p[XYZ];
				const Float4 flSpeed = vecVelocity.Length() + Select( Dot( vecVelocity, vecAway ) > 0.0f, Float4( m_flCatchUp ), Float4( 0.0f ) );
				p[PREV_XYZ] = p[XYZ];
				p[XYZ] += vecAway.Normalized() * std::simd::min( flSpeed * ( step.m_flDt * step.m_flStrength ), vecAway.Length() );

				const float flGrowth = m_flRadiusSpeed * step.m_flDt * step.m_flStrength;
				p[RADIUS] += std::simd::clamp( Float4( Of( &CParticleControlPoint::m_flRadius ) ) - p[RADIUS], Float4( -flGrowth ), Float4( flGrowth ) );
				if ( m_bUpdateLife )
					p[LIFE_DURATION] = Float4( Of( &CParticleControlPoint::m_flDuration ) );
			}
		}
	};
#endif

	class [[=Operator_t { "Movement Lock to Saved Position Along Path" }, =Writes_t { XYZ, PREV_XYZ }, =Reads_t { CREATION_TIME, HITBOX_RELATIVE_XYZ }]]
		CMovementLockToSavedPosition : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "bulge", "0" }]] float m_flBulge;
		Path_t< '1' > m_Path;
		[[=Param_t { "Use sequential CP pairs between start and end point", "0" }]] bool m_bPairs;

		// Control points can turn without moving, which also bends the path
		struct State_t
		{
			float m_flTime = -1;
			std::array< Curve_t, MAX_PARTICLE_CONTROL_POINTS > m_Curves;
		};

		uint64 GetReadControlPointMask() const override { return m_bPairs ? m_Path.MaskOfChain() : 0; }

		void Run( auto particles, const CStep &step, State_t &state ) const
		{
			const int nStart = m_Path.m_Start.m_nValue, nEnd = m_Path.m_End.m_nValue;
			const bool bChain = m_bPairs && nStart != nEnd;
			const int nDirection = nEnd >= nStart ? 1 : -1;
			const int nCurves = bChain ? std::abs( nEnd - nStart ) : 1;
			const auto CurveAt = [&]( int i, float flTime )
			{
				return step.Curve( bChain
					? m_Path.Between( nStart + i * nDirection, nStart + ( i + 1 ) * nDirection, m_flBulge )
					: m_Path.Whole( m_flBulge ), flTime );
			};

			const bool bRemembered = state.m_flTime >= step.m_flTime - 1.5f * step.m_flDt;
			std::array< std::pair< Curve_t, Curve_t >, MAX_PARTICLE_CONTROL_POINTS > moves;
			for ( int i = 0; i < nCurves; i++ )
			{
				moves[i] = { bRemembered ? state.m_Curves[i] : CurveAt( i, step.m_flTime - step.m_flDt ), CurveAt( i, step.m_flTime ) };
				state.m_Curves[i] = moves[i].second;
			}
			state.m_flTime = step.m_flTime;

			for ( auto p : particles )
			{
				const Float4x3 vecSaved = p[HITBOX_RELATIVE_XYZ];
				const auto PointOn = [&]( Curve_t std::pair< Curve_t, Curve_t >::*pWhen )
				{
					return Float4x3( [&]( int i )
					{
						const int nCurve = std::clamp( std::abs( vecSaved.y[i] - nStart ), 0.0f, nCurves - 1.0f );
						return ( moves[nCurve].*pWhen ).At( vecSaved.x[i] ).Lane( 0 );
					} );
				};
				p.Shift( ( PointOn( &std::pair< Curve_t, Curve_t >::second ) - PointOn( &std::pair< Curve_t, Curve_t >::first ) ) * ShareOfStep( p, step ) );
			}
		}
	};
}

void RegisterSimulationOperators( CParticleSystemMgr *pManager )
{
	RegisterOperators< CBuiltinOperator >( pManager, FUNCTION_OPERATOR, [] { return ^^operators; } );
}
