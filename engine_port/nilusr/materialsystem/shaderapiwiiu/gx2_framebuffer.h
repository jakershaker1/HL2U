//=============================================================================
// GX2 framebuffer management for Wii U.
//
// Purpose:
//   This layer manages render targets and framebuffer state for the GX2
//   backend. It abstracts the platform's WHBGfx library and provides the
//   interfaces needed by the material system's shader API.
//
// Architecture:
//   - Wraps WHBGfx render target setup (TV + DRC).
//   - Handles render target switching for offscreen rendering.
//   - Manages color/depth clearing through GX2.
//=============================================================================

#pragma once

#include <stdint.h>
#include <gx2/surface.h>

namespace gx2
{
    //------------------------------------------------------------------------
    // Render target type enumeration.
    //------------------------------------------------------------------------
    enum RenderTargetType_t
    {
        RT_TYPE_BACKBUFFER,     // Default TV/DRC output
        RT_TYPE_OFFSCREEN_2D,   // 2D texture render target
        RT_TYPE_DEPTH_BUFFER,   // Depth texture render target
    };

    //------------------------------------------------------------------------
    // Render target descriptor.
    //------------------------------------------------------------------------
    struct RenderTargetDesc
    {
        RenderTargetType_t type;
        uint32_t width;
        uint32_t height;
        uint32_t format;        // GX2SurfaceFormat
        bool bHasDepth;

        RenderTargetDesc()
            : type(RT_TYPE_BACKBUFFER), width(1280), height(720),
              format(0), bHasDepth(true)
        {
        }
    };

    //------------------------------------------------------------------------
    // GX2 framebuffer manager.
    //------------------------------------------------------------------------
    class CGX2Framebuffer
    {
    public:
        CGX2Framebuffer();
        ~CGX2Framebuffer();

        // Initialize framebuffer with the default TV/DRC surfaces.
        bool Initialize();

        // Shut down framebuffer resources.
        void Shutdown();

        // Get the current render target dimensions.
        void GetDimensions(int& width, int& height) const;

        // Set the current render target (backbuffer by default).
        void SetRenderTarget(int nRenderTargetID = 0);

        // Clear the current render target. Each of these issues its own GX2
        // clear; prefer Clear() below when clearing more than one buffer.
        void ClearColor(float r, float g, float b, float a);
        void ClearDepth(float flDepth);
        void ClearStencil(uint8_t nStencil);

        // Clear any combination of buffers using the stored clear values, in
        // as few GX2 calls as possible.
        void Clear(bool bColor, bool bDepth, bool bStencil);

        // Set the clear color without issuing a clear.
        void SetClearColor(float r, float g, float b, float a);

        // Begin frame: prepares the TV and DRC surfaces.
        void BeginFrame();

        // End frame: commits rendering to both displays.
        void EndFrame();

        // Query backbuffer format.
        int GetBackBufferFormat() const;

    private:
        // GX2 clears reset the context state; every clear path calls this.
        void RestoreContextState();

        uint32_t m_nBackBufferWidth;
        uint32_t m_nBackBufferHeight;
        uint32_t m_nBackBufferFormat;
        int m_nCurrentRenderTarget;
        bool m_bInitialized;

        // Guards the WHBGfxBeginRenderTV/FinishRenderTV pair. The material
        // system can call BeginFrame/EndFrame unevenly during startup and
        // teardown, and an unmatched pair wedges GX2.
        bool m_bInFrame;

        // Borrowed from WHBGfx - not owned, never freed here.
        GX2ColorBuffer* m_pColorBuffer;
        GX2DepthBuffer* m_pDepthBuffer;

        // Pending clear values.
        float m_ClearColor[4];
        float m_flClearDepth;
        uint8_t m_nClearStencil;
    };

}  // namespace gx2
