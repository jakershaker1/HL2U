//=============================================================================
// EyeRefract - the single, textured, glossy eye of the Vortigaunt.
//
// HL2U (R20-E). Valve's stdshaders/eye_refract.cpp + eye_refract_vs20.fxc /
// eye_refract_ps2x.fxc. models/vortigaunt/{vort_eye,upmideyeball,uplefteyeball,
// uprighteyeball}.vmt all use it: $iris is the whole eye (a red eyeball with a
// glowing orange iris, new_vort_eye.vtf), not an iris to lay over a sclera.
// Until now it fell back through the VMT's Eyes_dx8 block to the Eyes shader,
// which draws eyeball.vtf (the dark veined sclera) with pupil.vtf over it - a
// different, much duller eye than the DX9 PC game's.
//
// Programs: the Eyes vertex programs (eyes*.vsh - same skinning, same iris
// projection, same bent lighting normal; Valve's refract vertex shader bends the
// normal by the eye-socket left vector = normalize( -irisU.xyz ), which is the
// slot Eyes fills with $eyeup) and eyerefract.psh. Constants: vertex C48
// eye origin, C49 the socket left vector, C50/C51 the iris projection (with
// the eye origin folded into the constant term, as in wiiu_eyes.cpp); pixel
// C1.y the pupil dilation scale, C2.rgb the ambient-occlusion colour.
//
// Simplifications (eyerefract.psh): no sphere ray cast / texkill, no parallax,
// no cornea normal map or iris-facing highlight, no $envmap reflection and no
// specular highlights, no flashlight, no $lightwarptexture, no cloak/emissive
// passes. The iris colour, its cornea noise, the pupil dilation and the
// ambient-occlusion tint are Valve's.
//=============================================================================

#include "shaderlib/cshader.h"
#include "materialsystem/ishadersystem_declarations.h"
#include "mathlib/mathlib.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

BEGIN_SHADER( EyeRefract, "Eye with a textured iris, dilation and ambient-occlusion tint." )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( IRIS, SHADER_PARAM_TYPE_TEXTURE, "shadertest/BaseTexture", "iris texture" )
        SHADER_PARAM( IRISFRAME, SHADER_PARAM_TYPE_INTEGER, "0", "frame for the iris texture" )
        SHADER_PARAM( CORNEATEXTURE, SHADER_PARAM_TYPE_TEXTURE, "shadertest/BaseTexture", "cornea texture" )
        SHADER_PARAM( AMBIENTOCCLTEXTURE, SHADER_PARAM_TYPE_TEXTURE, "shadertest/BaseTexture", "reflection texture" )
        SHADER_PARAM( ENVMAP, SHADER_PARAM_TYPE_TEXTURE, "shadertest/shadertest_env", "envmap" )
        SHADER_PARAM( EYEORIGIN, SHADER_PARAM_TYPE_VEC3, "[0 0 0]", "origin for the eyes" )
        SHADER_PARAM( IRISU, SHADER_PARAM_TYPE_VEC4, "[0 1 0 0 ]", "U projection vector for the iris" )
        SHADER_PARAM( IRISV, SHADER_PARAM_TYPE_VEC4, "[0 0 1 0]", "V projection vector for the iris" )
        SHADER_PARAM( DILATION, SHADER_PARAM_TYPE_FLOAT, "0", "Pupil dilation (0 is none, 1 is maximal)" )
        SHADER_PARAM( GLOSSINESS, SHADER_PARAM_TYPE_FLOAT, "1", "Glossiness of eye (1 is default, 0 is not glossy at all)" )
        SHADER_PARAM( SPHERETEXKILLCOMBO, SHADER_PARAM_TYPE_BOOL, "1", "texkill pixels not on sphere" )
        SHADER_PARAM( RAYTRACESPHERE, SHADER_PARAM_TYPE_BOOL, "1", "Raytrace sphere" )
        SHADER_PARAM( PARALLAXSTRENGTH, SHADER_PARAM_TYPE_FLOAT, "1", "Parallax strength" )
        SHADER_PARAM( CORNEABUMPSTRENGTH, SHADER_PARAM_TYPE_FLOAT, "1", "Cornea strength" )
        SHADER_PARAM( AMBIENTOCCLCOLOR, SHADER_PARAM_TYPE_VEC3, "[1 1 1]", "Ambient occlusion color" )
        SHADER_PARAM( EYEBALLRADIUS, SHADER_PARAM_TYPE_FLOAT, "0", "Eyeball radius for ray casting" )
        SHADER_PARAM( INTRO, SHADER_PARAM_TYPE_BOOL, "0", "is eyes in the ep1 intro" )
        SHADER_PARAM( ENTITYORIGIN, SHADER_PARAM_TYPE_VEC3, "0.0", "center if the model in world space" )
        SHADER_PARAM( WARPPARAM, SHADER_PARAM_TYPE_FLOAT, "0.0", "animation param between 0 and 1" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        SET_FLAGS2( MATERIAL_VAR2_SUPPORTS_HW_SKINNING );
        SET_FLAGS2( MATERIAL_VAR2_LIGHTING_VERTEX_LIT );

        if ( !params[INTRO]->IsDefined() )
        {
            params[INTRO]->SetIntValue( 0 );
        }
    }

    SHADER_INIT
    {
        if ( params[IRIS]->IsDefined() )
        {
            LoadTexture( IRIS );
        }
        if ( params[AMBIENTOCCLTEXTURE]->IsDefined() )
        {
            LoadTexture( AMBIENTOCCLTEXTURE );
        }
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableDepthTest( true );
            pShaderShadow->DepthFunc( SHADER_DEPTHFUNC_NEAREROREQUAL );
            pShaderShadow->EnableDepthWrites( true );
            pShaderShadow->EnableCulling( true );
            pShaderShadow->EnableAlphaTest( false );
            pShaderShadow->EnableBlending( false );

            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );   // iris
            pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );   // ambient occlusion

            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_NORMAL | VERTEX_COLOR,
                1, &nTexCoordDims, 0 );

            pShaderShadow->SetVertexShader( "wiiu_eyerefract_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_eyerefract_ps", 0 );
        }

        DYNAMIC_STATE
        {
            if ( params[IRIS]->IsTexture() )
                BindTexture( SHADER_SAMPLER0, IRIS, IRISFRAME );
            else
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );

            if ( params[AMBIENTOCCLTEXTURE]->IsTexture() )
                BindTexture( SHADER_SAMPLER1, AMBIENTOCCLTEXTURE );
            else
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER1, TEXTURE_WHITE );

            float v[6][4] = {};
            params[EYEORIGIN]->GetVecValue( v[0], 3 );
            params[IRISU]->GetVecValue( v[2], 4 );
            params[IRISV]->GetVecValue( v[3], 4 );

            // The eye-socket left vector bends the lighting normal (Valve's
            // vertex shader: normalize( -g_vIrisProjectionU.xyz )).
            double len = sqrt( (double)v[2][0] * v[2][0] + (double)v[2][1] * v[2][1] + (double)v[2][2] * v[2][2] );
            if ( len > 1e-6 )
            {
                v[1][0] = (float)( -v[2][0] / len );
                v[1][1] = (float)( -v[2][1] / len );
                v[1][2] = (float)( -v[2][2] / len );
            }

            // The vertex program projects ( position - eyeorigin ).
            for ( int k = 2; k < 4; ++k )
            {
                v[k][3] = (float)( (double)v[k][3] + (double)v[k][0] * v[0][0] +
                                   (double)v[k][1] * v[0][1] + (double)v[k][2] * v[0][2] );
            }
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, &v[0][0], 6 );

            float flDilation = params[DILATION]->GetFloatValue();
            flDilation = flDilation < 0.0f ? 0.0f : ( flDilation > 1.0f ? 1.0f : flDilation );
            float ps1[4] = { 0.0f, flDilation * 2.5f - 1.25f, 0.0f, 0.0f };
            pShaderAPI->SetPixelShaderConstant( 1, ps1, 1 );

            float ps2[4] = { 1.0f, 1.0f, 1.0f, 0.0f };
            params[AMBIENTOCCLCOLOR]->GetVecValue( ps2, 3 );
            pShaderAPI->SetPixelShaderConstant( 2, ps2, 1 );

            int nBones = pShaderAPI->GetCurrentNumBones();
            if ( nBones > 3 )
                nBones = 3;
            pShaderAPI->SetVertexShaderIndex( nBones );
        }

        Draw();
    }

END_SHADER
