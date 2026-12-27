//=============================================================================
// GX2 texture management.
//
// Purpose:
//   Manages GPU texture allocation, upload, and binding for the Wii U GX2
//   backend. Bridges VTF (Valve Texture Format) from the material system to
//   GX2 native surfaces.
//
// Allocation notes:
//   A GX2 texture is a GX2Texture (surface + register block), and its image
//   memory has to be allocated at the alignment GX2CalcSurfaceSizeAndAlignment
//   reports and flushed out of the CPU cache before the GPU reads it. Plain
//   new/malloc gives neither, which is why this went through memalign and
//   GX2Invalidate rather than operator new.
//=============================================================================

#pragma once

#include <stdint.h>
#include <gx2/surface.h>
#include <gx2/texture.h>

#include "gx2_sampler.h"

namespace gx2
{
    // A cube surface is six slices of one allocation, in GX2's face order:
    // +X, -X, +Y, -Y, +Z, -Z. VTF stores its faces in the same order, so a
    // face index passes straight through without remapping.
    static const uint32_t MAX_CUBE_FACES = 6;

    //------------------------------------------------------------------------
    // Texture handle wrapper.
    //------------------------------------------------------------------------
    struct TextureHandle
    {
        uint32_t m_nID;
        GX2Texture* m_pTexture;

        // Render targets only (docs/RENDERER.md section 8). A colour target
        // is a GX2ColorBuffer and a GX2Texture over ONE surface: both structs
        // carry a copy of the same GX2Surface - same image pointer, format,
        // tile mode, swizzle and pitch - so what is drawn through the colour
        // buffer is what the texture unit samples. A depth target keeps its
        // surface in a GX2DepthBuffer; its GX2Texture exists to own the image
        // and keep the handle valid, and is never sampled. m_pTexture's
        // surface.image is the one owner of the memory in both cases.
        GX2ColorBuffer* m_pColorBuffer;
        GX2DepthBuffer* m_pDepthBuffer;

        // HL2U: the frame serial the texture was last bound in (gx2_frame.h),
        // so a CPU write into its image can wait for a frame still on the
        // GPU when hl2u_gpu_pipeline is 1. Mutable: set through the const
        // handle FindTexture returns.
        mutable uint32_t m_nGpuUseSerial;

        TextureHandle() : m_nID(0), m_pTexture(NULL), m_pColorBuffer(NULL), m_pDepthBuffer(NULL),
                          m_nGpuUseSerial(0) {}
        bool IsValid() const { return m_nID != 0 && m_pTexture != NULL; }
        bool IsRenderTarget() const { return m_pColorBuffer != NULL || m_pDepthBuffer != NULL; }
    };

    // True for the depth formats that carry a stencil channel.
    bool DepthFormatHasStencil(uint32_t nFormat);

    // The depth(-stencil) format render targets use: 24-bit unorm depth with
    // 8 bits of stencil, Valve's D3DFMT_D24S8. Numerically the same value as
    // GX2_SURFACE_FORMAT_UNORM_R24_X8; with USE_DEPTH_BUFFER it is D24_S8.
    static const uint32_t GX2_DEPTH_FORMAT_UNORM_D24_S8 = 0x011u;

    // Bytes of untiled source data one mip of this surface expects. Upload
    // paths must size their copy from this, never from width*height*4.
    uint32_t SurfaceLevelSize(const GX2Texture* pTexture);

    //------------------------------------------------------------------------
    // GX2 texture manager.
    //------------------------------------------------------------------------
    // Set by the shader API (gx2_texture.cpp uses it after GX2CopySurface):
    // restores the context state and the bound target, viewport and scissor.
    extern void (*g_pfnRestoreAfterGX2Op)();

    class CGX2TextureManager
    {
    public:
        CGX2TextureManager();
        ~CGX2TextureManager();

        // Initialize the texture manager.
        bool Initialize();

        // Shut down and free all textures.
        void Shutdown();

        // Allocate a new texture. format is a GX2SurfaceFormat; nCompMap is a
        // GX2Texture::compMap value (see gx2_format.h). A cubemap allocates
        // six slices and a cube surface dim - binding a 2D surface where the
        // shader expects a cube makes the texture unit read past the end of
        // the allocation.
        TextureHandle AllocateTexture(uint32_t width, uint32_t height, uint32_t format,
                                      uint32_t nMipLevels = 1,
                                      uint32_t nCompMap = 0x00010203u,
                                      bool bCubemap = false);

        // Allocate a colour render target: a tiled surface (GX2_TILE_MODE_
        // DEFAULT, resolved by GX2CalcSurfaceSizeAndAlignment) that is both a
        // GX2ColorBuffer and a sampleable GX2Texture. Tiled, so the CPU
        // upload paths refuse it - nothing uploads into a render target.
        // pszName is for the log line only.
        TextureHandle AllocateRenderTarget(uint32_t width, uint32_t height, uint32_t format,
                                           uint32_t nCompMap, const char* pszName);

        // Allocate a D24S8 depth-stencil target (Valve's CreateDepthTexture).
        TextureHandle AllocateDepthTarget(uint32_t width, uint32_t height, const char* pszName);

        // Bytes of image memory held by live render targets, colour and depth.
        uint32_t RenderTargetBytes() const { return m_nRenderTargetBytes; }

        // Free a texture.
        void FreeTexture(TextureHandle& handle);

        // Free a texture by ID. Returns false if the ID is unknown.
        bool FreeTextureByID(uint32_t nID);

        // Look up a live texture by ID. Returns NULL if the ID is unknown.
        const TextureHandle* FindTexture(uint32_t nID) const
        {
            const int nSlot = SlotForID(nID);
            return nSlot >= 0 ? &m_Textures[nSlot] : NULL;
        }

        // Upload pixel data to a texture and flush it to the GPU.
        void UploadTextureData(uint32_t nID, const void* pData, uint32_t nDataSize);

        // Upload one mip level. Level 0 lands in surface.image, higher levels
        // in the mip chain at the offset GX2 computed for them. The material
        // system uploads a whole VTF frame at a time, so a texture allocated
        // with a mip chain has to have every level written - a level left
        // zeroed is not invisible, it is sampled as black once the texture is
        // far enough away for the mip filter to reach it.
        //
        // nFace selects a slice of a cubemap. A cube surface holds its six
        // faces as slices of one allocation, so a level's size covers all of
        // them and each face has to be addressed inside it - writing every
        // face to offset zero would leave five of them black and stack six
        // images on top of each other in the sixth.
        void UploadTextureLevel(uint32_t nID, uint32_t nLevel,
                                const void* pData, uint32_t nDataSize,
                                uint32_t nFace = 0);

        // Batch multiple mip-level uploads of a tiled texture into a single
        // GPU invalidate + context restore + GX2DrawDone synchronization.
        void BeginBatchUpload();
        void EndBatchUpload();

        // Blit a sub-rectangle into mip level 0. This is how vgui fills a font
        // page: the page is allocated once and each glyph is written into it
        // as it is rasterised, so a no-op here leaves the page holding
        // whatever it was allocated with and text renders as noise.
        // Uncompressed formats only - a block-compressed sub-rect would have
        // to be block-aligned, and nothing asks for one.
        void UploadTextureSubRect(uint32_t nID, uint32_t nX, uint32_t nY,
                                  uint32_t nWidth, uint32_t nHeight,
                                  const void* pData, uint32_t nSrcStride,
                                  uint32_t nBytesPerTexel);

        // Re-point the texture unit's component selectors.
        //
        // The compMap is chosen when the surface is allocated, from the format
        // CTexture was created with - but the bytes that arrive later come from
        // a VTF whose format need not match it (a procedural RGBA8888 texture
        // regenerates as BGRA8888, for one). The upload knows the real byte
        // order, so it gets to correct the selectors.
        void SetComponentMap(uint32_t nID, uint32_t nCompMap);
        // The Source ImageFormat the texture was created with.
        //
        // The surface only records a GX2SurfaceFormat, and that mapping is
        // not reversible - several Source formats share one GX2 format and
        // differ only by component map. TexLock has to hand CPixelWriter a
        // Source format, so the original is kept rather than guessed at.
        void SetSourceFormat(uint32_t nID, int nImageFormat)
        {
            const int nSlot = SlotForID(nID);
            if (nSlot >= 0)
            {
                m_SourceFormats[nSlot] = nImageFormat;
            }
        }

        // -1 when nothing was recorded for this texture.
        int GetSourceFormat(uint32_t nID) const
        {
            const int nSlot = SlotForID(nID);
            return nSlot >= 0 ? m_SourceFormats[nSlot] : -1;
        }
        // Per-texture sampler state.
        //
        // A GX2 sampler is not part of a texture, and the cache keeps them
        // shared - but Source's API for setting filter and wrap
        // (TexMinFilter / TexMagFilter / TexWrap, driven from
        // CTexture::SetFilteringAndClampingMode) is per texture. So the
        // *state* is recorded here and resolved to a shared sampler object at
        // bind time, which keeps both models intact.
        void SetSamplerState(uint32_t nID, const SamplerKey_t& key)
        {
            const int nSlot = SlotForID(nID);
            if (nSlot >= 0)
            {
                m_SamplerStates[nSlot] = key;
                m_bHasSamplerState[nSlot] = true;
                ++m_nStateEpoch;
            }
        }

        // The recorded state, or NULL if the texture never had any set.
        const SamplerKey_t* GetSamplerState(uint32_t nID) const
        {
            const int nSlot = SlotForID(nID);
            if (nSlot < 0)
            {
                return NULL;
            }
            return m_bHasSamplerState[nSlot] ? &m_SamplerStates[nSlot] : NULL;
        }
        // Bind a texture to a pixel sampler unit.
        void BindTexture(uint32_t nID, uint32_t nSamplerUnit);

        // Create a simple white placeholder texture (for material initialization).
        TextureHandle CreatePlaceholderWhiteTexture();

        // Number of live textures, for diagnostics.
        int TextureCount() const { return m_nTextureCount; }

        // HL2U (perf): changes whenever what a texture ID resolves to may
        // have changed - a texture registered or freed, its sampler state or
        // component map set, Shutdown. CWiiUShaderAPI::CommitTextures keeps
        // each sampler unit's resolved texture and sampler while this and
        // the bound ID are unchanged.
        uint32_t StateEpoch() const { return m_nStateEpoch; }

    private:

        // HL2 maps reference textures in the thousands. This is still a fixed
        // pool rather than a growable one, but it is sized so that a normal
        // map does not silently run out and hand back invalid handles.
        static const int MAX_TEXTURES = 4096;
        TextureHandle m_Textures[MAX_TEXTURES];

        //--------------------------------------------------------------------
        // ID -> slot, in constant time.
        //
        // A texture ID carries its own slot index in the low bits and a
        // generation counter above them, so a lookup is a mask and one
        // validation rather than a scan of the pool. That matters because the
        // bind path performs several lookups per texture per pass, and the pool
        // is 4096 entries: a map's worth of comparisons per draw is not
        // something a 1.24GHz in-order core absorbs quietly.
        //
        // The generation is what makes reuse safe. Encoding only the slot would
        // let a freed handle silently address whichever texture landed in that
        // slot next - a use-after-free that reads as a wrong texture rather
        // than as a crash. Bumping the generation on free means a stale ID
        // fails the validation instead.
        //--------------------------------------------------------------------
        static const uint32_t SLOT_BITS = 12;   // 4096 slots
        static const uint32_t SLOT_MASK = (1u << SLOT_BITS) - 1u;

        int SlotForID(uint32_t nID) const
        {
            const uint32_t nSlot = nID & SLOT_MASK;
            if (nID == 0 || nSlot >= (uint32_t)MAX_TEXTURES)
            {
                return -1;
            }
            return m_Textures[nSlot].m_nID == nID ? (int)nSlot : -1;
        }

        // Generation for each slot, incremented whenever one is freed.
        uint32_t m_SlotGeneration[MAX_TEXTURES];

        // O(1) intrusive free-slot list and live texture count.
        int m_NextFreeSlot[MAX_TEXTURES];
        int m_nFirstFreeSlot;
        int m_nTextureCount;

        // Parallel to m_Textures. m_bHasSamplerState marks entries that
        // Source actually set, so a texture it never touched keeps the
        // cache's default rather than an accidental all-zero key.
        SamplerKey_t m_SamplerStates[MAX_TEXTURES];
        bool m_bHasSamplerState[MAX_TEXTURES];

        // Also parallel to m_Textures; -1 means never set.
        int m_SourceFormats[MAX_TEXTURES];

        // HL2U: parallel to m_Textures. A block-compressed cubemap is
        // stored decoded to R8G8B8A8; this is the GX2 BC format its uploads
        // arrive in, or 0. See AllocateTexture.
        uint32_t m_DecodedCubeFormat[MAX_TEXTURES];

        // First free slot in O(1), or -1.
        int FindFreeSlot() const { return m_nFirstFreeSlot; }

        // A level of a tiled block-compressed texture, via GX2CopySurface.
        void UploadTiledLevel(GX2Texture* pTexture, uint32_t nLevel, uint32_t nSlice,
                              const void* pData, uint32_t nDataSize);
        void FlushBatchUpload();

        // Puts a built texture (and its target structs) into a slot.
        TextureHandle Register(int nSlot, GX2Texture* pTexture,
                               GX2ColorBuffer* pColorBuffer, GX2DepthBuffer* pDepthBuffer);

        uint32_t m_nRenderTargetBytes;

        uint32_t m_nStateEpoch = 1;

        static const int MAX_BATCH_STAGING = 32;
        bool m_bBatchUpload = false;
        GX2Texture* m_pBatchTexture = NULL;
        void* m_BatchStaging[MAX_BATCH_STAGING] = {};
        // One block the levels being tiled are staged in, kept for the life
        // of the manager (StagingAlloc).
        static const uint32_t STAGING_ARENA_BYTES = 6u * 1024u * 1024u;
        uint8_t* m_pStagingArena = NULL;
        uint32_t m_nStagingUsed = 0;
        void* StagingAlloc(uint32_t nBytes, uint32_t nAlign);
        void StagingFree(void* p);
        int m_nBatchStagingCount = 0;
    };

}  // namespace gx2
