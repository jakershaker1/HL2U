//=============================================================================
// gx2_thread.cpp - see gx2_thread.h.
//=============================================================================

#include "gx2_thread.h"

#include "tier1/convar.h"

#include <coreinit/cache.h>
#include <coreinit/debug.h>
#include <coreinit/mutex.h>
#include <coreinit/time.h>
#include <gx2/mem.h>
#include <whb/log.h>
#include <stdio.h>
#include <string.h>

// platform/wiiu/platform_wiiu.cpp: moves the calling thread to a core (sets
// its affinity, then yields/sleeps until the scheduler has moved it).
namespace wiiu { bool moveCurrentThreadToCore(uint32_t nCore); }
extern "C" void HL2U_LogFlush(void);

namespace gx2
{
    OSThread* volatile g_pGX2Owner = NULL;
    uint32_t g_nGX2Core = 0;
    bool g_bGX2OwnerChecks = false;
    volatile bool g_bGX2AccessDisallowed = false;
    OSThread* g_pGX2MainThread = NULL;
    volatile uint32_t g_nDeferredInvalidates = 0;
}

namespace
{
    const uint32_t kMaxLogged = 16;
    volatile uint32_t s_nViolations = 0;
    uint32_t s_nReported = 0;           // count at the last summary line
    OSTime s_tLastSummary = 0;
    uint32_t s_nTransitions = 0;
    const uint32_t kMaxTransitionsLogged = 12;

    // CShaderAPIDx8's g_ShaderMutex. A Cafe OS mutex: recursive for its
    // owner, and it blocks rather than spins (no same-core priority
    // livelock). Locked whether or not EnableShaderShaderMutex is on - only
    // CMaterialSystem::Lock/Unlock take it, and a flag flipped between the
    // two would otherwise unbalance it.
    OSMutex s_ShaderMutex;
    bool s_bShaderMutexInit = false;
    volatile int s_nShaderMutexDepth = 0;
    bool s_bUseShaderMutex = false;

    void EnsureShaderMutex()
    {
        if (!s_bShaderMutexInit)
        {
            OSInitMutexEx(&s_ShaderMutex, "hl2u_shadermutex");
            s_bShaderMutexInit = true;
        }
    }

    //------------------------------------------------------------------------
    // The main thread's core (gx2_thread.h, hl2u_qms_main_core).
    //------------------------------------------------------------------------
    uint32_t s_nMainCore = 1;           // where the main thread was last put
    uint32_t s_nMainMoves = 0;
    uint32_t s_nMainMoveFailures = 0;
    uint32_t s_nMainTickBackoff = 0;    // frames to skip MainCoreTick after a failed move
    uint32_t s_nMainCoreLogged = 0;

    ConVarRef& MainCoreRef()
    {
        static ConVarRef s_Ref("hl2u_qms_main_core", true);
        return s_Ref;
    }
    uint32_t s_nMainCoreRetry = 0;

    // The core the main thread should run on while it does not own the
    // device; GX2's core until the engine's ConVar exists.
    uint32_t DesiredMainCore()
    {
        ConVarRef& ref = MainCoreRef();
        if (!ref.IsValid())
        {
            if ((s_nMainCoreRetry++ & 63) != 0)
            {
                return gx2::g_nGX2Core;
            }
            ref.Init("hl2u_qms_main_core", true);
            if (!ref.IsValid())
            {
                return gx2::g_nGX2Core;
            }
        }
        const int n = ref.GetInt();
        return (n >= 0 && n <= 2) ? (uint32_t)n : gx2::g_nGX2Core;
    }

    bool MoveMain(uint32_t nCore, const char* pszWhy)
    {
        const uint32_t nFrom = OSGetCoreId();
        // HL2U: the first moves are announced and flushed before they happen,
        // so a hang inside one shows where it stopped (SD log and UDP).
        if (s_nMainCoreLogged < 4)
        {
            WHBLogPrintf("HL2U: gx2 owner: main thread moving core %u -> %u (%s) ...",
                         (unsigned)nFrom, (unsigned)nCore, pszWhy);
            HL2U_LogFlush();
        }
        const OSTime tStart = OSGetSystemTime();
        const bool bOk = wiiu::moveCurrentThreadToCore(nCore);
        const uint32_t nNow = OSGetCoreId();
        s_nMainCore = nNow;
        ++s_nMainMoves;
        if (!bOk)
        {
            ++s_nMainMoveFailures;
        }
        if (s_nMainCoreLogged < 24 || !bOk)
        {
            ++s_nMainCoreLogged;
            WHBLogPrintf("HL2U: gx2 owner: main thread core %u -> %u (%s) in %u us%s",
                         (unsigned)nFrom, (unsigned)nNow, pszWhy,
                         (unsigned)OSTicksToMicroseconds(OSGetSystemTime() - tStart),
                         bOk ? "" : " - FAILED to reach the requested core");
            if (s_nMainCoreLogged == 24)
            {
                WHBLogPrintf("HL2U: gx2 owner: further main-thread core moves are only counted "
                             "(perf line 'core')");
            }
        }
        return bOk;
    }

    //------------------------------------------------------------------------
    // Deferred GPU invalidations (gx2_thread.h).
    //------------------------------------------------------------------------
    struct DeferredInv_t
    {
        uint32_t m_nMode;
        uintptr_t m_nBegin;
        uint32_t m_nBytes;
    };
    const uint32_t kMaxDeferredInv = 512;
    DeferredInv_t s_aDeferredInv[kMaxDeferredInv];
    uint32_t s_nDeferredInv = 0;
    // Past kMaxDeferredInv the rest is merged into one range.
    bool s_bInvOverflow = false;
    uint32_t s_nInvOverflowMode = 0;
    uintptr_t s_nInvOverflowBegin = 0, s_nInvOverflowEnd = 0;
    uint32_t s_nDeferredInvTotal = 0;
    OSMutex s_InvMutex;
    bool s_bInvMutexInit = false;
    uint32_t s_nInvLogged = 0;

    void EnsureInvMutex()
    {
        if (!s_bInvMutexInit)
        {
            OSInitMutexEx(&s_InvMutex, "hl2u_definv");
            s_bInvMutexInit = true;
        }
    }

    const char* ThreadName(OSThread* p)
    {
        if (!p)
        {
            return "(none)";
        }
        const char* psz = OSGetThreadName(p);
        return psz ? psz : "?";
    }
}

namespace gx2
{
    void OwnerInit()
    {
        if (g_bGX2OwnerChecks)
        {
            return;
        }
        EnsureShaderMutex();
        g_pGX2Owner = OSGetCurrentThread();
        g_pGX2MainThread = g_pGX2Owner;
        g_nGX2Core = OSGetCoreId();
        s_nMainCore = g_nGX2Core;
        g_bGX2OwnerChecks = true;
        WHBLogPrintf("HL2U: gx2 owner: device owned by thread %p '%s', GX2 core %u; owner checks on",
                     (void*)g_pGX2Owner, ThreadName(g_pGX2Owner), (unsigned)g_nGX2Core);
    }

    void OwnerAcquire()
    {
        OSThread* pSelf = OSGetCurrentThread();
        // The main thread comes back to GX2's core before it owns the device.
        if (pSelf == g_pGX2MainThread && g_bGX2OwnerChecks && OSGetCoreId() != g_nGX2Core)
        {
            MoveMain(g_nGX2Core, "takes the device");
        }
        OSThread* pOld = g_pGX2Owner;
        g_pGX2Owner = pSelf;
        const uint32_t nCore = OSGetCoreId();
        if (s_nTransitions < kMaxTransitionsLogged || (pOld != NULL && pOld != pSelf) ||
            (g_bGX2OwnerChecks && nCore != g_nGX2Core))
        {
            WHBLogPrintf("HL2U: gx2 owner: acquired by thread %p '%s' on core %u%s%s",
                         (void*)pSelf, ThreadName(pSelf), (unsigned)nCore,
                         (pOld != NULL && pOld != pSelf) ? " - while another thread still owned it" : "",
                         (g_bGX2OwnerChecks && nCore != g_nGX2Core) ? " - NOT the GX2 core" : "");
        }
        ++s_nTransitions;
    }

    void OwnerRelease()
    {
        OSThread* pSelf = OSGetCurrentThread();
        OSThread* pOld = g_pGX2Owner;
        // Release from a thread that does not own the device happens in
        // CMaterialSystem::ThreadAcquire when nothing owns it yet; it only
        // matters if someone else does.
        if (s_nTransitions < kMaxTransitionsLogged || (pOld != NULL && pOld != pSelf))
        {
            WHBLogPrintf("HL2U: gx2 owner: released by thread %p '%s'%s", (void*)pSelf,
                         ThreadName(pSelf),
                         (pOld != NULL && pOld != pSelf) ? " - which did not own it" : "");
        }
        if (pOld == pSelf || pOld == NULL)
        {
            g_pGX2Owner = NULL;
        }
        ++s_nTransitions;
        // The main thread has handed the device on (to the MatQueue thread):
        // it may run elsewhere now (hl2u_qms_main_core).
        if (pSelf == g_pGX2MainThread && g_bGX2OwnerChecks && g_pGX2Owner != pSelf)
        {
            const uint32_t nCore = DesiredMainCore();
            if (nCore != OSGetCoreId())
            {
                MoveMain(nCore, "hands the device on");
            }
        }
    }

    void MainCoreTick()
    {
        OSThread* pSelf = OSGetCurrentThread();
        if (pSelf != g_pGX2MainThread || !g_bGX2OwnerChecks || g_pGX2Owner == pSelf)
        {
            return;
        }
        if (s_nMainTickBackoff != 0)
        {
            --s_nMainTickBackoff;
            return;
        }
        const uint32_t nCore = DesiredMainCore();
        if (nCore != OSGetCoreId())
        {
            if (!MoveMain(nCore, "hl2u_qms_main_core"))
            {
                s_nMainTickBackoff = 600;
            }
        }
    }

    uint32_t MainCoreNow()
    {
        return s_nMainCore;
    }

    uint32_t MainCoreMoves()
    {
        return s_nMainMoves;
    }

    void DeferGPUInvalidate(uint32_t nMode, const void* pBegin, uint32_t nBytes)
    {
        // The CPU half now, from whichever core wrote the data.
        DCFlushRange((void*)pBegin, nBytes);
        const uint32_t nGpuMode = nMode & ~(uint32_t)GX2_INVALIDATE_MODE_CPU;
        if (nGpuMode == 0)
        {
            return;
        }
        EnsureInvMutex();
        OSLockMutex(&s_InvMutex);
        if (s_nDeferredInv < kMaxDeferredInv)
        {
            DeferredInv_t& d = s_aDeferredInv[s_nDeferredInv++];
            d.m_nMode = nGpuMode;
            d.m_nBegin = (uintptr_t)pBegin;
            d.m_nBytes = nBytes;
        }
        else
        {
            const uintptr_t nBegin = (uintptr_t)pBegin, nEnd = nBegin + nBytes;
            if (!s_bInvOverflow)
            {
                s_bInvOverflow = true;
                s_nInvOverflowMode = nGpuMode;
                s_nInvOverflowBegin = nBegin;
                s_nInvOverflowEnd = nEnd;
            }
            else
            {
                s_nInvOverflowMode |= nGpuMode;
                if (nBegin < s_nInvOverflowBegin) s_nInvOverflowBegin = nBegin;
                if (nEnd > s_nInvOverflowEnd) s_nInvOverflowEnd = nEnd;
            }
        }
        ++s_nDeferredInvTotal;
        g_nDeferredInvalidates = 1;
        OSUnlockMutex(&s_InvMutex);
        if (s_nInvLogged < 4)
        {
            ++s_nInvLogged;
            WHBLogPrintf("HL2U: gx2 owner: GPU invalidate (mode 0x%x, %u bytes) from core %u deferred "
                         "to the owner's next draw%s", (unsigned)nGpuMode, (unsigned)nBytes,
                         (unsigned)OSGetCoreId(), s_nInvLogged == 4 ? " (only counted from now on)" : "");
        }
    }

    void DrainDeferredInvalidates()
    {
        EnsureInvMutex();
        OSLockMutex(&s_InvMutex);
        for (uint32_t i = 0; i < s_nDeferredInv; ++i)
        {
            const DeferredInv_t& d = s_aDeferredInv[i];
            GX2Invalidate((GX2InvalidateMode)d.m_nMode, (void*)d.m_nBegin, d.m_nBytes);
        }
        if (s_bInvOverflow)
        {
            GX2Invalidate((GX2InvalidateMode)s_nInvOverflowMode, (void*)s_nInvOverflowBegin,
                          (uint32_t)(s_nInvOverflowEnd - s_nInvOverflowBegin));
            WHBLogPrintf("HL2U: gx2 owner: more than %u deferred GPU invalidates in one frame; the "
                         "rest went as one range of %u KiB", (unsigned)kMaxDeferredInv,
                         (unsigned)((s_nInvOverflowEnd - s_nInvOverflowBegin) >> 10));
            s_bInvOverflow = false;
        }
        s_nDeferredInv = 0;
        g_nDeferredInvalidates = 0;
        OSUnlockMutex(&s_InvMutex);
    }

    uint32_t DeferredInvalidateCount()
    {
        return s_nDeferredInvTotal;
    }

    void OwnerViolation(const char* pszWhere, void* pCaller)
    {
        const uint32_t n = __sync_add_and_fetch(&s_nViolations, 1);
        if (n <= kMaxLogged)
        {
            char szSym[96];
            szSym[0] = '\0';
            OSGetSymbolName((uint32_t)(uintptr_t)pCaller, szSym, sizeof(szSym));
            OSThread* pSelf = OSGetCurrentThread();
            OSThread* pOwner = g_pGX2Owner;
            WHBLogPrintf("HL2U: gx2 owner: VIOLATION %u at %s: thread %p '%s' core %u, owner %p '%s', "
                         "GX2 core %u%s; called from 0x%08x %s",
                         (unsigned)n, pszWhere, (void*)pSelf, ThreadName(pSelf),
                         (unsigned)OSGetCoreId(), (void*)pOwner, ThreadName(pOwner),
                         (unsigned)g_nGX2Core, g_bGX2AccessDisallowed ? ", access disallowed" : "",
                         (unsigned)(uintptr_t)pCaller, szSym);
            if (n == kMaxLogged)
            {
                WHBLogPrintf("HL2U: gx2 owner: further violations are only counted");
            }
            return;
        }
        // A summary at most once a second, from whichever thread trips it.
        const OSTime tNow = OSGetSystemTime();
        if (OSTicksToMilliseconds(tNow - s_tLastSummary) >= 1000 && n != s_nReported)
        {
            s_tLastSummary = tNow;
            s_nReported = n;
            WHBLogPrintf("HL2U: gx2 owner: %u violations so far (latest at %s)", (unsigned)n, pszWhere);
        }
    }

    uint32_t OwnerViolationCount()
    {
        return s_nViolations;
    }

    void ShaderMutexEnable(bool bEnable)
    {
        EnsureShaderMutex();
        // CShaderAPIDx8::EnableShaderShaderMutex asserts nobody holds it.
        if (s_nShaderMutexDepth != 0)
        {
            WHBLogPrintf("HL2U: gx2 owner: EnableShaderShaderMutex(%d) while the shader mutex is held "
                         "(depth %d)", bEnable ? 1 : 0, (int)s_nShaderMutexDepth);
        }
        s_bUseShaderMutex = bEnable;
    }

    void ShaderMutexLock()
    {
        EnsureShaderMutex();
        OSLockMutex(&s_ShaderMutex);
        ++s_nShaderMutexDepth;
    }

    void ShaderMutexUnlock()
    {
        --s_nShaderMutexDepth;
        OSUnlockMutex(&s_ShaderMutex);
    }
}
