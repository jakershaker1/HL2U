//=============================================================================
// gx2_servant_wiiu.cpp - "core2main": the engine on a thread created on
// core 2, GX2 and ProcUI kept on the default core-1 thread (docs/RENDERER.md
// 16).
//
// Hardware facts this is built on (2026-12-11, docs/RENDERER.md 13/16):
//   - The app's default core-1 thread must never change its own affinity:
//     OSSetThreadAffinity(self, CPU2) froze the whole console, 3 times out of 3.
//   - A thread made with OSCreateThread stays on the core it was created on,
//     whatever it later sets its affinity to.
//   - GX2 belongs to the core that called GX2Init (WHBGfxInit, default thread,
//     core 1) and ProcUI must be pumped there.
// So the core a thread runs on is chosen when it is created, and nothing ever
// moves:
//
//   main() (default thread, core 1): WHBProcInit, WHBGfxInit, the logs and the
//   debug kit (wiiu::init), then wiiu::runOnEngineThread creates the ENGINE
//   thread on core 2 (same priority, its own stack) and runs everything main()
//   did after platform init on it. The default thread becomes the SERVANT: it
//   runs a request loop until the engine thread returns.
//
//   Every GX2 call made off core 1 (the engine thread in mat_queue_mode 0 -
//   menus, loads, materials->Lock() sections - or anything else) is forwarded:
//   the link wraps the GX2 functions (gx2_coreguard_wiiu.cpp), and a wrapper
//   called off GX2's core hands its argument registers to HL2U_GX2Forward,
//   which posts them in the one request slot below and waits; the servant runs
//   the real function with those registers (HL2U_CallWithRegs) and hands r3,
//   r4 and f1 back. Calls on core 1 (the servant itself, the MatQueue thread in
//   mat_queue_mode 2) go straight through.
//
//   ProcUI is pumped by forwarding the whole pump (platform_wiiu.cpp,
//   wiiu::runOnServant), and the exit's GX2/ProcUI half runs on the servant
//   the same way.
//
// The request slot. One slot, one request in flight: every forward is
// synchronous (the caller blocks until its call has run), so the order of GX2
// calls is the order the engine made them in, and pointer arguments into the
// caller's stack stay valid. Several producers (in practice only the engine
// thread) are serialised by a mutex. Both sides spin briefly before they
// sleep (s_nProducerSpinUs, s_nServantSpinUs): a burst of calls (a menu or
// loading frame in mode 0) then costs a cache-line round trip between the two
// cores per call, not two thread wake-ups. The sleeping side is woken through
// an OSEvent; a "sleeping" flag, taken back with a compare-and-swap by
// whichever side gets there first, decides whether a signal is owed, so no
// wake-up is lost and no stale signal is left latched.
//=============================================================================

#include <coreinit/cache.h>
#include <coreinit/core.h>
#include <coreinit/debug.h>
#include <coreinit/event.h>
#include <coreinit/mutex.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <malloc.h>
#include <stdint.h>
#include <string.h>

#include "platform_wiiu.h"

extern "C" void HL2U_CallWithRegs(void* pfn, uint32_t* pBlock);

namespace {

// The slot. m_pBlock: r3-r10 (8 words) then f1-f8 (8 doubles at +32): the
// trampoline's save area on the caller's stack, or a runOnServant block.
struct FwdSlot_t {
    volatile uint32_t m_nState;     // kFree / kPosted / kDone
    void* volatile m_pfn;
    uint32_t* volatile m_pBlock;
};
const uint32_t kFree = 0, kPosted = 1, kDone = 2;

FwdSlot_t s_Slot __attribute__((aligned(32)));
volatile uint32_t s_nServantSleeping __attribute__((aligned(32))) = 0;
volatile uint32_t s_nProducerSleeping __attribute__((aligned(32))) = 0;
OSEvent  s_ReqEvent;      // producer -> servant (auto-reset)
OSEvent  s_DoneEvent;     // servant -> producer (auto-reset)
OSMutex  s_ProducerMutex;

volatile bool s_bActive = false;        // the servant loop runs: forward off-core calls
volatile bool s_bQuit = false;          // the engine thread has returned
volatile bool s_bEmergency = false;     // the exit is an emergency one (debug kit)
volatile uint32_t s_nQuitFence = 0;    // a swap target after s_bQuit (EngineThreadEntry)
OSThread* s_pServant = NULL;
OSThread* volatile s_pEngine = NULL;

uint32_t s_nProducerSpinUs = 200;
uint32_t s_nServantSpinUs = 50;

// Statistics (perf line): forwards and the producers' time inside them.
volatile uint32_t s_nForwards = 0;
volatile uint64_t s_nForwardTicks = 0;
volatile uint32_t s_nForwardSleeps = 0;   // producer had to block (no spin hit)

// The engine thread.
int (*s_pfnBody)(int, char**) = NULL;
int s_nArgc = 0;
char** s_ppArgv = NULL;
volatile int s_nBodyResult = 0;
OSThread s_EngineThread __attribute__((aligned(16)));
uint8_t* s_pEngineStack = NULL;
const uint32_t kEngineStackSize = 1024u * 1024u;   // the engine itself runs on its 8 MiB fiber

// Queued (mat_queue_mode 2) frames handed to the MatQueue thread and not yet
// played back.
volatile int32_t s_nQueuedInFlight = 0;

inline void FullSync() {
#if defined(__powerpc__) || defined(__PPC__)
    __asm__ volatile("sync" ::: "memory");
#else
    __sync_synchronize();
#endif
}

inline void ReadSync() {
#if defined(__powerpc__) || defined(__PPC__)
    __asm__ volatile("sync\n\tisync" ::: "memory");
#else
    __sync_synchronize();
#endif
}

// Spin until *p == nWant or nUs have passed; true if it got there.
bool SpinFor(volatile uint32_t* p, uint32_t nWant, uint32_t nUs, volatile bool* pAlso = NULL) {
    if (*p == nWant || (pAlso && *pAlso)) {
        return true;
    }
    if (nUs == 0) {
        return false;
    }
    const OSTime tEnd = OSGetSystemTime() + (OSTime)OSMicrosecondsToTicks(nUs);
    for (;;) {
        for (int i = 0; i < 32; ++i) {
            if (*p == nWant || (pAlso && *pAlso)) {
                return true;
            }
        }
        if (OSGetSystemTime() >= tEnd) {
            return false;
        }
    }
}

void ServantLoop() {
    for (;;) {
        if (s_Slot.m_nState != kPosted) {
            if (!SpinFor(&s_Slot.m_nState, kPosted, s_nServantSpinUs, &s_bQuit)) {
                // Atomic swaps, not stores and syncs: Cemu runs each core
                // on a host thread and its 'sync' does not stop the x86 store
                // buffer from letting a later load pass a store (a lost
                // wake-up, seen as a hang at a disconnect); a reservation
                // pair is a locked operation there and a barrier here.
                __sync_lock_test_and_set(&s_nServantSleeping, 1);
                FullSync();
                if (s_Slot.m_nState == kPosted || s_bQuit) {
                    // Got here without sleeping: take the flag back, unless a
                    // producer already did - then its signal is on the way.
                    if (!__sync_bool_compare_and_swap(&s_nServantSleeping, 1, 0)) {
                        OSWaitEvent(&s_ReqEvent);
                    }
                } else {
                    OSWaitEvent(&s_ReqEvent);
                }
            }
        }
        if (s_Slot.m_nState != kPosted) {
            if (s_bQuit) {
                return;
            }
            continue;
        }
        ReadSync();
        HL2U_CallWithRegs(s_Slot.m_pfn, s_Slot.m_pBlock);
        FullSync();
        // Swap, not store: the store must be visible before the flag is read
        // (Dekker pair with the producer's swap of s_nProducerSleeping; see
        // the comment above).
        __sync_lock_test_and_set(&s_Slot.m_nState, kDone);
        FullSync();
        if (__sync_bool_compare_and_swap(&s_nProducerSleeping, 1, 0)) {
            OSSignalEvent(&s_DoneEvent);
        }
    }
}

int EngineThreadEntry(int, const char**) {
    s_pEngine = OSGetCurrentThread();
    wiiu::setEngineMainThread(s_pEngine);
    HL2U_LogPrintf("HL2U: core2main: engine thread %p running on core %u (affinity 0x%x, priority "
                   "%d); GX2/ProcUI servant %p on core %u\n",
                   (void*)s_pEngine, (unsigned)OSGetCoreId(),
                   (unsigned)OSGetThreadAffinity(s_pEngine), OSGetThreadPriority(s_pEngine),
                   (void*)s_pServant, (unsigned)wiiu::gx2Core());
    s_nBodyResult = s_pfnBody(s_nArgc, s_ppArgv);
    HL2U_LogPrintf("HL2U: core2main: engine thread returned %d\n", s_nBodyResult);
    FullSync();
    s_bQuit = true;
    __sync_lock_test_and_set(&s_nQuitFence, 1);   // orders the store before the flag read (ServantLoop)
    FullSync();
    if (__sync_bool_compare_and_swap(&s_nServantSleeping, 1, 0)) {
        OSSignalEvent(&s_ReqEvent);
    }
    return s_nBodyResult;
}

// Thread-creation core hint (HL2U_SetNextThreadCore).
OSThread* volatile s_pHintThread = NULL;
volatile int s_nHintCore = -1;
uint32_t s_nThreadsLogged = 0;

const uint32_t s_aCoreAttr[3] = {
    OS_THREAD_ATTRIB_AFFINITY_CPU0, OS_THREAD_ATTRIB_AFFINITY_CPU1, OS_THREAD_ATTRIB_AFFINITY_CPU2 };

} // namespace

extern "C" {

//-----------------------------------------------------------------------------
// The forward itself. pfn: the real function (__real_GX2..., an import stub,
// or any C function); pBlock: r3-r10 then f1-f8, results written back into
// r3, r4 and f1. Off core 1 only (the servant would wait for itself).
//-----------------------------------------------------------------------------
void HL2U_GX2Forward(void* pfn, uint32_t* pBlock) {
    const OSTime t0 = OSGetSystemTime();
    bool bLocked = true;
    if (!s_bEmergency) {
        OSLockMutex(&s_ProducerMutex);
    } else {
        // The emergency exit: the engine thread may be suspended holding the
        // mutex mid-forward. Give it 200 ms, then let its slot finish and go.
        bLocked = false;
        for (int i = 0; i < 200 && !bLocked; ++i) {
            bLocked = OSTryLockMutex(&s_ProducerMutex) != FALSE;
            if (!bLocked) {
                OSSleepTicks(OSMillisecondsToTicks(1));
            }
        }
        for (int i = 0; i < 200 && s_Slot.m_nState == kPosted; ++i) {
            OSSleepTicks(OSMillisecondsToTicks(1));
        }
    }
    s_Slot.m_pfn = pfn;
    s_Slot.m_pBlock = pBlock;
    FullSync();
    __sync_lock_test_and_set(&s_Slot.m_nState, kPosted);   // see ServantLoop
    FullSync();
    if (__sync_bool_compare_and_swap(&s_nServantSleeping, 1, 0)) {
        OSSignalEvent(&s_ReqEvent);
    }
    if (!SpinFor(&s_Slot.m_nState, kDone, s_nProducerSpinUs)) {
        ++s_nForwardSleeps;
        __sync_lock_test_and_set(&s_nProducerSleeping, 1);   // see ServantLoop
        FullSync();
        if (s_Slot.m_nState == kDone) {
            if (!__sync_bool_compare_and_swap(&s_nProducerSleeping, 1, 0)) {
                OSWaitEvent(&s_DoneEvent);
            }
        } else {
            OSWaitEvent(&s_DoneEvent);
        }
    }
    ReadSync();
    s_Slot.m_nState = kFree;
    FullSync();
    ++s_nForwards;
    s_nForwardTicks += (uint64_t)(OSGetSystemTime() - t0);
    if (bLocked) {
        OSUnlockMutex(&s_ProducerMutex);
    }
}

// True when a call made on this core must be forwarded (gx2_coreguard_wiiu.cpp).
int HL2U_GX2ForwardActive(void) {
    return s_bActive ? 1 : 0;
}

void HL2U_SetNextThreadCore(int nCore) {
    if (nCore < 0 || nCore > 2) {
        s_pHintThread = NULL;
        s_nHintCore = -1;
        return;
    }
    s_nHintCore = nCore;
    s_pHintThread = OSGetCurrentThread();
}

//-----------------------------------------------------------------------------
// -Wl,--wrap=OSCreateThread: every thread the image creates, wut's pthreads
// included (__syscall_thread_create: priority 16, affinity ANY). A thread
// that HL2U_SetNextThreadCore was called for, created with ANY affinity, gets
// that one core instead - the core is fixed at creation, as the console
// needs (a created thread does not move when it changes its own affinity).
// The first 48 creations are logged.
//-----------------------------------------------------------------------------
BOOL __real_OSCreateThread(OSThread* pThread, OSThreadEntryPointFn pfnEntry, int32_t nArgc,
                           char* pArgv, void* pStack, uint32_t nStackSize, int32_t nPriority,
                           OSThreadAttributes nAttr);

BOOL __wrap_OSCreateThread(OSThread* pThread, OSThreadEntryPointFn pfnEntry, int32_t nArgc,
                           char* pArgv, void* pStack, uint32_t nStackSize, int32_t nPriority,
                           OSThreadAttributes nAttr) {
    bool bHinted = false;
    if (s_pHintThread == OSGetCurrentThread() && s_nHintCore >= 0 &&
        (nAttr & OS_THREAD_ATTRIB_AFFINITY_ANY) == OS_THREAD_ATTRIB_AFFINITY_ANY) {
        nAttr = (OSThreadAttributes)((nAttr & ~OS_THREAD_ATTRIB_AFFINITY_ANY) |
                                     s_aCoreAttr[s_nHintCore]);
        s_pHintThread = NULL;
        s_nHintCore = -1;
        bHinted = true;
    }
    const BOOL bOk = __real_OSCreateThread(pThread, pfnEntry, nArgc, pArgv, pStack, nStackSize,
                                           nPriority, nAttr);
    if (s_nThreadsLogged < 48) {
        ++s_nThreadsLogged;
        char szSym[96];
        szSym[0] = '\0';
        OSGetSymbolName((uint32_t)(uintptr_t)pfnEntry, szSym, sizeof(szSym));
        HL2U_LogPrintf("HL2U: threads: created %p (entry %s, arg 0x%x) priority %d affinity 0x%x%s "
                       "stack %u KiB, by %p on core %u%s\n",
                       (void*)pThread, szSym, (unsigned)(uintptr_t)pArgv, (int)nPriority,
                       (unsigned)(nAttr & OS_THREAD_ATTRIB_AFFINITY_ANY),
                       bHinted ? " (core hint)" : "", (unsigned)(nStackSize / 1024),
                       (void*)OSGetCurrentThread(), (unsigned)OSGetCoreId(),
                       bOk ? "" : " - FAILED");
    }
    return bOk;
}

} // extern "C"

//-----------------------------------------------------------------------------
// HL2U_CallWithRegs(pfn, pBlock): load r3-r10 and f1-f8 from pBlock, call
// pfn, store r3, r4 and f1 back into pBlock[0], [1] and +32. Every GX2
// function the image forwards takes at most 8 integer and 8 float arguments,
// none on the stack (gx2_coreguard_wiiu.cpp).
//-----------------------------------------------------------------------------
#if defined(__powerpc__) || defined(__PPC__)
__asm__(
    "  .pushsection .text.HL2U_CallWithRegs,\"ax\",@progbits\n"
    "  .align 2\n"
    "  .globl HL2U_CallWithRegs\n"
    "  .type HL2U_CallWithRegs, @function\n"
    "HL2U_CallWithRegs:\n"
    "  mflr 0\n"
    "  stw 0, 4(1)\n"
    "  stwu 1, -32(1)\n"
    "  stw 31, 28(1)\n"
    "  mr 31, 4\n"
    "  mtctr 3\n"
    "  lwz 3, 0(31)\n"
    "  lwz 4, 4(31)\n"
    "  lwz 5, 8(31)\n"
    "  lwz 6, 12(31)\n"
    "  lwz 7, 16(31)\n"
    "  lwz 8, 20(31)\n"
    "  lwz 9, 24(31)\n"
    "  lwz 10, 28(31)\n"
    "  lfd 1, 32(31)\n"
    "  lfd 2, 40(31)\n"
    "  lfd 3, 48(31)\n"
    "  lfd 4, 56(31)\n"
    "  lfd 5, 64(31)\n"
    "  lfd 6, 72(31)\n"
    "  lfd 7, 80(31)\n"
    "  lfd 8, 88(31)\n"
    "  crclr 6\n"
    "  bctrl\n"
    "  stw 3, 0(31)\n"
    "  stw 4, 4(31)\n"
    "  stfd 1, 32(31)\n"
    "  lwz 31, 28(1)\n"
    "  addi 1, 1, 32\n"
    "  lwz 0, 4(1)\n"
    "  mtlr 0\n"
    "  blr\n"
    "  .size HL2U_CallWithRegs, . - HL2U_CallWithRegs\n"
    "  .popsection\n");
#endif

namespace wiiu {

int runOnEngineThread(int (*pfnBody)(int, char**), int argc, char** argv) {
    s_pServant = OSGetCurrentThread();
    s_pfnBody = pfnBody;
    s_nArgc = argc;
    s_ppArgv = argv;
    OSInitEvent(&s_ReqEvent, FALSE, OS_EVENT_MODE_AUTO);
    OSInitEvent(&s_DoneEvent, FALSE, OS_EVENT_MODE_AUTO);
    OSInitMutexEx(&s_ProducerMutex, "hl2u_c2m_fwd");
    memset(&s_Slot, 0, sizeof(s_Slot));

    const int nPriority = OSGetThreadPriority(s_pServant);
    const uintptr_t nStackA = (uintptr_t)s_pServant->stackStart;
    const uintptr_t nStackB = (uintptr_t)s_pServant->stackEnd;
    const uint32_t nDefStack = (uint32_t)(nStackA > nStackB ? nStackA - nStackB : nStackB - nStackA);
    s_pEngineStack = (uint8_t*)memalign(16, kEngineStackSize);
    if (!s_pEngineStack) {
        HL2U_LogPrintf("HL2U: core2main: could not allocate the engine thread's stack; running on "
                       "the default thread\n");
        return pfnBody(argc, argv);
    }
    memset(&s_EngineThread, 0, sizeof(s_EngineThread));
    if (!OSCreateThread(&s_EngineThread, EngineThreadEntry, 0, NULL,
                        s_pEngineStack + kEngineStackSize, kEngineStackSize, nPriority,
                        OS_THREAD_ATTRIB_AFFINITY_CPU2)) {
        HL2U_LogPrintf("HL2U: core2main: OSCreateThread failed; running on the default thread\n");
        free(s_pEngineStack);
        s_pEngineStack = NULL;
        return pfnBody(argc, argv);
    }
    OSSetThreadName(&s_EngineThread, "HL2U engine (core 2)");
    s_bActive = true;
    gx2CoreGuardSetForwarding(true);
    FullSync();
    HL2U_LogPrintf("HL2U: core2main: default thread %p (core %u, priority %d, stack %u KiB) is the "
                   "GX2/ProcUI servant; engine thread on core 2, %u KiB stack, priority %d\n",
                   (void*)s_pServant, (unsigned)OSGetCoreId(), nPriority, (unsigned)(nDefStack / 1024),
                   (unsigned)(kEngineStackSize / 1024), nPriority);
    HL2U_LogFlush();
    OSResumeThread(&s_EngineThread);

    ServantLoop();

    int nResult = 0;
    OSJoinThread(&s_EngineThread, &nResult);
    gx2CoreGuardSetForwarding(false);
    s_bActive = false;
    HL2U_LogPrintf("HL2U: core2main: servant loop ended (engine thread joined, %d)\n", nResult);
    return s_nBodyResult;
}

bool servantActive() {
    return s_bActive;
}

bool onServant() {
    return s_bActive && OSGetCurrentThread() == s_pServant;
}

OSThread* servantThread() {
    return s_pServant;
}

OSThread* engineThread() {
    return s_pEngine;
}

void servantLogState(const char* pszTag) {
    HL2U_LogPrintf("HL2U: %s: core2main slot state %u pfn %p block %p, servant sleeping %u, "
                   "producer sleeping %u, forwards %u (sleeps %u), queued in flight %d\n",
                   pszTag, (unsigned)s_Slot.m_nState, s_Slot.m_pfn, (void*)s_Slot.m_pBlock,
                   (unsigned)s_nServantSleeping, (unsigned)s_nProducerSleeping,
                   (unsigned)s_nForwards, (unsigned)s_nForwardSleeps, (int)s_nQueuedInFlight);
}

uint32_t runOnServant(uint32_t (*pfn)(uint32_t), uint32_t nArg) {
    if (!s_bActive || OSGetCurrentThread() == s_pServant) {
        return pfn(nArg);
    }
    uint32_t aBlock[24] __attribute__((aligned(8)));
    memset(aBlock, 0, sizeof(aBlock));
    aBlock[0] = nArg;
    HL2U_GX2Forward((void*)pfn, aBlock);
    return aBlock[0];
}

void servantSetEmergency() {
    s_bEmergency = true;
}

void servantDisable() {
    // The servant itself crashed: nothing can be forwarded any more. GX2
    // calls go straight from whatever core makes them (best effort for the
    // emergency exit).
    s_bActive = false;
    gx2CoreGuardSetForwarding(false);
}

void setForwardSpin(int nProducerUs, int nServantUs) {
    if (nProducerUs >= 0) {
        s_nProducerSpinUs = (uint32_t)nProducerUs;
    }
    if (nServantUs >= 0) {
        s_nServantSpinUs = (uint32_t)nServantUs;
    }
}

void getForwardStats(ForwardStats& out) {
    out.m_nForwards = s_nForwards;
    out.m_nTicks = s_nForwardTicks;
    out.m_nSleeps = s_nForwardSleeps;
}

void queuedFrameBegin() {
    __sync_add_and_fetch(&s_nQueuedInFlight, 1);
}

void queuedFrameEnd() {
    __sync_sub_and_fetch(&s_nQueuedInFlight, 1);
}

bool waitQueuedFramesIdle(uint32_t nMaxMs) {
    const OSTime tStart = OSGetSystemTime();
    while (s_nQueuedInFlight > 0) {
        if (OSTicksToMilliseconds(OSGetSystemTime() - tStart) >= nMaxMs) {
            return false;
        }
        OSSleepTicks(OSMillisecondsToTicks(1));
    }
    return true;
}

} // namespace wiiu
