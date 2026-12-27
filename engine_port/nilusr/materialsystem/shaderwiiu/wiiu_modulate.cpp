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
        if ( IS_FLAG_SET( MATERIAL_VAR_MODEL ) )
        {
            SET_FLAGS2( MATERIAL_VAR2_SUPPORTS_HW_SKINNING );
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
            // HL2U: as Valve's DecalModulate (decalmodulate_dx9.cpp): the
            // flashlight pass draws nothing. (Valve's Modulate, which shares
            // this shader here, would redraw its multiply - doubling it.)
            if ( pShaderAPI->InFlashlightMode() )
            {
                // Don't draw anything for the flashlight pass
                Draw( false );
                return;
            }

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
// HL2U: Sky, after Valve's sky_dx9.cpp: base texel * $color, no fog, no depth
// test, and $basetexturetransform. Episode Two's side faces are half-height
// textures with "scale 1 2"; without the transform their clouds were stretched
// to twice their height. The sRGB, HDR and four-tap filtering are not done.
//
// It borrows the UnlitTwoTexture programs, which have the transform, with white
// as the second texture. gl_warp.cpp writes a position and one texture
// coordinate only, hence static combo 1 (white vertex colour).
//-----------------------------------------------------------------------------
#include "wiiu_shaderutil.h"

BEGIN_SHADER( SkyWiiU, "Help for Sky" )

    BEGIN_SHADER_PARAMS
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        SET_FLAGS( MATERIAL_VAR_NOFOG );
        SET_FLAGS( MATERIAL_VAR_IGNOREZ );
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
            pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );

            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, &nTexCoordDims, 0 );
            pShaderShadow->SetVertexShader( "wiiu_unlittwotexture_vs", 1 );
            pShaderShadow->SetPixelShader( "wiiu_unlittwotexture_ps", 1 );
            DefaultFog();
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
            pShaderAPI->BindStandardTexture( SHADER_SAMPLER1, TEXTURE_WHITE );

            wiiu_shader::SetVertexShaderTextureTransform( pShaderAPI, params,
                VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, BASETEXTURETRANSFORM );
            wiiu_shader::SetVertexShaderTextureTransform( pShaderAPI, params,
                VERTEX_SHADER_SHADER_SPECIFIC_CONST_2, BASETEXTURETRANSFORM );

            // Pixel C1: the backend rewrites C0 with the fog colour.
            float color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
            if ( params[COLOR]->IsDefined() )
            {
                params[COLOR]->GetVecValue( color, 3 );
            }
            pShaderAPI->SetPixelShaderConstant( 1, color, 1 );
            pShaderAPI->SetVertexShaderIndex( 0 );
        }

        Draw();
    }

END_SHADER

DEFINE_FALLBACK_SHADER( Sky, SkyWiiU )

//-----------------------------------------------------------------------------
// HL2U: UnlitTwoTexture - monitors, overlays, weapon screens.
//
// Valve's unlittwotexture_dx9.cpp: base texel * second texel * modulation
// colour, with the blend chosen from $additive and from whether anything is
// translucent. It used to be an alias of the port's UnlitGeneric stand-in,
// which looks close enough on an opaque surface and is fatal on an additive
// one: the stand-in ignored $additive, so the material did not report itself
// translucent, the engine did not flag a brush model built from it
// MODELFLAG_TRANSLUCENT, and R_DrawBrushModel's opaque path skipped every one
// of its faces - which the BSP does mark SURFDRAW_TRANS. That is why the
// Breen-cast screens (dev/dev_combinemonitor_*, func_monitor) were not drawn
// at all (docs/ENGINE_BRINGUP.md section 9.25).
//
// The blend rules and the modulation are Valve's. The program is the sprite
// one (texel * vertex colour * C1): what it lacks is the second texture, so a
// monitor has its picture, its tint and its blend, and not its scan lines.
// Sampling $texture2 needs a Latte shader of its own. The two texture
// transforms, fog, sRGB and the cloak pass are not done either.
//-----------------------------------------------------------------------------
#include "wiiu_shaderutil.h"

BEGIN_SHADER( UnlitTwoTextureWiiU, "Help for UnlitTwoTexture" )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( TEXTURE2, SHADER_PARAM_TYPE_TEXTURE, "shadertest/BaseTexture", "second texture" )
        SHADER_PARAM( FRAME2, SHADER_PARAM_TYPE_INTEGER, "0", "frame number for $texture2" )
        SHADER_PARAM( TEXTURE2TRANSFORM, SHADER_PARAM_TYPE_MATRIX, "center .5 .5 scale 1 1 rotate 0 translate 0 0", "$texture2 texcoord transform" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        if ( IS_FLAG_SET( MATERIAL_VAR_MODEL ) )
        {
            SET_FLAGS2( MATERIAL_VAR2_SUPPORTS_HW_SKINNING );
        }
    }

    SHADER_INIT
    {
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }
        if ( params[TEXTURE2]->IsDefined() )
        {
            LoadTexture( TEXTURE2 );
        }
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );

            // Either a constant modulation or alpha in either texture.
            const bool bTranslucent = IsAlphaModulating() ||
                TextureIsTranslucent( BASETEXTURE, true ) ||
                TextureIsTranslucent( TEXTURE2, true );
            if ( bTranslucent )
            {
                if ( IS_FLAG_SET( MATERIAL_VAR_ADDITIVE ) )
                {
                    EnableAlphaBlending( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE );
                }
                else
                {
                    EnableAlphaBlending( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA );
                }
            }
            else
            {
                if ( IS_FLAG_SET( MATERIAL_VAR_ADDITIVE ) )
                {
                    EnableAlphaBlending( SHADER_BLEND_ONE, SHADER_BLEND_ONE );
                }
                else
                {
                    DisableAlphaBlending();
                }
            }

            const bool bVertexColor = IS_FLAG_SET( MATERIAL_VAR_VERTEXCOLOR );
            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat(
                bVertexColor ? ( VERTEX_POSITION | VERTEX_COLOR ) : VERTEX_POSITION,
                1, &nTexCoordDims, 0 );

            // Static 0 reads the vertex colour, static 1 substitutes white.
            pShaderShadow->SetVertexShader( "wiiu_unlittwotexture_vs", bVertexColor ? 0 : 1 );
            pShaderShadow->SetPixelShader( "wiiu_unlittwotexture_ps", bVertexColor ? 0 : 1 );

            DefaultFog();
        }

        DYNAMIC_STATE
        {
            // HL2U: as Valve's UnlitTwoTexture (unlittwotexture_dx9.cpp): "Skip
            // flashlight pass for unlit stuff".
            if ( pShaderAPI->InFlashlightMode() )
            {
                // Don't draw anything for the flashlight pass
                Draw( false );
                return;
            }

            if ( params[BASETEXTURE]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER0, BASETEXTURE, FRAME );
            }
            else
            {
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );
            }

            if ( params[TEXTURE2]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER1, TEXTURE2, FRAME2 );
            }
            else
            {
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER1, TEXTURE_WHITE );
            }

            wiiu_shader::SetVertexShaderTextureTransform( pShaderAPI, params,
                VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, BASETEXTURETRANSFORM );
            wiiu_shader::SetVertexShaderTextureTransform( pShaderAPI, params,
                VERTEX_SHADER_SHADER_SPECIFIC_CONST_2, TEXTURE2TRANSFORM );

            // $color * $color2 and $alpha, the entity's modulation folded in:
            // SetModulationPixelShaderDynamicState. C1, because the backend
            // rewrites pixel C0 with the fog colour on every draw.
            float color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
            ComputeModulationColor( color );
            pShaderAPI->SetPixelShaderConstant( 1, color, 1 );
            pShaderAPI->SetVertexShaderIndex( wiiu_shader::SkinningCombo( pShaderAPI ) );
        }

        Draw();
    }

END_SHADER

DEFINE_FALLBACK_SHADER( UnlitTwoTexture, UnlitTwoTextureWiiU )
DEFINE_FALLBACK_SHADER( MonitorScreen, UnlitTwoTextureWiiU )
DEFINE_FALLBACK_SHADER( MonitorScreen_DX9, UnlitTwoTextureWiiU )
DEFINE_FALLBACK_SHADER( MonitorScreen_DX8, UnlitTwoTextureWiiU )
DEFINE_FALLBACK_SHADER( MonitorScreen_DX7, UnlitTwoTextureWiiU )
DEFINE_FALLBACK_SHADER( MonitorScreen_DX6, UnlitTwoTextureWiiU )
