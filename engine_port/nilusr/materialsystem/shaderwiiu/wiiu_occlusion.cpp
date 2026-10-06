//=============================================================================
// Occlusion_DX9 - geometry drawn only to be counted by an occlusion query.
//
// Valve's stdshaders/occlusion_dx9.cpp. engine/occlusionproxy is the material
// the engine draws a query's proxy geometry with (the particle system's
// visibility queries and the engine's light-glow tests): the hardware counts
// the pixels that pass the depth test, and nothing may reach the colour or
// depth buffer, so colour, alpha and depth writes are all off.
//
// Render state is Valve's; the program is WriteZ's (the vertex-colour program,
// whose pixel shader is never observable with every write off) - see
// wiiu_writez.cpp. The pass does depth test against the scene as
// SetInitialShadowState leaves it, which is what a query needs.
//
// Differences from Valve: none that matter. Valve's SRGB-write workaround for
// an AMD driver on PC (gl_amd_occlusion_workaround) is not applicable here.
// Whether this backend answers the occlusion queries themselves is the shader
// API's business (IShaderAPI::Create/Destroy/Query occlusion), not this shader's.
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( Occlusion, Occlusion_DX9 )

BEGIN_SHADER_FLAGS( Occlusion_DX9, "Help for Occlusion", SHADER_NOT_EDITABLE )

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
            pShaderShadow->EnableColorWrites( false );
            pShaderShadow->EnableAlphaWrites( false );
            pShaderShadow->EnableDepthWrites( false );

            unsigned int flags = VERTEX_POSITION | VERTEX_FORMAT_COMPRESSED;
            int nTexCoordCount = 1;
            int userDataSize = 0;
            pShaderShadow->VertexShaderVertexFormat( flags, nTexCoordCount, NULL, userDataSize );

            pShaderShadow->SetVertexShader( "wiiu_vertexcolor_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_vertexcolor_ps", 0 );
        }

        DYNAMIC_STATE
        {
        }

        Draw();
    }

END_SHADER
