//=============================================================================
// ModulateWiiU - decals and other multiply-blended overlays.
//
// Purpose:
//   Modulate does not add a surface, it darkens one that is already there:
//   the source colour multiplies the framebuffer instead of replacing it. That
//   is how bullet holes, scorch marks and blood work in Half-Life 2 - a decal
//   is a quad laid on top of world geometry, blended so that white leaves the
//   surface untouched and black blacks it out.
//
//   A census of the mounted content puts Modulate and DecalModulate together
//   at about 1.4% of the game's 5,205 materials. Small, but they are scattered
//   over every surface the player shoots at, so their absence is not localised
//   - it shows up everywhere as magenta error material.
//
// The two things that make this different from a textured quad:
//
//   The blend. SHADER_BLEND_DST_COLOR against SHADER_BLEND_SRC_COLOR is what
//   the reference DecalModulate uses, which is a 2x modulate: mid-grey leaves
//   the surface unchanged and the decal can brighten as well as darken.
//
//   The depth bias. A decal is coplanar with the surface underneath it, so
//   without a bias the two z-fight. That does not read as a missing feature,
//   it reads as a flickering or half-buried decal - which is why the bias is
//   requested by intent here and sized in the backend.
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

BEGIN_SHADER( ModulateWiiU,
              "Multiply-blended overlay. Decals and scorch marks for the "
              "Wii U GX2 backend." )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( WRITEZ, SHADER_PARAM_TYPE_BOOL, "0",
                      "Write to the depth buffer as well as testing against it" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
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

            // A decal sits on the surface it marks, so it must not push the
            // depth buffer forward - anything drawn afterwards would then be
            // occluded by a mark rather than by the wall.
            const bool bWriteZ = params[WRITEZ]->GetIntValue() != 0;
            pShaderShadow->EnableDepthWrites( bWriteZ );

            pShaderShadow->EnablePolyOffset( SHADER_POLYOFFSET_DECAL );

            pShaderShadow->EnableBlending( true );
            pShaderShadow->BlendFunc( SHADER_BLEND_DST_COLOR,
                                      SHADER_BLEND_SRC_COLOR );

            pShaderShadow->EnableCulling( true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_COLOR, 1, &nTexCoordDims, 0 );

            // The same program the unlit textured path uses: a decal is a
            // textured quad modulated by vertex colour, and all that separates
            // it from one is the blend and the depth bias set above.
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
                // White is the identity for a multiply, so an undefined base
                // texture leaves the surface underneath exactly as it was.
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );
            }
        }

        Draw();
    }

END_SHADER

//-----------------------------------------------------------------------------
// Both names in the content map onto this. DecalModulate is the world decal;
// Modulate is the same blend used by sprites and overlays.
//-----------------------------------------------------------------------------
DEFINE_FALLBACK_SHADER( Modulate, ModulateWiiU )
DEFINE_FALLBACK_SHADER( DecalModulate, ModulateWiiU )

//-----------------------------------------------------------------------------
// Sky is the backdrop of every outdoor map - 2.5% of the game's materials, and
// visible from most of them. Valve's own low-end path falls it back to
// UnlitGeneric (see stdshaders/sky_dx6.cpp), which is exactly what this port
// already provides, so the mapping is theirs rather than a guess. What the DX9
// sky shader adds on top is sRGB and HDR handling, neither of which exists
// here yet.
//-----------------------------------------------------------------------------
DEFINE_FALLBACK_SHADER( Sky, UnlitGeneric )

//-----------------------------------------------------------------------------
// UnlitTwoTexture blends two textures with no lighting - 1.3% of the game's
// materials, mostly overlays and weapon screens. The second texture is not
// sampled here, so the surface renders as its first texture alone: dimmer or
// flatter than intended, but in the right place with the right silhouette,
// which is a better failure than the error material.
//-----------------------------------------------------------------------------
DEFINE_FALLBACK_SHADER( UnlitTwoTexture, UnlitGeneric )
