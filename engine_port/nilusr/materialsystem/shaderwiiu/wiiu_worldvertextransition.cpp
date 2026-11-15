//=============================================================================
// WorldVertexTransitionWiiU - blended brushwork, lit.
//
// Purpose:
//   The other half of Half-Life 2's world. Mappers paint a transition between
//   two materials - brick into concrete, dirt into gravel - and store the blend
//   weight per vertex, in the alpha channel. Without this, every blended
//   surface in the game falls back to something unlit or, worse, to a shader
//   that ignores $basetexture2 entirely and renders one half of the intended
//   material everywhere.
//
//   Otherwise it is LightmappedGenericWiiU: same two texture coordinate sets,
//   same lightmap page on the last sampler. Only the base colour differs, so
//   it shares that shader's vertex program rather than duplicating it.
//
//   Still not an implementation of WorldVertexTransition. That shader carries
//   per-layer bump maps, detail textures and a blend modulation texture; this
//   honours $basetexture, $basetexture2 and the lightmap.
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"   // HL2U: the flashlight pass's constants

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

BEGIN_SHADER( WorldVertexTransitionWiiU,
              "Two base textures blended by vertex alpha and lit by the "
              "lightmap. Blended brushwork for the Wii U GX2 backend." )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( BASETEXTURE2, SHADER_PARAM_TYPE_TEXTURE, "shadertest/BaseTexture",
                      "The second material, selected where vertex alpha is 1" )
        // HL2U: as Valve's WorldVertexTransition; the flashlight pass binds
        // $basetexture2 by it (DrawFlashlight_dx90's m_nBaseTexture2FrameVar).
        SHADER_PARAM( FRAME2, SHADER_PARAM_TYPE_INTEGER, "0",
                      "frame number for $basetexture2" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        // HL2U: as Valve's WorldVertexTransition - see wiiu_lightmapped.cpp.
        SET_FLAGS2( MATERIAL_VAR2_LIGHTING_LIGHTMAP );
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
    }

    // HL2U: the flashlight pass, CBaseVSShader::DrawFlashlight_dx90.
#include "wiiu_flashlight.inl"

    SHADER_DRAW
    {
        // HL2U: as DrawLightmappedGeneric_DX9_Internal with
        // m_bWorldVertexTransition: the flashlight snapshot draws only the
        // additive flashlight pass, $basetexture blended to $basetexture2.
        if ( UsingFlashlight( params ) )
        {
            DrawFlashlight_dx90( params, pShaderAPI, pShaderShadow, -1,
                                 true, BASETEXTURE2, FRAME2 );
            return;
        }

        SHADOW_STATE
        {
            pShaderShadow->EnableDepthTest( true );
            pShaderShadow->EnableDepthWrites( true );
            pShaderShadow->DepthFunc( SHADER_DEPTHFUNC_NEAREROREQUAL );
            pShaderShadow->EnableCulling( true );
            pShaderShadow->EnableBlending( false );

            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER2, true );

            // VERTEX_COLOR covers the alpha channel too, and alpha is the blend
            // weight here rather than an opacity - the surface is opaque.
            int pTexCoordDims[2] = { 2, 2 };
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_COLOR, 2, pTexCoordDims, 0 );

            pShaderShadow->SetVertexShader( "wiiu_worldvertextransition_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_worldvertextransition_ps", 0 );
        }

        DYNAMIC_STATE
        {
            if ( params[BASETEXTURE]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER0, BASETEXTURE, FRAME );
            }
            else
            {
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );
            }

            // A material that names no second texture blends towards its first,
            // which is a no-op rather than a black or garbage surface.
            if ( params[BASETEXTURE2]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER1, BASETEXTURE2, FRAME );
            }
            else if ( params[BASETEXTURE]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER1, BASETEXTURE, FRAME );
            }
            else
            {
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER1, TEXTURE_WHITE );
            }

            pShaderAPI->BindStandardTexture( SHADER_SAMPLER2, TEXTURE_LIGHTMAP );
        }

        Draw();
    }

END_SHADER

DEFINE_FALLBACK_SHADER( WorldVertexTransition, WorldVertexTransitionWiiU )
DEFINE_FALLBACK_SHADER( WorldVertexTransition_DX9, WorldVertexTransitionWiiU )
DEFINE_FALLBACK_SHADER( WorldVertexTransition_DX8, WorldVertexTransitionWiiU )
DEFINE_FALLBACK_SHADER( WorldVertexTransition_DX6, WorldVertexTransitionWiiU )
DEFINE_FALLBACK_SHADER( WorldVertexAlpha, WorldVertexTransitionWiiU )
DEFINE_FALLBACK_SHADER( WorldVertexAlpha_DX9, WorldVertexTransitionWiiU )
DEFINE_FALLBACK_SHADER( WorldVertexAlpha_DX8, WorldVertexTransitionWiiU )
DEFINE_FALLBACK_SHADER( WorldTwoTextureBlend, WorldVertexTransitionWiiU )
DEFINE_FALLBACK_SHADER( WorldTwoTextureBlend_DX9, WorldVertexTransitionWiiU )
DEFINE_FALLBACK_SHADER( WorldTwoTextureBlend_DX8, WorldVertexTransitionWiiU )
DEFINE_FALLBACK_SHADER( WorldTwoTextureBlend_DX6, WorldVertexTransitionWiiU )
DEFINE_FALLBACK_SHADER( LightmappedTwoTexture, WorldVertexTransitionWiiU )

