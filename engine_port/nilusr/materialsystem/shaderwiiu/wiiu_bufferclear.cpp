//=============================================================================
// BufferClearObeyStencil_DX9 - a clear done as a draw, so the stencil test
// can restrict it.
//
// Valve's stdshaders/BufferClearObeyStencil_dx9.cpp. A hardware clear ignores
// the stencil buffer; "clear everything the stencil says is mine" is done by
// drawing a full-screen quad whose colour is the clear colour and whose depth
// is the clear depth. CMaterialSystem creates eight of these
// (___buffer_clear_obey_stencil0..7), one per combination of clearing colour,
// alpha and depth, and the shader API's ClearBuffersObeyStencil draws a quad
// with the right one (ShaderUtil()->DrawClearBufferQuad).
//
// Render state is Valve's, unchanged:
//   - depth function ALWAYS, depth writes per $cleardepth;
//   - colour writes per $clearcolor, alpha writes per $clearalpha (-1 meaning
//     "follow $clearcolor");
//   - blend ONE, ZERO and an alpha test that always passes - so the quad
//     replaces what is there, and nothing in the pass can discard it.
// The stencil state is not part of the shader: the caller sets it through
// IShaderAPI before the quad is drawn.
//
// Program: the clip-space position + colour one (debug_pos_col), which is
// Valve's bufferclearobeystencil_vs20/ps20 exactly - position straight to
// clip space with w = 1, vertex colour straight out.
//
// NOT REACHABLE YET, and not just for lack of this file: this backend
// implements neither stencil state (gx2_shadowstate.cpp builds the depth-
// stencil register with the stencil test off; the IShaderAPI stencil setters
// are no-ops) nor ClearBuffersObeyStencil / ClearBuffersObeyStencilEx
// (shaderapiwiiu_stubs.h: no-ops). The material resolves now, which is what
// stops it falling back to a wireframe; wiring the quad draw and the stencil
// register is the shader API's half of the job.
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( BufferClearObeyStencil, BufferClearObeyStencil_DX9 )

BEGIN_SHADER_FLAGS( BufferClearObeyStencil_DX9, "", SHADER_NOT_EDITABLE )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( CLEARCOLOR, SHADER_PARAM_TYPE_INTEGER, "1", "activates clearing of color" )
        SHADER_PARAM( CLEARALPHA, SHADER_PARAM_TYPE_INTEGER, "-1",
                      "activates clearing of alpha. -1 == copy CLEARCOLOR setting" )
        SHADER_PARAM( CLEARDEPTH, SHADER_PARAM_TYPE_INTEGER, "1", "activates clearing of depth" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
    }

    SHADER_INIT
    {
        if ( !params[CLEARALPHA]->IsDefined() )
        {
            params[CLEARALPHA]->SetIntValue( -1 );
        }
    }

    SHADER_DRAW
    {
        const bool bEnableColorWrites = params[CLEARCOLOR]->GetIntValue() != 0;
        const bool bEnableAlphaWrites = ( params[CLEARALPHA]->GetIntValue() >= 0 )
                                            ? ( params[CLEARALPHA]->GetIntValue() != 0 )
                                            : bEnableColorWrites;

        SHADOW_STATE
        {
            pShaderShadow->DepthFunc( SHADER_DEPTHFUNC_ALWAYS );
            pShaderShadow->EnableDepthWrites( params[CLEARDEPTH]->GetIntValue() != 0 );

            pShaderShadow->EnableColorWrites( bEnableColorWrites );
            pShaderShadow->EnableAlphaWrites( bEnableAlphaWrites );

            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION | VERTEX_COLOR, 1, NULL, 0 );

            pShaderShadow->SetVertexShader( "wiiu_clipspace_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_clipspace_ps", 0 );

            pShaderShadow->EnableBlending( true );
            pShaderShadow->BlendFunc( SHADER_BLEND_ONE, SHADER_BLEND_ZERO );
            pShaderShadow->EnableAlphaTest( true );
            pShaderShadow->AlphaFunc( SHADER_ALPHAFUNC_ALWAYS, 0 );
        }

        DYNAMIC_STATE
        {
        }

        Draw();
    }

END_SHADER
