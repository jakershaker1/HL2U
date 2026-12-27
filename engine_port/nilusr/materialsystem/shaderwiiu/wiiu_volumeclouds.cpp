//=============================================================================
// VolumeClouds - the storm over the Citadel in Episode Two's sky.
//
// Valve's stdshaders/volume_clouds.cpp + volume_clouds_helper.cpp, named by
// models/props_combine/combine_citadelcloud003 and combine_citadelcloudcenter.
// Three textures turning at different speeds, composited over ten parallax
// layers.
//
// Programs: volumeclouds{,skinned,weighted}.vsh and volumeclouds.psh, from
// tools/gen_volumeclouds_programs.py. Differences from Valve:
//   - The vertex program gets the sines and cosines of the three angles
//     instead of the angles (C48, C49).
//   - sRGB reads and the sRGB write are folded into the pixel program as gamma
//     2.0; the blend with the frame is in gamma space, as everywhere here.
//   - $refractamount is declared but unused, as in Valve's pixel shader.
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"
#include "mathlib/mathlib.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

BEGIN_SHADER( VolumeClouds, "Help for VolumeClouds" )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( TIME, SHADER_PARAM_TYPE_FLOAT, "0.0", "Needs CurrentTime Proxy" )
        SHADER_PARAM( REFRACTAMOUNT, SHADER_PARAM_TYPE_FLOAT, "0.1", "" )
        SHADER_PARAM( BASETEXTURE2, SHADER_PARAM_TYPE_TEXTURE, "", "Texture 2" )
        SHADER_PARAM( BASETEXTURE3, SHADER_PARAM_TYPE_TEXTURE, "", "Texture 3" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        SET_FLAGS2( MATERIAL_VAR2_SUPPORTS_HW_SKINNING );
        SET_FLAGS2( MATERIAL_VAR2_NEEDS_TANGENT_SPACES );
        SET_FLAGS( MATERIAL_VAR_TRANSLUCENT );
        if ( !params[TIME]->IsDefined() )
        {
            params[TIME]->SetFloatValue( 0.0f );
        }
    }

    SHADER_FALLBACK
    {
        return 0;
    }

    SHADER_INIT
    {
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }
        if ( params[BASETEXTURE2]->IsDefined() )
        {
            LoadTexture( BASETEXTURE2 );
        }
        if ( params[BASETEXTURE3]->IsDefined() )
        {
            LoadTexture( BASETEXTURE3 );
        }
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER2, true );

            pShaderShadow->SetVertexShader( "wiiu_volumeclouds_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_volumeclouds_ps", 0 );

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
            BindTexture( SHADER_SAMPLER0, BASETEXTURE );
            BindTexture( SHADER_SAMPLER1, BASETEXTURE2 );
            BindTexture( SHADER_SAMPLER2, BASETEXTURE3 );

            const float flParamTime = params[TIME]->GetFloatValue();
            const float flTime = flParamTime > 0.0f ? flParamTime : pShaderAPI->CurrentTime();
            const float flAngle = flTime * 0.065f;

            // Inner 4x, middle 2x, outer 1x.
            float c[8] = { 0.0f };
            SinCos( fmodf( flAngle * 4.0f, 2.0f * M_PI_F ), &c[1], &c[0] );
            SinCos( fmodf( flAngle * 2.0f, 2.0f * M_PI_F ), &c[3], &c[2] );
            SinCos( fmodf( flAngle, 2.0f * M_PI_F ), &c[5], &c[4] );
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, c, 2 );

            pShaderAPI->SetVertexShaderIndex( wiiu_shader::SkinningCombo( pShaderAPI ) );
        }

        Draw();
    }

END_SHADER
