//=============================================================================
// ParticleSphere_DX9 - env_smokestack's lit smoke billboards.
//
// Valve's stdshaders/particlesphere_dx9.cpp. One HL2 material names it
// (particle/smokestack, drawn by the smokestack entity's particle code with a
// ParticleSphereProxy that fills $light_position and $light_color): a
// billboard textured with a sphere normal map, lit by a single directional
// light rotated into the billboard's own frame, blended with
// SRC_ALPHA / ONE_MINUS_SRC_ALPHA and no depth write.
//
// Programs: particlesphere.vsh and particlesphere.psh, transcribed from
// particlesphere_vs20.fxc and particlesphere_ps2x.fxc (the headers say what the
// arithmetic is). Render state is Valve's.
//
// Differences from Valve:
//   - The output colour is raised to 1/2.2 in the pixel shader, standing in for
//     the sRGB framebuffer write this backend does not have.
//   - $depthblend ("soft particles") is forced off, as Valve forces it off on
//     hardware without pixel shader 2b, which this backend reports.
//   - No fog (FogToFogColor kept as Valve's statement of intent).
//   - Valve falls back to UnlitGeneric_DX6 for a material without $bumpmap; the
//     one HL2 material has one.
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( ParticleSphere, ParticleSphere_DX9 )

BEGIN_SHADER_FLAGS( ParticleSphere_DX9, "Help for BumpmappedEnvMap", SHADER_NOT_EDITABLE )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( DEPTHBLEND, SHADER_PARAM_TYPE_INTEGER, "0", "fade at intersection boundaries" )
        SHADER_PARAM( DEPTHBLENDSCALE, SHADER_PARAM_TYPE_FLOAT, "50.0", "Amplify or reduce DEPTHBLEND fading. Lower values make harder edges." )
        SHADER_PARAM( USINGPIXELSHADER, SHADER_PARAM_TYPE_BOOL, "0", "Tells to client code whether the shader is using DX8 vertex/pixel shaders or not" )
        SHADER_PARAM( BUMPMAP, SHADER_PARAM_TYPE_TEXTURE, "models/shadertest/shader1_normal", "bumpmap" )
        SHADER_PARAM( LIGHTS, SHADER_PARAM_TYPE_FOURCC, "", "array of lights" )
        SHADER_PARAM( LIGHT_POSITION, SHADER_PARAM_TYPE_VEC3, "0 0 0", "This is the directional light position." )
        SHADER_PARAM( LIGHT_COLOR, SHADER_PARAM_TYPE_VEC3, "1 1 1", "This is the directional light color." )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        // Soft particles need pixel shader 2b; see the header.
        params[DEPTHBLEND]->SetIntValue( 0 );
        if ( !params[DEPTHBLENDSCALE]->IsDefined() )
        {
            params[DEPTHBLENDSCALE]->SetFloatValue( 50.0f );
        }
    }

    SHADER_INIT
    {
        params[USINGPIXELSHADER]->SetIntValue( true );
        LoadBumpMap( BUMPMAP );
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            int tCoordDimensions[] = { 2 };
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_COLOR, 1, tCoordDimensions, 0 );

            pShaderShadow->EnableBlending( true );
            pShaderShadow->BlendFunc( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA );
            pShaderShadow->EnableDepthWrites( false );

            pShaderShadow->SetVertexShader( "wiiu_particlesphere_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_particlesphere_ps", 0 );

            FogToFogColor();
        }

        DYNAMIC_STATE
        {
            BindTexture( SHADER_SAMPLER0, BUMPMAP );

            float vLightPosition[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            if ( params[LIGHT_POSITION]->IsDefined() )
            {
                params[LIGHT_POSITION]->GetVecValue( vLightPosition, 3 );
            }
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, vLightPosition, 1 );

            float f[3] = { 1.0f, 1.0f, 1.0f };
            if ( params[LIGHT_COLOR]->IsDefined() )
            {
                params[LIGHT_COLOR]->GetVecValue( f, 3 );
            }
            float flScale = max( f[0], max( f[1], f[2] ) );
            if ( flScale < 0.01f )
            {
                flScale = 0.01f;
            }

            // The colour as a 0..1 hue, and the intensity separately: the
            // vertex shader scales the one by a falloff of the other.
            float vLightColor[4] = { f[0] / flScale, f[1] / flScale, f[2] / flScale, 0.0f };
            float vScaleVec[4] = { flScale, flScale, flScale, 0.0f };
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_1, vLightColor, 1 );
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_2, vScaleVec, 1 );
        }

        Draw();
    }

END_SHADER
