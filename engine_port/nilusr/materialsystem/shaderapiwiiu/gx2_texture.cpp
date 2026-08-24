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
    }

    CGX2TextureManager::CGX2TextureManager()
        : m_nNextTextureID(1)
    {
        // TextureHandle's default ctor zeroes each slot.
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
                DestroyTexture(m_Textures[i].m_pTexture);
                m_Textures[i] = TextureHandle();
            }
        }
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

        result.m_nID = m_nNextTextureID++;
        result.m_pTexture = pTexture;
        m_Textures[nSlot] = result;

        GX2_TRACE("HL2U: allocated texture ID %u (%ux%u format=0x%x, %u bytes)",
                  result.m_nID, width, height, format, pTexture->surface.imageSize);
        return result;
    }

    const TextureHandle* CGX2TextureManager::FindTexture(uint32_t nID) const
    {
        if (nID == 0)
        {
            return NULL;
        }

        for (int i = 0; i < MAX_TEXTURES; ++i)
        {
            if (m_Textures[i].m_nID == nID)
            {
                return &m_Textures[i];
            }
        }
        return NULL;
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

        for (int i = 0; i < MAX_TEXTURES; ++i)
        {
            if (m_Textures[i].m_nID != nID)
            {
                continue;
            }

            DestroyTexture(m_Textures[i].m_pTexture);
            m_Textures[i] = TextureHandle();
            return true;
        }

        return false;
    }

    void CGX2TextureManager::UploadTextureData(uint32_t nID, const void* pData, uint32_t nDataSize)
    {
        const TextureHandle* pHandle = FindTexture(nID);
        if (!pHandle || !pHandle->IsValid() || !pData || nDataSize == 0)
        {
            return;
        }

        GX2Texture* pTexture = pHandle->m_pTexture;
        if (!pTexture->surface.image)
        {
            return;
        }

        // GX2 pads a surface's pitch independently of its width, so the rows
        // of the image are not necessarily contiguous the way the source data
        // is. Copying the whole block in one go is only correct when they
        // happen to agree; otherwise every row after the first lands short of
        // where the texture unit will look for it, which reads as a picture
        // sheared progressively further across.
        const uint32_t nHeight = pTexture->surface.height;
        const uint32_t nImageSize = pTexture->surface.imageSize;

        bool bCopied = false;

        if (nHeight > 0 && (nImageSize % nHeight) == 0 && (nDataSize % nHeight) == 0)
        {
            const uint32_t nDstRow = nImageSize / nHeight;
            const uint32_t nSrcRow = nDataSize / nHeight;

            if (nDstRow != nSrcRow)
            {
                const uint32_t nRow = nSrcRow < nDstRow ? nSrcRow : nDstRow;
                const uint8_t* pSrc = static_cast<const uint8_t*>(pData);
                uint8_t* pDst = static_cast<uint8_t*>(pTexture->surface.image);

                for (uint32_t y = 0; y < nHeight; ++y)
                {
                    memcpy(pDst + y * nDstRow, pSrc + y * nSrcRow, nRow);
                }

                WHBLogPrintf("HL2U: texture ID %u uploaded row-wise "
                             "(src row %u, dst row %u, %u rows)",
                             nID, nSrcRow, nDstRow, nHeight);
                bCopied = true;
            }
        }

        if (!bCopied)
        {
            // Rows agree, or the sizes do not divide evenly enough to say -
            // fall back to a flat copy, clamped to what the surface holds.
            const uint32_t nCopy = nDataSize < nImageSize ? nDataSize : nImageSize;
            if (nCopy < nDataSize)
            {
                WHBLogPrintf("HL2U: texture ID %u upload truncated (%u -> %u bytes)",
                             nID, nDataSize, nCopy);
            }
            memcpy(pTexture->surface.image, pData, nCopy);
        }

        // The GPU does not see the CPU's cache. Without this the texture reads
        // back as whatever was in GPU-visible memory before.
        GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, pTexture->surface.image,
                      pTexture->surface.imageSize);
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
