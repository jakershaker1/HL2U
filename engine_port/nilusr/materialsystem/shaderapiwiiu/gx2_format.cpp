//=============================================================================
// Source ImageFormat <-> GX2SurfaceFormat mapping implementation.
//=============================================================================

#include "gx2_format.h"

namespace gx2
{
    namespace
    {
        FormatMapping Supported(GX2SurfaceFormat fmt, uint32_t compMap = GX2_COMP_MAP_RGBA)
        {
            FormatMapping m;
            m.m_Format = fmt;
            m.m_nCompMap = compMap;
            m.m_bSupported = true;
            return m;
        }

        // Unsupported: the caller converts to RGBA8888 before upload.
        FormatMapping Unsupported()
        {
            FormatMapping m;
            m.m_Format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
            m.m_nCompMap = GX2_COMP_MAP_RGBA;
            m.m_bSupported = false;
            return m;
        }
    }

    FormatMapping MapImageFormat(ImageFormat fmt)
    {
        switch (fmt)
        {
        //---------------------------------------------------------------
        // 32-bit. GX2 stores R8_G8_B8_A8; everything else is the same
        // bits in a different order, which compMap fixes for free.
        //---------------------------------------------------------------
        // NOTE: the IMAGE_FORMAT_LINEAR_* variants are inside an _X360 block
        // in imageformat.h and do not exist in this configuration.
        case IMAGE_FORMAT_RGBA8888:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8);

        case IMAGE_FORMAT_BGRA8888:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8,
                             MakeCompMap(COMP_SEL_B, COMP_SEL_G, COMP_SEL_R, COMP_SEL_A));

        case IMAGE_FORMAT_BGRX8888:
            // X channel carries no alpha - force it opaque.
            return Supported(GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8,
                             MakeCompMap(COMP_SEL_B, COMP_SEL_G, COMP_SEL_R, COMP_SEL_ONE));

        case IMAGE_FORMAT_ARGB8888:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8,
                             MakeCompMap(COMP_SEL_G, COMP_SEL_B, COMP_SEL_A, COMP_SEL_R));

        case IMAGE_FORMAT_ABGR8888:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8,
                             MakeCompMap(COMP_SEL_A, COMP_SEL_B, COMP_SEL_G, COMP_SEL_R));

        //---------------------------------------------------------------
        // Block compressed - the bulk of HL2's texture data.
        //---------------------------------------------------------------
        case IMAGE_FORMAT_DXT1:
        case IMAGE_FORMAT_DXT1_ONEBITALPHA:
            return Supported(GX2_SURFACE_FORMAT_UNORM_BC1);
        case IMAGE_FORMAT_DXT3:
            return Supported(GX2_SURFACE_FORMAT_UNORM_BC2);
        case IMAGE_FORMAT_DXT5:
            return Supported(GX2_SURFACE_FORMAT_UNORM_BC3);
        case IMAGE_FORMAT_ATI1N:
            return Supported(GX2_SURFACE_FORMAT_UNORM_BC4);
        case IMAGE_FORMAT_ATI2N:
            return Supported(GX2_SURFACE_FORMAT_UNORM_BC5);

        //---------------------------------------------------------------
        // 16-bit packed.
        //---------------------------------------------------------------
        case IMAGE_FORMAT_RGB565:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R5_G6_B5);
        case IMAGE_FORMAT_BGR565:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R5_G6_B5,
                             MakeCompMap(COMP_SEL_B, COMP_SEL_G, COMP_SEL_R, COMP_SEL_ONE));
        case IMAGE_FORMAT_BGRA5551:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R5_G5_B5_A1,
                             MakeCompMap(COMP_SEL_B, COMP_SEL_G, COMP_SEL_R, COMP_SEL_A));
        case IMAGE_FORMAT_BGRX5551:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R5_G5_B5_A1,
                             MakeCompMap(COMP_SEL_B, COMP_SEL_G, COMP_SEL_R, COMP_SEL_ONE));
        case IMAGE_FORMAT_BGRA4444:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R4_G4_B4_A4,
                             MakeCompMap(COMP_SEL_B, COMP_SEL_G, COMP_SEL_R, COMP_SEL_A));

        //---------------------------------------------------------------
        // Single / dual channel. compMap turns these back into the
        // luminance/alpha semantics Source expects.
        //---------------------------------------------------------------
        case IMAGE_FORMAT_I8:
            // Intensity replicated to RGB, alpha opaque.
            return Supported(GX2_SURFACE_FORMAT_UNORM_R8,
                             MakeCompMap(COMP_SEL_R, COMP_SEL_R, COMP_SEL_R, COMP_SEL_ONE));
        case IMAGE_FORMAT_A8:
            // Alpha only; colour reads white.
            return Supported(GX2_SURFACE_FORMAT_UNORM_R8,
                             MakeCompMap(COMP_SEL_ONE, COMP_SEL_ONE, COMP_SEL_ONE, COMP_SEL_R));
        case IMAGE_FORMAT_IA88:
            // R = intensity, G = alpha.
            return Supported(GX2_SURFACE_FORMAT_UNORM_R8_G8,
                             MakeCompMap(COMP_SEL_R, COMP_SEL_R, COMP_SEL_R, COMP_SEL_G));
        case IMAGE_FORMAT_UV88:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R8_G8);

        //---------------------------------------------------------------
        // Wide / floating point.
        //---------------------------------------------------------------
        case IMAGE_FORMAT_RGBA16161616:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R16_G16_B16_A16);
        case IMAGE_FORMAT_RGBA16161616F:
            return Supported(GX2_SURFACE_FORMAT_FLOAT_R16_G16_B16_A16);
        case IMAGE_FORMAT_R32F:
            return Supported(GX2_SURFACE_FORMAT_FLOAT_R32);
        case IMAGE_FORMAT_RGBA32323232F:
            return Supported(GX2_SURFACE_FORMAT_FLOAT_R32_G32_B32_A32);

        //---------------------------------------------------------------
        // No GX2 equivalent. Notably the 24-bit formats: Latte has no
        // three-byte texel, so these must be expanded to RGBA8888.
        //---------------------------------------------------------------
        case IMAGE_FORMAT_RGB888:
        case IMAGE_FORMAT_BGR888:
        case IMAGE_FORMAT_RGB888_BLUESCREEN:
        case IMAGE_FORMAT_BGR888_BLUESCREEN:
        case IMAGE_FORMAT_P8:
        case IMAGE_FORMAT_UVWQ8888:
        case IMAGE_FORMAT_UVLX8888:
        case IMAGE_FORMAT_RGB323232F:
        default:
            return Unsupported();
        }
    }

    FormatMapping MapRenderTargetFormat(ImageFormat fmt)
    {
        const uint32_t kOpaque = MakeCompMap(COMP_SEL_R, COMP_SEL_G, COMP_SEL_B, COMP_SEL_ONE);
        switch (fmt)
        {
        case IMAGE_FORMAT_RGBA8888:
        case IMAGE_FORMAT_BGRA8888:
        case IMAGE_FORMAT_ARGB8888:
        case IMAGE_FORMAT_ABGR8888:
        case IMAGE_FORMAT_UVWQ8888:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8);

        case IMAGE_FORMAT_BGRX8888:
        case IMAGE_FORMAT_UVLX8888:
        case IMAGE_FORMAT_RGB888:
        case IMAGE_FORMAT_BGR888:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, kOpaque);

        case IMAGE_FORMAT_RGB565:
        case IMAGE_FORMAT_BGR565:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R5_G6_B5, kOpaque);
        case IMAGE_FORMAT_BGRA5551:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R5_G5_B5_A1);
        case IMAGE_FORMAT_BGRX5551:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R5_G5_B5_A1, kOpaque);
        case IMAGE_FORMAT_BGRA4444:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R4_G4_B4_A4);

        case IMAGE_FORMAT_RGBA16161616:
            return Supported(GX2_SURFACE_FORMAT_UNORM_R16_G16_B16_A16);
        case IMAGE_FORMAT_RGBA16161616F:
            return Supported(GX2_SURFACE_FORMAT_FLOAT_R16_G16_B16_A16);
        case IMAGE_FORMAT_RGBA32323232F:
            return Supported(GX2_SURFACE_FORMAT_FLOAT_R32_G32_B32_A32);
        case IMAGE_FORMAT_R32F:
            // D3DFMT_R32F samples as (r, 1, 1, 1).
            return Supported(GX2_SURFACE_FORMAT_FLOAT_R32,
                             MakeCompMap(COMP_SEL_R, COMP_SEL_ONE, COMP_SEL_ONE, COMP_SEL_ONE));

        default:
            return Unsupported();
        }
    }

    ImageFormat NearestSupportedFormat(ImageFormat fmt)
    {
        return MapImageFormat(fmt).m_bSupported ? fmt : IMAGE_FORMAT_RGBA8888;
    }

    uint32_t ImageDataSize(ImageFormat fmt, int width, int height)
    {
        if (width <= 0 || height <= 0 || fmt == IMAGE_FORMAT_UNKNOWN)
        {
            return 0;
        }

        // Defer to Source's own tables rather than a second copy of the
        // per-format sizes here; it already handles the 4x4 block rounding
        // that the compressed formats need.
        const int nSize = ImageLoader::GetMemRequired(width, height, 1, fmt, false);
        return nSize > 0 ? (uint32_t)nSize : 0;
    }

    const char* FormatName(ImageFormat fmt)
    {
        const char* pName = ImageLoader::GetName(fmt);
        return pName ? pName : "?";
    }

}  // namespace gx2
