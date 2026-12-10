//=============================================================================
// GX2 framebuffer and render-target state implementation.
//=============================================================================

#include "gx2_framebuffer.h"
#include "gx2_cpuflush.h"
#include "gx2_gpudebug.h"
#include "gx2_builtinshaders.h"
#include "gx2_program.h"
#include "gx2_texture.h"
#include "gx2_stats.h"   // HL2U: debug overlay counters
#include "gx2_frame.h"   // HL2U: PipeFree / PipeGuardWrite (hl2u_gpu_pipeline)
#include "gx2_stateshadow.h"   // HL2U (perf): invalidated wherever this file sets state
#include <gx2/clear.h>
#include <gx2/context.h>
#include <gx2/draw.h>
#include <gx2/enum.h>
#include <gx2/mem.h>
#include <gx2/registers.h>
#include <gx2/shaders.h>
#include <gx2/surface.h>
#include <gx2/utils.h>
#include <whb/gfx.h>
#include <whb/log.h>
#include <malloc.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

namespace gx2
{
    namespace
    {
        // Internal-draw vertex ring. A slot is never reused until the ring
        // has gone all the way round - 1024 internal draws later - by which
        // time the GPU has long finished with it (the CPU runs at most a
        // frame or two ahead). 128 bytes covers four 28-byte clear vertices
        // or four 20-byte blit vertices, and keeps every slot at
        // GX2_VERTEX_BUFFER_ALIGNMENT (0x40).
        const uint32_t kRingSlotBytes = 128;
        const uint32_t kRingSlots = 1024;

        struct ClearVertex_t
        {
            float m_Position[3];
            float m_Color[4];
        };

        struct BlitVertex_t
        {
            float m_Position[3];
            float m_TexCoord[2];
        };

        int Min(int a, int b) { return a < b ? a : b; }
        int Max(int a, int b) { return a > b ? a : b; }
    }

    CGX2Framebuffer::CGX2Framebuffer()
        : m_nBackBufferWidth(1280),
          m_nBackBufferHeight(720),
          m_nBackBufferFormat(GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8),
          m_bInitialized(false),
          m_bInFrame(false),
          m_pColorBuffer(NULL),
          m_pDepthBuffer(NULL),
          m_pBackDepth(NULL),
          m_pBackDepthOwnedImage(NULL),
          m_nBackDepthExtraBytes(0),
          m_pCurColor(NULL),
          m_pCurDepth(NULL),
          m_bCurHasDepth(true),
          m_nVpX(0), m_nVpY(0), m_nVpW(1280), m_nVpH(720),
          m_flVpMinZ(0.0f), m_flVpMaxZ(1.0f),
          m_bScissorEnable(false),
          m_nScLeft(0), m_nScTop(0), m_nScRight(0), m_nScBottom(0),
          m_flClearDepth(1.0f),
          m_nClearStencil(0),
          m_pClearProgram(NULL),
          m_pBlitProgram(NULL),
          m_bInternalDrawTried(false),
          m_pVertexRing(NULL),
          m_nVertexRingOffset(0),
          m_pRingUseSerial(NULL)
    {
        m_ClearColor[0] = 0.0f;
        m_ClearColor[1] = 0.0f;
        m_ClearColor[2] = 0.0f;
        m_ClearColor[3] = 1.0f;
        memset(&m_BackDepthStencil, 0, sizeof(m_BackDepthStencil));
        memset(&m_PointSampler, 0, sizeof(m_PointSampler));
        memset(&m_LinearSampler, 0, sizeof(m_LinearSampler));
        memset(&m_BlitTexture, 0, sizeof(m_BlitTexture));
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

        //--------------------------------------------------------------------
        // The back buffer's depth-stencil.
        //
        // WHBGfx builds its TV depth buffer FLOAT_R32 - no stencil bits - and
        // Source expects an 8-bit stencil on the back buffer (D3DFMT_D24S8 in
        // shaderapidx9), so the back buffer gets a D24S8 depth-stencil of its
        // own, in its own memory.
        //
        // HL2U: it used to be laid over the TV depth buffer's MEM1 (same size,
        // same tiled layout, no extra allocation). That memory stays bound as
        // FLOAT_R32 in WHBGfx's TV context state, which every clear and copy
        // restores, so the depth block saw one surface through two formats
        // and two sets of DB registers; and WHBGfx frees and reallocates it
        // across a ProcUI release. The first real draw on the console hung
        // right after the first clear of that alias. 3.5 MiB of MEM2 buys a
        // surface nothing else touches.
        //--------------------------------------------------------------------
        const GX2Surface& tvDepth = m_pDepthBuffer->surface;
        if (DepthFormatHasStencil((uint32_t)tvDepth.format))
        {
            m_pBackDepth = m_pDepthBuffer;
        }
        else
        {
            GX2DepthBuffer& db = m_BackDepthStencil;
            memset(&db, 0, sizeof(db));
            db.surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
            db.surface.width = tvDepth.width;
            db.surface.height = tvDepth.height;
            db.surface.depth = 1;
            db.surface.mipLevels = 1;
            db.surface.format = (GX2SurfaceFormat)GX2_DEPTH_FORMAT_UNORM_D24_S8;
            db.surface.aa = GX2_AA_MODE1X;
            db.surface.use = (GX2SurfaceUse)(GX2_SURFACE_USE_DEPTH_BUFFER |
                                             GX2_SURFACE_USE_TEXTURE);
            db.surface.tileMode = GX2_TILE_MODE_DEFAULT;
            GX2CalcSurfaceSizeAndAlignment(&db.surface);

            const bool bFits = false;   // never alias the TV depth memory (above)
            {
                m_pBackDepthOwnedImage = memalign(db.surface.alignment, db.surface.imageSize);
                if (!m_pBackDepthOwnedImage)
                {
                    WHBLogPrintf("HL2U: [rt] no memory for the back buffer depth-stencil "
                                 "- stencil unavailable");
                }
                else
                {
                    memset(m_pBackDepthOwnedImage, 0, db.surface.imageSize);
                    FlushCPUWrites(GX2_INVALIDATE_MODE_CPU, m_pBackDepthOwnedImage,
                                   db.surface.imageSize);
                    db.surface.image = m_pBackDepthOwnedImage;
                    m_nBackDepthExtraBytes = db.surface.imageSize;
                }
            }

            if (db.surface.image)
            {
                db.viewMip = 0;
                db.viewFirstSlice = 0;
                db.viewNumSlices = 1;
                db.depthClear = 1.0f;
                db.stencilClear = 0;
                GX2InitDepthBufferRegs(&db);
                m_pBackDepth = &db;
            }
            else
            {
                m_pBackDepth = m_pDepthBuffer;
            }

            WHBLogPrintf("HL2U: [rt] back buffer depth-stencil: TV depth fmt=0x%x tile=%u "
                         "%u bytes; D24S8 tile=%u %u bytes %s (%u extra bytes)",
                         (uint32_t)tvDepth.format, (uint32_t)tvDepth.tileMode,
                         tvDepth.imageSize, (uint32_t)db.surface.tileMode,
                         db.surface.imageSize,
                         bFits ? "over the TV depth memory" : "in its own memory",
                         m_nBackDepthExtraBytes);
        }

        m_pCurColor = m_pColorBuffer;
        m_pCurDepth = m_pBackDepth;
        m_bCurHasDepth = true;
        m_nVpX = 0;
        m_nVpY = 0;
        m_nVpW = (int)m_nBackBufferWidth;
        m_nVpH = (int)m_nBackBufferHeight;
        m_flVpMinZ = 0.0f;
        m_flVpMaxZ = 1.0f;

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

        delete m_pClearProgram;
        m_pClearProgram = NULL;
        delete m_pBlitProgram;
        m_pBlitProgram = NULL;
        if (m_pVertexRing)
        {
            PipeFree(m_pVertexRing);    // HL2U: the GPU may still be reading it
            m_pVertexRing = NULL;
        }
        delete[] m_pRingUseSerial;
        m_pRingUseSerial = NULL;
        m_bInternalDrawTried = false;

        if (m_pBackDepthOwnedImage)
        {
            PipeFree(m_pBackDepthOwnedImage);   // HL2U: as above
            m_pBackDepthOwnedImage = NULL;
        }

        // Borrowed pointers - WHBGfxShutdown() owns the surfaces.
        m_pColorBuffer = NULL;
        m_pDepthBuffer = NULL;
        m_pBackDepth = NULL;
        m_pCurColor = NULL;
        m_pCurDepth = NULL;
        m_bInitialized = false;
    }

    void CGX2Framebuffer::GetDimensions(int& width, int& height) const
    {
        width = (int)m_nBackBufferWidth;
        height = (int)m_nBackBufferHeight;
    }

    void CGX2Framebuffer::GetTargetDimensions(int& width, int& height) const
    {
        if (!m_pCurColor)
        {
            GetDimensions(width, height);
            return;
        }
        width = (int)m_pCurColor->surface.width;
        height = (int)m_pCurColor->surface.height;
    }

    void CGX2Framebuffer::GetDepthDimensions(int& width, int& height) const
    {
        if (!m_bCurHasDepth || !m_pCurDepth)
        {
            width = height = 0;
            return;
        }
        width = (int)m_pCurDepth->surface.width;
        height = (int)m_pCurDepth->surface.height;
    }

    bool CGX2Framebuffer::DepthHasStencil() const
    {
        return m_bCurHasDepth && m_pCurDepth &&
               DepthFormatHasStencil((uint32_t)m_pCurDepth->surface.format);
    }

    //--------------------------------------------------------------------------
    // Targets
    //--------------------------------------------------------------------------
    void CGX2Framebuffer::SetTargets(GX2ColorBuffer* pColor, GX2DepthBuffer* pDepth)
    {
        if (!m_bInitialized)
        {
            return;
        }

        // Leaving a render-target texture: whatever was drawn into it is
        // about to be sampled, so write the colour-buffer cache back and drop
        // the texture cache for it. The back buffer is only ever presented
        // or copied, and the copy paths flush it themselves.
        if (m_bInFrame && m_pCurColor && m_pCurColor != m_pColorBuffer &&
            m_pCurColor != pColor)
        {
            FlushColorForSampling(m_pCurColor->surface);
        }

        m_pCurColor = pColor ? pColor : m_pColorBuffer;
        m_bCurHasDepth = (pDepth != NULL);
        m_pCurDepth = pDepth ? pDepth : m_pBackDepth;

        ApplyTargetState();
    }

    void CGX2Framebuffer::ApplyTargetState()
    {
        if (!m_bInFrame || !m_pCurColor)
        {
            return;
        }

        GX2SetColorBuffer(m_pCurColor, GX2_RENDER_TARGET_0);
        if (m_pCurDepth)
        {
            GX2SetDepthBuffer(m_pCurDepth);
        }
        ApplyViewportScissor();
    }

    void CGX2Framebuffer::SetViewport(int x, int y, int w, int h, float flMinZ, float flMaxZ)
    {
        m_nVpX = x;
        m_nVpY = y;
        m_nVpW = w;
        m_nVpH = h;
        m_flVpMinZ = flMinZ;
        m_flVpMaxZ = flMaxZ;
        ApplyViewportScissor();
    }

    void CGX2Framebuffer::GetViewport(int& x, int& y, int& w, int& h,
                                      float& flMinZ, float& flMaxZ) const
    {
        x = m_nVpX;
        y = m_nVpY;
        w = m_nVpW;
        h = m_nVpH;
        flMinZ = m_flVpMinZ;
        flMaxZ = m_flVpMaxZ;
    }

    void CGX2Framebuffer::SetScissorRect(int nLeft, int nTop, int nRight, int nBottom,
                                         bool bEnable)
    {
        m_bScissorEnable = bEnable;
        m_nScLeft = nLeft;
        m_nScTop = nTop;
        m_nScRight = nRight;
        m_nScBottom = nBottom;
        ApplyViewportScissor();
    }

    //--------------------------------------------------------------------------
    // The viewport, clamped to the target as CShaderAPIDx8::SetViewports does,
    // and a scissor that clips to it.
    //
    // GX2SetViewport programs a guard band, so geometry is not clipped to the
    // viewport rectangle the way D3D9 clips it - pixels outside it still get
    // drawn up to the scissor. The scissor is therefore always the viewport,
    // intersected with the colour target, the depth target when one is in use
    // (drawing past the end of a smaller depth surface writes past the end of
    // its allocation), and the user scissor when enabled.
    //
    // D3D9 pixel centres: everything above this layer is written for D3D9,
    // where pixel (i, j) is sampled at (i, j) in window space. Latte, like GL
    // and D3D10+, samples it at (i + 0.5, j + 0.5). Valve's 2D code depends on
    // the D3D9 rule: CMatSystemSurface::StartDrawing sets
    // Ortho(0.5, 0.5, w + 0.5, h + 0.5), which puts integer vgui coordinates
    // on D3D9 pixel *edges* and makes each pixel centre interpolate a font
    // page's texel centre. Under Latte's rule those same edges land exactly
    // on pixel centres and the UVs exactly on texel edges, so whether a
    // glyph's first row is covered, and which point-sampled texel row it
    // reads, is decided per glyph by float rounding: letters of one string
    // came out a pixel higher or lower than their neighbours (and picked up
    // a row of the glyph above them in the page) on every vgui surface, TV
    // and GamePad alike. ToGL, Valve's own D3D9-on-GL layer, applies the
    // same half-pixel shift to every vertex (dx9asmtogl2.cpp, "Apply half
    // pixel offset ... pixel center difference between D3D9 and OpenGL");
    // shifting the viewport by +0.5 is the same transform for all draws that
    // go through SetViewports. The scissor stays on whole pixels.
    //--------------------------------------------------------------------------
    static const float kD3D9PixelCenterOffset = 0.5f;

    void CGX2Framebuffer::ApplyViewportScissor()
    {
        if (!m_bInFrame || !m_pCurColor)
        {
            return;
        }

        int nTargetW = (int)m_pCurColor->surface.width;
        int nTargetH = (int)m_pCurColor->surface.height;

        int vw = m_nVpW;
        int vh = m_nVpH;
        if (vw < 0 || vw > nTargetW) vw = nTargetW;
        if (vh < 0 || vh > nTargetH) vh = nTargetH;

        GX2SetViewport((float)m_nVpX + kD3D9PixelCenterOffset,
                       (float)m_nVpY + kD3D9PixelCenterOffset,
                       (float)vw, (float)vh, m_flVpMinZ, m_flVpMaxZ);

        int l = Max(m_nVpX, 0);
        int t = Max(m_nVpY, 0);
        int r = Min(m_nVpX + vw, nTargetW);
        int b = Min(m_nVpY + vh, nTargetH);
        if (m_bCurHasDepth && m_pCurDepth)
        {
            r = Min(r, (int)m_pCurDepth->surface.width);
            b = Min(b, (int)m_pCurDepth->surface.height);
        }
        if (m_bScissorEnable)
        {
            l = Max(l, m_nScLeft);
            t = Max(t, m_nScTop);
            r = Min(r, m_nScRight);
            b = Min(b, m_nScBottom);
        }
        if (r <= l || b <= t)
        {
            l = t = 0;
            r = b = 0;
        }
        GX2SetScissor((uint32_t)l, (uint32_t)t, (uint32_t)(r - l), (uint32_t)(b - t));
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
        StateShadowInvalidate();    // HL2U (perf)
    }

    void CGX2Framebuffer::Clear(bool bColor, bool bDepth, bool bStencil)
    {
        GX2ColorBuffer* pColor = m_pCurColor ? m_pCurColor : m_pColorBuffer;
        GX2DepthBuffer* pDepth = m_bCurHasDepth ? m_pCurDepth : NULL;

        if (bColor && pColor)
        {
            GX2ClearColor(pColor, m_ClearColor[0], m_ClearColor[1],
                          m_ClearColor[2], m_ClearColor[3]);
            GpuDebugAfterDraw("clear-color", (uint32_t)pColor->surface.format,
                              pColor->surface.width);
        }

        if (bStencil && !DepthHasStencil())
        {
            bStencil = false;
        }

        if ((bDepth || bStencil) && pDepth)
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
            GX2ClearDepthStencilEx(pDepth, m_flClearDepth, m_nClearStencil, flags);
            GpuDebugAfterDraw("clear-depth", (uint32_t)flags, pDepth->surface.width);
        }

        if (bColor || bDepth || bStencil)
        {
            RestoreContextState();
            ApplyTargetState();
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
    // Internal draws
    //--------------------------------------------------------------------------
    bool CGX2Framebuffer::EnsureInternalDraw()
    {
        if (m_pClearProgram && m_pBlitProgram && m_pVertexRing)
        {
            return true;
        }
        if (m_bInternalDrawTried)
        {
            return false;
        }
        m_bInternalDrawTried = true;

        // The clip-space position + colour program (debug_pos_col), fed
        // float colours so no byte-order question arises.
        const ProgramAttrib_t clearAttribs[] =
        {
            {
                "aPosition", 0, offsetof(ClearVertex_t, m_Position),
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, offsetof(ClearVertex_t, m_Color),
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        // Position x C4..C7 + a UV sampled from unit 0 (debug_textured).
        const ProgramAttrib_t blitAttribs[] =
        {
            {
                "aPosition", 0, offsetof(BlitVertex_t, m_Position),
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, offsetof(BlitVertex_t, m_TexCoord),
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        m_pClearProgram = new CGX2Program();
        m_pBlitProgram = new CGX2Program();
        const bool bClear = LoadBuiltinProgram(*m_pClearProgram, BUILTIN_SHADER_POS_COL,
                                               clearAttribs, 2);
        const bool bBlit = LoadBuiltinProgram(*m_pBlitProgram, BUILTIN_SHADER_TEXTURED,
                                              blitAttribs, 2);
        m_pVertexRing = static_cast<uint8_t*>(
            memalign(GX2_VERTEX_BUFFER_ALIGNMENT, kRingSlotBytes * kRingSlots));
        m_nVertexRingOffset = 0;
        delete[] m_pRingUseSerial;
        m_pRingUseSerial = new uint32_t[kRingSlots]();

        if (!bClear || !bBlit || !m_pVertexRing)
        {
            WHBLogPrintf("HL2U: [rt] internal draw unavailable (clear=%d blit=%d ring=%d) - "
                         "rectangle clears and stretch copies are off",
                         bClear ? 1 : 0, bBlit ? 1 : 0, m_pVertexRing ? 1 : 0);
            delete m_pClearProgram;
            m_pClearProgram = NULL;
            delete m_pBlitProgram;
            m_pBlitProgram = NULL;
            if (m_pVertexRing)
            {
                free(m_pVertexRing);
                m_pVertexRing = NULL;
            }
            return false;
        }

        GX2InitSampler(&m_PointSampler, GX2_TEX_CLAMP_MODE_CLAMP, GX2_TEX_XY_FILTER_MODE_POINT);
        GX2InitSampler(&m_LinearSampler, GX2_TEX_CLAMP_MODE_CLAMP, GX2_TEX_XY_FILTER_MODE_LINEAR);
        return true;
    }

    void* CGX2Framebuffer::AllocInternalVertices(uint32_t nBytes)
    {
        if (!m_pVertexRing || nBytes > kRingSlotBytes)
        {
            return NULL;
        }
        void* p = m_pVertexRing + m_nVertexRingOffset;
        if (m_pRingUseSerial)
        {
            // HL2U: more than kRingSlots internal draws since the previous
            // frame began would land here on a slot it may still read.
            uint32_t& nUse = m_pRingUseSerial[m_nVertexRingOffset / kRingSlotBytes];
            PipeGuardWrite(nUse);
            nUse = PipeSerial();
        }
        m_nVertexRingOffset += kRingSlotBytes;
        if (m_nVertexRingOffset >= kRingSlotBytes * kRingSlots)
        {
            m_nVertexRingOffset = 0;
        }
        return p;
    }

    //--------------------------------------------------------------------------
    // Fixed state for a clear quad or a blit. Every snapshot replays all of
    // these registers in RenderPass, so nothing here needs restoring.
    //--------------------------------------------------------------------------
    void CGX2Framebuffer::SetInternalDrawState(bool bColor, bool bAlpha, bool bDepth,
                                               bool bStencil, uint8_t nStencilRef)
    {
        StateShadowInvalidate();    // HL2U (perf): the registers below bypass the shadow
        GX2DepthStencilControlReg ds;
        GX2InitDepthStencilControlReg(
            &ds,
            bDepth ? TRUE : FALSE, bDepth ? TRUE : FALSE, GX2_COMPARE_FUNC_ALWAYS,
            bStencil ? TRUE : FALSE, bStencil ? TRUE : FALSE,
            GX2_COMPARE_FUNC_ALWAYS, GX2_STENCIL_FUNCTION_REPLACE,
            GX2_STENCIL_FUNCTION_REPLACE, GX2_STENCIL_FUNCTION_REPLACE,
            GX2_COMPARE_FUNC_ALWAYS, GX2_STENCIL_FUNCTION_REPLACE,
            GX2_STENCIL_FUNCTION_REPLACE, GX2_STENCIL_FUNCTION_REPLACE);
        GX2SetDepthStencilControlReg(&ds);

        if (bStencil)
        {
            GX2StencilMaskReg sm;
            GX2InitStencilMaskReg(&sm, 0xFF, 0xFF, nStencilRef, 0xFF, 0xFF, nStencilRef);
            GX2SetStencilMaskReg(&sm);
        }

        GX2BlendControlReg blend;
        GX2InitBlendControlReg(&blend, GX2_RENDER_TARGET_0,
                               GX2_BLEND_MODE_ONE, GX2_BLEND_MODE_ZERO,
                               GX2_BLEND_COMBINE_MODE_ADD, TRUE,
                               GX2_BLEND_MODE_ONE, GX2_BLEND_MODE_ZERO,
                               GX2_BLEND_COMBINE_MODE_ADD);
        GX2SetBlendControlReg(&blend);

        GX2ColorControlReg cc;
        GX2InitColorControlReg(&cc, GX2_LOGIC_OP_COPY, 0x00, FALSE,
                               (bColor || bAlpha) ? TRUE : FALSE);
        GX2SetColorControlReg(&cc);

        GX2ChannelMask mask = (GX2ChannelMask)0;
        if (bColor)
        {
            mask = (GX2ChannelMask)(mask | GX2_CHANNEL_MASK_RGB);
        }
        if (bAlpha)
        {
            mask = (GX2ChannelMask)(mask | GX2_CHANNEL_MASK_A);
        }
        const GX2ChannelMask kNone = (GX2ChannelMask)0;
        GX2TargetChannelMaskReg cm;
        GX2InitTargetChannelMasksReg(&cm, mask, kNone, kNone, kNone, kNone, kNone, kNone, kNone);
        GX2SetTargetChannelMasksReg(&cm);

        GX2AlphaTestReg at;
        GX2InitAlphaTestReg(&at, FALSE, GX2_COMPARE_FUNC_ALWAYS, 0.0f);
        GX2SetAlphaTestReg(&at);

        GX2PolygonControlReg pc;
        GX2InitPolygonControlReg(&pc, GX2_FRONT_FACE_CW, FALSE, FALSE, FALSE,
                                 GX2_POLYGON_MODE_TRIANGLE, GX2_POLYGON_MODE_TRIANGLE,
                                 FALSE, FALSE, FALSE);
        GX2SetPolygonControlReg(&pc);
    }

    void CGX2Framebuffer::ClearRect(int x, int y, int w, int h, bool bColor, bool bAlpha,
                                    bool bDepth, bool bStencil, const float color[4],
                                    float flDepth, uint8_t nStencil)
    {
        if (!m_bInFrame || !m_pCurColor || !EnsureInternalDraw())
        {
            return;
        }
        if (!m_bCurHasDepth)
        {
            bDepth = false;
            bStencil = false;
        }
        if (bStencil && !DepthHasStencil())
        {
            bStencil = false;
        }
        if (!bColor && !bAlpha && !bDepth && !bStencil)
        {
            return;
        }

        // Clip to the target (and to its depth surface when that is written).
        int r = Min(x + w, (int)m_pCurColor->surface.width);
        int b = Min(y + h, (int)m_pCurColor->surface.height);
        if ((bDepth || bStencil) && m_pCurDepth)
        {
            r = Min(r, (int)m_pCurDepth->surface.width);
            b = Min(b, (int)m_pCurDepth->surface.height);
        }
        x = Max(x, 0);
        y = Max(y, 0);
        if (m_bScissorEnable)
        {
            x = Max(x, m_nScLeft);
            y = Max(y, m_nScTop);
            r = Min(r, m_nScRight);
            b = Min(b, m_nScBottom);
        }
        if (r <= x || b <= y)
        {
            return;
        }

        ClearVertex_t* pVerts = static_cast<ClearVertex_t*>(
            AllocInternalVertices(4 * sizeof(ClearVertex_t)));
        if (!pVerts)
        {
            return;
        }
        // A triangle strip over the whole viewport, at the clear depth (D3D
        // clip space: z in 0..1 with w = 1 is the depth itself).
        const float pos[4][2] = { { -1.0f, 1.0f }, { 1.0f, 1.0f }, { -1.0f, -1.0f }, { 1.0f, -1.0f } };
        for (int i = 0; i < 4; ++i)
        {
            pVerts[i].m_Position[0] = pos[i][0];
            pVerts[i].m_Position[1] = pos[i][1];
            pVerts[i].m_Position[2] = flDepth;
            pVerts[i].m_Color[0] = color[0];
            pVerts[i].m_Color[1] = color[1];
            pVerts[i].m_Color[2] = color[2];
            pVerts[i].m_Color[3] = color[3];
        }
        FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, pVerts, 4 * sizeof(ClearVertex_t));

        GX2SetViewport((float)x, (float)y, (float)(r - x), (float)(b - y), 0.0f, 1.0f);
        GX2SetScissor((uint32_t)x, (uint32_t)y, (uint32_t)(r - x), (uint32_t)(b - y));
        SetInternalDrawState(bColor, bAlpha, bDepth, bStencil, nStencil);
        m_pClearProgram->Apply();
        GX2SetAttribBuffer(0, 4 * sizeof(ClearVertex_t), sizeof(ClearVertex_t), pVerts);
        g_StateShadow.m_pAttribBuffer = NULL;   // HL2U (perf)
        CountDraw(GX2_PRIMITIVE_MODE_TRIANGLE_STRIP, 4);
        GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLE_STRIP, 4, 0, 1);
        GpuDebugAfterDraw("clear-rect", GX2_PRIMITIVE_MODE_TRIANGLE_STRIP, 4);
        RestoreContextState();
        ApplyViewportScissor();
    }

    //--------------------------------------------------------------------------
    // Copies
    //--------------------------------------------------------------------------
    void CGX2Framebuffer::FlushColorForSampling(const GX2Surface& surf)
    {
        if (!surf.image || surf.imageSize == 0)
        {
            return;
        }
        GX2Invalidate((GX2InvalidateMode)(GX2_INVALIDATE_MODE_COLOR_BUFFER |
                                          GX2_INVALIDATE_MODE_TEXTURE),
                      surf.image, surf.imageSize);
    }

    bool CGX2Framebuffer::CopySurface(const GX2Surface& src, GX2Surface& dst)
    {
        if (!m_bInFrame || !src.image || !dst.image || src.image == dst.image ||
            src.width != dst.width || src.height != dst.height ||
            src.format != dst.format)
        {
            return false;
        }

        FlushColorForSampling(src);
        GX2CopySurface(&src, 0, 0, &dst, 0, 0);
        GX2Invalidate(GX2_INVALIDATE_MODE_TEXTURE, dst.image, dst.imageSize);
        GpuDebugAfterDraw("copy-surface", (uint32_t)src.format, src.width);

        // GX2CopySurface draws with its own state, like the clears.
        RestoreContextState();
        ApplyTargetState();
        return true;
    }

    bool CGX2Framebuffer::Blit(const GX2Surface& src, int sx, int sy, int sw, int sh,
                               GX2ColorBuffer* pDst, int dx, int dy, int dw, int dh,
                               uint32_t nSrcCompMap)
    {
        if (!m_bInFrame || !pDst || !src.image || src.image == pDst->surface.image ||
            sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 || !EnsureInternalDraw())
        {
            return false;
        }

        BlitVertex_t* pVerts = static_cast<BlitVertex_t*>(
            AllocInternalVertices(4 * sizeof(BlitVertex_t)));
        if (!pVerts)
        {
            return false;
        }

        // Texture coordinates of the source rectangle's corners. The top of
        // the viewport (clip y = +1) is row sy, the first row in memory - the
        // same orientation a render target is sampled with everywhere else.
        const float u0 = (float)sx / (float)src.width;
        const float v0 = (float)sy / (float)src.height;
        const float u1 = (float)(sx + sw) / (float)src.width;
        const float v1 = (float)(sy + sh) / (float)src.height;
        const float pos[4][2] = { { -1.0f, 1.0f }, { 1.0f, 1.0f }, { -1.0f, -1.0f }, { 1.0f, -1.0f } };
        const float uv[4][2] = { { u0, v0 }, { u1, v0 }, { u0, v1 }, { u1, v1 } };
        for (int i = 0; i < 4; ++i)
        {
            pVerts[i].m_Position[0] = pos[i][0];
            pVerts[i].m_Position[1] = pos[i][1];
            pVerts[i].m_Position[2] = 0.0f;
            pVerts[i].m_TexCoord[0] = uv[i][0];
            pVerts[i].m_TexCoord[1] = uv[i][1];
        }
        FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, pVerts, 4 * sizeof(BlitVertex_t));

        // A texture view of the source surface - the same GX2Surface, so the
        // tiling, swizzle and pitch are the ones it was rendered with.
        memset(&m_BlitTexture, 0, sizeof(m_BlitTexture));
        m_BlitTexture.surface = src;
        m_BlitTexture.surface.mipLevels = 1;
        m_BlitTexture.viewFirstMip = 0;
        m_BlitTexture.viewNumMips = 1;
        m_BlitTexture.viewFirstSlice = 0;
        m_BlitTexture.viewNumSlices = 1;
        m_BlitTexture.compMap = nSrcCompMap;
        GX2InitTextureRegs(&m_BlitTexture);

        FlushColorForSampling(src);

        // cModelViewProj = identity: the quad is already in clip space.
        static const float kIdentity[16] =
        {
            1.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f,
            0.0f, 0.0f, 0.0f, 1.0f,
        };

        const bool bOneToOne = (sw == dw && sh == dh);

        GX2SetColorBuffer(pDst, GX2_RENDER_TARGET_0);
        GX2SetViewport((float)dx, (float)dy, (float)dw, (float)dh, 0.0f, 1.0f);
        {
            int l = Max(dx, 0), t = Max(dy, 0);
            int r = Min(dx + dw, (int)pDst->surface.width);
            int b = Min(dy + dh, (int)pDst->surface.height);
            if (r <= l || b <= t)
            {
                ApplyTargetState();
                return false;
            }
            GX2SetScissor((uint32_t)l, (uint32_t)t, (uint32_t)(r - l), (uint32_t)(b - t));
        }
        SetInternalDrawState(true, true, false, false, 0);
        m_pBlitProgram->Apply();
        GX2SetVertexUniformReg(UniformRegOffset(4), UniformRegCount(4), kIdentity);
        GX2SetPixelTexture(&m_BlitTexture, 0);
        GX2SetPixelSampler(bOneToOne ? &m_PointSampler : &m_LinearSampler, 0);
        GX2SetAttribBuffer(0, 4 * sizeof(BlitVertex_t), sizeof(BlitVertex_t), pVerts);
        g_StateShadow.m_pAttribBuffer = NULL;   // HL2U (perf)
        CountDraw(GX2_PRIMITIVE_MODE_TRIANGLE_STRIP, 4);
        GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLE_STRIP, 4, 0, 1);
        GpuDebugAfterDraw("blit", GX2_PRIMITIVE_MODE_TRIANGLE_STRIP, 4);

        // The destination is a texture the next draw may sample.
        FlushColorForSampling(pDst->surface);

        RestoreContextState();
        ApplyTargetState();
        return true;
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
    // The bound target persists across frames, as it does in D3D: BeginFrame
    // re-applies it after WHBGfxBeginRenderTV restores the context state.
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
        StateShadowInvalidate();    // HL2U (perf): the TV context state was restored
        m_bInFrame = true;
        ApplyTargetState();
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
