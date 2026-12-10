//=============================================================================
// GX2 framebuffer and render-target state for Wii U.
//
// Purpose:
//   Owns "where the GPU is drawing": the colour buffer and depth(-stencil)
//   buffer currently bound, the viewport and the scissor, and the clears and
//   copies that have to know about them. The TV colour buffer is WHBGfx's,
//   borrowed; render targets are surfaces CGX2TextureManager allocated, handed
//   in by the shader API's SetRenderTargetEx.
//
// The DX9 model this follows (shaderapidx9/shaderapidx8.cpp):
//   - SetRenderTargetEx binds a colour surface and a depth surface. The
//     depth surface is the back buffer's (SHADER_RENDERTARGET_DEPTHBUFFER),
//     the target's own, or none (SHADER_RENDERTARGET_NONE).
//   - the viewport is dynamic state, clamped to the target, re-committed
//     after every target change;
//   - Clear honours the viewport (and the scissor); a viewport smaller than
//     the target clears only that rectangle.
//
// GX2 adds three things D3D did for free:
//   - GX2ClearColor / GX2ClearDepthStencilEx clear the WHOLE surface and
//     reset the context state, so a rectangle clear is a quad draw, and every
//     clear is followed by re-binding the target state;
//   - the viewport does not clip by itself once the guard band is enabled, so
//     the scissor is always the viewport intersected with the target (and the
//     user scissor);
//   - the TV depth buffer WHBGfx builds is FLOAT_R32, which has no stencil.
//     The back buffer's depth-stencil is a D24S8 surface laid over the same
//     memory (see Initialize), which is Valve's D3DFMT_D24S8.
//=============================================================================

#pragma once

#include <stdint.h>
#include <gx2/surface.h>
#include <gx2/texture.h>
#include <gx2/sampler.h>

namespace gx2
{
    class CGX2Program;

    class CGX2Framebuffer
    {
    public:
        CGX2Framebuffer();
        ~CGX2Framebuffer();

        // Initialize framebuffer with the default TV surfaces.
        bool Initialize();

        // Shut down framebuffer resources.
        void Shutdown();

        // Back buffer dimensions.
        void GetDimensions(int& width, int& height) const;

        //--------------------------------------------------------------------
        // Targets.
        //--------------------------------------------------------------------
        GX2ColorBuffer* BackBufferColor() const { return m_pColorBuffer; }
        GX2DepthBuffer* BackBufferDepth() const { return m_pBackDepth; }

        // Binds a colour and a depth buffer. pDepth NULL means "no depth
        // buffer" (SHADER_RENDERTARGET_NONE): depth and stencil testing are
        // then forced off by the shader API, and the back buffer's depth stays
        // physically bound so the DB never points at a stale surface.
        void SetTargets(GX2ColorBuffer* pColor, GX2DepthBuffer* pDepth);

        GX2ColorBuffer* CurrentColor() const { return m_pCurColor; }
        bool HasDepth() const { return m_bCurHasDepth; }
        bool DepthHasStencil() const;
        bool IsBackBufferBound() const { return m_pCurColor == m_pColorBuffer; }

        // Size of the bound colour target.
        void GetTargetDimensions(int& width, int& height) const;

        // Size of the bound depth surface; 0x0 when there is none.
        void GetDepthDimensions(int& width, int& height) const;

        bool IsScissorEnabled() const { return m_bScissorEnable; }

        //--------------------------------------------------------------------
        // Viewport and scissor (dynamic state, as in DX9).
        //--------------------------------------------------------------------
        void SetViewport(int x, int y, int w, int h, float flMinZ, float flMaxZ);
        void GetViewport(int& x, int& y, int& w, int& h, float& flMinZ, float& flMaxZ) const;

        // right/bottom exclusive, as a RECT.
        void SetScissorRect(int nLeft, int nTop, int nRight, int nBottom, bool bEnable);

        //--------------------------------------------------------------------
        // Clears.
        //--------------------------------------------------------------------
        // Whole-surface clear of the bound targets with the stored clear
        // values. Depth/stencil are skipped when no depth buffer is bound,
        // stencil when the bound one has none.
        void Clear(bool bColor, bool bDepth, bool bStencil);

        // Rectangle clear, as a quad (GX2 clears have no rectangle form).
        // The rectangle is in target pixels; it is not stencil-tested, like
        // a D3D Clear. Colour/alpha/depth/stencil are written per flags.
        void ClearRect(int x, int y, int w, int h, bool bColor, bool bAlpha,
                       bool bDepth, bool bStencil, const float color[4],
                       float flDepth, uint8_t nStencil);

        // Set the clear color without issuing a clear.
        void SetClearColor(float r, float g, float b, float a);

        //--------------------------------------------------------------------
        // Copies between colour surfaces.
        //
        // Copy: same size and format, whole surface - GX2CopySurface.
        // Blit: anything else - a textured quad, point-sampled at 1:1 and
        // bilinear when stretching (D3D's StretchRect with D3DTEXF_LINEAR).
        // Both leave the bound target, viewport and scissor as they were.
        //--------------------------------------------------------------------
        bool CopySurface(const GX2Surface& src, GX2Surface& dst);
        bool Blit(const GX2Surface& src, int sx, int sy, int sw, int sh,
                  GX2ColorBuffer* pDst, int dx, int dy, int dw, int dh,
                  uint32_t nSrcCompMap = 0x00010203u);

        // GX2 flushes: after drawing into a surface that is about to be
        // sampled (or copied from), the colour-buffer cache has to be written
        // back and the texture cache dropped for that range.
        static void FlushColorForSampling(const GX2Surface& surf);

        // After a GX2 call that replaces the pipeline state (GX2CopySurface
        // outside this class): context state, target, viewport, scissor.
        void RestoreAfterInternalOp()
        {
            RestoreContextState();
            ApplyTargetState();
        }

        // Begin frame: prepares the TV surface and re-binds the target state.
        void BeginFrame();

        // End frame: commits rendering to the TV.
        void EndFrame();

        // Query backbuffer format.
        int GetBackBufferFormat() const;

        // Bytes the back buffer's depth-stencil costs beyond WHBGfx's own
        // allocations (0 when it is laid over the TV depth buffer).
        uint32_t BackDepthExtraBytes() const { return m_nBackDepthExtraBytes; }

    private:
        // GX2 clears reset the context state; every clear path calls this.
        void RestoreContextState();

        // Re-binds colour/depth buffers, viewport and scissor.
        void ApplyTargetState();
        void ApplyViewportScissor();

        // Lazily loads the clear/blit programs and the vertex ring.
        bool EnsureInternalDraw();
        void* AllocInternalVertices(uint32_t nBytes);
        void SetInternalDrawState(bool bColor, bool bAlpha, bool bDepth, bool bStencil,
                                  uint8_t nStencilRef);

        uint32_t m_nBackBufferWidth;
        uint32_t m_nBackBufferHeight;
        uint32_t m_nBackBufferFormat;
        bool m_bInitialized;

        // Guards the WHBGfxBeginRenderTV/FinishRenderTV pair. The material
        // system can call BeginFrame/EndFrame unevenly during startup and
        // teardown, and an unmatched pair wedges GX2.
        bool m_bInFrame;

        // Borrowed from WHBGfx - not owned, never freed here.
        GX2ColorBuffer* m_pColorBuffer;
        GX2DepthBuffer* m_pDepthBuffer;

        // The back buffer's depth-stencil: m_pDepthBuffer itself if WHBGfx's
        // has stencil, otherwise m_BackDepthStencil.
        GX2DepthBuffer* m_pBackDepth;
        GX2DepthBuffer m_BackDepthStencil;
        void* m_pBackDepthOwnedImage;
        uint32_t m_nBackDepthExtraBytes;

        // What is bound.
        GX2ColorBuffer* m_pCurColor;
        GX2DepthBuffer* m_pCurDepth;     // physically bound (never NULL)
        bool m_bCurHasDepth;             // false for SHADER_RENDERTARGET_NONE

        // Desired viewport/scissor.
        int m_nVpX, m_nVpY, m_nVpW, m_nVpH;
        float m_flVpMinZ, m_flVpMaxZ;
        bool m_bScissorEnable;
        int m_nScLeft, m_nScTop, m_nScRight, m_nScBottom;

        // Pending clear values.
        float m_ClearColor[4];
        float m_flClearDepth;
        uint8_t m_nClearStencil;

        // Internal draws (rect clears, blits).
        CGX2Program* m_pClearProgram;
        CGX2Program* m_pBlitProgram;
        bool m_bInternalDrawTried;
        uint8_t* m_pVertexRing;
        uint32_t m_nVertexRingOffset;
        // HL2U: frame serial each ring slot was last written in, so a wrap
        // onto a slot the previous frame may still read waits for it when
        // hl2u_gpu_pipeline is 1 (gx2_frame.h).
        uint32_t* m_pRingUseSerial;
        GX2Sampler m_PointSampler;
        GX2Sampler m_LinearSampler;
        GX2Texture m_BlitTexture;
    };

}  // namespace gx2
