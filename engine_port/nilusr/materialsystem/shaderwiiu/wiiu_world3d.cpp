//=============================================================================
// World3DWiiU - the first shader in the port that draws in three dimensions.
//
// Purpose:
//   Everything before this drew flat: depth testing off, culling off, all
//   geometry already in clip space. That was deliberate - each of those is a
//   way for correct geometry to become invisible, and they were worth removing
//   from the picture while the basics were unproven.
//
//   This turns them back on, because the world needs them:
//
//     - Depth test and write, so nearer surfaces occlude farther ones. Nothing
//       in the port has written to the depth buffer before, and nothing has
//       read from it.
//     - Back-face culling, so the inside faces of solid geometry are not drawn
//       over the outside ones. Winding order now matters, which it has not so
//       far.
//
//   Beyond that it is TexturedWiiU: one texture, modulated by the vertex
//   colour, no lighting. Lighting is what LightmappedGeneric and
//   VertexLitGeneric bring, and they are the next real step (docs/RENDERER.md
//   section 5.6).
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

BEGIN_SHADER( World3DWiiU,
              "Textured, depth-tested, back-face culled. First 3D shader for the Wii U GX2 backend." )

    BEGIN_SHADER_PARAMS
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
            // The whole point of this shader.
            pShaderShadow->EnableDepthTest( true );
            pShaderShadow->EnableDepthWrites( true );
            pShaderShadow->DepthFunc( SHADER_DEPTHFUNC_NEAREROREQUAL );

            // Back faces culled, so the far side of a closed solid does not
            // paint over the near side. Source's convention is counter
            // clockwise front faces, which is what the backend's polygon
            // control register is built with.
            pShaderShadow->EnableCulling( true );

            // Opaque. Blending a depth-written surface against what is behind
            // it needs sorting, which nothing here does yet.
            pShaderShadow->EnableBlending( false );

            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_COLOR, 1, &nTexCoordDims, 0 );

            pShaderShadow->SetVertexShader( "wiiu_world3d_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_world3d_ps", 0 );
        }

        DYNAMIC_STATE
        {
            // One-shot: says whether the material carried a $basetexture at
            // all, and whether it resolved to a texture object. A VMT can name
            // a texture that failed to load, in which case the var is defined
            // but its value is null and nothing gets bound.
            static bool s_bLoggedBase = false;
            if ( !s_bLoggedBase )
            {
                s_bLoggedBase = true;
                ITexture *pBase = params[BASETEXTURE]->IsDefined()
                                      ? params[BASETEXTURE]->GetTextureValue()
                                      : NULL;
                Msg( "HL2U: [tex] World3D $basetexture defined=%d texture=%s\n",
                     params[BASETEXTURE]->IsDefined() ? 1 : 0,
                     pBase ? pBase->GetName() : "none" );
            }

            if ( params[BASETEXTURE]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER0, BASETEXTURE, FRAME );
            }
            else
            {
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );
            }
        }

        Draw();
    }

END_SHADER

//-----------------------------------------------------------------------------
// The world's shader, for now.
//
// Every brush face in HL2 is LightmappedGeneric, so without this every world
// material resolves to shader_error - which still produces a *material*, and
// one that reports IsErrorMaterial() as false, so it is easy to use by
// accident and then wonder why none of the render state you set is in effect.
//
// This is emphatically not LightmappedGeneric: that shader's whole point is
// the lightmap, and this samples $basetexture and nothing else, so the world
// comes out fullbright. It is the difference between "the level is there but
// unlit" and "the level is not there", and the first is a far better place to
// debug from. Lightmaps are the next real step - docs/RENDERER.md section 5.6.
//-----------------------------------------------------------------------------
// LightmappedGeneric now resolves to LightmappedGenericWiiU, which samples
// the lightmap. This shader stays as the unlit stand-in for the world
// material types that do not have a lit implementation yet.

// Blended world materials are as common as plain ones in HL2; without this
// they are holes in the level rather than merely untinted.
// WorldVertexTransition now resolves to WorldVertexTransitionWiiU, which
// blends both of its base textures and samples the lightmap.
