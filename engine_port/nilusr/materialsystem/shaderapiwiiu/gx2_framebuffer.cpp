//=============================================================================
// GX2 framebuffer management implementation.
//=============================================================================

#include "gx2_framebuffer.h"
#include <gx2/clear.h>
#include <gx2/context.h>
#include <gx2/surface.h>
#include <whb/gfx.h>
#include <whb/log.h>
#include <string.h>

namespace gx2
{
    CGX2Framebuffer::CGX2Framebuffer()
        : m_nBackBufferWidth(1280),
          m_nBackBufferHeight(720),
          m_nBackBufferFormat(GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8),
          m_nCurrentRenderTarget(0),
          m_bInitialized(false),
          m_bInFrame(false),
          m_pColorBuffer(NULL),
          m_pDepthBuffer(NULL),
          m_flClearDepth(1.0f),
          m_nClearStencil(0)
    {
        m_ClearColor[0] = 0.0f;
        m_ClearColor[1] = 0.0f;
        m_ClearColor[2] = 0.0f;
        m_ClearColor[3] = 1.0f;
    }

    CGX2Framebuffer::~CGX2Framebuffer()
    {
        if (m_bInitialized)
        {
            Shutdown();
        }
    }

    bool CGX2Framebuffer::Initialize()
    {
        if (m_bInitialized)
        {
            return true;
        }

        // The GX2 surfaces themselves are owned by WHBGfxInit(), which the
        // platform layer calls from wiiu::init() before the material system
        // is brought up. We only borrow the pointers here — never free them.
        m_pColorBuffer = WHBGfxGetTVColourBuffer();
        m_pDepthBuffer = WHBGfxGetTVDepthBuffer();

        if (!m_pColorBuffer || !m_pDepthBuffer)
        {
            WHBLogPrintf("HL2U: GX2Framebuffer init FAILED - WHBGfx has no TV buffers "
                         "(was WHBGfxInit() called first?)");
            return false;
        }

        // Take the real dimensions and format from the surface WHBGfx built
        // rather than assuming 720p; the TV scan buffer follows the user's
        // system video setting.
        m_nBackBufferWidth = m_pColorBuffer->surface.width;
        m_nBackBufferHeight = m_pColorBuffer->surface.height;
        m_nBackBufferFormat = m_pColorBuffer->surface.format;

        WHBLogPrintf("HL2U: GX2Framebuffer initialized (%ux%u format=0x%08x)",
                     m_nBackBufferWidth, m_nBackBufferHeight, m_nBackBufferFormat);
        m_bInitialized = true;
        return true;
    }

    void CGX2Framebuffer::Shutdown()
    {
        if (!m_bInitialized)
        {
            return;
        }

        // Close an open TV pass rather than leaving GX2 mid-render.
        EndFrame();

        // Borrowed pointers - WHBGfxShutdown() owns the surfaces.
        m_pColorBuffer = NULL;
        m_pDepthBuffer = NULL;
        m_bInitialized = false;
    }

    void CGX2Framebuffer::GetDimensions(int& width, int& height) const
    {
        width = (int)m_nBackBufferWidth;
        height = (int)m_nBackBufferHeight;
    }

    void CGX2Framebuffer::SetRenderTarget(int nRenderTargetID)
    {
        // For now, only support the default backbuffer (ID 0).
        // Offscreen render targets will be added in a later pass once
        // the texture management layer allocates real GX2 surfaces.
        if (nRenderTargetID != 0)
        {
            WHBLogPrintf("HL2U: Offscreen render targets not yet supported (requested ID %d)", nRenderTargetID);
        }
        m_nCurrentRenderTarget = nRenderTargetID;
    }

    //--------------------------------------------------------------------------
    // GX2 clears blow away the current context state, so every clear has to be
    // followed by a GX2SetContextState() to put the pipeline back. Skipping
    // this is the classic "first draw after a clear renders with garbage
    // state" bug on this hardware.
    //--------------------------------------------------------------------------
    void CGX2Framebuffer::RestoreContextState()
    {
        GX2ContextState* pContext = WHBGfxGetTVContextState();
        if (pContext)
        {
            GX2SetContextState(pContext);
        }
    }

    void CGX2Framebuffer::ClearColor(float r, float g, float b, float a)
    {
        m_ClearColor[0] = r;
        m_ClearColor[1] = g;
        m_ClearColor[2] = b;
        m_ClearColor[3] = a;

        if (!m_pColorBuffer)
        {
            return;
        }

        GX2ClearColor(m_pColorBuffer, r, g, b, a);
        RestoreContextState();
    }

    void CGX2Framebuffer::ClearDepth(float flDepth)
    {
        m_flClearDepth = flDepth;

        if (!m_pDepthBuffer)
        {
            return;
        }

        // Depth only - leave stencil alone. HL2 uses stencil for water
        // reflection and shadow volumes, so a depth clear must not wipe it.
        GX2ClearDepthStencilEx(m_pDepthBuffer, flDepth, m_nClearStencil,
                               GX2_CLEAR_FLAGS_DEPTH);
        RestoreContextState();
    }

    void CGX2Framebuffer::ClearStencil(uint8_t nStencil)
    {
        m_nClearStencil = nStencil;

        if (!m_pDepthBuffer)
        {
            return;
        }

        GX2ClearDepthStencilEx(m_pDepthBuffer, m_flClearDepth, nStencil,
                               GX2_CLEAR_FLAGS_STENCIL);
        RestoreContextState();
    }

    void CGX2Framebuffer::Clear(bool bColor, bool bDepth, bool bStencil)
    {
        if (bColor && m_pColorBuffer)
        {
            GX2ClearColor(m_pColorBuffer, m_ClearColor[0], m_ClearColor[1],
                          m_ClearColor[2], m_ClearColor[3]);
        }

        if ((bDepth || bStencil) && m_pDepthBuffer)
        {
            GX2ClearFlags flags = (GX2ClearFlags)0;
            if (bDepth)
            {
                flags = (GX2ClearFlags)(flags | GX2_CLEAR_FLAGS_DEPTH);
            }
            if (bStencil)
            {
                flags = (GX2ClearFlags)(flags | GX2_CLEAR_FLAGS_STENCIL);
            }
            GX2ClearDepthStencilEx(m_pDepthBuffer, m_flClearDepth, m_nClearStencil, flags);
        }

        if (bColor || bDepth || bStencil)
        {
            RestoreContextState();
        }
    }

    void CGX2Framebuffer::SetClearColor(float r, float g, float b, float a)
    {
        m_ClearColor[0] = r;
        m_ClearColor[1] = g;
        m_ClearColor[2] = b;
        m_ClearColor[3] = a;
    }

    //--------------------------------------------------------------------------
    // Frame structure, and who owns which half of it:
    //
    //   wiiu::beginFrame()        WHBGfxBeginRender()      <- platform layer
    //     CGX2Framebuffer::BeginFrame()  WHBGfxBeginRenderTV()
    //       ... clears and draws ...
    //     CGX2Framebuffer::EndFrame()    WHBGfxFinishRenderTV()
    //   wiiu::endFrame()          WHBGfxFinishRender()     <- platform layer
    //
    // The TV pass matters: WHBGfxBeginRenderTV binds the colour/depth buffers
    // and context state, and WHBGfxFinishRenderTV resolves the render target
    // into the scan buffer. Clearing without that pair updates the colour
    // buffer but never presents it, so the screen keeps whatever it had.
    //
    // These are reached from IMaterialSystem::BeginFrame/EndFrame, which
    // delegate through CMatRenderContext straight to IShaderAPI (see
    // cmatrendercontext.h - DELEGATE_TO_OBJECT_0V(BeginFrame, g_pShaderAPI)).
    //--------------------------------------------------------------------------
    void CGX2Framebuffer::BeginFrame()
    {
        if (!m_bInitialized || m_bInFrame)
        {
            return;
        }

        WHBGfxBeginRenderTV();
        m_bInFrame = true;
    }

    void CGX2Framebuffer::EndFrame()
    {
        if (!m_bInFrame)
        {
            return;
        }

        WHBGfxFinishRenderTV();
        m_bInFrame = false;
    }

    int CGX2Framebuffer::GetBackBufferFormat() const
    {
        return (int)m_nBackBufferFormat;
    }

}  // namespace gx2
