//=============================================================================
// Core_DX90 - Episode One's Citadel reactor core (Valve's core_dx9.cpp).
//
// Only models/props_combine/core_sheet uses it, with $flowmap,
// $corecolortexture and $envmap. Valve draws refraction + core colour, then
// adds the cubemap in a second pass; core.psh does both in one. The sphere is
// hard-coded, as in core_ps2x.fxc. See tools/gen_core_programs.py.
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( Core, Core_DX90 )

BEGIN_SHADER( Core_DX90, "Help for Core" )

	BEGIN_SHADER_PARAMS
		SHADER_PARAM_OVERRIDE( COLOR, SHADER_PARAM_TYPE_COLOR, "{255 255 255}", "unused", SHADER_PARAM_NOT_EDITABLE )
		SHADER_PARAM_OVERRIDE( ALPHA, SHADER_PARAM_TYPE_FLOAT, "1.0", "unused", SHADER_PARAM_NOT_EDITABLE )
		SHADER_PARAM( REFRACTAMOUNT, SHADER_PARAM_TYPE_FLOAT, "2", "" )
		SHADER_PARAM( REFRACTTINT, SHADER_PARAM_TYPE_COLOR, "[1 1 1]", "refraction tint" )
		SHADER_PARAM( NORMALMAP, SHADER_PARAM_TYPE_TEXTURE, "models/shadertest/shader1_normal", "normal map" )
		SHADER_PARAM( BUMPFRAME, SHADER_PARAM_TYPE_INTEGER, "0", "frame number for $bumpmap" )
		SHADER_PARAM( BUMPTRANSFORM, SHADER_PARAM_TYPE_MATRIX, "center .5 .5 scale 1 1 rotate 0 translate 0 0", "$bumpmap texcoord transform" )
		SHADER_PARAM( TIME, SHADER_PARAM_TYPE_FLOAT, "0.0f", "" )
		SHADER_PARAM( ENVMAP, SHADER_PARAM_TYPE_TEXTURE, "shadertest/shadertest_env", "envmap" )
		SHADER_PARAM( ENVMAPFRAME, SHADER_PARAM_TYPE_INTEGER, "0", "envmap frame number" )
		SHADER_PARAM( ENVMAPTINT, SHADER_PARAM_TYPE_COLOR, "[1 1 1]", "envmap tint" )
		SHADER_PARAM( ENVMAPCONTRAST, SHADER_PARAM_TYPE_FLOAT, "0.0", "contrast 0 == normal 1 == color*color" )
		SHADER_PARAM( ENVMAPSATURATION, SHADER_PARAM_TYPE_FLOAT, "1.0", "saturation 0 == greyscale 1 == normal" )
		SHADER_PARAM( FLOWMAP, SHADER_PARAM_TYPE_TEXTURE, "", "flowmap" )
		SHADER_PARAM( FLOWMAPFRAME, SHADER_PARAM_TYPE_INTEGER, "0", "frame number for $flowmap" )
		SHADER_PARAM( FLOWMAPSCROLLRATE, SHADER_PARAM_TYPE_VEC2, "[0 0]", "2D rate to scroll $flowmap" )
		SHADER_PARAM( CORECOLORTEXTURE, SHADER_PARAM_TYPE_TEXTURE, "", "" )
		SHADER_PARAM( CORECOLORTEXTUREFRAME, SHADER_PARAM_TYPE_INTEGER, "0", "" )
		SHADER_PARAM( FLOWMAPTEXCOORDOFFSET, SHADER_PARAM_TYPE_FLOAT, "0.0", "" )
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
		if ( !params[BASETEXTURE]->IsDefined() )
		{
			SET_FLAGS2( MATERIAL_VAR2_NEEDS_POWER_OF_TWO_FRAME_BUFFER_TEXTURE );
		}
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
		if ( params[FLOWMAP]->IsDefined() )
		{
			LoadTexture( FLOWMAP );
		}
		if ( params[CORECOLORTEXTURE]->IsDefined() )
		{
			LoadTexture( CORECOLORTEXTURE );
		}
	}

	SHADER_DRAW
	{
		const bool bHasEnvmap = params[ENVMAP]->IsTexture();

		SHADOW_STATE
		{
			SetInitialShadowState();
			pShaderShadow->EnableAlphaTest( IS_FLAG_SET( MATERIAL_VAR_ALPHATEST ) );

			// If envmap is not specified, the normal map alpha channel is translucency.
			if ( params[NORMALMAP]->IsTexture() && !bHasEnvmap )
			{
				SetDefaultBlendingShadowState( NORMALMAP, false );
			}

			pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
			pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );
			pShaderShadow->EnableTexture( SHADER_SAMPLER2, true );
			pShaderShadow->EnableTexture( SHADER_SAMPLER3, true );
			pShaderShadow->EnableTexture( SHADER_SAMPLER4, true );

			int nTexCoordDims = 2;
			pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION | VERTEX_NORMAL, 1, &nTexCoordDims, 0 );
			pShaderShadow->SetVertexShader( "wiiu_core_vs", 0 );
			pShaderShadow->SetPixelShader( "wiiu_core_ps", 0 );

			DefaultFog();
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

			if ( params[FLOWMAP]->IsTexture() )
			{
				BindTexture( SHADER_SAMPLER2, FLOWMAP, FLOWMAPFRAME );
			}
			else
			{
				pShaderAPI->BindStandardTexture( SHADER_SAMPLER2, TEXTURE_BLACK );
			}

			// core.psh always samples a cube map here, so a 2D stand-in will
			// not do; without $envmap its tint is zero.
			if ( bHasEnvmap )
			{
				BindTexture( SHADER_SAMPLER3, ENVMAP, ENVMAPFRAME );
			}

			if ( params[CORECOLORTEXTURE]->IsTexture() )
			{
				BindTexture( SHADER_SAMPLER4, CORECOLORTEXTURE, CORECOLORTEXTUREFRAME );
			}
			else
			{
				pShaderAPI->BindStandardTexture( SHADER_SAMPLER4, TEXTURE_GREY_ALPHA_ZERO );
			}

			wiiu_shader::SetVertexShaderTextureTransform( pShaderAPI, params,
				VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, BUMPTRANSFORM );

			// Centre and diameter of the core in ep1_citadel_03, from core_ps2x.fxc
			const float flCoreDiameter = 430.0f;
			const float c7[4] = { 2688.0f, 12139.0f, 5170.0f, 0.0f };
			pShaderAPI->SetPixelShaderConstant( 7, c7, 1 );

			const float c1[4] = {
				params[REFRACTAMOUNT]->GetFloatValue(),
				params[FLOWMAPTEXCOORDOFFSET]->GetFloatValue(),
				1.0f / flCoreDiameter, 0.0f
			};
			pShaderAPI->SetPixelShaderConstant( 1, c1, 1 );

			float c2[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
			if ( params[REFRACTTINT]->IsDefined() )
			{
				params[REFRACTTINT]->GetVecValue( c2, 3 );
			}
			pShaderAPI->SetPixelShaderConstant( 2, c2, 1 );

			float c3[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			if ( bHasEnvmap )
			{
				params[ENVMAPTINT]->GetVecValue( c3, 3 );
			}
			c3[3] = params[ENVMAPCONTRAST]->GetFloatValue();
			pShaderAPI->SetPixelShaderConstant( 3, c3, 1 );

			const float flSaturation = params[ENVMAPSATURATION]->GetFloatValue();
			const float c4[4] = { flSaturation, flSaturation, flSaturation, 0.0f };
			pShaderAPI->SetPixelShaderConstant( 4, c4, 1 );

			float c5[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			pShaderAPI->GetWorldSpaceCameraPosition( c5 );
			pShaderAPI->SetPixelShaderConstant( 5, c5, 1 );

			// The normal map repeats, so only the fraction of the scroll matters.
			float c6[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			if ( params[FLOWMAPSCROLLRATE]->IsDefined() )
			{
				params[FLOWMAPSCROLLRATE]->GetVecValue( c6, 2 );
			}
			const float flTime = pShaderAPI->CurrentTime();
			c6[0] = fmodf( c6[0] * flTime, 1.0f );
			c6[1] = fmodf( c6[1] * flTime, 1.0f );
			pShaderAPI->SetPixelShaderConstant( 6, c6, 1 );

			pShaderAPI->SetVertexShaderIndex( wiiu_shader::SkinningCombo( pShaderAPI ) );
		}

		Draw();
	}
END_SHADER
