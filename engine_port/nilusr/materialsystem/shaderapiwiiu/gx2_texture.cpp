//=============================================================================
// GX2 texture management implementation.
//=============================================================================

#include "gx2_texture.h"
#include "gx2_cpuflush.h"
#include "gx2_frame.h"   // HL2U: PipeFree / PipeGuardWrite (hl2u_gpu_pipeline)
#include "gx2_trace.h"
#include "gx2_stats.h"   // HL2U: debug overlay counters
#include "gx2_gpudebug.h"
#include <gx2/event.h>
#include <gx2/surface.h>
#include <gx2/mem.h>
#include <gx2/texture.h>
#include <whb/log.h>
#include <malloc.h>   // memalign - newlib puts it here, not in stdlib.h
#include <stdlib.h>
#include <string.h>

namespace gx2
{
    // HL2U: the overlay counters (gx2_stats.h).
    Stats_t g_Stats;
}

namespace wiiu
{
    // Read by engine_port/src/engine/debug_overlay.cpp, which cannot see this
    // directory's headers. Monotonic counts; the caller takes differences.
    void getGX2Stats(uint32_t* pDraws, uint32_t* pPrims,
                     uint32_t* pTextureBytes, uint32_t* pRenderTargetBytes)
    {
        *pDraws = gx2::g_Stats.m_nDraws;
        *pPrims = gx2::g_Stats.m_nPrims;
        *pTextureBytes = gx2::g_Stats.m_nTextureBytes;
        *pRenderTargetBytes = gx2::g_Stats.m_nRenderTargetBytes;
    }
}

namespace gx2
{

    namespace
    {
        // HL2U: overlay accounting (gx2_stats.h). Every surface byte
        // allocated below is added to g_Stats.m_nTextureBytes, and taken off
        // again here.
        void SubBytes(uint32_t n)
        {
            g_Stats.m_nTextureBytes = g_Stats.m_nTextureBytes > n
                                          ? g_Stats.m_nTextureBytes - n : 0;
        }

        // Frees the image memory a GX2Texture owns and the texture itself.
        void DestroyTexture(GX2Texture* pTexture)
        {
            if (!pTexture)
            {
                return;
            }

            if (pTexture->surface.image)
            {
                SubBytes(pTexture->surface.imageSize);
                PipeFree(pTexture->surface.image);   // HL2U: may still be sampled
                pTexture->surface.image = NULL;
            }
            if (pTexture->surface.mipmaps)
            {
                SubBytes(pTexture->surface.mipmapSize);
                PipeFree(pTexture->surface.mipmaps);  // HL2U: may still be sampled
                pTexture->surface.mipmaps = NULL;
            }
            free(pTexture);
        }

        // HL2U: the render-target structs share pTexture's image, so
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

        // BC1..BC5, UNORM or sRGB.
        bool IsBlockCompressed(uint32_t nFormat)
        {
            const uint32_t n = nFormat & 0xFFu;
            return n >= 0x31u && n <= 0x35u;
        }
    }

    // Set by the shader API: puts the context state, render target, viewport
    // and scissor back after a GX2 operation that replaces them
    // (GX2CopySurface, used to tile compressed uploads).
    void (*g_pfnRestoreAfterGX2Op)() = NULL;

    bool DepthFormatHasStencil(uint32_t nFormat)
    {
        // UNORM_D24_S8, FLOAT_D24_S8, FLOAT_D32_S8X24.
        return nFormat == 0x011u || nFormat == 0x811u || nFormat == 0x81cu;
    }

    CGX2TextureManager::CGX2TextureManager()
        : m_nFirstFreeSlot(0),
          m_nTextureCount(0),
          m_nRenderTargetBytes(0),
          m_bBatchUpload(false),
          m_pBatchTexture(NULL),
          m_nBatchStagingCount(0)
    {
        // TextureHandle's default ctor zeroes each slot.
        memset(m_bHasSamplerState, 0, sizeof(m_bHasSamplerState));
        memset(m_BatchStaging, 0, sizeof(m_BatchStaging));
        for (int i = 0; i < MAX_TEXTURES; ++i)
        {
            // From 1, so the low bits can never make an ID of 0 - that
            // value is INVALID_SHADERAPI_TEXTURE_HANDLE.
            m_SlotGeneration[i] = 1;
            m_NextFreeSlot[i] = (i + 1 < MAX_TEXTURES) ? (i + 1) : -1;
            m_SourceFormats[i] = -1;
            m_DecodedCubeFormat[i] = 0;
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
        FlushBatchUpload();
        m_bBatchUpload = false;
        free(m_pStagingArena);
        m_pStagingArena = NULL;
        for (int i = 0; i < MAX_TEXTURES; ++i)
        {
            if (m_Textures[i].IsValid())
            {
                DestroyTargets(m_Textures[i]);
                DestroyTexture(m_Textures[i].m_pTexture);
                m_Textures[i] = TextureHandle();
                ++m_SlotGeneration[i];
                if ((m_SlotGeneration[i] << SLOT_BITS) == 0)
                {
                    m_SlotGeneration[i] = 1;
                }
            }
            m_bHasSamplerState[i] = false;
            m_SourceFormats[i] = -1;
            m_DecodedCubeFormat[i] = 0;
            m_NextFreeSlot[i] = (i + 1 < MAX_TEXTURES) ? (i + 1) : -1;
        }
        m_nFirstFreeSlot = 0;
        m_nTextureCount = 0;
        m_nRenderTargetBytes = 0;
        g_Stats.m_nRenderTargetBytes = 0;
        ++m_nStateEpoch;   // HL2U (perf)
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

        const int nSlot = FindFreeSlot();
        if (nSlot < 0)
        {
            WHBLogPrintf("HL2U: texture pool exhausted (%d slots) - cannot allocate %ux%u",
                         MAX_TEXTURES, width, height);
            return result;
        }

        // HL2U: a block-compressed cubemap is stored decoded, as
        // R8G8B8A8. Under Cemu 2.6 a linear BC cube's slices are fetched at
        // four times the stride GX2CalcSurfaceSizeAndAlignment gives them
        // (pitch x height in texel rows rather than block rows), so every
        // face after the first was read from past the end of the image: the
        // rainbow patches and purple tint on the train car's seats and rails
        // (environment maps/train_01, a 32x32 DXT1 cube), different from run
        // to run with whatever followed the image in memory. Shown by
        // filling the memory after the image with magenta (the reflections
        // turned magenta) and by placing the faces at the 4x stride (they
        // turned right). An uncompressed texel is its own element, so the two
        // readings agree, and this is right on hardware too. Cubes are few
        // and small (a map's are 32x32), so the extra memory is a few MB.
        uint32_t nDecodedCubeFormat = 0;
        if (bCubemap && ((format & 0xFFu) == 0x31 || (format & 0xFFu) == 0x32 ||
                         (format & 0xFFu) == 0x33))
        {
            nDecodedCubeFormat = format;
            format = (format & 0x400u) ? (uint32_t)GX2_SURFACE_FORMAT_SRGB_R8_G8_B8_A8
                                       : (uint32_t)GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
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
        // HL2U: except block-compressed textures, which are TILED. Latte's
        // texture unit does not take a linear BC surface (AMD's own drivers
        // never create one: "compressed textures must always be tiled"), and
        // on the console sampling one stalls the GPU - the first draw of the
        // engine path, __background's 512x512 DXT1, never retired (hardware
        // log, "HL2U: gpu: HUNG f0 d5 mesh ... mat=__background"). Cemu
        // samples linear BC without complaint, which is how this survived.
        // Uploads go through a linear staging surface and GX2CopySurface
        // (UploadTiledLevel). Cubes are excluded: theirs are stored decoded
        // to R8G8B8A8 above, which a linear surface handles.
        if (IsBlockCompressed(format))
        {
            pTexture->surface.tileMode = GX2_TILE_MODE_DEFAULT;
        }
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
        // Out of the CPU cache now. An upload flushes only the level it wrote,
        // so without this a level never uploaded is sampled from whatever RAM
        // held, and a dirty zero line evicted later can land on top of texels
        // an upload already flushed.
        FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_TEXTURE, pTexture->surface.image,
                       pTexture->surface.imageSize);
        g_Stats.m_nTextureBytes += pTexture->surface.imageSize;   // HL2U: overlay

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
            FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_TEXTURE, pTexture->surface.mipmaps,
                           pTexture->surface.mipmapSize);
            g_Stats.m_nTextureBytes += pTexture->surface.mipmapSize;   // HL2U: overlay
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

        GX2_TRACE("HL2U: texture %ux%u fmt=0x%x pitch=%u imageSize=%u align=%u "
                  "tile=%u mips=%u",
                  width, height, format, pTexture->surface.pitch,
                  pTexture->surface.imageSize, pTexture->surface.alignment,
                  (uint32_t)pTexture->surface.tileMode, nMipLevels);

        m_DecodedCubeFormat[nSlot] = nDecodedCubeFormat;
        result = Register(nSlot, pTexture, NULL, NULL);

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
        // HL2U: BC1/BC2/BC3 to R8G8B8A8, for cubemaps (see
        // AllocateTexture). The block data is the PC's: its 16- and 32-bit
        // fields are little-endian, and are read here byte by byte so the
        // host's byte order does not enter into it.
        //--------------------------------------------------------------------
        void DecodeBCColour(const uint8_t* b, bool bFourColour, uint8_t out[16][4])
        {
            const uint32_t c0 = (uint32_t)b[0] | ((uint32_t)b[1] << 8);
            const uint32_t c1 = (uint32_t)b[2] | ((uint32_t)b[3] << 8);
            uint8_t pal[4][4];
            for (int i = 0; i < 2; ++i)
            {
                const uint32_t c = i ? c1 : c0;
                const uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, bl = c & 31;
                pal[i][0] = (uint8_t)((r << 3) | (r >> 2));
                pal[i][1] = (uint8_t)((g << 2) | (g >> 4));
                pal[i][2] = (uint8_t)((bl << 3) | (bl >> 2));
                pal[i][3] = 255;
            }
            if (bFourColour || c0 > c1)
            {
                for (int k = 0; k < 3; ++k)
                {
                    pal[2][k] = (uint8_t)((2 * pal[0][k] + pal[1][k]) / 3);
                    pal[3][k] = (uint8_t)((pal[0][k] + 2 * pal[1][k]) / 3);
                }
                pal[2][3] = 255;
                pal[3][3] = 255;
            }
            else
            {
                for (int k = 0; k < 3; ++k)
                {
                    pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) / 2);
                    pal[3][k] = 0;
                }
                pal[2][3] = 255;
                pal[3][3] = 0;
            }
            const uint32_t bits = (uint32_t)b[4] | ((uint32_t)b[5] << 8) |
                                  ((uint32_t)b[6] << 16) | ((uint32_t)b[7] << 24);
            for (int i = 0; i < 16; ++i)
            {
                memcpy(out[i], pal[(bits >> (2 * i)) & 3], 4);
            }
        }

        // One level, tightly packed, into w x h R8G8B8A8 texels. False for a
        // format it does not decode.
        bool DecodeBCToRGBA8(uint32_t nFormat, const uint8_t* pSrc, uint32_t nSrcSize,
                             uint32_t w, uint32_t h, uint8_t* pDst)
        {
            const uint32_t nKind = nFormat & 0xFFu;
            if (nKind != 0x31 && nKind != 0x32 && nKind != 0x33)
            {
                return false;
            }
            const uint32_t nBlockBytes = BytesPerBlock(nFormat);
            const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
            for (uint32_t by = 0; by < bh; ++by)
            {
                for (uint32_t bx = 0; bx < bw; ++bx)
                {
                    const uint32_t nOff = (by * bw + bx) * nBlockBytes;
                    if (nOff + nBlockBytes > nSrcSize)
                    {
                        return true;    // a short source leaves the rest as it was
                    }
                    const uint8_t* b = pSrc + nOff;
                    uint8_t texel[16][4];
                    if (nKind == 0x31)
                    {
                        DecodeBCColour(b, false, texel);
                    }
                    else if (nKind == 0x32)
                    {
                        DecodeBCColour(b + 8, true, texel);
                        for (int i = 0; i < 16; ++i)
                        {
                            const uint32_t a = (b[i / 2] >> (4 * (i & 1))) & 15;
                            texel[i][3] = (uint8_t)(a * 17);
                        }
                    }
                    else
                    {
                        DecodeBCColour(b + 8, true, texel);
                        uint32_t a[8];
                        a[0] = b[0];
                        a[1] = b[1];
                        if (a[0] > a[1])
                        {
                            for (int k = 1; k < 7; ++k)
                            {
                                a[k + 1] = ((7 - k) * a[0] + k * a[1]) / 7;
                            }
                        }
                        else
                        {
                            for (int k = 1; k < 5; ++k)
                            {
                                a[k + 1] = ((5 - k) * a[0] + k * a[1]) / 5;
                            }
                            a[6] = 0;
                            a[7] = 255;
                        }
                        uint64_t bits = 0;
                        for (int k = 0; k < 6; ++k)
                        {
                            bits |= (uint64_t)b[2 + k] << (8 * k);
                        }
                        for (int i = 0; i < 16; ++i)
                        {
                            texel[i][3] = (uint8_t)a[(bits >> (3 * i)) & 7];
                        }
                    }
                    for (int i = 0; i < 16; ++i)
                    {
                        const uint32_t x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
                        if (x < w && y < h)
                        {
                            memcpy(pDst + (y * w + x) * 4, texel[i], 4);
                        }
                    }
                }
            }
            return true;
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
            const uint32_t nMaxSrcRows = nSrcSize / nSrcRow;
            const uint32_t nMaxDstRows =
                (level.imageSize >= nCopy) ? ((level.imageSize - nCopy) / nDstRow + 1u) : 0u;
            if (nRows > nMaxSrcRows) nRows = nMaxSrcRows;
            if (nRows > nMaxDstRows) nRows = nMaxDstRows;
            if (nRows == 0)
            {
                return;
            }

            if (nSrcRow == nDstRow)
            {
                memcpy(pDst, p, (size_t)nRows * nCopy);
                return;
            }

            for (uint32_t y = 0; y < nRows; ++y)
            {
                memcpy(pDst + y * nDstRow, p + y * nSrcRow, nCopy);
            }
        }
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
        const int nSlot = SlotForID(nID);
        if (nSlot < 0)
        {
            return false;
        }

        if (m_pBatchTexture && m_pBatchTexture == m_Textures[nSlot].m_pTexture)
        {
            FlushBatchUpload();
        }

        if (m_Textures[nSlot].IsRenderTarget())
        {
            const uint32_t nBytes = m_Textures[nSlot].m_pTexture->surface.imageSize;
            m_nRenderTargetBytes = (m_nRenderTargetBytes > nBytes)
                                       ? m_nRenderTargetBytes - nBytes : 0;
            g_Stats.m_nRenderTargetBytes = m_nRenderTargetBytes;   // HL2U: overlay
        }
        DestroyTargets(m_Textures[nSlot]);
        DestroyTexture(m_Textures[nSlot].m_pTexture);
        m_Textures[nSlot] = TextureHandle();

        // Any ID still referring to this slot is now stale, and will fail
        // SlotForID rather than addressing whatever is allocated here next.
        ++m_SlotGeneration[nSlot];
        if ((m_SlotGeneration[nSlot] << SLOT_BITS) == 0)
        {
            m_SlotGeneration[nSlot] = 1;
        }
        m_bHasSamplerState[nSlot] = false;
        m_SourceFormats[nSlot] = -1;
        m_DecodedCubeFormat[nSlot] = 0;
        m_NextFreeSlot[nSlot] = m_nFirstFreeSlot;
        m_nFirstFreeSlot = nSlot;
        --m_nTextureCount;
        ++m_nStateEpoch;   // HL2U (perf)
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
        const int nSlot = SlotForID(nID);
        if (nSlot < 0 || !pData || nDataSize == 0)
        {
            return;
        }
        const TextureHandle* pHandle = &m_Textures[nSlot];
        if (!pHandle->IsValid())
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
            if (!pHandle->IsRenderTarget() && IsBlockCompressed(pTexture->surface.format))
            {
                UploadTiledLevel(pTexture, nLevel, nFace, pData, nDataSize);
                return;
            }
            WHBLogPrintf("HL2U: upload into tiled texture %u (a render target) refused", nID);
            return;
        }

        const uint32_t nSlices = (pTexture->surface.depth > 0)
                                     ? pTexture->surface.depth : 1u;
        if (nFace >= nSlices)
        {
            return;
        }

        // HL2U: a block-compressed cube's data is decoded here into
        // the R8G8B8A8 it is stored as (AllocateTexture).
        struct DecodeBuffer_t
        {
            uint8_t* m_p;
            DecodeBuffer_t() : m_p(NULL) {}
            ~DecodeBuffer_t() { free(m_p); }
        } decoded;
        if (m_DecodedCubeFormat[nSlot] != 0)
        {
            const uint32_t w = (pTexture->surface.width >> nLevel) ? (pTexture->surface.width >> nLevel) : 1u;
            const uint32_t h = (pTexture->surface.height >> nLevel) ? (pTexture->surface.height >> nLevel) : 1u;
            decoded.m_p = static_cast<uint8_t*>(malloc((size_t)w * h * 4));
            if (!decoded.m_p ||
                !DecodeBCToRGBA8(m_DecodedCubeFormat[nSlot],
                                 static_cast<const uint8_t*>(pData), nDataSize, w, h, decoded.m_p))
            {
                return;
            }
            pData = decoded.m_p;
            nDataSize = w * h * 4;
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

        // One slice of the same level, which is what a face's bytes actually
        // describe. It also has to be what CopyLevelIntoSurface is given:
        // that derives bytes-per-texel by dividing imageSize by pitch times
        // height, which on a six-slice surface comes out six times too large.
        GX2Surface face = scratch;
        if (nSlices > 1 || scratch.dim != GX2_SURFACE_DIM_TEXTURE_2D)
        {
            face.dim = GX2_SURFACE_DIM_TEXTURE_2D;
            face.depth = 1;
            face.image = NULL;
            face.mipmaps = NULL;
            GX2CalcSurfaceSizeAndAlignment(&face);
        }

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

        PipeGuardWrite(pHandle->m_nGpuUseSerial);   // HL2U: still sampled by the previous frame?
        CopyLevelIntoSurface(pDst, face, pData, nDataSize);

        // The GPU does not see the CPU's cache.
        FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_TEXTURE, pDst, nDstSize);
    }

    void CGX2TextureManager::BeginBatchUpload()
    {
        if (m_bBatchUpload)
        {
            FlushBatchUpload();
        }
        m_bBatchUpload = true;
    }

    void CGX2TextureManager::EndBatchUpload()
    {
        if (m_bBatchUpload)
        {
            FlushBatchUpload();
            m_bBatchUpload = false;
        }
    }

    void CGX2TextureManager::FlushBatchUpload()
    {
        if (m_nBatchStagingCount <= 0)
        {
            m_pBatchTexture = NULL;
            return;
        }

        if (m_pBatchTexture)
        {
            GX2Invalidate(GX2_INVALIDATE_MODE_TEXTURE,
                          m_pBatchTexture->surface.image,
                          m_pBatchTexture->surface.imageSize);
            if (m_pBatchTexture->surface.mipmaps)
            {
                GX2Invalidate(GX2_INVALIDATE_MODE_TEXTURE,
                              m_pBatchTexture->surface.mipmaps,
                              m_pBatchTexture->surface.mipmapSize);
            }
        }

        if (g_pfnRestoreAfterGX2Op)
        {
            g_pfnRestoreAfterGX2Op();
        }

        if (!GX2DrawDone())
        {
            static int s_nLogged = 0;
            if (s_nLogged++ < 4)
            {
                WHBLogPrintf("HL2U: gpu: batched tiling upload (%d levels) did not retire",
                             m_nBatchStagingCount);
            }
        }

        for (int i = 0; i < m_nBatchStagingCount; ++i)
        {
            StagingFree(m_BatchStaging[i]);
            m_BatchStaging[i] = NULL;
        }
        m_nBatchStagingCount = 0;
        m_nStagingUsed = 0;
        m_pBatchTexture = NULL;
    }

    //------------------------------------------------------------------------
    // Staging memory for UploadTiledLevel. It has addresses of its own: from
    // the heap, a staging surface could land where a freed texture had been,
    // and Cemu's texture cache still knows that texture.
    // The caller waits for the GPU before the space is used again. A level
    // larger than the arena comes from the heap.
    //------------------------------------------------------------------------
    void* CGX2TextureManager::StagingAlloc(uint32_t nBytes, uint32_t nAlign)
    {
        if (nAlign < 256)
        {
            nAlign = 256;
        }
        if (!m_pStagingArena)
        {
            m_pStagingArena = static_cast<uint8_t*>(memalign(0x2000, STAGING_ARENA_BYTES));
        }
        if (m_pStagingArena && nAlign <= 0x2000 && nBytes <= STAGING_ARENA_BYTES)
        {
            uint32_t nAt = (m_nStagingUsed + nAlign - 1) & ~(nAlign - 1);
            if (nAt + nBytes > STAGING_ARENA_BYTES)
            {
                FlushBatchUpload();
                nAt = 0;
            }
            m_nStagingUsed = nAt + nBytes;
            return m_pStagingArena + nAt;
        }
        return memalign(nAlign, nBytes);
    }

    void CGX2TextureManager::StagingFree(void* p)
    {
        const uint8_t* pByte = static_cast<const uint8_t*>(p);
        if (m_pStagingArena && pByte >= m_pStagingArena &&
            pByte < m_pStagingArena + STAGING_ARENA_BYTES)
        {
            return;
        }
        free(p);
    }

    //------------------------------------------------------------------------
    // One level of a tiled (block-compressed) texture: the data is copied
    // into a linear staging surface of that level's size, and the GPU tiles
    // it into place with GX2CopySurface. The staging memory is freed once the
    // GPU has finished with it, so each upload waits for the GPU - uploads
    // happen at load time, when it is idle.
    //------------------------------------------------------------------------
    void CGX2TextureManager::UploadTiledLevel(GX2Texture* pTexture, uint32_t nLevel,
                                              uint32_t nSlice, const void* pData,
                                              uint32_t nDataSize)
    {
        const uint32_t nSlices = pTexture->surface.depth > 0 ? pTexture->surface.depth : 1u;
        if (nSlice >= nSlices)
        {
            return;
        }

        GX2Surface staging;
        memset(&staging, 0, sizeof(staging));
        staging.dim = GX2_SURFACE_DIM_TEXTURE_2D;
        staging.width = (pTexture->surface.width >> nLevel) ? (pTexture->surface.width >> nLevel) : 1u;
        staging.height = (pTexture->surface.height >> nLevel) ? (pTexture->surface.height >> nLevel) : 1u;
        staging.depth = 1;
        staging.mipLevels = 1;
        staging.format = pTexture->surface.format;
        staging.aa = GX2_AA_MODE1X;
        staging.use = GX2_SURFACE_USE_TEXTURE;
        staging.tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
        GX2CalcSurfaceSizeAndAlignment(&staging);
        if (staging.imageSize == 0)
        {
            return;
        }
        // Before the staging memory is taken: a flush hands all of it back.
        if (m_bBatchUpload && ((m_pBatchTexture && m_pBatchTexture != pTexture) ||
                               m_nBatchStagingCount >= MAX_BATCH_STAGING))
        {
            FlushBatchUpload();
        }
        staging.image = StagingAlloc(staging.imageSize, staging.alignment);
        if (!staging.image)
        {
            WHBLogPrintf("HL2U: no memory for a %u-byte upload staging surface - level %u dropped",
                         staging.imageSize, nLevel);
            return;
        }
        memset(staging.image, 0, staging.imageSize);
        CopyLevelIntoSurface(static_cast<uint8_t*>(staging.image), staging, pData, nDataSize);
        FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_TEXTURE, staging.image, staging.imageSize);

        if (m_bBatchUpload)
        {
            m_pBatchTexture = pTexture;
            m_BatchStaging[m_nBatchStagingCount++] = staging.image;
            GX2CopySurface(&staging, 0, 0, &pTexture->surface, nLevel, nSlice);
            GpuDebugAfterDraw("tile-upload", (uint32_t)staging.format, staging.width);
            return;
        }

        GX2CopySurface(&staging, 0, 0, &pTexture->surface, nLevel, nSlice);
        if (nLevel == 0 || !pTexture->surface.mipmaps)
        {
            GX2Invalidate(GX2_INVALIDATE_MODE_TEXTURE, pTexture->surface.image,
                          pTexture->surface.imageSize);
        }
        else
        {
            GX2Invalidate(GX2_INVALIDATE_MODE_TEXTURE, pTexture->surface.mipmaps,
                          pTexture->surface.mipmapSize);
        }
        GpuDebugAfterDraw("tile-upload", (uint32_t)staging.format, staging.width);

        // GX2CopySurface draws with its own state, as a clear does.
        if (g_pfnRestoreAfterGX2Op)
        {
            g_pfnRestoreAfterGX2Op();
        }

        if (!GX2DrawDone())
        {
            static int s_nLogged = 0;
            if (s_nLogged++ < 4)
            {
                WHBLogPrintf("HL2U: gpu: tiling upload of a %ux%u level did not retire",
                             staging.width, staging.height);
            }
        }
        StagingFree(staging.image);
        m_nStagingUsed = 0;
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

        PipeGuardWrite(pHandle->m_nGpuUseSerial);   // HL2U: still sampled by the previous frame?
        for (uint32_t y = 0; y < nHeight; ++y)
        {
            memcpy(pImage + (nY + y) * nDstStride + nX * nBytesPerTexel,
                   pSrc + y * nSrcStride, nRowBytes);
        }

        // Only the rows written: a glyph is a few hundred bytes of a page.
        FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_TEXTURE,
                       pImage + nY * nDstStride + nX * nBytesPerTexel,
                       (nHeight - 1) * nDstStride + nRowBytes);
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
        ++m_nStateEpoch;   // HL2U (perf)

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

        pHandle->m_nGpuUseSerial = PipeSerial();   // HL2U
        GX2SetPixelTexture(pHandle->m_pTexture, nSamplerUnit);
    }

    //------------------------------------------------------------------------
    // Render targets (HL2U; docs/RENDERER.md section 8).
    //------------------------------------------------------------------------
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
        ++m_nStateEpoch;   // HL2U (perf)
        m_nFirstFreeSlot = m_NextFreeSlot[nSlot];
        m_NextFreeSlot[nSlot] = -1;
        ++m_nTextureCount;
        if (result.IsRenderTarget())
        {
            m_nRenderTargetBytes += pTexture->surface.imageSize;
            g_Stats.m_nRenderTargetBytes = m_nRenderTargetBytes;   // HL2U: overlay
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
            g_Stats.m_nTextureBytes += surf.imageSize;   // HL2U: overlay
            FlushCPUWrites(GX2_INVALIDATE_MODE_CPU, surf.image, surf.imageSize);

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
