// tfi 2026
#include "shared.h"

#include "const.h"

#include <array>

namespace constraints
{
	using namespace attributes;

	constexpr float k_flTolerance = 0.01f;
	constexpr float k_flSearchDistance = 1000;
	constexpr ControlPoint_t k_Center { 0 };

	struct Plane_t
	{
		Vector m_vecRay;
		Vector m_vecNormal;
		float m_flDistance;
		bool m_bHit;
	};

	Plane_t FindPlane( const CStep &step, const Vector &vecFrom, const Vector &vecRay, int nCollisionGroup, unsigned int nMask )
	{
		const Trace_t trace = step.Trace( vecFrom, vecFrom + vecRay * k_flSearchDistance, nCollisionGroup, nMask );
		return { vecRay, trace.m_vecNormal, DotProduct( trace.m_vecNormal, trace.m_vecEnd ), trace.DidHit() && !trace.m_vecNormal.IsZero() };
	}

	// Planes found by tracing in 26 directions
	class CSurroundings
	{
	public:
		void Update( const CStep &step, const Vector &vecFrom, float flTolerance, int nCollisionGroup, unsigned int nMask )
		{
			if ( m_From && m_From->DistTo( vecFrom ) <= flTolerance )
				return;
			m_From = vecFrom;
			for ( int i = 0; i < std::ssize( m_Planes ); i++ )
			{
				const int nCell = i < 13 ? i : i + 1;
				m_Planes[i] = FindPlane( step, vecFrom, Vector( nCell / 9 - 1, nCell / 3 % 3 - 1, nCell % 3 - 1 ).Normalized(), nCollisionGroup, nMask );
			}
		}

		const std::array< Plane_t, 26 > &Planes() const { return m_Planes; }

		std::pair< const Plane_t *, float > Nearest( const Vector &vecPoint ) const
		{
			const auto DistanceFrom = [&]( const Plane_t &plane )
			{
				const Vector vecOffset = vecPoint - *m_From;
				return vecOffset.DistTo( plane.m_vecRay * std::max( DotProduct( vecOffset, plane.m_vecRay ), 0.0f ) );
			};
			const auto nearest = std::ranges::min_element( m_Planes, {}, DistanceFrom );
			return { &*nearest, DistanceFrom( *nearest ) };
		}

	private:
		std::optional< Vector > m_From;
		std::array< Plane_t, 26 > m_Planes;
	};

	void KeepInFront( const auto &p, const Vector &vecNormal, float flPlaneDistance )
	{
		const Float4 flMissing = Abs( p[RADIUS] ) + flPlaneDistance - Dot( p[XYZ], vecNormal );
		p.MoveTo( p[XYZ] + Float4x3( vecNormal ) * flMissing, flMissing > k_flTolerance );
	}

	void KeepDistance( const auto &p, const Float4x3 &vecCenter, float flMin, Float4 flMax )
	{
		const Float4x3 vecAway = p[XYZ] - vecCenter;
		const Float4 flDistance = vecAway.Length();
		const Float4 flWanted = std::simd::min( std::simd::max( flDistance, Float4( flMin ) ), flMax );
		const Float4x3 vecDirection = Select( flDistance > 0.0f, vecAway.Normalized(), Vector( 0, 0, 1 ) );
		p.MoveTo( vecCenter + vecDirection * flWanted, Abs( flWanted - flDistance ) > k_flTolerance );
	}

	class [[=Operator_t { "Constrain distance to control point" }, =Writes_t { XYZ }]] CConstrainDistance : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "minimum distance", "0" }]] float m_flMin;
		[[=Param_t { "maximum distance", "100" }]] float m_flMax;
		[[=Param_t { "control point number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "offset of center", "0 0 0" }]] Vector m_vecOffset;
		[[=Param_t { "global center point", "0" }]] bool m_bGlobal;

		void Run( auto particles, const CStep &step ) const
		{
			const Frame4_t frame = step.FrameNow( m_ControlPoint );
			const Float4x3 vecCenter = m_bGlobal ? m_vecOffset : frame.m_vecOrigin + frame.RightForwardUp( m_vecOffset );
			for ( auto p : particles )
				KeepDistance( p, vecCenter, m_flMin, m_flMax );
		}
	};

	class [[=Operator_t { "Prevent passing through a plane" }, =Writes_t { XYZ }, =Reads_t { RADIUS }]] CConstrainToPlane : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "control point number", "0" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "plane point", "0 0 0" }]] Vector m_vecPoint;
		[[=Param_t { "plane normal", "0 0 1" }]] Vector m_vecNormal;
		[[=Param_t { "global origin", "0" }]] bool m_bGlobalPoint;
		[[=Param_t { "global normal", "0" }]] bool m_bGlobalNormal;

		void Run( auto particles, const CStep &step ) const
		{
			const Frame4_t frame = step.FrameNow( m_ControlPoint );
			const Vector vecNormal = ( m_bGlobalNormal ? m_vecNormal : frame.RightForwardUp( m_vecNormal ) ).Normalized().Lane( 0 );
			const Vector vecPoint = m_bGlobalPoint ? m_vecPoint : ( frame.m_vecOrigin + frame.RightForwardUp( m_vecPoint ) ).Lane( 0 );
			if ( vecNormal.IsZero() )
				return;
			for ( auto p : particles )
				KeepInFront( p, vecNormal, DotProduct( vecNormal, vecPoint ) );
		}
	};

	class [[=Operator_t { "Prevent passing through static part of world" }, =Writes_t { XYZ }, =Reads_t { RADIUS }]] CConstrainToWorld : public CParticleOperatorInstance
	{
	public:
		using State_t = CSurroundings;

		uint64 GetReadControlPointMask() const override { return k_Center.Mask(); }

		void Run( auto particles, const CStep &step, State_t &state ) const
		{
			state.Update( step, step.ControlPoint( k_Center ).m_Position, 0, COLLISION_GROUP_NONE, MASK_SOLID_BRUSHONLY );
			for ( auto p : particles )
			{
				for ( const Plane_t &plane : state.Planes() )
				{
					if ( plane.m_bHit )
						KeepInFront( p, plane.m_vecNormal, plane.m_flDistance );
				}
			}
		}
	};

	class [[=Operator_t { "Collision via traces" }, =Writes_t { XYZ, PREV_XYZ, LIFE_DURATION }, =Reads_t { RADIUS }]] CCollisionViaTraces : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "collision mode", "0" }]] int m_nMode;
		[[=Param_t { "amount of bounce", "0" }]] float m_flBounce;
		[[=Param_t { "amount of slide", "0" }]] float m_flSlide;
		[[=Param_t { "radius scale", "1" }]] float m_flRadiusScale;
		[[=Param_t { "brush only", "0" }]] bool m_bBrushOnly;
		[[=Param_t { "collision group", "NONE" }]] CollisionGroup_t m_Group;
		[[=Param_t { "control point offset for fast collisions", "0 0 0" }]] Vector m_vecOffset;
		[[=Param_t { "control point movement distance tolerance", "5" }]] float m_flMoveTolerance;
		[[=Param_t { "kill particle on collision", "0" }]] bool m_bKill;
		[[=Param_t { "trace accuracy tolerance", "24" }]] float m_flAccuracy;

		enum Mode_t
		{
			TRACE_EVERY_PARTICLE,
			ALL_PLANES,
			FLOOR_ONLY,
			NEAREST_PLANE,
		};

		struct State_t
		{
			CSurroundings m_Surroundings;
			std::optional< Plane_t > m_Floor;
		};

		uint64 GetReadControlPointMask() const override { return k_Center.Mask(); }
		bool ChangesSpeed() const { return m_flBounce != 0 || m_flSlide != 0; }

		void Run( auto particles, const CStep &step, State_t &state ) const
		{
			const Vector vecFrom = step.ControlPoint( k_Center ).m_Position + m_vecOffset;
			if ( m_nMode == ALL_PLANES || m_nMode == NEAREST_PLANE )
				state.m_Surroundings.Update( step, vecFrom, m_flMoveTolerance, m_Group.m_nIndex, Mask() );
			if ( m_nMode == FLOOR_ONLY && !state.m_Floor )
				state.m_Floor = FindPlane( step, vecFrom, Vector( 0, 0, -1 ), m_Group.m_nIndex, Mask() );

			// really a distance per frame so this assumes 60 fps
			constexpr float k_flBounceSpeed = 60;
			for ( auto p : particles )
			{
				Hit4_t hit = FindHit( p, step, state );
				hit.m_flFraction = Select( p.Live(), hit.m_flFraction, Float4( 1.0f ) );
				const Mask4 collided = hit.m_flFraction < 1.0f;
				if ( std::simd::none_of( collided ) )
					continue;
				if ( m_bKill )
				{
					p[LIFE_DURATION] = Select( collided, Float4( 0.0f ), p[LIFE_DURATION] );
					continue;
				}
				const Float4x3 vecStep = p[XYZ] - p[PREV_XYZ];
				const Float4x3 vecInto = hit.m_vecNormal * Dot( vecStep, hit.m_vecNormal );
				// ignores how hard it hit, effects rely on it
				const Float4x3 vecNewStep = ( vecStep - vecInto * 2.0f ).Normalized() * ( m_flBounce * k_flBounceSpeed * step.m_flDt )
					+ ( vecStep - vecInto ) * m_flSlide;
				constexpr float k_flOffSurface = 1 / 32.0f;
				const Float4x3 vecContact = p[PREV_XYZ] + vecStep * hit.m_flFraction + hit.m_vecNormal * k_flOffSurface;
				p.MoveTo( vecContact + vecNewStep * ( 1.0f - hit.m_flFraction ), collided );
				if ( ChangesSpeed() )
					p[PREV_XYZ] = Select( collided, p[XYZ] - vecNewStep, p[PREV_XYZ] );
			}
		}

	private:
		struct Hit4_t
		{
			Float4 m_flFraction = 1.0f;
			Float4x3 m_vecNormal = Vector( 0, 0, 0 );
		};

		unsigned int Mask() const { return m_bBrushOnly ? MASK_SOLID_BRUSHONLY : MASK_SOLID; }

		Float4x3 Sweep( const auto &p ) const
		{
			const Float4x3 vecStep = p[XYZ] - p[PREV_XYZ];
			return vecStep + vecStep.Normalized() * ( Abs( p[RADIUS] ) * m_flRadiusScale );
		}

		Hit4_t FindHit( const auto &p, const CStep &step, const State_t &state ) const
		{
			switch ( m_nMode )
			{
			case ALL_PLANES: return HitOnPlanes( p, state.m_Surroundings.Planes() );
			case FLOOR_ONLY: return HitOnPlanes( p, std::span( &*state.m_Floor, 1 ) );
			case NEAREST_PLANE: return HitOnNearest( p, step, state.m_Surroundings );
			default: return HitByTrace( p, step, p.Live() );
			}
		}

		Hit4_t HitOnPlanes( const auto &p, std::span< const Plane_t > planes ) const
		{
			Hit4_t hit;
			const Float4x3 vecSweep = Sweep( p );
			for ( const Plane_t &plane : planes )
			{
				if ( !plane.m_bHit )
					continue;
				const Float4 flBefore = Dot( p[PREV_XYZ], plane.m_vecNormal ) - plane.m_flDistance;
				const Float4 flAfter = flBefore + Dot( vecSweep, plane.m_vecNormal );
				const Float4 flFraction = Select( flBefore >= 0.0f && flAfter < 0.0f, flBefore / ( flBefore - flAfter ), Float4( 1.0f ) );
				hit.m_vecNormal = Select( flFraction < hit.m_flFraction, plane.m_vecNormal, hit.m_vecNormal );
				hit.m_flFraction = std::simd::min( flFraction, hit.m_flFraction );
			}
			return hit;
		}

		Hit4_t HitByTrace( const auto &p, const CStep &step, Mask4 wanted ) const
		{
			Hit4_t hit;
			const Float4x3 vecSweep = Sweep( p );
			std::array< float, 4 > fractions { 1, 1, 1, 1 };
			hit.m_vecNormal = Float4x3( [&]( int i )
			{
				if ( !wanted[i] )
					return Vector( 0, 0, 0 );
				const Trace_t trace = step.Trace( p[PREV_XYZ].Lane( i ), ( p[PREV_XYZ] + vecSweep ).Lane( i ), m_Group.m_nIndex, Mask() );
				if ( !trace.m_vecNormal.IsZero() )
					fractions[i] = trace.m_flFraction;
				return trace.m_vecNormal;
			} );
			hit.m_flFraction = Float4( fractions );
			return hit;
		}

		Hit4_t HitOnNearest( const auto &p, const CStep &step, const CSurroundings &surroundings ) const
		{
			std::array< Plane_t, 4 > nearest;
			const Mask4 live = p.Live();
			const Mask4 known( [&]( int i )
			{
				const auto [pPlane, flDistance] = surroundings.Nearest( p[PREV_XYZ].Lane( i ) );
				nearest[i] = *pPlane;
				return flDistance <= m_flAccuracy;
			} );
			Hit4_t hit = HitByTrace( p, step, live && !known );
			for ( int i = 0; i < 4; i++ )
			{
				const Mask4 lane( [&]( int j ) { return i == j && known[j]; } );
				const Hit4_t onPlane = HitOnPlanes( p, std::span( &nearest[i], 1 ) );
				hit = { Select( lane, onPlane.m_flFraction, hit.m_flFraction ), Select( lane, onPlane.m_vecNormal, hit.m_vecNormal ) };
			}
			return hit;
		}
	};

	class [[=Operator_t { "Constrain distance to path between two control points" }, =Writes_t { XYZ }, =Reads_t { CREATION_TIME }]]
		CConstrainToPath : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "minimum distance", "0" }]] float m_flMin;
		[[=Param_t { "maximum distance", "100" }]] float m_flMax;
		[[=Param_t { "maximum distance middle", "-1" }]] float m_flMaxMiddle;
		[[=Param_t { "maximum distance end", "-1" }]] float m_flMaxEnd;
		[[=Param_t { "travel time", "10" }]] float m_flTravelTime;
		[[=Param_t { "random bulge", "0" }]] float m_flBulge;
		Path_t<> m_Path;

		void Run( auto particles, const CStep &step ) const
		{
			const Curve_t curve = step.CurveNow( m_Path.Whole( m_flBulge ) );
			const Float4 flStart = m_flMax, flMiddle = m_flMaxMiddle >= 0 ? m_flMaxMiddle : m_flMax, flEnd = m_flMaxEnd >= 0 ? Float4( m_flMaxEnd ) : flMiddle;
			for ( auto p : particles )
			{
				const Float4 t = Fraction( AgeOf( p, step ), 0.0f, m_flTravelTime );
				KeepDistance( p, curve.At( t ), m_flMin, Lerp( Lerp( flStart, flMiddle, t ), Lerp( flMiddle, flEnd, t ), t ) );
			}
		}
	};

	class [[=Operator_t { "Constrain particles to a box" }, =Writes_t { XYZ }]] CConstrainToBox : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "min coords", "0 0 0" }]] Vector m_vecMin;
		[[=Param_t { "max coords", "0 0 0" }]] Vector m_vecMax;

		void Run( auto particles, const CStep & ) const
		{
			for ( auto p : particles )
			{
				const Float4x3 vecInside = ForEachAxis(
					[]( Float4 fl, Float4 flMin, Float4 flMax ) { return std::simd::min( std::simd::max( fl, flMin ), flMax ); },
					p[XYZ], Float4x3( m_vecMin ), Float4x3( m_vecMax ) );
				p.MoveTo( vecInside, ( vecInside - p[XYZ] ).Length() > 0.0f );
			}
		}
	};
}

void RegisterConstraints( CParticleSystemMgr *pManager )
{
	RegisterOperators< CBuiltinConstraint, ^^constraints >( pManager, FUNCTION_CONSTRAINT );
}
