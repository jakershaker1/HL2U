//=============================================================================
// gx2_stateshadow.h - what the backend last issued to GX2, so a draw only
// re-issues the state that changed (HL2U perf work, 2026-12).
//
// Three groups, all filtered by the ConVar hl2u_state_filter (default 1;
// read once per Present, gx2_frame.cpp; 0 = issue everything every time, the
// old call sequence):
//   - the seven render-state registers a snapshot applies
//     (ShadowState_t::Apply, gx2_shadowstate.cpp) plus the dynamic
//     depth-stencil register (ApplyDynamicDepthStencil);
//   - the fetch, vertex and pixel shader, each on its own
//     (CGX2Program::Apply, gx2_program.cpp);
//   - attribute buffer 0 as CGX2Mesh::RenderPass sets it (gx2_mesh.cpp).
//
// The shadow is only right while nothing else touches those registers.
// Everything that does must call StateShadowInvalidate() afterwards (or
// before the next filtered call). The sites, as of this commit:
//   - CWiiUShaderAPI::InvalidateHardwareConstants - which runs at the end of
//     every Present (after WHBGfxFinishRender/BeginRender or the pipelined
//     pair, the DRC pass and its blit, screenshots), after every clear and
//     ClearRect, render-target change that unbinds, surface copy and
//     CopyRenderTargetToTexture/CopyTextureToRenderTarget, SetMode, and
//     RestoreAfterGX2Op (texture uploads that use GX2CopySurface);
//   - CGX2Framebuffer::BeginFrame (WHBGfxBeginRenderTV restores the TV
//     context state), RestoreContextState (GX2SetContextState after a
//     clear), SetInternalDrawState and the internal clear/blit draws (their
//     own program and attribute buffer);
//   - gx2_draw.cpp's clear (GX2SetContextState);
//   - gx2::PipeBeginRender (GX2SetContextState, pipelined Present);
//   - gx2_debugdraw.cpp's draws (own state, program and attribute buffer);
//   - the GPU self-tests in shaderapiwiiu.cpp (HL2U_GPU_DEBUG builds);
//   - CGX2Program::Destroy / Load forget a shader whose memory is going.
// The port's own render loop (platform_wiiu.cpp, main.cpp's debug draw) never
// runs with the engine's backend and is not covered.
//
// Single-threaded: only the thread that owns the GX2 device (gx2_thread.h)
// draws, so only it reads or writes this.
//=============================================================================

#pragma once

#include <stdint.h>
#include <gx2/registers.h>
#include <gx2/shaders.h>

namespace gx2
{
    struct StateShadow_t
    {
        enum
        {
            REG_DEPTH_STENCIL = 1u << 0,
            REG_BLEND         = 1u << 1,
            REG_COLOR_CONTROL = 1u << 2,
            REG_POLY_CONTROL  = 1u << 3,
            REG_POLY_OFFSET   = 1u << 4,
            REG_CHANNEL_MASK  = 1u << 5,
            REG_ALPHA_TEST    = 1u << 6,
        };

        bool m_bEnabled;            // hl2u_state_filter
        uint32_t m_nValidRegs;      // REG_* bits whose copy below is current

        GX2DepthStencilControlReg m_DepthStencil;
        GX2BlendControlReg        m_Blend;
        GX2ColorControlReg        m_ColorControl;
        GX2PolygonControlReg      m_PolyControl;
        GX2PolygonOffsetReg       m_PolyOffset;
        GX2TargetChannelMaskReg   m_ChannelMask;
        GX2AlphaTestReg           m_AlphaTest;

        const GX2FetchShader*  m_pFetchShader;
        const GX2VertexShader* m_pVertexShader;
        const GX2PixelShader*  m_pPixelShader;

        const void* m_pAttribBuffer;
        uint32_t    m_nAttribSize;
        uint32_t    m_nAttribStride;
    };

    extern StateShadow_t g_StateShadow;

    inline void StateShadowInvalidate()
    {
        g_StateShadow.m_nValidRegs = 0;
        g_StateShadow.m_pFetchShader = 0;
        g_StateShadow.m_pVertexShader = 0;
        g_StateShadow.m_pPixelShader = 0;
        g_StateShadow.m_pAttribBuffer = 0;
    }

    // Called once per Present with hl2u_state_filter; a change invalidates.
    void StateShadowSetEnabled(bool bEnabled);

    // GX2SetDepthStencilControlReg through the shadow (ApplyDynamicDepthStencil
    // sets the register outside a snapshot).
    void SetDepthStencilControlRegFiltered(const GX2DepthStencilControlReg* pReg);

    // The same for GX2SetTargetChannelMasksReg (height fog's alpha writes).
    void SetTargetChannelMasksRegFiltered(const GX2TargetChannelMaskReg* pReg);

    // Bit-exact compare of two register blocks (each a few uint32_t).
    template <typename T>
    inline bool StateRegEqual(const T& a, const T& b)
    {
        typedef uint32_t __attribute__((__may_alias__)) U32;
        const U32* pa = reinterpret_cast<const U32*>(&a);
        const U32* pb = reinterpret_cast<const U32*>(&b);
        uint32_t diff = 0;
        for (unsigned i = 0; i < sizeof(T) / 4; ++i)
        {
            diff |= pa[i] ^ pb[i];
        }
        return diff == 0;
    }
}
