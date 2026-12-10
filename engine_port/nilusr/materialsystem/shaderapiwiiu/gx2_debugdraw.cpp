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

#include <gx2/draw.h>
#include <gx2/mem.h>
#include <gx2/texture.h>
#include <gx2/registers.h>
#include <gx2/utils.h>
#include <whb/gfx.h>
#include <whb/log.h>

#include <malloc.h>
#include <math.h>
#include <stddef.h>   // offsetof
#include <stdlib.h>
#include <string.h>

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

}  // namespace gx2
