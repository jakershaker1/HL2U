//=============================================================================
// EyeGlint_dx9 - the procedural glint highlight on an eyeball.
//
// Valve's stdshaders/eyeglint_dx9.cpp. StudioRender creates ___glintbuildmaterial
// on it (studiorender.cpp) and, for every eye that is close enough to see,
// draws one small quad per light glint into a small render target
// (r_studioflex.cpp RenderGlintTexture); the Eyes / EyeRefract shader then
// samples that target as the eye's specular highlight.
//
// What it draws: for each texel of each quad, five gaussian spots (a centre
// weighted five and four corners at a quarter texel) around the glint's
// centre, scaled by the glint's colour, added (blend ONE, ONE) into the
// target. The vertex positions are already clip-space; there is no transform.
//
// Programs: eyeglint.vsh / eyeglint.psh. Render state is Valve's: depth writes
// off, additive blend, no culling.
//
// Differences from Valve: none in the maths. The saturate() around each
// gaussian is dropped as redundant (exp of a non-positive number is already in
// (0, 1]). No sRGB write, because this backend has none; Valve turns it off
// here too ("linear texture"), so that is no difference at all.
//
// This is the first shader to read a third texture coordinate, which needed
// the superset vertex to grow a slot (gx2_mesh.h).
//
// NEEDS RENDER-TARGET SUPPORT TO DO ANYTHING USEFUL. This backend's
// SetRenderTarget is a stub that leaves the framebuffer bound
// (gx2_framebuffer.cpp), so an EyeGlint draw today lands in the scene as
// additive light, and nothing can sample the result as a texture. The state
// and programs here are complete; the target is the missing half. Until it
// exists, an eye material that reaches R_StudioEyeballGlint (it needs the
// Eyes shader's $glint, which this port does not yet implement - Eyes falls
// back to VertexLitGeneric, wiiu_character.cpp) is the thing to keep from
// happening.
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( EyeGlint, EyeGlint_dx9 )

BEGIN_SHADER( EyeGlint_dx9, "Help for EyeGlint" )

    BEGIN_SHADER_PARAMS
    END_SHADER_PARAMS

    SHADER_INIT
    {
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableDepthWrites( false );

            pShaderShadow->EnableBlending( true );
            pShaderShadow->BlendFunc( SHADER_BLEND_ONE, SHADER_BLEND_ONE );   // additive

            // Texel coordinate (2), glint centre (2), glint colour (3).
            int pTexCoords[3] = { 2, 2, 3 };
            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 3, pTexCoords, 0 );

            pShaderShadow->EnableCulling( false );

            pShaderShadow->SetVertexShader( "wiiu_eyeglint_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_eyeglint_ps", 0 );
        }

        DYNAMIC_STATE
        {
        }

        Draw();
    }

END_SHADER
