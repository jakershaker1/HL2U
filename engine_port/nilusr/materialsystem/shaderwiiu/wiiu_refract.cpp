//=============================================================================
// Refract_DX90 - screen-space refraction shader (Valve's refract_dx9_helper.cpp).
//
// Draws magnifying lenses (fisheyelens/fisheyelens2 in Kleiner's lab),
// frosted glass, Combine shields, Xen crystal, teleporter portals, tank glass,
// underwater warp, heatwave sprites, and refractive particles.
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( Refract, Refract_DX90 )
DEFINE_FALLBACK_SHADER( Refract_DX60, Refract_DX90 )
DEFINE_FALLBACK_SHADER( Refract_DX70, Refract_DX90 )
DEFINE_FALLBACK_SHADER( Refract_DX80, Refract_DX90 )
DEFINE_FALLBACK_SHADER( Refract_DX81, Refract_DX90 )

BEGIN_SHADER( Refract_DX90, "Help for Refract" )

	BEGIN_SHADER_PARAMS
		SHADER_PARAM_OVERRIDE( COLOR, SHADER_PARAM_TYPE_COLOR, "{255 255 255}", "unused", SHADER_PARAM_NOT_EDITABLE )
		SHADER_PARAM_OVERRIDE( ALPHA, SHADER_PARAM_TYPE_FLOAT, "1.0", "unused", SHADER_PARAM_NOT_EDITABLE )
		SHADER_PARAM( REFRACTAMOUNT, SHADER_PARAM_TYPE_FLOAT, "2", "" )
		SHADER_PARAM( REFRACTTINT, SHADER_PARAM_TYPE_COLOR, "[1 1 1]", "refraction tint" )
		SHADER_PARAM( NORMALMAP, SHADER_PARAM_TYPE_TEXTURE, "models/shadertest/shader1_normal", "normal map" )
		SHADER_PARAM( NORMALMAP2, SHADER_PARAM_TYPE_TEXTURE, "models/shadertest/shader1_normal", "normal map" )
		SHADER_PARAM( BUMPFRAME, SHADER_PARAM_TYPE_INTEGER, "0", "frame number for $normalmap" )
		SHADER_PARAM( BUMPFRAME2, SHADER_PARAM_TYPE_INTEGER, "0", "frame number for $normalmap" )
		SHADER_PARAM( BUMPTRANSFORM, SHADER_PARAM_TYPE_MATRIX, "center .5 .5 scale 1 1 rotate 0 translate 0 0", "$normalmap texcoord transform" )
		SHADER_PARAM( BUMPTRANSFORM2, SHADER_PARAM_TYPE_MATRIX, "center .5 .5 scale 1 1 rotate 0 translate 0 0", "$normalmap texcoord transform" )
		SHADER_PARAM( TIME, SHADER_PARAM_TYPE_FLOAT, "0.0f", "" )
		SHADER_PARAM( BLURAMOUNT, SHADER_PARAM_TYPE_INTEGER, "0", "0 or 1 for how much blur you want" )
		SHADER_PARAM( FADEOUTONSILHOUETTE, SHADER_PARAM_TYPE_BOOL, "0", "0 for no fade out on silhouette, 1 for fade out on sillhouette" )
		SHADER_PARAM( ENVMAP, SHADER_PARAM_TYPE_TEXTURE, "shadertest/shadertest_env", "envmap" )
		SHADER_PARAM( ENVMAPFRAME, SHADER_PARAM_TYPE_INTEGER, "0", "envmap frame number" )
		SHADER_PARAM( ENVMAPTINT, SHADER_PARAM_TYPE_COLOR, "[1 1 1]", "envmap tint" )
		SHADER_PARAM( ENVMAPCONTRAST, SHADER_PARAM_TYPE_FLOAT, "0.0", "contrast 0 == normal 1 == color*color" )
		SHADER_PARAM( ENVMAPSATURATION, SHADER_PARAM_TYPE_FLOAT, "1.0", "saturation 0 == greyscale 1 == normal" )
		SHADER_PARAM( REFRACTTINTTEXTURE, SHADER_PARAM_TYPE_TEXTURE, "models/shadertest/shield", "" )
		SHADER_PARAM( REFRACTTINTTEXTUREFRAME, SHADER_PARAM_TYPE_INTEGER, "0", "" )
		SHADER_PARAM( FRESNELREFLECTION, SHADER_PARAM_TYPE_FLOAT, "1.0", "1.0 == mirror, 0.0 == water" )
		SHADER_PARAM( NOWRITEZ, SHADER_PARAM_TYPE_INTEGER, "0", "0 == write z, 1 = no write z" )
		SHADER_PARAM( MASKED, SHADER_PARAM_TYPE_BOOL, "0", "mask using dest alpha" )
		SHADER_PARAM( VERTEXCOLORMODULATE, SHADER_PARAM_TYPE_BOOL, "0","Use the vertex color to effect refract color. alpha will adjust refract amount" )
		SHADER_PARAM( FORCEALPHAWRITE, SHADER_PARAM_TYPE_BOOL, "0","Force the material to write alpha to the dest buffer" )
	END_SHADER_PARAMS

	SHADER_INIT_PARAMS()
	{
		SET_FLAGS2( MATERIAL_VAR2_NEEDS_TANGENT_SPACES );
		SET_FLAGS( MATERIAL_VAR_TRANSLUCENT );
		if ( !params[ENVMAPTINT]->IsDefined() )
		{
			params[ENVMAPTINT]->SetVecValue( 1.0f, 1.0f, 1.0f );
		}
		if ( !params[ENVMAPCONTRAST]->IsDefined() )
		{
			params[ENVMAPCONTRAST]->SetFloatValue( 0.0f );
		}
		if ( !params[ENVMAPSATURATION]->IsDefined() )
		{
			params[ENVMAPSATURATION]->SetFloatValue( 1.0f );
		}
		if ( !params[ENVMAPFRAME]->IsDefined() )
		{
			params[ENVMAPFRAME]->SetIntValue( 0 );
		}
		if ( !params[FRESNELREFLECTION]->IsDefined() )
		{
			params[FRESNELREFLECTION]->SetFloatValue( 1.0f );
		}
		if ( !params[MASKED]->IsDefined() )
		{
			params[MASKED]->SetIntValue( 0 );
		}
		if ( !params[BLURAMOUNT]->IsDefined() )
		{
			params[BLURAMOUNT]->SetIntValue( 0 );
		}
		if ( !params[FADEOUTONSILHOUETTE]->IsDefined() )
		{
			params[FADEOUTONSILHOUETTE]->SetIntValue( 0 );
		}
		if ( !params[FORCEALPHAWRITE]->IsDefined() )
		{
			params[FORCEALPHAWRITE]->SetIntValue( 0 );
		}
		if ( !params[NOWRITEZ]->IsDefined() )
		{
			params[NOWRITEZ]->SetIntValue( 0 );
		}
		if ( !params[VERTEXCOLORMODULATE]->IsDefined() )
		{
			params[VERTEXCOLORMODULATE]->SetIntValue( 0 );
		}
		SET_FLAGS2( MATERIAL_VAR2_NEEDS_POWER_OF_TWO_FRAME_BUFFER_TEXTURE );
		SET_FLAGS2( MATERIAL_VAR2_SUPPORTS_HW_SKINNING );
	}

	SHADER_INIT
	{
		if ( params[BASETEXTURE]->IsDefined() )
		{
			LoadTexture( BASETEXTURE, TEXTUREFLAGS_SRGB );
		}
		if ( params[NORMALMAP]->IsDefined() )
		{
			LoadBumpMap( NORMALMAP );
		}
		if ( params[ENVMAP]->IsDefined() )
		{
			LoadCubeMap( ENVMAP, TEXTUREFLAGS_SRGB );
		}
		if ( params[REFRACTTINTTEXTURE]->IsDefined() )
		{
			LoadTexture( REFRACTTINTTEXTURE, TEXTUREFLAGS_SRGB );
		}
	}

	SHADER_DRAW
	{
		const bool bHasEnvmap = params[ENVMAP]->IsTexture();
		const bool bRefractTintTexture = params[REFRACTTINTTEXTURE]->IsTexture();
		const bool bBlur = params[BLURAMOUNT]->GetIntValue() > 0;
		const bool bMasked = params[MASKED]->GetIntValue() != 0;
		const bool bColorModulate = params[VERTEXCOLORMODULATE]->GetIntValue() != 0;
		const bool bWriteZ = ( params[NOWRITEZ]->GetIntValue() == 0 ) &&
			!IS_FLAG_SET( MATERIAL_VAR_IGNOREZ ) && !bColorModulate;

		SHADOW_STATE
		{
			SetInitialShadowState();
			pShaderShadow->EnableDepthWrites( bWriteZ );
			pShaderShadow->EnableAlphaTest( IS_FLAG_SET( MATERIAL_VAR_ALPHATEST ) );

			// If envmap is not specified, the normal map alpha channel is translucency.
			if ( params[NORMALMAP]->IsTexture() && !bHasEnvmap )
			{
				SetDefaultBlendingShadowState( NORMALMAP, false );
			}

			pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
			pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );
			pShaderShadow->EnableTexture( SHADER_SAMPLER2, true );
			if ( bHasEnvmap )
			{
				pShaderShadow->EnableTexture( SHADER_SAMPLER3, true );
			}

			pShaderShadow->EnableColorWrites( true );

			int nTexCoordDims = 2;
			unsigned int flags = VERTEX_POSITION | VERTEX_NORMAL |
				( bColorModulate ? VERTEX_COLOR : 0 );
			pShaderShadow->VertexShaderVertexFormat( flags, 1, &nTexCoordDims, 0 );

			const int nStaticIndex = ( bBlur ? 1 : 0 )
				| ( bHasEnvmap ? 2 : 0 )
				| ( bColorModulate ? 4 : 0 );
			pShaderShadow->SetVertexShader( "wiiu_refract_vs", nStaticIndex );
			pShaderShadow->SetPixelShader( "wiiu_refract_ps", nStaticIndex );

			DefaultFog();
			if ( bMasked )
			{
				EnableAlphaBlending( SHADER_BLEND_ONE_MINUS_SRC_ALPHA, SHADER_BLEND_SRC_ALPHA );
			}

			pShaderShadow->EnableAlphaWrites( params[FORCEALPHAWRITE]->GetIntValue() != 0 );
		}

		DYNAMIC_STATE
		{
			pShaderAPI->SetDefaultState();

			if ( params[NORMALMAP]->IsTexture() )
			{
				BindTexture( SHADER_SAMPLER0, NORMALMAP, BUMPFRAME );
			}
			else
			{
				pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_NORMALMAP_FLAT );
			}

			if ( params[BASETEXTURE]->IsTexture() )
			{
				BindTexture( SHADER_SAMPLER1, BASETEXTURE, FRAME );
			}
			else
			{
				pShaderAPI->BindStandardTexture( SHADER_SAMPLER1, TEXTURE_FRAME_BUFFER_FULL_TEXTURE_0 );
			}

			if ( bRefractTintTexture )
			{
				BindTexture( SHADER_SAMPLER2, REFRACTTINTTEXTURE, REFRACTTINTTEXTUREFRAME );
			}
			else
			{
				pShaderAPI->BindStandardTexture( SHADER_SAMPLER2, TEXTURE_WHITE );
			}

			if ( bHasEnvmap )
			{
				BindTexture( SHADER_SAMPLER3, ENVMAP, ENVMAPFRAME );
			}

			wiiu_shader::SetVertexShaderTextureTransform( pShaderAPI, params,
				VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, BUMPTRANSFORM );

			const float flRefractAmount = params[REFRACTAMOUNT]->GetFloatValue();
			const float c1[4] = {
				flRefractAmount, flRefractAmount,
				1.0f / 512.0f, 1.0f / 1024.0f
			};
			pShaderAPI->SetPixelShaderConstant( 1, c1, 1 );

			float c2[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
			if ( params[REFRACTTINT]->IsDefined() )
			{
				params[REFRACTTINT]->GetVecValue( c2, 3 );
			}
			if ( bRefractTintTexture )
			{
				// Stock refract_ps2x.fxc doubles refractTint when multiplied by $refracttinttexture.
				c2[0] *= 2.0f;
				c2[1] *= 2.0f;
				c2[2] *= 2.0f;
			}
			pShaderAPI->SetPixelShaderConstant( 2, c2, 1 );

			if ( bHasEnvmap )
			{
				float c3[4] = { 1.0f, 1.0f, 1.0f, 0.0f };
				if ( params[ENVMAPTINT]->IsDefined() )
				{
					params[ENVMAPTINT]->GetVecValue( c3, 3 );
				}
				c3[3] = params[ENVMAPCONTRAST]->GetFloatValue();
				pShaderAPI->SetPixelShaderConstant( 3, c3, 1 );

				float c4[4] = { 1.0f, 1.0f, 1.0f, 0.0f };
				IMaterialVar *pSat = params[ENVMAPSATURATION];
				if ( pSat && pSat->IsDefined() )
				{
					if ( pSat->GetType() == MATERIAL_VAR_TYPE_VECTOR )
					{
						pSat->GetVecValue( c4, 3 );
					}
					else
					{
						c4[0] = c4[1] = c4[2] = pSat->GetFloatValue();
					}
				}
				pShaderAPI->SetPixelShaderConstant( 4, c4, 1 );
			}

			pShaderAPI->SetVertexShaderIndex( wiiu_shader::SkinningCombo( pShaderAPI ) );
		}

		Draw();
	}
END_SHADER
