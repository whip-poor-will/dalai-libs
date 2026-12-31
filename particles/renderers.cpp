// tfi 2026
#include "render.h"
#include "shared.h"

#include "bitmap/psheet.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialvar.h"
#include "materialsystem/imesh.h"

namespace renderers
{
	using namespace attributes;
	using attributes::YAW;

	using Plain_t = ParticleFullRenderData_Scalar_View;
	using WithGlow_t = ParticleRenderDataWithOutlineInformation_Scalar_View;
	using WithNormal_t = ParticleRenderDataWithNormal_Scalar_View;

	struct VisibilityState_t
	{
		int m_nPixelQuery = 0;
	};

	constexpr SheetSequenceSample_t WholeTexture()
	{
		constexpr SequenceSampleTextureCoords_t k_All { 0, 0, 1, 1, 0, 0, 1, 1 };
		return { { k_All, k_All }, 0 };
	}

	class CAnimation
	{
	public:
		CAnimation( CParticleCollection *pParticles, float flRate, bool bFitLife = false, bool bFramesPerSecond = false )
			: m_pParticles( pParticles ), m_flRate( flRate ), m_bFitLife( bFitLife ), m_bFramesPerSecond( bFramesPerSecond ) {}

		SheetSequenceSample_t At( float flAge, int nParticle, int nSequence ) const
		{
			CSheet *pSheet = m_pParticles->m_Sheet.GetObject();
			if ( !pSheet || pSheet->m_SheetInfo.IsEmpty() )
				return WholeTexture();
			float flPasses = flAge * m_flRate;
			if ( m_bFitLife )
			{
				const float flLife = DrawnOne( m_pParticles, nParticle, LIFE_DURATION );
				flPasses = flLife > 0 ? std::min( flAge / flLife, 0.999f ) : 0;
			}
			else if ( m_bFramesPerSecond )
			{
				const float flFrames = pSheet->m_SheetInfo[pSheet->m_SheetInfo.IsValidIndex( nSequence ) ? nSequence : 0].m_flFrameSpan;
				flPasses = flFrames > 0 ? flPasses / flFrames : 0;
			}
			return *pSheet->GetSampleForSequence( flPasses, SEQUENCE_SAMPLE_COUNT, nSequence, false );
		}

	private:
		CParticleCollection *m_pParticles;
		float m_flRate;
		bool m_bFitLife, m_bFramesPerSecond;
	};

	struct Tint_t
	{
		uint8 m_nRed, m_nGreen, m_nBlue, m_nAlpha;
	};

	Tint_t TintOf( const auto &view, const Vector4D &vecModulation )
	{
		const auto Scaled = []( uint8 n, float fl ) { return uint8( std::clamp( n * fl, 0.0f, 255.0f ) + 0.5f ); };
		return { Scaled( view.m_nRed, vecModulation.x ), Scaled( view.m_nGreen, vecModulation.y ),
			Scaled( view.m_nBlue, vecModulation.z ), Scaled( view.m_nAlpha, vecModulation.w ) };
	}

	int IntVar( IMaterial *pMaterial, const char *pszName )
	{
		IMaterialVar *pVar = FindVar( pMaterial, pszName );
		return pVar ? pVar->GetIntValue() : 0;
	}

	// Without $splinetype the shader draws everything at the world origin
	bool LacksSplines( IMaterial *pMaterial )
	{
		return pMaterial->IsSpriteCard() && !IntVar( pMaterial, "$splinetype" );
	}

	Vector WorldPosition( const auto &view ) { return Vector( view.m_flX, view.m_flY, view.m_flZ ); }

	void DrawInBatches( IMatRenderContext *pRenderContext, IMaterial *pMaterial, int nThings, int nVerticesEach, int nIndicesEach, auto write )
	{
		pRenderContext->Bind( pMaterial );
		const int nMaxThings = std::min( pRenderContext->GetMaxVerticesToRender( pMaterial ) / nVerticesEach,
			pRenderContext->GetMaxIndicesToRender() / nIndicesEach );
		for ( int nFirst = 0; nMaxThings > 0 && nFirst < nThings; nFirst += nMaxThings )
		{
			const int nCount = std::min( nMaxThings, nThings - nFirst );
			IMesh *pMesh = pRenderContext->GetDynamicMesh( true );
			CMeshBuilder meshBuilder;
			meshBuilder.Begin( pMesh, MATERIAL_TRIANGLES, nCount * nVerticesEach, nCount * nIndicesEach );
			for ( int i = 0; i < nCount; i++ )
				write( meshBuilder, nFirst + i, i * nVerticesEach );
			meshBuilder.End();
			pMesh->Draw();
#ifdef SDK2013
			g_pParticleSystemMgr->TallyParticlesRendered( nCount * nVerticesEach, nCount * nIndicesEach );
#endif
		}
	}

	void AddQuadIndices( CMeshBuilder &meshBuilder, int nVertexOffset )
	{
		for ( const int nCorner : { 0, 1, 2, 0, 2, 3 } )
			meshBuilder.FastIndex( nVertexOffset + nCorner );
	}

	constexpr std::pair< float, float > k_Corners[] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };

	void AddPlainVertex( CMeshBuilder &meshBuilder, const Vector &vecPosition, const Tint_t &tint, float flU, float flV )
	{
		meshBuilder.Position3fv( vecPosition.Base() );
		meshBuilder.Color4ub( tint.m_nRed, tint.m_nGreen, tint.m_nBlue, tint.m_nAlpha );
		meshBuilder.TexCoord2f( 0, flU, flV );
		meshBuilder.AdvanceVertex();
	}

	void AddPlainQuad( CMeshBuilder &meshBuilder, int nVertexOffset, const Vector &vecCenter,
		const Vector &vecRight, const Vector &vecUp,
		const Tint_t &tint, const SequenceSampleTextureCoords_t &texture, bool bMirrored = false )
	{
		for ( auto [x, y] : k_Corners )
		{
			// Mirroring flips the winding order
			if ( bMirrored )
				std::swap( x, y );
			AddPlainVertex( meshBuilder, vecCenter + vecRight * ( 2 * x - 1 ) + vecUp * ( 1 - 2 * y ), tint,
				std::lerp( texture.m_fLeft_U0, texture.m_fRight_U0, x ), std::lerp( texture.m_fTop_V0, texture.m_fBottom_V0, y ) );
		}
		AddQuadIndices( meshBuilder, nVertexOffset );
	}

	class [[=Operator_t { "render_animated_sprites" }, =Reads_t { XYZ, RADIUS, ROTATION, YAW, TINT_RGB, ALPHA, ALPHA2, CREATION_TIME, LIFE_DURATION, SEQUENCE_NUMBER, SEQUENCE_NUMBER1, NORMAL, GLOW_RGB, GLOW_ALPHA }]]
		CRenderSprites : public CParticleRenderOperatorInstance
	{
	public:
		[[=Param_t { "animation rate", ".1" }]] float m_flRate;
		[[=Param_t { "animation_fit_lifetime", "0" }]] bool m_bFitLife;
		[[=Param_t { "orientation_type", "0" }, =Clamp_t { 0, 3 }]] int m_nOrientation;
		[[=Param_t { "orientation control point", "-1" }]] ControlPoint_t m_ControlPoint;
		[[=Param_t { "second sequence animation rate", "0" }]] float m_flSecondRate;
		[[=Param_t { "use animation rate as FPS", "0" }]] bool m_bFramesPerSecond;

		enum Orientation_t
		{
			FACE_CAMERA,
			UPRIGHT,
			ON_PLANE,
			ALONG_NORMAL,
		};

		using State_t = VisibilityState_t;

		bool IsBatchable() const override { return m_nOrientation == FACE_CAMERA && VisibilityInputs.m_nCPin < 0; }

		void Render( IMatRenderContext *pRenderContext, CParticleCollection *pParticles, const Vector4D &vecModulation, void *pContext ) const override
		{
			IMaterial *pMaterial = pParticles->m_pDef->GetMaterial();
			const CParticleVisibilityData visibility = FindVisibility( VisibilityInputs, &static_cast< State_t * >( pContext )->m_nPixelQuery,
				pParticles, pRenderContext );
			if ( !pMaterial->IsSpriteCard() )
				return DrawPlain( pRenderContext, pMaterial, pParticles, vecModulation, visibility );
			PrepareMaterial( pMaterial, pParticles );
			if ( m_nOrientation == ALONG_NORMAL )
				DrawCards< WithNormal_t >( pRenderContext, pMaterial, pParticles, vecModulation, visibility );
			else if ( IntVar( pMaterial, "$perparticleoutline" ) )
				DrawCards< WithGlow_t >( pRenderContext, pMaterial, pParticles, vecModulation, visibility );
			else
				DrawCards< Plain_t >( pRenderContext, pMaterial, pParticles, vecModulation, visibility );
		}

		int GetParticlesToRender( CParticleCollection *pParticles, void *, int nFirst, int nFreeVertices, int nFreeIndices,
			int *pVertices, int *pIndices ) const override
		{
			const int nCount = std::max( std::min( { pParticles->m_nActiveParticles - nFirst, nFreeVertices / 4, nFreeIndices / 6 } ), 0 );
			*pVertices = 4 * nCount;
			*pIndices = 6 * nCount;
			return nCount;
		}

		void RenderUnsorted( CParticleCollection *pParticles, void *, IMatRenderContext *pRenderContext,
			CMeshBuilder &meshBuilder, int nVertexOffset, int nFirst, int nCount ) const override
		{
			IMaterial *pMaterial = pParticles->m_pDef->GetMaterial();
			const Vector4D &vecModulation = pParticles->m_pDef->m_vecMaterialModulation;
			if ( pMaterial->IsSpriteCard() )
			{
				const CCardWriter writer( *this, pMaterial, pParticles, CameraOf( pRenderContext ), vecModulation );
				for ( const auto &entry : DrawList< Plain_t >( pParticles, pRenderContext, false, nullptr ).subspan( nFirst, nCount ) )
					writer.Add( meshBuilder, entry, std::exchange( nVertexOffset, nVertexOffset + 4 ) );
				return;
			}
			const CPlainWriter writer( *this, pParticles, pRenderContext, vecModulation );
			for ( const auto &entry : DrawList< Plain_t >( pParticles, pRenderContext, false, nullptr ).subspan( nFirst, nCount ) )
				writer.Add( meshBuilder, entry, std::exchange( nVertexOffset, nVertexOffset + 4 ) );
		}

	private:
		static Vector CameraOf( IMatRenderContext *pRenderContext )
		{
			Vector vecCamera;
			pRenderContext->GetWorldSpaceCameraPosition( &vecCamera );
			return vecCamera;
		}

		// fit lifetime only works on plain sprites that face the camera
		CAnimation Animation( CParticleCollection *pParticles, bool bCard ) const
		{
			const bool bFacing = m_nOrientation == FACE_CAMERA;
			return CAnimation( pParticles, m_flRate, m_bFitLife && !bCard && bFacing, m_bFramesPerSecond && ( bCard || bFacing ) );
		}

		Vector Biased( const Vector &vecPosition, const Vector &vecCamera ) const
		{
#ifdef SDK2013
			if ( VisibilityInputs.m_flCameraBias != 0 )
				return vecPosition + ( vecCamera - vecPosition ).Normalized() * VisibilityInputs.m_flCameraBias;
#endif
			return vecPosition;
		}

		void PrepareMaterial( IMaterial *pMaterial, CParticleCollection *pParticles ) const
		{
			if ( IMaterialVar *pVar = FindVar( pMaterial, "$orientation" ) )
				pVar->SetIntValue( m_nOrientation );
			if ( m_nOrientation != ON_PLANE )
				return;
			VMatrix matrix;
			matrix.Identity();
			if ( m_ControlPoint )
			{
				pParticles->GetControlPointTransformAtCurrentTime( m_ControlPoint.m_nValue, &matrix );
				matrix.SetTranslation( Vector( 0, 0, 0 ) );
			}
			if ( IMaterialVar *pVar = FindVar( pMaterial, "$orientationMatrix" ) )
				pVar->SetMatrixValue( matrix );
		}

		// The shader makes the quad so every corner gets the same data
		class CCardWriter
		{
		public:
			CCardWriter( const CRenderSprites &op, IMaterial *pMaterial, CParticleCollection *pParticles,
				const Vector &vecCamera, const Vector4D &vecModulation )
				: m_Op( op ), m_First( op.Animation( pParticles, true ) ),
				m_Second( pParticles, op.m_flSecondRate, false, op.m_bFramesPerSecond ),
				m_vecCamera( vecCamera ), m_vecModulation( vecModulation ),
				m_bTwoSequences( IntVar( pMaterial, "$dualsequence" ) ) {}

			template < class View_t >
			void Add( CMeshBuilder &meshBuilder, const Drawn_t< View_t > &entry, int nVertexOffset ) const
			{
				const View_t &view = *entry.m_pView;
				const Vector vecPosition = m_Op.Biased( WorldPosition( view ), m_vecCamera );
				const Tint_t tint = TintOf( view, m_vecModulation );
				const SheetSequenceSample_t first = m_First.At( view.m_flAnimationTimeValue, entry.m_nParticle, view.m_nSequenceID );
				const SheetSequenceSample_t second = m_bTwoSequences
					? m_Second.At( view.m_flAnimationTimeValue, entry.m_nParticle, view.m_nSequenceID1 )
					: first;
				const auto &[image0, image1] = first.m_TextureCoordData;
				const SequenceSampleTextureCoords_t &other = second.m_TextureCoordData[0];
				for ( const auto &[x, y] : k_Corners )
				{
					meshBuilder.Position3fv( vecPosition.Base() );
					meshBuilder.Color4ub( tint.m_nRed, tint.m_nGreen, tint.m_nBlue, tint.m_nAlpha );
					meshBuilder.TexCoord4f( 0, image0.m_fLeft_U0, image0.m_fTop_V0, image0.m_fRight_U0, image0.m_fBottom_V0 );
					meshBuilder.TexCoord4f( 1, image0.m_fLeft_U1, image0.m_fTop_V1, image0.m_fRight_U1, image0.m_fBottom_V1 );
					meshBuilder.TexCoord4f( 2, first.m_fBlendFactor, view.m_flRotation, view.m_flRadius, view.m_flYaw );
					meshBuilder.TexCoord2f( 3, x, y );
					meshBuilder.TexCoord4f( 4, image1.m_fLeft_U0, image1.m_fTop_V0, image1.m_fRight_U0, image1.m_fBottom_V0 );
					if constexpr ( std::is_same_v< View_t, WithNormal_t > )
						meshBuilder.TexCoord4f( 5, view.NormalX(), view.NormalY(), view.NormalZ(), 0 );
					else if constexpr ( std::is_same_v< View_t, WithGlow_t > )
						meshBuilder.TexCoord4f( 5, view.Red2(), view.Green2(), view.Blue2(), view.Alpha2() );
					else if ( m_bTwoSequences )
					{
						meshBuilder.TexCoord4f( 5, other.m_fLeft_U0, other.m_fTop_V0, other.m_fRight_U0, other.m_fBottom_V0 );
						meshBuilder.TexCoord4f( 6, other.m_fLeft_U1, other.m_fTop_V1, other.m_fRight_U1, other.m_fBottom_V1 );
						meshBuilder.TexCoord4f( 7, second.m_fBlendFactor, 0, 0, 0 );
					}
					meshBuilder.AdvanceVertex();
				}
				AddQuadIndices( meshBuilder, nVertexOffset );
			}

		private:
			const CRenderSprites &m_Op;
			CAnimation m_First, m_Second;
			Vector m_vecCamera;
			Vector4D m_vecModulation;
			bool m_bTwoSequences;
		};

		class CPlainWriter
		{
		public:
			CPlainWriter( const CRenderSprites &op, CParticleCollection *pParticles, IMatRenderContext *pRenderContext, const Vector4D &vecModulation )
				: m_Op( op ), m_Animation( op.Animation( pParticles, false ) ), m_vecCamera( CameraOf( pRenderContext ) ), m_vecModulation( vecModulation ),
				m_bFlat( op.m_nOrientation == ON_PLANE || op.m_nOrientation == ALONG_NORMAL )
			{
				Vector vecForward;
				pRenderContext->GetWorldSpaceCameraVectors( &vecForward, &m_vecRight, &m_vecUp );
				// mirrored when seen from above, don't ask
				if ( m_bFlat )
				{
					const CParticleControlPoint *pPoint = op.m_ControlPoint ? &pParticles->ControlPoint( op.m_ControlPoint.m_nValue ) : nullptr;
					m_vecRight = pPoint ? pPoint->m_ForwardVector : Vector( 1, 0, 0 );
					m_vecUp = pPoint ? pPoint->m_RightVector : Vector( 0, -1, 0 );
				}
			}

			bool IsWanted( const Plain_t &view ) const
			{
				return view.m_nAlpha && !( m_Op.m_nOrientation != FACE_CAMERA && WorldPosition( view ).DistTo( m_vecCamera ) < view.m_flRadius / 2 );
			}

			void Add( CMeshBuilder &meshBuilder, const Drawn_t< Plain_t > &entry, int nVertexOffset ) const
			{
				const Plain_t &view = *entry.m_pView;
				const Vector vecPosition = m_Op.Biased( WorldPosition( view ), m_vecCamera );
				Vector vecRight = m_vecRight, vecUp = m_vecUp;
				if ( m_Op.m_nOrientation == UPRIGHT )
				{
					vecUp.Init( 0, 0, 1 );
					vecRight = CrossProduct( vecPosition - m_vecCamera, vecUp ).Normalized();
				}
				else if ( m_Op.m_nOrientation == ALONG_NORMAL )
					vecRight = RotateAbout( vecRight, vecUp, view.m_flYaw ).Lane( 0 );
				const float flSin = std::sin( view.m_flRotation ) * view.m_flRadius, flCos = std::cos( view.m_flRotation ) * view.m_flRadius;
				AddPlainQuad( meshBuilder, nVertexOffset, vecPosition, vecRight * flCos + vecUp * flSin, vecUp * flCos - vecRight * flSin,
					TintOf( view, m_vecModulation ),
					m_Animation.At( view.m_flAnimationTimeValue, entry.m_nParticle, view.m_nSequenceID ).m_TextureCoordData[0], m_bFlat );
			}

		private:
			const CRenderSprites &m_Op;
			CAnimation m_Animation;
			Vector m_vecCamera, m_vecRight, m_vecUp;
			Vector4D m_vecModulation;
			bool m_bFlat;
		};

		template < class View_t >
		void DrawCards( IMatRenderContext *pRenderContext, IMaterial *pMaterial, CParticleCollection *pParticles,
			const Vector4D &vecModulation, const CParticleVisibilityData &visibility ) const
		{
			const CCardWriter writer( *this, pMaterial, pParticles, CameraOf( pRenderContext ), vecModulation );
			const auto visible = FarToNear( DrawList< View_t >( pParticles, pRenderContext, true, &visibility ),
				[]( const View_t &view ) { return view.m_nAlpha != 0; } );
			DrawInBatches( pRenderContext, pMaterial, visible.size(), 4, 6, [&]( CMeshBuilder &meshBuilder, int i, int nVertexOffset )
			{
				writer.Add( meshBuilder, visible[i], nVertexOffset );
			} );
		}

		void DrawPlain( IMatRenderContext *pRenderContext, IMaterial *pMaterial, CParticleCollection *pParticles,
			const Vector4D &vecModulation, const CParticleVisibilityData &visibility ) const
		{
			const CPlainWriter writer( *this, pParticles, pRenderContext, vecModulation );
			const auto visible = FarToNear( DrawList< Plain_t >( pParticles, pRenderContext, true, &visibility ),
				[&]( const Plain_t &view ) { return writer.IsWanted( view ); } );
			DrawInBatches( pRenderContext, pMaterial, visible.size(), 4, 6, [&]( CMeshBuilder &meshBuilder, int i, int nVertexOffset )
			{
				writer.Add( meshBuilder, visible[i], nVertexOffset );
			} );
		}

		template < class View_t >
		static std::span< const Drawn_t< View_t > > FarToNear( std::span< const Drawn_t< View_t > > list, auto wanted )
		{
			thread_local std::vector< Drawn_t< View_t > > s_Visible;
			s_Visible.assign_range( list | std::views::reverse | std::views::filter( [&]( const auto &entry ) { return wanted( *entry.m_pView ); } ) );
			return s_Visible;
		}
	};

	// Two triangles that a spline shader bends and turns to the camera
	struct Spline_t
	{
		Vector4D m_Points[4];
		Vector4D m_vecTexture;
		Tint_t m_Start;
		Vector4D m_vecEnd;

		void AddVertex( CMeshBuilder &meshBuilder, float t, float flV, float flSide ) const
		{
			meshBuilder.Position3f( t, flV, flSide );
			meshBuilder.Color4ub( m_Start.m_nRed, m_Start.m_nGreen, m_Start.m_nBlue, m_Start.m_nAlpha );
			for ( int i = 0; i < 4; i++ )
				meshBuilder.TexCoord4fv( i, m_Points[i].Base() );
			meshBuilder.TexCoord4fv( 4, m_vecTexture.Base() );
			meshBuilder.TexCoord4fv( 5, m_vecEnd.Base() );
		}
	};

	Vector4D PointWithWidth( const Vector &v, float flWidth ) { return Vector4D( v.x, v.y, v.z, flWidth ); }
	Vector4D AsVector( const Tint_t &tint ) { return Vector4D( tint.m_nRed, tint.m_nGreen, tint.m_nBlue, tint.m_nAlpha ) * ( 1 / 255.0f ); }

	class [[=Operator_t { "render_sprite_trail", OPERATOR_SINGLETON }, =Reads_t { XYZ, PREV_XYZ, RADIUS, TINT_RGB, ALPHA, ALPHA2, CREATION_TIME, SEQUENCE_NUMBER, TRAIL_LENGTH }]]
		CRenderTrail : public CParticleRenderOperatorInstance
	{
	public:
		[[=Param_t { "animation rate", ".1" }]] float m_flRate;
		[[=Param_t { "length fade in time", "0" }]] float m_flFadeIn;
		[[=Param_t { "max length", "2000" }]] float m_flMaxLength;
		[[=Param_t { "min length", "0" }]] float m_flMinLength;
		[[=Param_t { "constrain radius to length", "1" }]] bool m_bNeverWiderThanLong;
		[[=Param_t { "ignore delta time", "0" }]] bool m_bPerStep;
		[[=Param_t { "tail color and alpha scale factor", "1 1 1 1" }]] Vector4D m_vecTailScale;

		using State_t = VisibilityState_t;

		void Announce( CParticleSystemDefinition *pDef ) const { pDef->SetMaxTailLength( std::max( pDef->GetMaxTailLength(), m_flMaxLength ) ); }
		bool IsBatchable() const override { return false; }

		void Render( IMatRenderContext *pRenderContext, CParticleCollection *pParticles, const Vector4D &vecModulation, void *pContext ) const override
		{
			IMaterial *pMaterial = pParticles->m_pDef->GetMaterial();
			if ( LacksSplines( pMaterial ) )
				return;
			const bool bSpline = pMaterial->IsSpriteCard();
			const CParticleVisibilityData visibility = FindVisibility( VisibilityInputs, &static_cast< State_t * >( pContext )->m_nPixelQuery,
				pParticles, pRenderContext );
			const CAnimation animation( pParticles, m_flRate );
			Vector vecCamera;
			pRenderContext->GetWorldSpaceCameraPosition( &vecCamera );

			thread_local std::vector< Trail_t > s_Trails;
			s_Trails.clear();
			for ( const auto &entry : DrawList< Plain_t >( pParticles, pRenderContext, true, &visibility ) | std::views::reverse )
			{
				const Trail_t trail = MakeTrail( pParticles, entry, vecModulation, animation );
				if ( trail.m_flWidth > 0 && trail.m_Head.m_nAlpha )
					s_Trails.push_back( trail );
			}
			DrawInBatches( pRenderContext, pMaterial, s_Trails.size(), 4, 6, [&]( CMeshBuilder &meshBuilder, int i, int nVertexOffset )
			{
				if ( bSpline )
					AddSpline( meshBuilder, s_Trails[i], nVertexOffset );
				else
					AddPlain( meshBuilder, s_Trails[i], vecCamera, nVertexOffset );
			} );
		}

	private:
		struct Trail_t
		{
			Vector m_vecHead, m_vecTail;
			float m_flWidth;
			Tint_t m_Head;
			SequenceSampleTextureCoords_t m_Texture;
		};

		Trail_t MakeTrail( CParticleCollection *pParticles, const Drawn_t< Plain_t > &entry, const Vector4D &vecModulation, const CAnimation &animation ) const
		{
			const Plain_t &view = *entry.m_pView;
			const Vector vecHead = WorldPosition( view );
			Vector vecBack = DrawnOne( pParticles, entry.m_nParticle, PREV_XYZ ) - vecHead;
			const float flMoved = VectorNormalize( vecBack );
			const float flGrown = m_flFadeIn > 0 ? std::clamp( view.m_flAnimationTimeValue / m_flFadeIn, 0.0f, 1.0f ) : 1;
			const float flLength = DrawnOne( pParticles, entry.m_nParticle, TRAIL_LENGTH )
				* flGrown * ( m_bPerStep ? flMoved : flMoved / pParticles->m_flPreviousDt );
			const float flShown = flMoved > 0 && flLength > 0 ? std::min( std::max( flLength, m_flMinLength ), m_flMaxLength ) : 0;
			return { vecHead, vecBack * flShown,
				flShown <= 0 ? 0 : m_bNeverWiderThanLong ? std::min( view.m_flRadius, flShown ) : view.m_flRadius,
				TintOf( view, vecModulation ),
				animation.At( view.m_flAnimationTimeValue, entry.m_nParticle, view.m_nSequenceID ).m_TextureCoordData[0] };
		}

		void AddSpline( CMeshBuilder &meshBuilder, const Trail_t &trail, int nVertexOffset ) const
		{
			const Vector4D vecHead = AsVector( trail.m_Head );
			Spline_t spline { {},
				Vector4D( trail.m_Texture.m_fLeft_U0, trail.m_Texture.m_fTop_V0, trail.m_Texture.m_fRight_U0, trail.m_Texture.m_fBottom_V0 ),
				trail.m_Head, vecHead * m_vecTailScale };
			for ( int i = 0; i < 4; i++ )
				spline.m_Points[i] = PointWithWidth( trail.m_vecHead + trail.m_vecTail * ( i - 1 ), trail.m_flWidth );
			for ( const auto &[flSide, t] : k_Corners )
			{
				spline.AddVertex( meshBuilder, t, 1 - t, flSide );
				meshBuilder.AdvanceVertex();
			}
			AddQuadIndices( meshBuilder, nVertexOffset );
		}

		void AddPlain( CMeshBuilder &meshBuilder, const Trail_t &trail, const Vector &vecCamera, int nVertexOffset ) const
		{
			const Vector vecSide = CrossProduct( trail.m_vecTail, trail.m_vecHead - vecCamera ).Normalized() * ( trail.m_flWidth / 2 );
			const Vector4D vecEnd = AsVector( trail.m_Head ) * m_vecTailScale;
			const auto Byte = []( float fl ) { return uint8( std::clamp( fl, 0.0f, 1.0f ) * 255 + 0.5f ); };
			const Tint_t tail { Byte( vecEnd.x ), Byte( vecEnd.y ), Byte( vecEnd.z ), Byte( vecEnd.w ) };
			for ( const auto &[flSide, t] : k_Corners )
			{
				AddPlainVertex( meshBuilder, trail.m_vecHead + trail.m_vecTail * t + vecSide * ( 2 * flSide - 1 ), t > 0 ? tail : trail.m_Head,
					std::lerp( trail.m_Texture.m_fLeft_U0, trail.m_Texture.m_fRight_U0, flSide ),
					std::lerp( trail.m_Texture.m_fBottom_V0, trail.m_Texture.m_fTop_V0, t ) );
			}
			AddQuadIndices( meshBuilder, nVertexOffset );
		}
	};

	Vector4D CatmullRom( const Vector4D ( &points )[4], float t )
	{
		const auto &[a, b, c, d] = points;
		return ( b * 2.0f + ( c - a ) * t + ( a * 2.0f - b * 5.0f + c * 4.0f - d ) * ( t * t ) + ( b * 3.0f - a - c * 3.0f + d ) * ( t * t * t ) ) * 0.5f;
	}

	class [[=Operator_t { "render_rope", OPERATOR_SINGLETON }, =Reads_t { XYZ, RADIUS, TINT_RGB, ALPHA, ALPHA2, CREATION_TIME, NORMAL }]]
		CRenderRope : public CParticleOperatorInstance
	{
	public:
		[[=Param_t { "subdivision_count", "3" }, =Clamp_t { 1, 64 }]] int m_nPieces;
		[[=Param_t { "texel_size", "4.0f" }]] float m_flTexelSize;
		[[=Param_t { "texture_scroll_rate", "0.0f" }]] float m_flScrollRate;
		[[=Param_t { "texture_offset", "0.0f" }]] float m_flOffset;
		[[=Param_t { "scale CP start", "-1" }]] ControlPoint_t m_ScaleStart;
		[[=Param_t { "scale CP end", "-1" }]] ControlPoint_t m_ScaleEnd;
		[[=Param_t { "scale texture by CP distance", "0" }]] bool m_bScaleTexture;
		[[=Param_t { "scale scroll by CP distance", "0" }]] bool m_bScaleScroll;
		[[=Param_t { "scale offset by CP distance", "0" }]] bool m_bScaleOffset;

		bool IsOrderImportant() const override { return true; }
		bool IsBatchable() const override { return false; }

		void Render( IMatRenderContext *pRenderContext, CParticleCollection *pParticles, const Vector4D &vecModulation, void * ) const override
		{
			const auto list = DrawList< WithNormal_t >( pParticles, pRenderContext, false, nullptr );
			if ( list.size() < 2 )
				return;
			IMaterial *pMaterial = pParticles->m_pDef->GetMaterial();
			if ( LacksSplines( pMaterial ) )
				return;
			const bool bSpline = pMaterial->IsSpriteCard();
			const bool bNormals = bSpline && IntVar( pMaterial, "$orientation" ) == 3;
			const Texture_t texture = TextureAlong( pParticles, pMaterial, bSpline );
			Vector vecCamera;
			pRenderContext->GetWorldSpaceCameraPosition( &vecCamera );

			thread_local std::vector< float > s_Distances;
			s_Distances.assign( 1, 0 );
			for ( size_t i = 1; i < list.size(); i++ )
				s_Distances.push_back( s_Distances.back() + WorldPosition( *list[i].m_pView ).DistTo( WorldPosition( *list[i - 1].m_pView ) ) );

			const int nColumns = m_nPieces + 1;
			DrawInBatches( pRenderContext, pMaterial, list.size() - 1, 2 * nColumns, 6 * m_nPieces, [&]( CMeshBuilder &meshBuilder, int nSegment, int nVertexOffset )
			{
				Spline_t spline { {}, Vector4D( 0, 0, 1, 1 ),
					TintOf( *list[nSegment].m_pView, vecModulation ),
					AsVector( TintOf( *list[nSegment + 1].m_pView, vecModulation ) ) };
				for ( int i = 0; i < 4; i++ )
					spline.m_Points[i] = PointAt( list, nSegment + i - 1 );
				for ( int nColumn = 0; nColumn < nColumns; nColumn++ )
				{
					const float t = float( nColumn ) / m_nPieces;
					const float flV = std::lerp( s_Distances[nSegment], s_Distances[nSegment + 1], t ) * texture.m_flPerUnit + texture.m_flStart;
					if ( bSpline )
						AddSplineColumn( meshBuilder, spline, t, flV, bNormals ? &list[nSegment] : nullptr );
					else
						AddPlainColumn( meshBuilder, spline, t, flV, vecCamera );
				}
				for ( int nPiece = 0; nPiece < m_nPieces; nPiece++ )
				{
					for ( const int nCorner : { 0, 1, 2, 2, 1, 3 } )
						meshBuilder.FastIndex( nVertexOffset + 2 * nPiece + nCorner );
				}
			} );
		}

	private:
		struct Texture_t
		{
			float m_flPerUnit, m_flStart;
		};

		Texture_t TextureAlong( const CParticleCollection *pParticles, IMaterial *pMaterial, bool bSpline ) const
		{
			const float flHeight = std::max( pMaterial->GetMappingHeight(), 1 );
			float flPerUnit = bSpline ? m_flTexelSize : m_flTexelSize != 0 ? 1 / ( flHeight * m_flTexelSize ) : 0;
			float flScroll = m_flScrollRate, flOffset = m_flOffset;
			if ( m_ScaleStart && m_ScaleEnd )
			{
				const float flLength = pParticles->ControlPoint( m_ScaleStart.m_nValue ).m_Position
					.DistTo( pParticles->ControlPoint( m_ScaleEnd.m_nValue ).m_Position );
				if ( m_bScaleTexture )
					flPerUnit = m_flTexelSize * flLength != 0 ? 1 / ( m_flTexelSize * flLength ) : 0;
				if ( m_bScaleScroll )
					flScroll *= flLength / flHeight;
				if ( m_bScaleOffset )
					flOffset *= 1 + flLength / flHeight;
			}
			// plain ropes scroll in units and spline ropes in whole textures, of course
			const float flStart = ( pParticles->m_flTargetDrawTime * flScroll + flOffset ) * ( bSpline ? 1 : flPerUnit );
			return { flPerUnit, flStart - std::floor( flStart ) };
		}

		// The rope goes straight on for a bit past its ends
		static Vector4D PointAt( std::span< const Drawn_t< WithNormal_t > > list, int i )
		{
			const auto Known = [&]( int i ) { return PointWithWidth( WorldPosition( *list[i].m_pView ), list[i].m_pView->m_flRadius ); };
			const int nLast = list.size() - 1;
			if ( i < 0 )
				return Known( 0 ) * 2.0f - Known( 1 );
			return i > nLast ? Known( nLast ) * 2.0f - Known( nLast - 1 ) : Known( i );
		}

		static void AddSplineColumn( CMeshBuilder &meshBuilder, const Spline_t &spline, float t, float flV, const Drawn_t< WithNormal_t > *pNormals )
		{
			for ( const float flSide : { 0, 1 } )
			{
				spline.AddVertex( meshBuilder, t, flV, flSide );
				for ( int i = 0; pNormals && i < 2; i++ )
					meshBuilder.TexCoord3f( 6 + i, pNormals[i].m_pView->NormalX(), pNormals[i].m_pView->NormalY(), pNormals[i].m_pView->NormalZ() );
				meshBuilder.AdvanceVertex();
			}
		}

		static void AddPlainColumn( CMeshBuilder &meshBuilder, const Spline_t &spline, float t, float flV, const Vector &vecCamera )
		{
			constexpr float k_flAhead = 0.01f;
			const Vector4D vecHere = CatmullRom( spline.m_Points, t ), vecNext = CatmullRom( spline.m_Points, t + k_flAhead );
			const Vector vecCenter( vecHere.x, vecHere.y, vecHere.z );
			const Vector vecSide = CrossProduct( Vector( vecNext.x, vecNext.y, vecNext.z ) - vecCenter, vecCenter - vecCamera ).Normalized() * ( vecHere.w / 2 );
			const Vector4D vecColor = AsVector( spline.m_Start ) + ( spline.m_vecEnd - AsVector( spline.m_Start ) ) * t;
			const auto Byte = []( float fl ) { return uint8( std::clamp( fl, 0.0f, 1.0f ) * 255 + 0.5f ); };
			const Tint_t tint { Byte( vecColor.x ), Byte( vecColor.y ), Byte( vecColor.z ), Byte( vecColor.w ) };
			for ( const float flSide : { 0, 1 } )
				AddPlainVertex( meshBuilder, vecCenter + vecSide * ( 2 * flSide - 1 ), tint, flSide, flV );
		}
	};

	class [[=Operator_t { "render_screen_velocity_rotate", OPERATOR_SINGLETON }, =Writes_t { ROTATION }, =Reads_t { XYZ, PREV_XYZ }]]
		CRenderVelocityRotate : public CParticleRenderOperatorInstance
	{
	public:
		// does nothing
		[[=Param_t { "rotate_rate(dps)", "0.0f" }]] float m_flUnusedRate;
		[[=Param_t { "forward_angle", "-90.0f" }]] float m_flForward;

		bool IsBatchable() const override { return false; }

		// this sucks
		void Render( IMatRenderContext *pRenderContext, CParticleCollection *pParticles, const Vector4D &, void * ) const override
		{
			Vector vecForward, vecRight, vecUp;
			pRenderContext->GetWorldSpaceCameraVectors( &vecForward, &vecRight, &vecUp );
			for ( int nGroup = 0; nGroup < pParticles->m_nPaddedActiveParticles; nGroup++ )
			{
				const CLanes< Access_t { { ROTATION }, { XYZ, PREV_XYZ } } > p( pParticles, 0, nGroup );
				const Float4x3 vecStep = p[XYZ] - p[PREV_XYZ];
				p[ROTATION] = Atan2( Dot( vecStep, vecUp ), Dot( vecStep, vecRight ) ) + DEG2RAD( m_flForward );
			}
		}
	};

	class [[=Operator_t { "Render models", OPERATOR_SINGLETON }, =Reads_t { XYZ, NORMAL, YAW, ROTATION, RADIUS, TINT_RGB, ALPHA, ALPHA2, CREATION_TIME, SEQUENCE_NUMBER, SEQUENCE_NUMBER1 }]]
		CRenderModels : public CParticleRenderOperatorInstance
	{
	public:
		[[=Param_t { "sequence 0 model", "NONE", "mdlPicker" }]] char m_szModel[256];
		[[=Param_t { "animation rate", "30.0" }]] float m_flRate;
		[[=Param_t { "scale animation rate", "0" }]] bool m_bScaleRate;
		[[=Param_t { "animation rate scale field", "10", "intchoice particlefield_scalar" }]] ScalarField_t< FIELD_READ > m_ScaleField;
		[[=Param_t { "orient model z to normal", "0" }]] bool m_bUpAlongNormal;

		struct State_t : VisibilityState_t
		{
			void *m_pModel = nullptr;
		};

		bool IsBatchable() const override { return false; }

		void Render( IMatRenderContext *pRenderContext, CParticleCollection *pParticles, const Vector4D &vecModulation, void *pContext ) const override
		{
			auto &state = *static_cast< State_t * >( pContext );
			IParticleSystemQuery *pQuery = g_pParticleSystemMgr->Query();
			if ( !state.m_pModel )
				state.m_pModel = pQuery->GetModel( m_szModel );
			if ( !state.m_pModel )
				return;
			const CParticleVisibilityData visibility = FindVisibility( VisibilityInputs, &state.m_nPixelQuery, pParticles, pRenderContext );
			const auto list = DrawList< WithNormal_t >( pParticles, pRenderContext, true, &visibility );
			pQuery->BeginDrawModels( list.size(), pParticles->m_Center, pParticles );
			for ( const auto &entry : list | std::views::reverse )
			{
				const WithNormal_t &view = *entry.m_pView;
				if ( !view.m_nAlpha )
					continue;
				const CLanes< Access_t {} > lanes( pParticles, 0, entry.m_nParticle / 4 );
				const float flRate = m_flRate * ( m_bScaleRate ? lanes.AsFloat( m_ScaleField )[entry.m_nParticle % 4] : 1 );
				const Vector4D vecColor = AsVector( TintOf( view, vecModulation ) );
				pQuery->DrawModel( state.m_pModel, PlaceModel( view ), pParticles, entry.m_nParticle,
					view.m_nSequenceID, 1, view.m_nSequenceID1, flRate,
					vecColor.x, vecColor.y, vecColor.z, vecColor.w );
			}
			pQuery->FinishDrawModels( pParticles );
		}

	private:
		matrix3x4_t PlaceModel( const WithNormal_t &view ) const
		{
			const Vector vecNormal( view.NormalX(), view.NormalY(), view.NormalZ() );
			const Vector vecMain = vecNormal.IsZero() ? Vector( 0, 0, 1 ) : vecNormal.Normalized();
			const Vector vecHelper = std::abs( vecMain.z ) < 0.9f ? Vector( 0, 0, 1 ) : Vector( 1, 0, 0 );
			const Vector vecLeft = CrossProduct( vecHelper, vecMain ).Normalized();
			const Vector vecThird = CrossProduct( vecMain, vecLeft );

			const Frame4_t frame = m_bUpAlongNormal
				? Frame4_t { WorldPosition( view ), -vecThird, -vecLeft, vecMain }
				: Frame4_t { WorldPosition( view ), vecMain, -vecLeft, vecThird };
			const auto Turned = [&]( const Vector &vecAxis )
			{
				const Float4x3 vecRolled = RotateAbout( vecAxis, Vector( 1, 0, 0 ), view.m_flRotation );
				return ( frame.Rotate( RotateAbout( vecRolled, Vector( 0, 0, 1 ), view.m_flYaw ) ) * view.m_flRadius ).Lane( 0 );
			};
			matrix3x4_t matrix;
			matrix.Init( Turned( Vector( 1, 0, 0 ) ), Turned( Vector( 0, 1, 0 ) ), Turned( Vector( 0, 0, 1 ) ), WorldPosition( view ) );
			return matrix;
		}
	};

	class [[=Operator_t { "render_blobs", OPERATOR_SINGLETON }]] CRenderBlobs : public CParticleRenderOperatorInstance
	{
	public:
		[[=Param_t { "cube_width", "1.0f" }]] float m_flCubeWidth;
		[[=Param_t { "cutoff_radius", "3.3f" }]] float m_flCutoffRadius;
		[[=Param_t { "render_radius", "1.3f" }]] float m_flRenderRadius;

		bool IsBatchable() const override { return false; }
	};

	class [[=Operator_t { "Render projected", OPERATOR_SINGLETON }, =Reads_t { XYZ, RADIUS, ROTATION, TINT_RGB, ALPHA, ALPHA2, PARTICLE_ID }]]
		CRenderProjected : public CParticleRenderOperatorInstance
	{
	public:
		struct State_t
		{
			void *m_pGameData = nullptr;
		};

		bool IsBatchable() const override { return false; }

		void PostSimulate( CParticleCollection *pParticles, void *pContext ) const override
		{
			void *&pGameData = static_cast< State_t * >( pContext )->m_pGameData;
			if ( !pParticles->m_nActiveParticles )
			{
				pGameData = nullptr;
				return;
			}
			const auto First = [&]( auto attribute ) { return DrawnOne( pParticles, 0, attribute ); };
			Vector vecPosition = First( XYZ );
			const Vector vecColor = First( TINT_RGB );
			g_pParticleSystemMgr->Query()->UpdateProjectedTexture( First( PARTICLE_ID ), pParticles->m_pDef->GetMaterial(),
				vecPosition, std::abs( First( RADIUS ) ), First( ROTATION ),
				vecColor.x, vecColor.y, vecColor.z, First( ALPHA ) * First( ALPHA2 ), pGameData );
		}

		// Editors have no light to project so they get a big quad on the ground
		void Render( IMatRenderContext *pRenderContext, CParticleCollection *pParticles, const Vector4D &vecModulation, void * ) const override
		{
			if ( !g_pParticleSystemMgr->Query()->IsEditor() )
				return;
			constexpr float k_flHalfSize = 1000;
			const auto list = DrawList< Plain_t >( pParticles, pRenderContext, false, nullptr );
			DrawInBatches( pRenderContext, pParticles->m_pDef->GetMaterial(), 1, 4, 6, [&]( CMeshBuilder &meshBuilder, int, int nVertexOffset )
			{
				const Plain_t &view = *list[0].m_pView;
				AddPlainQuad( meshBuilder, nVertexOffset, Vector( view.m_flX, view.m_flY, 0 ),
					Vector( 0, -k_flHalfSize, 0 ), Vector( k_flHalfSize, 0, 0 ),
					TintOf( view, vecModulation ), WholeTexture().m_TextureCoordData[0] );
			} );
		}
	};
}

void RegisterRenderers( CParticleSystemMgr *pManager )
{
	RegisterOperators< CBuiltinRenderer >( pManager, FUNCTION_RENDERER, [] { return ^^renderers; } );
}
