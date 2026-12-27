//=============================================================================
// VortWarp_DX9 - Episode One's purple Vortigaunts, and the Alyx of its opening
// (Valve's vortwarp_dx9.cpp).
//
// The bump-mapped VertexLitGeneric plus a glow read through a scrolling flow
// map, and a vertex warp by $warpparam (0 gone, 1 the plain model) about
// $entityorigin; the EntityOrigin and MaterialModify proxies drive both. See
// tools/gen_vortwarp_programs.py for the maths.
//
// Not here: $envmap (no VortWarp material has one). $phong and $rimlight are
// ignored, as in Valve's.
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( VortWarp, VortWarp_DX9 )

BEGIN_SHADER( VortWarp_DX9, "Help for VortWarp_DX9" )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( SELFILLUMTINT, SHADER_PARAM_TYPE_COLOR, "[1 1 1]", "Self-illumination tint" )
        SHADER_PARAM( ENVMAPMASK, SHADER_PARAM_TYPE_TEXTURE, "shadertest/shadertest_envmask", "envmap mask" )
        SHADER_PARAM( BUMPMAP, SHADER_PARAM_TYPE_TEXTURE, "models/shadertest/shader1_normal", "bump map" )
        SHADER_PARAM( BUMPFRAME, SHADER_PARAM_TYPE_INTEGER, "0", "frame number for $bumpmap" )
        SHADER_PARAM( ENTITYORIGIN, SHADER_PARAM_TYPE_VEC3, "0.0", "center if the model in world space" )
        SHADER_PARAM( WARPPARAM, SHADER_PARAM_TYPE_FLOAT, "0.0", "animation param between 0 and 1" )
        SHADER_PARAM( FLOWMAP, SHADER_PARAM_TYPE_TEXTURE, "", "flow map" )
        SHADER_PARAM( SELFILLUMMAP, SHADER_PARAM_TYPE_TEXTURE, "", "self-illumination map" )
        SHADER_PARAM( UNLIT, SHADER_PARAM_TYPE_BOOL, "", "" )
        SHADER_PARAM( ALPHATESTREFERENCE, SHADER_PARAM_TYPE_FLOAT, "0.0", "" )
        SHADER_PARAM( FLASHLIGHTNOLAMBERT, SHADER_PARAM_TYPE_INTEGER, "0", "Flashlight pass sets N.L=1.0" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        if ( !params[BUMPMAP]->IsDefined() )
        {
            params[BUMPMAP]->SetStringValue( "dev/flat_normal" );
        }
        if ( !params[UNLIT]->IsDefined() )
        {
            params[UNLIT]->SetIntValue( 0 );
        }
        if ( !params[SELFILLUMTINT]->IsDefined() )
        {
            params[SELFILLUMTINT]->SetVecValue( 0.0f, 0.0f, 0.0f, 0.0f );
        }
        SET_FLAGS2( MATERIAL_VAR2_SUPPORTS_HW_SKINNING );
        SET_FLAGS2( MATERIAL_VAR2_LIGHTING_VERTEX_LIT );
        SET_FLAGS2( MATERIAL_VAR2_NEEDS_TANGENT_SPACES );
    }

    SHADER_INIT
    {
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }
        LoadBumpMap( BUMPMAP );
        SET_FLAGS2( MATERIAL_VAR2_DIFFUSE_BUMPMAPPED_MODEL );
        if ( params[FLOWMAP]->IsDefined() )
        {
            LoadTexture( FLOWMAP );
        }
        if ( params[SELFILLUMMAP]->IsDefined() )
        {
            LoadTexture( SELFILLUMMAP );
        }
    }

#include "wiiu_modelflashlight.inl"

    SHADER_DRAW
    {
        if ( UsingFlashlight( params ) )
        {
            // That pass has no warp, so a model being warped goes without.
            DrawModelFlashlight( params, pShaderAPI, pShaderShadow,
                                 IsSnapshotting() || params[WARPPARAM]->GetFloatValue() >= 1.0f );
            return;
        }

        const bool bBlend = TextureIsTranslucent( BASETEXTURE, true ) && !IS_FLAG_SET( MATERIAL_VAR_ADDITIVE );

        SHADOW_STATE
        {
            SetInitialShadowState();
            pShaderShadow->EnableAlphaTest( IS_FLAG_SET( MATERIAL_VAR_ALPHATEST ) );
            if ( params[ALPHATESTREFERENCE]->GetFloatValue() > 0.0f )
            {
                pShaderShadow->AlphaFunc( SHADER_ALPHAFUNC_GEQUAL, params[ALPHATESTREFERENCE]->GetFloatValue() );
            }
            SetDefaultBlendingShadowState( BASETEXTURE, true );

            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER2, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER3, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER6, true );

            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_NORMAL | VERTEX_COLOR,
                1, &nTexCoordDims, 4 /* tangent S */ );

            pShaderShadow->SetVertexShader( "wiiu_vortwarp_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_vortwarp_ps", 0 );

            DefaultFog();

            // The alpha of an opaque model marks it for a $masked Refract.
            pShaderShadow->EnableAlphaWrites( !bBlend );
        }

        DYNAMIC_STATE
        {
            if ( params[BASETEXTURE]->IsTexture() )
                BindTexture( SHADER_SAMPLER0, BASETEXTURE, FRAME );
            else
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );

            if ( params[BUMPMAP]->IsTexture() && !g_pConfig->m_bFastNoBump )
                BindTexture( SHADER_SAMPLER3, BUMPMAP, BUMPFRAME );
            else
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER3, TEXTURE_NORMALMAP_FLAT );

            const bool bGlow = params[FLOWMAP]->IsTexture() && params[SELFILLUMMAP]->IsTexture();
            if ( bGlow )
            {
                BindTexture( SHADER_SAMPLER2, FLOWMAP, -1 );
                BindTexture( SHADER_SAMPLER6, SELFILLUMMAP, -1 );
            }
            else
            {
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER2, TEXTURE_BLACK );
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER6, TEXTURE_BLACK );
            }

            wiiu_shader::SetVertexShaderTextureTransform( pShaderAPI, params,
                VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, BASETEXTURETRANSFORM );

            const float flWarp = params[WARPPARAM]->GetFloatValue();
            float timeVec[4] = { 0.0f, 0.0f, 0.0f, flWarp };
            params[ENTITYORIGIN]->GetVecValue( timeVec, 3 );
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_4, timeVec, 1 );

            float c1[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            if ( bGlow )
            {
                params[SELFILLUMTINT]->GetVecValue( c1, 3 );
            }
            pShaderAPI->SetPixelShaderConstant( 1, c1, 1 );

            // The map repeats, so only the fraction of the scroll matters.
            const float flTime = pShaderAPI->CurrentTime();
            const float flUnlit = params[UNLIT]->GetIntValue() ? 1.0f : 0.0f;
            const float c2[4] = { fmodf( 0.11f * flTime, 1.0f ), fmodf( 0.124f * flTime, 1.0f ),
                                  flUnlit, 1.0f - flUnlit };
            pShaderAPI->SetPixelShaderConstant( 2, c2, 1 );

            // Opaque: 1, or 0 while warping in, so a $masked Refract can pick it out.
            const bool bWarpingIn = flWarp > 0.0f && flWarp < 1.0f;
            const float c3[4] = { bBlend ? 1.0f : 0.0f, ( bBlend || bWarpingIn ) ? 0.0f : 1.0f, 0.0f, 0.0f };
            pShaderAPI->SetPixelShaderConstant( 3, c3, 1 );

            const float c4[4] = { IS_FLAG_SET( MATERIAL_VAR_HALFLAMBERT ) ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f };
            pShaderAPI->SetPixelShaderConstant( 4, c4, 1 );

            pShaderAPI->SetPixelShaderStateAmbientLightCube( 5 );

            float c11[4];
            ComputeModulationColor( c11 );
            for ( int i = 0; i < 3; ++i )
            {
                c11[i] = powf( MAX( c11[i], 0.0f ), 2.2f );
            }
            pShaderAPI->SetPixelShaderConstant( 11, c11, 1 );

            pShaderAPI->CommitPixelShaderLighting( 13 );

            pShaderAPI->SetVertexShaderIndex( wiiu_shader::SkinningCombo( pShaderAPI ) );
        }

        Draw();
    }

END_SHADER

DEFINE_FALLBACK_SHADER( VortWarp_DX8, VortWarp_DX9 )
DEFINE_FALLBACK_SHADER( VortWarp_DX7, VortWarp_DX9 )
