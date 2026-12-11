//=============================================================================
// gx2_thread.h - which thread may talk to GX2 (docs/RENDERER.md, "Queued
// material system").
//
// GX2 is bound to the core that called GX2Init: WHBGfxInit, on the main
// thread, core 1 (platform/wiiu/platform_wiiu.cpp). In mat_queue_mode 0 the
// main thread makes every backend call. In mat_queue_mode 2 the material
// system hands the device back and forth between the main thread and the
// MatQueue thread with IShaderAPI::ReleaseThreadOwnership /
// AcquireThreadOwnership (cmaterialsystem.cpp: the EndFrame mode switch,
// ThreadRelease / ThreadAcquire, Lock / Unlock), as CShaderAPIDx8 does
// (SetCurrentThreadAsOwner / RemoveThreadOwner).
//
// This file records that owner and checks it, cheaply, at the backend's
// central GX2 entry points (draw submit and state commit, clears, render
// target binds, texture create / upload / lock / delete, Present): the
// calling thread must be the owner and must be running on GX2's core. A
// violation is logged (the first kMaxLogged with the caller's address and
// its symbol, then a count once a second at most) and never stops the game.
// In mat_queue_mode 0 none can fire: the main thread owns the device from
// SetMode on, and nothing releases it.
//=============================================================================

#pragma once

#include <coreinit/core.h>
#include <coreinit/thread.h>
#include <stdint.h>

namespace gx2
{
    // The device's owner, or NULL between a release and the next acquire.
    extern OSThread* volatile g_pGX2Owner;
    // The core GX2 was initialised on; checks are off until it is known.
    extern uint32_t g_nGX2Core;
    extern bool g_bGX2OwnerChecks;
    // IShaderAPI::SetDisallowAccess (only MAT_QUEUE_MODE_PROFILE sets it).
    extern volatile bool g_bGX2AccessDisallowed;

    // First call (CWiiUShaderAPI::EnsureManagers, from SetMode on the main
    // thread): the calling thread owns the device and its core is GX2's.
    void OwnerInit();

    // IShaderAPI::AcquireThreadOwnership / ReleaseThreadOwnership.
    void OwnerAcquire();
    void OwnerRelease();

    // The slow half of GX2_CHECK_OWNER.
    void OwnerViolation(const char* pszWhere, void* pCaller);

    // How many checks failed so far.
    uint32_t OwnerViolationCount();

    // The thread that ran OwnerInit (the main thread).
    extern OSThread* g_pGX2MainThread;
    // core2main (docs/RENDERER.md 16): GX2 calls made off GX2's core are
    // forwarded to the GX2 servant on it, so the owner may run elsewhere.
    extern bool g_bGX2Forwarding;

    //------------------------------------------------------------------------
    // GPU cache invalidations deferred from a core that is not GX2's.
    //
    // FlushCPUWrites (gx2_cpuflush.h) is GX2Invalidate: a DCFlushRange and a
    // SURFACE_SYNC packet. With the main thread on another core (core2main), a static
    // mesh it creates or locks while recording a queued frame (studio model
    // and overlay meshes, CMatQueuedRenderContext::CreateStaticMesh goes to
    // the hardware context) would write that packet from the wrong core. So
    // off GX2's core the flush is done at once and the packet is queued here;
    // the owner issues it, the same call with the same range, at its next
    // draw (CGX2Mesh::RenderPass) or Present - before any draw of the frame
    // the main thread recorded the write in.
    //------------------------------------------------------------------------
    extern volatile uint32_t g_nDeferredInvalidates;
    void DeferGPUInvalidate(uint32_t nMode, const void* pBegin, uint32_t nBytes);
    void DrainDeferredInvalidates();
    inline void DrainDeferredInvalidatesIfAny()
    {
        if (g_nDeferredInvalidates != 0)
        {
            DrainDeferredInvalidates();
        }
    }
    uint32_t DeferredInvalidateCount();    // total queued so far (perf line)

    // The shader mutex (IShaderAPI::ShaderLock / ShaderUnlock /
    // EnableShaderShaderMutex), as CShaderAPIDx8 has it.
    void ShaderMutexEnable(bool bEnable);
    void ShaderMutexLock();
    void ShaderMutexUnlock();
}

// The check itself: two loads and a compare in the common case. A macro so
// __builtin_return_address(0) is the backend method's caller.
#define GX2_CHECK_OWNER(pszWhere)                                                        \
    do                                                                                   \
    {                                                                                    \
        if (gx2::g_bGX2OwnerChecks &&                                                    \
            (OSGetCurrentThread() != gx2::g_pGX2Owner ||                                 \
             (OSGetCoreId() != gx2::g_nGX2Core && !gx2::g_bGX2Forwarding) ||              \
             gx2::g_bGX2AccessDisallowed))                                               \
        {                                                                                \
            gx2::OwnerViolation((pszWhere), __builtin_return_address(0));                \
        }                                                                                \
    } while (0)
