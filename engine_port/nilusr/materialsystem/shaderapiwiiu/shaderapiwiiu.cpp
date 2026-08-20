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
#include "materialsystem/idebugtextureinfo.h"
#include "materialsystem/IHardwareConfigInternal.h"
#include "shaderapi/ishaderapi.h"
#include "shaderapi/ishaderdevice.h"
#include "tier1/interface.h"
#include "tier1/strtools.h"
#include "shaderapiwiiu_stubs.h"
#include "gx2_format.h"
#include "gx2_framebuffer.h"
#include "gx2_texture.h"
#include "gx2_mesh.h"
#include "gx2_shader.h"
#include "gx2_renderstate.h"

#include <whb/log.h>
#include <stdlib.h>
#include <string.h>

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
    // The material system creates and downloads textures during its own Init()
    // and ModInit() - well before anyone calls SetMode(). If the texture
    // manager does not exist by then, CanDownloadTextures() is false, every
    // standard texture (error/white/black/grey/...) is created but never
    // realised, and they all sit at refcount 0. The first config update then
    // reaches CTextureManager::RemoveUnusedTextures(), which destroys and
    // removes *all* of them in a single pass while iterating - and
    // ITextureInternal::Destroy mutates the same map, invalidating the
    // precomputed iNext. The loop then walks off the end of the map.
    //
    // Only the framebuffer genuinely needs a mode set: it borrows WHBGfx's TV
    // colour/depth buffers. The texture, shader and render-state managers just
    // need GX2 itself, which wiiu::init() already brought up via WHBGfxInit()
    // before main() touches the material system. So create those on demand.
    //--------------------------------------------------------------------------
    void EnsureManagers()
    {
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
            m_pDynamicMesh = new gx2::CGX2Mesh(true);
        }
    }

    virtual ~CWiiUShaderAPI()
    {
        Teardown();
    }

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
    virtual void SetViewports(int nCount, const ShaderViewport_t* pViewports) override
    {
        m_State.SetViewportCount(nCount);
    }

    virtual int GetViewports(ShaderViewport_t* pViewports, int nMax) const override
    {
        if (pViewports && nMax > 0 && m_pFramebuffer)
        {
            int width = 0, height = 0;
            m_pFramebuffer->GetDimensions(width, height);
            pViewports[0].Init(0, 0, width, height);
        }
        return m_State.State().m_nViewportCount;
    }

    //--------------------------------------------------------------------------
    // Clears
    //--------------------------------------------------------------------------
    virtual void ClearBuffers(bool bClearColor, bool bClearDepth, bool bClearStencil,
                              int renderTargetWidth, int renderTargetHeight) override
    {
        m_State.NoteClear(bClearColor, bClearDepth, bClearStencil,
                          renderTargetWidth, renderTargetHeight);

        if (!m_pFramebuffer)
        {
            return;
        }

        const unsigned char* pColor = m_State.State().m_ClearColor;
        m_pFramebuffer->SetClearColor(pColor[0] / 255.0f, pColor[1] / 255.0f,
                                      pColor[2] / 255.0f, pColor[3] / 255.0f);

        // NOTE: this clears the whole render target. GX2's clear API has no
        // rect form, so honouring the viewport/scissor here needs a
        // full-screen quad pass instead - required before render-target and
        // water passes will look right.
        m_pFramebuffer->Clear(bClearColor, bClearDepth, bClearStencil);
    }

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
    virtual bool IsUsingGraphics() const override { return true; }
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
    virtual void Present() override {}
    virtual void SetHardwareGammaRamp(float fGamma, float fGammaTVRangeMin,
                                      float fGammaTVRangeMax, float fGammaTVExponent,
                                      bool bTVEnabled) override {}
    virtual bool AddView(void* hWnd) override { return true; }
    virtual void RemoveView(void* hWnd) override {}
    virtual void SetView(void* hWnd) override {}
    virtual void ReleaseResources() override {}
    virtual void ReacquireResources() override {}

    virtual bool SetMode(void* hwnd, int nAdapter, const ShaderDeviceInfo_t& info) override
    {
        (void)hwnd;
        (void)nAdapter;
        (void)info;

        // The texture/shader/render-state managers may already exist -
        // EnsureManagers() builds them the first time the material system
        // asks for a texture, which happens well before this point. Only the
        // framebuffer is genuinely mode-dependent, so only it is rebuilt here.
        EnsureManagers();

        if (m_pFramebuffer)
        {
            m_pFramebuffer->Shutdown();
            delete m_pFramebuffer;
            m_pFramebuffer = NULL;
        }

        m_pFramebuffer = new gx2::CGX2Framebuffer();
        if (!m_pFramebuffer->Initialize())
        {
            delete m_pFramebuffer;
            m_pFramebuffer = NULL;
            return false;
        }

        return true;
    }

    virtual void ChangeVideoMode(const ShaderDeviceInfo_t& info) override {}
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

    virtual IMesh* GetDynamicMesh(IMaterial* pMaterial, int nHWSkinBoneCount, bool bBuffered,
                                  IMesh* pVertexOverride, IMesh* pIndexOverride) override
    {
        return m_pDynamicMesh;
    }

    virtual IMesh* GetDynamicMeshEx(IMaterial* pMaterial, VertexFormat_t vertexFormat,
                                    int nHWSkinBoneCount, bool bBuffered,
                                    IMesh* pVertexOverride, IMesh* pIndexOverride) override
    {
        return m_pDynamicMesh;
    }

    virtual bool IsDepthWriteEnabled(StateSnapshot_t id) const override
    {
        (void)id;
        return m_State.State().m_bDepthWrite;
    }

    virtual VertexFormat_t ComputeVertexFormat(int numSnapshots, StateSnapshot_t* pIds) const override
    {
        return VERTEX_POSITION;
    }

    virtual VertexFormat_t ComputeVertexUsage(int numSnapshots, StateSnapshot_t* pIds) const override
    {
        return VERTEX_POSITION;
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
        (void)depth;
        (void)numCopies;
        (void)pTextureGroupName;

        EnsureManagers();
        if (!m_pTextureManager)
        {
            return INVALID_SHADERAPI_TEXTURE_HANDLE;
        }

        const bool bCubemap = (flags & TEXTURE_CREATE_CUBEMAP) != 0;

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

        return handle.IsValid() ? (ShaderAPITextureHandle_t)handle.m_nID
                                : INVALID_SHADERAPI_TEXTURE_HANDLE;
    }

    virtual void DeleteTexture(ShaderAPITextureHandle_t textureHandle) override
    {
        if (m_pTextureManager && textureHandle != INVALID_SHADERAPI_TEXTURE_HANDLE)
        {
            m_pTextureManager->FreeTextureByID((uint32_t)textureHandle);
        }
    }

    virtual void ModifyTexture(ShaderAPITextureHandle_t textureHandle) override
    {
        m_hModifyTexture = textureHandle;
    }

    virtual void TexImage2D(int level, int cubeFaceID, ImageFormat dstFormat, int zOffset,
                            int width, int height, ImageFormat srcFormat, bool bSrcIsTiled,
                            void* imageData) override
    {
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

    virtual void BindTexture(Sampler_t sampler, ShaderAPITextureHandle_t textureHandle) override
    {
        if (m_pTextureManager && textureHandle != INVALID_SHADERAPI_TEXTURE_HANDLE)
        {
            m_pTextureManager->BindTexture((uint32_t)textureHandle, (uint32_t)sampler);
        }
    }

    virtual void SetRenderTarget(ShaderAPITextureHandle_t colorTextureHandle,
                                 ShaderAPITextureHandle_t depthTextureHandle) override
    {
        (void)colorTextureHandle;
        (void)depthTextureHandle;
        if (m_pFramebuffer)
        {
            m_pFramebuffer->SetRenderTarget(0);
        }
    }

    // Gates real texture uploads: ctexture.cpp skips the download entirely
    // when this is false, so leaving it at the stub default would mean no
    // texture ever reaches the GPU. Upstream this tracks "device not lost";
    // here it just means SetMode() has run.
    //
    // NOTE: cmaterialsystem.cpp also reads this as its "device ready" signal
    // when picking a thread mode, so returning true makes queued rendering
    // eligible. main.cpp calls AllowThreading(false) to keep the material
    // system single-threaded during bring-up rather than relying on this.
    virtual bool CanDownloadTextures() const override
    {
        const_cast<CWiiUShaderAPI*>(this)->EnsureManagers();
        return m_pTextureManager != NULL;
    }

    //--------------------------------------------------------------------------
    // Frame
    //--------------------------------------------------------------------------
    virtual void BeginFrame() override
    {
        if (m_pFramebuffer)
        {
            m_pFramebuffer->BeginFrame();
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
    virtual int MaxTextureAspectRatio() const override { return 8192; }
    virtual int TextureMemorySize() const override { return 512 * 1024 * 1024; }
    virtual int MaxViewports() const override { return 1; }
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
    CWiiURenderState m_State;
    gx2::CGX2Framebuffer* m_pFramebuffer;
    gx2::CGX2TextureManager* m_pTextureManager;
    gx2::CGX2Mesh* m_pDynamicMesh;
    gx2::CGX2ShaderManager* m_pShaderManager;
    gx2::CGX2RenderState* m_pRenderState;

    // Target of the current ModifyTexture()/TexImage2D() pair.
    ShaderAPITextureHandle_t m_hModifyTexture = INVALID_SHADERAPI_TEXTURE_HANDLE;

    // GetDisplayDeviceName returns char*, so it cannot hand back a literal.
    char m_szDisplayName[16] = "Wii U GX2";
};

// Declared ahead of the device manager, which drives its SetMode().
static CWiiUShaderAPI g_ShaderAPIWiiU;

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

    virtual bool GetRecommendedConfigurationInfo(int nAdapter, int nDXLevel,
                                                 KeyValues* pConfiguration) override
    {
        return false;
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
        pInfo->m_nWidth = 1280;
        pInfo->m_nHeight = 720;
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
static CShaderDeviceMgrWiiU g_ShaderDeviceMgrWiiU;
static CShaderShadowWiiU g_ShaderShadowWiiU;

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
EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CShaderShadowWiiU, IShaderShadow,
                                  SHADERSHADOW_INTERFACE_VERSION, g_ShaderShadowWiiU)
