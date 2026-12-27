//=============================================================================
// Eyes_dx9 and Teeth_DX9 - the faces of Half-Life 2's characters.
//
// HL2U. Valve's stdshaders/eyes_dx9.cpp + eyes_dx8_dx9_helper.cpp +
// eyes_vs20.fxc / eyes_ps2x.fxc, and teeth.cpp + teeth_vs20.fxc, on this
// backend. Until now they were aliased to VertexLitGeneric (wiiu_character.cpp
// kept the old note), which drew an eyeball's sclera and nothing else: blank
// white eyes.
//
// Eyes. $basetexture is the sclera; $iris is laid over it at coordinates the
// vertex shader projects from the world position (irisTC = ( dot( $irisu,
// (pos,1) ), dot( $irisv, (pos,1) ) )), with $irisu / $irisv set by
// StudioRender each draw from the eyeball's look direction (R_StudioDrawEyeball
// -> IMaterialVar::SetVecValue), so the iris tracks. The lighting normal is
// synthesised from the eyeball's centre ($eyeorigin, $eyeup), not read from the
// mesh. $glint is the EyeGlint render target, added on top.
// Programs: eyes{,skinned,weighted}.vsh (generated from the vertexlit ones by
// tools/gen_eyes_programs.py) + eyes.psh. Constants: vertex C48 eye origin,
// C49 eye up, C50/C51 iris U/V, C52/C53 glint U/V (SHADER_SPECIFIC_CONST_0..5,
// as Valve's); pixel C1.x the glint damping.
//
// Teeth. VertexLit with the lighting scaled by $illumfactor * saturate( dot(
// normal, $forward ) ) (teeth_vs20.fxc), done in teeth*.vsh before the gamma
// step; the pixel half is vertexlit.psh. Constant C48 = ( $forward, $illumfactor ).
//
// Differences from Valve, all deliberate:
//   - No flashlight pass (in the flashlight snapshot the eye draws its
//     base pass again, at the same depth; Valve adds the cookie), no $dilation
//     (Valve's own pixel shader has it commented out), no vertex-flex morph
//     (the engine path software-flexes: flexed vertices arrive in the stream).
//   - $halflambert is not honoured by the lighting loop (the shared vertexlit
//     lighting is Lambert only).
//   - No pixel fog / depth-to-alpha; the lerp-to-fog-colour by vertex fog
//     factor is the model shader's.
//   - Valve's sRGB texture reads and write are replaced by the port's
//     gamma-space convention (see eyes.psh): irises/sclera are gamma textures
//     and the vertex lighting is raised to 1/2.2.
//   - Valve's ambient-luminance glint damping is computed from the ambient cube
//     as DX8's GetAmbientLightCubeLuminance does.
//   - EyeRefract (not used by the 2004 HL2 models) chains through the VMT's
//     "Eyes_dx8" block into this same shader, so it draws the same eye.
//   - Eyeball (a dead shader in Valve, its fallback is Wireframe) keeps drawing
//     as VertexLitGeneric.
//=============================================================================

#include "shaderlib/cshader.h"
#include "materialsystem/ishadersystem_declarations.h"
#include "mathlib/mathlib.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( Eyes, Eyes_dx9 )

BEGIN_SHADER( Eyes_dx9, "Eyes: sclera, iris projected from the look direction, glint." )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( IRIS, SHADER_PARAM_TYPE_TEXTURE, "shadertest/BaseTexture", "iris texture" )
        SHADER_PARAM( IRISFRAME, SHADER_PARAM_TYPE_INTEGER, "0", "frame for the iris texture" )
        SHADER_PARAM( GLINT, SHADER_PARAM_TYPE_TEXTURE, "shadertest/BaseTexture", "glint texture" )
        SHADER_PARAM( EYEORIGIN, SHADER_PARAM_TYPE_VEC3, "[0 0 0]", "origin for the eyes" )
        SHADER_PARAM( EYEUP, SHADER_PARAM_TYPE_VEC3, "[0 0 1]", "up vector for the eyes" )
        SHADER_PARAM( IRISU, SHADER_PARAM_TYPE_VEC4, "[0 1 0 0 ]", "U projection vector for the iris" )
        SHADER_PARAM( IRISV, SHADER_PARAM_TYPE_VEC4, "[0 0 1 0]", "V projection vector for the iris" )
        SHADER_PARAM( GLINTU, SHADER_PARAM_TYPE_VEC4, "[0 1 0 0]", "U projection vector for the glint" )
        SHADER_PARAM( GLINTV, SHADER_PARAM_TYPE_VEC4, "[0 0 1 0]", "V projection vector for the glint" )
        SHADER_PARAM( DILATION, SHADER_PARAM_TYPE_FLOAT, "0", "Pupil dilation (0 is none, 1 is maximal)" )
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
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }
        if ( params[IRIS]->IsDefined() )
        {
            LoadTexture( IRIS );
        }
        if ( params[GLINT]->IsDefined() )
        {
            LoadTexture( GLINT );
        }
        if ( !params[DILATION]->IsDefined() )
        {
            params[DILATION]->SetFloatValue( 0.0f );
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

            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );   // sclera
            pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );   // iris
            pShaderShadow->EnableTexture( SHADER_SAMPLER2, true );   // glint

            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_NORMAL | VERTEX_COLOR,
                1, &nTexCoordDims, 0 );

            // Static 1 warps the model with the rest of Alyx (INTRO).
            pShaderShadow->SetVertexShader( "wiiu_eyes_vs", params[INTRO]->GetIntValue() ? 1 : 0 );
            pShaderShadow->SetPixelShader( "wiiu_eyes_ps", 0 );
        }

        DYNAMIC_STATE
        {
            if ( params[BASETEXTURE]->IsTexture() )
                BindTexture( SHADER_SAMPLER0, BASETEXTURE, FRAME );
            else
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );

            if ( params[IRIS]->IsTexture() )
                BindTexture( SHADER_SAMPLER1, IRIS, IRISFRAME );
            else
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER1, TEXTURE_BLACK );

            // $glint is _rt_eyeglint once StudioRender has set it; a material
            // that still carries the default placeholder has no glint to show.
            const bool bGlint = params[GLINT]->IsTexture();
            if ( bGlint )
                BindTexture( SHADER_SAMPLER2, GLINT );
            else
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER2, TEXTURE_BLACK );

            float v[6][4] = {};
            params[EYEORIGIN]->GetVecValue( v[0], 3 );
            params[EYEUP]->GetVecValue( v[1], 3 );
            params[IRISU]->GetVecValue( v[2], 4 );
            params[IRISV]->GetVecValue( v[3], 4 );
            params[GLINTU]->GetVecValue( v[4], 4 );
            params[GLINTV]->GetVecValue( v[5], 4 );
            // The vertex program projects ( position - eyeorigin ); fold the
            // origin into the constant term in double precision here.
            for ( int k = 2; k < 6; ++k )
            {
                v[k][3] = (float)( (double)v[k][3] + (double)v[k][0] * v[0][0] +
                                   (double)v[k][1] * v[0][1] + (double)v[k][2] * v[0][2] );
            }
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, &v[0][0], 6 );

            if ( params[INTRO]->GetIntValue() )
            {
                float timeVec[4] = { 0.0f, 0.0f, 0.0f, params[WARPPARAM]->GetFloatValue() };
                params[ENTITYORIGIN]->GetVecValue( timeVec, 3 );
                pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_6, timeVec, 1 );
            }

            // Valve: damp the glint to nothing in the dark.
            float flDamp = pShaderAPI->GetAmbientLightCubeLuminance();
            flDamp = flDamp < 0.0f ? 0.0f : ( flDamp > 1.0f ? 1.0f : flDamp );
            const float flDim = 0.01f;
            if ( flDamp > flDim )
                flDamp = 1.0f;
            else
                flDamp *= SimpleSplineRemapVal( flDamp, 0.0f, flDim, 0.0f, 1.0f );
            float ps1[4] = { bGlint ? flDamp : 0.0f, 0.0f, 0.0f, 0.0f };
            pShaderAPI->SetPixelShaderConstant( 1, ps1, 1 );

            int nBones = pShaderAPI->GetCurrentNumBones();
            if ( nBones > 3 )
                nBones = 3;
            pShaderAPI->SetVertexShaderIndex( nBones );
        }

        Draw();
    }

END_SHADER

// Eyes_DX8 is what an EyeRefract falls back to (wiiu_character.cpp); the VMT's
// "Eyes_dx8" block then supplies $basetexture and $iris.
DEFINE_FALLBACK_SHADER( Eyes_DX8, Eyes_dx9 )

//-----------------------------------------------------------------------------
// Teeth
//-----------------------------------------------------------------------------
DEFINE_FALLBACK_SHADER( Teeth, Teeth_DX9 )

BEGIN_SHADER( Teeth_DX9, "Teeth: vertex-lit, scaled by facing and $illumfactor." )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( ILLUMFACTOR, SHADER_PARAM_TYPE_FLOAT, "1", "Amount to darken or brighten the teeth" )
        SHADER_PARAM( FORWARD, SHADER_PARAM_TYPE_VEC3, "[1 0 0]", "Forward direction vector for teeth lighting" )
        SHADER_PARAM( BUMPMAP, SHADER_PARAM_TYPE_TEXTURE, "models/shadertest/shader1_normal", "bump map" )
        SHADER_PARAM( PHONGEXPONENT, SHADER_PARAM_TYPE_FLOAT, "100", "phong exponent" )
        SHADER_PARAM( INTRO, SHADER_PARAM_TYPE_BOOL, "0", "is teeth in the ep1 intro" )
        SHADER_PARAM( ENTITYORIGIN, SHADER_PARAM_TYPE_VEC3, "0.0", "center if the model in world space" )
        SHADER_PARAM( WARPPARAM, SHADER_PARAM_TYPE_FLOAT, "0.0", "animation param between 0 and 1" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        SET_FLAGS2( MATERIAL_VAR2_SUPPORTS_HW_SKINNING );
        // The engine only computes an ambient cube for a model one of whose
        // materials is vertex lit (see VertexLitGenericWiiU).
        SET_FLAGS2( MATERIAL_VAR2_LIGHTING_VERTEX_LIT );
        if ( !params[INTRO]->IsDefined() )
        {
            params[INTRO]->SetIntValue( 0 );
        }
    }

    SHADER_INIT
    {
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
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
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_NORMAL | VERTEX_COLOR,
                1, &nTexCoordDims, 0 );

            // Static 1 warps the model with the rest of Alyx (INTRO).
            pShaderShadow->SetVertexShader( "wiiu_teeth_vs", params[INTRO]->GetIntValue() ? 1 : 0 );
            pShaderShadow->SetPixelShader( "wiiu_teeth_ps", 0 );
        }

        DYNAMIC_STATE
        {
            if ( params[BASETEXTURE]->IsTexture() )
                BindTexture( SHADER_SAMPLER0, BASETEXTURE, FRAME );
            else
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );

            float lighting[4] = { 1.0f, 0.0f, 0.0f, 1.0f };
            params[FORWARD]->GetVecValue( lighting, 3 );
            lighting[3] = params[ILLUMFACTOR]->GetFloatValue();
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, lighting, 1 );

            if ( params[INTRO]->GetIntValue() )
            {
                float timeVec[4] = { 0.0f, 0.0f, 0.0f, params[WARPPARAM]->GetFloatValue() };
                params[ENTITYORIGIN]->GetVecValue( timeVec, 3 );
                pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_1, timeVec, 1 );
            }

            int nBones = pShaderAPI->GetCurrentNumBones();
            if ( nBones > 3 )
                nBones = 3;
            pShaderAPI->SetVertexShaderIndex( nBones );
        }

        Draw();
    }

END_SHADER
