//=============================================================================
// gx2_thread.cpp - see gx2_thread.h.
//=============================================================================

#include "gx2_thread.h"

#include <coreinit/debug.h>
#include <coreinit/mutex.h>
#include <coreinit/time.h>
#include <whb/log.h>
#include <stdio.h>
#include <string.h>

namespace gx2
{
    OSThread* volatile g_pGX2Owner = NULL;
    uint32_t g_nGX2Core = 0;
    bool g_bGX2OwnerChecks = false;
    volatile bool g_bGX2AccessDisallowed = false;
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
        g_nGX2Core = OSGetCoreId();
        g_bGX2OwnerChecks = true;
        WHBLogPrintf("HL2U: gx2 owner: device owned by thread %p '%s', GX2 core %u; owner checks on",
                     (void*)g_pGX2Owner, ThreadName(g_pGX2Owner), (unsigned)g_nGX2Core);
    }

    void OwnerAcquire()
    {
        OSThread* pSelf = OSGetCurrentThread();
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
