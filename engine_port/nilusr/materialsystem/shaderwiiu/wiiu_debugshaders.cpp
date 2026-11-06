//=============================================================================
// The diagnostic overlay shaders: DebugLuxels, Fillrate, DebugDepth,
// DebugNormalMap and DebugDrawEnvmapMask.
//
// The engine's InitDebugMaterials loads a material on each at startup
// (___debugnormalmap_1, ___debugdrawenvmapmask_2, ___debugdepth_3/4,
// ___fillrate_0, debug/debugluxels), and a cvar swaps them over the scene:
// mat_luxels, mat_fillrate, mat_normalmaps, mat_showenvmapmask,
// mat_debugdepth. They do nothing in normal play. Without them registered the
// material system substituted a wireframe shader (docs/ENGINE_BRINGUP.md
// section 9.14) - harmless, but "unknown shader" logged for each.
//
// Each is Valve's, with the render state unchanged. Where a standard program
// already does the work it is used; where one does not, there is a small
// program of its own (debugluxel, fillrate, debugdepth in shaders/latte/).
//
// Common departures from Valve, stated once:
//   - Not skinned. Valve's vertex shaders skin on the GPU; these draw an
//     unskinned position, so a skinned model shows in its bind pose under an
//     overlay. They are world-and-prop diagnostics and none of them sets
//     MATERIAL_VAR2_SUPPORTS_HW_SKINNING, so the engine software-skins what it
//     draws with them.
//   - No fog (every one of Valve's passes the fog type NONE anyway) and no
//     vertex compression.
//
// Per shader:
//   DebugLuxels   - exact apart from the above.
//   Fillrate      - exact; the constant is in pixel c1 rather than c0 because
//                   the backend rewrites c0 with the fog colour every draw.
//   DebugDepth    - the three mat_debugdepth* cvars are not exposed; Valve's
//                   defaults (mode 0, 128, 256) are used.
//   DebugNormalMap- the $bumptransform is not applied (the standard textured
//                   program has no texture transform); the normal map is shown
//                   untransformed.
//   DebugDrawEnvmapMask - $showalpha is not honoured: the base texture's
//                   colour is always shown, never its alpha as grey.
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

//-----------------------------------------------------------------------------
// DebugLuxels: a checkerboard addressed in lightmap space.
//-----------------------------------------------------------------------------
BEGIN_SHADER_FLAGS( DebugLuxels, "Help for DebugLuxels", SHADER_NOT_EDITABLE )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( NOSCALE, SHADER_PARAM_TYPE_BOOL, "0", "fixme" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        SET_FLAGS( MATERIAL_VAR_NO_DEBUG_OVERRIDE );
        SET_FLAGS2( MATERIAL_VAR2_LIGHTING_LIGHTMAP );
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

            SetDefaultBlendingShadowState( BASETEXTURE );
            DisableFog();
            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 2, NULL, 0 );

            pShaderShadow->SetVertexShader( "wiiu_debugluxel_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_debugluxel_ps", 0 );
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

            int texCoordScaleX = 1, texCoordScaleY = 1;
            if ( !params[NOSCALE]->GetIntValue() )
            {
                pShaderAPI->GetLightmapDimensions( &texCoordScaleX, &texCoordScaleY );
            }

            // Texture scale transform.
            float transformation[8] = { (float)texCoordScaleX, 0.0f, 0.0f, 0.0f,
                                        0.0f, (float)texCoordScaleY, 0.0f, 0.0f };
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, transformation, 2 );
        }

        Draw();
    }

END_SHADER

//-----------------------------------------------------------------------------
// Fillrate: every draw adds a little red, so overdraw shows as brightness.
// Two passes: the filled surface, then its edges in a faint cyan.
//-----------------------------------------------------------------------------
BEGIN_SHADER_FLAGS( Fillrate, "Help for Fillrate", SHADER_NOT_EDITABLE )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( PASSCOUNT, SHADER_PARAM_TYPE_INTEGER, "1", "Number of passes for this material" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
    }

    SHADER_INIT
    {
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableDepthTest( false );
            pShaderShadow->EnableDepthWrites( false );
            pShaderShadow->EnableBlending( true );
            pShaderShadow->BlendFunc( SHADER_BLEND_ONE, SHADER_BLEND_ONE );
            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, 0, 0 );

            pShaderShadow->SetVertexShader( "wiiu_fillrate_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_fillrate_ps", 0 );
        }

        DYNAMIC_STATE
        {
            int numPasses = params[PASSCOUNT]->GetIntValue();
            float color[4];
            if ( g_pConfig->bMeasureFillRate )
            {
                // Pixel shader constants are 1.7 on the hardware Valve wrote
                // this for, so 2/255 per pass, halved again in the shader.
                color[0] = numPasses * ( 2.0f / 255.0f );
            }
            else
            {
                color[0] = ( 16 * numPasses ) * ( 2.0f / 255.0f );
            }
            color[1] = 0.0f;
            color[2] = 0.0f;
            color[3] = 0.0f;
            pShaderAPI->SetPixelShaderConstant( 1, color, 1 );
        }
        Draw();

        SHADOW_STATE
        {
            pShaderShadow->EnableDepthTest( false );
            pShaderShadow->EnableDepthWrites( false );
            pShaderShadow->EnableBlending( true );
            pShaderShadow->BlendFunc( SHADER_BLEND_ONE, SHADER_BLEND_ONE );
            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, 0, 0 );
            pShaderShadow->PolyMode( SHADER_POLYMODEFACE_FRONT_AND_BACK, SHADER_POLYMODE_LINE );

            pShaderShadow->SetVertexShader( "wiiu_fillrate_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_fillrate_ps", 0 );
        }

        DYNAMIC_STATE
        {
            float color[4] = { 0.0f, 0.05f, 0.05f, 0.0f };
            pShaderAPI->SetPixelShaderConstant( 1, color, 1 );
        }
        Draw();
    }

END_SHADER

//-----------------------------------------------------------------------------
// DebugDepth: clip-space z (mode 0) or w (mode 1) as a grey ramp.
//-----------------------------------------------------------------------------
BEGIN_SHADER_FLAGS( DebugDepth, "Help for DebugDepth", SHADER_NOT_EDITABLE )

    BEGIN_SHADER_PARAMS
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
    }

    SHADER_INIT
    {
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            unsigned int flags = VERTEX_POSITION | VERTEX_FORMAT_COMPRESSED;
            int nTexCoordCount = 1;
            int userDataSize = 0;
            pShaderShadow->VertexShaderVertexFormat( flags, nTexCoordCount, NULL, userDataSize );

            pShaderShadow->SetVertexShader( "wiiu_debugdepth_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_debugdepth_ps", 0 );
        }

        DYNAMIC_STATE
        {
            // Valve's cvar defaults: mat_debugdepthmode 0, mat_debugdepthval
            // 128, mat_debugdepthvalmax 256.
            const int   nDepthMode = 0;
            const float flDepthFactor = 128.0f;
            const float flDepthFactorMax = 256.0f;

            float vecZFilter[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
            vecZFilter[nDepthMode] = 1.0f;
            pShaderAPI->SetPixelShaderConstant( 1, vecZFilter, 1 );

            float vecModulationColor[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
            if ( IS_FLAG_SET( MATERIAL_VAR_DECAL ) )
            {
                vecModulationColor[0] = 0.0f;
            }
            pShaderAPI->SetPixelShaderConstant( 2, vecModulationColor, 1 );

            float vecZFactor[4] = { flDepthFactorMax - flDepthFactor, flDepthFactor, 1.0f, 1.0f };
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, vecZFactor, 1 );
        }
        Draw();
    }

END_SHADER

//-----------------------------------------------------------------------------
// DebugNormalMap: the bump map shown as an unlit texture.
//-----------------------------------------------------------------------------
BEGIN_SHADER_FLAGS( DebugNormalMap, "Help for DebugNormalMap", SHADER_NOT_EDITABLE )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( BUMPMAP, SHADER_PARAM_TYPE_TEXTURE, "shadertest/WorldDiffuseBumpMap_bump", "bump map" )
        SHADER_PARAM( BUMPFRAME, SHADER_PARAM_TYPE_INTEGER, "0", "frame number for $bumpmap" )
        SHADER_PARAM( BUMPTRANSFORM, SHADER_PARAM_TYPE_MATRIX,
                      "center .5 .5 scale 1 1 rotate 0 translate 0 0", "$bumpmap texcoord transform" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
    }

    SHADER_INIT
    {
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            unsigned int flags = VERTEX_POSITION | VERTEX_FORMAT_COMPRESSED;
            int nTexCoordCount = 1;
            int userDataSize = 0;
            pShaderShadow->VertexShaderVertexFormat( flags, nTexCoordCount, NULL, userDataSize );

            // The standard unlit textured program, vertex colour fetched as
            // white (static 1), as Valve's unlitgeneric with no $vertexcolor.
            pShaderShadow->SetVertexShader( "wiiu_textured_vs", 1 );
            pShaderShadow->SetPixelShader( "wiiu_textured_ps", 1 );
        }

        DYNAMIC_STATE
        {
            if ( params[BUMPMAP]->IsTexture() )
            {
                BindTexture( SHADER_SAMPLER0, BUMPMAP, BUMPFRAME );
            }
            else
            {
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_NORMALMAP_FLAT );
            }
        }
        Draw();
    }

END_SHADER

//-----------------------------------------------------------------------------
// DebugDrawEnvmapMask: the base texture shown unlit.
//-----------------------------------------------------------------------------
BEGIN_SHADER_FLAGS( DebugDrawEnvmapMask, "Help for DebugDrawEnvmapMask", SHADER_NOT_EDITABLE )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( SHOWALPHA, SHADER_PARAM_TYPE_INTEGER, "0", "" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
    }

    SHADER_INIT
    {
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            unsigned int flags = VERTEX_POSITION | VERTEX_FORMAT_COMPRESSED;
            int nTexCoordCount = 1;
            int userDataSize = 0;
            pShaderShadow->VertexShaderVertexFormat( flags, nTexCoordCount, NULL, userDataSize );

            pShaderShadow->SetVertexShader( "wiiu_textured_vs", 1 );
            pShaderShadow->SetPixelShader( "wiiu_textured_ps", 1 );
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
        }
        Draw();
    }

END_SHADER
