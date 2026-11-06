//=============================================================================
// Cable_DX9 - ropes and cables.
//
// Valve's stdshaders/cable_dx9.cpp. cable/cable and the other rope materials
// (cable/rope, cable/xbeam, cable/chain ...) name it; the client builds the
// rope as a camera-facing ribbon (c_rope.cpp) with the engine's lighting at
// each node in the vertex colour and two texture coordinate sets: the first
// addresses the normal map, the second the base texture.
//
// What it draws: the base texture lit by a half-lambert of the normal map's
// blue channel, tinted by the vertex colour (cable.psh). $translucent turns on
// alpha blending with depth writes off; render state is otherwise as
// SetInitialShadowState leaves it.
//
// Programs: cable.vsh and cable.psh. Differences from Valve:
//   - No sRGB: the lighting is done in linear light and encoded by hand
//     (cable.psh explains the algebra), which is the same arithmetic the sRGB
//     texture read and framebuffer write perform.
//   - No fog (FogToFogColor is kept as Valve's statement of intent).
//   - mat_fullbright 2 (lighting only) is not honoured: Valve then binds the
//     grey texture in place of the base texture. Nothing in the port sets it.
//   - Valve turns alpha writes off for a pass that blends, so destination
//     alpha stays free for depth; nothing here reads destination alpha, but
//     the state is kept. "Fully opaque" is judged from the flags - Valve also
//     looks at the base texture's alpha channel (EvaluateBlendRequirements).
//   - $minlight / $maxlight are declared and, as in Valve's DX9 shader, unused.
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( Cable, Cable_DX9 )

BEGIN_SHADER( Cable_DX9, "Help for Cable shader" )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( BUMPMAP, SHADER_PARAM_TYPE_TEXTURE, "cable/cablenormalmap", "bumpmap texture" )
        SHADER_PARAM( MINLIGHT, SHADER_PARAM_TYPE_FLOAT, "0.1", "Minimum amount of light (0-1 value)" )
        SHADER_PARAM( MAXLIGHT, SHADER_PARAM_TYPE_FLOAT, "0.3", "Maximum amount of light" )
    END_SHADER_PARAMS

    SHADER_INIT
    {
        LoadBumpMap( BUMPMAP );
        LoadTexture( BASETEXTURE );
    }

    SHADER_DRAW
    {
        const bool bBlended = IS_FLAG_SET( MATERIAL_VAR_TRANSLUCENT ) ||
                              IS_FLAG_SET( MATERIAL_VAR_ADDITIVE ) ||
                              IS_FLAG_SET( MATERIAL_VAR_VERTEXALPHA );
        const bool bFullyOpaque = !bBlended && !IS_FLAG_SET( MATERIAL_VAR_ALPHATEST );   // dest alpha is free for special use

        SHADOW_STATE
        {
            if ( IS_FLAG_SET( MATERIAL_VAR_TRANSLUCENT ) )
            {
                pShaderShadow->EnableDepthWrites( false );
                pShaderShadow->EnableBlending( true );
                pShaderShadow->BlendFunc( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA );
            }

            pShaderShadow->EnableAlphaTest( IS_FLAG_SET( MATERIAL_VAR_ALPHATEST ) );

            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );

            int tCoordDimensions[] = { 2, 2 };
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_COLOR | VERTEX_TANGENT_S | VERTEX_TANGENT_T,
                2, tCoordDimensions, 0 );

            pShaderShadow->SetVertexShader( "wiiu_cable_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_cable_ps", 0 );

            FogToFogColor();

            pShaderShadow->EnableAlphaWrites( bFullyOpaque );
        }

        DYNAMIC_STATE
        {
            BindTexture( SHADER_SAMPLER0, BUMPMAP );
            BindTexture( SHADER_SAMPLER1, BASETEXTURE );
        }

        Draw();
    }

END_SHADER
