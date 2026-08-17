//=============================================================================
// GX2 render state objects.
//
// Purpose:
//   Converts Source material state (blend mode, depth testing, rasterizer
//   settings) to GX2 render state objects.
//=============================================================================

#pragma once

#include <stdint.h>
#include <gx2/sampler.h>
#include <gx2/surface.h>

namespace gx2
{
    //------------------------------------------------------------------------
    // GX2 render state object.
    //------------------------------------------------------------------------
    struct RenderStateObject
    {
        uint32_t m_nID;
        bool m_bDepthWrite;
        bool m_bDepthTest;
        bool m_bBlend;
        uint32_t m_nBlendFactorSrc;
        uint32_t m_nBlendFactorDst;
        uint32_t m_nCullMode;

        RenderStateObject() : m_nID(0), m_bDepthWrite(true), m_bDepthTest(true),
                               m_bBlend(false), m_nBlendFactorSrc(1), 
                               m_nBlendFactorDst(0), m_nCullMode(0) {}

        bool IsValid() const { return m_nID != 0; }
    };

    //------------------------------------------------------------------------
    // GX2 render state manager.
    //------------------------------------------------------------------------
    class CGX2RenderState
    {
    public:
        CGX2RenderState();
        ~CGX2RenderState();

        // Create and bind a render state object.
        RenderStateObject CreateRenderState(bool bDepthWrite, bool bDepthTest,
                                           bool bBlend, uint32_t nBlendSrc, 
                                           uint32_t nBlendDst);

        // Free a render state object.
        void FreeRenderState(RenderStateObject& state);

        // Apply a render state to the GPU.
        void ApplyRenderState(const RenderStateObject& state);

        // Get default render state (opaque, depth write enabled).
        RenderStateObject GetDefaultRenderState();

    private:
        uint32_t m_nNextStateID;
        static const int MAX_RENDER_STATES = 256;
        RenderStateObject m_RenderStates[MAX_RENDER_STATES];
    };

}  // namespace gx2
