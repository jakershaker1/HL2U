//=============================================================================
// VertexLitGenericWiiU - the model shader.
//
// Purpose:
//   Everything in Half-Life 2 that is not brushwork is VertexLitGeneric: props,
//   weapons, characters, debris. Those are not lit by lightmaps - a lightmap
//   belongs to a static surface, and a crate that can be pushed around does
//   not have one. They sample an ambient cube instead: six colours, one per
//   axis direction, which the engine looks up from a light cache at the
//   object's position.
//
//   This is the ambient half of milestone M5. Dynamic lights (up to four, at
//   VERTEX_SHADER_LIGHTS) and skinning are the rest of it, and both are
//   additive to this - they add terms to the same lighting value the vertex
//   shader already computes and hands to the pixel shader.
//
//   Not an implementation of VertexLitGeneric: that shader carries bump maps,
//   phong, rim lighting, self-illumination, detail textures and env maps. This
//   honours $basetexture and the ambient cube.
//
//   HL2U: and $envmap (with its mask, tint, contrast and saturation) and
//   $bumpmap. A bumped material takes Valve's bump path
//   (vertexlitgeneric_dx9_helper.cpp, vertexlit_and_unlit_generic_bump_vs20 /
//   _ps2x): tangent S as 4D user data, lighting per pixel from the normal map,
//   and the reflection through the bumped normal - static index 2 / 3, the
//   programs from tools/gen_vertexlitbump_programs.py. And the flashlight:
//   Valve's FLASHLIGHT combo, unshadowed, as static index 4 (SHADER_DRAW;
//   docs/RENDERER.md 5.11). Still ignored: $phong,
//   $detail, $lightwarptexture, $rimlight, $selfillummask, $selfillumfresnel,
//   $color / $color2 / alpha modulation, $basetexturetransform (base pass),
//   $nocull, $additive (docs/RENDERER.md 5.9).
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"   // HL2U: the flashlight pass's constants

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

BEGIN_SHADER( VertexLitGenericWiiU,
              "Base texture lit by the ambient cube. The model shader for the "
              "Wii U GX2 backend." )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( ALPHATESTREFERENCE, SHADER_PARAM_TYPE_FLOAT, "0",
                      "Alpha below this is discarded rather than drawn" )
        SHADER_PARAM( ENVMAP, SHADER_PARAM_TYPE_TEXTURE, "",
                      "Cubemap reflected off this surface" )
        SHADER_PARAM( ENVMAPTINT, SHADER_PARAM_TYPE_COLOR, "[1 1 1]",
                      "How strongly, and in what colour, the reflection shows" )
        SHADER_PARAM( ENVMAPMASK, SHADER_PARAM_TYPE_TEXTURE, "",
                      "Where the reflection shows: its colour scales the envmap" )
        // HL2U: lit per pixel through Valve's bump path (below).
        SHADER_PARAM( BUMPMAP, SHADER_PARAM_TYPE_TEXTURE, "",
                      "Normal map; also the reflection's mask under "
                      "$normalmapalphaenvmapmask" )
        // HL2U: as Valve's VertexLitGeneric (vertexlitgeneric_dx9.cpp).
        SHADER_PARAM( ENVMAPCONTRAST, SHADER_PARAM_TYPE_FLOAT, "0.0",
                      "contrast 0 == normal 1 == color*color" )
        SHADER_PARAM( ENVMAPSATURATION, SHADER_PARAM_TYPE_FLOAT, "1.0",
                      "saturation 0 == greyscale 1 == normal" )
        // HL2U: as Valve's VertexLitGeneric; read by the flashlight pass.
        SHADER_PARAM( FLASHLIGHTNOLAMBERT, SHADER_PARAM_TYPE_INTEGER, "0",
                      "Flashlight pass sets N.L=1.0" )
        SHADER_PARAM( SELFILLUMTINT, SHADER_PARAM_TYPE_COLOR, "[1 1 1]",
                      "Self-illumination tint" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        // HL2U: as Valve's VertexLitGeneric (InitParamsVertexLitGeneric_DX9).
        // The engine only computes lighting for a model one of whose
        // materials IsVertexLit() (modelloader.cpp sets MODELFLAG_VERTEXLIT
        // from it); without the flag the ambient cube arrives black. And the
        // shader does skin in the vertex program.
        SET_FLAGS2( MATERIAL_VAR2_SUPPORTS_HW_SKINNING );
        SET_FLAGS2( MATERIAL_VAR2_LIGHTING_VERTEX_LIT );

        // HL2U: $selfillum, as InitParamsVertexLitGeneric_DX9.
        if ( !params[SELFILLUMTINT]->IsDefined() )
        {
            params[SELFILLUMTINT]->SetVecValue( 1.0f, 1.0f, 1.0f );
        }
        if ( !params[BASETEXTURE]->IsDefined() )
        {
            CLEAR_FLAGS( MATERIAL_VAR_SELFILLUM );
        }

        // HL2U: InitParamsVertexLitGeneric_DX9's InitFloatParam defaults.
        if ( !params[ENVMAPCONTRAST]->IsDefined() )
        {
            params[ENVMAPCONTRAST]->SetFloatValue( 0.0f );
        }
        if ( !params[ENVMAPSATURATION]->IsDefined() )
        {
            params[ENVMAPSATURATION]->SetFloatValue( 1.0f );
        }

        // HL2U: InitParamsVertexLitGeneric_DX9's bump rules
        // (vertexlitgeneric_dx9_helper.cpp). A bumped material draws through
        // the bump path, which takes its reflection mask from the normal
        // map's alpha only - so $envmapmask goes, and without
        // $normalmapalphaenvmapmask the envmap goes with it, as on PC.
        if ( g_pConfig->UseBumpmapping() && params[BUMPMAP]->IsDefined() )
        {
            SET_FLAGS2( MATERIAL_VAR2_NEEDS_TANGENT_SPACES );
        }
        else // no tangent space needed
        {
            CLEAR_FLAGS( MATERIAL_VAR_NORMALMAPALPHAENVMAPMASK );
        }

        bool hasNormalMapAlphaEnvmapMask = IS_FLAG_SET( MATERIAL_VAR_NORMALMAPALPHAENVMAPMASK );
        if ( hasNormalMapAlphaEnvmapMask )
        {
            params[ENVMAPMASK]->SetUndefined();
            CLEAR_FLAGS( MATERIAL_VAR_BASEALPHAENVMAPMASK );
        }

        if ( IS_FLAG_SET( MATERIAL_VAR_BASEALPHAENVMAPMASK ) &&
             params[BUMPMAP]->IsDefined() && !hasNormalMapAlphaEnvmapMask )
        {
            Warning( "material %s has a normal map and $basealphaenvmapmask.  Must use $normalmapalphaenvmapmask to get specular.\n\n", pMaterialName );
            params[ENVMAP]->SetUndefined();
        }

        if ( params[ENVMAPMASK]->IsDefined() && params[BUMPMAP]->IsDefined() )
        {
            params[ENVMAPMASK]->SetUndefined();
            if ( !hasNormalMapAlphaEnvmapMask )
            {
                Warning( "material %s has a normal map and an envmapmask.  Must use $normalmapalphaenvmapmask.\n\n", pMaterialName );
                params[ENVMAP]->SetUndefined();
            }
        }
    }

    SHADER_INIT
    {
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );

            // HL2U: InitVertexLitGeneric_DX9: the mask is the base alpha
            // ($selfillummask and $selfillumfresnel are not ported).
            if ( !params[BASETEXTURE]->GetTextureValue()->IsTranslucent() )
            {
                CLEAR_FLAGS( MATERIAL_VAR_SELFILLUM );
            }
        }

        if ( params[ENVMAPMASK]->IsDefined() )
        {
            LoadTexture( ENVMAPMASK );
        }
        // HL2U: InitVertexLitGeneric_DX9.
        if ( g_pConfig->UseBumpmapping() )
        {
            if ( params[BUMPMAP]->IsDefined() )
            {
                LoadBumpMap( BUMPMAP );
                SET_FLAGS2( MATERIAL_VAR2_DIFFUSE_BUMPMAPPED_MODEL );
            }
        }

        if ( params[ENVMAP]->IsDefined() )
        {
            // "env_cubemap" is not a texture name. It is a placeholder meaning
            // "the nearest cubemap the map baked at my position", and the
            // engine substitutes the real one per instance - CMaterial flags it
            // with MATERIAL_VAR2_USES_ENV_CUBEMAP and the render path binds
            // TEXTURE_LOCAL_ENV_CUBEMAP for that draw.
            //
            // This port has no per-instance cubemap machinery, and LoadCubeMap
            // on the literal string produces a texture that samples as flat
            // magenta - which is what every reflective HL2 prop rendered as:
            // benches, lamp posts, barricades and awnings all solid magenta
            // while the plain ones (a bollard, the trees) were correct.
            //
            // Treat it as absent until the real thing exists. A prop that
            // renders unreflective is wrong in a way you have to know the
            // material to notice; one that renders magenta is wrong in a way
            // that hides everything else about it.
            const char *pszEnvMap = params[ENVMAP]->GetStringValue();
            if ( pszEnvMap && !Q_strnicmp( pszEnvMap, "env_cubemap", 11 ) )
            {
                params[ENVMAP]->SetUndefined();
            }
            else
            {
                LoadCubeMap( ENVMAP );
            }
        }
    }

    SHADER_DRAW
    {
        // HL2U: Valve's flashlight pass (DrawVertexLitGeneric_DX9_Internal
        // with bHasFlashlight; vertexlit_and_unlit_generic_vs20 / _ps2x,
        // FLASHLIGHT 1, FLASHLIGHTSHADOWS 0): in the flashlight snapshot the
        // material draws only the additive projected-cookie pass - no envmap,
        // no self-illumination (Valve drops both under FLASHLIGHT). Static
        // index 4 of wiiu_vertexlit_vs / _ps, the programs from
        // tools/gen_flashlight_programs.py. Not ported: the bumped variant
        // (vertexlit_and_unlit_generic_bump_ps2x FLASHLIGHT 1 lights by the
        // normal map; here a bumped material is lit by its vertex normal).
        if ( UsingFlashlight( params ) )
        {
            SHADOW_STATE
            {
                const bool bIsAlphaTested = IS_FLAG_SET( MATERIAL_VAR_ALPHATEST );
                pShaderShadow->EnableAlphaTest( bIsAlphaTested );
                if ( params[ALPHATESTREFERENCE]->GetFloatValue() > 0.0f )
                {
                    pShaderShadow->AlphaFunc( SHADER_ALPHAFUNC_GEQUAL, params[ALPHATESTREFERENCE]->GetFloatValue() );
                }

                if ( params[BASETEXTURE]->IsTexture() )
                {
                    SetAdditiveBlendingShadowState( BASETEXTURE, true );
                }
                else
                {
                    SetAdditiveBlendingShadowState( ENVMAPMASK, false );
                }

                if ( bIsAlphaTested )
                {
                    // disable alpha test and use the zfunc zequals since alpha isn't guaranteed to
                    // be the same on both the regular pass and the flashlight pass.
                    pShaderShadow->EnableAlphaTest( false );
                    pShaderShadow->DepthFunc( SHADER_DEPTHFUNC_EQUAL );
                }

                // Be sure not to write to dest alpha
                pShaderShadow->EnableAlphaWrites( false );

                pShaderShadow->EnableBlending( true );
                pShaderShadow->EnableDepthWrites( false );

                pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );	// basetexture
                pShaderShadow->EnableTexture( SHADER_SAMPLER7, true );	// Flashlight cookie

                // Valve declares the 4D user data here for every material
                // (its flashlight shaders take the bump path's layout); the
                // port's unbumped programs do not read it, so it is kept to
                // the materials whose base pass declares it already, and the
                // model's vertex format is the same with the flashlight on.
                int nTexCoordDims = 2;
                pShaderShadow->VertexShaderVertexFormat(
                    VERTEX_POSITION | VERTEX_NORMAL | VERTEX_COLOR,
                    1, &nTexCoordDims, params[BUMPMAP]->IsTexture() ? 4 : 0 );

                pShaderShadow->SetVertexShader( "wiiu_vertexlit_vs", 4 );
                pShaderShadow->SetPixelShader( "wiiu_vertexlit_ps", 4 );

                FogToBlack();
            }
            DYNAMIC_STATE
            {
                if ( params[BASETEXTURE]->IsTexture() )
                {
                    BindTexture( SHADER_SAMPLER0, BASETEXTURE, FRAME );
                }
                else
                {
                    pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );
                }

                // cBaseTexCoordTransform (vertex C48, C49).
                wiiu_shader::SetVertexShaderTextureTransform( pShaderAPI, params,
                    VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, BASETEXTURETRANSFORM );

                // flashlightfixme: put this in common code.
                VMatrix worldToTexture;
                const FlashlightState_t &flashlightState = pShaderAPI->GetFlashlightState( worldToTexture );
                wiiu_shader::SetFlashLightColorFromState( flashlightState, pShaderAPI, 28,
                                                          params[FLASHLIGHTNOLAMBERT]->GetIntValue() != 0 );

                BindTexture( SHADER_SAMPLER7, flashlightState.m_pSpotlightTexture, flashlightState.m_nSpotlightTextureFrame );

                float atten_pos[8];
                atten_pos[0] = flashlightState.m_fConstantAtten;			// Set the flashlight attenuation factors
                atten_pos[1] = flashlightState.m_fLinearAtten;
                atten_pos[2] = flashlightState.m_fQuadraticAtten;
                atten_pos[3] = flashlightState.m_FarZ;
                atten_pos[4] = flashlightState.m_vecLightOrigin[0];			// Set the flashlight origin
                atten_pos[5] = flashlightState.m_vecLightOrigin[1];
                atten_pos[6] = flashlightState.m_vecLightOrigin[2];
                atten_pos[7] = 1.0f;
                pShaderAPI->SetPixelShaderConstant( 22, atten_pos, 2 );

                pShaderAPI->SetPixelShaderConstant( 24, worldToTexture.Base(), 4 );

                pShaderAPI->SetVertexShaderIndex( wiiu_shader::SkinningCombo( pShaderAPI ) );
            }
            Draw();
            return;
        }

        SHADOW_STATE
        {
            pShaderShadow->EnableDepthTest( true );
            pShaderShadow->DepthFunc( SHADER_DEPTHFUNC_NEAREROREQUAL );
            pShaderShadow->EnableCulling( true );

            const bool bAlphaTest = IS_FLAG_SET( MATERIAL_VAR_ALPHATEST );
            const bool bTranslucent = IS_FLAG_SET( MATERIAL_VAR_TRANSLUCENT );

            if ( bAlphaTest )
            {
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
            pShaderShadow->EnableDepthWrites( !bTranslucent );

            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            // Whether a material reflects is fixed when it is compiled, so it
            // picks a static combo. Skinning stays on the dynamic index - the
            // two axes are independent, which is the point of having both.
            const bool bEnvMap = params[ENVMAP]->IsDefined();
            // HL2U: Valve's bHasBump. The bump path has its own mask (the
            // normal map's alpha) and needs tangent S as 4D user data.
            const bool bHasBump = params[BUMPMAP]->IsTexture();
            int userDataSize = 0;
            if ( bEnvMap )
            {
                pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );
                if ( !bHasBump )
                {
                    pShaderShadow->EnableTexture( SHADER_SAMPLER2, true );   // the reflection's mask
                }
            }
            if ( bHasBump )
            {
                pShaderShadow->EnableTexture( SHADER_SAMPLER3, true );
                userDataSize = 4; // tangent S
            }

            // VERTEX_NORMAL is what separates this from every shader written
            // here so far. A lightmapped surface needs no normal - its lighting
            // was baked into a page - but an ambient cube is a function of
            // direction, so the normal is the input.
            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_NORMAL | VERTEX_COLOR,
                1, &nTexCoordDims, userDataSize );

            // HL2U: static 2 / 3 are the bump path without / with CUBEMAP
            // (vertexlit_and_unlit_generic_bump_vs20 / _ps2x).
            // + 8 is $selfillum (tools/gen_selfillum_programs.py).
            const int nStaticIndex = ( bHasBump ? 2 : 0 ) + ( bEnvMap ? 1 : 0 ) +
                                     ( IS_FLAG_SET( MATERIAL_VAR_SELFILLUM ) ? 8 : 0 );
            pShaderShadow->SetVertexShader( "wiiu_vertexlit_vs", nStaticIndex );
            pShaderShadow->SetPixelShader( "wiiu_vertexlit_ps", nStaticIndex );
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

            const float flHalfLambert = IS_FLAG_SET( MATERIAL_VAR_HALFLAMBERT ) ? 1.0f : 0.0f;
            float halfLambert[4] = { flHalfLambert, 0.0f, 0.0f, 0.0f };

            // HL2U: Valve's bump path (vertexlitgeneric_dx9_helper.cpp): the
            // normal map on sampler 3, the ambient cube and the lights as
            // pixel-shader constants, since the lighting is per pixel.
            const bool bHasBump = params[BUMPMAP]->IsTexture();

            // HL2U: $selfillumtint in pixel C4.yzw: linear for the bump
            // programs, whose light is linear, and gamma for the others.
            const bool bSelfIllum = IS_FLAG_SET( MATERIAL_VAR_SELFILLUM );
            float selfIllumTint[4] = { flHalfLambert, 0.0f, 0.0f, 0.0f };
            if ( bSelfIllum )
            {
                params[SELFILLUMTINT]->GetVecValue( &selfIllumTint[1], 3 );
                for ( int i = 1; !bHasBump && i < 4; ++i )
                {
                    selfIllumTint[i] = powf( MAX( selfIllumTint[i], 0.0f ), 1.0f / 2.2f );
                }
                pShaderAPI->SetPixelShaderConstant( 4, selfIllumTint, 1 );
            }
            if ( bHasBump )
            {
                if ( !g_pConfig->m_bFastNoBump )
                {
                    BindTexture( SHADER_SAMPLER3, BUMPMAP, -1 );
                }
                else
                {
                    pShaderAPI->BindStandardTexture( SHADER_SAMPLER3, TEXTURE_NORMALMAP_FLAT );
                }
                pShaderAPI->SetPixelShaderStateAmbientLightCube( 5 );
                pShaderAPI->CommitPixelShaderLighting( 13 );
                if ( !bSelfIllum )
                {
                    pShaderAPI->SetPixelShaderConstant( 4, halfLambert, 1 );
                }
            }
            else
            {
                pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, halfLambert, 1 );
            }

            if ( params[ENVMAP]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER1, ENVMAP, FRAME );

                float tint[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
                params[ENVMAPTINT]->GetVecValue( tint, 3 );
                // HL2U: $envmapcontrast rides in C1.w and $envmapsaturation
                // in C3, applied after the tint as Valve's pixel shaders do
                // (vertexlit_and_unlit_generic_bump_ps2x.fxc). Without them
                // the train seats' reflection ($envmapcontrast 1) was added
                // unsquared - glossy white streaks over the vinyl.
                tint[3] = params[ENVMAPCONTRAST]->GetFloatValue();
                pShaderAPI->SetPixelShaderConstant( 1, tint, 1 );

                float saturation[4] = { 1.0f, 1.0f, 1.0f, 0.0f };
                params[ENVMAPSATURATION]->GetVecValue( saturation, 3 );
                pShaderAPI->SetPixelShaderConstant( 3, saturation, 1 );

                // The reflection's mask - Valve's specularFactor
                // (vertexlit_and_unlit_generic_ps2x.fxc): $envmapmask's
                // colour, or the normal map's alpha under
                // $normalmapalphaenvmapmask, times ( 1 - base alpha ) under
                // $basealphaenvmapmask. One program serves all of them: the
                // mask texture is white when there is none, and C2 says
                // whether to take its alpha ( .z ) and how the base alpha
                // enters ( .x + .y * alpha ). Without a mask the reflection
                // was added at full strength, which washed out every prop
                // whose material relies on one - most reflective ones do.
                float maskSel[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
                if ( bHasBump )
                {
                    // HL2U: the bump program reads only C2.z - Valve's
                    // NORMALMAPALPHAENVMAPMASK combo; sampler 2 is unused.
                    maskSel[2] = IS_FLAG_SET( MATERIAL_VAR_NORMALMAPALPHAENVMAPMASK ) ? 1.0f : 0.0f;
                }
                else if ( params[ENVMAPMASK]->IsTexture() )
                {
                    BindTexture( SHADER_SAMPLER2, ENVMAPMASK, -1 );
                }
                else if ( IS_FLAG_SET( MATERIAL_VAR_NORMALMAPALPHAENVMAPMASK ) &&
                          params[BUMPMAP]->IsTexture() )
                {
                    BindTexture( SHADER_SAMPLER2, BUMPMAP, -1 );
                    maskSel[2] = 1.0f;
                }
                else
                {
                    pShaderAPI->BindStandardTexture( SHADER_SAMPLER2, TEXTURE_WHITE );
                }
                if ( IS_FLAG_SET( MATERIAL_VAR_BASEALPHAENVMAPMASK ) )
                {
                    maskSel[0] = 1.0f;
                    maskSel[1] = -1.0f;
                }
                pShaderAPI->SetPixelShaderConstant( 2, maskSel, 1 );
            }

            // Skinning is a per-draw property, not a per-material one: the same
            // material draws a static prop and an animated one. So it selects a
            // combo of this shader rather than a different shader, which is
            // what the dynamic index is for.
            // The combo is the bone count: 0 unskinned, 1 rigid, 2 and 3
            // weighted. Clamped because the constant file holds a fixed number
            // of matrices and a shader picked for four bones would read past
            // the three the vertex format carries.
            int nBones = pShaderAPI->GetCurrentNumBones();
            if ( nBones > 3 )
            {
                nBones = 3;
            }
            pShaderAPI->SetVertexShaderIndex( nBones );
        }

        Draw();
    }

END_SHADER

//-----------------------------------------------------------------------------
// Every model material in the game names one of these.
DEFINE_FALLBACK_SHADER( VertexLitGeneric, VertexLitGenericWiiU )
DEFINE_FALLBACK_SHADER( VertexLitGeneric_DX9, VertexLitGenericWiiU )
DEFINE_FALLBACK_SHADER( VertexLitGeneric_DX8, VertexLitGenericWiiU )
DEFINE_FALLBACK_SHADER( VertexLitGeneric_DX7, VertexLitGenericWiiU )
DEFINE_FALLBACK_SHADER( VertexLitGeneric_DX6, VertexLitGenericWiiU )
DEFINE_FALLBACK_SHADER( VortWarp, VertexLitGenericWiiU )
DEFINE_FALLBACK_SHADER( VortWarp_DX9, VertexLitGenericWiiU )
DEFINE_FALLBACK_SHADER( VortWarp_DX8, VertexLitGenericWiiU )
DEFINE_FALLBACK_SHADER( VortWarp_DX7, VertexLitGenericWiiU )
DEFINE_FALLBACK_SHADER( ParticleLitGeneric, VertexLitGenericWiiU )
DEFINE_FALLBACK_SHADER( ParticleLitGeneric_DX9, VertexLitGenericWiiU )

