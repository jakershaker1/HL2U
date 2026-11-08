//=============================================================================
// Water_DX90 - Valve's water shader, cheap path (stage 1).
//
// Valve's stdshaders/water.cpp (PC version), transcribed. A water material
// is drawn by one of two passes:
//
//   - DrawReflectionRefraction (water_vs20 / water_ps2x): samples
//     _rt_WaterReflection and _rt_WaterRefraction, which the client's view
//     code fills by drawing the world twice more with a clip plane at the
//     water height (viewrender.cpp, CAboveWaterView). Not ported yet
//     (stage 2): this backend has render targets but no user clip planes
//     (SetHeightClipMode is a stub).
//   - DrawCheapWater (watercheap_vs20 / watercheap_ps2x): the normal map
//     perturbs the surface normal, the eye is reflected through it into
//     $envmap, and the reflection is lerped against $fogcolor by a fresnel
//     term. Ported here; the programs are tools/gen_watercheap_programs.py's.
//
// Which one is drawn is decided twice, by this shader and by the client's
// DetermineWaterRenderInfo, and both read $forcecheap. HL2U: on Wii U
// SHADER_INIT_PARAMS sets $forcecheap, so both sides take Valve's own
// forced-cheap route: the client renders no reflection or refraction view
// (and, the material being opaque, does not draw the world under the water
// in the main view either), and this shader draws DrawCheapWater with
// bBlend false - opaque, lerp( $fogcolor, envmap reflection, fresnel ).
// That is what PC draws for a material with "$forcecheap" "1". Without it,
// HL2's water materials ("$forceexpensive" "1") make the client render both
// extra views for a pass that cannot sample them.
//
// Differences from Valve, all HL2U:
//   - $forcecheap forced (above); DrawReflectionRefraction is not
//     transcribed, so the expensive branch of SHADER_DRAW is unreachable.
//   - Programs by static index FRESNEL + 2 * MULTITEXTURE
//     ("wiiu_watercheap_vs"); BLEND 0 only (the only combo $forcecheap
//     reaches), HDRTYPE 0 (this backend reports HDR_TYPE_NONE),
//     NORMAL_DECODE_NONE.
//   - No normalisation cubemap on sampler 6: the backend has none, and the
//     pixel program normalises the eye vector with ALU.
//   - $fogcolor goes to pixel C4, not c0: the backend owns C0 (the scene fog
//     colour, written on every draw by CommitFog) - see the generator.
//   - No CBaseVSShader here: its SetPixelShaderConstant( reg, var ) is
//     transcribed as SetPixelShaderConstantFromVar.
//   - The DX8 fallback is not registered; this backend reports DX 9.0.
//=============================================================================

#include "shaderlib/cshader.h"
#include "mathlib/vmatrix.h"
#include "convar.h"
#include "wiiu_shaderutil.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

// HL2U: common_hlsl_cpp_consts.h's values for every target but NV3X.
#define PSHADER_VECT_SCALE 1.0
#define VSHADER_VECT_SCALE 1.0

#ifndef _X360
static ConVar r_waterforceexpensive( "r_waterforceexpensive", "0", FCVAR_ARCHIVE );
#endif

DEFINE_FALLBACK_SHADER( Water, Water_DX9_HDR )

BEGIN_SHADER( Water_DX90,
			  "Help for Water" )

	BEGIN_SHADER_PARAMS
		SHADER_PARAM( REFRACTTEXTURE, SHADER_PARAM_TYPE_TEXTURE, "_rt_WaterRefraction", "" )
		SHADER_PARAM( REFLECTTEXTURE, SHADER_PARAM_TYPE_TEXTURE, "_rt_WaterReflection", "" )
		SHADER_PARAM( REFRACTAMOUNT, SHADER_PARAM_TYPE_FLOAT, "0", "" )
		SHADER_PARAM( REFRACTTINT, SHADER_PARAM_TYPE_COLOR, "[1 1 1]", "refraction tint" )
		SHADER_PARAM( REFLECTAMOUNT, SHADER_PARAM_TYPE_FLOAT, "0.8", "" )
		SHADER_PARAM( REFLECTTINT, SHADER_PARAM_TYPE_COLOR, "[1 1 1]", "reflection tint" )
		SHADER_PARAM( NORMALMAP, SHADER_PARAM_TYPE_TEXTURE, "dev/water_normal", "normal map" )
		SHADER_PARAM( BUMPFRAME, SHADER_PARAM_TYPE_INTEGER, "0", "frame number for $bumpmap" )
		SHADER_PARAM( BUMPTRANSFORM, SHADER_PARAM_TYPE_MATRIX, "center .5 .5 scale 1 1 rotate 0 translate 0 0", "$bumpmap texcoord transform" )
		SHADER_PARAM( SCALE, SHADER_PARAM_TYPE_VEC2, "[1 1]", "" )
		SHADER_PARAM( TIME, SHADER_PARAM_TYPE_FLOAT, "", "" )
		SHADER_PARAM( WATERDEPTH, SHADER_PARAM_TYPE_FLOAT, "", "" )
		SHADER_PARAM( CHEAPWATERSTARTDISTANCE, SHADER_PARAM_TYPE_FLOAT, "", "This is the distance from the eye in inches that the shader should start transitioning to a cheaper water shader." )
		SHADER_PARAM( CHEAPWATERENDDISTANCE, SHADER_PARAM_TYPE_FLOAT, "", "This is the distance from the eye in inches that the shader should finish transitioning to a cheaper water shader." )
		SHADER_PARAM( ENVMAP, SHADER_PARAM_TYPE_TEXTURE, "env_cubemap", "envmap" )
		SHADER_PARAM( ENVMAPFRAME, SHADER_PARAM_TYPE_INTEGER, "0", "" )
		SHADER_PARAM( FOGCOLOR, SHADER_PARAM_TYPE_COLOR, "", "" )
		SHADER_PARAM( FORCECHEAP, SHADER_PARAM_TYPE_BOOL, "", "" )
		SHADER_PARAM( FORCEEXPENSIVE, SHADER_PARAM_TYPE_BOOL, "", "" )
		SHADER_PARAM( REFLECTENTITIES, SHADER_PARAM_TYPE_BOOL, "", "" )
		SHADER_PARAM( FOGSTART, SHADER_PARAM_TYPE_FLOAT, "", "" )
		SHADER_PARAM( FOGEND, SHADER_PARAM_TYPE_FLOAT, "", "" )
		SHADER_PARAM( ABOVEWATER, SHADER_PARAM_TYPE_BOOL, "", "" )
		SHADER_PARAM( REFLECTBLENDFACTOR, SHADER_PARAM_TYPE_FLOAT, "1.0", "" )
		SHADER_PARAM( NOFRESNEL, SHADER_PARAM_TYPE_BOOL, "0", "" )
		SHADER_PARAM( NOLOWENDLIGHTMAP, SHADER_PARAM_TYPE_BOOL, "0", "" )
		SHADER_PARAM( SCROLL1, SHADER_PARAM_TYPE_COLOR, "", "" )
		SHADER_PARAM( SCROLL2, SHADER_PARAM_TYPE_COLOR, "", "" )
		SHADER_PARAM( BLURREFRACT, SHADER_PARAM_TYPE_BOOL, "0", "Cause the refraction to be blurry on ps2b hardware" )
	END_SHADER_PARAMS

	SHADER_INIT_PARAMS()
	{
		if( !params[ABOVEWATER]->IsDefined() )
		{
			Warning( "***need to set $abovewater for material %s\n", pMaterialName );
			params[ABOVEWATER]->SetIntValue( 1 );
		}
		SET_FLAGS2( MATERIAL_VAR2_NEEDS_TANGENT_SPACES );
		if( !params[CHEAPWATERSTARTDISTANCE]->IsDefined() )
		{
			params[CHEAPWATERSTARTDISTANCE]->SetFloatValue( 500.0f );
		}
		if( !params[CHEAPWATERENDDISTANCE]->IsDefined() )
		{
			params[CHEAPWATERENDDISTANCE]->SetFloatValue( 1000.0f );
		}
		if( !params[SCALE]->IsDefined() )
		{
			params[SCALE]->SetVecValue( 1.0f, 1.0f );
		}
		if( !params[SCROLL1]->IsDefined() )
		{
			params[SCROLL1]->SetVecValue( 0.0f, 0.0f, 0.0f );
		}
		if( !params[SCROLL2]->IsDefined() )
		{
			params[SCROLL2]->SetVecValue( 0.0f, 0.0f, 0.0f );
		}
		if( !params[FOGCOLOR]->IsDefined() )
		{
			params[FOGCOLOR]->SetVecValue( 1.0f, 0.0f, 0.0f );
			Warning( "material %s needs to have a $fogcolor.\n", pMaterialName );
		}
		if( !params[REFLECTENTITIES]->IsDefined() )
		{
			params[REFLECTENTITIES]->SetIntValue( 0 );
		}
		if( !params[REFLECTBLENDFACTOR]->IsDefined() )
		{
			params[REFLECTBLENDFACTOR]->SetFloatValue( 1.0f );
		}

		// HL2U: on Wii U SHADER_INIT_PARAMS sets $forcecheap, so both sides
		// take Valve's own forced-cheap route: the client renders no reflection
		// or refraction view (and, the material being opaque, does not draw the
		// world under the water in the main view either), and this shader draws
		// DrawCheapWater with bBlend false - opaque, lerp( $fogcolor, envmap
		// reflection, fresnel ). This avoids rendering extra views without
		// clipping planes, avoids black top surfaces, and eliminates GPU hangs.
		params[FORCECHEAP]->SetIntValue( 1 );
		params[FORCEEXPENSIVE]->SetIntValue( 0 );

		// Fallbacks for water need lightmaps usually
		if ( !params[NOLOWENDLIGHTMAP]->GetIntValue() )
		{
			SET_FLAGS2( MATERIAL_VAR2_LIGHTING_LIGHTMAP );
		}

		SET_FLAGS2( MATERIAL_VAR2_LIGHTING_LIGHTMAP );
		if( g_pConfig->UseBumpmapping() && params[NORMALMAP]->IsDefined() )
		{
			SET_FLAGS2( MATERIAL_VAR2_LIGHTING_BUMPED_LIGHTMAP );
		}
	}

	SHADER_FALLBACK
	{
		// HL2U: Valve returns "Water_DX81" below DX9; no DX8 water here.
		return 0;
	}

	SHADER_INIT
	{
		Assert( params[WATERDEPTH]->IsDefined() );

		if( params[REFRACTTEXTURE]->IsDefined() )
		{
			LoadTexture( REFRACTTEXTURE, TEXTUREFLAGS_SRGB );
		}
		if( params[REFLECTTEXTURE]->IsDefined() )
		{
			LoadTexture( REFLECTTEXTURE, TEXTUREFLAGS_SRGB );
		}
		if ( params[ENVMAP]->IsDefined() )
		{
			LoadCubeMap( ENVMAP, TEXTUREFLAGS_SRGB );
		}
		if ( params[NORMALMAP]->IsDefined() )
		{
			LoadBumpMap( NORMALMAP );
		}
		if( params[BASETEXTURE]->IsDefined() )
		{
			LoadTexture( BASETEXTURE, TEXTUREFLAGS_SRGB );
		}
	}

	// HL2U: CBaseVSShader::SetPixelShaderConstant( reg, var[, varW] ): a
	// colour/vector's components (w from a second var when given), or a
	// scalar splatted.
	void SetPixelShaderConstantFromVar( IShaderDynamicAPI *pShaderAPI, IMaterialVar **params,
										int nReg, int nVar, int nVarW = -1 )
	{
		float val[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		IMaterialVar *pVar = params[nVar];
		if ( pVar->GetType() == MATERIAL_VAR_TYPE_VECTOR )
			pVar->GetVecValue( val, 4 );
		else
			val[0] = val[1] = val[2] = val[3] = pVar->GetFloatValue();
		if ( nVarW >= 0 )
			val[3] = params[nVarW]->GetFloatValue();
		pShaderAPI->SetPixelShaderConstant( nReg, val, 1 );
	}

	void SetPixelShaderConstantGammaToLinear( IShaderDynamicAPI *pShaderAPI, IMaterialVar **params,
											  int nReg, int nVar, int nVarW = -1 )
	{
		float val[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
		IMaterialVar *pVar = params[nVar];
		if ( pVar->GetType() == MATERIAL_VAR_TYPE_VECTOR )
			pVar->GetVecValue( val, 4 );
		else
			val[0] = val[1] = val[2] = val[3] = pVar->GetFloatValue();
		val[0] = val[0] > 1.0f ? val[0] : GammaToLinear( val[0] );
		val[1] = val[1] > 1.0f ? val[1] : GammaToLinear( val[1] );
		val[2] = val[2] > 1.0f ? val[2] : GammaToLinear( val[2] );
		if ( nVarW >= 0 )
			val[3] = params[nVarW]->GetFloatValue();
		pShaderAPI->SetPixelShaderConstant( nReg, val, 1 );
	}

	// HL2U: DrawReflectionRefraction - Stage 2 full water shader.
	// Samples _rt_WaterRefraction (s0), _rt_WaterReflection (s1), and normal map (s2).
	inline void DrawReflectionRefraction( IMaterialVar **params, IShaderShadow* pShaderShadow,
										  IShaderDynamicAPI* pShaderAPI, bool bReflection, bool bRefraction )
	{
		SHADOW_STATE
		{
			SetInitialShadowState();

			if ( UsingEditor( params ) )
			{
				s_pShaderShadow->EnableCulling( false );
			}

			if ( bRefraction )
			{
				pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
				pShaderShadow->EnableSRGBRead( SHADER_SAMPLER0, true );
			}
			if ( bReflection )
			{
				pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );
				pShaderShadow->EnableSRGBRead( SHADER_SAMPLER1, true );
			}
			pShaderShadow->EnableTexture( SHADER_SAMPLER2, true );

			int fmt = VERTEX_POSITION | VERTEX_NORMAL | VERTEX_TANGENT_S | VERTEX_TANGENT_T;
			pShaderShadow->VertexShaderVertexFormat( fmt, 1, 0, 0 );

			Vector4D Scroll1;
			params[SCROLL1]->GetVecValue( Scroll1.Base(), 4 );
			const int nMultitexture = ( fabs( Scroll1.x ) > 0.0 ) ? 1 : 0;
			const int nAboveWater = params[ABOVEWATER]->GetIntValue() ? 1 : 0;

			int nStaticPixel = ( bRefraction ? 1 : 0 )
							 | ( bReflection ? 2 : 0 )
							 | ( nMultitexture << 2 )
							 | ( nAboveWater << 3 );

			pShaderShadow->SetVertexShader( "wiiu_water_vs", nStaticPixel );
			pShaderShadow->SetPixelShader( "wiiu_water_ps", nStaticPixel );

			FogToFogColor();

			pShaderShadow->EnableSRGBWrite( true );
		}
		DYNAMIC_STATE
		{
			pShaderAPI->SetDefaultState();

			if ( bRefraction )
			{
				BindTexture( SHADER_SAMPLER0, REFRACTTEXTURE, -1 );
			}
			if ( bReflection )
			{
				BindTexture( SHADER_SAMPLER1, REFLECTTEXTURE, -1 );
			}
			BindTexture( SHADER_SAMPLER2, NORMALMAP, BUMPFRAME );

			if ( bRefraction )
			{
				SetPixelShaderConstantGammaToLinear( pShaderAPI, params, 1, REFRACTTINT );
			}

			if ( bReflection )
			{
				SetPixelShaderConstantGammaToLinear( pShaderAPI, params, 2, REFLECTTINT );
			}

			SetPixelShaderConstantGammaToLinear( pShaderAPI, params, 4, FOGCOLOR );

			float c5[4] =
			{
				params[REFLECTAMOUNT]->GetFloatValue(),
				params[REFLECTAMOUNT]->GetFloatValue(),
				params[REFRACTAMOUNT]->GetFloatValue(),
				params[REFRACTAMOUNT]->GetFloatValue()
			};
			pShaderAPI->SetPixelShaderConstant( 5, c5, 1 );

			float flFogStart = params[FOGSTART]->GetFloatValue();
			float flFogEnd = params[FOGEND]->GetFloatValue();
			float c7[4] =
			{
				flFogStart,
				flFogEnd - flFogStart,
				1.0f,
				0.0f
			};
			pShaderAPI->SetPixelShaderConstant( 7, c7, 1 );

			wiiu_shader::SetVertexShaderTextureTransform( pShaderAPI, params,
				VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, BUMPTRANSFORM );

			if ( params[SCROLL1]->IsDefined() )
			{
				float curtime = pShaderAPI->CurrentTime();
				float vc0[4];
				float v0[4];
				params[SCROLL1]->GetVecValue( v0, 4 );
				vc0[0] = curtime * v0[0];
				vc0[1] = curtime * v0[1];
				params[SCROLL2]->GetVecValue( v0, 4 );
				vc0[2] = curtime * v0[0];
				vc0[3] = curtime * v0[1];
				pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_3, vc0, 1 );
			}

			pShaderAPI->SetVertexShaderIndex( 0 );
		}
		Draw();
	}

	inline void DrawCheapWater( IMaterialVar **params, IShaderShadow* pShaderShadow,
								IShaderDynamicAPI* pShaderAPI, bool bBlend, bool bRefraction )
	{
		SHADOW_STATE
		{
			SetInitialShadowState( );

			// In edit mode, use nocull
			if ( UsingEditor( params ) )
			{
				s_pShaderShadow->EnableCulling( false );
			}

			if( bBlend )
			{
				EnableAlphaBlending( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA );
			}
			// envmap
			pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
			// normal map
			pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );
			if( bRefraction && bBlend )
			{
				// refraction map (used for alpha)
				pShaderShadow->EnableTexture( SHADER_SAMPLER2, true );
			}
			// HL2U: no normalizing cube map on sampler 6 (see the header).
			int fmt = VERTEX_POSITION | VERTEX_NORMAL | VERTEX_TANGENT_S | VERTEX_TANGENT_T;
			pShaderShadow->VertexShaderVertexFormat( fmt, 1, 0, 0 );

			// HL2U: watercheap_vs20 (BLEND 0) with watercheap_ps20b's FRESNEL
			// and MULTITEXTURE combos as one static index. BLEND is 0 because
			// bBlend is !bForceCheap; REFRACTALPHA only matters under BLEND.
			Vector4D Scroll1;
			params[SCROLL1]->GetVecValue( Scroll1.Base(), 4 );
			const int nFresnel = ( params[NOFRESNEL]->GetIntValue() == 0 ) ? 1 : 0;
			const int nMultitexture = ( fabs( Scroll1.x ) > 0.0 ) ? 1 : 0;
			pShaderShadow->SetVertexShader( "wiiu_watercheap_vs", nFresnel + 2 * nMultitexture );
			pShaderShadow->SetPixelShader( "wiiu_watercheap_ps", nFresnel + 2 * nMultitexture );

			FogToFogColor();
		}
		DYNAMIC_STATE
		{
			pShaderAPI->SetDefaultState();

			if ( params[ENVMAP]->IsTexture() )
			{
				BindTexture( SHADER_SAMPLER0, ENVMAP, ENVMAPFRAME );
			}
			else
			{
				pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_NORMALIZATION_CUBEMAP );
			}

			if ( params[NORMALMAP]->IsTexture() )
			{
				BindTexture( SHADER_SAMPLER1, NORMALMAP, BUMPFRAME );
			}
			else
			{
				pShaderAPI->BindStandardTexture( SHADER_SAMPLER1, TEXTURE_NORMALMAP_FLAT );
			}

			if( bRefraction && bBlend )
			{
				BindTexture( SHADER_SAMPLER2, REFRACTTEXTURE, -1 );
			}

			// HL2U: Valve's c0; C4 here (the backend owns C0, see the header).
			SetPixelShaderConstantFromVar( pShaderAPI, params, 4, FOGCOLOR );

			float cheapWaterStartDistance = params[CHEAPWATERSTARTDISTANCE]->GetFloatValue();
			float cheapWaterEndDistance = params[CHEAPWATERENDDISTANCE]->GetFloatValue();
			float cheapWaterParams[4] =
			{
				(float)(cheapWaterStartDistance * VSHADER_VECT_SCALE),
				(float)(cheapWaterEndDistance * VSHADER_VECT_SCALE),
				(float)(PSHADER_VECT_SCALE / ( cheapWaterEndDistance - cheapWaterStartDistance )),
				cheapWaterStartDistance / ( cheapWaterEndDistance - cheapWaterStartDistance ),
			};
			pShaderAPI->SetPixelShaderConstant( 1, cheapWaterParams );

			if( g_pConfig->bShowSpecular && params[ENVMAP]->IsTexture() )
			{
				SetPixelShaderConstantFromVar( pShaderAPI, params, 2, REFLECTTINT, REFLECTBLENDFACTOR );
			}
			else
			{
				float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
				pShaderAPI->SetPixelShaderConstant( 2, zero );
			}

			pShaderAPI->SetPixelShaderFogParams( 3 );

			if( params[SCROLL1]->IsDefined())
			{
				float curtime=pShaderAPI->CurrentTime();
				float vc0[4];
				float v0[4];
				params[SCROLL1]->GetVecValue(v0,4);
				vc0[0]=curtime*v0[0];
				vc0[1]=curtime*v0[1];
				params[SCROLL2]->GetVecValue(v0,4);
				vc0[2]=curtime*v0[0];
				vc0[3]=curtime*v0[1];
				pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_3, vc0, 1 );
			}

			// HL2U: watercheap_vs20 and _ps20b's dynamic combos (HDRENABLED,
			// PIXELFOGTYPE) are both 0 here: one program per static index.
			pShaderAPI->SetVertexShaderIndex( 0 );
		}
		Draw();
	}

	SHADER_DRAW
	{
		// TODO: fit the cheap water stuff into the water shader so that we don't have to do
		// 2 passes.
#ifdef _X360
		bool bForceExpensive = false;
#else
		bool bForceExpensive = r_waterforceexpensive.GetBool();
#endif
		bool bForceCheap = (params[FORCECHEAP]->GetIntValue() != 0) || UsingEditor( params );
		if ( bForceCheap )
		{
			bForceExpensive = false;
		}
		else
		{
			bForceExpensive = bForceExpensive || (params[FORCEEXPENSIVE]->GetIntValue() != 0);
		}
		Assert( !( bForceCheap && bForceExpensive ) );

		bool bRefraction = params[REFRACTTEXTURE]->IsTexture();
#ifdef _X360
		bool bReflection = params[REFLECTTEXTURE]->IsTexture();
#else
		bool bReflection = bForceExpensive && params[REFLECTTEXTURE]->IsTexture();
#endif
		bool bDrewSomething = false;
		if ( !bForceCheap && ( bReflection || bRefraction ) )
		{
			bDrewSomething = true;
			DrawReflectionRefraction( params, pShaderShadow, pShaderAPI, bReflection, bRefraction );
		}

		// Use $decal to see if we are a decal or not. If we already drew reflection/refraction,
		// we don't draw cheap water unless fallback is needed.
		// Underwater bottom materials (abovewater 0) do not define $envmap, but DrawCheapWater
		// handles this cleanly by falling back to zero specular reflection.
		if( !bDrewSomething && !IS_FLAG_SET( MATERIAL_VAR_DECAL ) )
		{
			bDrewSomething = true;
			DrawCheapWater( params, pShaderShadow, pShaderAPI, !bForceCheap, bRefraction );
		}

		if( !bDrewSomething )
		{
			// Safe fallback pass to ensure snapshot verification succeeds and avoids purple checkerboard
			SHADOW_STATE
			{
				SetInitialShadowState();
				pShaderShadow->SetVertexShader( "wiiu_sprite_vs", 1 );
				pShaderShadow->SetPixelShader( "wiiu_sprite_ps", 1 );
			}
			DYNAMIC_STATE
			{
				pShaderAPI->SetDefaultState();
			}
			Draw();
		}
	}
END_SHADER

//-----------------------------------------------------------------------------
// This allows us to use a block labelled 'Water_DX9_HDR' in the water materials
//-----------------------------------------------------------------------------
BEGIN_INHERITED_SHADER( Water_DX9_HDR, Water_DX90,
			  "Help for Water_DX9_HDR" )

	SHADER_FALLBACK
	{
		if( g_pHardwareConfig->GetHDRType() == HDR_TYPE_NONE )
		{
			return "WATER_DX90";
		}
		return 0;
	}
END_INHERITED_SHADER

//-----------------------------------------------------------------------------
// HL2U: Valve's DX6-DX8.1 water shaders (water_dx60/80/81.cpp) are not built
// here. A material that names one directly gets the DX9 shader rather than
// the error material.
DEFINE_FALLBACK_SHADER( Water_DX60, Water_DX90 )
DEFINE_FALLBACK_SHADER( Water_DX70, Water_DX90 )
DEFINE_FALLBACK_SHADER( Water_DX80, Water_DX90 )
DEFINE_FALLBACK_SHADER( Water_DX81, Water_DX90 )
DEFINE_FALLBACK_SHADER( Water_dudv, Water_DX90 )
DEFINE_FALLBACK_SHADER( LightmappedReflective, Water_DX90 )
DEFINE_FALLBACK_SHADER( LightmappedReflective_DX90, Water_DX90 )

