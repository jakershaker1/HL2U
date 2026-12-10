//=============================================================================
// gx2_gpudebug.h - "HL2U: gpu:" progress lines for finding a GPU hang on
// real hardware.
//
// Cemu does not hang where the console does (it does not model the CPU data
// cache, and it is lenient about register state), so a hardware-only GPU hang
// has to be found from the console's own log. This watches the GPU's retired
// timestamp:
//
//   - every frame (Present, after WHBGfxFinishRender's GX2DrawDone): whether
//     the GPU retired the frame, the last submitted and retired timestamps
//     and the swap/flip counts. One line for each of the first kVerboseFrames
//     frames, and after that a line only when the frame did not retire
//     (GX2DrawDone gives up after its timeout and returns FALSE; WHBGfx drops
//     the result, so it is read back from the timestamps).
//   - every draw, for the first kDrawCheckFrames frames: after the draw is
//     queued the command buffer is flushed and the GPU given kDrawTimeoutMs
//     to retire it. The first draw it does not retire is logged with the
//     last few draws before it, and per-draw checking stops (the GPU is gone).
//
// Each check costs a GX2Flush and a wait for the GPU, so the per-draw part is
// confined to the first frames of the run.
//
// To switch all of it off, set HL2U_GPU_DEBUG to 0: every hook below becomes
// an empty inline and nothing is compiled in.
//=============================================================================

#pragma once

#include <stdint.h>

#ifndef HL2U_GPU_DEBUG
#define HL2U_GPU_DEBUG 1
#endif

// The startup GPU self-test (shaderapiwiiu.cpp, RunGpuSelfTestOnce) runs
// unless hl2u_map.txt says "nogputest"; with this 0 it runs only for
// "gputest". It costs ~45 triangles and a wait for each (the 22 hang cases,
// then the 21 "gpu-readback:" colour checks), about 0.3 s and ~45 log lines.
// On for the hardware run that validates the read-port fix; set this to 0
// afterwards so normal runs are quiet and only "gputest" runs it.
#ifndef HL2U_GPU_SELFTEST_DEFAULT
#define HL2U_GPU_SELFTEST_DEFAULT 0
#endif

namespace gx2
{
#if HL2U_GPU_DEBUG
    // Names the material/program the next mesh draws belong to. pszMaterial
    // is copied; it need only live for the call.
    void GpuDebugSetContext(const char* pszMaterial, uint32_t nProgramHash,
                            int nStaticIndex, int nSnapshot);

    // After every GX2Draw*/GX2Clear*/GX2CopySurface the backend issues.
    // pszWhat is a string literal ("mesh", "clear", "blit", ...).
    void GpuDebugAfterDraw(const char* pszWhat, uint32_t nPrimMode, uint32_t nCount);

    // Flushes and waits up to nTimeoutMs for the GPU to retire everything
    // submitted. True when it did.
    bool GpuWaitRetired(uint32_t nTimeoutMs);

    // Around WHBGfxFinishRender in Present.
    void GpuDebugBeforeSwap();
    // bPipelined: hl2u_gpu_pipeline 1, where the frame is expected to be
    // still on the GPU after the swap (gx2_frame.h).
    void GpuDebugAfterSwap(bool bPipelined = false);
#else
    inline void GpuDebugSetContext(const char*, uint32_t, int, int) {}
    inline void GpuDebugAfterDraw(const char*, uint32_t, uint32_t) {}
    inline void GpuDebugBeforeSwap() {}
    inline void GpuDebugAfterSwap(bool = false) {}
#endif
}
