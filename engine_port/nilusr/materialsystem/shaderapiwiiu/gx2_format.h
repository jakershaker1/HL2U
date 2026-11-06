//=============================================================================
// Source ImageFormat <-> GX2SurfaceFormat mapping.
//
// Purpose:
//   Latte stores a narrower set of formats than Source enumerates, and orders
//   components differently from most of them. Two things fall out of that:
//
//   1. GetNearestSupportedFormat() has to report what GX2 can *actually*
//      store. Claiming everything is supported makes the VTF loader hand the
//      backend data in layouts it cannot represent, which shows up much later
//      as corrupt textures rather than as a load failure.
//
//   2. Allocation size and upload size have to be computed from the real
//      format. A DXT1 surface is half a byte per texel; treating it as
//      RGBA8888 over-reads the source by 8x on upload.
//
//   Component order is handled through GX2Texture::compMap rather than by
//   swizzling pixels on the CPU - the texture unit does it for free.
//=============================================================================

#pragma once

#include <stdint.h>
#include <gx2/enum.h>
#include "bitmap/imageformat.h"

namespace gx2
{
    //------------------------------------------------------------------------
    // compMap component selectors. compMap packs four of these as
    // (R << 24) | (G << 16) | (B << 8) | A, where each names the *source*
    // channel that feeds that destination channel.
    //------------------------------------------------------------------------
    enum CompSel_t
    {
        COMP_SEL_R = 0,
        COMP_SEL_G = 1,
        COMP_SEL_B = 2,
        COMP_SEL_A = 3,
        COMP_SEL_ZERO = 4,
        COMP_SEL_ONE = 5,
    };

    inline uint32_t MakeCompMap(CompSel_t r, CompSel_t g, CompSel_t b, CompSel_t a)
    {
        return ((uint32_t)r << 24) | ((uint32_t)g << 16) | ((uint32_t)b << 8) | (uint32_t)a;
    }

    // Identity: RGBA in, RGBA out.
    static const uint32_t GX2_COMP_MAP_RGBA = 0x00010203u;

    //------------------------------------------------------------------------
    // Result of mapping a Source format onto GX2.
    //------------------------------------------------------------------------
    struct FormatMapping
    {
        GX2SurfaceFormat m_Format;    // GX2 storage format
        uint32_t m_nCompMap;          // component remap for the texture unit
        bool m_bSupported;            // false => caller must convert first

        FormatMapping()
            : m_Format(GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8),
              m_nCompMap(GX2_COMP_MAP_RGBA),
              m_bSupported(false)
        {
        }
    };

    // Map a Source ImageFormat onto GX2. If m_bSupported is false the returned
    // format/compMap describe the RGBA8888 fallback the data must be converted
    // into first.
    FormatMapping MapImageFormat(ImageFormat fmt);

    // HL2U (R16-R): the colour-buffer format for a render target created as
    // `fmt`. Not MapImageFormat: there the compMap undoes the byte order of
    // data the CPU uploads, while a render target's bytes come from the pixel
    // shader, which writes logical RGBA whatever Source calls the format
    // (D3DFMT_A8R8G8B8 is a native render target on DX9). So every 8888
    // variant is R8_G8_B8_A8 sampled with the identity map, an X channel
    // samples as 1, and formats with no renderable equivalent fall back to
    // R8_G8_B8_A8.
    FormatMapping MapRenderTargetFormat(ImageFormat fmt);

    // The format the material system should hand us for a given request - i.e.
    // fmt itself when GX2 can store it, otherwise the nearest one it can.
    ImageFormat NearestSupportedFormat(ImageFormat fmt);

    // Bytes one mip level of untiled source data occupies in `fmt`. Handles
    // block-compressed formats. Returns 0 for formats with no known size.
    uint32_t ImageDataSize(ImageFormat fmt, int width, int height);

    // Human-readable format name, for logging.
    const char* FormatName(ImageFormat fmt);

}  // namespace gx2
