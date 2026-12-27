//=============================================================================
// Aftershock - the Combine sphere of Episode Two (models/props_combine/sphere).
//
// Valve's stdshaders/aftershock.cpp + aftershock_helper.cpp: the frame behind
// the model, bent by two scrolling normal-map layers, blurred and tinted.
//
// Programs: aftershock{,skinned,weighted}.vsh and aftershock.psh, from
// tools/gen_aftershock_programs.py. Differences from Valve:
//   - Pixel constants sit one register higher (C0 is the fog colour) and
//     1 / (ground max - ground min) is computed here.
//   - sRGB reads and the sRGB write are folded into the pixel program as gamma
//     2.0; the blend with the frame is in gamma space, as everywhere here.
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"
#include "mathlib/vmatrix.h"
#include "../stdshaders/aftershock_helper.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( Aftershock, Aftershock_dx9 )

BEGIN_SHADER( Aftershock_dx9, "Aftershock" )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( COLORTINT, SHADER_PARAM_TYPE_COLOR, "[1 1 1]", "Color tint" )
        SHADER_PARAM( REFRACTAMOUNT, SHADER_PARAM_TYPE_FLOAT, "2", "" )

        SHADER_PARAM( NORMALMAP, SHADER_PARAM_TYPE_TEXTURE, "models/shadertest/shader1_normal", "normal map" )
        SHADER_PARAM( BUMPFRAME, SHADER_PARAM_TYPE_INTEGER, "0", "frame number for $bumpmap" )
        SHADER_PARAM( BUMPTRANSFORM, SHADER_PARAM_TYPE_MATRIX, "center .5 .5 scale 1 1 rotate 0 translate 0 0", "$bumpmap texcoord transform" )

        SHADER_PARAM( SILHOUETTETHICKNESS, SHADER_PARAM_TYPE_FLOAT, "1", "" )
        SHADER_PARAM( SILHOUETTECOLOR, SHADER_PARAM_TYPE_COLOR, "[1 1 1]", "Silhouette color tint" )
        SHADER_PARAM( GROUNDMIN, SHADER_PARAM_TYPE_FLOAT, "1", "" )
        SHADER_PARAM( GROUNDMAX, SHADER_PARAM_TYPE_FLOAT, "1", "" )
        SHADER_PARAM( BLURAMOUNT, SHADER_PARAM_TYPE_FLOAT, "1", "" )

        SHADER_PARAM( TIME, SHADER_PARAM_TYPE_FLOAT, "0.0", "Needs CurrentTime Proxy" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        // Set material flags
        SET_FLAGS2( MATERIAL_VAR2_SUPPORTS_HW_SKINNING );
        SET_FLAGS2( MATERIAL_VAR2_NEEDS_TANGENT_SPACES );

        SET_FLAGS( MATERIAL_VAR_TRANSLUCENT );
        SET_FLAGS2( MATERIAL_VAR2_NEEDS_POWER_OF_TWO_FRAME_BUFFER_TEXTURE );

        // Set material parameter default values
        SET_PARAM_FLOAT_IF_NOT_DEFINED( REFRACTAMOUNT, kDefaultRefractAmount );
        SET_PARAM_VEC_IF_NOT_DEFINED( COLORTINT, kDefaultColorTint, 4 );
        SET_PARAM_INT_IF_NOT_DEFINED( BUMPFRAME, 0 );
        SET_PARAM_FLOAT_IF_NOT_DEFINED( SILHOUETTETHICKNESS, kDefaultSilhouetteThickness );
        SET_PARAM_VEC_IF_NOT_DEFINED( SILHOUETTECOLOR, kDefaultSilhouetteColor, 4 );
        SET_PARAM_FLOAT_IF_NOT_DEFINED( GROUNDMIN, kDefaultGroundMin );
        SET_PARAM_FLOAT_IF_NOT_DEFINED( GROUNDMAX, kDefaultGroundMax );
        SET_PARAM_FLOAT_IF_NOT_DEFINED( BLURAMOUNT, kDefaultBlurAmount );
        SET_PARAM_FLOAT_IF_NOT_DEFINED( TIME, 0.0f );
    }

    SHADER_FALLBACK
    {
        return 0;
    }

    SHADER_INIT
    {
        if ( params[NORMALMAP]->IsDefined() )
        {
            LoadTexture( NORMALMAP );
        }
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );	// Refraction texture
            pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );	// Bump

            pShaderShadow->SetVertexShader( "wiiu_aftershock_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_aftershock_ps", 0 );

            // Valve asks for a compressed format, which carries the tangent
            // with the normal; uncompressed, it is the userdata.
            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION | VERTEX_NORMAL,
                                                     1, &nTexCoordDims, 4 );

            EnableAlphaBlending( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA );
            pShaderShadow->EnableAlphaWrites( false );
        }

        DYNAMIC_STATE
        {
            wiiu_shader::SetVertexShaderTextureTransform( pShaderAPI, params,
                VERTEX_SHADER_SHADER_SPECIFIC_CONST_1, BUMPTRANSFORM );

            // Time % 1000
            float vTime[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            const float flParamTime = params[TIME]->GetFloatValue();
            vTime[0] = flParamTime > 0.0f ? flParamTime : pShaderAPI->CurrentTime();
            vTime[0] -= (float)( (int)( vTime[0] / 1000.0f ) ) * 1000.0f;
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, vTime, 1 );

            pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_FRAME_BUFFER_FULL_TEXTURE_0 );
            if ( params[NORMALMAP]->IsTexture() )
            {
                BindTexture( SHADER_SAMPLER1, NORMALMAP, BUMPFRAME );
            }
            else
            {
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER1, TEXTURE_NORMALMAP_FLAT );
            }

            const float c7[4] = { params[BLURAMOUNT]->GetFloatValue(),
                                  params[REFRACTAMOUNT]->GetFloatValue(), 0.0f, vTime[0] };
            pShaderAPI->SetPixelShaderConstant( 7, c7, 1 );

            float c8[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
            params[COLORTINT]->GetVecValue( c8, 3 );
            pShaderAPI->SetPixelShaderConstant( 8, c8, 1 );

            float c9[4] = { 0.0f };
            params[SILHOUETTECOLOR]->GetVecValue( c9, 3 );
            c9[3] = params[SILHOUETTETHICKNESS]->GetFloatValue();
            pShaderAPI->SetPixelShaderConstant( 9, c9, 1 );

            float c10[4] = { params[GROUNDMIN]->GetFloatValue(),
                             params[GROUNDMAX]->GetFloatValue(), 0.0f, 0.0f };
            const float flGroundRange = c10[1] - c10[0];
            c10[2] = ( flGroundRange != 0.0f ) ? 1.0f / flGroundRange : 1e6f;
            pShaderAPI->SetPixelShaderConstant( 10, c10, 1 );

            // The first two rows of the ViewProj matrix
            VMatrix mView, mProj;
            pShaderAPI->GetMatrix( MATERIAL_VIEW, mView.m[0] );
            pShaderAPI->GetMatrix( MATERIAL_PROJECTION, mProj.m[0] );
            VMatrix mViewProj = mView * mProj;
            mViewProj = mViewProj.Transpose3x3();
            pShaderAPI->SetPixelShaderConstant( 1, mViewProj.m[0], 2 );

            pShaderAPI->SetVertexShaderIndex( wiiu_shader::SkinningCombo( pShaderAPI ) );
        }

        Draw();
    }

END_SHADER
