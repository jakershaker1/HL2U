//=============================================================================
// gx2_cpuflush.h - hand CPU-written memory to the GPU.
//
// Espresso's data cache is not coherent with Latte. Anything the CPU writes
// and the GPU then reads (vertices, indices, texels, fetch shaders) has to be
// written back out of the CPU cache, and the GPU's own caches told to drop
// what they hold for that range. GX2Invalidate with a GX2_INVALIDATE_MODE_CPU*
// mode does both: DCFlushRange on the CPU side, a SURFACE_SYNC on the GPU
// side. Cemu models neither cache, so a missing or short flush only shows on
// the console.
//
// The GPU half works in 256-byte units: GX2 rounds the size up to 256 but the
// base address DOWN (CP_COHER_BASE holds address >> 8), so a range that does
// not start on a 256-byte boundary leaves its last partial unit outside the
// sync - the vertex fetcher can then read the tail of a dynamic mesh from a
// stale texture-cache line. Widening the range to whole 256-byte units on
// both ends closes that. The extra bytes flushed on the CPU side are only
// written back, never discarded, so widening is harmless to neighbours.
//
// Off GX2's core (the main thread with hl2u_qms_main_core, recording a
// queued frame) the SURFACE_SYNC packet may not be written: the CPU half is
// done at once and the GPU half queued for the owner (gx2_thread.h,
// DeferGPUInvalidate). On GX2's core - every call in mat_queue_mode 0 - the
// call is GX2Invalidate exactly as before.
//=============================================================================

#pragma once

#include <coreinit/core.h>
#include <gx2/mem.h>
#include <stdint.h>

#include "gx2_thread.h"

namespace gx2
{
    inline void FlushCPUWrites(GX2InvalidateMode mode, const void* p, uint32_t nBytes)
    {
        if (!p || nBytes == 0)
        {
            return;
        }
        const uintptr_t nBegin = (uintptr_t)p & ~(uintptr_t)0xFF;
        const uintptr_t nEnd = ((uintptr_t)p + nBytes + 0xFF) & ~(uintptr_t)0xFF;
        if (g_bGX2OwnerChecks && OSGetCoreId() != g_nGX2Core)
        {
            DeferGPUInvalidate((uint32_t)mode, (const void*)nBegin, (uint32_t)(nEnd - nBegin));
            return;
        }
        GX2Invalidate(mode, (void*)nBegin, (uint32_t)(nEnd - nBegin));
    }
}
