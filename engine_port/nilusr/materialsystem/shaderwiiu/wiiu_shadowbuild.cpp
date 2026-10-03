//=============================================================================
// ShadowBuild_DX9 - draws a shadow caster into a shadow texture.
//
// Valve's stdshaders/shadowbuild_dx9.cpp. engine/shadowbuild (loaded by the
// engine, matsys_interface.cpp g_pMaterialShadowBuild) and the client's shadow
// manager draw each shadow-casting model with it into a render target; the
// target is then projected onto the world with the Shadow shader.
//
// What it draws: white, with alpha = the model's base texture alpha times the
// material's alpha modulation, added into the target (blend ONE, ONE) with the
// depth test always passing and no depth write. What accumulates is coverage;
// only its alpha is read back. The base texture, and its texture transform, are
// taken from the material named by $translucent_material - the caster's own -
// so a cut-out model casts a cut-out shadow. A caster with none draws solid:
// the standard fullbright lightmap texture is all alpha.
//
// Programs: depthuv.vsh (position, texcoord transform, modulation colour; and
// the skinned and weighted versions) with shadowbuild.psh. Skinning is the
// dynamic index, as in VertexLitGenericWiiU.
//
// Differences from Valve:
//   - No sRGB read of the texture or write of the target (this backend has no
//     sRGB). Only alpha is used, and alpha is linear either way.
//   - No fog; neither Valve's pixel shader nor the target uses it.
//   - Vertex compression is not used (VERTEX_FORMAT_COMPRESSED is stripped).
//   - Alpha modulation reaches the pixel shader as the material's alpha in
//     c47.w, as Valve's cModulationColor does; Valve's own FIXME ("What about
//     alpha modulation?") applies equally.
//
// NEEDS RENDER-TARGET SUPPORT TO DO ANYTHING USEFUL. This backend's
// SetRenderTarget is a stub that leaves the framebuffer bound
// (gx2_framebuffer.cpp, "Offscreen render targets not yet supported"), so a
// ShadowBuild draw today lands in the scene, as additive white. The shader
// state here is complete; the target it draws into is the missing half.
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( ShadowBuild, ShadowBuild_DX9 )

BEGIN_SHADER_FLAGS( ShadowBuild_DX9, "Help for ShadowBuild", SHADER_NOT_EDITABLE )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( TRANSLUCENT_MATERIAL, SHADER_PARAM_TYPE_MATERIAL, "",
                      "Points to a material to grab translucency from" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        SET_FLAGS2( MATERIAL_VAR2_SUPPORTS_HW_SKINNING );
        SET_FLAGS( MATERIAL_VAR_NO_DEBUG_OVERRIDE );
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
            // Add the alphas into the frame buffer.
            EnableAlphaBlending( SHADER_BLEND_ONE, SHADER_BLEND_ONE );

            // Base texture: used only for its alpha.
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            pShaderShadow->EnableAlphaWrites( true );
            pShaderShadow->EnableDepthWrites( false );
            pShaderShadow->DepthFunc( SHADER_DEPTHFUNC_ALWAYS );

            unsigned int flags = VERTEX_POSITION | VERTEX_FORMAT_COMPRESSED;
            unsigned int nTexCoordCount = 1;
            unsigned int userDataSize = 0;
            pShaderShadow->VertexShaderVertexFormat( flags, nTexCoordCount, NULL, userDataSize );

            pShaderShadow->SetVertexShader( "wiiu_shadowbuild_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_shadowbuild_ps", 0 );
        }

        DYNAMIC_STATE
        {
            // cModulationColor: the material's colour and alpha.
            float color[4];
            ComputeModulationColor( color );
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_MODULATION_COLOR, color, 1 );

            // Snack important parameters from the original material.
            // FIXME (Valve's): what about alpha modulation?
            ITexture *pTexture = NULL;
            IMaterialVar **ppTranslucentParams = NULL;
            if ( params[TRANSLUCENT_MATERIAL]->IsDefined() )
            {
                IMaterial *pMaterial = params[TRANSLUCENT_MATERIAL]->GetMaterialValue();
                if ( pMaterial )
                {
                    ppTranslucentParams = pMaterial->GetShaderParams();
                    if ( ppTranslucentParams[BASETEXTURE]->IsTexture() )
                    {
                        pTexture = ppTranslucentParams[BASETEXTURE]->GetTextureValue();
                    }
                }
            }

            if ( pTexture )
            {
                BindTexture( SHADER_SAMPLER0, pTexture, ppTranslucentParams[FRAME]->GetIntValue() );
                wiiu_shader::SetVertexShaderTextureTransform(
                    pShaderAPI, ppTranslucentParams, VERTEX_SHADER_SHADER_SPECIFIC_CONST_0,
                    BASETEXTURETRANSFORM );
            }
            else
            {
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_LIGHTMAP_FULLBRIGHT );
                wiiu_shader::SetIdentityTextureTransform(
                    pShaderAPI, VERTEX_SHADER_SHADER_SPECIFIC_CONST_0 );
            }

            pShaderAPI->SetVertexShaderIndex( wiiu_shader::SkinningCombo( pShaderAPI ) );
        }

        Draw();
    }

END_SHADER
