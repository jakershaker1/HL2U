//=============================================================================
// Shadow - the projected blob shadow.
//
// Valve's stdshaders/shadow.cpp. decals/simpleshadow, the material
// ClientShadowMgr uses for a cheap shadow (a soft dark disc under an entity,
// m_SimpleShadow in clientshadowmgr.cpp), and the material the render-to-
// texture shadows are projected with, both name it.
//
// What it draws: the base texture's alpha is the shadow's coverage. Five taps
// - the texel and four neighbours one texel away - are averaged for a soft
// edge, the vertex alpha is subtracted from that to fade the shadow with
// distance, and the result is a lerp from white to $color by the coverage.
// The blend is ZERO, SRC_COLOR, i.e. framebuffer * result: white leaves the
// world alone and the shadow colour darkens it.
//
// Programs: shadow.vsh and shadow.psh. Render state is Valve's, via
// CBaseShader::EnableAlphaBlending - blend on, and the depth writes it turns
// off so a shadow does not occlude what is drawn after it.
//
// Differences from Valve, all in how the colour is computed (see shadow.psh):
//   - No hardware sRGB read/write: $color is converted GammaToLinear in C1, and
//     shadow.psh encodes the blended shadow factor via pow(1/2.2) so the
//     ZERO, SRC_COLOR framebuffer multiply matches Valve's EnableSRGBWrite(true).
//   - Vertex fog instead of pixel fog: shadow.vsh passes vertex fog in T0.z
//     and shadow.psh scales coverage by fog^4.
//   - The jitter offsets are added in the pixel shader, not the vertex shader.
//     Same texture coordinates.
//   - The SHADER_FALLBACK to Shadow_DX8 below DX 9.0 is not provided: this
//     backend reports DX 9.0 and the DX8 shader is not in the port.
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

BEGIN_SHADER_FLAGS( Shadow, "Help for Shadow", SHADER_NOT_EDITABLE )

    BEGIN_SHADER_PARAMS
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        // The alpha blending state must be either
        //     Src Color * Dst Color + Dst Color * 0       (src = C*A + 1-A)
        // or
        //     Src Color * Dst Color + Dst Color * (1 - Src Alpha)
        //                                                  (src = C*A, alpha = A)
        // Valve notes the second does not work with fog; the first is used.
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
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            // Deliberately this way round (not DST_COLOR, ZERO): on 360 the
            // two permutations produce different values, and the other one
            // darkened the framebuffer too much in dark areas. Valve's note.
            EnableAlphaBlending( SHADER_BLEND_ZERO, SHADER_BLEND_SRC_COLOR );

            unsigned int flags = VERTEX_POSITION | VERTEX_COLOR;
            int numTexCoords = 1;
            pShaderShadow->VertexShaderVertexFormat( flags, numTexCoords, 0, 0 );

            pShaderShadow->SetVertexShader( "wiiu_shadow_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_shadow_ps", 0 );

            // We need to fog to *white* regardless of overbrighting...
            FogToWhite();
        }

        DYNAMIC_STATE
        {
            if ( params[BASETEXTURE]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER0, BASETEXTURE, FRAME );
            }
            else
            {
                // No coverage at all: white's alpha is 1, so this draws a
                // solid shadow-coloured quad rather than sampling whatever the
                // previous material left bound.
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );
            }

            wiiu_shader::SetVertexShaderTextureTransform(
                pShaderAPI, params, VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, BASETEXTURETRANSFORM );

            // The shadow colour: $color, c1 of the pixel shader (linearised as
            // Valve's SetPixelShaderConstantGammaToLinear does).
            float color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
            if ( params[COLOR]->IsDefined() )
            {
                params[COLOR]->GetVecValue( color, 3 );
                for ( int i = 0; i < 3; ++i )
                {
                    color[i] = ( color[i] > 1.0f ) ? color[i] : GammaToLinear( color[i] );
                }
            }
            pShaderAPI->SetPixelShaderConstant( 1, color, 1 );

            // One texel, for the five-tap jitter.
            int nWidth = 16;
            int nHeight = 16;
            ITexture *pTexture = params[BASETEXTURE]->IsTexture() ? params[BASETEXTURE]->GetTextureValue() : NULL;
            if ( pTexture )
            {
                nWidth = pTexture->GetActualWidth();
                nHeight = pTexture->GetActualHeight();
            }

            float vecJitter[4] = { 1.0f / nWidth, 1.0f / nHeight, 0.0f, 0.0f };
            pShaderAPI->SetPixelShaderConstant( 2, vecJitter, 1 );

            vecJitter[1] *= -1.0f;
            pShaderAPI->SetPixelShaderConstant( 3, vecJitter, 1 );
        }

        Draw();
    }

END_SHADER
