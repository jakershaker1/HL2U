//=============================================================================
// WaterWiiU - a stand-in for water surfaces.
//
// Purpose:
//   Water is 0.9% of the game's materials, which understates it: it is the
//   floor of whole chapters. Without a shader named Water those surfaces
//   become the error material, so a canal reads as a magenta chequerboard -
//   the single most conspicuous thing a map can do wrong.
//
// This is deliberately not an implementation of Water, and the gap is not
// small. A real water surface in Source samples two render targets,
// _rt_WaterReflection and _rt_WaterRefraction, which the engine fills by
// drawing the world twice more with a clip plane at the water level. This
// backend has neither render targets nor clip planes - SetRenderTarget only
// ever binds the back buffer, and SetHeightClipMode is still a stub - so the
// reflective half of water is not reachable yet.
//
// What is reachable: water materials carry a $normalmap, which is a real
// texture with the surface's ripple pattern in it. Sampled as colour it is
// mostly pale blue, because that is what an unperturbed normal encodes, and
// the ripples show as the variation around it. Drawn translucent over the
// world below, that reads as water - the wrong water, but water.
//
// Notably absent from a water VMT: $basetexture. Anything that assumed one and
// fell back to UnlitGeneric would sample nothing and draw an untextured
// surface, which is why this needs its own shader rather than a fallback line.
//
// Replace this once render targets exist. It is a placeholder that looks
// plausible, which is the most dangerous kind - it will not announce itself.
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

BEGIN_SHADER( WaterWiiU,
              "Stand-in for water: the normal map drawn translucent. No "
              "reflection or refraction - those need render targets." )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( NORMALMAP, SHADER_PARAM_TYPE_TEXTURE, "",
                      "Ripple pattern, sampled as colour here" )
        SHADER_PARAM( FOGCOLOR, SHADER_PARAM_TYPE_COLOR, "[0.1 0.15 0.2]",
                      "Water colour, which the real shader uses for depth fog" )
        SHADER_PARAM( ABOVEWATER, SHADER_PARAM_TYPE_BOOL, "1",
                      "Whether this is the surface seen from above" )
        SHADER_PARAM( BUMPFRAME, SHADER_PARAM_TYPE_INTEGER, "0",
                      "Frame of the ripple animation, driven by a proxy" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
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
            pShaderShadow->EnableDepthTest( true );
            pShaderShadow->DepthFunc( SHADER_DEPTHFUNC_NEAREROREQUAL );

            // Translucent, so no depth writes: whatever is under the water has
            // already been drawn, and writing depth here would stop anything
            // later from drawing through it.
            pShaderShadow->EnableDepthWrites( false );

            pShaderShadow->EnableBlending( true );
            pShaderShadow->BlendFunc( SHADER_BLEND_SRC_ALPHA,
                                      SHADER_BLEND_ONE_MINUS_SRC_ALPHA );

            // Water is visible from both sides - from above as a surface and
            // from below as a ceiling - and the engine draws the same face
            // either way.
            pShaderShadow->EnableCulling( false );

            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_COLOR, 1, &nTexCoordDims, 0 );

            pShaderShadow->SetVertexShader( "wiiu_textured_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_textured_ps", 0 );
        }

        DYNAMIC_STATE
        {
            if ( params[NORMALMAP]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER0, NORMALMAP, BUMPFRAME );
            }
            else
            {
                // No ripple texture. Grey rather than white, so the surface
                // still reads as water rather than as a hole in the world.
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_GREY );
            }
        }

        Draw();
    }

END_SHADER

//-----------------------------------------------------------------------------
// Water materials name their own fallback chain in the VMT - a "Water_DX60"
// subsection pointing at $fallbackmaterial - but that only helps if one of the
// shaders in the chain is registered. None of them are here, so this catches
// the top of it.
//-----------------------------------------------------------------------------
DEFINE_FALLBACK_SHADER( Water, WaterWiiU )
DEFINE_FALLBACK_SHADER( Water_DX60, WaterWiiU )
DEFINE_FALLBACK_SHADER( Water_DX70, WaterWiiU )
DEFINE_FALLBACK_SHADER( Water_DX80, WaterWiiU )
DEFINE_FALLBACK_SHADER( Water_DX81, WaterWiiU )
DEFINE_FALLBACK_SHADER( Water_DX90, WaterWiiU )
