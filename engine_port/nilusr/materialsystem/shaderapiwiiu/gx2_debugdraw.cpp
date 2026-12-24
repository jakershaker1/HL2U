//=============================================================================
// Bring-up draw path implementation.
//=============================================================================

#include "gx2_debugdraw.h"
#include "gx2_cpuflush.h"
#include "gx2_builtinshaders.h"
#include "gx2_program.h"
#include "gx2_stateshadow.h"   // HL2U (perf)
#include "gx2_sampler.h"
#include "gx2_texture.h"
#include "gx2_trace.h"
#include "gx2_stats.h"   // HL2U: debug overlay counters

#include <coreinit/memory.h>
#include <gx2/draw.h>
#include <gx2/mem.h>
#include <gx2/texture.h>
#include <gx2/registers.h>
#include <gx2/utils.h>
#include <whb/gfx.h>
#include <whb/log.h>
#include <vpad/input.h>
#include "platform_wiiu.h"

#include <malloc.h>
#include <math.h>
#include <stddef.h>   // offsetof
#include <stdlib.h>
#include <string.h>

// The error screen's text (private copy: static, this file only).
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma GCC diagnostic pop

namespace gx2
{
    namespace
    {
        //--------------------------------------------------------------------
        // Vertex layout for the bring-up triangle.
        //
        // Position is float3 rather than float4 on purpose: the attribute mask
        // forces w = 1 in the fetch, which exercises the component-select path
        // and saves the vertex shader an ALU group.
        //--------------------------------------------------------------------
        struct DebugVertex_t
        {
            float    m_Position[3];   // offset 0, clip space
            uint32_t m_nColour;       // offset 12, packed like Source packs it
        };

        const uint32_t kDebugVertexStride = sizeof(DebugVertex_t);   // 16

        //--------------------------------------------------------------------
        // Packs a colour exactly as CVertexBuilder::Color4ub does
        // (public/materialsystem/imesh.h): build an int, store it as an int.
        //
        // The value is the same on every platform; where it lands in memory is
        // not. On x86 this is D3DCOLOR, bytes [b,g,r,a]. Here it is stored
        // big-endian, so memory reads [a,r,g,b] - which is why the colour
        // attribute below fetches with a .yzwx component select instead of
        // straight through. Mirroring the engine's packing rather than writing
        // the bytes we want is the whole point: this triangle is testing the
        // path real vertices will take.
        //--------------------------------------------------------------------
        uint32_t PackSourceColour(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
        {
            return (uint32_t)b | ((uint32_t)g << 8) | ((uint32_t)r << 16) |
                   ((uint32_t)a << 24);
        }

        CGX2Program   s_Program;
        DebugVertex_t* s_pVertices = NULL;
        bool          s_bInitialized = false;

        // True when s_Program is the transforming shader, false when we fell
        // back to the pass-through one. The fallback is not decoration: the
        // two differ only in whether a matrix is applied, and the triangle's
        // coordinates are already in clip space, so an unrotated triangle is
        // a readable signal that the uniform path is what broke.
        bool s_bTransforms = false;

        const int kDebugVertexCount = 3;

        //--------------------------------------------------------------------
        // Textured quad state.
        //
        // A separate vertex layout from the triangle: UVs instead of a packed
        // colour, so the attribute table differs and therefore so does the
        // fetch shader.
        //--------------------------------------------------------------------
        struct TexturedVertex_t
        {
            float m_Position[3];   // offset 0, clip space
            float m_TexCoord[2];   // offset 12
        };

        const uint32_t kTexturedVertexStride = sizeof(TexturedVertex_t);   // 20
        const int kTexturedVertexCount = 4;
        const int kTexturedIndexCount = 6;

        // 64x64 is enough to show filtering and tiling mistakes without being
        // a meaningful allocation.
        const uint32_t kCheckerSize = 64;
        const uint32_t kCheckerSquare = 8;

        CGX2Program        s_TexturedProgram;
        TexturedVertex_t*  s_pTexturedVertices = NULL;
        uint16_t*          s_pTexturedIndices = NULL;
        CGX2TextureManager s_TextureManager;
        CGX2SamplerCache   s_SamplerCache;
        TextureHandle      s_CheckerTexture;
        bool               s_bTexturedReady = false;

        // Defined below, next to the draw it sets up.
        bool InitTexturedQuad();

        // Source puts cModelViewProj at c4 (common_vs_fxc.h), and
        // debug_transform.vsh reads C4..C7 to match. Both arguments are in
        // dwords - see UniformRegOffset in gx2_program.h.
        const int kMVPConstantRegister = 4;
        const int kMVPRegisterCount = 4;
    }

    bool DebugDrawInit()
    {
        if (s_bInitialized)
        {
            return true;
        }

        if (!IsBuiltinShaderAvailable(BUILTIN_SHADER_POS_COL))
        {
            WHBLogPrintf("HL2U: no bring-up shader compiled in - build with "
                         "tools/latte-assembler installed to enable the debug "
                         "triangle (see docs/BUILD.md)");
            return false;
        }

        //--------------------------------------------------------------------
        // Attribute table. Both entries state their endian swap and component
        // select explicitly; neither default is correct on a big-endian host.
        //--------------------------------------------------------------------
        const ProgramAttrib_t attribs[] =
        {
            {
                "aPosition",
                0,                                   // buffer
                offsetof(DebugVertex_t, m_Position),
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                // Three fetched components plus a constant 1 for clip-space w.
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                // 32-bit components written by a big-endian CPU.
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour",
                0,
                offsetof(DebugVertex_t, m_nColour),
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                // With no swap the fetch sees the bytes in memory order,
                // which is [a,r,g,b] here; select .yzwx to hand the shader
                // rgba.
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
        };

        const int nAttribCount = (int)(sizeof(attribs) / sizeof(attribs[0]));

        // Prefer the transforming shader; both consume the same attributes.
        s_bTransforms = LoadBuiltinProgram(s_Program, BUILTIN_SHADER_TRANSFORM,
                                           attribs, nAttribCount);
        if (!s_bTransforms)
        {
            WHBLogPrintf("HL2U: transform shader failed to load - falling back "
                         "to the pass-through one");
            if (!LoadBuiltinProgram(s_Program, BUILTIN_SHADER_POS_COL,
                                    attribs, nAttribCount))
            {
                WHBLogPrintf("HL2U: bring-up shader failed to load");
                return false;
            }
        }

        //--------------------------------------------------------------------
        // Vertex buffer. GX2_VERTEX_BUFFER_ALIGNMENT, not a guess: the GPU
        // fetches these directly out of RAM.
        //--------------------------------------------------------------------
        const uint32_t nBufferSize = kDebugVertexStride * kDebugVertexCount;
        s_pVertices = static_cast<DebugVertex_t*>(
            memalign(GX2_VERTEX_BUFFER_ALIGNMENT, nBufferSize));
        if (!s_pVertices)
        {
            WHBLogPrintf("HL2U: out of memory for the bring-up vertex buffer");
            s_Program.Destroy();
            return false;
        }

        // Clip space directly - no matrix, no viewport dependence. Colours are
        // fully saturated primaries so a wrong component select shows up as a
        // wrong colour rather than a slightly-off shade.
        s_pVertices[0].m_Position[0] =  0.0f;
        s_pVertices[0].m_Position[1] =  0.6f;
        s_pVertices[0].m_Position[2] =  0.0f;
        s_pVertices[0].m_nColour     = PackSourceColour(255, 0, 0, 255);

        s_pVertices[1].m_Position[0] = -0.6f;
        s_pVertices[1].m_Position[1] = -0.6f;
        s_pVertices[1].m_Position[2] =  0.0f;
        s_pVertices[1].m_nColour     = PackSourceColour(0, 255, 0, 255);

        s_pVertices[2].m_Position[0] =  0.6f;
        s_pVertices[2].m_Position[1] = -0.6f;
        s_pVertices[2].m_Position[2] =  0.0f;
        s_pVertices[2].m_nColour     = PackSourceColour(0, 0, 255, 255);

        // The CPU wrote through its cache; the GPU reads RAM. Skipping this is
        // the classic "the draw call does nothing" bug on this hardware.
        FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, s_pVertices, nBufferSize);

        s_bTexturedReady = InitTexturedQuad();
        if (!s_bTexturedReady)
        {
            WHBLogPrintf("HL2U: textured quad unavailable - triangle only");
        }

        s_bInitialized = true;
        WHBLogPrintf("HL2U: bring-up triangle ready (%u-byte vertex buffer, %s)",
                     nBufferSize,
                     s_bTransforms ? "transformed" : "pass-through");
        return true;
    }

    namespace
    {
        //--------------------------------------------------------------------
        // Builds the checkerboard, its geometry and its program.
        //
        // Failure here is not fatal: the triangle is a separate path, so the
        // textured quad simply does not appear and says why.
        //--------------------------------------------------------------------
        bool InitTexturedQuad()
        {
            if (!IsBuiltinShaderAvailable(BUILTIN_SHADER_TEXTURED))
            {
                return false;
            }

            const ProgramAttrib_t attribs[] =
            {
                {
                    "aPosition", 0, offsetof(TexturedVertex_t, m_Position),
                    GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                    GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                    GX2_ENDIAN_SWAP_8_IN_32,
                },
                {
                    // Only u and v are fetched; the shader's SAMPLE takes its
                    // coordinate from .xy, so the remaining two components are
                    // pinned to constants rather than left reading past the
                    // end of the vertex.
                    "aTexCoord", 0, offsetof(TexturedVertex_t, m_TexCoord),
                    GX2_ATTRIB_FORMAT_FLOAT_32_32,
                    GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                    GX2_ENDIAN_SWAP_8_IN_32,
                },
            };

            if (!LoadBuiltinProgram(s_TexturedProgram, BUILTIN_SHADER_TEXTURED,
                                    attribs, 2))
            {
                return false;
            }

            //----------------------------------------------------------------
            // Geometry: a quad to the right of the triangle, with UVs running
            // 0..2 so the checkerboard repeats once in each axis. Wrapping is
            // the sampler's job, so a wrong clamp mode shows up as a smeared
            // edge rather than a second copy.
            //----------------------------------------------------------------
            s_pTexturedVertices = static_cast<TexturedVertex_t*>(
                memalign(GX2_VERTEX_BUFFER_ALIGNMENT,
                         kTexturedVertexStride * kTexturedVertexCount));
            s_pTexturedIndices = static_cast<uint16_t*>(
                memalign(GX2_INDEX_BUFFER_ALIGNMENT,
                         sizeof(uint16_t) * kTexturedIndexCount));
            if (!s_pTexturedVertices || !s_pTexturedIndices)
            {
                WHBLogPrintf("HL2U: out of memory for the textured quad");
                return false;
            }

            const float flLeft = 0.35f, flRight = 0.95f;
            const float flTop = 0.95f, flBottom = 0.35f;

            const float pos[4][3] =
            {
                { flLeft,  flTop,    0.0f },
                { flRight, flTop,    0.0f },
                { flRight, flBottom, 0.0f },
                { flLeft,  flBottom, 0.0f },
            };
            const float uv[4][2] =
            {
                { 0.0f, 0.0f }, { 2.0f, 0.0f }, { 2.0f, 2.0f }, { 0.0f, 2.0f },
            };

            for (int i = 0; i < kTexturedVertexCount; ++i)
            {
                s_pTexturedVertices[i].m_Position[0] = pos[i][0];
                s_pTexturedVertices[i].m_Position[1] = pos[i][1];
                s_pTexturedVertices[i].m_Position[2] = pos[i][2];
                s_pTexturedVertices[i].m_TexCoord[0] = uv[i][0];
                s_pTexturedVertices[i].m_TexCoord[1] = uv[i][1];
            }

            const uint16_t indices[kTexturedIndexCount] = { 0, 1, 2, 0, 2, 3 };
            memcpy(s_pTexturedIndices, indices, sizeof(indices));

            FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER,
                           s_pTexturedVertices,
                           kTexturedVertexStride * kTexturedVertexCount);
            FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER,
                           s_pTexturedIndices,
                           sizeof(uint16_t) * kTexturedIndexCount);

            //----------------------------------------------------------------
            // The checkerboard itself, written byte by byte as RGBA. That is
            // deliberately unlike the triangle's packed colour: a texel goes
            // through the texture unit's own component map, not through a
            // vertex attribute swizzle, so this tests a different path.
            //----------------------------------------------------------------
            s_TextureManager.Initialize();
            s_CheckerTexture = s_TextureManager.AllocateTexture(
                kCheckerSize, kCheckerSize, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8);
            if (!s_CheckerTexture.IsValid())
            {
                WHBLogPrintf("HL2U: could not allocate the checkerboard texture");
                return false;
            }

            const uint32_t nPixels = kCheckerSize * kCheckerSize;
            uint8_t* pPixels = static_cast<uint8_t*>(malloc(nPixels * 4));
            if (!pPixels)
            {
                return false;
            }

            for (uint32_t y = 0; y < kCheckerSize; ++y)
            {
                for (uint32_t x = 0; x < kCheckerSize; ++x)
                {
                    const bool bOdd =
                        (((x / kCheckerSquare) + (y / kCheckerSquare)) & 1) != 0;
                    uint8_t* p = pPixels + (y * kCheckerSize + x) * 4;
                    // Orange and dark blue rather than black and white: two
                    // hues stay distinguishable if the component map is wrong,
                    // where two greys would not.
                    p[0] = bOdd ? 255 : 20;    // r
                    p[1] = bOdd ? 140 : 30;    // g
                    p[2] = bOdd ? 20 : 120;    // b
                    p[3] = 255;                // a
                }
            }

            s_TextureManager.UploadTextureData(s_CheckerTexture.m_nID, pPixels,
                                               nPixels * 4);
            free(pPixels);

            WHBLogPrintf("HL2U: textured quad ready (%ux%u checkerboard)",
                         kCheckerSize, kCheckerSize);
            return true;
        }
    }

    void DebugDrawTexturedQuad(float flRotationRadians)
    {
        if (!s_bTexturedReady || !s_TexturedProgram.IsValid())
        {
            return;
        }

        GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
        GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
        GX2SetColorControl(GX2_LOGIC_OP_COPY, 0, FALSE, TRUE);

        const GX2ChannelMask kNoChannels = static_cast<GX2ChannelMask>(0);
        GX2SetTargetChannelMasks(GX2_CHANNEL_MASK_RGBA,
                                 kNoChannels, kNoChannels, kNoChannels,
                                 kNoChannels, kNoChannels, kNoChannels,
                                 kNoChannels);

        StateShadowInvalidate();    // HL2U (perf): raw state, own program/buffer (gx2_stateshadow.h)
        s_TexturedProgram.Apply();

        // The same rotation the triangle uses, so the two move together and a
        // divergence between them is itself a signal.
        const float c = cosf(flRotationRadians);
        const float s = sinf(flRotationRadians);
        const float mvp[16] =
        {
               c,   -s, 0.0f, 0.0f,
               s,    c, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f,
            0.0f, 0.0f, 0.0f, 1.0f,
        };
        GX2SetVertexUniformReg(UniformRegOffset(kMVPConstantRegister),
                               UniformRegCount(kMVPRegisterCount), mvp);

        // Texture and sampler bind independently, to the units the pixel
        // shader's SAMPLE names (t0 / s0). In GX2 the sampler is not a
        // property of the texture.
        const GX2Sampler* pSampler = s_SamplerCache.GetDefault();
        if (pSampler && s_CheckerTexture.m_pTexture)
        {
            GX2SetPixelTexture(s_CheckerTexture.m_pTexture, 0);
            GX2SetPixelSampler(pSampler, 0);
        }

        GX2SetAttribBuffer(0, kTexturedVertexStride * kTexturedVertexCount,
                           kTexturedVertexStride, s_pTexturedVertices);
        CountDraw(GX2_PRIMITIVE_MODE_TRIANGLES, kTexturedIndexCount);
        GX2DrawIndexedEx(GX2_PRIMITIVE_MODE_TRIANGLES, kTexturedIndexCount,
                         GX2_INDEX_TYPE_U16, s_pTexturedIndices, 0, 1);

        StateShadowInvalidate();    // HL2U (perf)
        GX2_TRACE("HL2U: textured quad submitted");
    }

    void DebugDrawShutdown()
    {
        if (!s_bInitialized)
        {
            return;
        }

        s_Program.Destroy();
        if (s_pVertices)
        {
            free(s_pVertices);
            s_pVertices = NULL;
        }

        s_TexturedProgram.Destroy();
        if (s_pTexturedVertices)
        {
            free(s_pTexturedVertices);
            s_pTexturedVertices = NULL;
        }
        if (s_pTexturedIndices)
        {
            free(s_pTexturedIndices);
            s_pTexturedIndices = NULL;
        }
        s_TextureManager.Shutdown();
        s_CheckerTexture = TextureHandle();
        s_bTexturedReady = false;

        s_bInitialized = false;
    }

    bool DebugDrawIsAvailable()
    {
        return s_bInitialized;
    }

    void DebugDrawTriangle(float flRotationRadians)
    {
        if (!s_bInitialized || !s_Program.IsValid())
        {
            return;
        }

        //--------------------------------------------------------------------
        // State. Everything that could hide the triangle is disabled rather
        // than left to whatever the last caller set: no culling (so a wrong
        // winding cannot make this invisible and ambiguous), no depth test,
        // no blending.
        //--------------------------------------------------------------------
        GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
        GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
        GX2SetColorControl(GX2_LOGIC_OP_COPY, 0 /* no blending */, FALSE, TRUE);
        // GX2ChannelMask has no zero enumerator; targets 1-7 are unused.
        const GX2ChannelMask kNoChannels = static_cast<GX2ChannelMask>(0);
        GX2SetTargetChannelMasks(GX2_CHANNEL_MASK_RGBA,
                                 kNoChannels, kNoChannels, kNoChannels,
                                 kNoChannels, kNoChannels, kNoChannels,
                                 kNoChannels);

        // Viewport and scissor from the surface actually being rendered to.
        // WHBGfxBeginRenderTV sets these too, but stating them here means the
        // triangle does not depend on that having happened.
        const GX2ColorBuffer* pColour = WHBGfxGetTVColourBuffer();
        if (pColour)
        {
            const float flWidth  = (float)pColour->surface.width;
            const float flHeight = (float)pColour->surface.height;
            GX2SetViewport(0.0f, 0.0f, flWidth, flHeight, 0.0f, 1.0f);
            GX2SetScissor(0, 0, pColour->surface.width, pColour->surface.height);
        }

        StateShadowInvalidate();    // HL2U (perf): raw state, own program/buffer (gx2_stateshadow.h)
        s_Program.Apply();

        if (s_bTransforms)
        {
            //----------------------------------------------------------------
            // A rotation about Z, in the layout the shader dots against:
            // constant Cn holds the vector whose dot with the position gives
            // output component n. That is DX9's "dp4 oPos.x, v0, c4"
            // convention, which is what Source's shaders assume, so the same
            // upload will serve the real ones.
            //
            // Rotating rather than sitting still is the point: a *moving*
            // triangle proves the constants are re-uploaded and consumed every
            // frame, the same way the animated clear colour proves mathlib.
            //----------------------------------------------------------------
            const float c = cosf(flRotationRadians);
            const float s = sinf(flRotationRadians);

            const float mvp[16] =
            {
                   c,   -s, 0.0f, 0.0f,
                   s,    c, 0.0f, 0.0f,
                0.0f, 0.0f, 1.0f, 0.0f,
                0.0f, 0.0f, 0.0f, 1.0f,
            };

            // Floats go up in the CPU's native big-endian order: GX2 register
            // writes carry native u32s, so no swap here (unlike vertex
            // attributes, which the GPU fetches from RAM itself).
            GX2SetVertexUniformReg(UniformRegOffset(kMVPConstantRegister),
                                   UniformRegCount(kMVPRegisterCount), mvp);
        }

        GX2SetAttribBuffer(0, kDebugVertexStride * kDebugVertexCount,
                           kDebugVertexStride, s_pVertices);
        CountDraw(GX2_PRIMITIVE_MODE_TRIANGLES, kDebugVertexCount);
        GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLES, kDebugVertexCount, 0, 1);

        StateShadowInvalidate();    // HL2U (perf)
        GX2_TRACE("HL2U: bring-up triangle submitted");
    }

    namespace
    {
        // Compact 5x7 ASCII font (0x20..0x7E): 5 columns per glyph, bit 0 = top row.
        static const uint8_t kFont5x7[95][5] =
        {
            {0x00,0x00,0x00,0x00,0x00}, // ' '
            {0x00,0x00,0x5F,0x00,0x00}, // '!'
            {0x00,0x07,0x00,0x07,0x00}, // '"'
            {0x14,0x7F,0x14,0x7F,0x14}, // '#'
            {0x24,0x2A,0x7F,0x2A,0x12}, // '$'
            {0x23,0x13,0x08,0x64,0x62}, // '%'
            {0x36,0x49,0x55,0x22,0x50}, // '&'
            {0x00,0x05,0x03,0x00,0x00}, // '\''
            {0x00,0x1C,0x22,0x41,0x00}, // '('
            {0x00,0x41,0x22,0x1C,0x00}, // ')'
            {0x14,0x08,0x3E,0x08,0x14}, // '*'
            {0x08,0x08,0x3E,0x08,0x08}, // '+'
            {0x00,0x50,0x30,0x00,0x00}, // ','
            {0x08,0x08,0x08,0x08,0x08}, // '-'
            {0x00,0x60,0x60,0x00,0x00}, // '.'
            {0x20,0x10,0x08,0x04,0x02}, // '/'
            {0x3E,0x51,0x49,0x45,0x3E}, // '0'
            {0x00,0x42,0x7F,0x40,0x00}, // '1'
            {0x42,0x61,0x51,0x49,0x46}, // '2'
            {0x21,0x41,0x45,0x4B,0x31}, // '3'
            {0x18,0x14,0x12,0x7F,0x10}, // '4'
            {0x27,0x45,0x45,0x45,0x39}, // '5'
            {0x3C,0x4A,0x49,0x49,0x30}, // '6'
            {0x01,0x71,0x09,0x05,0x03}, // '7'
            {0x36,0x49,0x49,0x49,0x36}, // '8'
            {0x06,0x49,0x49,0x29,0x1E}, // '9'
            {0x00,0x36,0x36,0x00,0x00}, // ':'
            {0x00,0x56,0x36,0x00,0x00}, // ';'
            {0x08,0x14,0x22,0x41,0x00}, // '<'
            {0x14,0x14,0x14,0x14,0x14}, // '='
            {0x00,0x41,0x22,0x14,0x08}, // '>'
            {0x02,0x01,0x51,0x09,0x06}, // '?'
            {0x32,0x49,0x79,0x41,0x3E}, // '@'
            {0x7E,0x11,0x11,0x11,0x7E}, // 'A'
            {0x7F,0x49,0x49,0x49,0x36}, // 'B'
            {0x3E,0x41,0x41,0x41,0x22}, // 'C'
            {0x7F,0x41,0x41,0x22,0x1C}, // 'D'
            {0x7F,0x49,0x49,0x49,0x41}, // 'E'
            {0x7F,0x09,0x09,0x09,0x01}, // 'F'
            {0x3E,0x41,0x49,0x49,0x7A}, // 'G'
            {0x7F,0x08,0x08,0x08,0x7F}, // 'H'
            {0x00,0x41,0x7F,0x41,0x00}, // 'I'
            {0x20,0x40,0x41,0x3F,0x01}, // 'J'
            {0x7F,0x08,0x14,0x22,0x41}, // 'K'
            {0x7F,0x40,0x40,0x40,0x40}, // 'L'
            {0x7F,0x02,0x0C,0x02,0x7F}, // 'M'
            {0x7F,0x04,0x08,0x10,0x7F}, // 'N'
            {0x3E,0x41,0x41,0x41,0x3E}, // 'O'
            {0x7F,0x09,0x09,0x09,0x06}, // 'P'
            {0x3E,0x41,0x51,0x21,0x5E}, // 'Q'
            {0x7F,0x09,0x19,0x29,0x46}, // 'R'
            {0x46,0x49,0x49,0x49,0x31}, // 'S'
            {0x01,0x01,0x7F,0x01,0x01}, // 'T'
            {0x3F,0x40,0x40,0x40,0x3F}, // 'U'
            {0x1F,0x20,0x40,0x20,0x1F}, // 'V'
            {0x3F,0x40,0x38,0x40,0x3F}, // 'W'
            {0x63,0x14,0x08,0x14,0x63}, // 'X'
            {0x07,0x08,0x70,0x08,0x07}, // 'Y'
            {0x61,0x51,0x49,0x45,0x43}, // 'Z'
            {0x00,0x7F,0x41,0x41,0x00}, // '['
            {0x02,0x04,0x08,0x10,0x20}, // '\\'
            {0x00,0x41,0x41,0x7F,0x00}, // ']'
            {0x04,0x02,0x01,0x02,0x04}, // '^'
            {0x40,0x40,0x40,0x40,0x40}, // '_'
            {0x00,0x01,0x02,0x04,0x00}, // '`'
            {0x20,0x54,0x54,0x54,0x78}, // 'a'
            {0x7F,0x48,0x44,0x44,0x38}, // 'b'
            {0x38,0x44,0x44,0x44,0x20}, // 'c'
            {0x38,0x44,0x44,0x48,0x7F}, // 'd'
            {0x38,0x54,0x54,0x54,0x18}, // 'e'
            {0x08,0x7E,0x09,0x01,0x02}, // 'f'
            {0x0C,0x52,0x52,0x52,0x3E}, // 'g'
            {0x7F,0x08,0x04,0x04,0x78}, // 'h'
            {0x00,0x44,0x7D,0x40,0x00}, // 'i'
            {0x20,0x40,0x44,0x3D,0x00}, // 'j'
            {0x7F,0x10,0x28,0x44,0x00}, // 'k'
            {0x00,0x41,0x7F,0x40,0x00}, // 'l'
            {0x7C,0x04,0x18,0x04,0x78}, // 'm'
            {0x7C,0x08,0x04,0x04,0x78}, // 'n'
            {0x38,0x44,0x44,0x44,0x38}, // 'o'
            {0x7C,0x14,0x14,0x14,0x08}, // 'p'
            {0x08,0x14,0x14,0x18,0x7C}, // 'q'
            {0x7C,0x08,0x04,0x04,0x08}, // 'r'
            {0x48,0x54,0x54,0x54,0x20}, // 's'
            {0x04,0x3F,0x44,0x40,0x20}, // 't'
            {0x3C,0x40,0x40,0x20,0x7C}, // 'u'
            {0x1C,0x20,0x40,0x20,0x1C}, // 'v'
            {0x3C,0x40,0x30,0x40,0x3C}, // 'w'
            {0x44,0x28,0x10,0x28,0x44}, // 'x'
            {0x0C,0x50,0x50,0x50,0x3C}, // 'y'
            {0x44,0x64,0x54,0x4C,0x44}, // 'z'
            {0x00,0x08,0x36,0x41,0x00}, // '{'
            {0x00,0x00,0x7F,0x00,0x00}, // '|'
            {0x00,0x41,0x36,0x08,0x00}, // '}'
            {0x10,0x08,0x08,0x10,0x08}, // '~'
        };

        void FillRectRGBA(uint8_t* pBuf, int nW, int nH, int x0, int y0, int w, int h,
                          uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255)
        {
            for (int y = y0; y < y0 + h; ++y)
            {
                if (y < 0 || y >= nH) continue;
                for (int x = x0; x < x0 + w; ++x)
                {
                    if (x < 0 || x >= nW) continue;
                    uint8_t* p = pBuf + (y * nW + x) * 4;
                    p[0] = r; p[1] = g; p[2] = b; p[3] = a;
                }
            }
        }

        void DrawText5x7(uint8_t* pBuf, int nW, int nH, int x0, int y0, int nScale,
                         const char* pszText, uint8_t r, uint8_t g, uint8_t b)
        {
            if (!pszText) return;
            int cx = x0, cy = y0;
            const int nAdvX = 6 * nScale;
            const int nAdvY = 10 * nScale;
            for (const char* p = pszText; *p; ++p)
            {
                if (*p == '\n')
                {
                    cx = x0;
                    cy += nAdvY;
                    continue;
                }
                if (*p == '\r') continue;
                unsigned char uc = (unsigned char)*p;
                if (uc < 0x20 || uc > 0x7E) uc = '?';
                const uint8_t* glyph = kFont5x7[uc - 0x20];
                for (int col = 0; col < 5; ++col)
                {
                    const uint8_t bits = glyph[col];
                    for (int row = 0; row < 7; ++row)
                    {
                        if (bits & (1u << row))
                        {
                            FillRectRGBA(pBuf, nW, nH,
                                         cx + col * nScale, cy + row * nScale,
                                         nScale, nScale, r, g, b, 255);
                        }
                    }
                }
                cx += nAdvX;
            }
        }
    }

    namespace
    {
        //--------------------------------------------------------------------
        // The error screen, drawn like Half-Life 2's own menu: the title over
        // a hazy backdrop, and a grey GameUI dialog with a dark list box and
        // an outlined button. No game file can be relied on here, so the text
        // is the console's own font (OSGetSharedData), which every Wii U has;
        // the 5x7 font above is the fallback.
        //--------------------------------------------------------------------
        struct Canvas_t
        {
            uint8_t*       m_pBits;
            int            m_nW, m_nH;
            bool           m_bFont;
            stbtt_fontinfo m_Font;
            int m_nQuit[4];     // the Quit button: x, y, width, height
        };

        struct Rgb_t { uint8_t r, g, b; };

        void BlendPixel(Canvas_t& c, int x, int y, Rgb_t col, int a)
        {
            if (x < 0 || y < 0 || x >= c.m_nW || y >= c.m_nH || a <= 0) return;
            uint8_t* p = c.m_pBits + (y * c.m_nW + x) * 4;
            p[0] = (uint8_t)(p[0] + ((int)col.r - p[0]) * a / 255);
            p[1] = (uint8_t)(p[1] + ((int)col.g - p[1]) * a / 255);
            p[2] = (uint8_t)(p[2] + ((int)col.b - p[2]) * a / 255);
        }

        // Rounded corners as vgui draws a frame's; nRadius 0 for a plain box.
        void BlendBox(Canvas_t& c, int x0, int y0, int w, int h, int nRadius, Rgb_t col, int a)
        {
            for (int y = 0; y < h; ++y)
            {
                for (int x = 0; x < w; ++x)
                {
                    float flCover = 1.0f;
                    const int cx = x < nRadius ? nRadius - x : (x >= w - nRadius ? x - (w - nRadius - 1) : 0);
                    const int cy = y < nRadius ? nRadius - y : (y >= h - nRadius ? y - (h - nRadius - 1) : 0);
                    if (cx > 0 && cy > 0)
                    {
                        flCover = nRadius + 0.5f - sqrtf((float)(cx * cx + cy * cy));
                        flCover = flCover < 0.0f ? 0.0f : (flCover > 1.0f ? 1.0f : flCover);
                    }
                    BlendPixel(c, x0 + x, y0 + y, col, (int)(a * flCover));
                }
            }
        }

        void OutlineBox(Canvas_t& c, int x, int y, int w, int h, Rgb_t col, int a)
        {
            BlendBox(c, x, y, w, 1, 0, col, a);
            BlendBox(c, x, y + h - 1, w, 1, 0, col, a);
            BlendBox(c, x, y + 1, 1, h - 2, 0, col, a);
            BlendBox(c, x + w - 1, y + 1, 1, h - 2, 0, col, a);
        }

        // One line of UTF-8 with its baseline at y; returns the end x. With
        // bDraw false it only measures.
        float DrawTextLine(Canvas_t& c, float x, int y, float flPixels, float flSpacing,
                           const char* psz, int nLen, Rgb_t col, int a, bool bDraw = true)
        {
            if (!c.m_bFont)
            {
                const int nScale = flPixels >= 36.0f ? 4 : 2;
                char szGlyph[2] = { 0, 0 };
                for (int i = 0; i < nLen; ++i)
                {
                    if (((unsigned char)psz[i] & 0xC0) == 0x80) continue;
                    szGlyph[0] = (unsigned char)psz[i] < 0x80 ? psz[i] : 'A';
                    if (bDraw)
                    {
                        DrawText5x7(c.m_pBits, c.m_nW, c.m_nH, (int)x, y - 7 * nScale, nScale,
                                    szGlyph, col.r, col.g, col.b);
                    }
                    x += 6 * nScale;
                }
                return x;
            }

            const float flScale = stbtt_ScaleForMappingEmToPixels(&c.m_Font, flPixels);
            for (int i = 0; i < nLen; )
            {
                int nCode = (unsigned char)psz[i++];
                if ((nCode & 0xE0) == 0xC0 && i < nLen)
                {
                    nCode = ((nCode & 0x1F) << 6) | (psz[i++] & 0x3F);
                }
                const int nGlyph = stbtt_FindGlyphIndex(&c.m_Font, nCode);
                int nAdvance = 0, nBearing = 0;
                stbtt_GetGlyphHMetrics(&c.m_Font, nGlyph, &nAdvance, &nBearing);
                if (bDraw)
                {
                    const int nPenX = (int)floorf(x);
                    int gw = 0, gh = 0, gx = 0, gy = 0;
                    uint8_t* pGlyph = stbtt_GetGlyphBitmapSubpixel(
                        &c.m_Font, flScale, flScale, x - nPenX, 0.0f, nGlyph, &gw, &gh, &gx, &gy);
                    for (int yy = 0; pGlyph && yy < gh; ++yy)
                    {
                        for (int xx = 0; xx < gw; ++xx)
                        {
                            BlendPixel(c, nPenX + gx + xx, y + gy + yy, col,
                                       pGlyph[yy * gw + xx] * a / 255);
                        }
                    }
                    stbtt_FreeBitmap(pGlyph, NULL);
                }
                x += nAdvance * flScale + flSpacing;
            }
            return x;
        }

        float MeasureText(Canvas_t& c, float flPixels, const char* psz)
        {
            return DrawTextLine(c, 0.0f, 0, flPixels, 0.0f, psz, (int)strlen(psz),
                                Rgb_t{ 0, 0, 0 }, 0, false);
        }

        // Body text: plain lines, and rows of tab-separated columns, which go
        // in the list box. A last column reading "Missing" is highlighted.
        void PaintErrorScreen(Canvas_t& c, const char* pszTitle, const char* pszBody)
        {
            const Rgb_t kWhite = { 255, 255, 255 };
            const Rgb_t kText = { 224, 224, 218 };
            const Rgb_t kDim = { 176, 176, 168 };
            const Rgb_t kOrange = { 255, 176, 0 };
            const Rgb_t kBlack = { 0, 0, 0 };
            const int kLine = 30, kRow = 34;

            // Backdrop: the hazy City 17 sky behind the menu's loading screen.
            // Dithered, or the gradient bands on a TV.
            static const float s_Sky[4][4] =
            {
                { 0.00f,  84.0f,  88.0f,  84.0f },
                { 0.58f, 150.0f, 144.0f, 118.0f },
                { 0.72f, 104.0f,  98.0f,  80.0f },
                { 1.00f,  44.0f,  42.0f,  36.0f },
            };
            uint32_t nSeed = 0x2F6E2B1u;
            for (int y = 0; y < c.m_nH; ++y)
            {
                const float t = (float)y / (c.m_nH - 1);
                int k = 0;
                while (k < 2 && t > s_Sky[k + 1][0]) ++k;
                float f = (t - s_Sky[k][0]) / (s_Sky[k + 1][0] - s_Sky[k][0]);
                f = f * f * (3.0f - 2.0f * f);
                for (int x = 0; x < c.m_nW; ++x)
                {
                    nSeed = nSeed * 1664525u + 1013904223u;
                    const float flNoise = (float)(nSeed >> 24) / 255.0f;
                    uint8_t* p = c.m_pBits + (y * c.m_nW + x) * 4;
                    for (int i = 0; i < 3; ++i)
                    {
                        p[i] = (uint8_t)(s_Sky[k][i + 1] +
                                         (s_Sky[k + 1][i + 1] - s_Sky[k][i + 1]) * f + flNoise);
                    }
                    p[3] = 255;
                }
            }

            // The title, spaced out as on the main menu.
            const char* const kLogo = "H\xCE\xBBLF-LIFE";
            const float flLogoEnd = DrawTextLine(c, 100.0f, 128, 50.0f, 12.0f, kLogo,
                                                 (int)strlen(kLogo), kWhite, 255);
            DrawTextLine(c, flLogoEnd - 4.0f, 106, 26.0f, 0.0f, "2", 1, kWhite, 255);

            // Measure the body, then the frame around it.
            int nBodyH = 0;
            for (const char* p = pszBody; ; )
            {
                const int nLen = (int)strcspn(p, "\n");
                nBodyH += !nLen ? kLine / 2 : (memchr(p, '\t', nLen) ? kRow : kLine);
                if (!p[nLen]) break;
                p += nLen + 1;
            }
            const int fx = 100, fy = 176, fw = c.m_nW - 200;
            const int fh = 58 + nBodyH + 96;
            BlendBox(c, fx, fy, fw, fh, 10, Rgb_t{ 70, 70, 66 }, 214);
            DrawTextLine(c, fx + 24.0f, fy + 34, 20.0f, 0.5f, pszTitle, (int)strlen(pszTitle),
                         kWhite, 255);

            int y = fy + 58;
            for (const char* p = pszBody; ; )
            {
                const int nLen = (int)strcspn(p, "\n");
                if (nLen && memchr(p, '\t', nLen))
                {
                    static const int s_nColumns[3] = { 14, 330, 870 };
                    BlendBox(c, fx + 24, y, fw - 48, kRow, 0, kBlack, 120);
                    int nColumn = 0;
                    for (int i = 0; i <= nLen && nColumn < 3; ++nColumn)
                    {
                        int n = 0;
                        while (i + n < nLen && p[i + n] != '\t') ++n;
                        const bool bMissing = n == 7 && !strncmp(p + i, "Missing", 7);
                        DrawTextLine(c, (float)(fx + 24 + s_nColumns[nColumn]), y + 24, 20.0f, 0.0f,
                                     p + i, n, bMissing ? kOrange : (nColumn == 1 ? kDim : kText), 255);
                        i += n + 1;
                    }
                    y += kRow;
                }
                else
                {
                    DrawTextLine(c, fx + 24.0f, y + 22, 21.0f, 0.0f, p, nLen, kText, 255);
                    y += nLen ? kLine : kLine / 2;
                }
                if (!p[nLen]) break;
                p += nLen + 1;
            }

            // The button row: what the pad does on the left, Quit on the right.
            const int by = fy + fh - 56, bw = 130, bh = 34, bx = fx + fw - 24 - bw;
            BlendBox(c, fx + 24, by - 16, fw - 48, 1, 0, kWhite, 70);
            OutlineBox(c, bx, by, bw, bh, kWhite, 150);
            c.m_nQuit[0] = bx; c.m_nQuit[1] = by; c.m_nQuit[2] = bw; c.m_nQuit[3] = bh;
            DrawTextLine(c, bx + (bw - MeasureText(c, 20.0f, "Quit")) / 2, by + 24, 20.0f, 0.0f,
                         "Quit", 4, kWhite, 255);
            const char* const kLegend = "(A) Quit to the Wii U Menu";
            DrawTextLine(c, fx + 24.0f, by + 24, 18.0f, 0.0f, kLegend, (int)strlen(kLegend),
                         kDim, 255);
        }
    }

    void DebugShowErrorScreen(const char* pszTitle, const char* pszBody)
    {
        const int kTexW = 1280;
        const int kTexH = 720;

        const ProgramAttrib_t attribs[] =
        {
            {
                "aPosition", 0, offsetof(TexturedVertex_t, m_Position),
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, offsetof(TexturedVertex_t, m_TexCoord),
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        CGX2Program prog;
        if (!LoadBuiltinProgram(prog, BUILTIN_SHADER_TEXTURED, attribs, 2))
        {
            return;
        }

        TexturedVertex_t* pVerts = static_cast<TexturedVertex_t*>(
            memalign(GX2_VERTEX_BUFFER_ALIGNMENT, kTexturedVertexStride * 4));
        uint16_t* pIdx = static_cast<uint16_t*>(
            memalign(GX2_INDEX_BUFFER_ALIGNMENT, sizeof(uint16_t) * 6));
        uint8_t* pPixels = static_cast<uint8_t*>(malloc(kTexW * kTexH * 4));
        if (!pVerts || !pIdx || !pPixels)
        {
            free(pVerts);
            free(pIdx);
            free(pPixels);
            prog.Destroy();
            return;
        }

        const float pos[4][3] =
        {
            { -1.0f,  1.0f, 0.0f },
            {  1.0f,  1.0f, 0.0f },
            {  1.0f, -1.0f, 0.0f },
            { -1.0f, -1.0f, 0.0f },
        };
        const float uv[4][2] =
        {
            { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f },
        };
        for (int i = 0; i < 4; ++i)
        {
            pVerts[i].m_Position[0] = pos[i][0];
            pVerts[i].m_Position[1] = pos[i][1];
            pVerts[i].m_Position[2] = pos[i][2];
            pVerts[i].m_TexCoord[0] = uv[i][0];
            pVerts[i].m_TexCoord[1] = uv[i][1];
        }
        const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };
        memcpy(pIdx, indices, sizeof(indices));
        FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, pVerts, kTexturedVertexStride * 4);
        FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, pIdx, sizeof(uint16_t) * 6);

        Canvas_t canvas = {};
        canvas.m_pBits = pPixels;
        canvas.m_nW = kTexW;
        canvas.m_nH = kTexH;
        void* pFont = NULL;
        uint32_t nFontSize = 0;
        if (OSGetSharedData(OS_SHAREDDATATYPE_FONT_STANDARD, 0, &pFont, &nFontSize) && pFont)
        {
            const int nOffset = stbtt_GetFontOffsetForIndex(static_cast<uint8_t*>(pFont), 0);
            canvas.m_bFont = nOffset >= 0 &&
                stbtt_InitFont(&canvas.m_Font, static_cast<uint8_t*>(pFont), nOffset) != 0;
        }
        WHBLogPrintf("HL2U: error screen: system font %s (%u bytes)",
                     canvas.m_bFont ? "ok" : "unavailable, using the 5x7 one", (unsigned)nFontSize);
        PaintErrorScreen(canvas, pszTitle ? pszTitle : "Half-Life 2", pszBody ? pszBody : "");

        CGX2TextureManager texMgr;
        texMgr.Initialize();
        CGX2SamplerCache sampCache;
        TextureHandle hTex = texMgr.AllocateTexture(
            kTexW, kTexH, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8);
        if (hTex.IsValid())
        {
            texMgr.UploadTextureData(hTex.m_nID, pPixels, kTexW * kTexH * 4);
        }
        free(pPixels);

        const float mvp[16] =
        {
            1.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f,
            0.0f, 0.0f, 0.0f, 1.0f,
        };

        auto drawPass = [&](uint32_t vpW, uint32_t vpH)
        {
            if (!hTex.IsValid() || !hTex.m_pTexture) return;
            GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
            GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
            GX2SetColorControl(GX2_LOGIC_OP_COPY, 0, FALSE, TRUE);
            const GX2ChannelMask kNoChannels = static_cast<GX2ChannelMask>(0);
            GX2SetTargetChannelMasks(GX2_CHANNEL_MASK_RGBA,
                                     kNoChannels, kNoChannels, kNoChannels,
                                     kNoChannels, kNoChannels, kNoChannels, kNoChannels);
            GX2SetViewport(0.0f, 0.0f, (float)vpW, (float)vpH, 0.0f, 1.0f);
            GX2SetScissor(0, 0, vpW, vpH);
            StateShadowInvalidate();
            prog.Apply();
            GX2SetVertexUniformReg(UniformRegOffset(kMVPConstantRegister),
                                   UniformRegCount(kMVPRegisterCount), mvp);
            const GX2Sampler* pSampler = sampCache.GetDefault();
            if (pSampler)
            {
                GX2SetPixelTexture(hTex.m_pTexture, 0);
                GX2SetPixelSampler(pSampler, 0);
            }
            GX2SetAttribBuffer(0, kTexturedVertexStride * 4, kTexturedVertexStride, pVerts);
            GX2DrawIndexedEx(GX2_PRIMITIVE_MODE_TRIANGLES, 6, GX2_INDEX_TYPE_U16, pIdx, 0, 1);
            StateShadowInvalidate();
        };

        // Ignore already-held buttons on entry so the user can actually read the screen.
        uint32_t nFrames = 0;
        bool bWasTouched = true;
        while (wiiu::isRunning())
        {
            if (nFrames > 20)
            {
                VPADStatus vpad;
                VPADReadError err = VPAD_READ_SUCCESS;
                if (VPADRead(VPAD_CHAN_0, &vpad, 1, &err) > 0 && err == VPAD_READ_SUCCESS)
                {
                    // Quit by touch, with a finger's width around the button.
                    // Calibrated points are 1280x720, as the picture is.
                    VPADTouchData touch;
                    VPADGetTPCalibratedPoint(VPAD_CHAN_0, &touch, &vpad.tpNormal);
                    const bool bTouched = touch.touched && (touch.validity & 0x3) == 0;
                    const int tx = touch.x - canvas.m_nQuit[0], ty = touch.y - canvas.m_nQuit[1];
                    const bool bQuitTouched = bTouched && !bWasTouched &&
                        tx > -24 && tx < canvas.m_nQuit[2] + 24 &&
                        ty > -24 && ty < canvas.m_nQuit[3] + 24;
                    bWasTouched = bTouched;

                    if (bQuitTouched ||
                        (vpad.trigger & (VPAD_BUTTON_A | VPAD_BUTTON_B | VPAD_BUTTON_PLUS)))
                    {
                        wiiu::requestExit();
                        break;
                    }
                }
            }

            wiiu::beginFrame();

            WHBGfxBeginRenderTV();
            WHBGfxClearColor(0.086f, 0.094f, 0.110f, 1.0f);
            const GX2ColorBuffer* pTV = WHBGfxGetTVColourBuffer();
            drawPass(pTV ? pTV->surface.width : 1280, pTV ? pTV->surface.height : 720);
            WHBGfxFinishRenderTV();

            WHBGfxBeginRenderDRC();
            WHBGfxClearColor(0.086f, 0.094f, 0.110f, 1.0f);
            const GX2ColorBuffer* pDRC = WHBGfxGetDRCColourBuffer();
            drawPass(pDRC ? pDRC->surface.width : 854, pDRC ? pDRC->surface.height : 480);
            WHBGfxFinishRenderDRC();

            wiiu::endFrame();
            ++nFrames;
        }

        texMgr.Shutdown();
        free(pVerts);
        free(pIdx);
        prog.Destroy();
    }

}  // namespace gx2
