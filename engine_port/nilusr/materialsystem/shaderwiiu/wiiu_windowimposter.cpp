//=============================================================================
// WindowImposter_DX90 - the window quads that stand in for building interiors.
//
// Valve's stdshaders/windowimposter_dx90.cpp. The "dev/dev_windowportal_*"
// materials a map's compiler generates for its fake windows name it (about
// twenty in d1_trainstation_03). The surface is a flat quad; what shows
// through it is $envmap, a cubemap, looked up along the direction from the eye
// to each point on the quad - a room at infinite distance, with no parallax.
//
// What it draws: the cubemap texel, colour and alpha, blended
// SRC_ALPHA / ONE_MINUS_SRC_ALPHA with depth writes off (windowimposter.vsh,
// windowimposter.psh). The only parameter is $envmap.
//
// Programs: windowimposter.vsh and windowimposter.psh. Differences from Valve:
//   - No sRGB: Valve enables sRGB writes under HDR; the port's textures and
//     framebuffer are not sRGB.
//   - No fog (FogToFogColor is kept as Valve's statement of intent).
//   - Valve's pixel shader eye position constant (PSREG_EYEPOS_SPEC_EXPONENT)
//     is not set; the direction is built in the vertex shader instead.
//   - The DX80 / DX60 fallbacks are not registered; this backend is DX9-class.
//   - Valve's DX9 draw sets nothing else, so alpha test, culling and the
//     vertex format (position only) are as written there.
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
        }

        Draw();
    }

END_SHADER
