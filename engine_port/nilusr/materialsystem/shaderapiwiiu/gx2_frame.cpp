//=============================================================================
// gx2_frame.cpp - see gx2_frame.h. docs/RENDERER.md "CPU/GPU pipelining".
//=============================================================================

#include "gx2_frame.h"
#include "gx2_stats.h"
#include "tier1/convar.h"

#include <coreinit/cache.h>
#include <coreinit/mutex.h>
#include <coreinit/time.h>
#include <gx2/context.h>
#include <gx2/display.h>
#include <gx2/event.h>
#include <gx2/state.h>
#include <gx2/swap.h>
#include <whb/gfx.h>
#include <whb/log.h>
#include <malloc.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "gx2_stateshadow.h"   // HL2U (perf)

// HL2U: hang breadcrumbs (platform_wiiu.h; the debug kit's HANG dump).
extern "C" void HL2U_Crumb(unsigned int nId, unsigned int nArg);
#define HL2U_FCRUMB(a, b, c, d, arg) \
    HL2U_Crumb((unsigned)(a) << 24 | (unsigned)(b) << 16 | (unsigned)(c) << 8 | (unsigned)(d), (unsigned)(arg))

// In libgx2 (wut's import stubs carry them) but not declared by wut's
// headers. Signatures as decaf-emu implements them (gx2_query.cpp, gx2_
// state.cpp): each Sample call queues a PM4 packet that makes the GPU write a
// 64-bit counter to *pResult - the "top" one when the command processor
// reaches the packet, the "bottom" one when everything before it has left
// the pipeline (an end-of-pipe event). GX2GetGPUSystemClock answers the rate
// of that counter in Hz.
extern "C"
{
    void GX2SampleTopGPUCycle(uint64_t* pResult);
    void GX2SampleBottomGPUCycle(uint64_t* pResult);
    uint32_t GX2GetGPUSystemClock(void);
}

namespace gx2
{
    uint32_t g_nPipeSerial = 1;     // PipeSerial(): the frame the CPU is building
    bool g_bHL2UDynFillOnce = true; // HL2U (perf): hl2u_dynmesh_fill_once (gx2_frame.h)
}

namespace
{
    //------------------------------------------------------------------------
    // The one lock: the log window, the overlay average and the deferred-free
    // queue, which the device's owner (Present; any backend free) and the
    // main thread (the wiiu:: readers, perfMainFrame) share once
    // mat_queue_mode 2 moves Present to the MatQueue thread. A Cafe OS mutex:
    // recursive, and it blocks rather than spins - the two threads share core
    // 1. Initialised on first use, which is the first Present - on the main
    // thread at start-up, long before a second thread can get here.
    //------------------------------------------------------------------------
    OSMutex s_FrameMutex;
    bool s_bFrameMutexInit = false;

    struct FrameLock_t
    {
        FrameLock_t()
        {
            if (!s_bFrameMutexInit)
            {
                OSInitMutexEx(&s_FrameMutex, "hl2u_frame");
                s_bFrameMutexInit = true;
            }
            OSLockMutex(&s_FrameMutex);
        }
        ~FrameLock_t() { OSUnlockMutex(&s_FrameMutex); }
    };

    //------------------------------------------------------------------------
    // ConVars, defined engine-side (src/engine/debug_overlay.cpp). Looked up
    // again every 64 reads until they exist: the first Presents can come
    // before the engine has registered them.
    //------------------------------------------------------------------------
    int ReadConVar(ConVarRef& ref, const char* pszName, int nDefault, uint32_t& nRetry)
    {
        if (!ref.IsValid())
        {
            if ((nRetry++ & 63) != 0)
            {
                return nDefault;
            }
            ref.Init(pszName, true);
            if (!ref.IsValid())
            {
                return nDefault;
            }
        }
        return ref.GetInt();
    }

    // Function-local so they are built on first use, after tier1's statics.
    ConVarRef& PerfLogRef()
    {
        static ConVarRef s_Ref("hl2u_perflog", true);
        return s_Ref;
    }
    ConVarRef& PipelineRef()
    {
        static ConVarRef s_Ref("hl2u_gpu_pipeline", true);
        return s_Ref;
    }
    ConVarRef& StateFilterRef()
    {
        static ConVarRef s_Ref("hl2u_state_filter", true);
        return s_Ref;
    }
    ConVarRef& DynFillOnceRef()
    {
        static ConVarRef s_Ref("hl2u_dynmesh_fill_once", true);
        return s_Ref;
    }
    uint32_t s_nPerfLogRetry = 0;
    uint32_t s_nPipelineRetry = 0;
    uint32_t s_nStateFilterRetry = 0;
    uint32_t s_nDynFillOnceRetry = 0;

    //------------------------------------------------------------------------
    // Pipelining state.
    //------------------------------------------------------------------------
    uint32_t& s_nSerial = gx2::g_nPipeSerial;   // frame being built (gx2_frame.h)
    OSTime s_FrameTimestamp[4];         // [serial & 3]: last submitted at its swap; 0 = retired by DrawDone
    bool s_bPipeActive = false;         // last Present was pipelined, and nothing has drained since
    bool s_bThisFramePipelined = false; // mode chosen at FramePresentEnter
    OSTime s_tLastPresent = 0;

    struct DeferredFree_t
    {
        void (*m_pfnFree)(void*);
        void* m_p;
        uint32_t m_nSerial;
    };
    const int kMaxDeferred = 8192;
    DeferredFree_t* s_pDeferred = NULL;
    int s_nDeferred = 0;

    // Counters for the log window.
    uint32_t s_nGuardWaits = 0;
    uint32_t s_nDeferredFrees = 0;

    void FreeWithLibc(void* p) { free(p); }

    // Everything submitted has retired: free the whole queue.
    void DrainDeferred()
    {
        for (int i = 0; i < s_nDeferred; ++i)
        {
            s_pDeferred[i].m_pfnFree(s_pDeferred[i].m_p);
        }
        s_nDeferred = 0;
    }

    // Free the entries of frames up to nRetiredSerial, keep the rest in order.
    void FreeRetired(uint32_t nRetiredSerial)
    {
        int nKeep = 0;
        for (int i = 0; i < s_nDeferred; ++i)
        {
            const DeferredFree_t& e = s_pDeferred[i];
            if ((int32_t)(e.m_nSerial - nRetiredSerial) <= 0)
            {
                e.m_pfnFree(e.m_p);
            }
            else
            {
                s_pDeferred[nKeep++] = e;
            }
        }
        s_nDeferred = nKeep;
    }

    // The GPU is drained (GX2DrawDone): nothing can be in flight any more.
    void DrainAll()
    {
        HL2U_FCRUMB('D', 'r', 'n', 'A', 0);
        GX2DrawDone();
        DrainDeferred();
        s_bPipeActive = false;
    }

    //------------------------------------------------------------------------
    // Timing.
    //------------------------------------------------------------------------
    uint32_t s_nTicksPerSecond = 0;

    float TicksToMs(uint64_t n)
    {
        return (float)((double)n * 1000.0 / (double)s_nTicksPerSecond);
    }

    OSTime s_tFrameStart = 0;   // end of the previous Present
    OSTime s_tEnter = 0;        // entry of this Present
    OSTime s_tSwapStart = 0;
    uint64_t s_nEntryWait = 0;  // mode 1: the flip wait at entry
    bool s_bInGame = false;
    uint32_t s_nInGameSerial = 0;   // frame the engine last said "in a map" in
    bool s_bPerfOn = true;

    //------------------------------------------------------------------------
    // GPU timestamps. Each frame gets a top-of-pipe sample at its start and a
    // bottom-of-pipe sample before its swap, in a ring read kGpuLag frames
    // later - after the frame has certainly retired in either mode, so the
    // read never waits. Every sample has a 64-byte cache line to itself: the
    // GPU writes it behind the CPU's back, and a line the CPU flushes for a
    // neighbouring sample must not write a stale copy over it.
    //------------------------------------------------------------------------
    const int kGpuRing = 8;
    const uint32_t kGpuLag = 2;
    const uint64_t kSentinel = ~0ull;

    struct GpuSlot_t
    {
        uint32_t m_nSerial;     // 0 = nothing issued
        bool m_bTop, m_bBottom; // which samples were issued
        bool m_bCounted;        // frame went into the log window
        OSTime m_tCpuStart;     // CPU time of the top sample, for the clock check
        // Spike recorded at this frame, printed once its GPU time is known.
        bool m_bSpike;
        uint64_t m_nFrame, m_nCpu, m_nWait;
    };
    GpuSlot_t s_GpuSlots[kGpuRing];
    uint8_t* s_pGpuMem = NULL;  // kGpuRing * 2 lines
    bool s_bGpuMemTried = false;
    int s_nDecode = 0;          // which byte order the counter reads back in
    bool s_bDecodeLogged = false;
    uint32_t s_nGpuClock = 0;       // GX2GetGPUSystemClock()
    uint32_t s_nGpuClockUse = 0;    // the rate the log uses: stated, or measured if they disagree

    uint64_t* SampleAddr(int nSlot, bool bTop)
    {
        return reinterpret_cast<uint64_t*>(s_pGpuMem + (nSlot * 2 + (bTop ? 0 : 1)) * 64);
    }

    void IssueSample(int nSlot, bool bTop)
    {
        uint64_t* p = SampleAddr(nSlot, bTop);
        *p = kSentinel;
        DCFlushRange(p, 64);
        if (bTop)
        {
            GX2SampleTopGPUCycle(p);
        }
        else
        {
            GX2SampleBottomGPUCycle(p);
        }
        // GX2 may itself store a placeholder through the CPU cache before
        // queueing the packet; write that out now so it cannot be evicted
        // over the GPU's value later.
        DCFlushRange(p, 64);
    }

    uint64_t Decode(uint64_t v, int nMode)
    {
        switch (nMode)
        {
        case 1:  return (v << 32) | (v >> 32);   // dwords swapped
        case 2:  return __builtin_bswap64(v);    // little-endian
        default: return v;
        }
    }

    // A GPU frame time in counter ticks, or 0 when the pair is not usable.
    uint64_t ReadGpuDelta(int nSlot, uint64_t* pTop)
    {
        uint64_t* pT = SampleAddr(nSlot, true);
        uint64_t* pB = SampleAddr(nSlot, false);
        DCInvalidateRange(pT, 64);
        DCInvalidateRange(pB, 64);
        const uint64_t t = *pT, b = *pB;
        // Say what came back the first few times a pair is unusable, so a
        // "gpu n/a" can be told apart: never written (sentinel), zero, or a
        // value in a unit or byte order this does not understand.
        static uint32_t s_nBadLogged = 0;
        if (t == kSentinel || b == kSentinel || t == 0 || b == 0)
        {
            if (s_nBadLogged < 3)
            {
                ++s_nBadLogged;
                WHBLogPrintf("HL2U: perf: GPU timestamp pair unusable: top %016llx bottom %016llx",
                             (unsigned long long)t, (unsigned long long)b);
            }
            return 0;
        }
        // Plausible: positive and under half a second at the stated clock
        // (or at 1 GHz if GX2 states none).
        const uint64_t nLimit = (s_nGpuClockUse ? (uint64_t)s_nGpuClockUse : 1000000000ull) / 2;
        for (int i = 0; i < 3; ++i)
        {
            const int nMode = (s_nDecode + i) % 3;
            const uint64_t dt = Decode(t, nMode), db = Decode(b, nMode);
            if (db > dt && db - dt < nLimit)
            {
                if (nMode != s_nDecode || !s_bDecodeLogged)
                {
                    WHBLogPrintf("HL2U: perf: GPU timestamps read back %s",
                                 nMode == 0 ? "native" : nMode == 1 ? "dword-swapped" : "byte-swapped");
                    s_bDecodeLogged = true;
                }
                s_nDecode = nMode;
                *pTop = dt;
                return db - dt;
            }
        }
        if (s_nBadLogged < 3)
        {
            ++s_nBadLogged;
            WHBLogPrintf("HL2U: perf: GPU timestamp pair unusable: top %016llx bottom %016llx",
                         (unsigned long long)t, (unsigned long long)b);
        }
        return 0;
    }

    //------------------------------------------------------------------------
    // The 2-second log window and the overlay's short average.
    //------------------------------------------------------------------------
    const int kMaxWindowFrames = 1024;
    struct Window_t
    {
        OSTime m_tStart;
        uint32_t m_nFrames;
        uint64_t m_nSumFrame, m_nMaxFrame;
        uint64_t m_nSumCpu, m_nMaxCpu;
        uint64_t m_nSumWait, m_nMaxWait;
        uint32_t m_nGpu;
        uint64_t m_nSumGpu, m_nMaxGpu;
        uint32_t m_nDraws0, m_nPrims0;
        gx2::Stats_t m_Stats0;      // HL2U (perf): counters at the window start
        uint32_t m_nGuard0, m_nDeferred0;
        uint32_t m_nPresents;
        // First and last decoded top-of-frame samples, for the clock check.
        bool m_bClock0;
        uint64_t m_nGpu0, m_nGpu1;
        OSTime m_tCpu0, m_tCpu1;
        // mat_queue_mode 2: the main thread's frames and waits, the MatQueue
        // thread's busy time per queued frame.
        uint32_t m_nMainFrames;
        uint64_t m_nSumMain, m_nSumMainWait;
        uint32_t m_nRenderJobs;
        uint64_t m_nSumRenderBusy;
    };
    Window_t s_Window;
    uint32_t s_FrameTicks[kMaxWindowFrames];

    struct Recent_t
    {
        uint32_t m_nFrames;
        uint64_t m_nSumCpu, m_nSumWait;
        uint32_t m_nGpu;
        uint64_t m_nSumGpu;
    };
    Recent_t s_Recent;

    OSTime s_tLastSpike = 0;
    OSTime s_tLastMainFrame = 0;    // perfMainFrame's previous call

    void ResetWindow(OSTime tNow)
    {
        memset(&s_Window, 0, sizeof(s_Window));
        s_Window.m_tStart = tNow;
        s_Window.m_nDraws0 = gx2::g_Stats.m_nDraws;
        s_Window.m_nPrims0 = gx2::g_Stats.m_nPrims;
        s_Window.m_Stats0 = gx2::g_Stats;
        s_Window.m_nGuard0 = s_nGuardWaits;
        s_Window.m_nDeferred0 = s_nDeferredFrees;
    }

    void PrintSpike(const GpuSlot_t& slot, bool bGpu, uint64_t nGpu)
    {
        char szGpu[24];
        if (bGpu)
        {
            const float f = (float)((double)nGpu * 1000.0 / (double)s_nGpuClockUse);
            snprintf(szGpu, sizeof(szGpu), "%.1f", f);
        }
        else
        {
            strcpy(szGpu, "n/a");
        }
        WHBLogPrintf("HL2U: perf spike: frame %u %.1f ms | cpu %.1f | wait %.1f | gpu %s | pipe %d",
                     slot.m_nSerial, TicksToMs(slot.m_nFrame), TicksToMs(slot.m_nCpu),
                     TicksToMs(slot.m_nWait), szGpu, s_bThisFramePipelined ? 1 : 0);
    }

    // Reads back frame nSerial's GPU samples (if they were issued) into the
    // window, and prints its spike line if it had one.
    void ResolveGpuFrame(uint32_t nSerial)
    {
        GpuSlot_t& slot = s_GpuSlots[nSerial % kGpuRing];
        if (slot.m_nSerial != nSerial)
        {
            return;
        }
        uint64_t nTop = 0, nDelta = 0;
        if (slot.m_bTop && slot.m_bBottom && s_pGpuMem)
        {
            nDelta = ReadGpuDelta(nSerial % kGpuRing, &nTop);
        }
        const bool bGpu = nDelta != 0 && s_nGpuClockUse != 0;
        if (nDelta != 0)
        {
            if (!s_Window.m_bClock0)
            {
                s_Window.m_bClock0 = true;
                s_Window.m_nGpu0 = nTop;
                s_Window.m_tCpu0 = slot.m_tCpuStart;
            }
            s_Window.m_nGpu1 = nTop;
            s_Window.m_tCpu1 = slot.m_tCpuStart;
        }
        if (bGpu)
        {
            // Counter ticks to OS ticks, so the window keeps one unit.
            const uint64_t nOs = nDelta * (uint64_t)s_nTicksPerSecond / (uint64_t)s_nGpuClockUse;
            if (slot.m_bCounted)
            {
                ++s_Window.m_nGpu;
                s_Window.m_nSumGpu += nOs;
                if (nOs > s_Window.m_nMaxGpu)
                {
                    s_Window.m_nMaxGpu = nOs;
                }
            }
            ++s_Recent.m_nGpu;
            s_Recent.m_nSumGpu += nOs;
        }
        if (slot.m_bSpike)
        {
            PrintSpike(slot, bGpu, nDelta);
        }
        slot.m_nSerial = 0;
    }
}

//============================================================================
// wiiu:: - the engine's side.
//============================================================================
namespace wiiu
{
    void perfSetInGame(bool bInGame)
    {
        // Called from the in-game vgui paint only, which does not run while a
        // level loads - so "in a map" also expires if a frame goes by without
        // it (FrameBegin).
        s_bInGame = bInGame;
        s_nInGameSerial = s_nSerial;
    }

    bool getPerfWindow(PerfWindow_t& out)
    {
        FrameLock_t lock;
        memset(&out, 0, sizeof(out));
        const OSTime tNow = OSGetSystemTime();
        const Window_t& w = s_Window;
        if (!s_nTicksPerSecond || w.m_nFrames == 0)
        {
            ResetWindow(tNow);
            return false;
        }

        out.m_nFrames = w.m_nFrames;
        out.m_flSeconds = TicksToMs(tNow - w.m_tStart) / 1000.0f;
        out.m_flFrameAvg = TicksToMs(w.m_nSumFrame) / (float)w.m_nFrames;
        out.m_flFrameMax = TicksToMs(w.m_nMaxFrame);
        out.m_flCpuAvg = TicksToMs(w.m_nSumCpu) / (float)w.m_nFrames;
        out.m_flCpuMax = TicksToMs(w.m_nMaxCpu);
        out.m_flWaitAvg = TicksToMs(w.m_nSumWait) / (float)w.m_nFrames;
        out.m_flWaitMax = TicksToMs(w.m_nMaxWait);
        out.m_nGpuSamples = w.m_nGpu;
        if (w.m_nGpu)
        {
            out.m_flGpuAvg = TicksToMs(w.m_nSumGpu) / (float)w.m_nGpu;
            out.m_flGpuMax = TicksToMs(w.m_nMaxGpu);
        }

        // p95: insertion sort of at most kMaxWindowFrames entries, every two
        // seconds - small next to a frame.
        const uint32_t n = w.m_nFrames < (uint32_t)kMaxWindowFrames ? w.m_nFrames : (uint32_t)kMaxWindowFrames;
        for (uint32_t i = 1; i < n; ++i)
        {
            const uint32_t v = s_FrameTicks[i];
            uint32_t j = i;
            while (j > 0 && s_FrameTicks[j - 1] > v)
            {
                s_FrameTicks[j] = s_FrameTicks[j - 1];
                --j;
            }
            s_FrameTicks[j] = v;
        }
        uint32_t nIdx = (n * 95 + 99) / 100;
        nIdx = nIdx ? nIdx - 1 : 0;
        out.m_flFrameP95 = TicksToMs(s_FrameTicks[nIdx]);

        const uint32_t nPresents = w.m_nPresents ? w.m_nPresents : 1;
        out.m_nDraws = (gx2::g_Stats.m_nDraws - w.m_nDraws0) / nPresents;
        out.m_nPrims = (gx2::g_Stats.m_nPrims - w.m_nPrims0) / nPresents;
        out.m_nShaderSets = (gx2::g_Stats.m_nShaderSets - w.m_Stats0.m_nShaderSets) / nPresents;
        out.m_nSnapApplies = (gx2::g_Stats.m_nSnapApplies - w.m_Stats0.m_nSnapApplies) / nPresents;
        out.m_nStateRegs = (gx2::g_Stats.m_nStateRegs - w.m_Stats0.m_nStateRegs) / nPresents;
        out.m_nUniformUploads = (gx2::g_Stats.m_nUniformUploads - w.m_Stats0.m_nUniformUploads) / nPresents;
        out.m_nTexBinds = (gx2::g_Stats.m_nTexBinds - w.m_Stats0.m_nTexBinds) / nPresents;
        out.m_nAttribSets = (gx2::g_Stats.m_nAttribSets - w.m_Stats0.m_nAttribSets) / nPresents;
        out.m_nGuardWaits = s_nGuardWaits - w.m_nGuard0;
        out.m_nDeferredFrees = s_nDeferredFrees - w.m_nDeferred0;
        out.m_nPipe = s_bThisFramePipelined ? 1 : 0;
        out.m_nGpuClockHz = s_nGpuClock;
        out.m_nMainFrames = w.m_nMainFrames;
        if (w.m_nMainFrames)
        {
            out.m_flMainAvg = TicksToMs(w.m_nSumMain) / (float)w.m_nMainFrames;
            out.m_flMainWaitAvg = TicksToMs(w.m_nSumMainWait) / (float)w.m_nMainFrames;
        }
        out.m_nRenderJobs = w.m_nRenderJobs;
        if (w.m_nRenderJobs)
        {
            out.m_flRenderBusyAvg = TicksToMs(w.m_nSumRenderBusy) / (float)w.m_nRenderJobs;
        }
        if (w.m_bClock0 && w.m_tCpu1 > w.m_tCpu0 + s_nTicksPerSecond / 2 && w.m_nGpu1 > w.m_nGpu0)
        {
            out.m_nGpuClockMeasHz = (uint32_t)((double)(w.m_nGpu1 - w.m_nGpu0) * (double)s_nTicksPerSecond /
                                               (double)(w.m_tCpu1 - w.m_tCpu0));
            // The measured rate is the counter against OSTime over the
            // window (each end is off by the GPU's start-of-frame delay, a
            // few percent at most over >0.5 s). Trust it over the stated
            // rate when they disagree by more than 10%.
            const double flStated = (double)s_nGpuClock;
            const double flMeas = (double)out.m_nGpuClockMeasHz;
            const bool bDisagree = flStated <= 0.0 || flMeas > flStated * 1.1 || flMeas < flStated * 0.9;
            const uint32_t nWant = bDisagree ? out.m_nGpuClockMeasHz : s_nGpuClock;
            if (bDisagree && nWant != 0)
            {
                static uint32_t s_nLogged = 0;
                if (s_nLogged++ < 4)
                {
                    WHBLogPrintf("HL2U: perf: GPU counter rate: stated %u Hz, measured %u Hz - using measured",
                                 s_nGpuClock, out.m_nGpuClockMeasHz);
                }
                s_nGpuClockUse = nWant;
            }
        }

        ResetWindow(tNow);
        return true;
    }

    void perfGetRecent(float* pflCpu, float* pflWait, float* pflGpu, bool* pbGpuValid)
    {
        FrameLock_t lock;
        const Recent_t& r = s_Recent;
        *pflCpu = (r.m_nFrames && s_nTicksPerSecond) ? TicksToMs(r.m_nSumCpu) / (float)r.m_nFrames : 0.0f;
        *pflWait = (r.m_nFrames && s_nTicksPerSecond) ? TicksToMs(r.m_nSumWait) / (float)r.m_nFrames : 0.0f;
        *pbGpuValid = r.m_nGpu != 0 && s_nTicksPerSecond != 0;
        *pflGpu = *pbGpuValid ? TicksToMs(r.m_nSumGpu) / (float)r.m_nGpu : 0.0f;
        memset(&s_Recent, 0, sizeof(s_Recent));
    }

    void perfMainFrame(uint64_t nWaitTicks)
    {
        FrameLock_t lock;
        const OSTime tNow = OSGetSystemTime();
        const OSTime tPrev = s_tLastMainFrame;
        s_tLastMainFrame = tNow;
        if (!s_nTicksPerSecond || tPrev == 0)
        {
            return;
        }
        const uint64_t nFrame = (uint64_t)(tNow - tPrev);
        // Same rule as the Present window: in a map, no load-length frames.
        if (!s_bInGame || nFrame >= (uint64_t)s_nTicksPerSecond)
        {
            return;
        }
        ++s_Window.m_nMainFrames;
        s_Window.m_nSumMain += nFrame;
        s_Window.m_nSumMainWait += nWaitTicks;
    }

    void perfRenderJob(uint64_t nBusyTicks)
    {
        FrameLock_t lock;
        if (!s_bInGame || !s_nTicksPerSecond || nBusyTicks >= (uint64_t)s_nTicksPerSecond)
        {
            return;
        }
        ++s_Window.m_nRenderJobs;
        s_Window.m_nSumRenderBusy += nBusyTicks;
    }
}

//============================================================================
// gx2:: - the backend's side.
//============================================================================
namespace gx2
{

    void PipeGuardWrite(uint32_t nUseSerial)
    {
        if (!s_bPipeActive || nUseSerial == 0 || nUseSerial != s_nSerial - 1)
        {
            return;
        }
        const OSTime ts = s_FrameTimestamp[nUseSerial & 3];
        if (ts != 0 && GX2GetRetiredTimeStamp() < ts)
        {
            HL2U_FCRUMB('G', 'W', 'T', 's', nUseSerial);
            GX2WaitTimeStamp(ts);
            ++s_nGuardWaits;
        }
    }

    void PipeFreeWith(void (*pfnFree)(void*), void* p)
    {
        if (!p)
        {
            return;
        }
        if (!s_bPipeActive)
        {
            pfnFree(p);
            return;
        }
        FrameLock_t lock;
        // No Present for a while (a level is loading or shutting down): the
        // queue would otherwise hold a whole level's textures until the next
        // frame. Drain the GPU once and go back to freeing at once - until
        // the next pipelined Present, exactly as with hl2u_gpu_pipeline 0.
        if (OSTicksToMilliseconds(OSGetSystemTime() - s_tLastPresent) > 100)
        {
            DrainAll();
            pfnFree(p);
            return;
        }
        if (!s_pDeferred)
        {
            s_pDeferred = static_cast<DeferredFree_t*>(malloc(sizeof(DeferredFree_t) * kMaxDeferred));
        }
        if (!s_pDeferred || s_nDeferred >= kMaxDeferred)
        {
            DrainAll();
            pfnFree(p);
            return;
        }
        DeferredFree_t& e = s_pDeferred[s_nDeferred++];
        e.m_pfnFree = pfnFree;
        e.m_p = p;
        e.m_nSerial = s_nSerial;
        ++s_nDeferredFrees;
    }

    void PipeFree(void* p)
    {
        PipeFreeWith(&FreeWithLibc, p);
    }

    void FramePresentEnter()
    {
        s_tEnter = OSGetSystemTime();
        HL2U_FCRUMB('P', 'r', 's', 'E', s_nSerial);
        if (!s_nTicksPerSecond)
        {
            s_nTicksPerSecond = OSTimerClockSpeed;
        }
        s_bPerfOn = ReadConVar(PerfLogRef(), "hl2u_perflog", 1, s_nPerfLogRetry) != 0;
        s_bThisFramePipelined = ReadConVar(PipelineRef(), "hl2u_gpu_pipeline", 0, s_nPipelineRetry) == 1;
        s_nEntryWait = 0;

        if (s_bThisFramePipelined)
        {
            // WHBGfxBeginRender's flip wait, moved from after this frame's
            // swap to before this frame's copies to the scan buffers: the
            // previous swap must have flipped before GX2 copies into the
            // buffer it will show next. Same loop, same 10-vsync limit.
            uint32_t nSwap = 0, nFlip = 0, nWaits = 0;
            OSTime tFlip = 0, tVsync = 0;
            for (;;)
            {
                GX2GetSwapStatus(&nSwap, &nFlip, &tFlip, &tVsync);
                if (nFlip >= nSwap)
                {
                    break;
                }
                if (nWaits >= 10)
                {
                    static uint32_t s_nTimeouts = 0;
                    if (s_nTimeouts++ < 8)
                    {
                        WHBLogPrintf("HL2U: pipeline: wait for flip timed out (swap %u flip %u)",
                                     nSwap, nFlip);
                    }
                    break;
                }
                ++nWaits;
                HL2U_FCRUMB('F', 'l', 'p', 'W', nSwap - nFlip);
                GX2WaitForVsync();
            }
            s_nEntryWait = OSGetSystemTime() - s_tEnter;
        }
    }

    bool FramePipelined()
    {
        return s_bThisFramePipelined;
    }

    void FrameBeforeSwap()
    {
        if (s_bPerfOn && s_pGpuMem)
        {
            GpuSlot_t& slot = s_GpuSlots[s_nSerial % kGpuRing];
            if (slot.m_nSerial == s_nSerial && slot.m_bTop)
            {
                IssueSample(s_nSerial % kGpuRing, false);
                slot.m_bBottom = true;
            }
        }
        s_tSwapStart = OSGetSystemTime();
    }

    void PipeFinishRender()
    {
        // WHBGfxFinishRender is GX2SwapScanBuffers, GX2Flush, GX2DrawDone,
        // GX2SetTVEnable(TRUE), GX2SetDRCEnable(TRUE). The DrawDone - the CPU
        // waiting for this whole frame - becomes a wait for the PREVIOUS
        // frame's last submitted timestamp, so at most this one frame is on
        // the GPU when Present returns.
        HL2U_FCRUMB('S', 'w', 'a', 'p', s_nSerial);
        GX2SwapScanBuffers();
        GX2Flush();
        s_FrameTimestamp[s_nSerial & 3] = GX2GetLastSubmittedTimeStamp();
        const OSTime tsPrev = s_FrameTimestamp[(s_nSerial - 1) & 3];
        if (tsPrev != 0 && GX2GetRetiredTimeStamp() < tsPrev)
        {
            HL2U_FCRUMB('P', 'W', 'T', 's', s_nSerial);
            GX2WaitTimeStamp(tsPrev);
        }
        HL2U_FCRUMB('P', 'F', 'i', 'n', s_nSerial);
        GX2SetTVEnable(TRUE);
        GX2SetDRCEnable(TRUE);
    }

    void PipeBeginRender()
    {
        // WHBGfxBeginRender's flip wait ran at FramePresentEnter; what is
        // left of it is restoring WHB's TV context state.
        GX2SetContextState(WHBGfxGetTVContextState());
        StateShadowInvalidate();    // HL2U (perf): gx2_stateshadow.h
        HL2U_FCRUMB('P', 'B', 'e', 'g', s_nSerial);
    }

    void FrameBegin()
    {
        HL2U_FCRUMB('F', 'B', 'g', '0', s_nSerial);
        // HL2U (perf): hl2u_state_filter, once per frame (gx2_stateshadow.h).
        StateShadowSetEnabled(ReadConVar(StateFilterRef(), "hl2u_state_filter", 1,
                                         s_nStateFilterRetry) != 0);
        // HL2U (perf): hl2u_dynmesh_fill_once (gx2_mesh.cpp Lock).
        gx2::g_bHL2UDynFillOnce = ReadConVar(DynFillOnceRef(), "hl2u_dynmesh_fill_once", 1,
                                             s_nDynFillOnceRetry) != 0;

        FrameLock_t lock;
        const OSTime tNow = OSGetSystemTime();
        if (!s_nTicksPerSecond)
        {
            s_nTicksPerSecond = OSTimerClockSpeed;
        }

        // Close the frame for the pipeline: everything up to the previous
        // frame has retired now (mode 1), or everything has (mode 0:
        // GX2DrawDone inside WHBGfxFinishRender).
        if (s_bThisFramePipelined)
        {
            s_bPipeActive = true;
            FreeRetired(s_nSerial - 1);
        }
        else
        {
            s_FrameTimestamp[s_nSerial & 3] = 0;
            s_bPipeActive = false;
            DrainDeferred();
        }

        // Frame times.
        const bool bHaveFrame = s_tFrameStart != 0;
        const uint64_t nFrame = bHaveFrame ? (uint64_t)(tNow - s_tFrameStart) : 0;
        const uint64_t nCpu = bHaveFrame ? (uint64_t)(s_tEnter - s_tFrameStart) : 0;
        const uint64_t nWait = (uint64_t)(tNow - s_tSwapStart) + s_nEntryWait;
        GpuSlot_t& cur = s_GpuSlots[s_nSerial % kGpuRing];
        const bool bCurSlot = cur.m_nSerial == s_nSerial;
        if (bCurSlot)
        {
            cur.m_bCounted = false;
            cur.m_bSpike = false;
        }
        const bool bInGame = s_bInGame && (uint32_t)(s_nSerial - s_nInGameSerial) <= 1;
        if (bHaveFrame && bInGame && nFrame < (uint64_t)s_nTicksPerSecond)
        {
            Window_t& w = s_Window;
            if (w.m_nFrames < (uint32_t)kMaxWindowFrames)
            {
                s_FrameTicks[w.m_nFrames] = (uint32_t)nFrame;
            }
            ++w.m_nFrames;
            w.m_nSumFrame += nFrame;
            w.m_nSumCpu += nCpu;
            w.m_nSumWait += nWait;
            if (nFrame > w.m_nMaxFrame) w.m_nMaxFrame = nFrame;
            if (nCpu > w.m_nMaxCpu) w.m_nMaxCpu = nCpu;
            if (nWait > w.m_nMaxWait) w.m_nMaxWait = nWait;
            if (bCurSlot)
            {
                cur.m_bCounted = true;
            }

            // Spike: over 50 ms, at most one line a second. Printed when the
            // frame's GPU time is read back (kGpuLag frames on), or now if
            // no GPU sample was taken for it.
            if (s_bPerfOn && OSTicksToMilliseconds(nFrame) > 50 &&
                (s_tLastSpike == 0 || OSTicksToMilliseconds(tNow - s_tLastSpike) >= 1000))
            {
                s_tLastSpike = tNow;
                GpuSlot_t spike;
                memset(&spike, 0, sizeof(spike));
                spike.m_nSerial = s_nSerial;
                spike.m_nFrame = nFrame;
                spike.m_nCpu = nCpu;
                spike.m_nWait = nWait;
                if (bCurSlot && cur.m_bBottom)
                {
                    cur.m_bSpike = true;
                    cur.m_nFrame = nFrame;
                    cur.m_nCpu = nCpu;
                    cur.m_nWait = nWait;
                }
                else
                {
                    PrintSpike(spike, false, 0);
                }
            }
        }
        if (bHaveFrame)
        {
            ++s_Recent.m_nFrames;
            s_Recent.m_nSumCpu += nCpu;
            s_Recent.m_nSumWait += nWait;
        }
        ++s_Window.m_nPresents;

        // GPU times of an older, certainly retired frame.
        if (s_nSerial > kGpuLag)
        {
            ResolveGpuFrame(s_nSerial - kGpuLag);
        }

        // The next frame.
        ++s_nSerial;
        if (s_nSerial == 0)
        {
            s_nSerial = 1;
        }
        s_tLastPresent = tNow;

        if (s_bPerfOn)
        {
            if (!s_bGpuMemTried)
            {
                s_bGpuMemTried = true;
                s_pGpuMem = static_cast<uint8_t*>(memalign(64, kGpuRing * 2 * 64));
                if (s_pGpuMem)
                {
                    memset(s_pGpuMem, 0xFF, kGpuRing * 2 * 64);
                    DCFlushRange(s_pGpuMem, kGpuRing * 2 * 64);
                }
                s_nGpuClock = GX2GetGPUSystemClock();
                s_nGpuClockUse = s_nGpuClock;
                WHBLogPrintf("HL2U: perf: frame timing on (hl2u_perflog); GX2GetGPUSystemClock() = %u Hz, "
                             "OS timer %u Hz", s_nGpuClock, s_nTicksPerSecond);
            }
            const int nSlot = s_nSerial % kGpuRing;
            GpuSlot_t& slot = s_GpuSlots[nSlot];
            // A slot still holding an unread frame (only if frames were
            // skipped) is simply dropped.
            memset(&slot, 0, sizeof(slot));
            if (s_pGpuMem)
            {
                slot.m_nSerial = s_nSerial;
                slot.m_tCpuStart = tNow;
                IssueSample(nSlot, true);
                slot.m_bTop = true;
            }
        }
        else
        {
            GpuSlot_t& slot = s_GpuSlots[s_nSerial % kGpuRing];
            memset(&slot, 0, sizeof(slot));
        }

        s_tFrameStart = OSGetSystemTime();
    }
}
