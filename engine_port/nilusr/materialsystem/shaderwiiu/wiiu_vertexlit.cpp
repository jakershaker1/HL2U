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
//=============================================================================

#include "shaderlib/cshader.h"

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
        SHADER_PARAM( BUMPMAP, SHADER_PARAM_TYPE_TEXTURE, "",
                      "Normal map. Not lit by here; its alpha masks the "
                      "reflection under $normalmapalphaenvmapmask" )
        // HL2U: as Valve's VertexLitGeneric (vertexlitgeneric_dx9.cpp).
        SHADER_PARAM( ENVMAPCONTRAST, SHADER_PARAM_TYPE_FLOAT, "0.0",
                      "contrast 0 == normal 1 == color*color" )
        SHADER_PARAM( ENVMAPSATURATION, SHADER_PARAM_TYPE_FLOAT, "1.0",
                      "saturation 0 == greyscale 1 == normal" )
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

        // HL2U: InitParamsVertexLitGeneric_DX9's InitFloatParam defaults.
        if ( !params[ENVMAPCONTRAST]->IsDefined() )
        {
            params[ENVMAPCONTRAST]->SetFloatValue( 0.0f );
        }
        if ( !params[ENVMAPSATURATION]->IsDefined() )
        {
            params[ENVMAPSATURATION]->SetFloatValue( 1.0f );
        }
    }

    SHADER_INIT
    {
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }

        if ( params[ENVMAPMASK]->IsDefined() )
        {
            LoadTexture( ENVMAPMASK );
        }
        if ( params[BUMPMAP]->IsDefined() && IS_FLAG_SET( MATERIAL_VAR_NORMALMAPALPHAENVMAPMASK ) )
        {
            LoadBumpMap( BUMPMAP );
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
            if ( bEnvMap )
            {
                pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );
                pShaderShadow->EnableTexture( SHADER_SAMPLER2, true );   // the reflection's mask
            }

            // VERTEX_NORMAL is what separates this from every shader written
            // here so far. A lightmapped surface needs no normal - its lighting
            // was baked into a page - but an ambient cube is a function of
            // direction, so the normal is the input.
            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_NORMAL | VERTEX_COLOR,
                1, &nTexCoordDims, 0 );

            pShaderShadow->SetVertexShader( "wiiu_vertexlit_vs", bEnvMap ? 1 : 0 );
            pShaderShadow->SetPixelShader( "wiiu_vertexlit_ps", bEnvMap ? 1 : 0 );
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

            // Skinning is a per-draw property, not a per-material one: the same
            // material draws a static prop and an animated one. So it selects a
            // combo of this shader rather than a different shader, which is
            // what the dynamic index is for.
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
                if ( params[ENVMAPMASK]->IsTexture() )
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
//-----------------------------------------------------------------------------
DEFINE_FALLBACK_SHADER( VertexLitGeneric, VertexLitGenericWiiU )
