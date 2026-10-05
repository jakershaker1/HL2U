//=============================================================================
// GX2 texture management implementation.
//=============================================================================

#include "gx2_texture.h"
#include "gx2_trace.h"
#include <gx2/mem.h>
#include <gx2/texture.h>
#include <whb/log.h>
#include <malloc.h>   // memalign - newlib puts it here, not in stdlib.h
#include <stdlib.h>
#include <string.h>

namespace gx2
{
    namespace
    {
        // Frees the image memory a GX2Texture owns and the texture itself.
        void DestroyTexture(GX2Texture* pTexture)
        {
            if (!pTexture)
            {
                return;
            }

            if (pTexture->surface.image)
            {
                free(pTexture->surface.image);
                pTexture->surface.image = NULL;
            }
            if (pTexture->surface.mipmaps)
            {
                free(pTexture->surface.mipmaps);
                pTexture->surface.mipmaps = NULL;
            }
            free(pTexture);
        }

        // HL2U (R16-R): the render-target structs share pTexture's image, so
        // only the structs themselves are freed here.
        void DestroyTargets(TextureHandle& handle)
        {
            if (handle.m_pColorBuffer)
            {
                free(handle.m_pColorBuffer);
                handle.m_pColorBuffer = NULL;
            }
            if (handle.m_pDepthBuffer)
            {
                free(handle.m_pDepthBuffer);
                handle.m_pDepthBuffer = NULL;
            }
        }

        // A tiled surface (a render target) has no row layout a CPU copy can
        // write into; the upload paths refuse one rather than scramble it.
        bool IsLinear(const GX2Texture* pTexture)
        {
            return pTexture->surface.tileMode == GX2_TILE_MODE_LINEAR_ALIGNED ||
                   pTexture->surface.tileMode == GX2_TILE_MODE_LINEAR_SPECIAL;
        }
    }

    bool DepthFormatHasStencil(uint32_t nFormat)
    {
        // UNORM_D24_S8, FLOAT_D24_S8, FLOAT_D32_S8X24.
        return nFormat == 0x011u || nFormat == 0x811u || nFormat == 0x81cu;
    }

    CGX2TextureManager::CGX2TextureManager()
        : m_nRenderTargetBytes(0)
    {
        // TextureHandle's default ctor zeroes each slot.
        memset(m_bHasSamplerState, 0, sizeof(m_bHasSamplerState));
        for (int i = 0; i < MAX_TEXTURES; ++i)
        {
            // From 1, so the low bits can never make an ID of 0 - that
            // value is INVALID_SHADERAPI_TEXTURE_HANDLE.
            m_SlotGeneration[i] = 1;
        }
        for (int i = 0; i < MAX_TEXTURES; ++i)
        {
            m_SourceFormats[i] = -1;
        }
    }

    CGX2TextureManager::~CGX2TextureManager()
    {
        Shutdown();
    }

    bool CGX2TextureManager::Initialize()
    {
        WHBLogPrintf("HL2U: GX2TextureManager initialized (%d slots)", MAX_TEXTURES);
        return true;
    }

    void CGX2TextureManager::Shutdown()
    {
        for (int i = 0; i < MAX_TEXTURES; ++i)
        {
            if (m_Textures[i].IsValid())
            {
                DestroyTargets(m_Textures[i]);
                DestroyTexture(m_Textures[i].m_pTexture);
                m_Textures[i] = TextureHandle();
            }
        }
        m_nRenderTargetBytes = 0;
    }

    int CGX2TextureManager::TextureCount() const
    {
        int nCount = 0;
        for (int i = 0; i < MAX_TEXTURES; ++i)
        {
            if (m_Textures[i].IsValid())
            {
                ++nCount;
            }
        }
        return nCount;
    }

    uint32_t SurfaceLevelSize(const GX2Texture* pTexture)
    {
        if (!pTexture)
        {
            return 0;
        }

        // pitch is in texels, and for block-compressed formats GX2 reports it
        // in texels too, so derive from imageSize/mipLevels rather than
        // trying to recompute bytes-per-texel here.
        return pTexture->surface.imageSize;
    }

    TextureHandle CGX2TextureManager::AllocateTexture(uint32_t width, uint32_t height,
                                                      uint32_t format, uint32_t nMipLevels,
                                                      uint32_t nCompMap, bool bCubemap)
    {
        TextureHandle result;

        if (width == 0 || height == 0)
        {
            WHBLogPrintf("HL2U: refusing to allocate %ux%u texture", width, height);
            return result;
        }

        int nSlot = -1;
        for (int i = 0; i < MAX_TEXTURES; ++i)
        {
            if (!m_Textures[i].IsValid())
            {
                nSlot = i;
                break;
            }
        }

        if (nSlot < 0)
        {
            WHBLogPrintf("HL2U: texture pool exhausted (%d slots) - cannot allocate %ux%u",
                         MAX_TEXTURES, width, height);
            return result;
        }

        GX2Texture* pTexture = (GX2Texture*)memalign(64, sizeof(GX2Texture));
        if (!pTexture)
        {
            WHBLogPrintf("HL2U: out of memory allocating GX2Texture");
            return result;
        }
        memset(pTexture, 0, sizeof(GX2Texture));

        // A GX2 cubemap is a 6-slice cube surface. GX2CalcSurfaceSizeAndAlignment
        // sizes all six faces from depth, so this has to be set before the call.
        const uint32_t nSlices = bCubemap ? 6u : 1u;

        pTexture->surface.dim = bCubemap ? GX2_SURFACE_DIM_TEXTURE_CUBE
                                         : GX2_SURFACE_DIM_TEXTURE_2D;
        pTexture->surface.width = width;
        pTexture->surface.height = height;
        pTexture->surface.depth = nSlices;
        pTexture->surface.mipLevels = nMipLevels;
        pTexture->surface.format = (GX2SurfaceFormat)format;
        pTexture->surface.aa = GX2_AA_MODE1X;
        pTexture->surface.use = GX2_SURFACE_USE_TEXTURE;

        // LINEAR_ALIGNED, not DEFAULT.
        //
        // GX2_TILE_MODE_DEFAULT picks a *tiled* layout, in which texels are
        // reordered into GPU-friendly blocks. Uploading untiled source data
        // into one - which is what every Source asset is - scrambles the
        // image, and does so quietly: the texture samples, it just looks like
        // noise. A linear surface is sampled directly, so an untiled copy is
        // correct as written.
        //
        // The cost is sampling throughput, not correctness. Retiling on
        // upload (a linear staging surface plus GX2CopySurface) is the
        // performance answer and belongs with the rest of the M6 work; see
        // docs/RENDERER.md section 7.1. Lightmap pages want to stay linear
        // even then, because they take partial sub-rect updates every frame.
        pTexture->surface.tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
        pTexture->surface.swizzle = 0;
        pTexture->viewNumMips = nMipLevels;
        pTexture->viewNumSlices = nSlices;
        pTexture->compMap = nCompMap;

        // GX2 computes both the real image size (including tiling padding) and
        // the alignment the GPU requires. Both have to come from here rather
        // than from width*height*bpp.
        GX2CalcSurfaceSizeAndAlignment(&pTexture->surface);

        if (pTexture->surface.imageSize == 0)
        {
            WHBLogPrintf("HL2U: GX2 reported zero image size for %ux%u format=0x%x",
                         width, height, format);
            free(pTexture);
            return result;
        }

        pTexture->surface.image = memalign(pTexture->surface.alignment,
                                           pTexture->surface.imageSize);
        if (!pTexture->surface.image)
        {
            WHBLogPrintf("HL2U: out of memory for %ux%u texture image (%u bytes, align %u)",
                         width, height, pTexture->surface.imageSize,
                         pTexture->surface.alignment);
            free(pTexture);
            return result;
        }
        memset(pTexture->surface.image, 0, pTexture->surface.imageSize);

        // Mip chains live in their own allocation; GX2 sizes it for us.
        if (nMipLevels > 1 && pTexture->surface.mipmapSize > 0)
        {
            pTexture->surface.mipmaps = memalign(pTexture->surface.alignment,
                                                 pTexture->surface.mipmapSize);
            if (!pTexture->surface.mipmaps)
            {
                WHBLogPrintf("HL2U: out of memory for %ux%u mip chain (%u bytes)",
                             width, height, pTexture->surface.mipmapSize);
                free(pTexture->surface.image);
                free(pTexture);
                return result;
            }
            memset(pTexture->surface.mipmaps, 0, pTexture->surface.mipmapSize);
        }

        // Only now, with the image and mip pointers in place.
        //
        // GX2InitTextureRegs builds the descriptor the texture unit reads, and
        // it builds it from the surface as it finds it. Calling it before the
        // image was allocated - which is what this used to do - hands it a
        // surface whose base address is still null. Whether that matters
        // depends on the GX2 implementation: decaf re-reads the address when
        // the texture is bound, so it would look fine there, while an
        // implementation that bakes the address into the descriptor here would
        // sample from nothing. Initialising registers from a half-built
        // surface is wrong either way.
        GX2InitTextureRegs(pTexture);

        WHBLogPrintf("HL2U: texture %ux%u fmt=0x%x pitch=%u imageSize=%u align=%u "
                     "tile=%u mips=%u",
                     width, height, format, pTexture->surface.pitch,
                     pTexture->surface.imageSize, pTexture->surface.alignment,
                     (uint32_t)pTexture->surface.tileMode, nMipLevels);

        result.m_nID = (m_SlotGeneration[nSlot] << SLOT_BITS) | (uint32_t)nSlot;
        result.m_pTexture = pTexture;
        m_Textures[nSlot] = result;

        GX2_TRACE("HL2U: allocated texture ID %u (%ux%u format=0x%x, %u bytes)",
                  result.m_nID, width, height, format, pTexture->surface.imageSize);
        return result;
    }

    namespace
    {
        // Bytes per 4x4 block, or 0 if the format is not block compressed.
        //
        // The low byte identifies the format; the SRGB variants set a high bit
        // and are otherwise the same layout.
        uint32_t BytesPerBlock(uint32_t nFormat)
        {
            switch (nFormat & 0xFFu)
            {
            case 0x31: return 8;   // BC1
            case 0x34: return 8;   // BC4
            case 0x32: return 16;  // BC2
            case 0x33: return 16;  // BC3
            case 0x35: return 16;  // BC5
            default:   return 0;
            }
        }

        //--------------------------------------------------------------------
        // Copy one tightly-packed level into a GX2 surface's padded layout.
        //
        // Two things make this more than a memcpy:
        //
        //  - GX2 pads pitch, and pads it to a minimum. A 128x128 BC1 level is
        //    8KB of data in a 16KB slot, because the pitch stays at 64 blocks
        //    however small the level gets. Copying it flat fills the first
        //    half and leaves the rest zeroed, which samples as black.
        //
        //  - For a compressed format, surface.pitch counts *blocks* and a row
        //    is a row of blocks - height/4 of them, not height. Using texel
        //    rows copies a quarter of the data at four times the stride.
        //--------------------------------------------------------------------
        void CopyLevelIntoSurface(uint8_t* pDst, const GX2Surface& level,
                                  const void* pSrc, uint32_t nSrcSize)
        {
            const uint32_t nBlockBytes = BytesPerBlock((uint32_t)level.format);

            uint32_t nRows = 0;
            uint32_t nDstRow = 0;
            uint32_t nSrcRow = 0;

            if (nBlockBytes != 0)
            {
                nRows = (level.height + 3u) / 4u;
                nDstRow = level.pitch * nBlockBytes;
                nSrcRow = ((level.width + 3u) / 4u) * nBlockBytes;
            }
            else if (level.pitch != 0 && level.height != 0)
            {
                // Bytes per texel come from the surface GX2 just sized, so no
                // format table is needed for the uncompressed cases.
                const uint32_t nTexelBytes =
                    level.imageSize / (level.pitch * level.height);
                if (nTexelBytes == 0)
                {
                    return;
                }
                nRows = level.height;
                nDstRow = level.pitch * nTexelBytes;
                nSrcRow = level.width * nTexelBytes;
            }

            if (nRows == 0 || nDstRow == 0 || nSrcRow == 0)
            {
                return;
            }

            const uint8_t* p = static_cast<const uint8_t*>(pSrc);
            const uint32_t nCopy = nSrcRow < nDstRow ? nSrcRow : nDstRow;

            for (uint32_t y = 0; y < nRows; ++y)
            {
                if ((y + 1u) * nSrcRow > nSrcSize ||
                    y * nDstRow + nCopy > level.imageSize)
                {
                    break;
                }
                memcpy(pDst + y * nDstRow, p + y * nSrcRow, nCopy);
            }
        }
    }

    void CGX2TextureManager::SetSourceFormat(uint32_t nID, int nImageFormat)
    {
        const int nSlot = SlotForID(nID);
        if (nSlot >= 0)
        {
            m_SourceFormats[nSlot] = nImageFormat;
        }
    }

    int CGX2TextureManager::GetSourceFormat(uint32_t nID) const
    {
        const int nSlot = SlotForID(nID);
        return nSlot >= 0 ? m_SourceFormats[nSlot] : -1;
    }

    void CGX2TextureManager::SetSamplerState(uint32_t nID, const SamplerKey_t& key)
    {
        if (nID == 0)
        {
            return;
        }

        const int nSlot = SlotForID(nID);
        if (nSlot >= 0)
        {
            m_SamplerStates[nSlot] = key;
            m_bHasSamplerState[nSlot] = true;
        }
    }

    const SamplerKey_t* CGX2TextureManager::GetSamplerState(uint32_t nID) const
    {
        if (nID == 0)
        {
            return NULL;
        }

        const int nSlot = SlotForID(nID);
        if (nSlot < 0)
        {
            return NULL;
        }
        return m_bHasSamplerState[nSlot] ? &m_SamplerStates[nSlot] : NULL;
    }

    const TextureHandle* CGX2TextureManager::FindTexture(uint32_t nID) const
    {
        if (nID == 0)
        {
            return NULL;
        }

        const int nSlot = SlotForID(nID);
        return nSlot >= 0 ? &m_Textures[nSlot] : NULL;
    }

    void CGX2TextureManager::FreeTexture(TextureHandle& handle)
    {
        if (!handle.IsValid())
        {
            return;
        }

        FreeTextureByID(handle.m_nID);
        handle.m_nID = 0;
        handle.m_pTexture = NULL;
    }

    bool CGX2TextureManager::FreeTextureByID(uint32_t nID)
    {
        if (nID == 0)
        {
            return false;
        }

        const int nSlot = SlotForID(nID);
        if (nSlot < 0)
        {
            return false;
        }

        if (m_Textures[nSlot].IsRenderTarget())
        {
            const uint32_t nBytes = m_Textures[nSlot].m_pTexture->surface.imageSize;
            m_nRenderTargetBytes = (m_nRenderTargetBytes > nBytes)
                                       ? m_nRenderTargetBytes - nBytes : 0;
        }
        DestroyTargets(m_Textures[nSlot]);
        DestroyTexture(m_Textures[nSlot].m_pTexture);
        m_Textures[nSlot] = TextureHandle();

        // Any ID still referring to this slot is now stale, and will fail
        // SlotForID rather than addressing whatever is allocated here next.
        ++m_SlotGeneration[nSlot];
        m_bHasSamplerState[nSlot] = false;
        m_SourceFormats[nSlot] = -1;
        return true;
    }

    //------------------------------------------------------------------------
    // Upload mip level 0. Thin wrapper so both upload paths share one copy
    // routine - level 0 has the same padded-pitch and block-row problems as
    // any other level, it just happened to hit the case where they cancel.
    //------------------------------------------------------------------------
    void CGX2TextureManager::UploadTextureData(uint32_t nID, const void* pData,
                                               uint32_t nDataSize)
    {
        UploadTextureLevel(nID, 0, pData, nDataSize);
    }

    //------------------------------------------------------------------------
    // Upload a single mip level.
    //------------------------------------------------------------------------
    void CGX2TextureManager::UploadTextureLevel(uint32_t nID, uint32_t nLevel,
                                                const void* pData, uint32_t nDataSize,
                                                uint32_t nFace)
    {
        const TextureHandle* pHandle = FindTexture(nID);
        if (!pHandle || !pHandle->IsValid() || !pData || nDataSize == 0)
        {
            return;
        }

        GX2Texture* pTexture = pHandle->m_pTexture;
        if (nLevel >= pTexture->surface.mipLevels)
        {
            return;
        }
        if (!IsLinear(pTexture))
        {
            WHBLogPrintf("HL2U: upload into tiled texture %u (a render target) refused", nID);
            return;
        }

        // mipLevelOffset does NOT start at level 1.
        //
        // Entry 0 holds the *image* size, not an offset into the mip chain;
        // level 1 sits at the base of the mip allocation and entry n names
        // level n+1. Measured on a 512x512 BC1 surface, the table came back
        // [131072, 32768, 49152, 57344] with imageSize 131072 and mipmapSize
        // 61440, and the padded level sizes 32768 + 16384 + 8192 + 4096 sum to
        // exactly 61440 - so entry 1 is where level 2 starts.
        //
        // Reading entry 0 as level 1 does not merely misplace a mip: it writes
        // 32KB at offset 131072 of a 60KB allocation. The visible symptom was a
        // texture that went black under minification, because level 1 stayed
        // zeroed while the write landed somewhere else entirely.
        uint8_t* pDst = NULL;
        uint32_t nOffset = 0;
        uint32_t nBudget = 0;
        if (nLevel == 0)
        {
            pDst = static_cast<uint8_t*>(pTexture->surface.image);
            nBudget = pTexture->surface.imageSize;
        }
        else if (pTexture->surface.mipmaps)
        {
            nOffset = (nLevel == 1)
                          ? 0u
                          : pTexture->surface.mipLevelOffset[nLevel - 1];
            pDst = static_cast<uint8_t*>(pTexture->surface.mipmaps) + nOffset;
            nBudget = pTexture->surface.mipmapSize;
        }

        if (!pDst)
        {
            return;
        }

        // A level's own pitch and size come from GX2, not from halving the
        // parent's: pitch is padded to a minimum, so small levels sit in slots
        // several times their tight size.
        GX2Surface scratch = pTexture->surface;
        scratch.width = pTexture->surface.width >> nLevel;
        scratch.height = pTexture->surface.height >> nLevel;
        if (scratch.width == 0) scratch.width = 1;
        if (scratch.height == 0) scratch.height = 1;
        scratch.mipLevels = 1;
        scratch.image = NULL;
        scratch.mipmaps = NULL;
        GX2CalcSurfaceSizeAndAlignment(&scratch);

        // For a cube this level spans six slices, so its size is the whole set
        // and one face sits at a stride into it.
        const uint32_t nSlices = (pTexture->surface.depth > 0)
                                     ? pTexture->surface.depth : 1u;
        if (nFace >= nSlices)
        {
            return;
        }

        // One slice of the same level, which is what a face's bytes actually
        // describe. It also has to be what CopyLevelIntoSurface is given:
        // that derives bytes-per-texel by dividing imageSize by pitch times
        // height, which on a six-slice surface comes out six times too large.
        GX2Surface face = scratch;
        face.dim = GX2_SURFACE_DIM_TEXTURE_2D;
        face.depth = 1;
        face.image = NULL;
        face.mipmaps = NULL;
        GX2CalcSurfaceSizeAndAlignment(&face);

        const uint32_t nSliceStride = scratch.imageSize / nSlices;
        const uint32_t nDstSize = face.imageSize;
        if (nDstSize == 0 || face.height == 0 || nDstSize > nSliceStride)
        {
            WHBLogPrintf("HL2U: texture %u level %u: a %u-byte face does not fit "
                         "a %u-byte slice - refused",
                         nID, nLevel, nDstSize, nSliceStride);
            return;
        }

        nOffset += nFace * nSliceStride;
        pDst += nFace * nSliceStride;

        // Refuse a write that would leave the allocation. This is the guard the
        // offset bug above walked straight past, and an out-of-bounds texture
        // upload corrupts whatever was allocated next - a fault a long way from
        // its cause.
        if (nOffset > nBudget || nDstSize > nBudget - nOffset)
        {
            WHBLogPrintf("HL2U: mip %u of texture %u would write %u bytes at %u of %u - refused",
                         nLevel, nID, nDstSize, nOffset, nBudget);
            return;
        }

        CopyLevelIntoSurface(pDst, face, pData, nDataSize);

        // The GPU does not see the CPU's cache.
        GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, pDst, nDstSize);
    }

    //------------------------------------------------------------------------
    // Blit a sub-rectangle into mip level 0.
    //------------------------------------------------------------------------
    void CGX2TextureManager::UploadTextureSubRect(uint32_t nID, uint32_t nX, uint32_t nY,
                                                  uint32_t nWidth, uint32_t nHeight,
                                                  const void* pData, uint32_t nSrcStride,
                                                  uint32_t nBytesPerTexel)
    {
        const TextureHandle* pHandle = FindTexture(nID);
        if (!pHandle || !pHandle->IsValid() || !pData ||
            nWidth == 0 || nHeight == 0 || nBytesPerTexel == 0)
        {
            return;
        }

        GX2Texture* pTexture = pHandle->m_pTexture;
        uint8_t* pImage = static_cast<uint8_t*>(pTexture->surface.image);
        if (!pImage || pTexture->surface.height == 0)
        {
            return;
        }
        if (!IsLinear(pTexture))
        {
            WHBLogPrintf("HL2U: sub-rect upload into tiled texture %u (a render target) refused", nID);
            return;
        }

        // Clip rather than trust the caller. A glyph landing past the edge of
        // the page would otherwise write over whatever allocation follows it,
        // and heap corruption from a font upload is a long way from where it
        // would be noticed.
        if (nX >= pTexture->surface.width || nY >= pTexture->surface.height)
        {
            return;
        }
        if (nX + nWidth > pTexture->surface.width)
        {
            nWidth = pTexture->surface.width - nX;
        }
        if (nY + nHeight > pTexture->surface.height)
        {
            nHeight = pTexture->surface.height - nY;
        }

        // The surface's row stride is its padded pitch, not its width.
        const uint32_t nDstStride = pTexture->surface.pitch * nBytesPerTexel;
        const uint32_t nRowBytes = nWidth * nBytesPerTexel;
        const uint8_t* pSrc = static_cast<const uint8_t*>(pData);

        if ((nY + nHeight - 1) * nDstStride + nX * nBytesPerTexel + nRowBytes >
            pTexture->surface.imageSize)
        {
            return;
        }

        for (uint32_t y = 0; y < nHeight; ++y)
        {
            memcpy(pImage + (nY + y) * nDstStride + nX * nBytesPerTexel,
                   pSrc + y * nSrcStride, nRowBytes);
        }

        GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, pImage,
                      pTexture->surface.imageSize);
    }

    void CGX2TextureManager::SetComponentMap(uint32_t nID, uint32_t nCompMap)
    {
        const TextureHandle* pHandle = FindTexture(nID);
        if (!pHandle || !pHandle->IsValid() ||
            pHandle->m_pTexture->compMap == nCompMap)
        {
            return;
        }

        pHandle->m_pTexture->compMap = nCompMap;

        // The descriptor the texture unit reads is built from the surface, so
        // changing a selector means rebuilding it.
        GX2InitTextureRegs(pHandle->m_pTexture);
    }

    void CGX2TextureManager::BindTexture(uint32_t nID, uint32_t nSamplerUnit)
    {
        const TextureHandle* pHandle = FindTexture(nID);
        if (!pHandle || !pHandle->IsValid())
        {
            return;
        }

        GX2SetPixelTexture(pHandle->m_pTexture, nSamplerUnit);
    }

    //------------------------------------------------------------------------
    // Render targets (HL2U R16-R; docs/RENDERER.md section 8).
    //------------------------------------------------------------------------
    int CGX2TextureManager::FindFreeSlot() const
    {
        for (int i = 0; i < MAX_TEXTURES; ++i)
        {
            if (!m_Textures[i].IsValid())
            {
                return i;
            }
        }
        return -1;
    }

    TextureHandle CGX2TextureManager::Register(int nSlot, GX2Texture* pTexture,
                                               GX2ColorBuffer* pColorBuffer,
                                               GX2DepthBuffer* pDepthBuffer)
    {
        TextureHandle result;
        result.m_nID = (m_SlotGeneration[nSlot] << SLOT_BITS) | (uint32_t)nSlot;
        result.m_pTexture = pTexture;
        result.m_pColorBuffer = pColorBuffer;
        result.m_pDepthBuffer = pDepthBuffer;
        m_Textures[nSlot] = result;
        if (result.IsRenderTarget())
        {
            m_nRenderTargetBytes += pTexture->surface.imageSize;
        }
        return result;
    }

    namespace
    {
        // Builds and allocates one tiled 2D surface. GX2_TILE_MODE_DEFAULT
        // lets GX2CalcSurfaceSizeAndAlignment pick the tiled mode the GPU
        // renders to (and write it back into tileMode), exactly as WHBGfx
        // builds the TV colour and depth buffers.
        //
        // The image is zeroed and the zeroes flushed out of the CPU cache
        // before the GPU touches it. Without the flush a dirty line written
        // back later - after the GPU has rendered into the surface - would
        // punch a hole of zeroes into the picture.
        GX2Texture* NewTargetSurface(uint32_t width, uint32_t height, uint32_t format,
                                     GX2SurfaceUse use)
        {
            GX2Texture* pTexture = (GX2Texture*)memalign(64, sizeof(GX2Texture));
            if (!pTexture)
            {
                return NULL;
            }
            memset(pTexture, 0, sizeof(GX2Texture));

            GX2Surface& surf = pTexture->surface;
            surf.dim = GX2_SURFACE_DIM_TEXTURE_2D;
            surf.width = width;
            surf.height = height;
            surf.depth = 1;
            surf.mipLevels = 1;
            surf.format = (GX2SurfaceFormat)format;
            surf.aa = GX2_AA_MODE1X;
            surf.use = use;
            surf.tileMode = GX2_TILE_MODE_DEFAULT;
            surf.swizzle = 0;
            GX2CalcSurfaceSizeAndAlignment(&surf);

            if (surf.imageSize == 0)
            {
                free(pTexture);
                return NULL;
            }
            surf.image = memalign(surf.alignment, surf.imageSize);
            if (!surf.image)
            {
                WHBLogPrintf("HL2U: [rt] out of memory for %ux%u target (%u bytes)",
                             width, height, surf.imageSize);
                free(pTexture);
                return NULL;
            }
            memset(surf.image, 0, surf.imageSize);
            GX2Invalidate(GX2_INVALIDATE_MODE_CPU, surf.image, surf.imageSize);

            pTexture->viewFirstMip = 0;
            pTexture->viewNumMips = 1;
            pTexture->viewFirstSlice = 0;
            pTexture->viewNumSlices = 1;
            return pTexture;
        }
    }

    TextureHandle CGX2TextureManager::AllocateRenderTarget(uint32_t width, uint32_t height,
                                                           uint32_t format, uint32_t nCompMap,
                                                           const char* pszName)
    {
        TextureHandle result;
        const int nSlot = FindFreeSlot();
        if (width == 0 || height == 0 || nSlot < 0)
        {
            WHBLogPrintf("HL2U: [rt] cannot allocate %ux%u target '%s' (slot %d)",
                         width, height, pszName ? pszName : "?", nSlot);
            return result;
        }

        GX2Texture* pTexture = NewTargetSurface(
            width, height, format,
            (GX2SurfaceUse)(GX2_SURFACE_USE_TEXTURE | GX2_SURFACE_USE_COLOR_BUFFER));
        if (!pTexture)
        {
            return result;
        }
        pTexture->compMap = nCompMap;
        GX2InitTextureRegs(pTexture);

        GX2ColorBuffer* pColorBuffer = (GX2ColorBuffer*)memalign(64, sizeof(GX2ColorBuffer));
        if (!pColorBuffer)
        {
            DestroyTexture(pTexture);
            return result;
        }
        memset(pColorBuffer, 0, sizeof(GX2ColorBuffer));
        pColorBuffer->surface = pTexture->surface;   // same image, same layout
        pColorBuffer->viewMip = 0;
        pColorBuffer->viewFirstSlice = 0;
        pColorBuffer->viewNumSlices = 1;
        GX2InitColorBufferRegs(pColorBuffer);

        result = Register(nSlot, pTexture, pColorBuffer, NULL);
        WHBLogPrintf("HL2U: [rt] colour '%s' %ux%u fmt=0x%x tile=%u pitch=%u swizzle=0x%x "
                     "%u bytes (render targets now %u bytes) -> handle %u",
                     pszName ? pszName : "?", width, height, format,
                     (uint32_t)pTexture->surface.tileMode, pTexture->surface.pitch,
                     pTexture->surface.swizzle, pTexture->surface.imageSize,
                     m_nRenderTargetBytes, result.m_nID);
        return result;
    }

    TextureHandle CGX2TextureManager::AllocateDepthTarget(uint32_t width, uint32_t height,
                                                          const char* pszName)
    {
        TextureHandle result;
        const int nSlot = FindFreeSlot();
        if (width == 0 || height == 0 || nSlot < 0)
        {
            WHBLogPrintf("HL2U: [rt] cannot allocate %ux%u depth '%s' (slot %d)",
                         width, height, pszName ? pszName : "?", nSlot);
            return result;
        }

        // USE_TEXTURE as well, as WHBGfx does for its TV depth buffer, so the
        // surface stays legal for GX2ConvertDepthBufferToTextureSurface.
        GX2Texture* pTexture = NewTargetSurface(
            width, height, GX2_DEPTH_FORMAT_UNORM_D24_S8,
            (GX2SurfaceUse)(GX2_SURFACE_USE_DEPTH_BUFFER | GX2_SURFACE_USE_TEXTURE));
        if (!pTexture)
        {
            return result;
        }

        GX2DepthBuffer* pDepthBuffer = (GX2DepthBuffer*)memalign(64, sizeof(GX2DepthBuffer));
        if (!pDepthBuffer)
        {
            DestroyTexture(pTexture);
            return result;
        }
        memset(pDepthBuffer, 0, sizeof(GX2DepthBuffer));
        pDepthBuffer->surface = pTexture->surface;
        pDepthBuffer->viewMip = 0;
        pDepthBuffer->viewFirstSlice = 0;
        pDepthBuffer->viewNumSlices = 1;
        pDepthBuffer->depthClear = 1.0f;
        pDepthBuffer->stencilClear = 0;
        GX2InitDepthBufferRegs(pDepthBuffer);

        result = Register(nSlot, pTexture, NULL, pDepthBuffer);
        WHBLogPrintf("HL2U: [rt] depth '%s' %ux%u D24S8 tile=%u %u bytes "
                     "(render targets now %u bytes) -> handle %u",
                     pszName ? pszName : "?", width, height,
                     (uint32_t)pTexture->surface.tileMode, pTexture->surface.imageSize,
                     m_nRenderTargetBytes, result.m_nID);
        return result;
    }

    TextureHandle CGX2TextureManager::CreatePlaceholderWhiteTexture()
    {
        TextureHandle handle = AllocateTexture(1, 1, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8);

        if (handle.IsValid())
        {
            const uint32_t white = 0xFFFFFFFFu;
            UploadTextureData(handle.m_nID, &white, sizeof(white));
            WHBLogPrintf("HL2U: created placeholder white texture ID %u", handle.m_nID);
        }

        return handle;
    }

}  // namespace gx2
