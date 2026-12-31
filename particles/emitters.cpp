// tfi 2026
#include "shared.h"

namespace emitters
{
	Emission_t Window( const CStep &step, const EmitterState_t &state, float flStart, float flEnd )
	{
		return { 0, std::max( step.m_flTime - step.m_flDt, state.m_flRestartedAt + flStart ), std::min( step.m_flTime, state.m_flRestartedAt + flEnd ) };
	}

	// Saves the remainder for the next step
	Emission_t Flow( Emission_t window, float flRate, float &flOwed )
	{
		if ( window.m_flFrom >= window.m_flTo )
			return {};
		flOwed += std::max( flRate, 0.0f ) * ( window.m_flTo - window.m_flFrom );
		flOwed = std::isfinite( flOwed ) ? flOwed : 0;
		window.m_flCount = std::floor( flOwed );
		flOwed -= window.m_flCount;
		return window;
	}

	float EndOf( float flStart, float flDuration )
	{
		return flDuration > 0 ? flStart + flDuration : std::numeric_limits< float >::infinity();
	}

	// "used" means the highest number, why, effects rely on it being at least 1
	int UsedControlPoints( const CStep &step )
	{
		return std::max( step.HighestControlPoint(), 1 );
	}

	class [[=Operator_t { "emit_continuously" }]] CEmitContinuously : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "emission_start_time", "0" }]] float m_flStartTime;
		[[=Param_t { "emission_rate", "100" }, =Clamp_t { 0, FLT_MAX }]] float m_flRate;
		[[=Param_t { "emission_duration", "0" }]] float m_flDuration;
		[[=Param_t { "scale emission to used control points", "0.0" }]] float m_flScalePerControlPoint;
		[[=Param_t { "use parent particles for emission scaling", "0" }]] bool m_bScaleByParentParticles;
		[[=Param_t { "emission count scale control point", "-1" }]] NumericControlPoint_t m_Scale;
		[[=Param_t { "emission count scale control point field", "0" }, =Clamp_t { 0, 2 }]] int m_nScaleComponent;
		[[=Param_t { "emit particles for killed parent particles", "0" }]] bool m_bEmitForKilledParents;

		struct State_t : EmitterState_t
		{
			float m_flOwed = 0;
		};

		bool ShouldRun( bool bApplyingParentKillList ) const override { return bApplyingParentKillList == m_bEmitForKilledParents; }
		float EndTime() const { return m_bEmitForKilledParents ? 0 : EndOf( m_flStartTime, m_flDuration ); }

		Emission_t Run( const CStep &step, State_t &state ) const
		{
			if ( m_bEmitForKilledParents )
				return { float( step.KilledParentParticleCount() ), step.m_flTime, step.m_flTime };

			float flRate = m_flRate * step.m_flStrength * step.Component( m_Scale, m_nScaleComponent );
			if ( m_flScalePerControlPoint != 0 )
				flRate *= m_flScalePerControlPoint * ( m_bScaleByParentParticles ? step.ParentParticleCount( 1 ) : UsedControlPoints( step ) );
			return Flow( Window( step, state, m_flStartTime, EndTime() ), flRate, state.m_flOwed );
		}
	};

	class [[=Operator_t { "emit_instantaneously" }]] CEmitInstantaneously : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "emission_start_time", "0" }]] float m_flStartTime;
		[[=Param_t { "num_to_emit_minimum", "-1" }]] int m_nMin;
		[[=Param_t { "num_to_emit", "100" }]] int m_nMax;
		[[=Param_t { "maximum emission per frame", "-1" }]] int m_nMaxPerStep;
		[[=Param_t { "emission count scale control point", "-1" }]] NumericControlPoint_t m_Scale;
		[[=Param_t { "emission count scale control point field", "0" }, =Clamp_t { 0, 2 }]] int m_nScaleComponent;
		[[=Param_t { "control point with snapshot data", "-1" }]] int m_nSnapshot;

		struct State_t : EmitterState_t
		{
			std::optional< float > m_Left;
		};

		static constexpr float EndTime() { return FLT_MAX; }

		Emission_t Run( const CStep &step, State_t &state ) const
		{
			constexpr float k_flTooLate = 2;
			const float flDue = state.m_flRestartedAt + m_flStartTime;
			if ( state.m_bDone || step.m_flTime < flDue )
				return {};
			if ( !state.m_Left )
			{
				const int nCount = m_nMin >= 0 ? step.RandomInt( std::min( m_nMin, m_nMax ), std::max( m_nMin, m_nMax ) ) : m_nMax;
				const bool bTooLate = step.m_flTime - step.m_flDt > flDue + k_flTooLate;
				state.m_Left = bTooLate ? 0 : std::floor( nCount * step.Component( m_Scale, m_nScaleComponent ) );
			}
			const float flCount = m_nMaxPerStep >= 0 ? std::min( *state.m_Left, float( m_nMaxPerStep ) ) : *state.m_Left;
			*state.m_Left -= flCount;
			state.m_bDone = *state.m_Left <= 0;
			// uses the start time even if it's late, effects rely on it
			return { flCount, flDue, flDue };
		}
	};

	class [[=Operator_t { "emit noise" }]] CEmitNoise : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "emission_start_time", "0" }]] float m_flStartTime;
		[[=Param_t { "emission_duration", "0" }]] float m_flDuration;
		[[=Param_t { "scale emission to used control points", "0.0" }]] float m_flScalePerControlPoint;
		[[=Param_t { "time noise coordinate scale", "0.1" }]] float m_flTimeScale;
		[[=Param_t { "time coordinate offset", "0" }]] float m_flTimeOffset;
		[[=Param_t { "absolute value", "0" }]] bool m_bAbsolute;
		[[=Param_t { "invert absolute value", "0" }]] bool m_bInvert;
		[[=Param_t { "emission minimum", "0" }]] float m_flMin;
		[[=Param_t { "emission maximum", "100" }]] float m_flMax;
		[[=Param_t { "world time noise coordinate scale", "0" }]] float m_flWorldTimeScale;

		struct State_t : EmitterState_t
		{
			float m_flOwed = 1;
		};

		float EndTime() const { return EndOf( m_flStartTime, m_flDuration ); }

		Emission_t Run( const CStep &step, State_t &state ) const
		{
			const float flWorldTime = m_flWorldTimeScale != 0 ? float( Plat_FloatTime() * m_flWorldTimeScale ) : 0;
			const float flWhere = ( step.m_flTime + m_flTimeOffset ) * m_flTimeScale + flWorldTime;
			const float flPart = NoiseFraction( Noise( Vector( flWhere, flWhere, flWhere ) ), m_bAbsolute, m_bInvert )[0];
			const float flPerControlPoint = m_flScalePerControlPoint != 0 ? m_flScalePerControlPoint * UsedControlPoints( step ) : 1;
			return Flow( Window( step, state, m_flStartTime, EndTime() ),
				std::lerp( m_flMin, m_flMax, flPart ) * flPerControlPoint * step.m_flStrength, state.m_flOwed );
		}
	};

	class [[=Operator_t { "emit to maintain count" }]] CEmitToMaintainCount : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "emission start time", "0" }]] float m_flStartTime;
		[[=Param_t { "count to maintain", "100" }]] int m_nCount;
		[[=Param_t { "maintain count scale control point", "-1" }]] NumericControlPoint_t m_Scale;
		[[=Param_t { "maintain count scale control point field", "0" }, =Clamp_t { 0, 2 }]] int m_nScaleComponent;
		[[=Param_t { "control point with snapshot data", "-1" }]] int m_nSnapshot;

		using State_t = EmitterState_t;

		static constexpr float EndTime() { return std::numeric_limits< float >::infinity(); }

		Emission_t Run( const CStep &step, State_t &state ) const
		{
			Emission_t window = Window( step, state, m_flStartTime, EndTime() );
			window.m_flCount = window.m_flFrom < window.m_flTo
				? std::floor( m_nCount * step.Component( m_Scale, m_nScaleComponent ) ) - step.ParticleCount()
				: 0;
			return window;
		}
	};
}

void RegisterEmitters( CParticleSystemMgr *pManager )
{
	RegisterOperators< CBuiltinEmitter >( pManager, FUNCTION_EMITTER, [] { return ^^emitters; } );
}
