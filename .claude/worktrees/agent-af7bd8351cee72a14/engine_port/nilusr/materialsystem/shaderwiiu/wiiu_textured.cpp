//=============================================================================
// TexturedWiiU - one texture, no lighting.
//
// Purpose:
//   The next step up from VertexColorWiiU: a pass that enables a sampler,
//   binds a texture to it, and samples it. That is what every piece of UI in
//   Source is - a textured quad - so this is what VGUI needs before it can put
//   a single glyph or panel background on screen.
//
//   It also stands in for UnlitGeneric (see the fallback below), which is the
//   shader vguimatsurface names when it builds its materials in code.
//
// On standing in for UnlitGeneric:
//   This is not an implementation of UnlitGeneric. That shader carries a long
//   parameter contract - $detail, $envmap, $envmapmask, $translucent,
//   $vertexcolor, $alphatest and more - and this honours $basetexture and
//   nothing else. The fallback exists because a material that resolves to
//   *something* which draws is far more useful right now than one that
//   resolves to the error material and draws nothing, and because it makes the
//   parts that are missing visible rather than absent. Replace it with the
//   real thing (docs/RENDERER.md section 5.6) rather than growing this.
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

BEGIN_SHADER( TexturedWiiU,
              "Single-texture, unlit. Bring-up shader for the Wii U GX2 backend." )

    BEGIN_SHADER_PARAMS
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
    }

    SHADER_INIT
    {
        // Loads $basetexture if the material named one. Materials that did not
        // are handled at draw time by binding the standard white texture.
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            // Screen-space for now, as with VertexColorWiiU: there is no depth
            // buffer anything else writes to.
            pShaderShadow->EnableDepthTest( false );
            pShaderShadow->EnableDepthWrites( false );
            pShaderShadow->EnableCulling( false );

            // Straight alpha blending. UI is mostly translucent, and a texture
            // with an alpha channel drawn opaque looks like a bug in the
            // texture rather than in the state.
            pShaderShadow->EnableBlending( true );
            pShaderShadow->BlendFunc( SHADER_BLEND_SRC_ALPHA,
                                      SHADER_BLEND_ONE_MINUS_SRC_ALPHA );

            // The backend keys its program choice off this: a pass with no
            // sampler enabled gets the untextured program.
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            // Position, colour, and one 2D texture coordinate. The colour is
            // not optional: VGUI puts every fill's colour there and leaves the
            // texture as a white placeholder, so a format without it draws the
            // whole UI in one shade.
            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_COLOR, 1, &nTexCoordDims, 0 );

            pShaderShadow->SetVertexShader( "wiiu_textured_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_textured_ps", 0 );
        }

        DYNAMIC_STATE
        {
            if ( params[BASETEXTURE]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER0, BASETEXTURE, FRAME );
            }
            else
            {
                // Solid fills - most of VGUI - arrive with no texture at all.
                // Sampling white means the vertex colour and the material's
                // modulation come through unchanged, which is what those draws
                // expect. Leaving the sampler unbound would sample whatever
                // the previous material left there.
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );
            }
        }

        Draw();
    }

END_SHADER

//-----------------------------------------------------------------------------
// vguimatsurface builds its materials as UnlitGeneric in code
// (MatSystemSurface.cpp), so without this every one of them resolves to the
// error material and VGUI draws nothing at all.
//-----------------------------------------------------------------------------
DEFINE_FALLBACK_SHADER( UnlitGeneric, TexturedWiiU )
