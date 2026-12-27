//=============================================================================
// Wii U shader API - GX2 backend.
//
// Purpose:
//   The active IShaderAPI / IShaderDevice / IShaderShadow implementation for
//   the Wii U port. main.cpp brings the material system up on "shaderapiwiiu";
//   Sys_LoadModule is static on this platform, so that name resolves to this
//   image's own factory rather than a DLL.
//
// Status:
//   Framebuffer clears, texture allocation and shader blob management are
//   real. Draw submission, render state application and sampler binding are
//   still stubs - see gx2_meshrender.cpp for where that lands.
//
//   Everything not listed above comes from CShaderAPIWiiUStubs as an inert
//   default. Overriding a method here is the signal that it does something.
//=============================================================================

#include "materialsystem/imaterialsystem.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/idebugtextureinfo.h"
#include "materialsystem/IHardwareConfigInternal.h"
#include "shaderapi/ishaderapi.h"
#include "shaderapi/IShaderDevice.h"
#include "tier1/convar.h"
#include "tier1/interface.h"
#include "tier1/strtools.h"
#include "pixelwriter.h"                              // CPixelWriter, for TexLock
#include "vtf/vtf.h"                                  // IVTFTexture, for TexImageFromVTF
#include "shaderapiwiiu_stubs.h"
#include "gx2_builtinshaders.h"
#include "gx2_cpuflush.h"
#include "gx2_gpudebug.h"
#include "gx2_format.h"
#include "gx2_framebuffer.h"
#include "gx2_internal.h"
#include "gx2_mesh.h"
#include "gx2_program.h"
#include "gx2_programcache.h"
#include "gx2_renderstate.h"
#include "gx2_sampler.h"
#include "gx2_shader.h"
#include "gx2_shadowstate.h"
#include "gx2_stats.h"                                  // HL2U: perf-line counters
#include "gx2_stateshadow.h"                            // HL2U (perf): GX2 state filter
#include "gx2_texture.h"
#include "imaterialinternal.h"
#include "materialsystem/ishadersystem_declarations.h"   // VERTEX_SHADER_MODELVIEWPROJ
#include "materialsystem_global.h"                       // ShaderUtil()
#include "shaderapi/ishaderutil.h"
#include "mathlib/vmatrix.h"

#include <gx2/draw.h>
#include <gx2/event.h>                                  // GX2DrawDone (gpu-readback)
#include <gx2/swap.h>                                   // GX2SetSwapInterval
#include <coreinit/cache.h>                             // DCInvalidateRange (gpu-readback)
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <gx2/clear.h>
#include <gx2/surface.h>
#include <gx2/texture.h>
#include <gx2/sampler.h>
#include <malloc.h>                                     // memalign (GPU self-test)
namespace wiiu { void onFrameComplete(); }              // HL2U: debug kit (platform_wiiu.h)
#if HL2U_GPU_DEBUG
// gpu-readback probes (shaders/latte/dbg_*.?sh), loaded only by the self-test.
#include "shaders/dbg_alu_gsh.h"
#include "shaders/dbg_badslot_gsh.h"
#include "shaders/dbg_cube_gsh.h"
#endif
#include "tier0/icommandline.h"                         // -hl2u_gputest
#include "tier0/vprof.h"                                // HL2U: hl2u_vprof scope in RenderPass
#include <gx2/mem.h>                                    // GX2Invalidate
#include <whb/gfx.h>                                    // WHBGfxFinishRender, for Present
#include "gx2_frame.h"                                  // HL2U: frame timing, hl2u_gpu_pipeline
#include "gx2_thread.h"                                 // HL2U: device owner thread + checks
#include <gx2/registers.h>
#include <gx2/shaders.h>
#include <gx2/utils.h>
#include <stddef.h>

#include <whb/gfx.h>
#include <whb/log.h>
#include <stdlib.h>
#include <string.h>
#include "tier1/KeyValues.h"

namespace
{
    class CShaderBufferWiiU : public IShaderBuffer
    {
    public:
        CShaderBufferWiiU(const void* pData, size_t nSize)
            : m_pData(NULL), m_nSize(0)
        {
            if (pData && nSize > 0)
            {
                m_pData = malloc(nSize);
                if (m_pData)
                {
                    memcpy(m_pData, pData, nSize);
                    m_nSize = nSize;
                }
            }
        }

        virtual ~CShaderBufferWiiU()
        {
            if (m_pData)
            {
                free(m_pData);
                m_pData = NULL;
            }
        }

        virtual size_t GetSize() const override { return m_nSize; }
        virtual const void* GetBits() const override { return m_pData; }
        virtual void Release() override { delete this; }

    private:
        void* m_pData;
        size_t m_nSize;
    };

    struct WiiUGraphicsState
    {
        int m_nViewportCount;
        bool m_bClearColor;
        bool m_bClearDepth;
        bool m_bClearStencil;
        bool m_bDepthWrite;
        bool m_bDepthTest;
        bool m_bScissorEnabled;
        MaterialCullMode_t m_CullMode;
        ShaderFillMode_t m_FillMode;
        int m_nRenderTargetWidth;
        int m_nRenderTargetHeight;
        unsigned char m_ClearColor[4];

        WiiUGraphicsState()
        {
            Reset();
        }

        void Reset()
        {
            m_nViewportCount = 1;
            m_bClearColor = false;
            m_bClearDepth = false;
            m_bClearStencil = false;
            m_bDepthWrite = true;
            m_bDepthTest = true;
            m_bScissorEnabled = false;
            m_CullMode = MATERIAL_CULLMODE_CCW;
            m_FillMode = SHADER_FILL_SOLID;
            m_nRenderTargetWidth = 1280;
            m_nRenderTargetHeight = 720;
            m_ClearColor[0] = 0;
            m_ClearColor[1] = 0;
            m_ClearColor[2] = 0;
            m_ClearColor[3] = 255;
        }
    };
}

//------------------------------------------------------------------------------
// Small render-state tracker for the GX2 backend.
//------------------------------------------------------------------------------
class CWiiURenderState
{
public:
    CWiiURenderState()
    {
        m_State.Reset();
    }

    void SetViewportCount(int nCount)
    {
        m_State.m_nViewportCount = nCount > 0 ? nCount : 1;
    }

    void SetRasterState(const ShaderRasterState_t& state)
    {
        m_State.m_CullMode = state.m_CullMode;
        m_State.m_FillMode = state.m_FillMode;
        m_State.m_bScissorEnabled = state.m_bScissorEnable;
        m_State.m_bDepthTest = true;
        m_State.m_bDepthWrite = true;
    }

    void NoteClear(bool bClearColor, bool bClearDepth, bool bClearStencil,
                   int renderTargetWidth, int renderTargetHeight)
    {
        m_State.m_bClearColor = bClearColor;
        m_State.m_bClearDepth = bClearDepth;
        m_State.m_bClearStencil = bClearStencil;
        m_State.m_nRenderTargetWidth = renderTargetWidth;
        m_State.m_nRenderTargetHeight = renderTargetHeight;
    }

    void SetClearColor(unsigned char r, unsigned char g, unsigned char b)
    {
        m_State.m_ClearColor[0] = r;
        m_State.m_ClearColor[1] = g;
        m_State.m_ClearColor[2] = b;
    }

    void SetClearColor(unsigned char r, unsigned char g, unsigned char b, unsigned char a)
    {
        SetClearColor(r, g, b);
        m_State.m_ClearColor[3] = a;
    }

    void Reset() { m_State.Reset(); }

    // Read-only accessor. Mutation goes through the setters above - handing
    // out a const ref and then writing through it does not compile.
    const WiiUGraphicsState& State() const { return m_State; }

private:
    WiiUGraphicsState m_State;
};

//------------------------------------------------------------------------------
// Shadow state shared by IShaderShadow and IShaderAPI.
//
// The two interfaces are separate objects but describe one pipeline: the
// shadow side fills in a pass's static state, TakeSnapshot() on the API side
// freezes it. Both are file-scope singletons here, as everything else in this
// file is, so they simply share these.
//------------------------------------------------------------------------------
static gx2::CShadowStateBuilder g_ShadowBuilder;
static gx2::CGX2SnapshotTable   g_Snapshots;

//------------------------------------------------------------------------------
// GamePad steps 3-4: the DRC panel. engine_port/src/engine/drc_panel.cpp
// paints the weapon-selection HUD into the render target named below and
// calls markDRCPanelFrame(); Present() then shows that target on the DRC for
// the frame instead of mirroring the TV.
//------------------------------------------------------------------------------
static const char* const kDRCPanelRTName = "_rt_HL2U_DRC";
static uint32_t g_nDRCPanelTexture = 0;
static bool g_bDRCPanelFrame = false;

namespace wiiu
{
void markDRCPanelFrame() { g_bDRCPanelFrame = true; }
}

//------------------------------------------------------------------------------
// GX2 shader API.
//------------------------------------------------------------------------------
class CWiiUShaderAPI : public CShaderAPIWiiUStubs,
                       public CShaderDeviceWiiUStubs,
                       public CHardwareConfigWiiUStubs,
                       public CDebugTextureInfoWiiUStubs
{
public:
    CWiiUShaderAPI()
        : m_pFramebuffer(NULL),
          m_pTextureManager(NULL),
          m_pDynamicMesh(NULL),
          m_pShaderManager(NULL),
          m_pRenderState(NULL)
    {
        // Deliberately allocates nothing here. This object is a file-scope
        // static, so the constructor runs during static init - before
        // wiiu::init() calls WHBGfxInit() and before tier0's allocator is
        // stood up. Allocation happens in EnsureManagers()/SetMode().
    }

    //--------------------------------------------------------------------------
    // Brings up everything that needs only GX2, without needing a video mode.
    //
    // Only the framebuffer genuinely needs a mode set: it borrows WHBGfx's TV
    // colour/depth buffers. The texture, shader and render-state managers just
    // need GX2 itself, which wiiu::init() already brought up via WHBGfxInit()
    // before main() touches the material system. So create those on demand.
    //
    // History: this was added (61263b7) while IsUsingGraphics() still answered
    // true before SetMode. That made the material system create, download
    // and even draw before SetMode - ModInit's first config update reloaded
    // every material and drew one triangle per texture through
    // ForceAllTexturesIntoHardware - and with no managers that faulted.
    // Building the managers early let that path survive; it did not make it
    // the right path. Since IsUsingGraphics() reports the device honestly,
    // nothing downloads or draws before SetMode, and SetMode itself calls this.
    //--------------------------------------------------------------------------
    void EnsureManagers()
    {
        // VMatrix's default constructor leaves its storage uninitialised, so
        // until every mode has been loaded at least once, CommitViewProjection
        // would multiply garbage. The material system does not necessarily
        // touch all three: a screen-space draw may only set projection.
        // HL2U: the first call is SetMode's, on the main thread that ran
        // WHBGfxInit: it owns the device from here on (gx2_thread.h).
        gx2::OwnerInit();

        if (!m_bMatricesInitialised)
        {
            for (int i = 0; i < NUM_MATRIX_MODES; ++i)
            {
                MatrixSetIdentity(m_Matrices[i]);
                m_bMatrixIdentity[i] = true;
            }
            m_bMatricesInitialised = true;
        }

        if (!m_pTextureManager)
        {
            m_pTextureManager = new gx2::CGX2TextureManager();
            m_pTextureManager->Initialize();
        }
        if (!m_pShaderManager)
        {
            m_pShaderManager = new gx2::CGX2ShaderManager();
            m_pShaderManager->Initialize();
        }
        if (!m_pRenderState)
        {
            m_pRenderState = new gx2::CGX2RenderState();
        }
        if (!m_pDynamicMesh)
        {
            // Sized per frame, not per draw: with bump allocation every draw
            // in a frame takes its own slice of this. A lock past the end is
            // refused loudly rather than wrapping onto live geometry.
            //
            // 8192 was sized for VGUI, where each glyph and panel edge is its
            // own small quad. The world is the demanding caller now:
            // background01 submits roughly 9000 vertices a frame unculled and
            // a story level several times that, so the old figure dropped
            // geometry from the moment a map was drawn - 7180 refusals in one
            // frame, each logged, and the picture still looked plausible
            // because the surfaces that fell off were at the end of the list.
            //
            // This costs real memory, and it is where RENDERER.md section 6's
            // note about the 160-byte superset vertex stops being tidiness:
            // 16384 x 160 x DYNAMIC_FRAME_SLICES is ~7.9 MB of staging.
            //
            // It was 65536 (~31 MB), sized when EVERY mesh in the frame came
            // through here and a real level still exhausted it - 25,057
            // refusals on d1_trainstation_01, which showed up as the screen
            // flashing because a different set of objects was refused each
            // frame.
            //
            // Static meshes fixed that at the source: prop and entity geometry
            // is uploaded once and drawn from the GPU, so the measured demand
            // on this pool fell from 59,992 vertices per frame to 2,879 - only
            // world batches now. 16384 leaves better than 5x headroom over
            // that and hands ~24 MB back, which matters because audio and
            // gameplay have to fit in the same memory.
            //
            // Raise it if the world draw ever reports skipped meshes; the
            // frame report prints the high-water mark every map load.
            m_pDynamicMesh = new gx2::CGX2Mesh(true, 16384, 49152);
            // HL2U: no format until GetDynamicMeshEx gives one (every slot).
            m_pDynamicMesh->SetVertexFormat(0);
        }
    }

    virtual ~CWiiUShaderAPI()
    {
        Teardown();
    }

    //--------------------------------------------------------------------------
    // HL2U: thread ownership and the shader mutex, as CShaderAPIDx8 has them
    // (SetCurrentThreadAsOwner / RemoveThreadOwner, g_ShaderMutex,
    // g_bShaderAccessDisallowed). The material system calls these when it
    // moves the device between the main and MatQueue threads (mat_queue_mode
    // 2). Ownership is only recorded and checked (gx2_thread.h): both threads
    // run on GX2's core, so nothing has to migrate.
    //--------------------------------------------------------------------------
    virtual void AcquireThreadOwnership() override { gx2::OwnerAcquire(); }
    virtual void ReleaseThreadOwnership() override { gx2::OwnerRelease(); }
    virtual void SetDisallowAccess(bool b) override { gx2::g_bGX2AccessDisallowed = b; }
    virtual void EnableShaderShaderMutex(bool b) override { gx2::ShaderMutexEnable(b); }
    virtual void ShaderLock() override { gx2::ShaderMutexLock(); }
    virtual void ShaderUnlock() override { gx2::ShaderMutexUnlock(); }

    void Teardown()
    {
        delete m_pRenderState;
        m_pRenderState = NULL;

        if (m_pShaderManager)
        {
            m_pShaderManager->Shutdown();
            delete m_pShaderManager;
            m_pShaderManager = NULL;
        }

        delete m_pDynamicMesh;
        m_pDynamicMesh = NULL;

        if (m_pTextureManager)
        {
            m_pTextureManager->Shutdown();
            delete m_pTextureManager;
            m_pTextureManager = NULL;
        }

        if (m_pFramebuffer)
        {
            m_pFramebuffer->Shutdown();
            delete m_pFramebuffer;
            m_pFramebuffer = NULL;
        }
    }

    //--------------------------------------------------------------------------
    // Viewports
    //--------------------------------------------------------------------------
    //--------------------------------------------------------------------------
    // HL2U: the viewport is real GX2 state now, as
    // CShaderAPIDx8::SetViewports makes it D3D state: one viewport, clamped to
    // the bound target, re-applied whenever the target changes. It used to be
    // recorded and dropped, so every draw covered the whole TV surface - the
    // same picture while nothing set anything else, and wrong for every
    // render target smaller than the screen.
    //--------------------------------------------------------------------------
    virtual void SetViewports(int nCount, const ShaderViewport_t* pViewports) override
    {
        m_State.SetViewportCount(nCount);
        if (nCount != 1 || !pViewports || !m_pFramebuffer)
        {
            return;
        }

        const ShaderViewport_t& vp = pViewports[0];
        m_pFramebuffer->SetViewport(vp.m_nTopLeftX, vp.m_nTopLeftY, vp.m_nWidth, vp.m_nHeight,
                                    vp.m_flMinZ, vp.m_flMaxZ);

        // The first few distinct viewports, so a run shows what was asked for.
        static int s_nLogged = 0;
        static int s_Last[4] = { -1, -1, -1, -1 };
        if (s_nLogged < 24 &&
            (s_Last[0] != vp.m_nTopLeftX || s_Last[1] != vp.m_nTopLeftY ||
             s_Last[2] != vp.m_nWidth || s_Last[3] != vp.m_nHeight))
        {
            ++s_nLogged;
            s_Last[0] = vp.m_nTopLeftX; s_Last[1] = vp.m_nTopLeftY;
            s_Last[2] = vp.m_nWidth;    s_Last[3] = vp.m_nHeight;
            int tw = 0, th = 0;
            m_pFramebuffer->GetTargetDimensions(tw, th);
            WHBLogPrintf("HL2U: [rt] viewport %d,%d %dx%d z %.2f..%.2f on a %dx%d target",
                         vp.m_nTopLeftX, vp.m_nTopLeftY, vp.m_nWidth, vp.m_nHeight,
                         vp.m_flMinZ, vp.m_flMaxZ, tw, th);
        }
    }

    virtual int GetViewports(ShaderViewport_t* pViewports, int nMax) const override
    {
        if (!pViewports || nMax <= 0)
        {
            return 1;
        }
        if (m_pFramebuffer)
        {
            int x, y, w, h;
            float flMinZ, flMaxZ;
            m_pFramebuffer->GetViewport(x, y, w, h, flMinZ, flMaxZ);
            pViewports[0].Init(x, y, w, h, flMinZ, flMaxZ);
        }
        else
        {
            pViewports[0].Init(0, 0, 1280, 720);
        }
        return 1;
    }

    virtual void SetScissorRect(const int nLeft, const int nTop, const int nRight,
                                const int nBottom, const bool bEnableScissor) override
    {
        if (m_pFramebuffer)
        {
            m_pFramebuffer->SetScissorRect(nLeft, nTop, nRight, nBottom, bEnableScissor);
        }
    }

    //--------------------------------------------------------------------------
    // Clears
    //--------------------------------------------------------------------------
    virtual void ClearBuffers(bool bClearColor, bool bClearDepth, bool bClearStencil,
                              int renderTargetWidth, int renderTargetHeight) override
    {
        GX2_CHECK_OWNER("clear");
        m_State.NoteClear(bClearColor, bClearDepth, bClearStencil,
                          renderTargetWidth, renderTargetHeight);

        if (!m_pFramebuffer)
        {
            return;
        }

        const unsigned char* pColor = m_State.State().m_ClearColor;
        m_pFramebuffer->SetClearColor(pColor[0] / 255.0f, pColor[1] / 255.0f,
                                      pColor[2] / 255.0f, pColor[3] / 255.0f);

        // HL2U: a D3D9 Clear covers the viewport (and honours the
        // scissor), not the surface. GX2's clears only do whole surfaces, so a
        // buffer the viewport covers entirely is cleared with them, as before,
        // and anything smaller with a quad (CGX2Framebuffer::ClearRect). The
        // colour and depth surfaces are judged separately: a 256x256 target
        // drawn with the back buffer's 1920x1080 depth-stencil
        // (MATERIAL_RT_DEPTH_SHARED) clears all of its colour but only its
        // corner of the depth, as on DX9 - not the depth of the scene.
        int vx, vy, vw, vh;
        float flMinZ, flMaxZ;
        m_pFramebuffer->GetViewport(vx, vy, vw, vh, flMinZ, flMaxZ);
        int tw = 0, th = 0, dw = 0, dh = 0;
        m_pFramebuffer->GetTargetDimensions(tw, th);
        m_pFramebuffer->GetDepthDimensions(dw, dh);
        if (vw < 0 || vw > tw) vw = tw;
        if (vh < 0 || vh > th) vh = th;

        const bool bScissor = m_pFramebuffer->IsScissorEnabled();
        const bool bColorWhole = !bScissor && vx <= 0 && vy <= 0 && vx + vw >= tw && vy + vh >= th;
        const bool bDepthWhole = !bScissor && vx <= 0 && vy <= 0 && vx + vw >= dw && vy + vh >= dh;

        const bool bWholeColor = bClearColor && bColorWhole;
        const bool bWholeDepth = (bClearDepth || bClearStencil) && bDepthWhole;
        const bool bRectColor = bClearColor && !bColorWhole;
        const bool bRectDepth = (bClearDepth || bClearStencil) && !bDepthWhole;

        if (bWholeColor || bWholeDepth)
        {
            m_pFramebuffer->Clear(bWholeColor, bWholeDepth && bClearDepth,
                                  bWholeDepth && bClearStencil);
            InvalidateHardwareConstants();
        }
        if (bRectColor || bRectDepth)
        {
            const float color[4] = { pColor[0] / 255.0f, pColor[1] / 255.0f,
                                     pColor[2] / 255.0f, pColor[3] / 255.0f };
            m_pFramebuffer->ClearRect(vx, vy, vw, vh, bRectColor, bRectColor,
                                      bRectDepth && bClearDepth, bRectDepth && bClearStencil,
                                      color, 1.0f, 0);
            InvalidateHardwareConstants();
        }
    }

    //--------------------------------------------------------------------------
    // Clears that obey the stencil test: CShaderAPIDx8::ClearBuffersObeyStencilEx,
    // which draws a quad with the BufferClearObeyStencil material through the
    // material system (ShaderUtil()->DrawClearBufferQuad) while the caller's
    // dynamic stencil state is in force.
    //--------------------------------------------------------------------------
    virtual void ClearBuffersObeyStencil(bool bClearColor, bool bClearDepth) override
    {
        // copy the clear color bool into the clear alpha bool
        ClearBuffersObeyStencilEx(bClearColor, bClearColor, bClearDepth);
    }

    virtual void ClearBuffersObeyStencilEx(bool bClearColor, bool bClearAlpha,
                                           bool bClearDepth) override
    {
        if (!bClearColor && !bClearAlpha && !bClearDepth)
        {
            return;
        }
        if (!ShaderUtil())
        {
            return;
        }
        const unsigned char* c = m_State.State().m_ClearColor;
        ShaderUtil()->DrawClearBufferQuad(c[0], c[1], c[2], c[3],
                                          bClearColor, bClearAlpha, bClearDepth);
    }

    // Perform stencil operations to every pixel on the screen.
    virtual void PerformFullScreenStencilOperation(void) override
    {
        if (ShaderUtil())
        {
            ShaderUtil()->DrawClearBufferQuad(0, 0, 0, 0, false, false, false);
        }
    }

    // D3D: Clear( 1, &rect, D3DCLEAR_STENCIL, 0, 0, value ).
    virtual void ClearStencilBufferRectangle(int xmin, int ymin, int xmax, int ymax,
                                             int value) override
    {
        if (!m_pFramebuffer)
        {
            return;
        }
        const float kNoColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        m_pFramebuffer->ClearRect(xmin, ymin, xmax - xmin, ymax - ymin,
                                  false, false, false, true, kNoColor, 1.0f,
                                  (uint8_t)(value & 0xFF));
        InvalidateHardwareConstants();
    }

    virtual void GetDXLevelDefaults(uint &max_dxlevel, uint &recommended_dxlevel) override
    {
        max_dxlevel = 90;
        recommended_dxlevel = 90;
    }

    //--------------------------------------------------------------------------
    // Stencil: dynamic state, exactly as CShaderAPIDx8 has it (SetRenderState
    // D3DRS_STENCIL*). Applied by RenderPass on top of the snapshot's depth
    // state - see ApplyDynamicDepthStencil.
    //--------------------------------------------------------------------------
    virtual void SetStencilEnable(bool onoff) override { m_Stencil.m_bEnable = onoff; m_bStencilDirty = true; }
    virtual void SetStencilFailOperation(StencilOperation_t op) override { m_Stencil.m_Fail = op; m_bStencilDirty = true; }
    virtual void SetStencilZFailOperation(StencilOperation_t op) override { m_Stencil.m_ZFail = op; m_bStencilDirty = true; }
    virtual void SetStencilPassOperation(StencilOperation_t op) override { m_Stencil.m_Pass = op; m_bStencilDirty = true; }
    virtual void SetStencilCompareFunction(StencilComparisonFunction_t cmpfn) override
    {
        m_Stencil.m_Func = cmpfn;
        m_bStencilDirty = true;
    }
    virtual void SetStencilReferenceValue(int ref) override { m_Stencil.m_nRef = ref; m_bStencilDirty = true; }
    virtual void SetStencilTestMask(uint32 msk) override { m_Stencil.m_nTestMask = msk; m_bStencilDirty = true; }
    virtual void SetStencilWriteMask(uint32 msk) override { m_Stencil.m_nWriteMask = msk; m_bStencilDirty = true; }

    virtual void ClearColor3ub(unsigned char r, unsigned char g, unsigned char b) override
    {
        m_State.SetClearColor(r, g, b);
    }

    virtual void ClearColor4ub(unsigned char r, unsigned char g, unsigned char b,
                               unsigned char a) override
    {
        m_State.SetClearColor(r, g, b, a);
    }

    virtual void SetRasterState(const ShaderRasterState_t& state) override
    {
        m_State.SetRasterState(state);
    }

    virtual void ResetRenderState(bool bFullReset = true) override
    {
        (void)bFullReset;
        m_State.Reset();
    }

    //--------------------------------------------------------------------------
    // IShaderDevice
    //--------------------------------------------------------------------------
    virtual int GetCurrentAdapter() const override { return 0; }

    // "Is there a device yet?" - true once SetMode has built the framebuffer,
    // false before it. shaderapidx9 answers the same question the same way
    // (CShaderDeviceDx8::IsUsingGraphics is IsActive(), g_pD3DDevice != NULL,
    // and the D3D device is created by SetMode).
    //
    // This used to return true unconditionally, and the material system reads
    // it as a branch on its own state, not as a capability:
    //   - CMaterialSystem::OverrideConfig takes its "no device yet" branch
    //     (store the config, build the gamma tables, return) only when this is
    //     false. Answering true sent ModInit's first UpdateConfig down the
    //     live-device branch instead: ReloadMaterials, CacheUsedMaterials,
    //     ForceAllTexturesIntoHardware drawing a triangle per texture, then
    //     Release/RestoreShaderObjects - all before SetMode, with no device.
    //     That is the call chain behind the six crashes main.cpp used to
    //     describe (docs/ENGINE_BRINGUP.md section 9.9).
    //   - CMaterialSystem::SetMode allocates the standard textures, restores
    //     the textures created before it and builds nothing else on the first
    //     mode set - which it detects by this being false on entry. Answering
    //     true made every mode set look like a second one, so the standard
    //     textures never came from there.
    //   - CTexture::DownloadTexture and CMaterial's Precache paths defer work
    //     while this is false; SetMode's restore pass picks it up afterwards.
    virtual bool IsUsingGraphics() const override { return m_pFramebuffer != NULL; }
    virtual void SpewDriverInfo() const override {}
    virtual ImageFormat GetBackBufferFormat() const override { return IMAGE_FORMAT_RGBA8888; }

    virtual void GetBackBufferDimensions(int& width, int& height) const override
    {
        if (m_pFramebuffer)
        {
            m_pFramebuffer->GetDimensions(width, height);
            return;
        }
        width = 1280;
        height = 720;
    }

    virtual void GetWindowSize(int& nWidth, int& nHeight) const override
    {
        GetBackBufferDimensions(nWidth, nHeight);
    }

    virtual int StencilBufferBits() const override { return 8; }
    virtual bool IsAAEnabled() const override { return false; }
    // IMaterialSystem::SwapBuffers -> CMatRenderContext::SwapBuffers -> here,
    // once per engine frame (Shader_SwapBuffers, engine/gl_shader.cpp) - the
    // place shaderapidx9 calls IDirect3DDevice9::Present. WHBGfxFinishRender
    // swaps the scan buffers and waits for the flip; WHBGfxBeginRender then
    // opens the next frame (it is what main.cpp's wiiu::beginFrame/endFrame
    // pair does around the port's own loop, gx2_framebuffer.cpp). Only the
    // engine path calls SwapBuffers: main.cpp's loop never does, so the two
    // never both present one frame. Before this, the engine's frames ran
    // (300/s under Cemu) and none reached the screen
    // (docs/ENGINE_BRINGUP.md section 9.15).
    //
    // HL2U: the TV pass is closed here, before the swap. The engine's
    // order is BeginFrame, the frame's draws, SwapBuffers, EndFrame
    // (Shader_SwapBuffers runs before materials->EndFrame), and EndFrame is
    // where WHBGfxFinishRenderTV - GX2CopyColorBufferToScanBuffer - used to
    // be issued: after GX2SwapScanBuffers. WHBGfx's own order is copy, then
    // swap. With the two reversed, under Cemu everything a frame drew before
    // its first render-target change or surface copy was missing from the
    // picture: the sky, world and opaque pass of a frame with one view (the
    // intro train ride), and the first of the opening sequence's two views
    // (a black cut scene). EndFrame after this is a no-op: the frame is
    // already closed (docs/ENGINE_BRINGUP.md section 9.23).
    virtual void Present() override
    {
        GX2_CHECK_OWNER("Present");
        // HL2U: GPU invalidates the main thread queued from another core
        // (gx2_thread.h; hl2u_qms_main_core). Normally drained at a draw.
        gx2::DrainDeferredInvalidatesIfAny();
        // HL2U: frame timing, and with hl2u_gpu_pipeline 1 the wait for the
        // previous swap's flip that WHBGfxBeginRender used to do after it
        // (gx2_frame.h; docs/RENDERER.md "CPU/GPU pipelining").
        gx2::FramePresentEnter();

        // GamePad step 2: mirror the TV image onto the DRC. The TV colour buffer
        // is complete here, and the port's own textured-quad Blit (bilinear when
        // stretching) scales 1280x720 into WHBGfx's 854x480 DRC buffer. It has
        // to run while the TV pass is still open (Blit needs the frame); the DRC
        // pass brackets it so WHBGfxFinishRenderDRC copies the buffer to the DRC
        // scan buffer. Blit's ApplyTargetState re-binds the TV target, and the
        // next BeginFrame's WHBGfxBeginRenderTV restores the TV context state.
        // Falls back to the step-1 clear when the blit is unavailable.
        //
        // HL2U: the loading screen (V_RenderVGuiOnly, V_RenderSwapBuffers) calls
        // EndFrame before the swap, which closed the TV pass: Blit refused and
        // the GamePad stayed on the fallback clear for the whole load. BeginFrame
        // reopens the pass (context state only; it clears nothing) and the
        // EndFrame below copies the same finished picture to the scan buffer
        // again. It does nothing when the frame is still open, as in game.
        if (m_pFramebuffer)
        {
            m_pFramebuffer->BeginFrame();
        }
        WHBGfxBeginRenderDRC();
        bool bMirrored = false;
        if (g_bDRCPanelFrame && g_nDRCPanelTexture && m_pFramebuffer && m_pTextureManager)
        {
            // GamePad step 3: the weapon panel's render target, scaled
            // to the DRC's size.
            const gx2::TextureHandle* pPanel = m_pTextureManager->FindTexture(g_nDRCPanelTexture);
            GX2ColorBuffer* pDRC = WHBGfxGetDRCColourBuffer();
            if (pPanel && pPanel->IsValid() && pPanel->m_pColorBuffer && pDRC)
            {
                const GX2Surface& src = pPanel->m_pColorBuffer->surface;
                bMirrored = m_pFramebuffer->Blit(src, 0, 0, (int)src.width, (int)src.height,
                                pDRC, 0, 0, (int)pDRC->surface.width, (int)pDRC->surface.height);
            }
        }
        g_bDRCPanelFrame = false;
        if (!bMirrored && m_pFramebuffer && m_pFramebuffer->BackBufferColor())
        {
            GX2ColorBuffer* pTV = m_pFramebuffer->BackBufferColor();
            GX2ColorBuffer* pDRC = WHBGfxGetDRCColourBuffer();
            bMirrored = pDRC && m_pFramebuffer->Blit(pTV->surface, 0, 0,
                            (int)pTV->surface.width, (int)pTV->surface.height,
                            pDRC, 0, 0, (int)pDRC->surface.width, (int)pDRC->surface.height);
        }
        if (!bMirrored)
        {
            WHBGfxClearColor(0.1f, 0.1f, 0.12f, 1.0f);
        }
        WHBGfxFinishRenderDRC();
        if (m_pFramebuffer)
        {
            m_pFramebuffer->EndFrame();
        }
        wiiu::onFrameComplete();    // HL2U: debug kit screenshots (platform/wiiu/screenshot_wiiu.cpp)

        static ConVarRef s_mat_vsync("mat_vsync", true);
        if (s_mat_vsync.IsValid())
        {
            SyncVSyncState(s_mat_vsync.GetBool());
        }

        gx2::GpuDebugBeforeSwap();
        gx2::FrameBeforeSwap();
        if (!gx2::FramePipelined())
        {
            // hl2u_gpu_pipeline 0: the CPU waits for the GPU (GX2DrawDone in
            // WHBGfxFinishRender) and for the flip, every frame.
            WHBGfxFinishRender();
            gx2::GpuDebugAfterSwap(false);
            WHBGfxBeginRender();
        }
        else
        {
            // hl2u_gpu_pipeline 1: the same calls minus the DrawDone, which
            // becomes a wait for the previous frame (gx2_frame.cpp).
            gx2::PipeFinishRender();
            gx2::GpuDebugAfterSwap(true);
            gx2::PipeBeginRender();
        }
        gx2::FrameBegin();
        InvalidateHardwareConstants();
    }
    virtual void SetHardwareGammaRamp(float fGamma, float fGammaTVRangeMin,
                                      float fGammaTVRangeMax, float fGammaTVExponent,
                                      bool bTVEnabled) override {}
    virtual bool AddView(void* hWnd) override { return true; }
    virtual void RemoveView(void* hWnd) override {}
    virtual void SetView(void* hWnd) override {}
    virtual void ReleaseResources() override {}
    virtual void ReacquireResources() override {}

    void SyncVSyncState(bool bWaitForVSync)
    {
#if defined(__WIIU__)
        // HL2U: On real Wii U hardware, swap interval 0 causes whole-console freezes
        // within seconds to minutes. Force swap interval 1 unconditionally.
        bWaitForVSync = true;
#endif
        m_bWaitForVSync = bWaitForVSync;
        const uint32_t nInterval = bWaitForVSync ? 1u : 0u;
        if (m_nAppliedSwapInterval != (int)nInterval)
        {
            GX2SetSwapInterval(nInterval);
            m_nAppliedSwapInterval = (int)nInterval;
            WHBLogPrintf("HL2U: vsync %s (GX2SetSwapInterval(%u))",
                         bWaitForVSync ? "enabled" : "disabled", nInterval);
        }
    }

    virtual bool SetMode(void* hwnd, int nAdapter, const ShaderDeviceInfo_t& info) override
    {
        (void)hwnd;
        (void)nAdapter;

        // The texture/shader/render-state managers may already exist -
        // EnsureManagers() is idempotent and CreateTexture() also calls it.
        // Only the framebuffer is genuinely mode-dependent, so only it is
        // rebuilt here. Building it is what turns IsUsingGraphics() true.
        EnsureManagers();

        if (m_pFramebuffer)
        {
            m_pFramebuffer->Shutdown();
            delete m_pFramebuffer;
            m_pFramebuffer = NULL;
        }

        gx2::g_pfnRestoreAfterGX2Op = NULL;
        s_pHookFramebuffer = NULL;
        m_pFramebuffer = new gx2::CGX2Framebuffer();
        if (!m_pFramebuffer->Initialize())
        {
            delete m_pFramebuffer;
            m_pFramebuffer = NULL;
            return false;
        }
        s_pHookFramebuffer = m_pFramebuffer;
        gx2::g_pfnRestoreAfterGX2Op = &RestoreAfterGX2Op;
        SyncVSyncState(info.m_bWaitForVSync);
        InvalidateHardwareConstants();

#if HL2U_GPU_DEBUG
        RunGpuSelfTestOnce();
#endif
        return true;
    }

    // gx2::g_pfnRestoreAfterGX2Op.
    static gx2::CGX2Framebuffer* s_pHookFramebuffer;
    static void RestoreAfterGX2Op();

    virtual void ChangeVideoMode(const ShaderDeviceInfo_t& info) override
    {
        SyncVSyncState(info.m_bWaitForVSync);
    }
    virtual char* GetDisplayDeviceName() override { return m_szDisplayName; }

    virtual IShaderBuffer* CompileShader(const char* pProgram, size_t nBufLen,
                                         const char* pShaderVersion) override
    {
        (void)pShaderVersion;
        if (!pProgram || nBufLen == 0)
        {
            return NULL;
        }
        return new CShaderBufferWiiU(pProgram, nBufLen);
    }

    //--------------------------------------------------------------------------
    // Shaders
    //
    // The manager copies the blob, so releasing pShaderBuffer afterwards (which
    // the material system does immediately) is safe.
    //--------------------------------------------------------------------------
    virtual VertexShaderHandle_t CreateVertexShader(IShaderBuffer* pShaderBuffer) override
    {
        if (!pShaderBuffer || !pShaderBuffer->GetBits() || pShaderBuffer->GetSize() == 0 ||
            !m_pShaderManager)
        {
            return VERTEX_SHADER_HANDLE_INVALID;
        }

        gx2::ShaderHandle handle = m_pShaderManager->CompileVertexShader(
            pShaderBuffer->GetBits(), static_cast<uint32_t>(pShaderBuffer->GetSize()));

        return handle.IsValid()
                   ? (VertexShaderHandle_t)(uintptr_t)handle.m_nID
                   : VERTEX_SHADER_HANDLE_INVALID;
    }

    virtual void DestroyVertexShader(VertexShaderHandle_t hShader) override
    {
        if (m_pShaderManager && hShader != VERTEX_SHADER_HANDLE_INVALID)
        {
            m_pShaderManager->FreeShaderByID((uint32_t)(uintptr_t)hShader);
        }
    }

    virtual PixelShaderHandle_t CreatePixelShader(IShaderBuffer* pShaderBuffer) override
    {
        if (!pShaderBuffer || !pShaderBuffer->GetBits() || pShaderBuffer->GetSize() == 0 ||
            !m_pShaderManager)
        {
            return PIXEL_SHADER_HANDLE_INVALID;
        }

        gx2::ShaderHandle handle = m_pShaderManager->CompilePixelShader(
            pShaderBuffer->GetBits(), static_cast<uint32_t>(pShaderBuffer->GetSize()));

        return handle.IsValid()
                   ? (PixelShaderHandle_t)(uintptr_t)handle.m_nID
                   : PIXEL_SHADER_HANDLE_INVALID;
    }

    virtual void DestroyPixelShader(PixelShaderHandle_t hShader) override
    {
        if (m_pShaderManager && hShader != PIXEL_SHADER_HANDLE_INVALID)
        {
            m_pShaderManager->FreeShaderByID((uint32_t)(uintptr_t)hShader);
        }
    }

    virtual GeometryShaderHandle_t CreateGeometryShader(IShaderBuffer* pShaderBuffer) override
    {
        // Latte has geometry shader hardware, but nothing in the port emits
        // one yet.
        (void)pShaderBuffer;
        return GEOMETRY_SHADER_HANDLE_INVALID;
    }

    virtual void DestroyGeometryShader(GeometryShaderHandle_t hShader) override {}

    //--------------------------------------------------------------------------
    // Meshes
    //--------------------------------------------------------------------------
    virtual IMesh* CreateStaticMesh(VertexFormat_t vertexFormat,
                                    const char* pTextureBudgetGroup,
                                    IMaterial* pMaterial = NULL) override
    {
        (void)pTextureBudgetGroup;
        (void)pMaterial;

        // Each static mesh gets its own buffers. Handing back the shared
        // dynamic mesh would alias every batch in the level onto one vertex
        // buffer, and DestroyStaticMesh would then free it repeatedly.
        gx2::CGX2Mesh* pMesh = new gx2::CGX2Mesh(false);
        pMesh->BeginCastBuffer(vertexFormat);
        return pMesh;
    }

    virtual void DestroyStaticMesh(IMesh* pMesh) override
    {
        if (pMesh && pMesh != m_pDynamicMesh)
        {
            delete pMesh;
        }
    }

    //--------------------------------------------------------------------------
    // HL2U: CMeshMgr::GetDynamicMesh's overrides. A caller may ask for the
    // dynamic mesh with a static mesh's vertices and/or indices standing in
    // for its own - gl_rsurf draws the world as dynamic indices over each
    // sort group's static vertex buffer. Ignoring them (as this did) made
    // those indices address whatever the dynamic buffer last held. Every
    // static mesh this backend hands out is a CGX2Mesh (CreateStaticMesh), so
    // the cast is the same one CMeshMgr makes to CBaseMeshDX8. Set on every
    // call, so a request without overrides clears the previous one's.
    //--------------------------------------------------------------------------
    virtual IMesh* GetDynamicMesh(IMaterial* pMaterial, int nHWSkinBoneCount, bool bBuffered,
                                  IMesh* pVertexOverride, IMesh* pIndexOverride) override
    {
        // HL2U: CShaderAPIDx8::GetDynamicMesh -> CMeshMgr::GetDynamicMesh with
        // no format of its own, so the material's.
        return GetDynamicMeshEx(pMaterial, 0, nHWSkinBoneCount, bBuffered,
                                pVertexOverride, pIndexOverride);
    }

    virtual IMesh* GetDynamicMeshEx(IMaterial* pMaterial, VertexFormat_t vertexFormat,
                                    int nHWSkinBoneCount, bool bBuffered,
                                    IMesh* pVertexOverride, IMesh* pIndexOverride) override
    {
        if (m_pDynamicMesh)
        {
            m_pDynamicMesh->SetOverrides(static_cast<gx2::CGX2Mesh*>(pVertexOverride),
                                         static_cast<gx2::CGX2Mesh*>(pIndexOverride));

            // HL2U: the vertex format, as CMeshMgr::GetDynamicMesh sets it
            // (shaderapidx9/meshdx8.cpp): the caller's, else the material's
            // without compression, with the requested bone weights. The lock
            // describes only the texcoord slots it carries (gx2_mesh.cpp).
            // No material and no format: unknown, every slot.
            if (!pVertexOverride)
            {
                IMaterialInternal* pMatInternal = static_cast<IMaterialInternal*>(pMaterial);
                VertexFormat_t materialFormat =
                    pMatInternal ? (pMatInternal->GetVertexFormat() & ~VERTEX_FORMAT_COMPRESSED) : 0;
                VertexFormat_t fmt = (vertexFormat != 0) ? vertexFormat : materialFormat;
                if (vertexFormat != 0)
                {
                    int nVertexFormatBoneWeights = NumBoneWeights(vertexFormat);
                    if (nHWSkinBoneCount < nVertexFormatBoneWeights)
                    {
                        nHWSkinBoneCount = nVertexFormatBoneWeights;
                    }
                }
                if (fmt != 0)
                {
                    fmt &= ~VERTEX_BONE_WEIGHT_MASK;
                    if (nHWSkinBoneCount > 0)
                    {
                        fmt |= VERTEX_BONEWEIGHT(2);
                        fmt |= VERTEX_BONE_INDEX;
                    }
                }
                m_pDynamicMesh->SetVertexFormat(fmt);
            }
        }
        return m_pDynamicMesh;
    }

    // The layout a vertex buffer in this backend has, described at pBuffer:
    // the one fat vertex (gx2_mesh.h), whatever the format - which is what
    // CMeshBuilder writes into a real lock too. Format 0 is "no vertices".
    // CMatQueuedMesh builds into its own memory through this and copies
    // m_ActualVertexSize bytes per vertex into a real lock later.
    virtual void ComputeVertexDescription(unsigned char* pBuffer, VertexFormat_t vertexFormat,
                                          MeshDesc_t& desc) const override
    {
        if (vertexFormat == 0)
        {
            gx2::CGX2Mesh::DescribeVertices(NULL, desc);
            return;
        }
        // DescribeVertices treats NULL as "discard". A caller that only wants
        // the sizes passes 0: describe a dummy base, whose pointers it ignores.
        static unsigned char s_Dummy[gx2::GX2_VERTEX_STRIDE];
        // HL2U: texcoord slots per the format, as a lock describes them.
        gx2::CGX2Mesh::DescribeVertices(pBuffer ? pBuffer : s_Dummy, desc, vertexFormat);
    }

    virtual int GetCurrentDynamicVBSize(void) override
    {
        return m_pDynamicMesh
                   ? (int)(m_pDynamicMesh->FrameVertexCapacity() * gx2::GX2_VERTEX_STRIDE)
                   : 0;
    }

    virtual bool IsDepthWriteEnabled(StateSnapshot_t id) const override
    {
        const gx2::ShadowState_t* pState = g_Snapshots.Get((int)id);
        return pState ? (pState->m_bDepthWrite != 0)
                      : m_State.State().m_bDepthWrite;
    }

    //--------------------------------------------------------------------------
    // HL2U: CShaderAPIDx8::IsTranslucent / IsAlphaTested - the
    // snapshot's alpha-blend and alpha-test enables. Both were stubs that
    // answered false, so CMaterial::IsTranslucent was true only for a
    // material carrying the $translucent flag: an $additive material, or any
    // other whose shader simply enables blending, was opaque to the engine.
    // The engine sorts by this, and for a brush model it decides whether the
    // model is drawn at all - Mod_RecomputeTranslucency clears
    // MODELFLAG_TRANSLUCENT every frame and sets it again from the
    // materials, while the faces keep the SURFDRAW_TRANS the BSP gave them,
    // and R_DrawBrushModel's opaque path skips those. The Breen-cast
    // screens are such a model (docs/ENGINE_BRINGUP.md section 9.25).
    //--------------------------------------------------------------------------
    virtual bool IsTranslucent(StateSnapshot_t id) const override
    {
        const gx2::ShadowState_t* pState = g_Snapshots.Get((int)id);
        return pState && pState->m_bBlend != 0;
    }

    virtual bool IsAlphaTested(StateSnapshot_t id) const override
    {
        const gx2::ShadowState_t* pState = g_Snapshots.Get((int)id);
        return pState && pState->m_bAlphaTest != 0;
    }

    //--------------------------------------------------------------------------
    // Snapshots and passes
    //
    // The shape of this is set by the material system, not by us: it binds a
    // material, hands us a mesh, and the material calls back once per pass.
    // See docs/RENDERER.md section 1 for the whole chain.
    //--------------------------------------------------------------------------
    virtual StateSnapshot_t TakeSnapshot() override
    {
        gx2::ShadowState_t state;
        g_ShadowBuilder.Build(state);
        const int nIndex = g_Snapshots.Add(state);

        // Budgeted for the common shaders, unbudgeted for the one under
        // investigation: the last run spent its whole allowance on VGUI's
        // materials initialising and never reached the shader in question.
        static int s_nLogged = 0;
        if (s_nLogged < 6 || g_ShadowBuilder.IsVertexShader("wiiu_world3d_vs"))
        {
            ++s_nLogged;
            char szWhy[32];
            V_snprintf(szWhy, sizeof(szWhy), "take -> %d", nIndex);
            g_ShadowBuilder.LogState(szWhy);
        }

        return (StateSnapshot_t)nIndex;
    }

    virtual void Bind(IMaterial* pMaterial) override
    {
        // IMaterialInternal is what actually knows how to run passes; the
        // material system only ever hands us its own materials.
        m_pMaterial = static_cast<IMaterialInternal*>(pMaterial);
    }

    virtual void BeginPass(StateSnapshot_t snapshot) override
    {
        m_nCurrentSnapshot = (int)snapshot;

        // A pass starts on combo zero. The dynamic index is set by the shader
        // during DYNAMIC_STATE, which runs after this; a shader that does not
        // set one would otherwise inherit whatever the previous draw asked for.
        // That was visible as five programs resolving twice - once per stale
        // index - and would eventually be a draw rendered with another
        // material's combo.
        m_nVertexShaderIndex = 0;
    }

    virtual void RenderPass(int nPass, int nPassCount) override
    {
        // HL2U: hl2u_vprof - the backend's per-pass state commit and GX2 draw
        // (public/tier0/vprof.h, "VPROF lite"; nothing when it is off).
        VPROF_BUDGET("CWiiUShaderAPI::RenderPass", "GX2_Backend_Pass");
        GX2_CHECK_OWNER("draw/state commit (RenderPass)");
        // HL2U: GPU invalidates for data the main thread wrote on another
        // core (gx2_thread.h, DeferGPUInvalidate), before any draw reads it.
        gx2::DrainDeferredInvalidatesIfAny();
        (void)nPass;
        (void)nPassCount;

        if (!m_pRenderMesh)
        {
            return;
        }

        // Log each distinct snapshot once, with the registers it will apply.
        // Reasoning about depth and culling from a screenshot has been wrong
        // twice; the state that is actually in force is not guessable from the
        // picture, and this is the only place that knows it.
        {
            static uint32_t s_nLoggedSnapshots = 0;
            const int nSnap = m_nCurrentSnapshot;
            if (nSnap >= 0 && nSnap < 32 &&
                (s_nLoggedSnapshots & (1u << nSnap)) == 0)
            {
                s_nLoggedSnapshots |= (1u << nSnap);
                const gx2::ShadowState_t* pLog = g_Snapshots.Get(nSnap);
                if (pLog)
                {
                    WHBLogPrintf("HL2U: [snapshot %d] db_depth_control=0x%08x "
                                 "pa_su_sc_mode_cntl=0x%08x samplers=0x%x "
                                 "depthWrite=%u",
                                 nSnap,
                                 pLog->m_DepthStencil.db_depth_control,
                                 pLog->m_PolyControl.pa_su_sc_mode_cntl,
                                 pLog->m_nSamplerEnableMask,
                                 pLog->m_bDepthWrite);
                }
            }
        }

        const gx2::ShadowState_t* pState = g_Snapshots.Get(m_nCurrentSnapshot);
        if (pState)
        {
            if (m_nCurrentSnapshot != m_nLastAppliedSnapshot || m_bStencilDirty)
            {
                pState->Apply();
                ApplyDynamicDepthStencil(*pState);
                m_nLastAppliedSnapshot = m_nCurrentSnapshot;
                m_bStencilDirty = false;
            }
        }

        // HL2U: height fog, which the engine sets while it draws what is under
        // the water into the refraction target. Its programs are variants of
        // the ordinary ones, and an opaque pass writes the fog to the target's
        // alpha, which the water shader reads as the water depth
        // (WRITEWATERFOGTODESTALPHA). Every other pass leaves alpha alone there,
        // as Valve's shaders do.
        int nDynamicIndex = m_nVertexShaderIndex;
        m_bHeightFogProgram = false;
        m_bHeightFogToAlpha = false;
        if (m_FogMode == MATERIAL_FOG_LINEAR_BELOW_FOG_Z && pState)
        {
            m_bHeightFogProgram =
                pState->m_nFogMode != (uint32_t)SHADER_FOGMODE_DISABLED &&
                m_flFogEnd > m_flFogStart &&
                m_ProgramCache.HasHeightFog(pState->m_VertexShader.m_nNameHash,
                                            pState->m_VertexShader.m_nStaticIndex,
                                            m_nVertexShaderIndex);
            m_bHeightFogToAlpha = m_bHeightFogProgram && !pState->m_bBlend &&
                                  !pState->m_bAlphaTest;
            if (m_bHeightFogProgram)
            {
                nDynamicIndex |= gx2::CGX2ProgramCache::DYNAMIC_HEIGHTFOG;
            }
            if (!m_bHeightFogToAlpha)
            {
                GX2TargetChannelMaskReg mask = pState->m_ChannelMask;
                mask.cb_target_mask &= ~(uint32_t)GX2_CHANNEL_MASK_A;
                gx2::SetTargetChannelMasksRegFiltered(&mask);
                m_nLastAppliedSnapshot = -1;    // the next pass sets its own
            }
        }

        // The program comes from the name and static index the pass declared,
        // not from guessing at its shape. Selecting on "did it enable a
        // sampler" was workable for three shaders and is a hard ceiling at
        // four: LightmappedGeneric and VertexLitGeneric both enable samplers
        // and need entirely different microcode.
        //
        // A key with no program resolves to magenta rather than to NULL, so an
        // unported shader is visible on screen instead of being a hole that
        // looks like a culling or depth fault.
        const gx2::CGX2Program* pProgram =
            pState ? m_ProgramCache.Resolve(pState->m_VertexShader.m_nNameHash,
                                            pState->m_VertexShader.m_nStaticIndex,
                                            nDynamicIndex)
                   : NULL;
        if (!pProgram)
        {
            return;
        }
        if (pProgram != m_pLastAppliedProgram)
        {
            pProgram->Apply();
            m_pLastAppliedProgram = pProgram;
        }

        CommitTextures(pState);

        // Constants are uploaded after the shaders are bound: GX2 records them
        // against the current shader state.
        CommitViewProjection();
        CommitModelMatrix();
        CommitCameraPosition();
        CommitFog(pState ? (ShaderFogMode_t)pState->m_nFogMode : SHADER_FOGMODE_FOGCOLOR);
        CommitLights();
        m_bMatrixDirty[MATERIAL_MODEL] = false;
        m_bMatrixDirty[MATERIAL_VIEW] = false;
        m_bMatrixDirty[MATERIAL_PROJECTION] = false;
        m_bFogDirty = false;
        m_bLightsDirty = false;
        m_bForceConstantUpload = false;
        FlushConstants();

        static bool s_bLoggedFirstSubmit = false;
        if (!s_bLoggedFirstSubmit)
        {
            s_bLoggedFirstSubmit = true;
            WHBLogPrintf("HL2U: [draw] first geometry submit");
        }

        gx2::GpuDebugSetContext(m_pMaterial ? m_pMaterial->GetName() : NULL,
                                pState->m_VertexShader.m_nNameHash,
                                pState->m_VertexShader.m_nStaticIndex,
                                m_nCurrentSnapshot);
        m_pRenderMesh->RenderPass();
    }

    // Called by CGX2Mesh::Draw. Not part of IShaderAPI - see gx2_internal.h.
    void DrawMeshInternal(gx2::CGX2Mesh* pMesh)
    {
        if (!pMesh)
        {
            return;
        }

        // Breadcrumbs, once each. The material draw path runs code that has
        // never executed in this port before, across the material system, the
        // shader system and this backend; when it faults, which stage was
        // reached last is most of the diagnosis. See docs/TESTING.md section 6.
        static bool s_bLoggedFirstDraw = false;
        if (!s_bLoggedFirstDraw)
        {
            s_bLoggedFirstDraw = true;
            WHBLogPrintf("HL2U: [draw] first DrawMeshInternal, material=%s",
                         m_pMaterial ? m_pMaterial->GetName() : "(none)");
        }

        if (!m_pMaterial)
        {
            // Without a bound material there are no passes to run, so the
            // geometry would be submitted with whatever state happened to be
            // set. Refuse rather than draw something arbitrary.
            WHBLogPrintf("HL2U: mesh drawn with no material bound - dropped");
            return;
        }

        m_pRenderMesh = pMesh;
        m_pMaterial->DrawMesh(VERTEX_COMPRESSION_NONE);
        m_pRenderMesh = NULL;
    }

    //--------------------------------------------------------------------------
    // Shader constants
    //--------------------------------------------------------------------------
    virtual void SetVertexShaderConstant(int var, float const* pVec, int numConst,
                                         bool bForce) override
    {
        if (!pVec || var < 0 || numConst <= 0 || var + numConst > MAX_SHADER_CONSTANTS)
        {
            return;
        }
        StoreConstants(m_VertexShaderConstants, m_VSConstDirtyMask, m_nVSConstDirtySummary,
                       var, pVec, numConst, bForce || m_bForceConstantUpload);
    }

    virtual void SetPixelShaderConstant(int var, float const* pVec, int numConst,
                                        bool bForce) override
    {
        if (!pVec || var < 0 || numConst <= 0 || var + numConst > MAX_SHADER_CONSTANTS)
        {
            return;
        }
        StoreConstants(m_PixelShaderConstants, m_PSConstDirtyMask, m_nPSConstDirtySummary,
                       var, pVec, numConst, bForce || m_bForceConstantUpload);
    }

    // HL2U (perf): the per-register compare-and-copy, as four word compares
    // and copies instead of libc memcmp + memcpy per register (two calls, and
    // memcmp works byte by byte). A bit-exact compare, as memcmp was: -0.0
    // differs from 0.0 and a NaN equals the same NaN. The force branch is
    // hoisted out of the loop.
    typedef uint32_t __attribute__((__may_alias__)) AliasU32_t;

    static inline void MarkConstantDirty(uint32_t dirtyMask[8], uint8_t& dirtySummary, int reg)
    {
        dirtyMask[reg >> 5] |= (1u << (reg & 31));
        dirtySummary |= (uint8_t)(1u << (reg >> 5));
    }

    static void StoreConstants(float constants[][4], uint32_t dirtyMask[8],
                               uint8_t& dirtySummary, int var, const float* pVec,
                               int numConst, bool bForceUpload)
    {
        const AliasU32_t* pSrc = reinterpret_cast<const AliasU32_t*>(pVec);
        AliasU32_t* pDst = reinterpret_cast<AliasU32_t*>(&constants[var][0]);
        if (bForceUpload)
        {
            for (int i = 0; i < numConst; ++i, pSrc += 4, pDst += 4)
            {
                pDst[0] = pSrc[0]; pDst[1] = pSrc[1];
                pDst[2] = pSrc[2]; pDst[3] = pSrc[3];
                MarkConstantDirty(dirtyMask, dirtySummary, var + i);
            }
            return;
        }
        for (int i = 0; i < numConst; ++i, pSrc += 4, pDst += 4)
        {
            const uint32_t a = pSrc[0], b = pSrc[1], c = pSrc[2], d = pSrc[3];
            if (((a ^ pDst[0]) | (b ^ pDst[1]) | (c ^ pDst[2]) | (d ^ pDst[3])) != 0)
            {
                pDst[0] = a; pDst[1] = b; pDst[2] = c; pDst[3] = d;
                MarkConstantDirty(dirtyMask, dirtySummary, var + i);
            }
        }
    }

    //--------------------------------------------------------------------------
    // Matrix stacks
    //
    // Matrices arrive already transposed (CMatRenderContext::LoadMatrix), and
    // are kept that way; CommitViewProjection does the combining.
    //--------------------------------------------------------------------------
    virtual void MatrixMode(MaterialMatrixMode_t matrixMode) override
    {
        if (matrixMode >= 0 && matrixMode < NUM_MATRIX_MODES)
        {
            m_MatrixMode = matrixMode;
        }
    }

    virtual void LoadIdentity() override
    {
        MatrixSetIdentity(m_Matrices[m_MatrixMode]);
        m_bMatrixIdentity[m_MatrixMode] = true;
        m_bMatrixDirty[m_MatrixMode] = true;
    }

    virtual void LoadMatrix(float* m) override
    {
        if (m)
        {
            memcpy(m_Matrices[m_MatrixMode].Base(), m, 16 * sizeof(float));
            m_bMatrixIdentity[m_MatrixMode] = IsIdentityBits(m_Matrices[m_MatrixMode]);
            m_bMatrixDirty[m_MatrixMode] = true;
        }
    }

    virtual void MultMatrix(float* m) override
    {
        if (!m)
        {
            return;
        }
        VMatrix rhs, result;
        memcpy(rhs.Base(), m, 16 * sizeof(float));
        MatrixMultiply(m_Matrices[m_MatrixMode], rhs, result);
        m_Matrices[m_MatrixMode] = result;
        m_bMatrixIdentity[m_MatrixMode] = IsIdentityBits(result);
        m_bMatrixDirty[m_MatrixMode] = true;
    }

    virtual void MultMatrixLocal(float* m) override
    {
        if (!m)
        {
            return;
        }
        VMatrix lhs, result;
        memcpy(lhs.Base(), m, 16 * sizeof(float));
        MatrixMultiply(lhs, m_Matrices[m_MatrixMode], result);
        m_Matrices[m_MatrixMode] = result;
        m_bMatrixIdentity[m_MatrixMode] = IsIdentityBits(result);
        m_bMatrixDirty[m_MatrixMode] = true;
    }

    virtual void GetMatrix(MaterialMatrixMode_t matrixMode, float* dst) override
    {
        if (dst && matrixMode >= 0 && matrixMode < NUM_MATRIX_MODES)
        {
            memcpy(dst, m_Matrices[matrixMode].Base(), 16 * sizeof(float));
        }
    }

    virtual void PushMatrix() override
    {
        int& nDepth = m_nMatrixStackDepth[m_MatrixMode];
        if (nDepth >= MATRIX_STACK_DEPTH)
        {
            WHBLogPrintf("HL2U: matrix stack overflow in mode %d", (int)m_MatrixMode);
            return;
        }
        m_MatrixStackIdentity[m_MatrixMode][nDepth] = m_bMatrixIdentity[m_MatrixMode];
        m_MatrixStack[m_MatrixMode][nDepth++] = m_Matrices[m_MatrixMode];
    }

    virtual void PopMatrix() override
    {
        int& nDepth = m_nMatrixStackDepth[m_MatrixMode];
        if (nDepth <= 0)
        {
            WHBLogPrintf("HL2U: matrix stack underflow in mode %d", (int)m_MatrixMode);
            return;
        }
        m_Matrices[m_MatrixMode] = m_MatrixStack[m_MatrixMode][--nDepth];
        m_bMatrixIdentity[m_MatrixMode] = m_MatrixStackIdentity[m_MatrixMode][nDepth];
        m_bMatrixDirty[m_MatrixMode] = true;
    }

    virtual double CurrentTime() const override
    {
        return Plat_FloatTime();
    }

    //--------------------------------------------------------------------------
    // Fast-clip oblique near-plane projection (CShaderAPIDx8::EnableFastClip /
    // SetFastClipPlane / CommitFastClipPlane).
    //
    // GX2 does not expose hardware user clip plane registers, and uses
    // [-w, +w] clip-space Z by default. CommitFastClipPlane remaps the
    // oblique near plane via z'_GL = 2 * z'_D3D - w so clipping occurs at
    // z = -w while keeping [0, 1] viewport depth precision.
    // CMatRenderContext::ApplyCustomClipPlanes converts both
    // SetHeightClipMode/SetHeightClipZ and PushCustomClipPlane into
    // EnableFastClip + SetFastClipPlane when MaxUserClipPlanes() is 0.
    //--------------------------------------------------------------------------
    virtual void EnableFastClip(bool bEnable) override
    {
        if (m_bFastClipEnabled != bEnable)
        {
            m_bFastClipEnabled = bEnable;
            m_bFastClipPlaneChanged = true;
            m_bMatrixDirty[MATERIAL_PROJECTION] = true;
        }
    }

    virtual void SetFastClipPlane(const float* pPlane) override
    {
        if (!pPlane)
        {
            return;
        }
        // CShaderAPIDx8::SetFastClipPlane: callers supply Ax + By + Cz = D,
        // while the projection-space transform operates on Ax + By + Cz + Dw = 0.
        const Vector4D plane(pPlane[0], pPlane[1], pPlane[2], -pPlane[3]);
        if (plane != m_FastClipPlane)
        {
            m_FastClipPlane = plane;
            m_bFastClipPlaneChanged = true;
            m_bMatrixDirty[MATERIAL_PROJECTION] = true;
        }
    }

    void UpdateFastClipUserClipPlane()
    {
        float plane[4];
        switch (m_HeightClipMode)
        {
        case MATERIAL_HEIGHTCLIPMODE_DISABLE:
        default:
            EnableFastClip(false);
            break;
        case MATERIAL_HEIGHTCLIPMODE_RENDER_ABOVE_HEIGHT:
            plane[0] = 0.0f;
            plane[1] = 0.0f;
            plane[2] = 1.0f;
            plane[3] = m_flHeightClipZ;
            EnableFastClip(true);
            SetFastClipPlane(plane);
            break;
        case MATERIAL_HEIGHTCLIPMODE_RENDER_BELOW_HEIGHT:
            plane[0] = 0.0f;
            plane[1] = 0.0f;
            plane[2] = -1.0f;
            plane[3] = -m_flHeightClipZ;
            EnableFastClip(true);
            SetFastClipPlane(plane);
            break;
        }
    }

    virtual void SetHeightClipZ(float z) override
    {
        if (m_flHeightClipZ != z)
        {
            m_flHeightClipZ = z;
            UpdateFastClipUserClipPlane();
        }
    }

    virtual void SetHeightClipMode(MaterialHeightClipMode_t heightClipMode) override
    {
        if (m_HeightClipMode != heightClipMode)
        {
            m_HeightClipMode = heightClipMode;
            UpdateFastClipUserClipPlane();
        }
    }

    virtual void EnableUserClipTransformOverride(bool bEnable) override
    {
        if (m_bUserClipTransformOverride != bEnable)
        {
            m_bUserClipTransformOverride = bEnable;
            m_bFastClipPlaneChanged = true;
            m_bMatrixDirty[MATERIAL_PROJECTION] = true;
        }
    }

    virtual void UserClipTransform(const VMatrix& worldToView) override
    {
        VMatrix transposed;
        MatrixTranspose(worldToView, transposed);
        if (memcmp(m_UserClipTransform.Base(), transposed.Base(), 16 * sizeof(float)) != 0)
        {
            m_UserClipTransform = transposed;
            if (m_bUserClipTransformOverride)
            {
                m_bFastClipPlaneChanged = true;
                m_bMatrixDirty[MATERIAL_PROJECTION] = true;
            }
        }
    }

    //--------------------------------------------------------------------------
    // The vertex format a material's passes declared, aggregated.
    //
    // CShaderAPIDx8::ComputeVertexUsage / ComputeVertexFormat
    // (shaderapidx9/shaderapidx8.cpp), transcribed: flags are OR'd, bone
    // count and user data size take the last non-zero pass (DX9 warns when two
    // disagree), and each texcoord slot takes the largest size. Format and
    // usage are the same value there and here.
    //
    // Nothing in the GX2 backend sizes a buffer from this - CGX2Mesh is one fat
    // vertex whatever it is told - so its consumers are the material system's
    // own (CMaterial::GetVertexFormat, which the engine's gl_rsurf,
    // matsys_interface and studiorender read) rather than this backend.
    //--------------------------------------------------------------------------
    virtual VertexFormat_t ComputeVertexUsage(int num, StateSnapshot_t* pIds) const override
    {
        if (num == 0)
        {
            return 0;
        }

        // We don't have to all sorts of crazy stuff if there's only one snapshot
        if (num == 1)
        {
            const gx2::ShadowState_t* pState = g_Snapshots.Get((int)pIds[0]);
            return pState ? pState->m_VertexUsage : 0;
        }

        Assert(pIds);

        int userDataSize = 0;
        int numBones = 0;
        int texCoordSize[VERTEX_MAX_TEXTURE_COORDINATES] = { 0, 0, 0, 0, 0, 0, 0, 0 };
        int flags = 0;

        for (int i = num; --i >= 0; )
        {
            const gx2::ShadowState_t* pState = g_Snapshots.Get((int)pIds[i]);
            if (!pState)
            {
                continue;
            }
            VertexFormat_t fmt = pState->m_VertexUsage;
            flags |= VertexFlags(fmt);

            // DX9 also reconciles the compression type here. Every format this
            // backend stores has had COMPRESSED stripped
            // (gx2::ComputeVertexFormat), so there is nothing to reconcile.

            int newNumBones = NumBoneWeights(fmt);
            if ((numBones != newNumBones) && (newNumBones != 0))
            {
                if (numBones != 0)
                {
                    Warning("Encountered a material with two passes that use different numbers of bones!\n");
                }
                numBones = newNumBones;
            }

            int newUserSize = UserDataSize(fmt);
            if ((userDataSize != newUserSize) && (newUserSize != 0))
            {
                if (userDataSize != 0)
                {
                    Warning("Encountered a material with two passes that use different user data sizes!\n");
                }
                userDataSize = newUserSize;
            }

            for (int j = 0; j < VERTEX_MAX_TEXTURE_COORDINATES; ++j)
            {
                int newSize = TexCoordSize((TextureStage_t)j, fmt);
                if ((texCoordSize[j] != newSize) && (newSize != 0))
                {
                    if (texCoordSize[j] != 0)
                    {
                        Warning("Encountered a material with two passes that use different texture coord sizes!\n");
                    }
                    if (texCoordSize[j] < newSize)
                    {
                        texCoordSize[j] = newSize;
                    }
                }
            }
        }

        return gx2::ComputeVertexFormat(flags, VERTEX_MAX_TEXTURE_COORDINATES,
                                        texCoordSize, numBones, userDataSize);
    }

    virtual VertexFormat_t ComputeVertexFormat(int num, StateSnapshot_t* pIds) const override
    {
        VertexFormat_t fmt = ComputeVertexUsage(num, pIds);
        return fmt;
    }

    //--------------------------------------------------------------------------
    // Textures
    //--------------------------------------------------------------------------
    // Report what GX2 can genuinely store. Claiming support for everything
    // makes the VTF loader hand over layouts Latte has no texel format for
    // (the 24-bit ones especially), which surfaces later as corrupt textures
    // rather than as a load-time conversion.
    virtual ImageFormat GetNearestSupportedFormat(ImageFormat fmt,
                                                  bool bFilteringRequired = true) const override
    {
        (void)bFilteringRequired;
        return gx2::NearestSupportedFormat(fmt);
    }

    virtual ImageFormat GetNearestRenderTargetFormat(ImageFormat fmt) const override
    {
        // Render targets additionally cannot be block-compressed.
        if (ImageLoader::IsCompressed(fmt))
        {
            return IMAGE_FORMAT_RGBA8888;
        }
        return gx2::NearestSupportedFormat(fmt);
    }
    virtual bool DoRenderTargetsNeedSeparateDepthBuffer() const override { return false; }

    virtual ShaderAPITextureHandle_t CreateTexture(int width, int height, int depth,
                                                   ImageFormat dstImageFormat, int numMipLevels,
                                                   int numCopies, int flags,
                                                   const char* pDebugName,
                                                   const char* pTextureGroupName) override
    {
        GX2_CHECK_OWNER("CreateTexture");
        // HL2U: a volume texture (the 32x32x32 colour-correction lookups) is
        // stored as a 2D strip, slice under slice, which is the order its bytes
        // arrive in; ss_engine_post_cc*.psh reads it that way.
        if (depth > 1)
        {
            height *= depth;
        }
        (void)numCopies;
        (void)pTextureGroupName;

        EnsureManagers();
        if (!m_pTextureManager)
        {
            return INVALID_SHADERAPI_TEXTURE_HANDLE;
        }

        const bool bCubemap = (flags & TEXTURE_CREATE_CUBEMAP) != 0;

        // HL2U: render targets and depth buffers are their own kind of
        // surface - tiled, and bound through a GX2ColorBuffer/GX2DepthBuffer.
        if (flags & TEXTURE_CREATE_DEPTHBUFFER)
        {
            return CreateDepthTexture(dstImageFormat, width, height, pDebugName, false);
        }
        if ((flags & TEXTURE_CREATE_RENDERTARGET) && !bCubemap)
        {
            const gx2::FormatMapping rt = gx2::MapRenderTargetFormat(dstImageFormat);
            if (!rt.m_bSupported)
            {
                WHBLogPrintf("HL2U: [rt] '%s': no render-target format for '%s' - "
                             "using R8_G8_B8_A8", pDebugName ? pDebugName : "?",
                             gx2::FormatName(dstImageFormat));
            }
            gx2::TextureHandle rtHandle = m_pTextureManager->AllocateRenderTarget(
                (uint32_t)width, (uint32_t)height, (uint32_t)rt.m_Format, rt.m_nCompMap,
                pDebugName);
            if (!rtHandle.IsValid())
            {
                return INVALID_SHADERAPI_TEXTURE_HANDLE;
            }
            m_pTextureManager->SetSourceFormat(rtHandle.m_nID, (int)dstImageFormat);
            if (pDebugName && !V_stricmp(pDebugName, kDRCPanelRTName))
            {
                g_nDRCPanelTexture = rtHandle.m_nID;
                WHBLogPrintf("HL2U: drc: '%s' is handle %u, %ux%u, %u bytes",
                             pDebugName, (unsigned)rtHandle.m_nID,
                             (unsigned)rtHandle.m_pColorBuffer->surface.width,
                             (unsigned)rtHandle.m_pColorBuffer->surface.height,
                             (unsigned)rtHandle.m_pColorBuffer->surface.imageSize);
            }
            return (ShaderAPITextureHandle_t)rtHandle.m_nID;
        }

        const gx2::FormatMapping mapping = gx2::MapImageFormat(dstImageFormat);
        if (!mapping.m_bSupported)
        {
            // GetNearestSupportedFormat should have steered the caller away
            // from this; log rather than silently storing the wrong layout.
            WHBLogPrintf("HL2U: CreateTexture(%s) has no GX2 equivalent for '%s' "
                         "- storing as RGBA8888",
                         pDebugName ? pDebugName : "?", gx2::FormatName(dstImageFormat));
        }

        gx2::TextureHandle handle = m_pTextureManager->AllocateTexture(
            (uint32_t)width, (uint32_t)height, (uint32_t)mapping.m_Format,
            numMipLevels > 0 ? (uint32_t)numMipLevels : 1, mapping.m_nCompMap,
            bCubemap);

        if (!handle.IsValid())
        {
            return INVALID_SHADERAPI_TEXTURE_HANDLE;
        }

        // Remember what Source thinks this texture is. TexLock has to describe
        // the memory to a CPixelWriter in those terms, and the GX2 format it
        // was mapped to does not carry enough to get back here.
        m_pTextureManager->SetSourceFormat(handle.m_nID, (int)dstImageFormat);

        // CMaterialSystem::AllocateStandardTextures names its textures in
        // brackets ("[WHITE_TEXID]", ...); the only other bracketed names are
        // the lightmap pages ("[lightmap N]"), which are left out. Logging
        // them here is how a run shows which route created them, and when.
        if (pDebugName && pDebugName[0] == '[' &&
            V_strncmp(pDebugName, "[lightmap", 9) != 0)
        {
            Msg("HL2U: standard texture %s -> handle %u (%dx%d)\n",
                pDebugName, (unsigned)handle.m_nID, width, height);
        }

        return (ShaderAPITextureHandle_t)handle.m_nID;
    }

    //--------------------------------------------------------------------------
    // The plural form is the one the material system actually uses.
    //
    // CTexture::AllocateShaderAPITextures() calls this and nothing else; the
    // singular CreateTexture() above is only reached by code creating a
    // texture by hand. Left as the generated no-op stub it filled
    // m_pTextureHandles with zeroes, while CTexture went on to set its
    // ALLOCATED flag and return true - so HasBeenAllocated() answered true,
    // CTexture::Bind() took the handles-are-valid branch without warning,
    // and every file texture arrived here as handle 0. The symptom was a
    // sampler bound to nothing, which reads as a broken texture path rather
    // than as an unimplemented method.
    //--------------------------------------------------------------------------
    virtual void CreateTextures(ShaderAPITextureHandle_t* pHandles, int count,
                                int width, int height, int depth,
                                ImageFormat dstImageFormat, int numMipLevels,
                                int numCopies, int flags, const char* pDebugName,
                                const char* pTextureGroupName) override
    {
        if (!pHandles || count <= 0)
        {
            return;
        }

        // Frames of an animated texture are independent images, so each one
        // gets its own surface rather than sharing a single allocation.
        for (int i = 0; i < count; ++i)
        {
            pHandles[i] = CreateTexture(width, height, depth, dstImageFormat,
                                        numMipLevels, numCopies, flags,
                                        pDebugName, pTextureGroupName);
        }
    }

    virtual void DeleteTexture(ShaderAPITextureHandle_t textureHandle) override
    {
        GX2_CHECK_OWNER("DeleteTexture");
        if (m_pTextureManager && textureHandle != INVALID_SHADERAPI_TEXTURE_HANDLE)
        {
            // A render target still bound would leave GX2 drawing into freed
            // memory; fall back to the back buffer first.
            const gx2::TextureHandle* p =
                m_pTextureManager->FindTexture((uint32_t)textureHandle);
            if (p && p->IsRenderTarget() && m_pFramebuffer &&
                ((p->m_pColorBuffer && m_pFramebuffer->CurrentColor() == p->m_pColorBuffer) ||
                 p->m_pDepthBuffer))
            {
                m_pFramebuffer->SetTargets(NULL, m_pFramebuffer->BackBufferDepth());
                m_hColorTarget = (ShaderAPITextureHandle_t)SHADER_RENDERTARGET_BACKBUFFER;
                InvalidateHardwareConstants();
            }
            for (int s = 0; s < MAX_SAMPLERS; ++s)
            {
                if (m_hBoundTexture[s] == textureHandle)
                {
                    m_hBoundTexture[s] = INVALID_SHADERAPI_TEXTURE_HANDLE;
                    m_pLastBoundTexture[s] = NULL;
                }
                else if (p && p->m_pTexture && m_pLastBoundTexture[s] == p->m_pTexture)
                {
                    m_pLastBoundTexture[s] = NULL;
                }
            }
            m_pTextureManager->FreeTextureByID((uint32_t)textureHandle);
        }
    }

    static GX2TexXYFilterMode ToGX2Filter(ShaderTexFilterMode_t mode)
    {
        // Latte's XY filter is point or linear; the mipmap half of Source's
        // mode names selects the *mip* filter, which the sampler cache keys
        // separately. Anisotropic degrades to linear rather than being
        // refused - it is a quality knob, not a correctness one.
        switch (mode)
        {
        case SHADER_TEXFILTERMODE_NEAREST:
        case SHADER_TEXFILTERMODE_NEAREST_MIPMAP_NEAREST:
        case SHADER_TEXFILTERMODE_NEAREST_MIPMAP_LINEAR:
            return GX2_TEX_XY_FILTER_MODE_POINT;
        default:
            return GX2_TEX_XY_FILTER_MODE_LINEAR;
        }
    }

    static bool UsesMips(ShaderTexFilterMode_t mode)
    {
        switch (mode)
        {
        case SHADER_TEXFILTERMODE_NEAREST_MIPMAP_NEAREST:
        case SHADER_TEXFILTERMODE_LINEAR_MIPMAP_NEAREST:
        case SHADER_TEXFILTERMODE_NEAREST_MIPMAP_LINEAR:
        case SHADER_TEXFILTERMODE_LINEAR_MIPMAP_LINEAR:
        case SHADER_TEXFILTERMODE_ANISOTROPIC:
            return true;
        default:
            return false;
        }
    }

    static GX2TexClampMode ToGX2Clamp(ShaderTexWrapMode_t mode)
    {
        switch (mode)
        {
        case SHADER_TEXWRAPMODE_CLAMP:  return GX2_TEX_CLAMP_MODE_CLAMP;
        case SHADER_TEXWRAPMODE_BORDER: return GX2_TEX_CLAMP_MODE_CLAMP_BORDER;
        default:                        return GX2_TEX_CLAMP_MODE_WRAP;
        }
    }

    // Write the accumulated state through to the texture it belongs to.
    void FlushTexState()
    {
        if (m_pTextureManager && m_hModifyTexture != INVALID_SHADERAPI_TEXTURE_HANDLE)
        {
            m_pTextureManager->SetSamplerState((uint32_t)m_hModifyTexture, m_TexState);
        }
    }

    //--------------------------------------------------------------------------
    // Per-texture filter and wrap state.
    //
    // CTexture::SetFilteringAndClampingMode drives these from the VTF's flags
    // once per texture, against whatever ModifyTexture() last selected. Left
    // stubbed, every texture sampled with the cache's default - bilinear and
    // wrapping - so a CLAMPS/CLAMPT texture tiled at its edges and a
    // POINTSAMPLE one came out smoothed.
    //--------------------------------------------------------------------------
    virtual void TexMinFilter(ShaderTexFilterMode_t mode) override
    {
        // Mip filtering is part of the key: sampling a texture that has no mip
        // chain through a mip filter reads a level that was never allocated.
        m_TexState.m_MinFilter = ToGX2Filter(mode);
        m_TexState.m_bMipmapped = UsesMips(mode);
        FlushTexState();
    }

    virtual void TexMagFilter(ShaderTexFilterMode_t mode) override
    {
        // Magnification never involves mips, whatever the mode says.
        m_TexState.m_MagFilter = ToGX2Filter(mode);
        FlushTexState();
    }

    virtual void TexWrap(ShaderTexCoordComponent_t coord,
                         ShaderTexWrapMode_t wrapMode) override
    {
        const GX2TexClampMode clamp = ToGX2Clamp(wrapMode);
        switch (coord)
        {
        case SHADER_TEXCOORD_S: m_TexState.m_ClampU = clamp; break;
        case SHADER_TEXCOORD_T: m_TexState.m_ClampV = clamp; break;
        default: break;  // W: no volume textures on this backend yet.
        }
        FlushTexState();
    }

    // Whether a handle names a live texture. ctexture.cpp asks before
    // reusing one; answering false unconditionally makes it re-create
    // textures that already exist.
    virtual bool IsTexture(ShaderAPITextureHandle_t textureHandle) override
    {
        if (!m_pTextureManager || textureHandle == INVALID_SHADERAPI_TEXTURE_HANDLE)
        {
            return false;
        }
        const gx2::TextureHandle* p =
            m_pTextureManager->FindTexture((uint32_t)textureHandle);
        return p != NULL && p->IsValid();
    }

    virtual void ModifyTexture(ShaderAPITextureHandle_t textureHandle) override
    {
        m_hModifyTexture = textureHandle;

        // Start from what this texture already had, so setting one component
        // does not silently reset the others. A texture with nothing recorded
        // starts from the cache's default.
        if (m_pTextureManager)
        {
            const gx2::SamplerKey_t* pExisting =
                m_pTextureManager->GetSamplerState((uint32_t)textureHandle);
            m_TexState = pExisting ? *pExisting : gx2::DefaultSamplerKey();
        }
    }

    //--------------------------------------------------------------------------
    // The upload path the material system actually uses.
    //
    // CTexture::WriteDataToShaderAPITexture calls this and nothing else, once
    // per frame of the texture, handing over the whole decoded VTF. TexImage2D
    // below is never reached from the material system at all - it was written
    // first, and left this a generated no-op, so every texture allocated by
    // CreateTextures kept the zeroed memory it was given. A texture that
    // samples as black is not obviously an unimplemented method.
    //--------------------------------------------------------------------------
    //--------------------------------------------------------------------------
    // Partial upload into the currently-modified texture.
    //
    // This is the whole of vgui's font path: a glyph page is allocated once
    // and every character is blitted into it as it is rasterised, through
    // CTexture::ReconstructPartialTexture. Left as the generated no-op, the
    // page kept the contents it was allocated with, so text drew as a dot
    // pattern - present, positioned correctly, and unreadable.
    //--------------------------------------------------------------------------
    virtual void TexSubImage2D(int level, int cubeFaceID, int xOffset, int yOffset,
                               int zOffset, int width, int height, ImageFormat srcFormat,
                               int srcStride, bool bSrcIsTiled, void* imageData) override
    {
        GX2_CHECK_OWNER("TexSubImage2D");
        (void)cubeFaceID;
        (void)zOffset;

        // Only mip 0 of an untiled source. Mip levels of a partially-updated
        // texture are not regenerated, which is correct for font pages: they
        // are allocated with a single level.
        if (!m_pTextureManager || level != 0 || bSrcIsTiled || !imageData ||
            width <= 0 || height <= 0 ||
            m_hModifyTexture == INVALID_SHADERAPI_TEXTURE_HANDLE)
        {
            return;
        }

        // Bytes per texel from the source format. A block-compressed format
        // has no per-texel size, and a sub-rect of one would have to be
        // block-aligned - refuse rather than compute a plausible wrong stride.
        if (ImageLoader::IsCompressed(srcFormat))
        {
            static bool s_bLoggedCompressed = false;
            if (!s_bLoggedCompressed)
            {
                s_bLoggedCompressed = true;
                WHBLogPrintf("HL2U: TexSubImage2D refused compressed format %s",
                             gx2::FormatName(srcFormat));
            }
            return;
        }

        const uint32_t nBytesPerTexel = gx2::ImageDataSize(srcFormat, 1, 1);
        if (nBytesPerTexel == 0)
        {
            return;
        }

        // srcStride is the stride of the surface the glyph sits *in*, not of
        // the glyph: vgui hands over a pointer into the page and the page's
        // own row size (1024 for a 256-wide RGBA page). Fall back to a tight
        // row only if a caller leaves it unset.
        const uint32_t nStride = srcStride > 0 ? (uint32_t)srcStride
                                               : (uint32_t)width * nBytesPerTexel;

        // The surface's component selectors were chosen when CTexture
        // allocated it, from *its* format. The bytes arriving here come from
        // the VTF, whose format can differ - a procedural RGBA8888 font page
        // regenerates as BGRA8888. Believing the allocation swaps red and blue.
        m_pTextureManager->SetComponentMap((uint32_t)m_hModifyTexture,
                                           gx2::MapImageFormat(srcFormat).m_nCompMap);

        m_pTextureManager->UploadTextureSubRect((uint32_t)m_hModifyTexture,
                                                (uint32_t)xOffset, (uint32_t)yOffset,
                                                (uint32_t)width, (uint32_t)height,
                                                imageData, nStride, nBytesPerTexel);
    }

    //--------------------------------------------------------------------------
    // Lock a rectangle of a texture for direct CPU writes.
    //
    // This is how lightmap pages are built: cmatlightmaps.cpp locks a page,
    // walks it with a CPixelWriter, and unlocks. It is the only writer that
    // does not hand over a finished buffer, so it is also the only one that
    // needs the surface's real layout described to it.
    //
    // The lock points straight into the GX2 surface rather than into a staging
    // buffer. That is only sound because these surfaces are
    // GX2_TILE_MODE_LINEAR_ALIGNED - a tiled surface has no row stride to give
    // a pixel writer, and this is exactly the reason docs/RENDERER.md section
    // 7.1 says lightmap pages stay linear even once other textures retile.
    //--------------------------------------------------------------------------
    virtual bool TexLock(int level, int cubeFaceID, int xOffset, int yOffset,
                         int width, int height, CPixelWriter& writer) override
    {
        GX2_CHECK_OWNER("TexLock");
        (void)cubeFaceID;

        if (!m_pTextureManager || level != 0 || width <= 0 || height <= 0 ||
            m_hModifyTexture == INVALID_SHADERAPI_TEXTURE_HANDLE)
        {
            return false;
        }

        const gx2::TextureHandle* pHandle =
            m_pTextureManager->FindTexture((uint32_t)m_hModifyTexture);
        if (!pHandle || !pHandle->IsValid() || !pHandle->m_pTexture->surface.image)
        {
            return false;
        }

        const GX2Surface& surf = pHandle->m_pTexture->surface;
        if (pHandle->IsRenderTarget())
        {
            // Tiled: there is no row stride to hand a pixel writer.
            WHBLogPrintf("HL2U: TexLock refused on render target %d",
                         (int)m_hModifyTexture);
            return false;
        }

        const int nSourceFormat =
            m_pTextureManager->GetSourceFormat((uint32_t)m_hModifyTexture);
        if (nSourceFormat < 0)
        {
            return false;
        }
        const ImageFormat fmt = (ImageFormat)nSourceFormat;

        // A block-compressed surface has no per-texel address to hand a pixel
        // writer. Nothing locks one, and quietly handing back a plausible
        // pointer would corrupt the surface rather than fail.
        if (ImageLoader::IsCompressed(fmt))
        {
            WHBLogPrintf("HL2U: TexLock refused on compressed texture %d (%s)",
                         (int)m_hModifyTexture, gx2::FormatName(fmt));
            return false;
        }

        const uint32_t nBytesPerTexel = gx2::ImageDataSize(fmt, 1, 1);
        if (nBytesPerTexel == 0)
        {
            return false;
        }

        if (xOffset < 0 || yOffset < 0 ||
            (uint32_t)(xOffset + width) > surf.width ||
            (uint32_t)(yOffset + height) > surf.height)
        {
            WHBLogPrintf("HL2U: TexLock (%d,%d %dx%d) is outside a %ux%u surface",
                         xOffset, yOffset, width, height, surf.width, surf.height);
            return false;
        }

        // Stride is the surface's padded pitch, not its width. CPixelWriter
        // holds it in an unsigned short, so a pitch beyond 16k texels would
        // silently wrap - worth refusing rather than corrupting.
        const uint32_t nStride = surf.pitch * nBytesPerTexel;
        if (nStride > 0xFFFFu)
        {
            WHBLogPrintf("HL2U: TexLock stride %u exceeds what CPixelWriter can "
                         "address", nStride);
            return false;
        }

        uint8_t* pBase = static_cast<uint8_t*>(surf.image) +
                         (size_t)yOffset * nStride +
                         (size_t)xOffset * nBytesPerTexel;

        // HL2U: the caller writes straight into the image (lightmaps): wait
        // if the previous frame may still be sampling it (gx2_frame.h).
        gx2::PipeGuardWrite(pHandle->m_nGpuUseSerial);

        // The base is already offset to the rectangle, so the caller's
        // Seek( 0, y ) addresses the region rather than the surface.
        writer.SetPixelMemory(fmt, pBase, (int)nStride);

        m_LockedTexture = m_hModifyTexture;
        m_pLockedBase = pBase;
        m_nLockedBytes = (size_t)(height - 1) * nStride +
                         (size_t)width * nBytesPerTexel;
        return true;
    }

    virtual void TexUnlock() override
    {
        if (m_LockedTexture == INVALID_SHADERAPI_TEXTURE_HANDLE || !m_pLockedBase)
        {
            return;
        }

        // The GPU does not see the CPU's cache, and the writes just made went
        // through it. Only the locked span is flushed - a lightmap update
        // touches one small rectangle of a large page every frame.
        gx2::FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_TEXTURE, m_pLockedBase,
                            (uint32_t)m_nLockedBytes);

        m_LockedTexture = INVALID_SHADERAPI_TEXTURE_HANDLE;
        m_pLockedBase = NULL;
        m_nLockedBytes = 0;
    }

    virtual void TexImageFromVTF(IVTFTexture* pVTF, int iVTFFrame) override
    {
        GX2_CHECK_OWNER("TexImageFromVTF");
        if (!pVTF || !m_pTextureManager ||
            m_hModifyTexture == INVALID_SHADERAPI_TEXTURE_HANDLE)
        {
            return;
        }

        // A cubemap arrives as six faces per mip level. The surface was
        // allocated with six slices to hold them, and each has to be written
        // into its own slice.
        int nFaceCount = pVTF->FaceCount();
        if (nFaceCount < 1)
        {
            nFaceCount = 1;
        }
        if (nFaceCount > (int)gx2::MAX_CUBE_FACES)
        {
            nFaceCount = (int)gx2::MAX_CUBE_FACES;
        }

        // Same reasoning as TexSubImage2D: the selectors were chosen from the
        // format CTexture allocated with, and the bytes come from the VTF.
        m_pTextureManager->SetComponentMap((uint32_t)m_hModifyTexture,
                                           gx2::MapImageFormat(pVTF->Format()).m_nCompMap);

        const int nMipCount = pVTF->MipCount();
        m_pTextureManager->BeginBatchUpload();
        for (int iFace = 0; iFace < nFaceCount; ++iFace)
        {
            for (int iMip = 0; iMip < nMipCount; ++iMip)
            {
                // ImageData() indexes by level with 0 as the largest, whatever
                // order the file stored them in. ComputeMipSize is per face,
                // so it does not vary with the face index.
                unsigned char* pBits = pVTF->ImageData(iVTFFrame, iFace, iMip);
                const int nSize = pVTF->ComputeMipSize(iMip);
                if (!pBits || nSize <= 0)
                {
                    continue;
                }

                m_pTextureManager->UploadTextureLevel((uint32_t)m_hModifyTexture,
                                                      (uint32_t)iMip, pBits,
                                                      (uint32_t)nSize,
                                                      (uint32_t)iFace);
            }
        }
        m_pTextureManager->EndBatchUpload();
    }

    virtual void TexImage2D(int level, int cubeFaceID, ImageFormat dstFormat, int zOffset,
                            int width, int height, ImageFormat srcFormat, bool bSrcIsTiled,
                            void* imageData) override
    {
        GX2_CHECK_OWNER("TexImage2D");
        // Only the top mip of the currently-bound texture, and only when the
        // source is already untiled linear data.
        if (!m_pTextureManager || level != 0 || bSrcIsTiled || !imageData ||
            m_hModifyTexture == INVALID_SHADERAPI_TEXTURE_HANDLE)
        {
            return;
        }

        (void)cubeFaceID;
        (void)dstFormat;
        (void)zOffset;

        // Size the read from the *source* format. Assuming 4 bytes per texel
        // reads 8x past the end of a DXT1 buffer.
        const uint32_t nSize = gx2::ImageDataSize(srcFormat, width, height);
        if (nSize == 0)
        {
            WHBLogPrintf("HL2U: TexImage2D got unsized format %s (%dx%d) - skipping upload",
                         gx2::FormatName(srcFormat), width, height);
            return;
        }

        m_pTextureManager->UploadTextureData((uint32_t)m_hModifyTexture, imageData, nSize);
    }

    //--------------------------------------------------------------------------
    // Textures
    //
    // Binding is recorded here and applied in RenderPass, rather than issued
    // immediately. Source binds textures during the shader's dynamic-state
    // pass, before the program is bound; deferring means the sampler that goes
    // with each texture can be chosen once, next to the snapshot that says
    // which sampler units the pass actually enabled.
    //--------------------------------------------------------------------------
    virtual void BindTexture(Sampler_t sampler, ShaderAPITextureHandle_t textureHandle) override
    {
        const int nSampler = (int)sampler;
        if (nSampler < 0 || nSampler >= MAX_SAMPLERS)
        {
            return;
        }
        m_hBoundTexture[nSampler] = textureHandle;

        // First few binds only. Whether this is reached at all, and with what,
        // separates "the material never bound a texture" from "it bound one
        // this backend cannot find".
        static int s_nLogged = 0;
        if (s_nLogged < 8)
        {
            ++s_nLogged;
            const gx2::TextureHandle* pFound =
                (m_pTextureManager && textureHandle != INVALID_SHADERAPI_TEXTURE_HANDLE)
                    ? m_pTextureManager->FindTexture((uint32_t)textureHandle)
                    : NULL;
            WHBLogPrintf("HL2U: [tex] BindTexture(sampler %d, handle %d) -> %s",
                         nSampler, (int)textureHandle,
                         pFound ? (pFound->IsValid() ? "found" : "invalid")
                                : "NOT FOUND");
        }
    }

    //--------------------------------------------------------------------------
    // Fog.
    //
    // Latte has no fixed-function fog - that went with the dx8 era - so this is
    // state, not a switch. The backend records what the render context sets and
    // hands it to the shaders as constants; the blend itself happens in
    // microcode. docs/RENDERER.md section 4.1 flagged this as the one entry in
    // the state table with no GX2 register behind it.
    //
    // HL2 uses MATERIAL_FOG_LINEAR for the world and
    // MATERIAL_FOG_LINEAR_BELOW_FOG_Z for what is under the water, seen from
    // above (RenderPass picks the height-fog programs for it).
    //--------------------------------------------------------------------------
    virtual void SceneFogMode(MaterialFogMode_t fogMode) override
    {
        if (m_FogMode != fogMode)
        {
            m_FogMode = fogMode;
            m_bFogDirty = true;
        }
    }

    virtual void FogMaxDensity(float flMaxDensity) override
    {
        // HL2U: reaches the vertex programs as the fog factor's floor
        // (CommitFog).
        if (m_flFogMaxDensity != flMaxDensity)
        {
            m_flFogMaxDensity = flMaxDensity;
            m_bFogDirty = true;
        }
    }

    virtual MaterialFogMode_t GetSceneFogMode() override
    {
        return m_FogMode;
    }

    virtual MaterialFogMode_t GetCurrentFogType() const override
    {
        return m_FogMode;
    }

    virtual void SceneFogColor3ub(unsigned char r, unsigned char g,
                                  unsigned char b) override
    {
        const float fr = (float)r / 255.0f;
        const float fg = (float)g / 255.0f;
        const float fb = (float)b / 255.0f;
        if (m_flFogColor[0] != fr || m_flFogColor[1] != fg || m_flFogColor[2] != fb)
        {
            m_flFogColor[0] = fr;
            m_flFogColor[1] = fg;
            m_flFogColor[2] = fb;
            m_bFogDirty = true;
        }
    }

    virtual void GetSceneFogColor(unsigned char* rgb) override
    {
        if (!rgb)
        {
            return;
        }
        for (int i = 0; i < 3; ++i)
        {
            rgb[i] = (unsigned char)(m_flFogColor[i] * 255.0f);
        }
    }

    virtual void FogStart(float flStart) override
    {
        if (m_flFogStart != flStart)
        {
            m_flFogStart = flStart;
            m_bFogDirty = true;
        }
    }
    virtual void FogEnd(float flEnd) override
    {
        if (m_flFogEnd != flEnd)
        {
            m_flFogEnd = flEnd;
            m_bFogDirty = true;
        }
    }
    virtual void SetFogZ(float flFogZ) override
    {
        if (m_flFogZ != flFogZ)
        {
            m_flFogZ = flFogZ;
            m_bFogDirty = true;
        }
    }

    virtual void GetFogDistances(float* pStart, float* pEnd, float* pFogZ) override
    {
        if (pStart) *pStart = m_flFogStart;
        if (pEnd)   *pEnd = m_flFogEnd;
        if (pFogZ)  *pFogZ = m_flFogZ;
    }

private:
    //--------------------------------------------------------------------------
    // Hands the fog state to the shaders.
    //
    // The vertex half gets (end, 1/(end-start)) so the microcode can compute
    // a factor with one subtract and one multiply rather than a divide per
    // vertex; the pixel half gets the colour to blend towards.
    //
    // Fog off is expressed as a range that can never be entered rather than as
    // a separate shader: one program that always fogs, with parameters that
    // make the factor come out 1, beats two programs differing by three
    // instructions.
    //--------------------------------------------------------------------------
    //
    // HL2U: passFogMode is the pass's own mode (IShaderShadow::FogMode), as in
    // CShaderAPIDx8::ApplyFogMode: $nofog materials - every sky face - take no
    // fog, additive ones fade to black, the modulating ones to grey or white.
    //
    // The height-fog programs' own constant, pixel C31.
    void CommitHeightFogParams()
    {
        float eye[4];
        GetWorldSpaceCameraPosition(eye);
        const float params[4] =
        {
            eye[2] - m_flFogZ, 1.0f / (m_flFogEnd - m_flFogStart), 0.0f, 0.0f
        };
        SetPixelShaderConstant(31, params, 1, m_bForceConstantUpload);
    }

    void CommitFog(ShaderFogMode_t passFogMode)
    {
        // HL2U: 1 squares the factor in the pixel programs, as Valve's
        // BlendPixelFog does for range fog; height fog stays linear
        // (tools/latte_fog.py). In the height-fog programs 1 means "write the
        // fog to alpha" instead (tools/gen_heightfog_programs.py).
        const float flFogColorW = m_FogMode == MATERIAL_FOG_LINEAR_BELOW_FOG_Z
                                      ? (m_bHeightFogToAlpha ? 1.0f : 0.0f) : 1.0f;
        if (!m_bFogDirty && !m_bForceConstantUpload && passFogMode == m_CommittedPassFogMode &&
            flFogColorW == m_flCommittedFogColorW)
        {
            // The eye is in it, so it changes with the view, not the fog.
            if (m_bHeightFogProgram)
            {
                CommitHeightFogParams();
            }
            return;
        }
        m_CommittedPassFogMode = passFogMode;
        m_flCommittedFogColorW = flFogColorW;
        if (m_bHeightFogProgram)
        {
            CommitHeightFogParams();
        }
        float fogParams[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

        // The world renderer sets LINEAR_BELOW_FOG_Z as well as LINEAR
        // (gl_rsurf.cpp). The programs with a height-fog variant do that
        // properly (tools/gen_heightfog_programs.py); for the others this is
        // the linear part of it, right below the plane and wrong above it.
        if (passFogMode != SHADER_FOGMODE_DISABLED &&
            (m_FogMode == MATERIAL_FOG_LINEAR ||
             m_FogMode == MATERIAL_FOG_LINEAR_BELOW_FOG_Z) &&
            m_flFogEnd > m_flFogStart)
        {
            fogParams[0] = m_flFogEnd;
            fogParams[1] = 1.0f / (m_flFogEnd - m_flFogStart);
            // HL2U: the least the factor may be. Valve's
            // min( maxdensity, fog ) on the other side of the 1 - x.
            fogParams[2] = 1.0f - m_flFogMaxDensity;
        }
        else
        {
            // The factor is 1 for no fog and 0 for fully fogged, so "off"
            // has to saturate it high, not low. Both enormous: (end - d) is
            // huge for any real distance, the slope makes it huger, and the
            // shader clamps it to 1. A zero slope would have produced a
            // factor of 0 - every surface drawn in solid fog colour.
            fogParams[0] = 1.0e9f;
            fogParams[1] = 1.0e9f;
        }

        SetVertexShaderConstant(VERTEX_SHADER_FOG_PARAMS, fogParams, 1,
                                m_bForceConstantUpload);
        float fogColor[4] =
        {
            m_flFogColor[0], m_flFogColor[1], m_flFogColor[2],
            flFogColorW
        };
        switch (passFogMode)
        {
        case SHADER_FOGMODE_BLACK:
            fogColor[0] = fogColor[1] = fogColor[2] = 0.0f;
            break;
        case SHADER_FOGMODE_OO_OVERBRIGHT:
        case SHADER_FOGMODE_GREY:
            fogColor[0] = fogColor[1] = fogColor[2] = 128.0f / 255.0f;
            break;
        case SHADER_FOGMODE_WHITE:
            fogColor[0] = fogColor[1] = fogColor[2] = 1.0f;
            break;
        default:
            break;
        }
        SetPixelShaderConstant(0, fogColor, 1, m_bForceConstantUpload);
    }

public:

    //--------------------------------------------------------------------------
    // The ambient cube: six directional colours that light a model.
    //
    // Straight into the constant file. Source numbers these from
    // VERTEX_SHADER_AMBIENT_LIGHT and the port's shaders read them from the
    // same registers, so there is no translation to do - which is the payoff
    // for Latte's uniform-register mode matching DX9's c0..c255 numbering.
    //--------------------------------------------------------------------------
    virtual void SetAmbientLightCube(Vector4D cube[6]) override
    {
        if (!cube)
        {
            return;
        }
        SetVertexShaderConstant(VERTEX_SHADER_AMBIENT_LIGHT,
                                cube[0].Base(), 6, false);

        // HL2U: kept for SetPixelShaderStateAmbientLightCube, as
        // CShaderAPIDx8 keeps m_DynamicState.m_AmbientLightCube.
        // HL2U (perf): only when it changed; the luminance
        // (GetAmbientLightCubeLuminance, read by Eyes' glint only) is
        // computed when asked for.
        const AliasU32_t* pNew = reinterpret_cast<const AliasU32_t*>(cube[0].Base());
        const AliasU32_t* pOld = reinterpret_cast<const AliasU32_t*>(m_AmbientLightCube[0].Base());
        uint32_t diff = 0;
        for (int i = 0; i < 24; ++i)
        {
            diff |= pNew[i] ^ pOld[i];
        }
        if (diff != 0)
        {
            memcpy(m_AmbientLightCube, cube, sizeof(m_AmbientLightCube));
            m_bAmbientLuminanceDirty = true;
        }
    }

    //--------------------------------------------------------------------------
    // HL2U: the pixel-shader lighting state Valve's bump path reads
    // (vertexlitgeneric_dx9_helper.cpp: SetPixelShaderStateAmbientLightCube( 5 ),
    // CommitPixelShaderLighting( 13 )). Transcribed from CShaderAPIDx8
    // (shaderapidx8.cpp:8857, :11122).
    //--------------------------------------------------------------------------
    virtual void SetPixelShaderStateAmbientLightCube(int pshReg, bool bForceToBlack) override
    {
        Vector4D tempCube[6];
        const float* pCubeBase = m_AmbientLightCube[0].Base();
        if (bForceToBlack)
        {
            for (int i = 0; i < 6; ++i)
            {
                tempCube[i].Init();
            }
            pCubeBase = tempCube[0].Base();
        }
        SetPixelShaderConstant(pshReg, pCubeBase, 6, false);
    }

    virtual void SetLightingOrigin(Vector vLightingOrigin) override
    {
        if (vLightingOrigin.x != m_vLightingOrigin.x || vLightingOrigin.y != m_vLightingOrigin.y ||
            vLightingOrigin.z != m_vLightingOrigin.z)
        {
            m_vLightingOrigin = vLightingOrigin;
            m_bPSLightStateValid = false;
        }
    }

    // Valve's packing, PixelShaderLightInfo cLightInfo[3] with the fourth
    // light spread over the w components (common_vertexlitgeneric_dx9.h).
    // One difference: Valve packs the enabled lights in SortLights order and
    // picks a NUM_LIGHTS combo; this packs slot i into place i, a disabled
    // slot as black, because the Latte bump programs evaluate all four and
    // read light i's attenuation from the vertex shader's light i, which
    // CommitLights uploads unsorted. Black at a far position (not at the
    // origin) so normalize( pos - worldPos ) can never be 0/0.
    virtual void CommitPixelShaderLighting(int pshReg) override
    {
        // HL2U (perf): the six registers only depend on m_Lights and the
        // lighting origin; rebuilt when either changed (SetLight,
        // DisableAllLocalLights, SetLightingOrigin clear the flag), uploaded
        // through SetPixelShaderConstant every time as before.
        if (m_bPSLightStateValid)
        {
            SetPixelShaderConstant(pshReg, m_PSLightState[0].Base(), 6, false);
            return;
        }

        // Offset to create a point light from directional
        const float fFarAway = 10000.0f;

        Vector vPos[MAX_DYNAMIC_LIGHTS];
        Vector vColor[MAX_DYNAMIC_LIGHTS];
        for (int i = 0; i < MAX_DYNAMIC_LIGHTS; ++i)
        {
            const LightDesc_t& light = m_Lights[i];
            if (light.m_Type == MATERIAL_LIGHT_DIRECTIONAL)
            {
                vColor[i] = light.m_Color;
                vPos[i] = m_vLightingOrigin - light.m_Direction * fFarAway;
            }
            else if (light.m_Type == MATERIAL_LIGHT_POINT ||
                     light.m_Type == MATERIAL_LIGHT_SPOT)
            {
                vColor[i] = light.m_Color;
                vPos[i] = light.m_Position;
            }
            else
            {
                vColor[i].Init(0.0f, 0.0f, 0.0f);
                vPos[i].Init(0.0f, 0.0f, 1.0e6f);
            }
        }

        Vector4D* lightState = m_PSLightState;
        lightState[0].Init(vColor[0].x, vColor[0].y, vColor[0].z, vColor[3].x);
        lightState[1].Init(vPos[0].x, vPos[0].y, vPos[0].z, vColor[3].y);
        lightState[2].Init(vColor[1].x, vColor[1].y, vColor[1].z, vColor[3].z);
        lightState[3].Init(vPos[1].x, vPos[1].y, vPos[1].z, vPos[3].x);
        lightState[4].Init(vColor[2].x, vColor[2].y, vColor[2].z, vPos[3].y);
        lightState[5].Init(vPos[2].x, vPos[2].y, vPos[2].z, vPos[3].z);
        m_bPSLightStateValid = true;

        SetPixelShaderConstant(pshReg, lightState[0].Base(), 6, false);
    }

    //--------------------------------------------------------------------------
    // HL2U: the flashlight state, as CShaderAPIDx8 keeps it
    // (shaderapidx8.cpp:4760, :13005-13038). The engine sets it per projected
    // light (CShadowMgr::SetFlashlightRenderState / RenderFlashlights) and the
    // shaders' flashlight snapshots read it back. Shadow-depth textures are not
    // supported here (SupportsShadowDepthTextures is false), so - as Valve does
    // without ps_2_b - the shadows are switched off and no depth texture kept.
    //--------------------------------------------------------------------------
    virtual bool InFlashlightMode() const override
    {
        return ShaderUtil() ? ShaderUtil()->InFlashlightMode() : false;
    }

    virtual void SetFlashlightState(const FlashlightState_t &state,
                                    const VMatrix &worldToTexture) override
    {
        SetFlashlightStateEx(state, worldToTexture, NULL);
    }

    virtual void SetFlashlightStateEx(const FlashlightState_t &state,
                                      const VMatrix &worldToTexture,
                                      ITexture *pFlashlightDepthTexture) override
    {
        m_FlashlightState = state;
        m_FlashlightWorldToTexture = worldToTexture;
        m_pFlashlightDepthTexture = pFlashlightDepthTexture;

        if (!SupportsShadowDepthTextures())
        {
            m_FlashlightState.m_bEnableShadows = false;
            m_pFlashlightDepthTexture = NULL;
        }
    }

    virtual const FlashlightState_t &GetFlashlightState(VMatrix &worldToTexture) const override
    {
        worldToTexture = m_FlashlightWorldToTexture;
        return m_FlashlightState;
    }

    virtual const FlashlightState_t &GetFlashlightStateEx(VMatrix &worldToTexture,
                                                          ITexture **ppFlashlightDepthTexture) const override
    {
        worldToTexture = m_FlashlightWorldToTexture;
        *ppFlashlightDepthTexture = m_pFlashlightDepthTexture;
        return m_FlashlightState;
    }

    // HL2U: the eye in world space, as CShaderAPIDx8::GetWorldSpaceCameraPosition
    // returns it: CacheWorldSpaceCameraPosition's formula, computed on demand
    // instead of cached on every view-matrix change. The stored view matrix is
    // already in D3D's row-vector layout (see MatrixMode), the layout Valve's
    // GetTransform( MATERIAL_VIEW ) hands that formula, so it applies term for
    // term: the translation is row 3, and the eye is minus that row through
    // the transposed rotation. Read by CommitCameraPosition (cEyePos, vertex
    // C2) and by the flashlight pass (PSREG_EYEPOS_SPEC_EXPONENT).
    virtual void GetWorldSpaceCameraPosition(float* pPos) const override
    {
        const VMatrix& view = m_Matrices[MATERIAL_VIEW];
        pPos[0] = -( view[3][0] * view[0][0] +
                     view[3][1] * view[0][1] +
                     view[3][2] * view[0][2] );
        pPos[1] = -( view[3][0] * view[1][0] +
                     view[3][1] * view[1][1] +
                     view[3][2] * view[1][2] );
        pPos[2] = -( view[3][0] * view[2][0] +
                     view[3][1] * view[2][1] +
                     view[3][2] * view[2][2] );

        // Protect against zero, as some pixel shaders will divide by this in
        // CalcWaterFogAlpha() in common_ps_fxc.h (Valve's comment).
        if (fabs(pPos[2]) <= 0.00001f)
        {
            pPos[2] = 0.01f;
        }
    }

    // HL2U: as CShaderAPIDx8::GetAmbientLightCubeLuminance.
    virtual float GetAmbientLightCubeLuminance() override
    {
        if (m_bAmbientLuminanceDirty)
        {
            const Vector4D lum(0.3f, 0.59f, 0.11f, 0.0f);
            float sum = 0.0f;
            for (int i = 0; i < 6; ++i)
            {
                sum += lum.Dot(m_AmbientLightCube[i]);
            }
            m_flAmbientCubeLuminance = sum / 6.0f;
            m_bAmbientLuminanceDirty = false;
        }
        return m_flAmbientCubeLuminance;
    }

    //--------------------------------------------------------------------------
    // Dynamic lights.
    //
    // The ambient cube gives a model its base shading; these are what put a
    // highlight on the side facing the sun, or a lamp. Four of them, as on
    // Valve's DX9 path (r_worldlights 4), and all three kinds - directional,
    // point and spot. Until docs/WORLD.md 9.14.7 only directional lights were
    // honoured and two slots existed, so every correctly chosen indoor light
    // was uploaded as black.
    //
    // Registers and their contents are Valve's: light i occupies
    // VERTEX_SHADER_LIGHTS + 5*i .. +4, packed exactly as
    // CShaderAPIDx8::CommitVertexShaderLighting does (see CommitLights), so the
    // Latte vertexlit shaders evaluate the same cLightInfo layout
    // common_vs_fxc.h's VertexAttenInternal / CosineTermInternal read.
    //--------------------------------------------------------------------------
    virtual int GetMaxLights() const override { return MAX_DYNAMIC_LIGHTS; }

    virtual const LightDesc_t& GetLight(int nLight) const override
    {
        static const LightDesc_t s_Default = LightDesc_t();
        if (nLight < 0 || nLight >= MAX_DYNAMIC_LIGHTS)
        {
            return s_Default;
        }
        return m_Lights[nLight];
    }

    virtual void SetLight(int nLight, const LightDesc_t& desc) override
    {
        if (nLight < 0 || nLight >= MAX_DYNAMIC_LIGHTS)
        {
            return;
        }
        // HL2U (perf): dirty only on a change. The engine sets all four
        // lights per model even when they are what the previous model had.
        // LightDesc_t is 19 four-byte fields, no padding.
        if (memcmp(&m_Lights[nLight], &desc, sizeof(LightDesc_t)) != 0)
        {
            m_Lights[nLight] = desc;
            m_bLightsDirty = true;
            m_bPSLightStateValid = false;
        }
    }

    virtual void DisableAllLocalLights() override
    {
        for (int i = 0; i < MAX_DYNAMIC_LIGHTS; ++i)
        {
            if (m_Lights[i].m_Type != MATERIAL_LIGHT_DISABLE)
            {
                m_Lights[i].m_Type = MATERIAL_LIGHT_DISABLE;
                m_bLightsDirty = true;
                m_bPSLightStateValid = false;
            }
        }
    }

private:
    //--------------------------------------------------------------------------
    // Uploads the light state the shaders read.
    //
    // Transcribed from CShaderAPIDx8::CommitVertexShaderLighting
    // (shaderapidx9/shaderapidx8.cpp:11035) with the LightDesc_t -> D3DLIGHT
    // step of CShaderAPIDx8::SetLight (:8670) folded in. Per light, five
    // registers:
    //
    //   +0  colour.rgb, w = 1 for directional          (cLightInfo.color)
    //   +1  direction,  w = 1 for spot                 (cLightInfo.dir)
    //   +2  position, 1                                (cLightInfo.pos)
    //   +3  exponent, stopdot, stopdot2, 1/(stopdot-stopdot2)  (spotParams)
    //   +4  attenuation 0, 1, 2, 0                     (atten)
    //
    // The two w codes are what VertexAttenInternal lerps on, so one branchless
    // evaluation in the shader serves all three types. Valve's SortLights only
    // orders lights by type for its static-flow-control combos; the Latte
    // shaders evaluate all four unconditionally, so order does not matter.
    //
    // A disabled light is written as a black DIRECTIONAL light rather than
    // skipped - Valve skips it with a loop count, this shader cannot. Black
    // alone is not enough: the shader still evaluates the light, and a
    // position on top of the vertex or a zero attenuation would make the
    // product black * NaN = NaN. So a disabled slot also gets a far position,
    // constant attenuation 1 and Valve's own non-spot spot parameters, and
    // the directional code makes the attenuation exactly 1. A stale light
    // from a previous draw still cannot survive into this one.
    //--------------------------------------------------------------------------
    void CommitLights()
    {
        if (!m_bLightsDirty && !m_bForceConstantUpload)
        {
            return;
        }

        for (int i = 0; i < MAX_DYNAMIC_LIGHTS; ++i)
        {
            const LightDesc_t& desc = m_Lights[i];

            Vector4D lightState[5];
            const bool bOn = (desc.m_Type == MATERIAL_LIGHT_POINT ||
                              desc.m_Type == MATERIAL_LIGHT_SPOT ||
                              desc.m_Type == MATERIAL_LIGHT_DIRECTIONAL);
            if (!bOn)
            {
                lightState[0].Init(0.0f, 0.0f, 0.0f, 1.0f);
                lightState[1].Init(0.0f, 0.0f, -1.0f, 0.0f);
                lightState[2].Init(0.0f, 0.0f, 1.0e6f, 1.0f);
                lightState[3].Init(0.0f, 1.0f, 1.0f, 1.0f);
                lightState[4].Init(1.0f, 0.0f, 0.0f, 0.0f);
            }
            else
            {
                // The first one is the light color (and light type code on DX9)
                float w = (desc.m_Type == MATERIAL_LIGHT_DIRECTIONAL) ? 1.0f : 0.0f;
                lightState[0].Init(desc.m_Color.x, desc.m_Color.y, desc.m_Color.z, w);

                // The next constant holds the light direction (and light type code on DX9)
                w = (desc.m_Type == MATERIAL_LIGHT_SPOT) ? 1.0f : 0.0f;
                lightState[1].Init(desc.m_Direction.x, desc.m_Direction.y,
                                   desc.m_Direction.z, w);

                // The next constant holds the light position
                lightState[2].Init(desc.m_Position.x, desc.m_Position.y,
                                   desc.m_Position.z, 1.0f);

                // The next constant holds exponent, stopdot, stopdot2, 1 / (stopdot - stopdot2)
                if (desc.m_Type == MATERIAL_LIGHT_SPOT)
                {
                    // SetLight's D3DLIGHT clamps first.
                    float flTheta = desc.m_Theta;
                    float flPhi = desc.m_Phi;
                    if (flPhi > M_PI)
                        flPhi = M_PI;

                    // "This piece of crap line of code is because if theta gets
                    // too close to phi, we get no light at all."
                    if (flTheta - flPhi > -1e-3)
                        flTheta = flPhi - 1e-3;

                    const float stopdot = cosf(flTheta * 0.5f);
                    const float stopdot2 = cosf(flPhi * 0.5f);
                    const float oodot = (stopdot > stopdot2) ? 1.0f / (stopdot - stopdot2) : 0.0f;
                    lightState[3].Init(desc.m_Falloff, stopdot, stopdot2, oodot);
                }
                else
                {
                    lightState[3].Init(0, 1, 1, 1);
                }

                // The last constant holds attenuation0, attenuation1, attenuation2
                lightState[4].Init(desc.m_Attenuation0, desc.m_Attenuation1,
                                   desc.m_Attenuation2, 0.0f);
            }

            SetVertexShaderConstant(VERTEX_SHADER_LIGHTS + i * LIGHT_REGISTER_STRIDE,
                                    lightState[0].Base(), 5, m_bForceConstantUpload);
        }
    }

public:

    //--------------------------------------------------------------------------
    // Bone matrices.
    //
    // A bone matrix is object-to-world for one bone, and there is an array of
    // them starting at VERTEX_SHADER_MODEL - which is why the model matrix for
    // an unskinned draw is simply bone zero. Three registers each, and unlike
    // the VMatrix path these arrive as matrix3x4_t, which is already the
    // row-major layout the shader dots against. No transpose.
    //
    // Skinned positions therefore come out in world space, not object space,
    // so a skinned shader multiplies by the view-projection alone rather than
    // by the combined model-view-projection every other shader here uses.
    //--------------------------------------------------------------------------
    // Which combo of the named vertex shader this draw wants. Source sets this
    // per draw, after the snapshot is chosen, which is why it is not part of
    // the snapshot's ShaderKey_t and has to be carried separately.
    virtual void SetVertexShaderIndex(int nIndex) override
    {
        m_nVertexShaderIndex = nIndex;
    }

    virtual void LoadBoneMatrix(int nBoneIndex, const float* pMatrix) override
    {
        if (!pMatrix || nBoneIndex < 0 || nBoneIndex >= MAX_BONE_MATRICES)
        {
            return;
        }
        // One register per row, in three separate arrays - see the note beside
        // VERTEX_SHADER_BONE_ROW0. Three one-register writes rather than one
        // three-register write; the dirty range still ends up covering the
        // whole table in one upload, so this costs nothing at the GX2 call.
        SetVertexShaderConstant(VERTEX_SHADER_BONE_ROW0 + nBoneIndex,
                                pMatrix + 0, 1, false);
        SetVertexShaderConstant(VERTEX_SHADER_BONE_ROW1 + nBoneIndex,
                                pMatrix + 4, 1, false);
        SetVertexShaderConstant(VERTEX_SHADER_BONE_ROW2 + nBoneIndex,
                                pMatrix + 8, 1, false);

        // HL2U: bone 0 is also the model matrix, as in
        // CShaderAPIDx8::LoadBoneMatrix. studiorender draws a strip with no
        // bone weights (SetNumBoneWeights( 0 )) of a multi-bone model after
        // loading only hardware bone 0, and expects the unskinned transform
        // to be that bone.
        if (nBoneIndex == 0)
        {
            VMatrix m;
            m.Init(*(const matrix3x4_t*)pMatrix);
            MatrixTranspose(m, m_Matrices[MATERIAL_MODEL]);
            m_bMatrixIdentity[MATERIAL_MODEL] = IsIdentityBits(m_Matrices[MATERIAL_MODEL]);
            m_bMatrixDirty[MATERIAL_MODEL] = true;
        }
    }

    virtual void SetNumBoneWeights(int nBones) override
    {
        m_nNumBoneWeights = nBones;
    }

    virtual int GetCurrentNumBones() const override
    {
        return m_nNumBoneWeights;
    }

    // The size of the lightmap page currently bound, which is what a shader
    // needs to turn a luxel offset into a texture coordinate. The material
    // system is the only thing that knows it - cmatlightmaps.cpp packs the
    // surfaces into pages and picks the size - so this forwards, exactly as
    // the DX9 backend does.
    //
    // A stub here is not a harmless no-op: it leaves both outputs untouched,
    // so the caller reads whatever was on its stack and scales lightmap
    // coordinates by garbage. The world renderer calls this per batch.
    virtual void GetLightmapDimensions(int* w, int* h) override
    {
        if (!w || !h)
        {
            return;
        }

        if (!ShaderUtil())
        {
            // Before the material system is connected. Not a legal page size,
            // but defined - and a caller dividing by it gets 1, not a fault.
            *w = 1;
            *h = 1;
            return;
        }

        ShaderUtil()->GetLightmapDimensions(w, h);
    }

    //--------------------------------------------------------------------------
    // How much geometry fits in one batch.
    //
    // The world renderer asks before it builds: it takes the smaller of what it
    // has and what fits, fills that much, draws, and goes round again
    // (gl_rsurf.cpp, Shader_DrawChainsStatic and the depth-fill path). The
    // stub answered zero, which is not a degraded picture - it is a batch that
    // can never hold anything, so the loop stops making progress.
    //
    // The answer is the dynamic mesh's per-slice capacity, since that is what a
    // caller may lock at once. Static meshes own their own buffers and are not
    // bounded by it.
    //--------------------------------------------------------------------------
    virtual int GetMaxVerticesToRender(IMaterial* pMaterial) override
    {
        (void)pMaterial;
        gx2::CGX2Mesh* pMesh = m_pDynamicMesh;
        return pMesh ? (int)pMesh->FrameVertexCapacity() : 0;
    }

    virtual int GetMaxIndicesToRender() override
    {
        gx2::CGX2Mesh* pMesh = m_pDynamicMesh;
        return pMesh ? (int)pMesh->FrameIndexCapacity() : 0;
    }

    virtual void GetMaxToRender(IMesh* pMesh, bool bMaxUntilFlush,
                                int* pMaxVerts, int* pMaxIndices) override
    {
        gx2::CGX2Mesh* pDynamic = m_pDynamicMesh;
        if (!pDynamic)
        {
            if (pMaxVerts) { *pMaxVerts = 0; }
            if (pMaxIndices) { *pMaxIndices = 0; }
            return;
        }

        // bMaxUntilFlush asks what is left before the buffer has to wrap, which
        // is a smaller number than the capacity once a frame has drawn into it.
        //
        // HL2U: "nothing left" is answered with the full capacity, as
        // CMeshMgr::GetMaxToRender does - the next lock starts a fresh page
        // (D3D: a DISCARD lock), so that much really can be given.
        const bool bUseRemaining = bMaxUntilFlush && (pMesh == m_pDynamicMesh);
        if (pMaxVerts)
        {
            uint32_t n = bUseRemaining ? pDynamic->RemainingVertices()
                                       : pDynamic->FrameVertexCapacity();
            if (n == 0) { n = pDynamic->FrameVertexCapacity(); }
            *pMaxVerts = (int)n;
        }
        if (pMaxIndices)
        {
            uint32_t n = bUseRemaining ? pDynamic->RemainingIndices()
                                       : pDynamic->FrameIndexCapacity();
            if (n == 0) { n = pDynamic->FrameIndexCapacity(); }
            *pMaxIndices = (int)n;
        }
    }

    virtual void BindStandardTexture(Sampler_t sampler, StandardTextureId_t id) override
    {
        // The standard textures (white, black, grey, the normalisation
        // cubemaps) are procedural and owned by the material system's texture
        // manager, not by this backend, so the request goes back to it and
        // returns as an ordinary BindTexture. Without this, every solid fill
        // in VGUI samples whatever was last bound.
        ShaderUtil()->BindStandardTexture(sampler, id);
    }

    // HL2U: as CShaderAPIBase.
    virtual void GetCurrentColorCorrection(ShaderColorCorrectionInfo_t* pInfo) override
    {
        ShaderUtil()->GetCurrentColorCorrection(pInfo);
    }

private:
    //--------------------------------------------------------------------------
    // Binds the textures and samplers a pass asked for.
    //
    // Driven by the snapshot's enable mask rather than by whatever happens to
    // be recorded: a texture left bound from an earlier material would
    // otherwise be sampled by a pass that never asked for one.
    //--------------------------------------------------------------------------
    //--------------------------------------------------------------------------
    // A 1x1 white texture this backend owns.
    //
    // Separate from the material system's white texture on purpose: this one
    // is the answer to "a sampler was enabled and nothing was bound", which is
    // a state the material system by definition cannot fix.
    //--------------------------------------------------------------------------
    const gx2::TextureHandle* WhiteFallbackTexture()
    {
        if (m_WhiteFallback.IsValid())
        {
            return &m_WhiteFallback;
        }
        if (!m_pTextureManager || m_bWhiteFallbackTried)
        {
            return NULL;
        }
        m_bWhiteFallbackTried = true;

        m_WhiteFallback = m_pTextureManager->AllocateTexture(
            1, 1, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8);
        if (!m_WhiteFallback.IsValid())
        {
            return NULL;
        }

        const uint8_t kWhite[4] = { 255, 255, 255, 255 };
        m_pTextureManager->UploadTextureData(m_WhiteFallback.m_nID, kWhite,
                                             sizeof(kWhite));
        return &m_WhiteFallback;
    }

    void CommitTextures(const gx2::ShadowState_t* pState)
    {
        if (!pState || !m_pTextureManager)
        {
            return;
        }

        // HL2U (perf): a unit whose bound ID and the texture manager's state
        // epoch are what they were at its last resolution re-uses that
        // resolution (texture handle and sampler). The stamping and the
        // redundant-bind checks below run either way.
        const uint32_t nEpoch = m_pTextureManager->StateEpoch();
        const uint32_t nSerial = gx2::PipeSerial();
        uint32_t nMask = pState->m_nSamplerEnableMask;
        for (int nSampler = 0; nMask != 0 && nSampler < MAX_SAMPLERS; ++nSampler, nMask >>= 1)
        {
            if ((nMask & 1) == 0)
            {
                continue;
            }

            const ShaderAPITextureHandle_t hTexture = m_hBoundTexture[nSampler];
            ResolvedUnit_t& cached = m_ResolvedUnit[nSampler];
            if (cached.m_pHandle && cached.m_hTexture == hTexture && cached.m_nEpoch == nEpoch)
            {
                BindResolved(nSampler, cached.m_pHandle, cached.m_pSampler, nSerial);
                continue;
            }

            const gx2::TextureHandle* pHandle =
                (hTexture != INVALID_SHADERAPI_TEXTURE_HANDLE)
                    ? m_pTextureManager->FindTexture((uint32_t)hTexture)
                    : NULL;

            if (pHandle && pHandle->m_pDepthBuffer)
            {
                // A depth-stencil surface is not a texture here (see
                // CreateDepthTexture). Treated as unbound.
                pHandle = NULL;
            }

            if (!pHandle || !pHandle->IsValid())
            {
                // A pass that enabled a sampler but bound nothing to it is a
                // bug somewhere upstream. Leaving the unit alone is the worst
                // possible response: GX2 keeps the last texture bound to it,
                // so the draw silently samples some unrelated image and the
                // result looks like a shading problem rather than a missing
                // bind. Substitute white, which is what an unbound sampler is
                // meant to behave like, and say so once.
                static bool s_bLoggedUnbound = false;
                if (!s_bLoggedUnbound)
                {
                    s_bLoggedUnbound = true;
                    WHBLogPrintf("HL2U: sampler %d enabled with no texture bound "
                                 "- substituting white", nSampler);
                }

                pHandle = WhiteFallbackTexture();
                if (!pHandle)
                {
                    continue;
                }
            }

            // Texture and sampler are independent objects in GX2 - the same
            // texture is sampled wrapped by one material and clamped by
            // another - so the state Source recorded per texture is resolved
            // to a shared sampler object here rather than being stored with
            // the surface. A texture that never had filter or wrap set falls
            // back to the cache's default.
            const gx2::SamplerKey_t* pKey =
                m_pTextureManager->GetSamplerState((uint32_t)pHandle->m_nID);

            // Never ask for a mip filter on a surface with a single level:
            // the texture unit would read a level that was never allocated.
            gx2::SamplerKey_t key = pKey ? *pKey : gx2::DefaultSamplerKey();
            if (pHandle->m_pTexture->surface.mipLevels <= 1)
            {
                key.m_bMipmapped = false;
            }

            const GX2Sampler* pSampler = m_SamplerCache.Get(key);
            if (!pSampler)
            {
                continue;
            }

            // The white fallback is created above when first needed, and
            // that bumps the epoch, so it is read again here.
            cached.m_hTexture = hTexture;
            cached.m_nEpoch = m_pTextureManager->StateEpoch();
            cached.m_pHandle = pHandle;
            cached.m_pSampler = pSampler;
            BindResolved(nSampler, pHandle, pSampler, nSerial);
        }
    }

    void BindResolved(int nSampler, const gx2::TextureHandle* pHandle,
                      const GX2Sampler* pSampler, uint32_t nSerial)
    {
        // HL2U: sampled in this frame (pipelining guard, gx2_frame.h) -
        // also when the bind itself is skipped as redundant.
        pHandle->m_nGpuUseSerial = nSerial;
        if (m_pLastBoundTexture[nSampler] != pHandle->m_pTexture)
        {
            GX2SetPixelTexture(pHandle->m_pTexture, (uint32_t)nSampler);
            m_pLastBoundTexture[nSampler] = pHandle->m_pTexture;
            ++gx2::g_Stats.m_nTexBinds;
        }
        if (m_pLastBoundSampler[nSampler] != pSampler)
        {
            GX2SetPixelSampler(pSampler, (uint32_t)nSampler);
            m_pLastBoundSampler[nSampler] = pSampler;
            ++gx2::g_Stats.m_nTexBinds;
        }
    }

    // HL2U (perf): CommitTextures' last resolution per sampler unit.
    struct ResolvedUnit_t
    {
        ShaderAPITextureHandle_t m_hTexture;
        uint32_t m_nEpoch;
        const gx2::TextureHandle* m_pHandle;    // NULL = nothing cached
        const GX2Sampler* m_pSampler;
    };
    ResolvedUnit_t m_ResolvedUnit[16] = {};

public:

    //--------------------------------------------------------------------------
    // Render targets (HL2U). CShaderAPIDx8::SetRenderTargetEx: the
    // colour handle is the back buffer or a texture created with
    // TEXTURE_CREATE_RENDERTARGET; the depth handle is the back buffer's
    // depth-stencil, a CreateDepthTexture surface, or none.
    //--------------------------------------------------------------------------
    virtual void SetRenderTarget(ShaderAPITextureHandle_t colorTextureHandle,
                                 ShaderAPITextureHandle_t depthTextureHandle) override
    {
        SetRenderTargetEx(0, colorTextureHandle, depthTextureHandle);
    }

    virtual void SetRenderTargetEx(int nRenderTargetID,
                                   ShaderAPITextureHandle_t colorTextureHandle,
                                   ShaderAPITextureHandle_t depthTextureHandle) override
    {
        GX2_CHECK_OWNER("SetRenderTargetEx");
        if (!m_pFramebuffer || !m_pTextureManager)
        {
            return;
        }

        // Render targets 1..3. CMatRenderContext::CommitRenderTargetAndViewport
        // sets every MRT slot each time, the unused ones to the back buffer -
        // which on DX9 means "disable this slot". Nothing in HL2 binds a real
        // second target, so the GX2 side is single-target.
        if (nRenderTargetID != 0)
        {
            if (colorTextureHandle != (ShaderAPITextureHandle_t)SHADER_RENDERTARGET_BACKBUFFER)
            {
                static bool s_bWarned = false;
                if (!s_bWarned)
                {
                    s_bWarned = true;
                    WHBLogPrintf("HL2U: [rt] multiple render targets (slot %d) are not "
                                 "supported - ignored", nRenderTargetID);
                }
            }
            return;
        }

        GX2ColorBuffer* pColor = NULL;
        if (colorTextureHandle != (ShaderAPITextureHandle_t)SHADER_RENDERTARGET_BACKBUFFER)
        {
            const gx2::TextureHandle* pHandle =
                m_pTextureManager->FindTexture((uint32_t)colorTextureHandle);
            if (!pHandle || !pHandle->IsValid() || !pHandle->m_pColorBuffer)
            {
                WHBLogPrintf("HL2U: [rt] SetRenderTarget: handle %d is not a colour "
                             "render target - ignored", (int)colorTextureHandle);
                return;
            }
            pColor = pHandle->m_pColorBuffer;
        }

        GX2DepthBuffer* pDepth = NULL;
        if (depthTextureHandle == (ShaderAPITextureHandle_t)SHADER_RENDERTARGET_DEPTHBUFFER)
        {
            pDepth = m_pFramebuffer->BackBufferDepth();
        }
        else if (depthTextureHandle != (ShaderAPITextureHandle_t)SHADER_RENDERTARGET_NONE)
        {
            const gx2::TextureHandle* pHandle =
                m_pTextureManager->FindTexture((uint32_t)depthTextureHandle);
            if (!pHandle || !pHandle->IsValid() || !pHandle->m_pDepthBuffer)
            {
                WHBLogPrintf("HL2U: [rt] SetRenderTarget: handle %d is not a depth "
                             "target - ignored", (int)depthTextureHandle);
                return;
            }
            pDepth = pHandle->m_pDepthBuffer;
        }

        m_hColorTarget = colorTextureHandle;
        m_pFramebuffer->SetTargets(pColor, pDepth);
        InvalidateHardwareConstants();

        static int s_nLogged = 0;
        if (s_nLogged < 16 && colorTextureHandle !=
                                  (ShaderAPITextureHandle_t)SHADER_RENDERTARGET_BACKBUFFER)
        {
            ++s_nLogged;
            WHBLogPrintf("HL2U: [rt] SetRenderTarget colour %d depth %d", (int)colorTextureHandle,
                         (int)depthTextureHandle);
        }
    }

    virtual ShaderAPITextureHandle_t CreateDepthTexture(ImageFormat renderTargetFormat,
                                                        int width, int height,
                                                        const char* pDebugName,
                                                        bool bTexture) override
    {
        GX2_CHECK_OWNER("CreateDepthTexture");
        (void)renderTargetFormat;
        EnsureManagers();
        if (!m_pTextureManager)
        {
            return INVALID_SHADERAPI_TEXTURE_HANDLE;
        }
        if (bTexture)
        {
            // A depth texture to be sampled (shadow mapping) needs
            // GX2ConvertDepthBufferToTextureSurface into a separate texture;
            // SupportsShadowDepthTextures() is false, so nothing asks.
            WHBLogPrintf("HL2U: [rt] '%s' asked for a sampleable depth texture - "
                         "created as a plain depth-stencil surface",
                         pDebugName ? pDebugName : "?");
        }
        gx2::TextureHandle handle = m_pTextureManager->AllocateDepthTarget(
            (uint32_t)width, (uint32_t)height, pDebugName);
        return handle.IsValid() ? (ShaderAPITextureHandle_t)handle.m_nID
                                : INVALID_SHADERAPI_TEXTURE_HANDLE;
    }

    //--------------------------------------------------------------------------
    // CShaderAPIDx8::CopyRenderTargetToTextureEx: StretchRect from the bound
    // render target into the texture, NULL rectangles meaning whole surfaces,
    // linear filtering. Equal sizes and formats over whole surfaces copy with
    // GX2CopySurface; everything else draws a textured quad.
    //--------------------------------------------------------------------------
    virtual void CopyRenderTargetToTexture(ShaderAPITextureHandle_t textureHandle) override
    {
        CopyRenderTargetToTextureEx(textureHandle, 0, NULL, NULL);
    }

    virtual void CopyRenderTargetToTextureEx(ShaderAPITextureHandle_t textureHandle,
                                             int nRenderTargetID, Rect_t* pSrcRect,
                                             Rect_t* pDstRect) override
    {
        GX2_CHECK_OWNER("CopyRenderTargetToTextureEx");
        if (!m_pFramebuffer || !m_pTextureManager || !m_pFramebuffer->CurrentColor())
        {
            return;
        }
        const gx2::TextureHandle* pDst = m_pTextureManager->FindTexture((uint32_t)textureHandle);
        if (!pDst || !pDst->IsValid() || pDst->m_pDepthBuffer)
        {
            return;
        }
        if (nRenderTargetID != 0)
        {
            static bool s_bWarned = false;
            if (!s_bWarned)
            {
                s_bWarned = true;
                WHBLogPrintf("HL2U: [rt] CopyRenderTargetToTexture from target %d is not "
                             "supported", nRenderTargetID);
            }
            return;
        }

        const GX2Surface& src = m_pFramebuffer->CurrentColor()->surface;
        GX2Surface& dst = pDst->m_pTexture->surface;

        const int sx = pSrcRect ? pSrcRect->x : 0;
        const int sy = pSrcRect ? pSrcRect->y : 0;
        const int sw = pSrcRect ? pSrcRect->width : (int)src.width;
        const int sh = pSrcRect ? pSrcRect->height : (int)src.height;
        const int dx = pDstRect ? pDstRect->x : 0;
        const int dy = pDstRect ? pDstRect->y : 0;
        const int dw = pDstRect ? pDstRect->width : (int)dst.width;
        const int dh = pDstRect ? pDstRect->height : (int)dst.height;

        const bool bWholeToWhole =
            sx == 0 && sy == 0 && sw == (int)src.width && sh == (int)src.height &&
            dx == 0 && dy == 0 && dw == (int)dst.width && dh == (int)dst.height;

        bool bDone = false;
        const char* pszHow = "GX2CopySurface";
        if (bWholeToWhole && src.width == dst.width && src.height == dst.height &&
            src.format == dst.format)
        {
            bDone = m_pFramebuffer->CopySurface(src, dst);
        }
        if (!bDone && pDst->m_pColorBuffer)
        {
            pszHow = "blit";
            bDone = m_pFramebuffer->Blit(src, sx, sy, sw, sh, pDst->m_pColorBuffer,
                                         dx, dy, dw, dh);
            InvalidateHardwareConstants();
        }

        static int s_nLogged = 0;
        if (s_nLogged < 8)
        {
            ++s_nLogged;
            WHBLogPrintf("HL2U: [rt] CopyRenderTargetToTexture %d,%d %dx%d of %ux%u -> "
                         "handle %d %d,%d %dx%d: %s", sx, sy, sw, sh, src.width, src.height,
                         (int)textureHandle, dx, dy, dw, dh,
                         bDone ? pszHow : "FAILED");
        }
    }

    //--------------------------------------------------------------------------
    // The bound target's pixels, for the CPU: the save game thumbnails. A
    // tiled surface cannot be read directly, so it is copied into a linear one
    // first (as platform/wiiu/screenshot_wiiu.cpp does), and the CPU waits for
    // the GPU - a hitch, on a frame that is saving anyway. Whatever cannot be
    // read comes back black, never as uninitialised memory; that includes
    // everything under Cemu, which does not write render targets back to RAM.
    //--------------------------------------------------------------------------
    virtual void ReadPixels(int x, int y, int width, int height, unsigned char* data,
                            ImageFormat dstFormat) override
    {
        GX2_CHECK_OWNER("ReadPixels");
        if (!data || width <= 0 || height <= 0)
        {
            return;
        }
        const int nDstStride = ImageLoader::GetMemRequired(width, 1, 1, dstFormat, false);
        memset(data, 0, (size_t)nDstStride * height);

        const GX2ColorBuffer* pColor = m_pFramebuffer ? m_pFramebuffer->CurrentColor() : NULL;
        if (!pColor || !pColor->surface.image || x < 0 || y < 0 ||
            x + width > (int)pColor->surface.width || y + height > (int)pColor->surface.height ||
            (pColor->surface.format != GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8 &&
             pColor->surface.format != GX2_SURFACE_FORMAT_SRGB_R8_G8_B8_A8))
        {
            return;
        }
        const GX2Surface& src = pColor->surface;

        GX2Surface linear;
        memset(&linear, 0, sizeof(linear));
        linear.dim = GX2_SURFACE_DIM_TEXTURE_2D;
        linear.width = src.width;
        linear.height = src.height;
        linear.depth = 1;
        linear.mipLevels = 1;
        linear.format = src.format;
        linear.aa = GX2_AA_MODE1X;
        linear.use = GX2_SURFACE_USE_TEXTURE;
        linear.tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
        GX2CalcSurfaceSizeAndAlignment(&linear);
        linear.image = memalign(linear.alignment, linear.imageSize);
        if (!linear.image)
        {
            return;
        }
        memset(linear.image, 0, linear.imageSize);
        DCFlushRange(linear.image, linear.imageSize);

        gx2::CGX2Framebuffer::FlushColorForSampling(src);
        GX2CopySurface(&src, 0, 0, &linear, 0, 0);
        GX2DrawDone();
        DCInvalidateRange(linear.image, linear.imageSize);
        m_pFramebuffer->RestoreAfterInternalOp();
        InvalidateHardwareConstants();

        const uint8_t* pSrc = static_cast<const uint8_t*>(linear.image) +
                              ((size_t)y * linear.pitch + x) * 4;
        ImageLoader::ConvertImageFormat(pSrc, IMAGE_FORMAT_RGBA8888, data, dstFormat,
                                        width, height, linear.pitch * 4, nDstStride);
        free(linear.image);
    }

    // The reverse: draw a texture into the bound target.
    virtual void CopyTextureToRenderTargetEx(int nRenderTargetID,
                                             ShaderAPITextureHandle_t textureHandle,
                                             Rect_t* pSrcRect, Rect_t* pDstRect) override
    {
        GX2_CHECK_OWNER("CopyTextureToRenderTargetEx");
        if (!m_pFramebuffer || !m_pTextureManager || nRenderTargetID != 0 ||
            !m_pFramebuffer->CurrentColor())
        {
            return;
        }
        const gx2::TextureHandle* pSrc = m_pTextureManager->FindTexture((uint32_t)textureHandle);
        if (!pSrc || !pSrc->IsValid() || pSrc->m_pDepthBuffer)
        {
            return;
        }
        GX2ColorBuffer* pDst = m_pFramebuffer->CurrentColor();
        const GX2Surface& src = pSrc->m_pTexture->surface;
        m_pFramebuffer->Blit(src,
                             pSrcRect ? pSrcRect->x : 0, pSrcRect ? pSrcRect->y : 0,
                             pSrcRect ? pSrcRect->width : (int)src.width,
                             pSrcRect ? pSrcRect->height : (int)src.height,
                             pDst,
                             pDstRect ? pDstRect->x : 0, pDstRect ? pDstRect->y : 0,
                             pDstRect ? pDstRect->width : (int)pDst->surface.width,
                             pDstRect ? pDstRect->height : (int)pDst->surface.height,
                             pSrc->m_pTexture->compMap);
        InvalidateHardwareConstants();
    }

    virtual void SetFullScreenTextureHandle(ShaderAPITextureHandle_t h) override
    {
        m_hFullScreenTexture = h;
    }

    // Gates real texture uploads: ctexture.cpp skips the download entirely
    // when this is false, so leaving it at the stub default would mean no
    // texture ever reaches the GPU. Upstream (CShaderAPIDx8) it is "device
    // exists and is not lost"; here that is "SetMode() has run", the same
    // condition as IsUsingGraphics(). Before SetMode it used to answer true
    // as well, which made ReloadMaterials believe the device was ready.
    //
    // NOTE: cmaterialsystem.cpp also reads this as its "device ready" signal
    // when picking a thread mode, so returning true makes queued rendering
    // eligible. main.cpp calls AllowThreading(false) to keep the material
    // system single-threaded during bring-up rather than relying on this.
    virtual bool CanDownloadTextures() const override
    {
        const_cast<CWiiUShaderAPI*>(this)->EnsureManagers();
        return IsUsingGraphics() && m_pTextureManager != NULL;
    }

    //--------------------------------------------------------------------------
    // Frame
    //--------------------------------------------------------------------------
    virtual void BeginFrame() override
    {
        InvalidateHardwareConstants();
        if (m_pFramebuffer)
        {
            m_pFramebuffer->BeginFrame();
        }

        // Rotate the dynamic mesh onto the next slice. This is what keeps a
        // frame's geometry alive while the GPU works through it - see
        // CGX2Mesh::BeginFrame.
        if (m_pDynamicMesh)
        {
            m_pDynamicMesh->BeginFrame();
        }
    }

    virtual void EndFrame() override
    {
        if (m_pFramebuffer)
        {
            m_pFramebuffer->EndFrame();
        }
    }

    //--------------------------------------------------------------------------
    // IMaterialSystemHardwareConfig / IHardwareConfigInternal
    //--------------------------------------------------------------------------
    // Latte is broadly a DX9/SM3-class part. Both of these gate real work:
    // GetMaxDXSupportLevel drives which standard textures the texture manager
    // builds (normalization cubemap at >=80, the signed-format ones at >=90),
    // so leaving it at the stub's 0 silently skips them.
    virtual int GetDXSupportLevel() const override { return 90; }
    virtual int GetMaxDXSupportLevel() const override { return 90; }
    virtual bool SupportsPixelShaders_2_b() const override { return false; }
    virtual bool SupportsPixelShaders_2_0() const override { return true; }
    virtual bool SupportsPixelShaders_1_4() const override { return true; }
    virtual bool SupportsVertexShaders_2_0() const override { return true; }
    virtual bool SupportsVertexAndPixelShaders() const override { return true; }
    virtual bool SupportsHardwareLighting() const override { return false; }
    // HL2U: the vertexlit programs evaluate four lights (CommitLights). At
    // the stub's 0 the engine's light cache clamps r_worldlights to 0 and
    // folds every nearby light into the ambient cube instead
    // (lightcache.cpp), which has no falloff with the normal: a prop next to
    // a lamp came out several times overbright on all sides.
    virtual int MaxNumLights() const override { return MAX_DYNAMIC_LIGHTS; }
    virtual bool SupportsSRGB() const override { return false; }
    virtual bool SupportsCubeMaps() const override { return true; }
    virtual bool SupportsNonPow2Textures() const override { return true; }
    virtual bool SupportsShaderModel_3_0() const override { return false; }
    virtual bool SupportsStaticControlFlow() const override { return true; }
    virtual bool SupportsMipmappedCubemaps() const override { return true; }
    virtual bool SupportsCompressedTextures() const override { return true; }
    virtual bool SupportsOverbright() const override { return false; }
    virtual bool SupportsSpheremapping() const override { return false; }
    virtual int MaxTextureWidth() const override { return 8192; }
    virtual int MaxTextureHeight() const override { return 8192; }
    // HL2U: volumes are stored as strips (CreateTexture); the colour-correction
    // lookups are 32 deep. 0 made CTexture shrink them to one texel.
    virtual int MaxTextureDepth() const override { return 32; }
    virtual int MaxTextureAspectRatio() const override { return 8192; }
    virtual int TextureMemorySize() const override { return 512 * 1024 * 1024; }
    virtual int MaxViewports() const override { return 1; }
    virtual bool UseFastClipping() const override { return true; }
    // HL2U: a render target may use the back buffer's larger
    // depth-stencil (MATERIAL_RT_DEPTH_SHARED), as on DX9. Answering false -
    // the old GL restriction, which CMaterialSystem applies to every POSIX
    // build - gives each differently-sized shared target a depth surface of
    // its own: 4 MB for each 1024x1024 target. The scissor and the rectangle
    // clears keep drawing inside both surfaces (gx2_framebuffer.cpp).
    virtual bool SupportsGLMixedSizeTargets() const override { return true; }
    virtual bool HasStencilBuffer() const override { return StencilBufferBits() > 0; }
    virtual bool HasDestAlphaBuffer() const override { return true; }
    virtual bool HasSetDeviceGammaRamp() const override { return false; }
    virtual int GetFrameBufferColorDepth() const override { return 32; }
    virtual int GetSamplerCount() const override { return 16; }
    virtual int GetShadowFilterMode() const override { return 0; }
    virtual const char* GetShaderDLLName() const override { return "shaderapiwiiu"; }
    virtual const char* GetHWSpecificShaderDLLName() const override { return "shaderapiwiiu"; }

    //--------------------------------------------------------------------------
    // IDebugTextureInfo
    //--------------------------------------------------------------------------
    virtual int GetTextureMemoryUsed(TextureMemoryType eTextureMemory) override
    {
        (void)eTextureMemory;
        return 0;
    }

private:
#if HL2U_GPU_DEBUG
    //--------------------------------------------------------------------------
    // "HL2U: gpu-selftest:" - one triangle per program family and texture
    // layout into a 64x64 offscreen target, each waited for, so a single
    // console run says which combinations the GPU cannot finish. Runs once,
    // when the device is created, before the engine draws anything. On by
    // default in diagnostic builds (HL2U_GPU_SELFTEST_DEFAULT); the words
    // "gputest" / "nogputest" in hl2u_map.txt force it on / off.
    //--------------------------------------------------------------------------
    void RunGpuSelfTestOnce()
    {
        static bool s_bRan = false;
        if (s_bRan)
        {
            return;
        }
        s_bRan = true;
        const bool bForce = CommandLine()->FindParm("-hl2u_gputest") != 0;
        const bool bOff = CommandLine()->FindParm("-hl2u_nogputest") != 0;
        if (bOff || (!bForce && !HL2U_GPU_SELFTEST_DEFAULT))
        {
            return;
        }

        const uint32_t kSize = 64;
        const uint32_t kStride = gx2::GX2_VERTEX_STRIDE;

        // Target.
        GX2ColorBuffer target;
        memset(&target, 0, sizeof(target));
        target.surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
        target.surface.width = kSize;
        target.surface.height = kSize;
        target.surface.depth = 1;
        target.surface.mipLevels = 1;
        target.surface.format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
        target.surface.aa = GX2_AA_MODE1X;
        target.surface.use = (GX2SurfaceUse)(GX2_SURFACE_USE_TEXTURE | GX2_SURFACE_USE_COLOR_BUFFER);
        target.surface.tileMode = GX2_TILE_MODE_DEFAULT;
        GX2CalcSurfaceSizeAndAlignment(&target.surface);
        target.surface.image = memalign(target.surface.alignment, target.surface.imageSize);
        target.viewNumSlices = 1;

        // Vertices in the superset layout every cached program fetches from,
        // and indices drawn the way CGX2Mesh draws them.
        uint8_t* pVerts = (uint8_t*)memalign(GX2_VERTEX_BUFFER_ALIGNMENT, 3 * kStride);
        uint16_t* pIndices = (uint16_t*)memalign(GX2_INDEX_BUFFER_ALIGNMENT, 64);
        if (!target.surface.image || !pVerts || !pIndices)
        {
            WHBLogPrintf("HL2U: gpu-selftest: out of memory - skipped");
            free(target.surface.image);
            free(pVerts);
            free(pIndices);
            return;
        }
        memset(target.surface.image, 0, target.surface.imageSize);
        gx2::FlushCPUWrites(GX2_INVALIDATE_MODE_CPU, target.surface.image,
                            target.surface.imageSize);
        GX2InitColorBufferRegs(&target);

        memset(pVerts, 0, 3 * kStride);
        const float pos[3][3] = { { -1.0f, -1.0f, 0.5f }, { 3.0f, -1.0f, 0.5f }, { -1.0f, 3.0f, 0.5f } };
        const float uv[3][2] = { { 0.0f, 1.0f }, { 2.0f, 1.0f }, { 0.0f, -1.0f } };
        for (int i = 0; i < 3; ++i)
        {
            uint8_t* v = pVerts + i * kStride;
            memcpy(v + gx2::VTX_OFFSET_POSITION, pos[i], sizeof(pos[i]));
            const float n[3] = { 0.0f, 0.0f, 1.0f };
            memcpy(v + gx2::VTX_OFFSET_NORMAL, n, sizeof(n));
            memset(v + gx2::VTX_OFFSET_COLOR, 0xFF, 4);
            for (int t = 0; t < 4; ++t)
            {
                memcpy(v + gx2::VTX_OFFSET_TEXCOORD + 8 * t, uv[i], sizeof(uv[i]));
            }
        }
        gx2::FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, pVerts, 3 * kStride);
        pIndices[0] = 0;
        pIndices[1] = 1;
        pIndices[2] = 2;
        gx2::FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, pIndices, 64);

        // Textures: RGBA8 and DXT1, linear and tiled. The tiled DXT1 goes
        // through the texture manager, so it also exercises the staged
        // upload every DXT texture now takes.
        GX2Texture texLinRGBA, texTiledRGBA, texLinBC1;
        MakeSelfTestTexture(texLinRGBA, kSize, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8,
                            GX2_TILE_MODE_LINEAR_ALIGNED, 0xFF);
        MakeSelfTestTexture(texTiledRGBA, kSize, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8,
                            GX2_TILE_MODE_DEFAULT, 0xFF);
        MakeSelfTestTexture(texLinBC1, kSize, GX2_SURFACE_FORMAT_UNORM_BC1,
                            GX2_TILE_MODE_LINEAR_ALIGNED, 0x55);
        gx2::TextureHandle hTiledBC1 = m_pTextureManager->AllocateTexture(
            kSize, kSize, GX2_SURFACE_FORMAT_UNORM_BC1, 1, 0x00010203u, false);
        if (hTiledBC1.IsValid())
        {
            const uint32_t nBytes = (kSize / 4) * (kSize / 4) * 8;
            uint8_t* pBC = (uint8_t*)malloc(nBytes);
            if (pBC)
            {
                memset(pBC, 0x55, nBytes);
                m_pTextureManager->UploadTextureData(hTiledBC1.m_nID, pBC, nBytes);
                free(pBC);
            }
        }
        const GX2Texture* pTiledBC1 = hTiledBC1.IsValid() ? hTiledBC1.m_pTexture : NULL;

        GX2Sampler sampler;
        GX2InitSampler(&sampler, GX2_TEX_CLAMP_MODE_WRAP, GX2_TEX_XY_FILTER_MODE_LINEAR);

        // Uniforms: every vertex register an identity row (so any matrix that
        // starts on a multiple of 4 is the identity), every pixel register 1.
        static float s_VS[256][4];
        static float s_PS[256][4];
        for (int i = 0; i < 256; ++i)
        {
            for (int c = 0; c < 4; ++c)
            {
                s_VS[i][c] = (c == (i & 3)) ? 1.0f : 0.0f;
                s_PS[i][c] = 1.0f;
            }
        }

        // The built-in programs, with attribute tables over the same layout.
        const gx2::ProgramAttrib_t kPosCol[] =
        {
            { "aPosition", 0, gx2::VTX_OFFSET_POSITION, GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
              GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
              GX2_ENDIAN_SWAP_8_IN_32 },
            { "aColour", 0, gx2::VTX_OFFSET_COLOR, GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
              GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
              GX2_ENDIAN_SWAP_NONE },
        };
        const gx2::ProgramAttrib_t kPosUv[] =
        {
            { "aPosition", 0, gx2::VTX_OFFSET_POSITION, GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
              GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
              GX2_ENDIAN_SWAP_8_IN_32 },
            { "aTexCoord", 0, gx2::VTX_OFFSET_TEXCOORD, GX2_ATTRIB_FORMAT_FLOAT_32_32,
              GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
              GX2_ENDIAN_SWAP_8_IN_32 },
        };
        gx2::CGX2Program progPosCol, progTextured;
        const bool bPosCol = gx2::LoadBuiltinProgram(progPosCol, gx2::BUILTIN_SHADER_POS_COL,
                                                     kPosCol, 2);
        const bool bTextured = gx2::LoadBuiltinProgram(progTextured, gx2::BUILTIN_SHADER_TEXTURED,
                                                       kPosUv, 2);

        const uint32_t hSprite = gx2::HashShaderName("wiiu_sprite_vs");
        const uint32_t hTextured = gx2::HashShaderName("wiiu_textured_vs");
        const uint32_t hVertexLit = gx2::HashShaderName("wiiu_vertexlit_vs");
        const uint32_t hLightmapped = gx2::HashShaderName("wiiu_lightmapped_vs");

        // How each case draws. The first block isolates program and texture
        // into a small offscreen target; the second walks towards the first
        // real draw of the engine path (__background: the sprite program,
        // a tiled DXT1, the 1280x720 TV colour buffer, the back buffer's
        // depth-stencil, snapshot 0's registers, a dynamic-mesh page) one
        // condition at a time.
        enum { TARGET_SMALL = 0, TARGET_TV };
        enum { DEPTH_CONTEXT = 0, DEPTH_OWN, DEPTH_ALIAS };
        struct Test_t
        {
            const char* m_pszName;
            const gx2::CGX2Program* m_pProgram;
            const GX2Texture* m_pTexture;
            int m_nTarget;
            int m_nDepth;              // what is bound as the depth buffer
            bool m_bDepthTest;         // test + write, LESS
            bool m_bAliasClearFirst;   // the old start-up sequence: clear the alias, restore context
            bool m_bSnapshot0;         // snapshot 0's registers + the +0.5 viewport
            bool m_bMeshPage;          // a quad from deep inside a 1 MiB page, like a dynamic mesh
        };
        const gx2::CGX2Program* pSprite1 = m_ProgramCache.Resolve(hSprite, 1, 0);
        const Test_t tests[] =
        {
            { "clear only", NULL, NULL, TARGET_SMALL, DEPTH_CONTEXT, false, false, false, false },
            { "debug_pos_col, no texture", bPosCol ? &progPosCol : NULL, NULL, TARGET_SMALL, DEPTH_CONTEXT, false, false, false, false },
            { "debug_textured, RGBA8 linear", bTextured ? &progTextured : NULL, &texLinRGBA, TARGET_SMALL, DEPTH_CONTEXT, false, false, false, false },
            { "debug_textured, RGBA8 tiled", bTextured ? &progTextured : NULL, &texTiledRGBA, TARGET_SMALL, DEPTH_CONTEXT, false, false, false, false },
            { "debug_textured, DXT1 tiled (staged upload)", bTextured ? &progTextured : NULL, pTiledBC1, TARGET_SMALL, DEPTH_CONTEXT, false, false, false, false },
            { "sprite s0, RGBA8 linear", m_ProgramCache.Resolve(hSprite, 0, 0), &texLinRGBA, TARGET_SMALL, DEPTH_CONTEXT, false, false, false, false },
            { "sprite s1, RGBA8 linear", pSprite1, &texLinRGBA, TARGET_SMALL, DEPTH_CONTEXT, false, false, false, false },
            { "sprite s1, DXT1 tiled", pSprite1, pTiledBC1, TARGET_SMALL, DEPTH_CONTEXT, false, false, false, false },
            { "textured_vs s0, RGBA8 linear", m_ProgramCache.Resolve(hTextured, 0, 0), &texLinRGBA, TARGET_SMALL, DEPTH_CONTEXT, false, false, false, false },
            { "lightmapped s0, RGBA8 linear", m_ProgramCache.Resolve(hLightmapped, 0, 0), &texLinRGBA, TARGET_SMALL, DEPTH_CONTEXT, false, false, false, false },
            { "vertexlit s0, RGBA8 linear", m_ProgramCache.Resolve(hVertexLit, 0, 0), &texLinRGBA, TARGET_SMALL, DEPTH_CONTEXT, false, false, false, false },
            { "debug_textured, DXT1 LINEAR (old layout)", bTextured ? &progTextured : NULL, &texLinBC1, TARGET_SMALL, DEPTH_CONTEXT, false, false, false, false },
            { "sprite s1, DXT1 LINEAR (old layout)", pSprite1, &texLinBC1, TARGET_SMALL, DEPTH_CONTEXT, false, false, false, false },
            // Towards the real draw.
            { "sprite s1 DXT1 -> TV colour, WHBGfx depth", pSprite1, pTiledBC1, TARGET_TV, DEPTH_CONTEXT, false, false, false, false },
            { "  + own D24S8 bound, depth off", pSprite1, pTiledBC1, TARGET_TV, DEPTH_OWN, false, false, false, false },
            { "  + own D24S8, depth test+write", pSprite1, pTiledBC1, TARGET_TV, DEPTH_OWN, true, false, false, false },
            { "  + own D24S8, snapshot 0 state", pSprite1, pTiledBC1, TARGET_TV, DEPTH_OWN, false, false, true, false },
            { "  + own D24S8, snapshot 0, mesh page", pSprite1, pTiledBC1, TARGET_TV, DEPTH_OWN, false, false, true, true },
            { "  TV, snapshot 0, mesh page, WHBGfx depth", pSprite1, pTiledBC1, TARGET_TV, DEPTH_CONTEXT, false, false, true, true },
            // The old layout last: the D24S8 laid over WHBGfx's TV depth memory.
            { "OLD alias D24S8 bound, depth off", pSprite1, pTiledBC1, TARGET_TV, DEPTH_ALIAS, false, false, false, false },
            { "OLD alias D24S8, depth test+write", pSprite1, pTiledBC1, TARGET_TV, DEPTH_ALIAS, true, false, false, false },
            { "OLD start-up: clear alias, restore context, snapshot 0, mesh page", pSprite1, pTiledBC1, TARGET_TV, DEPTH_CONTEXT, false, true, true, true },
        };
        const int nTests = (int)(sizeof(tests) / sizeof(tests[0]));

        // The old aliased depth-stencil, rebuilt the way gx2_framebuffer.cpp
        // used to build it, for the last cases only.
        GX2DepthBuffer alias;
        memset(&alias, 0, sizeof(alias));
        const GX2DepthBuffer* pTVDepth = WHBGfxGetTVDepthBuffer();
        if (pTVDepth)
        {
            alias.surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
            alias.surface.width = pTVDepth->surface.width;
            alias.surface.height = pTVDepth->surface.height;
            alias.surface.depth = 1;
            alias.surface.mipLevels = 1;
            alias.surface.format = (GX2SurfaceFormat)gx2::GX2_DEPTH_FORMAT_UNORM_D24_S8;
            alias.surface.aa = GX2_AA_MODE1X;
            alias.surface.use = (GX2SurfaceUse)(GX2_SURFACE_USE_DEPTH_BUFFER | GX2_SURFACE_USE_TEXTURE);
            alias.surface.tileMode = GX2_TILE_MODE_DEFAULT;
            GX2CalcSurfaceSizeAndAlignment(&alias.surface);
            alias.surface.image = pTVDepth->surface.image;
            alias.viewNumSlices = 1;
            alias.depthClear = 1.0f;
            GX2InitDepthBufferRegs(&alias);
        }
        GX2ColorBuffer* pTVColour = WHBGfxGetTVColourBuffer();
        GX2DepthBuffer* pOwnDepth = m_pFramebuffer ? m_pFramebuffer->BackBufferDepth() : NULL;

        // Snapshot 0 of the start-up graphic: UnlitGeneric, $ignorez, $nocull.
        gx2::ShadowState_t snap0;
        {
            gx2::CShadowStateBuilder b;
            b.EnableDepthTest(false);
            b.EnableDepthWrites(false);
            b.EnableCulling(false);
            b.SetVertexShader("wiiu_sprite_vs", 1);
            b.EnableTexture(0, true);
            b.Build(snap0);
        }

        // A dynamic mesh page: the quad sits 64 KiB in, as a later lock would.
        const uint32_t kPageBytes = 1024 * 1024;
        uint8_t* pPage = (uint8_t*)memalign(GX2_VERTEX_BUFFER_ALIGNMENT, kPageBytes);
        uint8_t* pPageVerts = pPage ? pPage + 64 * 1024 : NULL;
        uint16_t* pPageIndices = pPage ? (uint16_t*)(pPage + 512 * 1024 + 96) : NULL;
        if (pPage)
        {
            memset(pPage, 0, kPageBytes);
            const float qpos[4][3] = { { -1.0f, 1.0f, 0.5f }, { 1.0f, 1.0f, 0.5f },
                                       { 1.0f, -1.0f, 0.5f }, { -1.0f, -1.0f, 0.5f } };
            const float quv[4][2] = { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
            for (int i = 0; i < 4; ++i)
            {
                uint8_t* v = pPageVerts + i * kStride;
                memcpy(v + gx2::VTX_OFFSET_POSITION, qpos[i], sizeof(qpos[i]));
                memset(v + gx2::VTX_OFFSET_COLOR, 0xFF, 4);
                memcpy(v + gx2::VTX_OFFSET_TEXCOORD, quv[i], sizeof(quv[i]));
            }
            const uint16_t q[6] = { 0, 1, 2, 0, 2, 3 };
            memcpy(pPageIndices, q, sizeof(q));
            gx2::FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, pPage, kPageBytes);
        }

        WHBLogPrintf("HL2U: gpu-selftest: %d tests, %ux%u target", nTests, kSize, kSize);
        GX2ContextState* pContext = WHBGfxGetTVContextState();
        int nHung = 0;
        bool bStuck = false;
        for (int t = 0; t < nTests; ++t)
        {
            const Test_t& test = tests[t];
            const bool bTV = test.m_nTarget == TARGET_TV;
            if ((t > 0 && !test.m_pProgram) || (bTV && !pTVColour) ||
                (test.m_nDepth == DEPTH_OWN && !pOwnDepth) ||
                ((test.m_nDepth == DEPTH_ALIAS || test.m_bAliasClearFirst) && !pTVDepth) ||
                (test.m_bMeshPage && !pPage))
            {
                WHBLogPrintf("HL2U: gpu-selftest: [%d] %s: missing a resource - skipped", t,
                             test.m_pszName);
                continue;
            }
            // Said before anything is issued: if the CPU itself stops inside
            // GX2, this is the last line.
            WHBLogPrintf("HL2U: gpu-selftest: [%d] %s ...", t, test.m_pszName);

            GX2ColorBuffer* pCB = bTV ? pTVColour : &target;
            const uint32_t w = pCB->surface.width;
            const uint32_t h = pCB->surface.height;
            GX2ClearColor(pCB, 0.0f, 0.0f, 0.0f, 1.0f);
            if (test.m_bAliasClearFirst)
            {
                GX2ClearDepthStencilEx(&alias, 1.0f, 0,
                                       (GX2ClearFlags)(GX2_CLEAR_FLAGS_DEPTH | GX2_CLEAR_FLAGS_STENCIL));
            }
            if (pContext)
            {
                GX2SetContextState(pContext);
                gx2::StateShadowInvalidate();   // HL2U (perf)
            }
            GX2SetColorBuffer(pCB, GX2_RENDER_TARGET_0);
            if (test.m_nDepth == DEPTH_OWN)
            {
                GX2ClearDepthStencilEx(pOwnDepth, 1.0f, 0,
                                       (GX2ClearFlags)(GX2_CLEAR_FLAGS_DEPTH | GX2_CLEAR_FLAGS_STENCIL));
                if (pContext)
                {
                    GX2SetContextState(pContext);
                    gx2::StateShadowInvalidate();   // HL2U (perf)
                }
                GX2SetColorBuffer(pCB, GX2_RENDER_TARGET_0);
                GX2SetDepthBuffer(pOwnDepth);
            }
            else if (test.m_nDepth == DEPTH_ALIAS)
            {
                GX2SetDepthBuffer(&alias);
            }
            const float flOffset = test.m_bSnapshot0 ? 0.5f : 0.0f;
            GX2SetViewport(flOffset, flOffset, (float)w, (float)h, 0.0f, 1.0f);
            GX2SetScissor(0, 0, w, h);

            if (test.m_pProgram)
            {
                if (test.m_bSnapshot0)
                {
                    gx2::StateShadowInvalidate();   // HL2U (perf): raw state between tests
                    snap0.Apply();
                }
                else
                {
                    GX2SetDepthOnlyControl(test.m_bDepthTest ? TRUE : FALSE,
                                           test.m_bDepthTest ? TRUE : FALSE,
                                           GX2_COMPARE_FUNC_LESS);
                    GX2SetColorControl(GX2_LOGIC_OP_COPY, 0x00, FALSE, TRUE);
                    GX2SetTargetChannelMasks(GX2_CHANNEL_MASK_RGBA, (GX2ChannelMask)0,
                                             (GX2ChannelMask)0, (GX2ChannelMask)0,
                                             (GX2ChannelMask)0, (GX2ChannelMask)0,
                                             (GX2ChannelMask)0, (GX2ChannelMask)0);
                    GX2SetAlphaTest(FALSE, GX2_COMPARE_FUNC_ALWAYS, 0.0f);
                    GX2SetCullOnlyControl(GX2_FRONT_FACE_CW, FALSE, FALSE);
                }
                gx2::StateShadowInvalidate();   // HL2U (perf)
                test.m_pProgram->Apply();
                GX2SetVertexUniformReg(0, 256 * 4, &s_VS[0][0]);
                GX2SetPixelUniformReg(0, 256 * 4, &s_PS[0][0]);
                const GX2Texture* pTex = test.m_pTexture ? test.m_pTexture : &texLinRGBA;
                for (uint32_t u = 0; u < 8; ++u)
                {
                    GX2SetPixelTexture(pTex, u);
                    GX2SetPixelSampler(&sampler, u);
                }
                if (test.m_bMeshPage)
                {
                    GX2SetAttribBuffer(0, 4 * kStride, kStride, pPageVerts);
                    GX2DrawIndexedEx(GX2_PRIMITIVE_MODE_TRIANGLES, 6, GX2_INDEX_TYPE_U16,
                                     pPageIndices, 0, 1);
                }
                else
                {
                    GX2SetAttribBuffer(0, 3 * kStride, kStride, pVerts);
                    GX2DrawIndexedEx(GX2_PRIMITIVE_MODE_TRIANGLES, 3, GX2_INDEX_TYPE_U16,
                                     pIndices, 0, 1);
                }
            }

            const OSTime start = OSGetSystemTime();
            if (gx2::GpuWaitRetired(500))
            {
                WHBLogPrintf("HL2U: gpu-selftest: [%d] ok (%u us)", t,
                             (unsigned)OSTicksToMicroseconds(OSGetSystemTime() - start));
                // The UDP log is fire-and-forget broadcast; a burst of lines
                // loses some. A pause between cases keeps every result.
                OSSleepTicks(OSMillisecondsToTicks(3));
                continue;
            }
            ++nHung;
            const bool bRecovered = gx2::GpuWaitRetired(8000);
            WHBLogPrintf("HL2U: gpu-selftest: [%d] HUNG (not retired in 500 ms; %s after %u ms)",
                         t, bRecovered ? "recovered" : "STILL STUCK",
                         (unsigned)OSTicksToMilliseconds(OSGetSystemTime() - start));
            if (!bRecovered)
            {
                WHBLogPrintf("HL2U: gpu-selftest: the GPU did not recover - remaining tests skipped");
                bStuck = true;
                break;
            }
        }
        WHBLogPrintf("HL2U: gpu-selftest: done, %d hung", nHung);
        free(pPage);
        if (!bStuck)
        {
            RunGpuReadbackTests(target);
        }

        if (pContext)
        {
            GX2SetContextState(pContext);
            gx2::StateShadowInvalidate();   // HL2U (perf)
        }
        if (m_pFramebuffer)
        {
            m_pFramebuffer->RestoreAfterInternalOp();
        }
        if (hTiledBC1.IsValid())
        {
            m_pTextureManager->FreeTexture(hTiledBC1);
        }
        free(texLinRGBA.surface.image);
        free(texTiledRGBA.surface.image);
        free(texLinBC1.surface.image);
        free(target.surface.image);
        free(pVerts);
        free(pIndices);
    }

    //--------------------------------------------------------------------------
    // "HL2U: gpu-readback:" - the model paths, checked by colour.
    //
    // Each case draws one full-target triangle into the 64x64 RGBA8 target,
    // waits for it (a colour-buffer flush, then GX2DrawDone), invalidates the
    // CPU's cache over the image and reads pixel (0,0) - offset 0 of the
    // tiled surface - against the colour the inputs are built to give. Every
    // case makes the whole target one colour, so one pixel is a fair sample.
    //
    // What the cases separate (the console showed props white and skinned
    // bodies missing while the world was right; Cemu showed neither):
    //   - the model programs: plain, rigid and weighted vertexlit and the bump
    //     path (vertexlitbump*), against an ambient cube whose six faces
    //     differ, so a constant read through the wrong read port lands on
    //     the wrong colour;
    //   - skinning: each vertex names a different bone of the 53-bone palette,
    //     each bone a different rotation + translation that the vertex was
    //     pre-transformed by the inverse of, every other bone zero. A wrong
    //     bone for any vertex - a bad index, or AR not waterfalled across the
    //     vertices of one vector - changes the colour or uncovers the pixel;
    //   - cube sampling: an RGBA8 cube and a DXT1 cube (stored decoded), six
    //     different faces, through the bump envmap program;
    //   - the tiled DXT staging: DXT5 256x128 with nine levels, DXT1 64x256
    //     and DXT3 128x64 with theirs, each level its own colour (and alpha),
    //     sampled at chosen LODs by scaling the texture coordinates - down to
    //     the 4x2, 2x1 and 1x1 levels.
    //
    // Expected values are computed from the inputs (see each group); the
    // tolerance absorbs 565 expansion and rounding.
    //--------------------------------------------------------------------------
    static uint16_t Rb565(uint32_t r5, uint32_t g6, uint32_t b5)
    {
        return (uint16_t)((r5 << 11) | (g6 << 5) | b5);
    }

    static void RbExpand565(uint16_t c, uint8_t out[3])
    {
        const uint32_t r = c >> 11, g = (c >> 5) & 63, b = c & 31;
        out[0] = (uint8_t)((r << 3) | (r >> 2));
        out[1] = (uint8_t)((g << 2) | (g >> 4));
        out[2] = (uint8_t)((b << 3) | (b >> 2));
    }

    // One 4x4 block of a solid colour (and alpha), in the little-endian
    // layout the material system uploads from a VTF.
    static uint32_t RbBlock(uint32_t format, uint16_t c, uint8_t a, uint8_t* p)
    {
        uint32_t n = 0;
        if (format == GX2_SURFACE_FORMAT_UNORM_BC2)
        {
            const uint8_t a4 = (uint8_t)(a >> 4);
            for (int i = 0; i < 8; ++i)
            {
                p[n++] = (uint8_t)((a4 << 4) | a4);
            }
        }
        else if (format == GX2_SURFACE_FORMAT_UNORM_BC3)
        {
            p[n++] = a;
            p[n++] = a;
            for (int i = 0; i < 6; ++i)
            {
                p[n++] = 0;
            }
        }
        p[n++] = (uint8_t)(c & 0xFF);
        p[n++] = (uint8_t)(c >> 8);
        p[n++] = 0;
        p[n++] = 0;
        for (int i = 0; i < 4; ++i)
        {
            p[n++] = 0;  // every texel index 0: colour 0
        }
        return n;
    }

    // A block-compressed texture through the texture manager (so through the
    // tiled staged upload), every level solid in pColours[l] / pAlphas[l].
    gx2::TextureHandle RbMakeBC(uint32_t w, uint32_t h, uint32_t format, uint32_t nMips,
                                const uint16_t* pColours, const uint8_t* pAlphas)
    {
        gx2::TextureHandle hTex = m_pTextureManager->AllocateTexture(w, h, format, nMips,
                                                                     0x00010203u, false);
        if (!hTex.IsValid())
        {
            return hTex;
        }
        const uint32_t nBlockBytes = (format == GX2_SURFACE_FORMAT_UNORM_BC1) ? 8u : 16u;
        for (uint32_t l = 0; l < nMips; ++l)
        {
            const uint32_t lw = (w >> l) ? (w >> l) : 1u;
            const uint32_t lh = (h >> l) ? (h >> l) : 1u;
            const uint32_t nBlocks = ((lw + 3) / 4) * ((lh + 3) / 4);
            uint8_t* pData = (uint8_t*)malloc(nBlocks * nBlockBytes);
            if (!pData)
            {
                continue;
            }
            for (uint32_t b = 0; b < nBlocks; ++b)
            {
                RbBlock(format, pColours[l], pAlphas[l], pData + b * nBlockBytes);
            }
            m_pTextureManager->UploadTextureLevel(hTex.m_nID, l, pData, nBlocks * nBlockBytes, 0);
            free(pData);
        }
        return hTex;
    }

    static void RbSolidRGBA(GX2Texture& tex, uint32_t nSize, uint8_t r, uint8_t g, uint8_t b,
                            uint8_t a)
    {
        MakeSelfTestTexture(tex, nSize, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8,
                            GX2_TILE_MODE_LINEAR_ALIGNED, 0);
        uint8_t* p = (uint8_t*)tex.surface.image;
        if (!p)
        {
            return;
        }
        for (uint32_t i = 0; i < tex.surface.imageSize / 4; ++i)
        {
            p[4 * i + 0] = r;
            p[4 * i + 1] = g;
            p[4 * i + 2] = b;
            p[4 * i + 3] = a;
        }
        gx2::FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_TEXTURE, p, tex.surface.imageSize);
    }

    // Bones the vertices use: rigid, and two weighted 0.5 / 0.5 per vertex.
    static int RbRigidBone(int i)
    {
        static const int k[3] = { 7, 30, 52 };
        return k[i];
    }

    static int RbWeightedBone(int i, int j)
    {
        static const int k[3][2] = { { 3, 11 }, { 25, 40 }, { 47, 51 } };
        return k[i][j];
    }

    static void RbBoneTranslation(int b, float t[3])
    {
        t[0] = (float)(b % 5) * 0.2f - 0.4f;
        t[1] = (float)((b / 5) % 5) * 0.2f - 0.4f;
        t[2] = 0.0f;
    }

    // s such that R_k s = v, where R_k v = (v[k], v[k+1], v[k+2]) (mod 3).
    static void RbUnrotate(int k, const float v[3], float s[3])
    {
        for (int i = 0; i < 3; ++i)
        {
            s[(i + k) % 3] = v[i];
        }
    }

    // The full-target triangle in the superset layout, for no skinning (0),
    // one bone (1) or two weighted bones (2). Vertex i is stored rotated by
    // the inverse of the cyclic axis permutation R_i and moved by the inverse
    // of its bone translation(s), so the right bones put every vertex - and
    // its normal (0,0,1) and tangent (1,0,0) - where the unskinned case has it.
    static void RbWriteVerts(uint8_t* pVerts, int nSkin, float flUVScale, const float* pDir)
    {
        const uint32_t kStride = gx2::GX2_VERTEX_STRIDE;
        memset(pVerts, 0, 3 * kStride);
        const float pos[3][3] = { { -1.0f, -1.0f, 0.5f }, { 3.0f, -1.0f, 0.5f }, { -1.0f, 3.0f, 0.5f } };
        const float uv[3][2] = { { 0.0f, 1.0f }, { 2.0f, 1.0f }, { 0.0f, -1.0f } };
        for (int i = 0; i < 3; ++i)
        {
            uint8_t* v = pVerts + i * kStride;
            const int k = nSkin ? i : 0;
            float p[3] = { pos[i][0], pos[i][1], pos[i][2] };
            uint8_t bones[4] = { 0, 0, 0, 0 };
            if (nSkin == 1)
            {
                float t[3];
                RbBoneTranslation(RbRigidBone(i), t);
                for (int c = 0; c < 3; ++c)
                {
                    p[c] -= t[c];
                }
                bones[0] = (uint8_t)RbRigidBone(i);
            }
            else if (nSkin == 2)
            {
                float t0[3], t1[3];
                RbBoneTranslation(RbWeightedBone(i, 0), t0);
                RbBoneTranslation(RbWeightedBone(i, 1), t1);
                for (int c = 0; c < 3; ++c)
                {
                    p[c] -= 0.5f * (t0[c] + t1[c]);
                }
                bones[0] = (uint8_t)RbWeightedBone(i, 0);
                bones[1] = (uint8_t)RbWeightedBone(i, 1);
                bones[2] = 0;  // weight 1 - 0.5 - 0.5 = 0, and bone 0 is zero
            }
            const float n[3] = { pDir ? pDir[0] : 0.0f, pDir ? pDir[1] : 0.0f,
                                 pDir ? pDir[2] : 1.0f };
            const float tan[3] = { 1.0f, 0.0f, 0.0f };
            float sp[3], sn[3], st[4];
            RbUnrotate(k, p, sp);
            RbUnrotate(k, n, sn);
            RbUnrotate(k, tan, st);
            st[3] = 1.0f;
            const float w[2] = { 0.5f, 0.5f };
            const float tc[2] = { uv[i][0] * flUVScale, uv[i][1] * flUVScale };
            memcpy(v + gx2::VTX_OFFSET_POSITION, sp, sizeof(sp));
            memcpy(v + gx2::VTX_OFFSET_NORMAL, sn, sizeof(sn));
            memset(v + gx2::VTX_OFFSET_COLOR, 0xFF, 4);
            memcpy(v + gx2::VTX_OFFSET_TEXCOORD, tc, sizeof(tc));
            memcpy(v + gx2::VTX_OFFSET_BONE_INDEX, bones, sizeof(bones));
            memcpy(v + gx2::VTX_OFFSET_BONE_WEIGHT, w, sizeof(w));
            memcpy(v + gx2::VTX_OFFSET_USER_DATA, st, sizeof(st));
        }
        gx2::FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, pVerts, 3 * kStride);
    }

    void RunGpuReadbackTests(GX2ColorBuffer& target)
    {
        const uint32_t kStride = gx2::GX2_VERTEX_STRIDE;
        uint8_t* pVerts = (uint8_t*)memalign(GX2_VERTEX_BUFFER_ALIGNMENT, 3 * kStride);
        uint16_t* pIndices = (uint16_t*)memalign(GX2_INDEX_BUFFER_ALIGNMENT, 64);
        if (!pVerts || !pIndices || !target.surface.image)
        {
            free(pVerts);
            free(pIndices);
            WHBLogPrintf("HL2U: gpu-readback: out of memory - skipped");
            return;
        }
        pIndices[0] = 0;
        pIndices[1] = 1;
        pIndices[2] = 2;
        gx2::FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, pIndices, 64);

        // ---- Vertex constants -------------------------------------------
        // C2 eye (0, 0, 100). C4..C7 and C8..C11 identity (clip w = 1); C16
        // fog (2, 1): factor saturate((2 - w) * 1) = 1, no fog. Ambient cube
        // C21..C26 all different, +Z (C25) = (0.25, 0.5, 1.0). Light 0
        // directional, colour (0.25, 0, 0) along -Z, so N.L = 1 for N = +Z;
        // lights 1..3 black directional. C58..C60 identity rows. Bones: row 0
        // at C64+b, row 1 at C117+b, row 2 at C170+b; the bones the vertices
        // use are R_i + a translation, every other bone zero.
        static float s_VS[256][4];
        memset(s_VS, 0, sizeof(s_VS));
        for (int r = 0; r < 4; ++r)
        {
            s_VS[4 + r][r] = 1.0f;
            s_VS[8 + r][r] = 1.0f;
        }
        s_VS[2][2] = 100.0f;
        s_VS[16][0] = 2.0f;
        s_VS[16][1] = 1.0f;
        const float cube[6][4] = { { 1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f, 0.0f, 1.0f },
                                   { 0.0f, 0.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 0.0f, 1.0f },
                                   { 0.25f, 0.5f, 1.0f, 1.0f }, { 0.0f, 1.0f, 1.0f, 1.0f } };
        memcpy(s_VS[21], cube, sizeof(cube));
        for (int l = 0; l < 4; ++l)
        {
            const int base = 27 + 5 * l;
            s_VS[base + 0][0] = (l == 0) ? 0.25f : 0.0f;  // colour; w = 1 directional
            s_VS[base + 0][3] = 1.0f;
            s_VS[base + 1][2] = -1.0f;                    // direction (0, 0, -1); w = 0 not spot
            s_VS[base + 3][0] = 1.0f;                     // spot: exponent 1, 1/(..) = 1
            s_VS[base + 3][3] = 1.0f;
            s_VS[base + 4][0] = 1.0f;                     // attenuation (1, 0, 0)
        }
        for (int r = 0; r < 3; ++r)
        {
            s_VS[58 + r][r] = 1.0f;
        }
        // dbg_alu / dbg_badslot: (C100.C101, C100.C102, 1/C103.x, exp2(C103.y))
        // = (0.5, 0.25, 0.25, 0.5).
        s_VS[100][0] = 0.5f;
        s_VS[100][1] = 0.25f;
        s_VS[101][0] = 0.5f;
        s_VS[101][1] = 1.0f;
        s_VS[102][1] = 1.0f;
        s_VS[103][0] = 4.0f;
        s_VS[103][1] = -1.0f;
        for (int i = 0; i < 3; ++i)
        {
            const int bones[3] = { RbRigidBone(i), RbWeightedBone(i, 0), RbWeightedBone(i, 1) };
            for (int j = 0; j < 3; ++j)
            {
                const int b = bones[j];
                float t[3];
                RbBoneTranslation(b, t);
                const int rowBase[3] = { 64, 117, 170 };
                for (int r = 0; r < 3; ++r)
                {
                    float* row = s_VS[rowBase[r] + b];
                    row[0] = row[1] = row[2] = 0.0f;
                    row[(r + i) % 3] = 1.0f;   // R_i: out[r] = in[(r + i) % 3]
                    row[3] = t[r];
                }
            }
        }

        // ---- Pixel constants --------------------------------------------
        // C0 fog colour 0; C1 envmap tint (1,1,1), contrast 0; C2.z 0 (no
        // normal-map-alpha mask); C3 saturation (1,1,1); C5..C10 the ambient
        // cube (+Z = C9 = (0.25, 0.5, 1.0)) for the lit set, zero for the
        // envmap set; C13..C18 pixel lights black.
        static float s_PSLit[256][4];
        static float s_PSEnv[256][4];
        memset(s_PSLit, 0, sizeof(s_PSLit));
        for (int c = 0; c < 3; ++c)
        {
            s_PSLit[1][c] = 1.0f;
            s_PSLit[3][c] = 1.0f;
        }
        memcpy(s_PSEnv, s_PSLit, sizeof(s_PSLit));
        memcpy(s_PSLit[5], cube, sizeof(cube));

        // ---- Textures ---------------------------------------------------
        GX2Texture texWhite, texFlatNormal;
        RbSolidRGBA(texWhite, 64, 0xFF, 0xFF, 0xFF, 0xFF);
        RbSolidRGBA(texFlatNormal, 64, 0x80, 0x80, 0xFF, 0xFF);

        // Six faces +X -X +Y -Y +Z -Z, RGBA8 and DXT1.
        const uint8_t faceRGBA[6][4] = { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 },
                                         { 255, 255, 0, 255 }, { 64, 128, 192, 255 }, { 255, 0, 255, 255 } };
        const uint16_t face565[6] = { Rb565(31, 0, 0), Rb565(0, 63, 0), Rb565(0, 0, 31),
                                      Rb565(31, 63, 0), Rb565(0, 63, 31), Rb565(31, 0, 31) };
        gx2::TextureHandle hCubeRGBA = m_pTextureManager->AllocateTexture(
            4, 4, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, 1, 0x00010203u, true);
        gx2::TextureHandle hCubeBC1 = m_pTextureManager->AllocateTexture(
            4, 4, GX2_SURFACE_FORMAT_UNORM_BC1, 1, 0x00010203u, true);
        for (uint32_t f = 0; f < 6; ++f)
        {
            uint8_t rgba[16 * 4];
            for (int i = 0; i < 16; ++i)
            {
                memcpy(rgba + 4 * i, faceRGBA[f], 4);
            }
            if (hCubeRGBA.IsValid())
            {
                m_pTextureManager->UploadTextureLevel(hCubeRGBA.m_nID, 0, rgba, sizeof(rgba), f);
            }
            uint8_t block[8];
            RbBlock(GX2_SURFACE_FORMAT_UNORM_BC1, face565[f], 0xFF, block);
            if (hCubeBC1.IsValid())
            {
                m_pTextureManager->UploadTextureLevel(hCubeBC1.m_nID, 0, block, sizeof(block), f);
            }
        }

        // Level colours: red green blue yellow cyan magenta white grey dark.
        const uint16_t mip565[9] = { Rb565(31, 0, 0), Rb565(0, 63, 0), Rb565(0, 0, 31),
                                     Rb565(31, 63, 0), Rb565(0, 63, 31), Rb565(31, 0, 31),
                                     Rb565(31, 63, 31), Rb565(16, 32, 16), Rb565(8, 16, 8) };
        const uint8_t mipA5[9] = { 255, 230, 200, 170, 140, 110, 80, 50, 20 };
        const uint8_t mipA3[9] = { 0xF0, 0xD0, 0xB0, 0x90, 0x70, 0x50, 0x30, 0x10, 0x00 };
        const uint8_t mipA1[9] = { 255, 255, 255, 255, 255, 255, 255, 255, 255 };
        gx2::TextureHandle hDXT5 = RbMakeBC(256, 128, GX2_SURFACE_FORMAT_UNORM_BC3, 9, mip565, mipA5);
        gx2::TextureHandle hDXT1 = RbMakeBC(64, 256, GX2_SURFACE_FORMAT_UNORM_BC1, 9, mip565, mipA1);
        gx2::TextureHandle hDXT3 = RbMakeBC(128, 64, GX2_SURFACE_FORMAT_UNORM_BC2, 8, mip565, mipA3);

        // Point mips with GX2InitSampler's own LOD range. The first hardware
        // run also called GX2InitSamplerLOD(0, 16, 0) here and every LOD > 0
        // came back as level 0: 16.0 does not fit MAX_LOD's unsigned 4.6
        // fixed point (max 15.98; 16.0 is 1024 and wraps to 0), so the
        // sampler was clamped to level 0. That sampler stays as a control
        // (SAMP_LOD16), beside the engine's own (gx2_sampler.cpp: no LOD
        // call, linear mips).
        GX2Sampler sampler;
        GX2InitSampler(&sampler, GX2_TEX_CLAMP_MODE_WRAP, GX2_TEX_XY_FILTER_MODE_POINT);
        GX2InitSamplerZMFilter(&sampler, GX2_TEX_Z_FILTER_MODE_POINT, GX2_TEX_MIP_FILTER_MODE_POINT);
        GX2Sampler samplerLod16 = sampler;
        GX2InitSamplerLOD(&samplerLod16, 0.0f, 16.0f, 0.0f);
        GX2Sampler samplerEngine;
        GX2InitSampler(&samplerEngine, GX2_TEX_CLAMP_MODE_WRAP, GX2_TEX_XY_FILTER_MODE_POINT);
        GX2InitSamplerZMFilter(&samplerEngine, GX2_TEX_Z_FILTER_MODE_NONE,
                               GX2_TEX_MIP_FILTER_MODE_LINEAR);

        // ---- Programs ---------------------------------------------------
        const gx2::ProgramAttrib_t kPosUv[] =
        {
            { "aPosition", 0, gx2::VTX_OFFSET_POSITION, GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
              GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
              GX2_ENDIAN_SWAP_8_IN_32 },
            { "aTexCoord", 0, gx2::VTX_OFFSET_TEXCOORD, GX2_ATTRIB_FORMAT_FLOAT_32_32,
              GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
              GX2_ENDIAN_SWAP_8_IN_32 },
        };
        gx2::CGX2Program progTextured;
        const bool bTextured = gx2::LoadBuiltinProgram(progTextured, gx2::BUILTIN_SHADER_TEXTURED,
                                                       kPosUv, 2);
        const gx2::CGX2Program* pTextured = bTextured ? &progTextured : NULL;
        const uint32_t hVL = gx2::HashShaderName("wiiu_vertexlit_vs");

        // Probes: position straight to clip space, attribute 1 (the vertex
        // "normal" slot, three floats) passed through as PARAM0.
        const gx2::ProgramAttrib_t kPosDir[] =
        {
            { "aPosition", 0, gx2::VTX_OFFSET_POSITION, GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
              GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
              GX2_ENDIAN_SWAP_8_IN_32 },
            { "aColour", 0, gx2::VTX_OFFSET_NORMAL, GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
              GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
              GX2_ENDIAN_SWAP_8_IN_32 },
        };
        gx2::CGX2Program progAlu, progBadSlot, progCube;
        const gx2::CGX2Program* pAlu =
            (g_DbgAluShaderSize && progAlu.Load(g_DbgAluShader, g_DbgAluShaderSize, kPosDir, 2))
                ? &progAlu : NULL;
        const gx2::CGX2Program* pBadSlot =
            (g_DbgBadSlotShaderSize &&
             progBadSlot.Load(g_DbgBadSlotShader, g_DbgBadSlotShaderSize, kPosDir, 2))
                ? &progBadSlot : NULL;
        const gx2::CGX2Program* pCube =
            (g_DbgCubeShaderSize && progCube.Load(g_DbgCubeShader, g_DbgCubeShaderSize, kPosDir, 2))
                ? &progCube : NULL;

        // Families, for naming what a miss looks like.
        enum { FAM_NONE = 0, FAM_DXT5, FAM_DXT1, FAM_DXT3, FAM_CUBE_RGBA, FAM_CUBE_BC1 };
        enum { PS_LIT = 0, PS_ENV };
        enum { SAMP_POINT = 0, SAMP_LOD16, SAMP_ENGINE };
        struct Case_t
        {
            const char* m_pszName;
            const gx2::CGX2Program* m_pProgram;
            int m_nSkin;
            float m_flUVScale;
            const GX2Texture* m_pTex[4];   // units 0..3; NULL = white
            int m_nPS;
            uint8_t m_Expect[4];
            int m_nFamily;
            int m_nSampler;
            float m_Dir[3];                // the vertex normal; all 0 = (0, 0, 1)
        };
        const GX2Texture* pCubeRGBA = hCubeRGBA.IsValid() ? hCubeRGBA.m_pTexture : NULL;
        const GX2Texture* pCubeBC1 = hCubeBC1.IsValid() ? hCubeBC1.m_pTexture : NULL;
        const GX2Texture* pDXT5 = hDXT5.IsValid() ? hDXT5.m_pTexture : NULL;
        const GX2Texture* pDXT1 = hDXT1.IsValid() ? hDXT1.m_pTexture : NULL;
        const GX2Texture* pDXT3 = hDXT3.IsValid() ? hDXT3.m_pTexture : NULL;

        uint8_t m5[9][4], m1[9][4], m3[9][4];
        for (int l = 0; l < 9; ++l)
        {
            RbExpand565(mip565[l], m5[l]);
            memcpy(m1[l], m5[l], 3);
            memcpy(m3[l], m5[l], 3);
            m5[l][3] = mipA5[l];
            m1[l][3] = 255;
            m3[l][3] = (uint8_t)((mipA3[l] >> 4) * 17);
        }
        uint8_t cyan[3];
        RbExpand565(face565[4], cyan);

        // Model expectations. Plain: C25 + light 0 = (0.5, 0.5, 1.0), to the
        // 1/2.2 power (0.730, 0.730, 1.0) -> (186, 186, 255), times the white
        // base and vertex colour; alpha 255. Bump: the flat normal map leaves
        // N = +Z; PS cube C9 (0.25, 0.5, 1.0) and black pixel lights ->
        // (0.533, 0.730, 1.0) -> (136, 186, 255). Envmap: black PS cube, so
        // base * diffuse = 0 and the result is the reflection of the eye at
        // (0, 0, 100) about N = +Z: the +Z face.
        //
        // Texture LOD = log2(scale * max(w, h) / 64): the triangle's
        // coordinates span 2 over 128 pixels at scale 1.
#define RB_RGBA(a) { (a)[0], (a)[1], (a)[2], (a)[3] }
        const Case_t cases[] =
        {
            { "vertexlit s0 (static prop)", m_ProgramCache.Resolve(hVL, 0, 0), 0, 1.0f,
              { NULL, NULL, NULL, NULL }, PS_LIT, { 186, 186, 255, 255 }, FAM_NONE },
            { "vertexlit skinned, 53-bone palette", m_ProgramCache.Resolve(hVL, 0, 1), 1, 1.0f,
              { NULL, NULL, NULL, NULL }, PS_LIT, { 186, 186, 255, 255 }, FAM_NONE },
            { "vertexlit weighted, 2 bones/vertex", m_ProgramCache.Resolve(hVL, 0, 2), 2, 1.0f,
              { NULL, NULL, NULL, NULL }, PS_LIT, { 186, 186, 255, 255 }, FAM_NONE },
            { "vertexlitbump s2 (tangent userdata)", m_ProgramCache.Resolve(hVL, 2, 0), 0, 1.0f,
              { NULL, NULL, NULL, &texFlatNormal }, PS_LIT, { 136, 186, 255, 255 }, FAM_NONE },
            { "vertexlitbump skinned", m_ProgramCache.Resolve(hVL, 2, 1), 1, 1.0f,
              { NULL, NULL, NULL, &texFlatNormal }, PS_LIT, { 136, 186, 255, 255 }, FAM_NONE },
            { "vertexlitbump weighted", m_ProgramCache.Resolve(hVL, 2, 2), 2, 1.0f,
              { NULL, NULL, NULL, &texFlatNormal }, PS_LIT, { 136, 186, 255, 255 }, FAM_NONE },
            { "bump envmap, RGBA8 cube (+Z face)", m_ProgramCache.Resolve(hVL, 3, 0), 0, 1.0f,
              { NULL, pCubeRGBA, NULL, &texFlatNormal }, PS_ENV, { 64, 128, 192, 255 }, FAM_CUBE_RGBA },
            { "bump envmap, DXT1 cube decoded (+Z face)", m_ProgramCache.Resolve(hVL, 3, 0), 0, 1.0f,
              { NULL, pCubeBC1, NULL, &texFlatNormal }, PS_ENV, { cyan[0], cyan[1], cyan[2], 255 }, FAM_CUBE_BC1 },
            { "bump envmap skinned, RGBA8 cube (+Z face)", m_ProgramCache.Resolve(hVL, 3, 1), 1, 1.0f,
              { NULL, pCubeRGBA, NULL, &texFlatNormal }, PS_ENV, { 64, 128, 192, 255 }, FAM_CUBE_RGBA },
            { "DXT5 256x128 tiled, LOD 0", pTextured, 0, 0.25f, { pDXT5 }, PS_LIT, RB_RGBA(m5[0]), FAM_DXT5 },
            { "DXT5 256x128 tiled, LOD 2 (64x32)", pTextured, 0, 1.0f, { pDXT5 }, PS_LIT, RB_RGBA(m5[2]), FAM_DXT5 },
            { "DXT5 256x128 tiled, LOD 4 (16x8)", pTextured, 0, 4.0f, { pDXT5 }, PS_LIT, RB_RGBA(m5[4]), FAM_DXT5 },
            { "DXT5 256x128 tiled, LOD 6 (4x2)", pTextured, 0, 16.0f, { pDXT5 }, PS_LIT, RB_RGBA(m5[6]), FAM_DXT5 },
            { "DXT5 256x128 tiled, LOD 7 (2x1)", pTextured, 0, 32.0f, { pDXT5 }, PS_LIT, RB_RGBA(m5[7]), FAM_DXT5 },
            { "DXT5 256x128 tiled, LOD 8 (1x1)", pTextured, 0, 64.0f, { pDXT5 }, PS_LIT, RB_RGBA(m5[8]), FAM_DXT5 },
            { "DXT1 64x256 tiled, LOD 0", pTextured, 0, 0.25f, { pDXT1 }, PS_LIT, RB_RGBA(m1[0]), FAM_DXT1 },
            { "DXT1 64x256 tiled, LOD 3 (8x32)", pTextured, 0, 2.0f, { pDXT1 }, PS_LIT, RB_RGBA(m1[3]), FAM_DXT1 },
            { "DXT1 64x256 tiled, LOD 6 (1x4)", pTextured, 0, 16.0f, { pDXT1 }, PS_LIT, RB_RGBA(m1[6]), FAM_DXT1 },
            { "DXT3 128x64 tiled, LOD 0", pTextured, 0, 0.5f, { pDXT3 }, PS_LIT, RB_RGBA(m3[0]), FAM_DXT3 },
            { "DXT3 128x64 tiled, LOD 5 (4x2)", pTextured, 0, 16.0f, { pDXT3 }, PS_LIT, RB_RGBA(m3[5]), FAM_DXT3 },
            { "DXT3 128x64 tiled, LOD 7 (1x1)", pTextured, 0, 64.0f, { pDXT3 }, PS_LIT, RB_RGBA(m3[7]), FAM_DXT3 },
            // Mips through the engine's sampler (linear mips, no LOD call),
            // and the 16.0 clamp as a control: level 0 there means MAX_LOD
            // wrapped, as suspected.
            { "DXT5 LOD 4, engine sampler (linear mips)", pTextured, 0, 4.0f, { pDXT5 }, PS_LIT, RB_RGBA(m5[4]), FAM_DXT5, SAMP_ENGINE },
            { "DXT1 LOD 6, engine sampler (linear mips)", pTextured, 0, 16.0f, { pDXT1 }, PS_LIT, RB_RGBA(m1[6]), FAM_DXT1, SAMP_ENGINE },
            { "CONTROL DXT5 LOD 4, MAX_LOD 16.0 (level 0 = wraps)", pTextured, 0, 4.0f, { pDXT5 }, PS_LIT, RB_RGBA(m5[0]), FAM_DXT5, SAMP_LOD16 },
            // The ALU slot rule on its own: DOT4 into .x and .y, RECIP, EXP.
            { "dbg_alu: DOT4 in own slots, RECIP, EXP", pAlu, 0, 1.0f, { NULL }, PS_LIT, { 128, 64, 64, 128 }, FAM_NONE },
            { "CONTROL dbg_badslot: old 'x: DOT4 R.y' encoding (FAIL = slot rule real)", pBadSlot, 0, 1.0f, { NULL }, PS_LIT, { 128, 64, 64, 128 }, FAM_NONE },
            // The cube unit on its own: each axis direction, GX2 face order.
            { "cube RGBA8 along +X (face 0)", pCube, 0, 1.0f, { pCubeRGBA }, PS_LIT, RB_RGBA(faceRGBA[0]), FAM_CUBE_RGBA, SAMP_POINT, { 1.0f, 0.0f, 0.0f } },
            { "cube RGBA8 along -X (face 1)", pCube, 0, 1.0f, { pCubeRGBA }, PS_LIT, RB_RGBA(faceRGBA[1]), FAM_CUBE_RGBA, SAMP_POINT, { -1.0f, 0.0f, 0.0f } },
            { "cube RGBA8 along +Y (face 2)", pCube, 0, 1.0f, { pCubeRGBA }, PS_LIT, RB_RGBA(faceRGBA[2]), FAM_CUBE_RGBA, SAMP_POINT, { 0.0f, 1.0f, 0.0f } },
            { "cube RGBA8 along -Y (face 3)", pCube, 0, 1.0f, { pCubeRGBA }, PS_LIT, RB_RGBA(faceRGBA[3]), FAM_CUBE_RGBA, SAMP_POINT, { 0.0f, -1.0f, 0.0f } },
            { "cube RGBA8 along +Z (face 4)", pCube, 0, 1.0f, { pCubeRGBA }, PS_LIT, RB_RGBA(faceRGBA[4]), FAM_CUBE_RGBA, SAMP_POINT, { 0.0f, 0.0f, 1.0f } },
            { "cube RGBA8 along -Z (face 5)", pCube, 0, 1.0f, { pCubeRGBA }, PS_LIT, RB_RGBA(faceRGBA[5]), FAM_CUBE_RGBA, SAMP_POINT, { 0.0f, 0.0f, -1.0f } },
            { "cube DXT1 decoded along -Y (face 3)", pCube, 0, 1.0f, { pCubeBC1 }, PS_LIT, { 255, 255, 0, 255 }, FAM_CUBE_BC1, SAMP_POINT, { 0.0f, -1.0f, 0.0f } },
        };
#undef RB_RGBA
        const int nCases = (int)(sizeof(cases) / sizeof(cases[0]));
        const int kTolerance = 3;

        WHBLogPrintf("HL2U: gpu-readback: %d cases, pixel (0,0) of a 64x64 RGBA8 target", nCases);
        OSSleepTicks(OSMillisecondsToTicks(3));
        GX2ContextState* pContext = WHBGfxGetTVContextState();
        int nPass = 0, nRun = 0;
        for (int c = 0; c < nCases; ++c)
        {
            const Case_t& tc = cases[c];
            const bool bMissing = !tc.m_pProgram ||
                (tc.m_nFamily == FAM_DXT5 && !pDXT5) || (tc.m_nFamily == FAM_DXT1 && !pDXT1) ||
                (tc.m_nFamily == FAM_DXT3 && !pDXT3) ||
                (tc.m_nFamily == FAM_CUBE_RGBA && !pCubeRGBA) ||
                (tc.m_nFamily == FAM_CUBE_BC1 && !pCubeBC1);
            if (bMissing)
            {
                WHBLogPrintf("HL2U: gpu-readback: [%d] %s: missing a resource - skipped", c,
                             tc.m_pszName);
                continue;
            }
            const bool bDir = tc.m_Dir[0] != 0.0f || tc.m_Dir[1] != 0.0f || tc.m_Dir[2] != 0.0f;
            RbWriteVerts(pVerts, tc.m_nSkin, tc.m_flUVScale, bDir ? tc.m_Dir : NULL);

            GX2ClearColor(&target, 0.0f, 0.0f, 0.0f, 1.0f);
            if (pContext)
            {
                GX2SetContextState(pContext);
                gx2::StateShadowInvalidate();   // HL2U (perf)
            }
            GX2SetColorBuffer(&target, GX2_RENDER_TARGET_0);
            GX2SetViewport(0.0f, 0.0f, (float)target.surface.width, (float)target.surface.height,
                           0.0f, 1.0f);
            GX2SetScissor(0, 0, target.surface.width, target.surface.height);
            GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
            GX2SetColorControl(GX2_LOGIC_OP_COPY, 0x00, FALSE, TRUE);
            GX2SetTargetChannelMasks(GX2_CHANNEL_MASK_RGBA, (GX2ChannelMask)0, (GX2ChannelMask)0,
                                     (GX2ChannelMask)0, (GX2ChannelMask)0, (GX2ChannelMask)0,
                                     (GX2ChannelMask)0, (GX2ChannelMask)0);
            GX2SetAlphaTest(FALSE, GX2_COMPARE_FUNC_ALWAYS, 0.0f);
            GX2SetCullOnlyControl(GX2_FRONT_FACE_CW, FALSE, FALSE);
            gx2::StateShadowInvalidate();   // HL2U (perf)
            tc.m_pProgram->Apply();
            GX2SetVertexUniformReg(0, 256 * 4, &s_VS[0][0]);
            GX2SetPixelUniformReg(0, 256 * 4, tc.m_nPS == PS_ENV ? &s_PSEnv[0][0] : &s_PSLit[0][0]);
            for (uint32_t u = 0; u < 8; ++u)
            {
                const GX2Texture* pTex = (u < 4 && tc.m_pTex[u]) ? tc.m_pTex[u] : &texWhite;
                GX2SetPixelTexture(pTex, u);
                GX2SetPixelSampler(tc.m_nSampler == SAMP_LOD16 ? &samplerLod16
                                   : tc.m_nSampler == SAMP_ENGINE ? &samplerEngine : &sampler, u);
            }
            GX2SetAttribBuffer(0, 3 * kStride, kStride, pVerts);
            GX2DrawIndexedEx(GX2_PRIMITIVE_MODE_TRIANGLES, 3, GX2_INDEX_TYPE_U16, pIndices, 0, 1);
            GX2Invalidate(GX2_INVALIDATE_MODE_COLOR_BUFFER, target.surface.image,
                          target.surface.imageSize);
            ++nRun;
            if (!gx2::GpuWaitRetired(500))
            {
                WHBLogPrintf("HL2U: gpu-readback: [%d] %s: did not retire - stopping", c,
                             tc.m_pszName);
                break;
            }
            GX2DrawDone();
            DCInvalidateRange(target.surface.image, 256);
            const uint8_t* px = (const uint8_t*)target.surface.image;
            bool bPass = true;
            for (int k = 0; k < 4; ++k)
            {
                const int d = (int)px[k] - (int)tc.m_Expect[k];
                bPass = bPass && d <= kTolerance && d >= -kTolerance;
            }

            // On a miss, name what it looks like: another level of the same
            // texture, another cube face, or the clear colour.
            char szLike[48];
            szLike[0] = 0;
            if (!bPass)
            {
                const bool bLevels = tc.m_nFamily == FAM_DXT5 || tc.m_nFamily == FAM_DXT1 ||
                                     tc.m_nFamily == FAM_DXT3;
                const bool bFaces = tc.m_nFamily == FAM_CUBE_RGBA || tc.m_nFamily == FAM_CUBE_BC1;
                const int nCand = bLevels ? 9 : (bFaces ? 6 : 0);
                for (int l = 0; l < nCand && !szLike[0]; ++l)
                {
                    uint8_t cand[4];
                    switch (tc.m_nFamily)
                    {
                    case FAM_DXT5: memcpy(cand, m5[l], 4); break;
                    case FAM_DXT1: memcpy(cand, m1[l], 4); break;
                    case FAM_DXT3: memcpy(cand, m3[l], 4); break;
                    case FAM_CUBE_RGBA: memcpy(cand, faceRGBA[l], 4); break;
                    default:
                        RbExpand565(face565[l], cand);
                        cand[3] = 255;
                        break;
                    }
                    bool bSame = true;
                    for (int k = 0; k < 4; ++k)
                    {
                        const int d = (int)px[k] - (int)cand[k];
                        bSame = bSame && d <= kTolerance && d >= -kTolerance;
                    }
                    if (bSame)
                    {
                        snprintf(szLike, sizeof(szLike), " (= %s %d)", bLevels ? "level" : "face", l);
                    }
                }
                if (!szLike[0] && px[0] == 0 && px[1] == 0 && px[2] == 0 && px[3] == 255)
                {
                    snprintf(szLike, sizeof(szLike), " (= clear: pixel not drawn)");
                }
                // Not even the clear reached memory: the GPU's writes are not
                // visible to the CPU at all. Cemu renders on the host and does
                // not write targets back, so every case reads this there.
                if (!szLike[0] && px[0] == 0 && px[1] == 0 && px[2] == 0 && px[3] == 0)
                {
                    snprintf(szLike, sizeof(szLike), " (= untouched memory: no write-back)");
                }
            }
            nPass += bPass ? 1 : 0;
            WHBLogPrintf("HL2U: gpu-readback: [%d] %s: got %u %u %u %u want %u %u %u %u %s%s", c,
                         tc.m_pszName, px[0], px[1], px[2], px[3], tc.m_Expect[0], tc.m_Expect[1],
                         tc.m_Expect[2], tc.m_Expect[3], bPass ? "PASS" : "FAIL", szLike);
            OSSleepTicks(OSMillisecondsToTicks(3));
        }
        WHBLogPrintf("HL2U: gpu-readback: done, %d/%d pass", nPass, nRun);

        if (hCubeRGBA.IsValid()) m_pTextureManager->FreeTexture(hCubeRGBA);
        if (hCubeBC1.IsValid()) m_pTextureManager->FreeTexture(hCubeBC1);
        if (hDXT5.IsValid()) m_pTextureManager->FreeTexture(hDXT5);
        if (hDXT1.IsValid()) m_pTextureManager->FreeTexture(hDXT1);
        if (hDXT3.IsValid()) m_pTextureManager->FreeTexture(hDXT3);
        free(texWhite.surface.image);
        free(texFlatNormal.surface.image);
        free(pVerts);
        free(pIndices);
    }

    static void MakeSelfTestTexture(GX2Texture& tex, uint32_t nSize, GX2SurfaceFormat format,
                                    GX2TileMode tileMode, uint8_t nFill)
    {
        memset(&tex, 0, sizeof(tex));
        tex.surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
        tex.surface.width = nSize;
        tex.surface.height = nSize;
        tex.surface.depth = 1;
        tex.surface.mipLevels = 1;
        tex.surface.format = format;
        tex.surface.aa = GX2_AA_MODE1X;
        tex.surface.use = GX2_SURFACE_USE_TEXTURE;
        tex.surface.tileMode = tileMode;
        GX2CalcSurfaceSizeAndAlignment(&tex.surface);
        tex.surface.image = memalign(tex.surface.alignment, tex.surface.imageSize);
        if (tex.surface.image)
        {
            memset(tex.surface.image, nFill, tex.surface.imageSize);
            gx2::FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_TEXTURE, tex.surface.image,
                                tex.surface.imageSize);
        }
        tex.viewNumMips = 1;
        tex.viewNumSlices = 1;
        tex.compMap = 0x00010203u;
        GX2InitTextureRegs(&tex);
    }
#endif  // HL2U_GPU_DEBUG

    //--------------------------------------------------------------------------
    // Uploads the constants dirtied since the last draw.
    //
    // One GX2SetVertexUniformReg per contiguous dirty run, not per register:
    // a skinned model touches 160 consecutive registers, and 160 calls would
    // be 160 PM4 packets for one upload.
    //--------------------------------------------------------------------------
    // Composes model x view x projection and uploads it to the register
    // cModelViewProj lives in.
    //
    // Transposed on the way out: Source's shaders dot the position against
    // constant *rows* (dp4 oPos.x, v0, c4), which is what the port's Latte
    // shaders were authored to match, so the C++ side hands over rows.
    void CommitFastClipPlane(bool bViewOrProjDirty)
    {
        if (!m_bFastClipEnabled || (!m_bFastClipPlaneChanged && !bViewOrProjDirty))
        {
            return;
        }
        m_bFastClipPlaneChanged = false;

        MatrixSetIdentity(m_CachedFastClipProjectionMatrix);

        VMatrix viewToProj = m_Matrices[MATERIAL_PROJECTION];
        // Pull in zNear because the oblique shear moves it out (CShaderAPIDx8::CommitFastClipPlane).
        viewToProj[3][2] *= 0.5f;

        const float flNormalLenSq =
            m_FastClipPlane.x * m_FastClipPlane.x +
            m_FastClipPlane.y * m_FastClipPlane.y +
            m_FastClipPlane.z * m_FastClipPlane.z;
        if (!(flNormalLenSq > 1.0e-12f && flNormalLenSq < 1.0e30f))
        {
            m_CachedFastClipProjectionMatrix = viewToProj;
            return;
        }

        const float flInvNormalLen = 1.0f / sqrtf(flNormalLenSq);
        const Vector4D worldClipPlane(
            m_FastClipPlane.x * flInvNormalLen,
            m_FastClipPlane.y * flInvNormalLen,
            m_FastClipPlane.z * flInvNormalLen,
            m_FastClipPlane.w * flInvNormalLen);

        const VMatrix& worldToView =
            m_bUserClipTransformOverride ? m_UserClipTransform
                                         : m_Matrices[MATERIAL_VIEW];

        VMatrix worldToViewInv, viewToProjInv;
        if (!MatrixInverseGeneral(worldToView, worldToViewInv) ||
            !MatrixInverseGeneral(viewToProj, viewToProjInv))
        {
            m_CachedFastClipProjectionMatrix = viewToProj;
            return;
        }

        // Because m_Matrices are stored in D3D's transposed row-vector layout,
        // D3DXVec4Transform(v, Transpose(Inv)) is out_j = sum_i Inv[j][i] * v_i,
        // which is Vector4DMultiply(Inv, v, out).
        Vector4D viewClipPlane, projClipPlane;
        Vector4DMultiply(worldToViewInv, worldClipPlane, viewClipPlane);
        Vector4DMultiply(viewToProjInv, viewClipPlane, projClipPlane);

        if ((projClipPlane.z * projClipPlane.w) <= -0.4f)
        {
            const float flPlane4DLenSq =
                projClipPlane.x * projClipPlane.x +
                projClipPlane.y * projClipPlane.y +
                projClipPlane.z * projClipPlane.z +
                projClipPlane.w * projClipPlane.w;
            if (flPlane4DLenSq > 1.0e-12f)
            {
                const float flInvLen4D = 1.0f / sqrtf(flPlane4DLenSq);
                // Remap D3D9 [0, w] clip plane to GX2 [-w, +w]: z'_GL = 2 * z'_D3D - w.
                m_CachedFastClipProjectionMatrix[0][2] = 2.0f * (projClipPlane.x * flInvLen4D);
                m_CachedFastClipProjectionMatrix[1][2] = 2.0f * (projClipPlane.y * flInvLen4D);
                m_CachedFastClipProjectionMatrix[2][2] = 2.0f * (projClipPlane.z * flInvLen4D);
                m_CachedFastClipProjectionMatrix[3][2] = 2.0f * (projClipPlane.w * flInvLen4D) - 1.0f;
            }
        }

        VMatrix combined;
        MatrixMultiply(viewToProj, m_CachedFastClipProjectionMatrix, combined);
        m_CachedFastClipProjectionMatrix = combined;
    }

    // HL2U (perf): the same constants as before - c[VIEWPROJ] = (V x P)^T,
    // c[MODELVIEWPROJ] = (M x V x P)^T - with less arithmetic per draw:
    //  - (V x P)^T is cached; V x P is only rebuilt when V or P changed;
    //  - an identity model matrix (tracked through every matrix-stack
    //    mutation: LoadIdentity, LoadMatrix, Mult*, Push/Pop, bone 0) uploads
    //    the cached (V x P)^T as it is - M x VP is VP;
    //  - a model matrix equal (bit for bit) to the one of the last commit,
    //    with V and P unchanged, re-uses the cached (M x V x P)^T: the
    //    studiorender path reloads bone 0 per mesh with the same matrix;
    //  - otherwise the product is written straight into transposed form,
    //    dropping the M[i][3] terms when M is affine (its column 3 is
    //    0,0,0,1 in this transposed layout), which are exact zeros.
    // The upload still goes through SetVertexShaderConstant every time, so
    // a register overwritten in between is restored exactly as before.
    // Results equal the full multiply bit for bit, except that a product
    // the old code would have written as +0.0 can come out as -0.0 (and
    // 0 x inf/NaN terms are not formed) - which no transform can see.
    static bool IsIdentityBits(const VMatrix& m)
    {
        const AliasU32_t* p = reinterpret_cast<const AliasU32_t*>(m.Base());
        const uint32_t kOne = 0x3F800000u;
        return p[0] == kOne && p[1] == 0 && p[2] == 0 && p[3] == 0 &&
               p[4] == 0 && p[5] == kOne && p[6] == 0 && p[7] == 0 &&
               p[8] == 0 && p[9] == 0 && p[10] == kOne && p[11] == 0 &&
               p[12] == 0 && p[13] == 0 && p[14] == 0 && p[15] == kOne;
    }

    static bool MatrixBitsEqual(const float* a, const float* b)
    {
        const AliasU32_t* pa = reinterpret_cast<const AliasU32_t*>(a);
        const AliasU32_t* pb = reinterpret_cast<const AliasU32_t*>(b);
        uint32_t diff = 0;
        for (int i = 0; i < 16; ++i)
        {
            diff |= pa[i] ^ pb[i];
        }
        return diff == 0;
    }

    // out = (a x b)^T, i.e. out[j][i] = sum_k a[i][k] * b[k][j], summed in
    // MatrixMultiply's order. bAffine: a[i][3] is 0 for i < 3 and a[3][3]
    // is 1, so those terms are skipped (rows 0-2) or exact (row 3).
    static void MultiplyTransposed(const VMatrix& a, const VMatrix& b, float out[4][4],
                                   bool bAffine)
    {
        for (int i = 0; i < 4; ++i)
        {
            const float a0 = a[i][0], a1 = a[i][1], a2 = a[i][2];
            if (bAffine && i < 3)
            {
                for (int j = 0; j < 4; ++j)
                {
                    out[j][i] = a0 * b[0][j] + a1 * b[1][j] + a2 * b[2][j];
                }
            }
            else
            {
                const float a3 = a[i][3];
                for (int j = 0; j < 4; ++j)
                {
                    out[j][i] = a0 * b[0][j] + a1 * b[1][j] + a2 * b[2][j] + a3 * b[3][j];
                }
            }
        }
    }

    static bool IsAffineBits(const VMatrix& m)
    {
        const AliasU32_t* p = reinterpret_cast<const AliasU32_t*>(m.Base());
        return p[3] == 0 && p[7] == 0 && p[11] == 0 && p[15] == 0x3F800000u;
    }

    void CommitViewProjection()
    {
        const bool bViewOrProjDirty =
            m_bMatrixDirty[MATERIAL_VIEW] || m_bMatrixDirty[MATERIAL_PROJECTION] ||
            (m_bFastClipEnabled && m_bFastClipPlaneChanged) ||
            m_bForceConstantUpload;
        const bool bModelDirty =
            m_bMatrixDirty[MATERIAL_MODEL] || bViewOrProjDirty;

        if (!bModelDirty)
        {
            return;
        }

        CommitFastClipPlane(bViewOrProjDirty);

        if (bViewOrProjDirty)
        {
            const VMatrix& proj =
                m_bFastClipEnabled ? m_CachedFastClipProjectionMatrix
                                   : m_Matrices[MATERIAL_PROJECTION];
            MatrixMultiply(m_Matrices[MATERIAL_VIEW], proj, m_CachedViewProj);
            MatrixTranspose(m_CachedViewProj, m_CachedViewProjT);
            m_bCachedMVPValid = false;
            SetVertexShaderConstant(VERTEX_SHADER_VIEWPROJ, m_CachedViewProjT.Base(), 4,
                                    m_bForceConstantUpload);
        }

        // Explicit final argument: the override does not inherit the
        // interface's default parameters.
        const VMatrix& model = m_Matrices[MATERIAL_MODEL];
        if (m_bMatrixIdentity[MATERIAL_MODEL])
        {
            SetVertexShaderConstant(VERTEX_SHADER_MODELVIEWPROJ, m_CachedViewProjT.Base(), 4,
                                    m_bForceConstantUpload);
            return;
        }
        if (!m_bCachedMVPValid || !MatrixBitsEqual(model.Base(), m_CachedMVPModel.Base()))
        {
            MultiplyTransposed(model, m_CachedViewProj, m_CachedMVPT, IsAffineBits(model));
            m_CachedMVPModel = model;
            m_bCachedMVPValid = true;
        }
        SetVertexShaderConstant(VERTEX_SHADER_MODELVIEWPROJ, &m_CachedMVPT[0][0], 4,
                                m_bForceConstantUpload);
    }

    //--------------------------------------------------------------------------
    // The model matrix, for shaders that need to move a direction into world
    // space rather than just a position into clip space.
    //
    // Three registers, not four: a matrix that transforms points needs only its
    // first three rows, because the fourth contributes nothing a shader reads
    // back. Source numbers this from VERTEX_SHADER_MODEL, which is also the
    // base of the bone matrix array - an unskinned model is simply bone zero,
    // so skinning later extends this rather than replacing it.
    //
    // Rows, like cModelViewProj: the shader dots its input against them.
    // Where the eye is, in world space, which anything reflective needs and
    // nothing before it did: the ambient cube and the directional lights are
    // both functions of the normal alone, so until now no shader cared where
    // the surface was being looked at from.
    //
    // HL2U: as CShaderAPIDx8::CommitVertexShaderTransforms' fog block uploads
    // it: eyepos.x eyepos.y eyepos.z cWaterZ. This used to take the rigid
    // inverse of the stored view matrix and read its column 3, which assumes
    // Source's column-vector layout; the stored matrix is the transposed (D3D)
    // one, whose column 3 is (0,0,0,1), so every shader saw the eye at the
    // world origin. GetWorldSpaceCameraPosition is Valve's formula for the
    // layout actually stored.
    void CommitCameraPosition()
    {
        if (!m_bMatrixDirty[MATERIAL_VIEW] && !m_bFogDirty && !m_bForceConstantUpload)
        {
            return;
        }
        float pos[4];
        GetWorldSpaceCameraPosition(pos);
        pos[3] = m_flFogZ;  // waterheight
        SetVertexShaderConstant(VERTEX_SHADER_CAMERA_POS, pos, 1, m_bForceConstantUpload);
    }

    void CommitModelMatrix()
    {
        if (!m_bMatrixDirty[MATERIAL_MODEL] && !m_bForceConstantUpload)
        {
            return;
        }
        // This used to return early while m_nNumBoneWeights was non-zero,
        // because the bone table started at VERTEX_SHADER_MODEL and writing
        // here would have overwritten bone zero. The bone table has its own
        // base now (VERTEX_SHADER_BONE_ROW0), so there is nothing to protect
        // and the skip can go.
        //
        // An earlier version of this note said the bone count was "never set
        // back to zero". That was wrong, and bsp_render.cpp contradicts it:
        // DrawModelMeshes has reset it after its mesh loop since before the
        // section 9.17 work, and the model pass resets it once more before
        // gathering. The window was narrower - a batch with no bone table
        // drawn AFTER a skinned batch of the SAME model kept the skinned
        // combo, because the reset was per model and not per batch. That is
        // what the per-batch else branch in DrawModelMeshes closed, and it is
        // bounded to one model rather than to the rest of the frame.
        // HL2U (perf): only the three rows uploaded are transposed, and an
        // identity model matrix uploads constant rows.
        static const float kIdentityRows[3][4] =
        {
            { 1.0f, 0.0f, 0.0f, 0.0f },
            { 0.0f, 1.0f, 0.0f, 0.0f },
            { 0.0f, 0.0f, 1.0f, 0.0f },
        };
        if (m_bMatrixIdentity[MATERIAL_MODEL])
        {
            SetVertexShaderConstant(VERTEX_SHADER_MODEL, &kIdentityRows[0][0], 3,
                                    m_bForceConstantUpload);
            return;
        }
        const VMatrix& model = m_Matrices[MATERIAL_MODEL];
        float rows[3][4];
        for (int r = 0; r < 3; ++r)
        {
            rows[r][0] = model[0][r];
            rows[r][1] = model[1][r];
            rows[r][2] = model[2][r];
            rows[r][3] = model[3][r];
        }
        SetVertexShaderConstant(VERTEX_SHADER_MODEL, &rows[0][0], 3,
                                m_bForceConstantUpload);
    }

    //--------------------------------------------------------------------------
    // Stencil, and the "no depth buffer" target, on top of a snapshot.
    //
    // The snapshot's depth-stencil register has the stencil test off - the
    // IShaderShadow stencil methods are no-ops, as in shaderapidx9. When the
    // dynamic stencil is on, or the target has no depth buffer
    // (SHADER_RENDERTARGET_NONE: D3D then neither tests nor writes depth),
    // the register is rebuilt from the snapshot's depth fields. Otherwise
    // the snapshot's register stands untouched.
    //
    // D3D9 without two-sided stencil applies one set of operations to both
    // faces; GX2 is told the same explicitly (back face enabled, identical).
    //--------------------------------------------------------------------------
    static GX2CompareFunction ToGX2StencilFunc(StencilComparisonFunction_t f)
    {
        switch (f)
        {
        case STENCILCOMPARISONFUNCTION_NEVER:        return GX2_COMPARE_FUNC_NEVER;
        case STENCILCOMPARISONFUNCTION_LESS:         return GX2_COMPARE_FUNC_LESS;
        case STENCILCOMPARISONFUNCTION_EQUAL:        return GX2_COMPARE_FUNC_EQUAL;
        case STENCILCOMPARISONFUNCTION_LESSEQUAL:    return GX2_COMPARE_FUNC_LEQUAL;
        case STENCILCOMPARISONFUNCTION_GREATER:      return GX2_COMPARE_FUNC_GREATER;
        case STENCILCOMPARISONFUNCTION_NOTEQUAL:     return GX2_COMPARE_FUNC_NOT_EQUAL;
        case STENCILCOMPARISONFUNCTION_GREATEREQUAL: return GX2_COMPARE_FUNC_GEQUAL;
        default:                                     return GX2_COMPARE_FUNC_ALWAYS;
        }
    }

    static GX2StencilFunction ToGX2StencilOp(StencilOperation_t op)
    {
        switch (op)
        {
        case STENCILOPERATION_ZERO:    return GX2_STENCIL_FUNCTION_ZERO;
        case STENCILOPERATION_REPLACE: return GX2_STENCIL_FUNCTION_REPLACE;
        case STENCILOPERATION_INCRSAT: return GX2_STENCIL_FUNCTION_INCR_CLAMP;
        case STENCILOPERATION_DECRSAT: return GX2_STENCIL_FUNCTION_DECR_CLAMP;
        case STENCILOPERATION_INVERT:  return GX2_STENCIL_FUNCTION_INV;
        case STENCILOPERATION_INCR:    return GX2_STENCIL_FUNCTION_INCR_WRAP;
        case STENCILOPERATION_DECR:    return GX2_STENCIL_FUNCTION_DECR_WRAP;
        default:                       return GX2_STENCIL_FUNCTION_KEEP;
        }
    }

    void ApplyDynamicDepthStencil(const gx2::ShadowState_t& state)
    {
        const bool bNoDepth = m_pFramebuffer && !m_pFramebuffer->HasDepth();
        if (!m_Stencil.m_bEnable && !bNoDepth)
        {
            return;
        }

        const bool bStencil = m_Stencil.m_bEnable && !bNoDepth &&
                              m_pFramebuffer && m_pFramebuffer->DepthHasStencil();
        const GX2CompareFunction func = ToGX2StencilFunc(m_Stencil.m_Func);
        const GX2StencilFunction pass = ToGX2StencilOp(m_Stencil.m_Pass);
        const GX2StencilFunction zfail = ToGX2StencilOp(m_Stencil.m_ZFail);
        const GX2StencilFunction fail = ToGX2StencilOp(m_Stencil.m_Fail);

        GX2DepthStencilControlReg reg;
        GX2InitDepthStencilControlReg(
            &reg,
            (state.m_bDepthTest && !bNoDepth) ? TRUE : FALSE,
            (state.m_bDepthWrite && !bNoDepth) ? TRUE : FALSE,
            (GX2CompareFunction)state.m_nDepthFunc,
            bStencil ? TRUE : FALSE, bStencil ? TRUE : FALSE,
            func, pass, zfail, fail,
            func, pass, zfail, fail);
        gx2::SetDepthStencilControlRegFiltered(&reg);   // HL2U (perf): keeps the shadow right

        if (bStencil)
        {
            const uint8_t nMask = (uint8_t)(m_Stencil.m_nTestMask & 0xFF);
            const uint8_t nWrite = (uint8_t)(m_Stencil.m_nWriteMask & 0xFF);
            const uint8_t nRef = (uint8_t)(m_Stencil.m_nRef & 0xFF);
            GX2StencilMaskReg mask;
            GX2InitStencilMaskReg(&mask, nMask, nWrite, nRef, nMask, nWrite, nRef);
            GX2SetStencilMaskReg(&mask);
        }
    }

    // HL2U (perf): one GX2Set*UniformReg per run, as before, with the run
    // edges found by count-trailing-zeros on the mask and its complement
    // instead of testing 256 bits one at a time. Runs still join across word
    // boundaries, so the calls issued are exactly the old ones.
    static void UploadUniformRun(const float constants[][4], bool bVertexStage,
                                 int nRunStart, int nCount)
    {
        ++gx2::g_Stats.m_nUniformUploads;
        if (bVertexStage)
        {
            GX2SetVertexUniformReg(gx2::UniformRegOffset(nRunStart),
                                   gx2::UniformRegCount(nCount),
                                   &constants[nRunStart][0]);
        }
        else
        {
            GX2SetPixelUniformReg(gx2::UniformRegOffset(nRunStart),
                                  gx2::UniformRegCount(nCount),
                                  &constants[nRunStart][0]);
        }
    }

    static void FlushDirtyUniformRuns(uint32_t dirtyMask[8],
                                      uint8_t& dirtySummary,
                                      const float constants[][4],
                                      bool bVertexStage)
    {
        if (dirtySummary == 0)
        {
            return;
        }
        dirtySummary = 0;

        int nRunStart = -1;
        for (int w = 0; w < 8; ++w)
        {
            const uint32_t bits = dirtyMask[w];
            dirtyMask[w] = 0;
            const int nBase = w * 32;
            int pos = 0;    // next bit of this word to look at, always < 32
            for (;;)
            {
                if (nRunStart < 0)
                {
                    const uint32_t rem = bits >> pos;
                    if (rem == 0)
                    {
                        break;              // no run starts in the rest of the word
                    }
                    pos += __builtin_ctz(rem);
                    nRunStart = nBase + pos;
                }
                const uint32_t clear = ~bits >> pos;
                if (clear == 0)
                {
                    break;                  // the run goes on into the next word
                }
                pos += __builtin_ctz(clear);
                UploadUniformRun(constants, bVertexStage, nRunStart, nBase + pos - nRunStart);
                nRunStart = -1;
                if (pos >= 32)
                {
                    break;
                }
            }
        }

        if (nRunStart >= 0)
        {
            UploadUniformRun(constants, bVertexStage, nRunStart,
                             MAX_SHADER_CONSTANTS - nRunStart);
        }
    }

    void FlushConstants()
    {
        FlushDirtyUniformRuns(m_VSConstDirtyMask, m_nVSConstDirtySummary, m_VertexShaderConstants, true);
        FlushDirtyUniformRuns(m_PSConstDirtyMask, m_nPSConstDirtySummary, m_PixelShaderConstants, false);
    }

    //--------------------------------------------------------------------------
    // Rebuilds cModelViewProj (c4) from the matrix stacks.
    //
    // The matrices arriving through LoadMatrix are already transposed - see
    // CMatRenderContext::LoadMatrix - so this mirrors what shaderapidx9 does
    // with them exactly: multiply model x view x projection in that order,
    // transpose the result, upload four registers. Deviating from that recipe
    // is the classic "everything is set up correctly and nothing appears".

    CWiiURenderState m_State;
    gx2::CGX2Framebuffer* m_pFramebuffer;
    gx2::CGX2TextureManager* m_pTextureManager;
    gx2::CGX2Mesh* m_pDynamicMesh;
    gx2::CGX2ShaderManager* m_pShaderManager;
    gx2::CGX2RenderState* m_pRenderState;

    // Resolves a pass's ShaderKey_t to microcode. Owns the programs.
    gx2::CGX2ProgramCache m_ProgramCache;

    // The region TexLock handed out, so TexUnlock can flush exactly it.
    ShaderAPITextureHandle_t m_LockedTexture = INVALID_SHADERAPI_TEXTURE_HANDLE;
    void*  m_pLockedBase = NULL;
    size_t m_nLockedBytes = 0;
    // Bones the shader can index. Source supports 53 on DX9 and the
    // registers are reserved through 216; the cap here is what the port has
    // reason to upload, and raising it costs only constant file space.
    // 53, not 16, and the number is not arbitrary: it is 159 registers at
    // three per matrix, which is what the file has room for above the
    // per-frame constants (64..222 here - see the row bases below). Source's
    // NUM_MODEL_TRANSFORMS is the same 53, and studiomdl compiled every
    // shipped .dx90.vtx against it -
    // maxBonesPerStrip reads 53 in all of them. So a strip always fits, and
    //16 was simply the bring-up value from before anything was skinned.
    static const int MAX_BONE_MATRICES = 53;

    //--------------------------------------------------------------------------
    // The bone matrices are stored by ROW, not by matrix: all 53 first rows,
    // then all 53 second rows, then all 53 third rows. Three parallel arrays,
    // one register per bone in each.
    //
    // The obvious layout is the other one - matrix b at 58 + 3b, three
    // registers together, which is what Source's VERTEX_SHADER_MODEL numbering
    // implies and what this backend did. It costs the same 159 registers and
    // it does not work here, for a reason that is nothing to do with the
    // layout being wrong:
    //
    //   a relative constant read, C<base>[AR.x], stops resolving once AR
    //   exceeds about 92 under Cemu. Measured: AR 90 reads the right register,
    //   AR 93 reads zero. It is a distance from the operand's own base, not an
    //   absolute register limit - moving the whole table from 58 to 96 moved
    //   nothing, the same AR values passed and failed.
    //
    // Three registers per matrix makes AR three times the bone index, so bone
    // 31 asks for AR 93 and every bone past the thirtieth silently reads zero
    // - which sends its vertices to the world origin and stretches the
    // triangles that span the boundary into spikes. One register per bone per
    // row makes AR the bone index itself, 0..52, which is comfortably inside
    // the limit and would still be inside it if the limit were a third of what
    // it is. See docs/WORLD.md section 9.17.
    //
    // They also no longer sit on VERTEX_SHADER_MODEL. Overlapping the two was
    // Source's idea and a good one while a matrix was three consecutive
    // registers; with the rows split it would put bones 0, 1 and 2 on top of
    // the model matrix, which is a worse trade than 61..63 sitting empty.
    static const int VERTEX_SHADER_BONE_ROW0 = 64;
    static const int VERTEX_SHADER_BONE_ROW1 =
        VERTEX_SHADER_BONE_ROW0 + MAX_BONE_MATRICES;   // 117
    static const int VERTEX_SHADER_BONE_ROW2 =
        VERTEX_SHADER_BONE_ROW1 + MAX_BONE_MATRICES;   // 170, last used 222

    int m_nNumBoneWeights = 0;
    int m_nVertexShaderIndex = 0;
    // Two directional lights. Source allows four; the limit here is what
    // the vertex shader evaluates, and raising it is a shader change plus
    // this constant rather than a design change.
    static const int MAX_DYNAMIC_LIGHTS = 4;   // r_worldlights; cLightInfo[4]

    // Registers per light, matching Source's cLightInfo stride.
    static const int LIGHT_REGISTER_STRIDE = 5;

    LightDesc_t m_Lights[MAX_DYNAMIC_LIGHTS];
    // Fog, as the render context last set it.
    MaterialFogMode_t m_FogMode = MATERIAL_FOG_NONE;
    ShaderFogMode_t m_CommittedPassFogMode = SHADER_FOGMODE_NUMFOGMODES;
    float m_flCommittedFogColorW = -1.0f;
    bool m_bHeightFogProgram = false;   // HL2U: this pass draws with a height-fog variant
    bool m_bHeightFogToAlpha = false;   // and writes the fog to alpha
    float m_flAmbientCubeLuminance = 0.0f;   // HL2U
    bool m_bAmbientLuminanceDirty = true;    // HL2U (perf): recompute on demand
    Vector4D m_AmbientLightCube[6];          // HL2U: for the pixel-shader copy
    Vector4D m_PSLightState[6];              // HL2U (perf): CommitPixelShaderLighting's last result
    bool m_bPSLightStateValid = false;
    Vector m_vLightingOrigin = Vector(0.0f, 0.0f, 0.0f);   // HL2U: SetLightingOrigin
    // HL2U: SetFlashlightStateEx (CShaderAPIDx8 m_FlashlightState & co).
    FlashlightState_t m_FlashlightState;
    VMatrix m_FlashlightWorldToTexture;
    ITexture* m_pFlashlightDepthTexture = NULL;
    float m_flFogMaxDensity = 1.0f;
    float m_flFogStart = 0.0f;
    float m_flFogEnd = 0.0f;
    float m_flFogZ = 0.0f;
    float m_flFogColor[3] = { 0.0f, 0.0f, 0.0f };
    // Target of the current ModifyTexture()/TexImage2D() pair.
    ShaderAPITextureHandle_t m_hModifyTexture = INVALID_SHADERAPI_TEXTURE_HANDLE;

    // HL2U: dynamic stencil state, with D3D9's defaults.
    struct StencilState_t
    {
        bool m_bEnable = false;
        StencilComparisonFunction_t m_Func = STENCILCOMPARISONFUNCTION_ALWAYS;
        StencilOperation_t m_Pass = STENCILOPERATION_KEEP;
        StencilOperation_t m_ZFail = STENCILOPERATION_KEEP;
        StencilOperation_t m_Fail = STENCILOPERATION_KEEP;
        int m_nRef = 0;
        uint32 m_nTestMask = 0xFFFFFFFFu;
        uint32 m_nWriteMask = 0xFFFFFFFFu;
    };
    StencilState_t m_Stencil;

    // The bound colour target, and the texture SetFullScreenTextureHandle named.
    ShaderAPITextureHandle_t m_hColorTarget =
        (ShaderAPITextureHandle_t)SHADER_RENDERTARGET_BACKBUFFER;
    ShaderAPITextureHandle_t m_hFullScreenTexture = INVALID_SHADERAPI_TEXTURE_HANDLE;

    // Filter/wrap state accumulated for that texture. Source sets the
    // components one call at a time, so this is built up and written through
    // to the texture manager after each one.
    gx2::SamplerKey_t m_TexState;

    // GetDisplayDeviceName returns char*, so it cannot hand back a literal.
    char m_szDisplayName[16] = "Wii U GX2";

    //--------------------------------------------------------------------------
    // Draw state
    //--------------------------------------------------------------------------
    IMaterialInternal* m_pMaterial = NULL;
    gx2::CGX2Mesh* m_pRenderMesh = NULL;
    int m_nCurrentSnapshot = -1;

    gx2::CGX2SamplerCache m_SamplerCache;

    gx2::TextureHandle m_WhiteFallback;
    bool m_bWhiteFallbackTried = false;

    // Latte offers 16 texture units per stage; Source's Sampler_t never
    // exceeds that.
    static const int MAX_SAMPLERS = 16;
    ShaderAPITextureHandle_t m_hBoundTexture[MAX_SAMPLERS] =
    {
        INVALID_SHADERAPI_TEXTURE_HANDLE, INVALID_SHADERAPI_TEXTURE_HANDLE,
        INVALID_SHADERAPI_TEXTURE_HANDLE, INVALID_SHADERAPI_TEXTURE_HANDLE,
        INVALID_SHADERAPI_TEXTURE_HANDLE, INVALID_SHADERAPI_TEXTURE_HANDLE,
        INVALID_SHADERAPI_TEXTURE_HANDLE, INVALID_SHADERAPI_TEXTURE_HANDLE,
        INVALID_SHADERAPI_TEXTURE_HANDLE, INVALID_SHADERAPI_TEXTURE_HANDLE,
        INVALID_SHADERAPI_TEXTURE_HANDLE, INVALID_SHADERAPI_TEXTURE_HANDLE,
        INVALID_SHADERAPI_TEXTURE_HANDLE, INVALID_SHADERAPI_TEXTURE_HANDLE,
        INVALID_SHADERAPI_TEXTURE_HANDLE, INVALID_SHADERAPI_TEXTURE_HANDLE,
    };

    // Latte's uniform register file is 256 vec4 per stage, which is exactly
    // Source's c0..c255. See docs/RENDERER.md section 5.5 for the map.
    static const int MAX_SHADER_CONSTANTS = 256;

    float m_VertexShaderConstants[MAX_SHADER_CONSTANTS][4] = {};
    float m_PixelShaderConstants[MAX_SHADER_CONSTANTS][4] = {};
    uint32_t m_VSConstDirtyMask[8] = {};
    uint32_t m_PSConstDirtyMask[8] = {};
    uint8_t m_nVSConstDirtySummary = 0xFF;
    uint8_t m_nPSConstDirtySummary = 0xFF;

    int m_nLastAppliedSnapshot = -1;
    bool m_bStencilDirty = true;
    const gx2::CGX2Program* m_pLastAppliedProgram = NULL;
    const GX2Texture* m_pLastBoundTexture[MAX_SAMPLERS] = {};
    const GX2Sampler* m_pLastBoundSampler[MAX_SAMPLERS] = {};

    MaterialMatrixMode_t m_MatrixMode = MATERIAL_MODEL;
    bool m_bMatricesInitialised = false;
    VMatrix m_Matrices[NUM_MATRIX_MODES];
    // HL2U (perf): m_Matrices[i] is exactly the identity (see IsIdentityBits).
    bool m_bMatrixIdentity[NUM_MATRIX_MODES] = {};
    VMatrix m_CachedViewProj;
    VMatrix m_CachedViewProjT;          // transposed, as uploaded
    VMatrix m_CachedMVPModel;           // the model matrix m_CachedMVPT was built from
    float m_CachedMVPT[4][4];           // (model x viewproj)^T, as uploaded
    bool m_bCachedMVPValid = false;     // false whenever m_CachedViewProj changes
    VMatrix m_CachedUnclippedViewProj;
    VMatrix m_CachedFastClipProjectionMatrix;
    VMatrix m_UserClipTransform;
    Vector4D m_FastClipPlane = Vector4D(0.0f, 0.0f, 1.0f, 0.0f);
    bool m_bFastClipEnabled = false;
    bool m_bFastClipPlaneChanged = true;
    bool m_bUserClipTransformOverride = false;
    MaterialHeightClipMode_t m_HeightClipMode = MATERIAL_HEIGHTCLIPMODE_DISABLE;
    float m_flHeightClipZ = 0.0f;
    bool m_bMatrixDirty[NUM_MATRIX_MODES] = {
        true, true, true, true, true, true, true, true, true, true, true
    };
    bool m_bFogDirty = true;
    bool m_bLightsDirty = true;
    bool m_bForceConstantUpload = true;

    // Marks cached uniform state dirty when an external GX2 helper (such as
    // CGX2Framebuffer::Blit or GX2CopySurface) modifies GX2 uniform registers
    // or context state behind CWiiUShaderAPI's back.
    void InvalidateHardwareConstants()
    {
        for (int i = 0; i < NUM_MATRIX_MODES; ++i)
        {
            m_bMatrixDirty[i] = true;
        }
        m_bFastClipPlaneChanged = true;
        m_bFogDirty = true;
        m_bLightsDirty = true;
        m_bForceConstantUpload = true;

        m_nLastAppliedSnapshot = -1;
        m_bStencilDirty = true;
        m_pLastAppliedProgram = NULL;
        gx2::StateShadowInvalidate();   // HL2U (perf): registers, shaders, vertex buffer
        memset(m_pLastBoundTexture, 0, sizeof(m_pLastBoundTexture));
        memset(m_pLastBoundSampler, 0, sizeof(m_pLastBoundSampler));
        memset(m_ResolvedUnit, 0, sizeof(m_ResolvedUnit));      // HL2U (perf)
        m_nVSConstDirtySummary = 0xFF;
        m_nPSConstDirtySummary = 0xFF;
    }

    // One level of push/pop per mode is all the material system uses at this
    // stage; deeper nesting logs rather than corrupting the stack silently.
    static const int MATRIX_STACK_DEPTH = 8;
    VMatrix m_MatrixStack[NUM_MATRIX_MODES][MATRIX_STACK_DEPTH];
    bool m_MatrixStackIdentity[NUM_MATRIX_MODES][MATRIX_STACK_DEPTH] = {};
    int m_nMatrixStackDepth[NUM_MATRIX_MODES] = {};

    bool m_bWaitForVSync = true;
    int m_nAppliedSwapInterval = -1;
};

gx2::CGX2Framebuffer* CWiiUShaderAPI::s_pHookFramebuffer = NULL;

// Declared ahead of the device manager, which drives its SetMode().
static CWiiUShaderAPI g_ShaderAPIWiiU;

void CWiiUShaderAPI::RestoreAfterGX2Op()
{
    if (s_pHookFramebuffer)
    {
        s_pHookFramebuffer->RestoreAfterInternalOp();
    }
    g_ShaderAPIWiiU.InvalidateHardwareConstants();
}

class CShaderDeviceMgrWiiU : public CShaderDeviceMgrWiiUStubs
{
public:
    virtual ~CShaderDeviceMgrWiiU() {}

    virtual int GetAdapterCount() const override { return 1; }
    virtual void GetAdapterInfo(int nAdapter, MaterialAdapterInfo_t& info) const override
    {
        (void)nAdapter;
        memset(&info, 0, sizeof(info));
        V_strncpy(info.m_pDriverName, "Wii U GX2", sizeof(info.m_pDriverName));
        info.m_nDXSupportLevel = 90;
        info.m_nMaxDXSupportLevel = 90;
    }

    // What CShaderDeviceMgrBase::GetRecommendedConfigurationInfo does when
    // there is no dxsupport.cfg: refuse a dx level above the adapter's
    // maximum, otherwise succeed and add nothing. There is no card table to
    // match a console against, so this backend never reads the file.
    // Colour correction is the one setting taken from it: its dx level 90
    // entries all turn it on, and the convar's own default is off.
    //
    // It used to return false. CMaterialSystem::GenerateConfigFromConfigKeyValues
    // (run by ModInit) treats false as "no config for this card" and returns
    // before it writes the config's flags, writes the convars, or sets
    // m_bGeneratedConfig - so the first UpdateConfig compared a
    // half-generated config against the convars and found differences
    // (trilinear, anisotropy, AA samples, shadow depth texture) that each
    // ask for a reload.
    virtual bool GetRecommendedConfigurationInfo(int nAdapter, int nDXLevel,
                                                 KeyValues* pConfiguration) override
    {
        if (pConfiguration)
        {
            pConfiguration->SetInt("ConVar.mat_colorcorrection", 1);
        }
        MaterialAdapterInfo_t info;
        GetAdapterInfo(nAdapter, info);
        if (nDXLevel == 0)
        {
            nDXLevel = info.m_nDXSupportLevel;
        }
        if (nDXLevel < ABSOLUTE_MINIMUM_DXLEVEL)
        {
            nDXLevel = ABSOLUTE_MINIMUM_DXLEVEL;
        }
        return nDXLevel <= info.m_nMaxDXSupportLevel;
    }

    virtual int GetModeCount(int nAdapter) const override { return 1; }

    virtual void GetModeInfo(ShaderDisplayMode_t* pInfo, int nAdapter, int nMode) const override
    {
        if (!pInfo)
        {
            return;
        }
        // Assign a fresh instance rather than memset: ShaderDisplayMode_t has
        // a constructor that stamps m_nVersion.
        *pInfo = ShaderDisplayMode_t();
        // HL2U: the one mode is the back buffer WHBGfx built (1280x720 unless
        // HL2U_RENDER_HEIGHT says otherwise - include/platform_wiiu.h), so
        // this agrees with wiiu::getTVSize() and GetBackBufferDimensions().
        const GX2ColorBuffer* pTV = WHBGfxGetTVColourBuffer();
        pInfo->m_nWidth = (pTV && pTV->surface.width) ? (int)pTV->surface.width : 1280;
        pInfo->m_nHeight = (pTV && pTV->surface.height) ? (int)pTV->surface.height : 720;
        pInfo->m_Format = IMAGE_FORMAT_RGBA8888;
        pInfo->m_nRefreshRateNumerator = 60;
        pInfo->m_nRefreshRateDenominator = 1;
    }

    virtual void GetCurrentModeInfo(ShaderDisplayMode_t* pInfo, int nAdapter) const override
    {
        GetModeInfo(pInfo, nAdapter, 0);
    }

    virtual bool SetAdapter(int nAdapter, int nFlags) override { return true; }

    // Returning the image's own factory is what makes the static-link path
    // work: there is no shader DLL to hand back a separate factory for.
    virtual CreateInterfaceFn SetMode(void* hWnd, int nAdapter,
                                      const ShaderDeviceInfo_t& mode) override
    {
        if (!g_ShaderAPIWiiU.SetMode(hWnd, nAdapter, mode))
        {
            return NULL;
        }
        return Sys_GetFactoryThis();
    }

    // IAppSystem::Connect returns bool, not void.
    virtual bool Connect(CreateInterfaceFn factory) override { return true; }
    virtual void Disconnect() override {}
    virtual InitReturnVal_t Init() override { return INIT_OK; }
    virtual void Shutdown() override {}
};

//------------------------------------------------------------------------------
// Global instances and interface registration.
//
// NOTE: shaderapiempty registers this same set of version strings. Both
// backends must never be linked into the image at once - InterfaceReg
// prepends and CreateInterface returns the first match, so which backend wins
// would come down to static initialiser order. nilusr_shaderapiempty is
// deliberately absent from hl2u's link line for exactly this reason.
//------------------------------------------------------------------------------
//------------------------------------------------------------------------------
// IShaderShadow: the static half of a pass.
//
// Everything here just records into g_ShadowBuilder; nothing touches GX2. The
// state is not applied when it is set, it is applied when a pass using the
// resulting snapshot renders, possibly many frames later and many times.
//
// The base class is the generated stub, so anything not overridden is inert -
// which is the right default for the fixed-function leftovers (TexGen,
// OverbrightValue, CustomTextureStages) that nothing at dx9 level calls.
//------------------------------------------------------------------------------
class CWiiUShaderShadow : public CShaderShadowWiiU
{
public:
    virtual void SetDefaultState() override
    {
        g_ShadowBuilder.Reset();
    }

    virtual void DepthFunc(ShaderDepthFunc_t depthFunc) override
    {
        g_ShadowBuilder.DepthFunc(depthFunc);
    }
    virtual void EnableDepthWrites(bool bEnable) override
    {
        g_ShadowBuilder.EnableDepthWrites(bEnable);
    }
    virtual void EnableDepthTest(bool bEnable) override
    {
        g_ShadowBuilder.EnableDepthTest(bEnable);
    }

    virtual void EnableColorWrites(bool bEnable) override
    {
        g_ShadowBuilder.EnableColorWrites(bEnable);
    }
    virtual void EnableAlphaWrites(bool bEnable) override
    {
        g_ShadowBuilder.EnableAlphaWrites(bEnable);
    }

    virtual void EnableBlending(bool bEnable) override
    {
        g_ShadowBuilder.EnableBlending(bEnable);
    }
    virtual void BlendFunc(ShaderBlendFactor_t srcFactor,
                           ShaderBlendFactor_t dstFactor) override
    {
        g_ShadowBuilder.BlendFunc(srcFactor, dstFactor);
    }

    virtual void EnableAlphaTest(bool bEnable) override
    {
        g_ShadowBuilder.EnableAlphaTest(bEnable);
    }
    virtual void AlphaFunc(ShaderAlphaFunc_t alphaFunc, float alphaRef) override
    {
        g_ShadowBuilder.AlphaFunc(alphaFunc, alphaRef);
    }

    virtual void EnablePolyOffset(PolygonOffsetMode_t nOffsetMode) override
    {
        g_ShadowBuilder.EnablePolyOffset(nOffsetMode);
    }

    virtual void EnableCulling(bool bEnable) override
    {
        g_ShadowBuilder.EnableCulling(bEnable);
    }
    virtual void FogMode(ShaderFogMode_t fogMode) override
    {
        g_ShadowBuilder.FogMode(fogMode);
    }
    virtual void PolyMode(ShaderPolyModeFace_t face, ShaderPolyMode_t polyMode) override
    {
        // Latte sets front and back polygon modes together here; Source only
        // ever asks for both faces at once in practice.
        (void)face;
        g_ShadowBuilder.PolyMode(polyMode);
    }

    virtual void EnableTexture(Sampler_t sampler, bool bEnable) override
    {
        g_ShadowBuilder.EnableTexture((int)sampler, bEnable);
    }

    virtual void SetVertexShader(const char* pFileName, int nStaticVshIndex) override
    {
        g_ShadowBuilder.SetVertexShader(pFileName, nStaticVshIndex);
    }
    virtual void SetPixelShader(const char* pFileName, int nStaticPshIndex) override
    {
        g_ShadowBuilder.SetPixelShader(pFileName, nStaticPshIndex);
    }
    virtual void VertexShaderVertexFormat(unsigned int nFlags, int nTexCoordCount,
                                          int* pTexCoordDimensions, int nUserDataSize) override
    {
        g_ShadowBuilder.VertexShaderVertexFormat(nFlags, nTexCoordCount, pTexCoordDimensions,
                                                 nUserDataSize);
    }
};

static CShaderDeviceMgrWiiU g_ShaderDeviceMgrWiiU;
static CWiiUShaderShadow g_ShaderShadowWiiU;

//------------------------------------------------------------------------------
// The mesh -> shader API direction of the draw. Declared in gx2_internal.h;
// defined here because CWiiUShaderAPI is file-local.
//------------------------------------------------------------------------------
namespace gx2
{
    void ShaderAPIDrawMesh(CGX2Mesh* pMesh)
    {
        g_ShaderAPIWiiU.DrawMeshInternal(pMesh);
    }
}

EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CWiiUShaderAPI, IShaderAPI,
                                  SHADERAPI_INTERFACE_VERSION, g_ShaderAPIWiiU)
EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CWiiUShaderAPI, IShaderDevice,
                                  SHADER_DEVICE_INTERFACE_VERSION, g_ShaderAPIWiiU)
EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CShaderDeviceMgrWiiU, IShaderDeviceMgr,
                                  SHADER_DEVICE_MGR_INTERFACE_VERSION, g_ShaderDeviceMgrWiiU)

// Registered as IHardwareConfigInternal, not IMaterialSystemHardwareConfig:
// cmaterialsystem.cpp casts the result of this lookup straight to
// IHardwareConfigInternal*, so the pointer the factory hands back has to
// already be that subobject.
EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CWiiUShaderAPI, IHardwareConfigInternal,
                                  MATERIALSYSTEM_HARDWARECONFIG_INTERFACE_VERSION, g_ShaderAPIWiiU)

EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CWiiUShaderAPI, IDebugTextureInfo,
                                  DEBUG_TEXTURE_INFO_VERSION, g_ShaderAPIWiiU)

// Without this the material system's Connect() bails before the device is
// ever created - it hard-requires IShaderShadow to resolve.
EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CWiiUShaderShadow, IShaderShadow,
                                  SHADERSHADOW_INTERFACE_VERSION, g_ShaderShadowWiiU)
