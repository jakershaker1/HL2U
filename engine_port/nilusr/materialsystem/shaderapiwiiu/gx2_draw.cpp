//=============================================================================
// GX2 draw call implementation.
//=============================================================================

#include "gx2_draw.h"
#include "gx2_stateshadow.h"   // HL2U (perf)
#include <gx2/draw.h>
#include <gx2/clear.h>
#include <gx2/context.h>
#include <whb/gfx.h>
#include <whb/log.h>
#include "gx2_trace.h"

namespace gx2
{
    CGX2DrawCall::CGX2DrawCall()
        : m_bInitialized(true)
    {
    }

    CGX2DrawCall::~CGX2DrawCall()
    {
    }

    void CGX2DrawCall::DrawQuad(float x, float y, float width, float height,
                               float r, float g, float b, float a)
    {
        if (!m_bInitialized)
        {
            return;
        }

        // In a real implementation, this would:
        // 1. Set up vertex data (4 vertices for a quad)
        // 2. Bind vertex/pixel shaders
        // 3. Issue GX2DrawEx with triangle strip primitive
        // 4. Handle depth/blend state

        GX2_TRACE("HL2U: DrawQuad(%f, %f, %f, %f, color=%.2f,%.2f,%.2f,%.2f)",
                  x, y, width, height, r, g, b, a);
    }

    void CGX2DrawCall::FillRect(float x, float y, float width, float height,
                               float r, float g, float b, float a)
    {
        if (!m_bInitialized)
        {
            return;
        }

        // Same as DrawQuad for now
        DrawQuad(x, y, width, height, r, g, b, a);
    }

    void CGX2DrawCall::ClearScreen(float r, float g, float b, float a)
    {
        GX2ColorBuffer* pColor = WHBGfxGetTVColourBuffer();
        GX2DepthBuffer* pDepth = WHBGfxGetTVDepthBuffer();

        if (pColor)
        {
            GX2ClearColor(pColor, r, g, b, a);
        }
        if (pDepth)
        {
            GX2ClearDepthStencilEx(pDepth, 1.0f, 0, GX2_CLEAR_FLAGS_BOTH);
        }

        // Clears reset the context state - restore it before anything draws.
        GX2ContextState* pContext = WHBGfxGetTVContextState();
        if (pContext)
        {
            GX2SetContextState(pContext);
        }
        StateShadowInvalidate();    // HL2U (perf): gx2_stateshadow.h

        GX2_TRACE("HL2U: ClearScreen(%.2f, %.2f, %.2f, %.2f)", r, g, b, a);
    }

}  // namespace gx2
