//=============================================================================
// LightmappedGenericWiiU - the world shader, with its lighting.
//
// Purpose:
//   Every brush face in Half-Life 2 is LightmappedGeneric. World3DWiiU stood in
//   for it and drew those faces fullbright, which was the right first step -
//   "the level is there but unlit" is a far better place to debug from than
//   "the level is not there". This is the next one: the surface's own texture
//   modulated by the light that was baked for it.
//
//   The lightmap is not a per-material texture. The material system packs many
//   surfaces into shared pages and binds the current page to sampler 1 for the
//   whole batch; which rectangle of that page a face uses is carried entirely
//   in its second texture coordinate set. That is why this declares two
//   texcoords and binds a standard texture rather than a material parameter.
//
//   Still not an implementation of LightmappedGeneric. That shader's parameter
//   contract runs to bump mapping, detail textures, self-illumination, env
//   maps and alpha blending; this honours $basetexture and the lightmap. See
//   docs/RENDERER.md section 5.6.
//
//   HL2U: and the flashlight - the material's flashlight snapshot draws
//   Valve's additive DrawFlashlight_dx90 pass, unshadowed (wiiu_flashlight.inl,
//   docs/RENDERER.md 5.11).
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"   // HL2U: the flashlight pass's constants

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

BEGIN_SHADER( LightmappedGenericWiiU,
              "Base texture modulated by the lightmap. The world shader for the "
              "Wii U GX2 backend." )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( ALPHATESTREFERENCE, SHADER_PARAM_TYPE_FLOAT, "0",
                      "Alpha below this is discarded rather than drawn" )
        SHADER_PARAM( DETAIL, SHADER_PARAM_TYPE_TEXTURE, "",
                      "High-frequency pattern tiled over the base texture" )
        SHADER_PARAM( DETAILSCALE, SHADER_PARAM_TYPE_FLOAT, "4",
                      "How many times the detail texture tiles per base tile" )
        SHADER_PARAM( DETAILBLENDFACTOR, SHADER_PARAM_TYPE_FLOAT, "1",
                      "How far the detail texture is mixed in, 0 to 1" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        // HL2U: as Valve's LightmappedGeneric (InitParamsLightmappedGeneric_DX9).
        // This is what makes a material "need a lightmap": the engine's
        // R_BuildLightMap returns without building one for a surface whose
        // material does not say so, and the page keeps the black it was
        // initialised with. Not the BUMPED flag - this shader samples the
        // plain lightmap, so the engine must build plain pages.
        SET_FLAGS2( MATERIAL_VAR2_LIGHTING_LIGHTMAP );
    }

    SHADER_INIT
    {
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }

        if ( params[DETAIL]->IsDefined() )
        {
            LoadTexture( DETAIL );
        }
    }

    // HL2U: the flashlight pass, CBaseVSShader::DrawFlashlight_dx90.
#include "wiiu_flashlight.inl"

    SHADER_DRAW
    {
        // HL2U: as DrawLightmappedGeneric_DX9_Internal: in the flashlight
        // snapshot the material draws only the additive flashlight pass.
        if ( UsingFlashlight( params ) )
        {
            DrawFlashlight_dx90( params, pShaderAPI, pShaderShadow, ALPHATESTREFERENCE,
                                 false, -1, -1 );
            return;
        }

        SHADOW_STATE
        {
            pShaderShadow->EnableDepthTest( true );
            pShaderShadow->DepthFunc( SHADER_DEPTHFUNC_NEAREROREQUAL );
            pShaderShadow->EnableCulling( true );

            // Alpha test and translucency are two different answers to the same
            // question and HL2 uses both heavily: grates, ladders, foliage and
            // chain-link are alpha tested, glass and water are translucent.
            //
            // Neither needs anything from the microcode. Latte still has
            // fixed-function alpha test, and blending is a register block, so
            // both are entirely state - which is why the pixel shader had to
            // stop letting the lightmap and the fog modify alpha before either
            // of these could mean anything.
            const bool bAlphaTest = IS_FLAG_SET( MATERIAL_VAR_ALPHATEST );
            const bool bTranslucent = IS_FLAG_SET( MATERIAL_VAR_TRANSLUCENT );

            if ( bAlphaTest )
            {
                // GEQUAL, so the reference is the lowest alpha still drawn.
                // Source defaults it to 0.7 when a material asks for the test
                // without saying where to cut; 0 would discard nothing and
                // quietly turn the feature off.
                float flRef = params[ALPHATESTREFERENCE]->GetFloatValue();
                if ( flRef <= 0.0f )
                {
                    flRef = 0.7f;
                }
                pShaderShadow->EnableAlphaTest( true );
                pShaderShadow->AlphaFunc( SHADER_ALPHAFUNC_GEQUAL, flRef );
            }
            else
            {
                pShaderShadow->EnableAlphaTest( false );
            }

            pShaderShadow->EnableBlending( bTranslucent );
            if ( bTranslucent )
            {
                pShaderShadow->BlendFunc( SHADER_BLEND_SRC_ALPHA,
                                          SHADER_BLEND_ONE_MINUS_SRC_ALPHA );
            }

            // A translucent surface must not write depth: it does not occlude
            // what is behind it, and writing depth would make whichever
            // translucent surface drew first hide the rest. Alpha tested
            // geometry is the opposite - it is opaque wherever it survives the
            // test, so it writes depth like anything else.
            pShaderShadow->EnableDepthWrites( !bTranslucent );

            // Unit 0 is the material's texture, unit 1 the lightmap page.
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );

            // Whether a material has a detail texture is fixed when it is
            // compiled, so it selects a static combo rather than a dynamic
            // one. The two combos share a vertex program and differ only in
            // the pixel half, which is what keeps the detail coordinate out
            // of the vertex format.
            const bool bDetail = params[DETAIL]->IsDefined();
            if ( bDetail )
            {
                pShaderShadow->EnableTexture( SHADER_SAMPLER2, true );
            }

            // Two texture coordinate sets, both 2D. The second is the
            // lightmap's, and it has to be declared here or CMeshBuilder will
            // not give the mesh anywhere to put it.
            int pTexCoordDims[2] = { 2, 2 };
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_COLOR, 2, pTexCoordDims, 0 );

            pShaderShadow->SetVertexShader( "wiiu_lightmapped_vs", bDetail ? 1 : 0 );
            pShaderShadow->SetPixelShader( "wiiu_lightmapped_ps", bDetail ? 1 : 0 );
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

            // The page the material system is currently batching against. It
            // changes between batches, so this is asked for every draw rather
            // than resolved once.
            pShaderAPI->BindStandardTexture( SHADER_SAMPLER1, TEXTURE_LIGHTMAP );

            if ( params[DETAIL]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER2, DETAIL, FRAME );

                // The pixel shader wants the blend folded, not the blend
                // factor: mode 0 is base *= lerp(1, 2*detail, f), which is
                // base * (detail * 2f + (1 - f)). Doing the rearrangement here
                // costs nothing and saves the shader two operations per pixel.
                float flScale = params[DETAILSCALE]->GetFloatValue();
                if ( flScale <= 0.0f )
                {
                    flScale = 4.0f;
                }

                float flBlend = params[DETAILBLENDFACTOR]->GetFloatValue();
                if ( flBlend < 0.0f )
                {
                    flBlend = 0.0f;
                }
                else if ( flBlend > 1.0f )
                {
                    flBlend = 1.0f;
                }

                const float kDetailConst[4] = {
                    flScale, flScale, 2.0f * flBlend, 1.0f - flBlend,
                };
                pShaderAPI->SetPixelShaderConstant( 1, kDetailConst, 1 );
            }
        }

        Draw();
    }

END_SHADER

//-----------------------------------------------------------------------------
// The world's shader.
//
// Taking this name from World3DWiiU, which kept it while there was no lightmap
// path to use. Blended world materials keep falling back to the unlit stand-in
// for now: WorldVertexTransition blends two base textures by vertex alpha, and
// getting the lightmap right first is worth more than getting both half right.
DEFINE_FALLBACK_SHADER( LightmappedGeneric, LightmappedGenericWiiU )
DEFINE_FALLBACK_SHADER( LightmappedGeneric_DX9, LightmappedGenericWiiU )
DEFINE_FALLBACK_SHADER( LightmappedGeneric_DX8, LightmappedGenericWiiU )
DEFINE_FALLBACK_SHADER( LightmappedGeneric_DX6, LightmappedGenericWiiU )
DEFINE_FALLBACK_SHADER( ShatteredGlass, LightmappedGenericWiiU )
DEFINE_FALLBACK_SHADER( ShatteredGlass_DX8, LightmappedGenericWiiU )
DEFINE_FALLBACK_SHADER( ShatteredGlass_DX7, LightmappedGenericWiiU )

