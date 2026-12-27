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
#include "wiiu_shaderutil.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

BEGIN_SHADER( TexturedWiiU,
              "Single-texture, unlit. Bring-up shader for the Wii U GX2 backend." )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( ALPHATESTREFERENCE, SHADER_PARAM_TYPE_FLOAT, "0.5", "" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        if ( !params[ALPHATESTREFERENCE]->IsDefined() )
        {
            params[ALPHATESTREFERENCE]->SetFloatValue( 0.5f );
        }
        if ( IS_FLAG_SET( MATERIAL_VAR_MODEL ) )
        {
            SET_FLAGS2( MATERIAL_VAR2_SUPPORTS_HW_SKINNING );
        }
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
            // Depth, culling and the near/far function are deliberately NOT
            // set here.
            //
            // They used to be forced off - depth test off, depth writes off,
            // culling off - from a bring-up where nothing wrote a depth
            // buffer and this shader only ever drew UI. Both halves of that
            // stopped being true: the world writes depth now, and this shader
            // stands in for UnlitGeneric, which is real world geometry
            // (Refract and UnlitTwoTexture fall back to it, and about 2% of
            // HL2's materials name it outright). Forcing depth off made every
            // one of those draw through walls from any angle.
            //
            // CBaseShader::SetInitialShadowState has already run by this
            // point. It resets to depth test on / depth writes on / backface
            // culling on, then turns depth off for $ignorez and culling off
            // for $nocull - which is exactly what the materials that want it
            // ask for. Every vgui material sets both (MatSystemSurface.cpp,
            // TextureDictionary.cpp) so the UI is unaffected, and so do the
            // six sky faces, so the sky still draws behind everything.
            // Saying nothing here is what lets the material decide.

            // Blend only what asks to be blended. Unconditional SRC_ALPHA
            // blending was the other half of the UI-only assumption: an opaque
            // world material whose texture happens to carry an alpha channel
            // came out semi-transparent, with nothing in the material to
            // explain why.
            // IsAlphaModulating is in here alongside the two flags because
            // $alpha is a parameter rather than a flag: a material that fades
            // itself by setting $alpha to 0.5 sets neither $translucent nor
            // $vertexalpha, and would otherwise be drawn fully opaque.
            const bool bTranslucent = IS_FLAG_SET( MATERIAL_VAR_TRANSLUCENT ) ||
                                      IS_FLAG_SET( MATERIAL_VAR_VERTEXALPHA ) ||
                                      IsAlphaModulating();

            // HL2U: $additive. Valve's UnlitGeneric adds rather than blends
            // when the material asks (CBaseShader::SetDefaultBlendingShadowState
            // -> SetAdditiveBlendingShadowState: ONE/ONE, or SRC_ALPHA/ONE when
            // something supplies an alpha, depth writes off). Ignoring the flag
            // drew additive materials opaque - the vol_light shafts in
            // d1_trainstation_02 ($additive, no $translucent) came out as solid
            // black slabs, since their texture is light on black and only
            // works added to what is behind it. Call Valve's helper itself so
            // the factor choice is exactly its own.
            if ( IS_FLAG_SET( MATERIAL_VAR_ADDITIVE ) )
            {
                SetAdditiveBlendingShadowState( BASETEXTURE, true );
            }
            else
            {
                pShaderShadow->EnableBlending( bTranslucent );
            }

            if ( bTranslucent && !IS_FLAG_SET( MATERIAL_VAR_ADDITIVE ) )
            {
                pShaderShadow->BlendFunc( SHADER_BLEND_SRC_ALPHA,
                                          SHADER_BLEND_ONE_MINUS_SRC_ALPHA );

                // A blended surface does not occlude what is behind it.
                pShaderShadow->EnableDepthWrites( false );
            }

            if ( IS_FLAG_SET( MATERIAL_VAR_ALPHATEST ) )
            {
                pShaderShadow->EnableAlphaTest( true );
                pShaderShadow->AlphaFunc( SHADER_ALPHAFUNC_GEQUAL,
                                          params[ALPHATESTREFERENCE]->GetFloatValue() );
            }

            // The backend keys its program choice off this: a pass with no
            // sampler enabled gets the untextured program.
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            // Vertex colour is optional, and getting that wrong is how the sky
            // turned into a multi-coloured test pattern.
            //
            // The pixel shader multiplies the sampled texel by the
            // interpolated vertex colour, because that is what VGUI needs:
            // every fill's colour is in the vertex and the texture is a white
            // placeholder. But the vertex buffer's colour field is only
            // meaningful if the caller wrote it. Valve's own sky drawing code
            // (engine/gl_warp.cpp) writes position and one texture coordinate
            // and nothing else, because the real `sky` shader declares exactly
            // that - so the colour it got multiplied by here was whatever the
            // dynamic vertex buffer happened to hold from earlier draws.
            //
            // Valve's UnlitGeneric makes the same choice this now does:
            // unlitgeneric_dx6.cpp adds SHADER_DRAW_COLOR only when
            // MATERIAL_VAR_VERTEXCOLOR is set. Static combo 1 is the same
            // microcode with the colour attribute fetched as a constant white,
            // so the multiply is an identity rather than a lottery.
            const bool bVertexColor = IS_FLAG_SET( MATERIAL_VAR_VERTEXCOLOR ) ||
                                      IS_FLAG_SET( MATERIAL_VAR_VERTEXALPHA );

            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat(
                bVertexColor ? ( VERTEX_POSITION | VERTEX_COLOR )
                             : VERTEX_POSITION,
                1, &nTexCoordDims, 0 );

            // HL2U: these were wiiu_textured_vs/ps, which multiply by the
            // vertex colour only. UnlitGeneric also multiplies by $color and
            // $alpha - ColorModulate/AlphaModulate write those parameters -
            // and a material that is nothing but those two is how the engine
            // fades the screen (debug/debugtranslucentsinglecolor, drawn by
            // CRender::ViewDrawFade for the intro's FadeTo, env_fade, damage
            // flashes): with no constant it came out opaque white whatever
            // its colour and alpha, the white screens of the G-Man intro.
            // The sprite program is the same sample * vertex colour with a
            // constant colour multiply (C1) on top, on the same two
            // attribute tables, so it is the textured program plus that.
            pShaderShadow->SetVertexShader( "wiiu_sprite_vs",
                                            bVertexColor ? 0 : 1 );
            pShaderShadow->SetPixelShader( "wiiu_sprite_ps",
                                           bVertexColor ? 0 : 1 );

            // HL2U: as Valve's UnlitGeneric: an additive material fades to
            // black, not to the fog colour (which it would add).
            DefaultFog();
        }

        DYNAMIC_STATE
        {
            // HL2U: as Valve's UnlitGeneric (unlitgeneric_dx9.cpp): unlit, so the
            // flashlight pass draws nothing on it.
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
                // Solid fills - most of VGUI - arrive with no texture at all.
                // Sampling white means the vertex colour and the material's
                // modulation come through unchanged, which is what those draws
                // expect. Leaving the sampler unbound would sample whatever
                // the previous material left there.
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );
            }

            // HL2U: the constant colour, $color * $alpha (see above). Pixel
            // C1, because the backend rewrites C0 with the fog colour.
            float c[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
            if ( params[COLOR]->IsDefined() )
            {
                params[COLOR]->GetVecValue( c, 3 );
            }
            c[3] = params[ALPHA]->GetFloatValue();
            pShaderAPI->SetPixelShaderConstant( 1, c, 1 );
            pShaderAPI->SetVertexShaderIndex( wiiu_shader::SkinningCombo( pShaderAPI ) );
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
