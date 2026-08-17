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
        pTexture->surface.tileMode = GX2_TILE_MODE_DEFAULT;
        pTexture->surface.swizzle = 0;
        pTexture->viewNumMips = nMipLevels;
        pTexture->viewNumSlices = nSlices;
        pTexture->compMap = nCompMap;

        // GX2 computes both the real image size (including tiling padding) and
        // the alignment the GPU requires. Both have to come from here rather
        // than from width*height*bpp.
        GX2CalcSurfaceSizeAndAlignment(&pTexture->surface);
        GX2InitTextureRegs(pTexture);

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

        // Never copy more than the surface actually holds - the caller's data
        // is sized from the VTF, which may not match GX2's tiled/padded size.
        const uint32_t nCopy = nDataSize < pTexture->surface.imageSize
                                   ? nDataSize
                                   : pTexture->surface.imageSize;
        if (nCopy < nDataSize)
        {
            WHBLogPrintf("HL2U: texture ID %u upload truncated (%u -> %u bytes)",
                         nID, nDataSize, nCopy);
        }

        memcpy(pTexture->surface.image, pData, nCopy);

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
