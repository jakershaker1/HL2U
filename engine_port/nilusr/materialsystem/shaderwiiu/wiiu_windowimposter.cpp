//=============================================================================
// WindowImposter_DX90 - the window quads that stand in for building interiors.
//
// Valve's stdshaders/windowimposter_dx90.cpp. The "dev/dev_windowportal_*"
// materials a map's compiler generates for its fake windows name it (about
// twenty in d1_trainstation_03). The surface is a flat quad; what shows
// through it is $envmap, a cubemap, looked up along the direction from the eye
// to each point on the quad - a room at infinite distance, with no parallax.
//
// What it draws (windowimposter_vs20.fxc / windowimposter_ps2x.fxc): the
// cubemap texel, alpha 1, times the material's modulation colour, fogged,
// blended SRC_ALPHA / ONE_MINUS_SRC_ALPHA with depth writes off. The only
// parameter is $envmap.
//
// Programs: windowimposter.vsh and windowimposter.psh. Differences from Valve:
//   - No sRGB: Valve enables sRGB writes under HDR; the port's textures and
//     framebuffer are not sRGB.
//   - Linear vertex fog only (no per-pixel fog, no water fog); ENV_MAP_SCALE
//     (cLightScale.z) and tone-map scale are 1 without HDR.
//   - The pixel-shader eye position Valve uploads is only used for pixel fog
//     (g_EyePos_SpecExponent.z), which is not done, so it is not set.
//   - The DX80 / DX60 fallbacks are not registered; this backend is DX9-class.
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( WindowImposter, WindowImposter_DX90 )

BEGIN_SHADER( WindowImposter_DX90, "Help for WindowImposter_DX90" )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( ENVMAP, SHADER_PARAM_TYPE_TEXTURE, "shadertest/shadertest_env", "envmap" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
    }

    SHADER_INIT
    {
        LoadCubeMap( ENVMAP );
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            pShaderShadow->SetVertexShader( "wiiu_windowimposter_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_windowimposter_ps", 0 );

            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, 0, 0 );
            pShaderShadow->EnableBlending( true );
            pShaderShadow->BlendFunc( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA );
            pShaderShadow->EnableDepthWrites( false );
            FogToFogColor();
        }

        DYNAMIC_STATE
        {
            BindTexture( SHADER_SAMPLER0, ENVMAP, -1 );

            // SetModulationVertexShaderDynamicState: $color and $alpha, which
            // carries the func_areaportalwindow fade (its "fading_part" brush is
            // drawn with render blend -> $alpha, 0 when the player is close).
            // Valve passes it as cModulationColor through the vertex colour;
            // here it is pixel C1 (the backend rewrites C0 with the fog colour).
            float color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
            ComputeModulationColor( color );
            pShaderAPI->SetPixelShaderConstant( 1, color, 1 );
        }

        Draw();
    }

END_SHADER
