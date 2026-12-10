//=============================================================================
// gx2_stats.h - plain counters for the on-screen debug overlay
// (engine_port/src/engine/debug_overlay.cpp, docs/HARDWARE_TEST.md).
//
// Monotonic and unsynchronised: the GX2 backend runs on one thread, and the
// overlay only ever takes differences between two reads, so a torn or stale
// value costs one frame of accuracy and nothing else. A counter bump is one
// add to a global, which is why this is always compiled in rather than behind
// a switch that would have to be turned on for exactly the runs that need it.
//=============================================================================

#pragma once

#include <stdint.h>
#include <gx2/enum.h>

namespace gx2
{
    struct Stats_t
    {
        uint32_t m_nDraws;          // GX2Draw* calls issued
        uint32_t m_nPrims;          // primitives those calls assemble
        uint32_t m_nTextureBytes;   // live surface bytes, textures and RTs
        uint32_t m_nRenderTargetBytes;  // of which: render targets
        // HL2U (perf): GX2 state traffic, for the perf line's "gx" field
        // (tools/bench/README.md). Counted where the call is issued, so a
        // call a filter skips is not counted.
        uint32_t m_nShaderSets;     // GX2SetFetchShader/VertexShader/PixelShader
        uint32_t m_nSnapApplies;    // ShadowState_t::Apply calls (snapshot changes)
        uint32_t m_nStateRegs;      // GX2Set*Reg calls those applies issued
        uint32_t m_nUniformUploads; // GX2Set{Vertex,Pixel}UniformReg runs
        uint32_t m_nTexBinds;       // GX2SetPixelTexture + GX2SetPixelSampler
        uint32_t m_nAttribSets;     // GX2SetAttribBuffer from CGX2Mesh::RenderPass
    };

    extern Stats_t g_Stats;

    inline uint32_t PrimCount(GX2PrimitiveMode mode, uint32_t n)
    {
        switch (mode)
        {
        case GX2_PRIMITIVE_MODE_TRIANGLES:      return n / 3;
        case GX2_PRIMITIVE_MODE_TRIANGLE_STRIP:
        case GX2_PRIMITIVE_MODE_TRIANGLE_FAN:   return n > 2 ? n - 2 : 0;
        case GX2_PRIMITIVE_MODE_QUADS:          return n / 4 * 2;
        case GX2_PRIMITIVE_MODE_LINES:          return n / 2;
        case GX2_PRIMITIVE_MODE_LINE_STRIP:     return n > 1 ? n - 1 : 0;
        default:                                return n;
        }
    }

    inline void CountDraw(GX2PrimitiveMode mode, uint32_t nIndicesOrVerts)
    {
        ++g_Stats.m_nDraws;
        g_Stats.m_nPrims += PrimCount(mode, nIndicesOrVerts);
    }
}
