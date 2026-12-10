//=============================================================================
// gx2_gpudebug.cpp - see gx2_gpudebug.h.
//=============================================================================

#include "gx2_gpudebug.h"

#if HL2U_GPU_DEBUG

#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <gx2/event.h>
#include <gx2/state.h>
#include <whb/log.h>

#include <string.h>

#include "tier0/icommandline.h"

namespace gx2
{
    namespace
    {
        bool IsPerDrawCheckEnabled()
        {
            static int s_nEnabled = -1;
            if (s_nEnabled < 0)
            {
                const bool bForce = CommandLine()->FindParm("-hl2u_gputest") != 0;
                const bool bOff = CommandLine()->FindParm("-hl2u_nogputest") != 0;
                s_nEnabled = (!bOff && (bForce || HL2U_GPU_SELFTEST_DEFAULT)) ? 1 : 0;
            }
            return s_nEnabled != 0;
        }

        // Frames (Presents) whose every draw is checked, and frames that get a
        // line each even when all is well.
        const uint32_t kDrawCheckFrames = 90;
        const uint32_t kVerboseFrames = 12;
        // A draw the GPU has not retired after this long is a hang: the
        // largest startup draw retires in well under a millisecond.
        const uint32_t kDrawTimeoutMs = 200;
        // DrawDone failures logged over the whole run.
        const uint32_t kMaxDrawDoneFailures = 8;

        struct DrawRecord_t
        {
            uint32_t m_nFrame;
            uint32_t m_nDraw;
            const char* m_pszWhat;
            uint32_t m_nPrimMode;
            uint32_t m_nCount;
            uint32_t m_nProgramHash;
            int m_nStaticIndex;
            int m_nSnapshot;
            char m_szMaterial[40];
        };

        const int kHistory = 8;
        DrawRecord_t s_History[kHistory];
        int s_nHistoryNext = 0;
        int s_nHistoryCount = 0;

        uint32_t s_nFrame = 0;          // Presents so far
        uint32_t s_nDrawsThisFrame = 0;
        uint32_t s_nDrawsTotal = 0;
        bool s_bStuck = false;
        uint32_t s_nDrawDoneFailures = 0;

        char s_szMaterial[40] = "(none)";
        uint32_t s_nProgramHash = 0;
        int s_nStaticIndex = -1;
        int s_nSnapshot = -1;

        void LogRecord(const char* pszTag, const DrawRecord_t& r)
        {
            WHBLogPrintf("HL2U: gpu: %s f%u d%u %s prim=0x%x n=%u mat=%s prog=%08x/%d snap=%d",
                         pszTag, r.m_nFrame, r.m_nDraw, r.m_pszWhat, r.m_nPrimMode,
                         r.m_nCount, r.m_szMaterial, r.m_nProgramHash, r.m_nStaticIndex,
                         r.m_nSnapshot);
        }

        // Waits up to nTimeoutMs for the GPU to retire everything submitted.
        bool WaitRetired(uint32_t nTimeoutMs, OSTime* pSubmitted, OSTime* pRetired)
        {
            GX2Flush();
            const OSTime submitted = GX2GetLastSubmittedTimeStamp();
            const OSTime deadline = OSGetSystemTime() + OSMillisecondsToTicks(nTimeoutMs);
            OSTime retired = GX2GetRetiredTimeStamp();
            while (retired < submitted && OSGetSystemTime() < deadline)
            {
                OSSleepTicks(OSMicrosecondsToTicks(50));
                retired = GX2GetRetiredTimeStamp();
            }
            *pSubmitted = submitted;
            *pRetired = retired;
            return retired >= submitted;
        }
    }

    bool GpuWaitRetired(uint32_t nTimeoutMs)
    {
        OSTime submitted, retired;
        return WaitRetired(nTimeoutMs, &submitted, &retired);
    }

    void GpuDebugSetContext(const char* pszMaterial, uint32_t nProgramHash,
                            int nStaticIndex, int nSnapshot)
    {
        if (!IsPerDrawCheckEnabled() || s_nFrame >= kDrawCheckFrames || s_bStuck)
        {
            return;
        }
        strncpy(s_szMaterial, pszMaterial ? pszMaterial : "(none)", sizeof(s_szMaterial) - 1);
        s_szMaterial[sizeof(s_szMaterial) - 1] = '\0';
        s_nProgramHash = nProgramHash;
        s_nStaticIndex = nStaticIndex;
        s_nSnapshot = nSnapshot;
    }

    void GpuDebugAfterDraw(const char* pszWhat, uint32_t nPrimMode, uint32_t nCount)
    {
        ++s_nDrawsThisFrame;
        ++s_nDrawsTotal;
        if (!IsPerDrawCheckEnabled() || s_nFrame >= kDrawCheckFrames || s_bStuck)
        {
            return;
        }

        DrawRecord_t& r = s_History[s_nHistoryNext];
        r.m_nFrame = s_nFrame;
        r.m_nDraw = s_nDrawsThisFrame;
        r.m_pszWhat = pszWhat;
        r.m_nPrimMode = nPrimMode;
        r.m_nCount = nCount;
        r.m_nProgramHash = s_nProgramHash;
        r.m_nStaticIndex = s_nStaticIndex;
        r.m_nSnapshot = s_nSnapshot;
        memcpy(r.m_szMaterial, s_szMaterial, sizeof(r.m_szMaterial));
        s_nHistoryNext = (s_nHistoryNext + 1) % kHistory;
        if (s_nHistoryCount < kHistory)
        {
            ++s_nHistoryCount;
        }

        // A mesh's context is consumed by its draw: an internal draw after it
        // (clear, blit) must not be reported under the mesh's material.
        strcpy(s_szMaterial, "(internal)");
        s_nProgramHash = 0;
        s_nStaticIndex = -1;
        s_nSnapshot = -1;

        // The first draws of the run say they were issued before the wait:
        // if the CPU stops inside GX2 rather than the GPU stopping, the log
        // shows which call never returned.
        if (s_nFrame < 2 && s_nDrawsThisFrame <= 12)
        {
            WHBLogPrintf("HL2U: gpu: f%u d%u %s n=%u issued, waiting", s_nFrame,
                         s_nDrawsThisFrame, pszWhat, nCount);
        }

        OSTime submitted, retired;
        if (WaitRetired(kDrawTimeoutMs, &submitted, &retired))
        {
            return;
        }

        s_bStuck = true;
        WHBLogPrintf("HL2U: gpu: STUCK - the GPU has not retired frame %u draw %u after %u ms "
                     "(submitted %llu retired %llu). Last draws, oldest first:",
                     s_nFrame, s_nDrawsThisFrame, kDrawTimeoutMs,
                     (unsigned long long)submitted, (unsigned long long)retired);
        const int nFirst = (s_nHistoryNext - s_nHistoryCount + kHistory) % kHistory;
        for (int i = 0; i < s_nHistoryCount; ++i)
        {
            const DrawRecord_t& h = s_History[(nFirst + i) % kHistory];
            LogRecord(i == s_nHistoryCount - 1 ? "HUNG " : "ok   ", h);
        }
    }

    void GpuDebugBeforeSwap()
    {
        if (s_bStuck && s_nDrawDoneFailures < kMaxDrawDoneFailures)
        {
            WHBLogPrintf("HL2U: gpu: f%u entering WHBGfxFinishRender with the GPU stuck",
                         s_nFrame);
        }
    }

    void GpuDebugAfterSwap(bool bPipelined)
    {
        // HL2U: pipelined, the frame just swapped is allowed to be still
        // running - only "done" in the sense of the old DrawDone is checked
        // with hl2u_gpu_pipeline 0.
        const bool bDrawDone = bPipelined ||
            GX2GetRetiredTimeStamp() >= GX2GetLastSubmittedTimeStamp();
        const bool bVerbose = s_nFrame < kVerboseFrames;
        if (bVerbose || (!bDrawDone && s_nDrawDoneFailures < kMaxDrawDoneFailures))
        {
            uint32_t nSwap = 0, nFlip = 0;
            OSTime lastFlip = 0, lastVsync = 0;
            GX2GetSwapStatus(&nSwap, &nFlip, &lastFlip, &lastVsync);
            WHBLogPrintf("HL2U: gpu: f%u %u draws, done=%d submitted=%llu retired=%llu "
                         "swap=%u flip=%u",
                         s_nFrame, s_nDrawsThisFrame, bDrawDone ? 1 : 0,
                         (unsigned long long)GX2GetLastSubmittedTimeStamp(),
                         (unsigned long long)GX2GetRetiredTimeStamp(), nSwap, nFlip);
            if (!bDrawDone)
            {
                ++s_nDrawDoneFailures;
            }
        }
        if (s_nFrame + 1 == kDrawCheckFrames && !s_bStuck)
        {
            WHBLogPrintf("HL2U: gpu: %u frames, %u draws checked, none hung - per-draw "
                         "checks off", kDrawCheckFrames, s_nDrawsTotal);
        }
        ++s_nFrame;
        s_nDrawsThisFrame = 0;
    }
}

#endif  // HL2U_GPU_DEBUG
