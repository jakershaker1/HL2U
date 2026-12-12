//=============================================================================
// gx2_frame.h - frame timing (the perf log) and CPU/GPU pipelining for the
// engine path's Present (shaderapiwiiu.cpp). docs/RENDERER.md, section
// "CPU/GPU pipelining", and tools/bench/README.md.
//
// Two halves:
//
//   wiiu::  - what the engine side reads (src/engine/debug_overlay.cpp): a
//             2-second window of frame, CPU, wait and GPU times, and the
//             overlay's short average. Plain types only, so the engine can
//             include this header without the backend's.
//
//   gx2::   - what the backend uses: frame serials, the write guard and the
//             deferred-free queue that make hl2u_gpu_pipeline 1 safe, and the
//             Present hooks.
//
// ConVars (defined engine-side in debug_overlay.cpp, read here by name):
//   hl2u_perflog       1 (default) = timing + GPU timestamps + log lines;
//                      0 = none of it, and no extra GX2 call at all.
//   hl2u_gpu_pipeline  1 (default since 2026-12-10) = the CPU may run one
//                      frame ahead of the GPU; 0 = WHBGfxFinishRender/
//                      WHBGfxBeginRender, the CPU waits for the GPU every
//                      frame (the old path, kept as the off switch). Until
//                      the engine has registered the ConVar (the first
//                      Presents of startup) the old path runs.
//
// Threads: Present - and so every gx2:: hook below - runs on whichever thread
// owns the GX2 device: the main thread with mat_queue_mode 0, the MatQueue
// thread with mat_queue_mode 2 (docs/RENDERER.md "Queued material system").
// The wiiu:: readers run on the main thread. The window, the overlay average
// and the deferred-free queue are shared between the two and guarded by one
// mutex (gx2_frame.cpp); the rest is touched by the device's owner only.
//=============================================================================

#pragma once

#include <stdint.h>

namespace wiiu
{
    // Everything is milliseconds unless named otherwise. A GPU figure with
    // m_nGpuSamples == 0 means "not available" (no timestamps came back -
    // Cemu, or hl2u_perflog 0).
    struct PerfWindow_t
    {
        uint32_t m_nFrames;         // in-game frames in the window
        float m_flSeconds;          // wall time the window covers
        float m_flFrameAvg, m_flFrameP95, m_flFrameMax;
        float m_flCpuAvg, m_flCpuMax;
        float m_flWaitAvg, m_flWaitMax;
        uint32_t m_nGpuSamples;
        float m_flGpuAvg, m_flGpuMax;
        uint32_t m_nDraws, m_nPrims;    // per frame, averaged
        // HL2U (perf): GX2 state calls per frame, averaged (gx2_stats.h):
        // shader stage sets, snapshot applies, state registers issued,
        // uniform uploads, texture+sampler binds, vertex-buffer sets.
        uint32_t m_nShaderSets, m_nSnapApplies, m_nStateRegs;
        uint32_t m_nUniformUploads, m_nTexBinds, m_nAttribSets;
        uint32_t m_nGuardWaits;     // pipeline write-guard stalls in the window
        uint32_t m_nDeferredFrees;  // frees the pipeline deferred in the window
        int m_nPipe;                // hl2u_gpu_pipeline at the last frame
        uint32_t m_nGpuClockHz;     // GX2GetGPUSystemClock()
        uint32_t m_nGpuClockMeasHz; // timestamp rate measured against OSTime (0 = n/a)
        // mat_queue_mode 2 only (0 frames otherwise). frame/cpu/wait above are
        // then measured on the MatQueue thread, around its Presents; these
        // are the main thread's side and the MatQueue thread's busy time.
        uint32_t m_nMainFrames;     // main-thread frames that handed a queue over
        float m_flMainAvg;          // main thread, EndFrame to EndFrame
        float m_flMainWaitAvg;      // ... of which waiting for the previous queue
        uint32_t m_nRenderJobs;     // queued frames played back
        float m_flRenderBusyAvg;    // MatQueue thread, per queued frame (incl. Present)
    };

    // Fills out with the window since the previous call and starts a new one.
    // False when the window holds no frame.
    bool getPerfWindow(PerfWindow_t& out);

    // The engine says whether the local client is in a map; frames outside
    // one (loading, menus) are neither counted nor reported as spikes.
    void perfSetInGame(bool bInGame);

    // The overlay's figures: averages since the previous call.
    void perfGetRecent(float* pflCpu, float* pflWait, float* pflGpu, bool* pbGpuValid);

    // mat_queue_mode 2 (materialsystem/cmaterialsystem.cpp). Main thread,
    // once per CMaterialSystem::EndFrame that hands a queue over: the OS
    // ticks it waited for the previous queue to finish playing back.
    void perfMainFrame(uint64_t nWaitTicks);
    // MatQueue thread, once per queued frame played back: its OS ticks.
    void perfRenderJob(uint64_t nBusyTicks);
}

namespace gx2
{
    //------------------------------------------------------------------------
    // Frame serials. Serial N is the frame the CPU is building between
    // Present N-1 and Present N. With hl2u_gpu_pipeline 1, once Present N
    // returns every frame up to N-1 has retired on the GPU and frame N may
    // still be executing while the CPU builds N+1 - so the only frame a CPU
    // write can race is PipeSerial() - 1.
    //------------------------------------------------------------------------
    // HL2U (perf): inline - it is read per draw (texture and buffer use
    // stamps). Written only by FrameBegin (gx2_frame.cpp), on the thread
    // that runs Present, which is also the thread that draws.
    extern uint32_t g_nPipeSerial;
    // HL2U (perf): hl2u_dynmesh_fill_once, read once per frame (gx2_frame.cpp
    // FrameBegin, gx2_mesh.cpp Lock).
    extern bool g_bHL2UDynFillOnce;
    inline uint32_t PipeSerial() { return g_nPipeSerial; }

    // Call before the CPU writes memory the GPU read in frame nUseSerial
    // (0 = never used). Waits for that frame to retire if, and only if, it
    // may still be on the GPU. A no-op unless the last Present was pipelined.
    // A use in the frame being built (nUseSerial == PipeSerial()) is not
    // waited for: that ordering is the same with or without pipelining.
    void PipeGuardWrite(uint32_t nUseSerial);

    // free() for memory the GPU may still read: immediate unless the last
    // Present was pipelined, otherwise held until the frame being built
    // retires. PipeFreeWith takes the function that frees it (WHB's shader
    // frees, for instance).
    void PipeFree(void* p);
    void PipeFreeWith(void (*pfnFree)(void*), void* p);

    //------------------------------------------------------------------------
    // Present hooks, in call order (shaderapiwiiu.cpp, Present).
    //------------------------------------------------------------------------
    // First thing in Present: ends the frame's CPU time, decides this frame's
    // mode, and in mode 1 waits for the previous swap's flip before anything
    // is copied to a scan buffer.
    void FramePresentEnter();

    // Just before the swap: bottom-of-pipe GPU timestamp, swap clock start.
    void FrameBeforeSwap();

    // True when this Present uses the pipelined sequence.
    bool FramePipelined();

    // Mode 1 replacements for WHBGfxFinishRender / WHBGfxBeginRender.
    void PipeFinishRender();
    void PipeBeginRender();

    // Last thing in Present: frame totals, the log, the deferred frees that
    // have retired, the next frame's top-of-pipe GPU timestamp.
    void FrameBegin();
}
