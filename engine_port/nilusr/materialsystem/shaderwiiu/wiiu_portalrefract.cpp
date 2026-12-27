//=============================================================================
// PortalRefract_dx9 - Portal's portal surface (Valve's portal_refract.cpp and
// portal_refract_helper.cpp).
//
//   $stage 0  portal_refract_1/2        the wall warping round an opening hole
//   $stage 1  portal_stencil_hole       alpha-tested hole, for the stencil mask
//   $stage 2  portalstaticoverlay_1/2   the coloured rim, and the static that
//                                       fills a portal with no partner
//
// Render state is Valve's. The programs are Valve's arithmetic with every term
// that is constant over the portal worked out below instead of per pixel
// (tools/gen_portal_programs.py).
//
// The one difference from Valve: this framebuffer holds gamma values and has no
// sRGB conversion on read or write, so the two linear-space colour scales (the
// darkening ring and $portalcolorscale) are applied as their gamma equivalents.
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( PortalRefract, PortalRefract_dx9 )

BEGIN_SHADER( PortalRefract_dx9, "PortalRefract" )

	BEGIN_SHADER_PARAMS
		SHADER_PARAM( STAGE, SHADER_PARAM_TYPE_INTEGER, "0", "Stage of portal rendering (0, 1, 2)" )
		SHADER_PARAM( PORTALOPENAMOUNT, SHADER_PARAM_TYPE_FLOAT, "0.0", "Portal open amount 0.0-1.0" )
		SHADER_PARAM( PORTALSTATIC, SHADER_PARAM_TYPE_FLOAT, "0.0", "Portal static amount 0.0-1.0" )
		SHADER_PARAM( PORTALMASKTEXTURE, SHADER_PARAM_TYPE_TEXTURE, "", "Mask texture" )
		SHADER_PARAM( TEXTURETRANSFORM, SHADER_PARAM_TYPE_MATRIX, "center .5 .5 scale 1 1 rotate 0 translate 0 0", "Texcoord transform" )
		SHADER_PARAM( PORTALCOLORTEXTURE, SHADER_PARAM_TYPE_TEXTURE, "", "Color texture" )
		SHADER_PARAM( PORTALCOLORSCALE, SHADER_PARAM_TYPE_FLOAT, "0.0", "Portal color scale" )
		SHADER_PARAM( TIME, SHADER_PARAM_TYPE_FLOAT, "0.0", "Needs CurrentTime Proxy" )
	END_SHADER_PARAMS

	bool NeedsPowerOfTwoFrameBufferTexture( IMaterialVar **params, bool bCheckSpecificToThisFrame ) const
	{
		// For setting model flag at load time
		if ( bCheckSpecificToThisFrame == false )
			return true;

		// We only need the texture for stage 0
		return params[STAGE]->GetIntValue() == 0;
	}

	SHADER_INIT_PARAMS()
	{
		SET_FLAGS( MATERIAL_VAR_MODEL );
		SET_FLAGS2( MATERIAL_VAR2_NEEDS_TANGENT_SPACES );
		SET_FLAGS( MATERIAL_VAR_TRANSLUCENT );
		SET_FLAGS2( MATERIAL_VAR2_NEEDS_POWER_OF_TWO_FRAME_BUFFER_TEXTURE );

		if ( !params[STAGE]->IsDefined() )
		{
			params[STAGE]->SetIntValue( 0 );
		}
		if ( !params[PORTALOPENAMOUNT]->IsDefined() )
		{
			params[PORTALOPENAMOUNT]->SetFloatValue( 0.0f );
		}
		if ( !params[PORTALSTATIC]->IsDefined() )
		{
			params[PORTALSTATIC]->SetFloatValue( 0.0f );
		}
		if ( !params[TIME]->IsDefined() )
		{
			params[TIME]->SetFloatValue( 0.0f );
		}
	}

	SHADER_INIT
	{
		if ( params[STAGE]->GetIntValue() == 2 ) // Only load textures for third stage
		{
			if ( params[PORTALMASKTEXTURE]->IsDefined() )
			{
				LoadTexture( PORTALMASKTEXTURE );
			}
			if ( params[PORTALCOLORTEXTURE]->IsDefined() )
			{
				LoadTexture( PORTALCOLORTEXTURE, TEXTUREFLAGS_SRGB );
			}
		}
	}

	SHADER_DRAW
	{
		const int nStage = clamp( params[STAGE]->GetIntValue(), 0, 2 );
		const float flOpenParam = params[PORTALOPENAMOUNT]->GetFloatValue();

		// Skip drawing if in stage 0 and the portal isn't partially opened
		if ( ( pShaderShadow == NULL ) && ( nStage == 0 ) && ( flOpenParam <= 0.0f || flOpenParam >= 1.0f ) )
		{
			Draw( false );
			return;
		}

		SHADOW_STATE
		{
			pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION | VERTEX_NORMAL, 1, NULL, 4 );
			pShaderShadow->SetVertexShader( "wiiu_portalrefract_vs", nStage );
			pShaderShadow->SetPixelShader( "wiiu_portalrefract_ps", nStage );

			if ( nStage != 1 )
			{
				pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
			}
			if ( nStage == 2 )
			{
				pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );
			}

			// Enable alpha testing for all stages
			pShaderShadow->EnableAlphaTest( true );
			pShaderShadow->AlphaFunc( SHADER_ALPHAFUNC_GREATER, 0.5f );

			// Enable alpha blending for stage 2
			if ( nStage == 2 )
			{
				EnableAlphaBlending( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA );
				pShaderShadow->AlphaFunc( SHADER_ALPHAFUNC_GREATER, 1.0f / 255.0f );
			}

			// Disable z-writes and alpha-writes for all passes
			pShaderShadow->EnableDepthWrites( false );
			pShaderShadow->EnableAlphaWrites( false );

			if ( nStage == 2 )
			{
				DefaultFog();
			}
		}

		DYNAMIC_STATE
		{
			if ( nStage == 0 )
			{
				pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_FRAME_BUFFER_FULL_TEXTURE_0 );
			}
			else if ( nStage == 2 )
			{
				if ( params[PORTALMASKTEXTURE]->IsTexture() )
				{
					BindTexture( SHADER_SAMPLER0, PORTALMASKTEXTURE );
				}
				else
				{
					pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );
				}
				if ( params[PORTALCOLORTEXTURE]->IsTexture() )
				{
					BindTexture( SHADER_SAMPLER1, PORTALCOLORTEXTURE );
				}
				else
				{
					pShaderAPI->BindStandardTexture( SHADER_SAMPLER1, TEXTURE_WHITE );
				}
			}

			const float flGamma = 1.0f / 2.2f;

			// smoothstep( 0, 1, saturate( g_flPortalOpenAmount ) ) and its square
			const float flLinearOpen = clamp( flOpenParam, 0.0f, 1.0f );
			const float flOpen = flLinearOpen * flLinearOpen * ( 3.0f - 2.0f * flLinearOpen );
			const float flOpenSquared = flOpen * flOpen;

			// Time % 1000
			float flTime = params[TIME]->GetFloatValue() > 0.0f ? params[TIME]->GetFloatValue()
																: pShaderAPI->CurrentTime();
			flTime -= floorf( flTime / 1000.0f ) * 1000.0f;

			// ( ( uv - 0.5 ) / open + 0.5 ) * noise scale -/+ scroll, as a scale and offsets
			const float flNoiseScale = 0.3f / clamp( flOpenParam + 0.001f, 0.001f, 1.0f );
			const float flNoiseOffset = 0.5f * ( 0.3f - flNoiseScale );
			const float flScroll = flTime * 0.0275f;
			const float vs0[4] = { flNoiseScale, flNoiseOffset + flScroll, flNoiseOffset - flScroll, flNoiseOffset };
			pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, vs0, 1 );
			wiiu_shader::SetVertexShaderTextureTransform( pShaderAPI, params,
				VERTEX_SHADER_SHADER_SPECIFIC_CONST_1, TEXTURETRANSFORM );

			if ( nStage == 0 )
			{
				const float flSafeOpen = MAX( flOpen, 0.0001f );
				// 32: kPortalRadius
				const float ps1[4] = { flSafeOpen, -2.0f / flSafeOpen, 32.0f * flOpenSquared, 0.0f };
				pShaderAPI->SetPixelShaderConstant( 1, ps1, 1 );

				// The darkening ring runs 1 -> 0.85 -> 1 across linearstep( start, end )
				const float flRingStart = flOpenSquared - 0.01f;
				const float flRingEnd = MIN( flOpen * 2.0f, 1.0f );
				const float flRingDark = powf( 0.85f, flGamma );
				const float ps2[4] = { flRingStart, 1.0f / ( flRingEnd - flRingStart ),
									   1.0f - flRingDark, flRingDark };
				pShaderAPI->SetPixelShaderConstant( 2, ps2, 1 );
			}
			else
			{
				const float flActive = clamp( 1.0f - params[PORTALSTATIC]->GetFloatValue(), 0.0f, 1.0f );
				const float flFadeIn = MAX( MIN( flOpen * 2.5f, 1.0f ), 1.0f - flActive );
				const float flColorScale = params[PORTALCOLORSCALE]->IsDefined()
					? params[PORTALCOLORSCALE]->GetFloatValue() : 1.0f;
				const float ps1[4] = { flActive, flFadeIn, powf( MAX( flColorScale, 0.0f ), flGamma ), flOpenSquared };
				pShaderAPI->SetPixelShaderConstant( 1, ps1, 1 );
			}
		}

		Draw();
	}

END_SHADER
