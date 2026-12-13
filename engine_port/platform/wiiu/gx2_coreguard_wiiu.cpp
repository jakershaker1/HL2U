//=============================================================================
// gx2_coreguard_wiiu.cpp - every GX2 call that writes the command buffer
// must come from GX2's core (docs/RENDERER.md 13, "Moving the main thread
// off core 1").
//
// GX2 belongs to the core that called GX2Init (WHBGfxInit, main thread,
// core 1). The backend's owner checks (shaderapiwiiu gx2_thread.h) sit at its
// central entry points only; with the main thread allowed onto another core
// (hl2u_qms_main_core) a GX2 call from anywhere else - a CPU flush with a GPU
// half, WHBGfx, the debug kit - would write packets from the wrong core,
// concurrently with the MatQueue thread's. So the link wraps (-Wl,--wrap=,
// engine_port/CMakeLists.txt) every GX2 function the image uses that emits
// commands or drives the display, and each wrapper checks the calling core
// before jumping on to the real function:
//
//   HL2U: gx2 core guard: GX2SetAttribBuffer from thread 0x... 'MainThrd' on
//   core 2 (GX2 core 1); called from 0x... <symbol>
//
// for the first kMaxLogged distinct (function, caller) pairs, then a count at
// most once a second. Nothing is stopped or redirected: it is a diagnostic,
// like the owner checks. GX2Invalidate with GX2_INVALIDATE_MODE_CPU alone
// is only DCFlushRange and passes anywhere.
//
// Cost: with hl2u_gx2_coreguard 0 (g_nHL2UGX2CoreGuard == 0) a wrapper is a
// load, a compare and a branch. With 1 (default) it also saves the argument
// registers and calls OSGetCoreId: about 50 cycles per GX2 call.
//
// Pure-CPU helpers (GX2Init*Reg, GX2InitSampler*, GX2Calc*, GX2InitTextureRegs,
// GX2InitFetchShaderEx, GX2GetLastSubmittedTimeStamp, GX2GetRetiredTimeStamp,
// GX2GetGPUSystemClock, GX2GetSystem*, GX2RSetAllocator) are not wrapped: they
// compute values or read memory, and the watchdog reads the timestamps from
// core 0 while the servant may be the thread it is reporting on.
//
// HL2U: core2main (docs/RENDERER.md 16, gx2_servant_wiiu.cpp). Bit 1 of
// g_nHL2UGX2CoreGuard is "forward": a call made off GX2's core is not logged
// but run on the GX2 servant (the default thread, core 1) with the caller's
// argument registers, and its r3/r4/f1 handed back - the caller cannot tell
// the difference. So the list below is every GX2 function the image imports
// that writes commands, waits on the GPU or the display, or allocates GPU
// buffers (GX2R): 56. Each takes at most 8 integer and 8 float arguments, all
// in registers (checked against wut's headers when the list was made; the
// trampoline does not copy stack arguments). hl2u_gx2_coreguard 0 clears bit
// 0 only; forwarding stays on while the servant runs.
//=============================================================================

#include <coreinit/core.h>
#include <coreinit/debug.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <stdint.h>
#include <string.h>

#include "platform_wiiu.h"

// The list: one X(name) per wrapped function. Keep it in step with
// HL2U_GX2_COREGUARD_WRAPS in engine_port/CMakeLists.txt (a name wrapped
// there with no trampoline here fails the link; one here that is not wrapped
// is dead code).
#define HL2U_GX2_GUARDED(X)            \
    X(GX2Init)                         \
    X(GX2Shutdown)                     \
    X(GX2ResetGPU)                     \
    X(GX2Flush)                        \
    X(GX2DrawDone)                     \
    X(GX2Invalidate)                   \
    X(GX2DrawEx)                       \
    X(GX2DrawIndexedEx)                \
    X(GX2ClearColor)                   \
    X(GX2ClearDepthStencilEx)          \
    X(GX2CopySurface)                  \
    X(GX2CopyColorBufferToScanBuffer)  \
    X(GX2SwapScanBuffers)              \
    X(GX2SetSwapInterval)              \
    X(GX2SetTVBuffer)                  \
    X(GX2SetDRCBuffer)                 \
    X(GX2SetTVEnable)                  \
    X(GX2SetDRCEnable)                 \
    X(GX2SetTVScale)                   \
    X(GX2SetDRCScale)                  \
    X(GX2SetContextState)              \
    X(GX2SetupContextStateEx)          \
    X(GX2SetColorBuffer)               \
    X(GX2SetDepthBuffer)               \
    X(GX2SetAttribBuffer)              \
    X(GX2SetFetchShader)               \
    X(GX2SetVertexShader)              \
    X(GX2SetPixelShader)               \
    X(GX2SetPixelTexture)              \
    X(GX2SetPixelSampler)              \
    X(GX2SetVertexUniformReg)          \
    X(GX2SetPixelUniformReg)           \
    X(GX2SetAlphaTestReg)              \
    X(GX2SetBlendControlReg)           \
    X(GX2SetColorControlReg)           \
    X(GX2SetDepthStencilControlReg)    \
    X(GX2SetPolygonControlReg)         \
    X(GX2SetPolygonOffsetReg)          \
    X(GX2SetStencilMaskReg)            \
    X(GX2SetTargetChannelMasksReg)     \
    X(GX2SetScissor)                   \
    X(GX2SetViewport)                  \
    X(GX2SampleTopGPUCycle)            \
    X(GX2SampleBottomGPUCycle)         \
    X(GX2RUnlockBufferEx)              \
    X(GX2RDestroyBufferEx)             \
    X(GX2RCreateBuffer)                \
    X(GX2RLockBufferEx)                \
    X(GX2SetAlphaTest)                 \
    X(GX2SetColorControl)              \
    X(GX2SetCullOnlyControl)           \
    X(GX2SetDepthOnlyControl)          \
    X(GX2SetTargetChannelMasks)        \
    X(GX2WaitForVsync)                 \
    X(GX2WaitTimeStamp)                \
    X(GX2GetSwapStatus)

namespace {

const uint32_t kNoCore = 0xFFFFFFFFu;
uint32_t s_nGX2Core = kNoCore;      // set by GX2Init's wrapper

const uint32_t kMaxLogged = 32;
struct Seen_t {
    const char* m_pszName;
    uint32_t m_nCaller;
};
Seen_t s_aSeen[kMaxLogged];
uint32_t s_nSeen = 0;
volatile uint32_t s_nViolations = 0;
uint32_t s_nReported = 0;
OSTime s_tLastSummary = 0;
volatile uint32_t s_nInReport = 0;  // the report's own log call must not recurse

const uint32_t kInvalidateModeCPU = 0x40;   // GX2_INVALIDATE_MODE_CPU

} // namespace

extern "C" {

// Read by every trampoline (asm below): 0 = straight to the real function.
// kGuardLog: check the core and log a call off GX2's core; kGuardForward: run
// such a call on the GX2 servant instead (core2main).
const int kGuardLog = 1;
const int kGuardForward = 2;
volatile int g_nHL2UGX2CoreGuard = kGuardLog;

void HL2U_GX2Forward(void* pfn, uint32_t* pBlock);   // gx2_servant_wiiu.cpp

// The slow half: called by the trampolines with the guarded function's name
// (a string the trampoline carries, one per function, so pointers compare),
// its caller's return address, the block of saved argument registers (r3-r10
// then f1-f8) and the real function. Returns 0: the trampoline calls the real
// function itself; 1: it was forwarded and the block holds r3, r4 and f1.
// HL2U: the last guarded GX2 call made, by whom and from where (the debug
// kit's HANG dump prints them): three stores per call.
const char* volatile g_pszHL2ULastGX2 = NULL;
volatile uint32_t g_nHL2ULastGX2Caller = 0;
OSThread* volatile g_pHL2ULastGX2Thread = NULL;
volatile uint32_t g_nHL2ULastGX2Time = 0;

int HL2U_GX2CoreGuardCheck(const char* pszName, uint32_t nCaller, uint32_t* pBlock,
                           void* pfnReal) {
    g_pszHL2ULastGX2 = pszName;
    g_nHL2ULastGX2Caller = nCaller;
    g_pHL2ULastGX2Thread = OSGetCurrentThread();
    g_nHL2ULastGX2Time = (uint32_t)OSGetTime();
    if (s_nGX2Core == kNoCore) {
        // Nothing before GX2Init can be on the wrong core; GX2Init itself
        // fixes the core.
        if (strcmp(pszName, "GX2Init") == 0) {
            s_nGX2Core = OSGetCoreId();
        }
        return 0;
    }
    const uint32_t nCore = OSGetCoreId();
    if (nCore == s_nGX2Core) {
        return 0;
    }
    const uint32_t nArg0 = pBlock[0];
    if ((nArg0 & ~kInvalidateModeCPU) == 0 && strcmp(pszName, "GX2Invalidate") == 0) {
        return 0;   // CPU flush only: DCFlushRange, no packet
    }
    if (g_nHL2UGX2CoreGuard & kGuardForward) {
        HL2U_GX2Forward(pfnReal, pBlock);
        return 1;
    }
    if (!(g_nHL2UGX2CoreGuard & kGuardLog)) {
        return 0;
    }
    const uint32_t n = __sync_add_and_fetch(&s_nViolations, 1);
    if (__sync_lock_test_and_set(&s_nInReport, 1) != 0) {
        return 0;
    }
    bool bNew = true;
    for (uint32_t i = 0; i < s_nSeen; ++i) {
        if (s_aSeen[i].m_pszName == pszName && s_aSeen[i].m_nCaller == nCaller) {
            bNew = false;
            break;
        }
    }
    if (bNew && s_nSeen < kMaxLogged) {
        s_aSeen[s_nSeen].m_pszName = pszName;
        s_aSeen[s_nSeen].m_nCaller = nCaller;
        ++s_nSeen;
        char szSym[96];
        szSym[0] = '\0';
        OSGetSymbolName(nCaller, szSym, sizeof(szSym));
        OSThread* pSelf = OSGetCurrentThread();
        const char* pszThread = OSGetThreadName(pSelf);
        HL2U_LogPrintf("HL2U: gx2 core guard: VIOLATION %u: %s from thread %p '%s' on core %u "
                       "(GX2 core %u); called from 0x%08x %s%s\n",
                       (unsigned)n, pszName, (void*)pSelf, pszThread ? pszThread : "?",
                       (unsigned)nCore, (unsigned)s_nGX2Core, (unsigned)nCaller, szSym,
                       s_nSeen == kMaxLogged ? " (last one logged; the rest are counted)" : "");
        // The first few go to the card at once: a violation just before a
        // whole-console hang must not die in the log's buffer.
        if (s_nSeen <= 8) {
            HL2U_LogFlush();
        }
    } else {
        const OSTime tNow = OSGetSystemTime();
        if (OSTicksToMilliseconds(tNow - s_tLastSummary) >= 1000 && n != s_nReported) {
            s_tLastSummary = tNow;
            s_nReported = n;
            HL2U_LogPrintf("HL2U: gx2 core guard: %u violations so far (latest %s)\n",
                           (unsigned)n, pszName);
        }
    }
    __sync_lock_release(&s_nInReport);
    return 0;
}

} // extern "C"

namespace wiiu {

uint32_t gx2CoreGuardViolations() {
    return s_nViolations;
}

void gx2CoreGuardEnable(bool bEnable) {
    if (bEnable) {
        __sync_fetch_and_or(&g_nHL2UGX2CoreGuard, kGuardLog);
    } else {
        __sync_fetch_and_and(&g_nHL2UGX2CoreGuard, ~kGuardLog);
    }
}

void gx2CoreGuardSetForwarding(bool bForward) {
    if (bForward) {
        __sync_fetch_and_or(&g_nHL2UGX2CoreGuard, kGuardForward);
    } else {
        __sync_fetch_and_and(&g_nHL2UGX2CoreGuard, ~kGuardForward);
    }
}

uint32_t gx2Core() {
    return s_nGX2Core == kNoCore ? 1u : s_nGX2Core;
}

} // namespace wiiu

//-----------------------------------------------------------------------------
// The trampolines. __wrap_<name>: if the guard word is nonzero, save the
// argument registers (r3-r10, f1-f8: GX2SetViewport and GX2ClearColor take
// floats) and call HL2U_GX2CoreGuardCheck("<name>", LR, &saved, __real_<name>).
// It returns 0: restore them and tail-branch to __real_<name> with LR still
// the original caller's, so the real function returns straight to it; or 1:
// the call was forwarded to the GX2 servant (core2main), and r3, r4 and f1
// are loaded from the save area (where the servant left the results) and the
// trampoline returns to the caller itself. Not one instruction of a guarded
// function's arguments or result passes through C.
//
// Frame (112 bytes, 16-aligned): 0 back chain, 4 LR slot of callees,
// 8..39 r3-r10, 40..103 f1-f8. The caller's LR is kept in the caller's own
// LR save word, 116(r1) once the frame is pushed (SVR4/EABI: 4 bytes above
// the back chain of the caller's frame). Plain top-level asm, one section
// per function.
//-----------------------------------------------------------------------------
#if defined(__powerpc__) || defined(__PPC__)
#define HL2U_GX2_TRAMPOLINE(name)                                                \
    __asm__(                                                                     \
        "  .pushsection .rodata.hl2u_cg_" #name ",\"a\",@progbits\n"                \
        "hl2u_cg_name_" #name ":\n"                                              \
        "  .asciz \"" #name "\"\n"                                               \
        "  .popsection\n"                                                        \
        "  .pushsection .text.__wrap_" #name ",\"ax\",@progbits\n"                   \
        "  .align 2\n"                                                           \
        "  .globl __wrap_" #name "\n"                                            \
        "  .type __wrap_" #name ", @function\n"                                  \
        "__wrap_" #name ":\n"                                                    \
        "  lis 12, g_nHL2UGX2CoreGuard@ha\n"                                     \
        "  lwz 12, g_nHL2UGX2CoreGuard@l(12)\n"                                  \
        "  cmpwi 12, 0\n"                                                        \
        "  beq 1f\n"                                                             \
        "  mflr 0\n"                                                             \
        "  stw 0, 4(1)\n"                                                        \
        "  stwu 1, -112(1)\n"                                                    \
        "  stw 3, 8(1)\n"                                                        \
        "  stw 4, 12(1)\n"                                                       \
        "  stw 5, 16(1)\n"                                                       \
        "  stw 6, 20(1)\n"                                                       \
        "  stw 7, 24(1)\n"                                                       \
        "  stw 8, 28(1)\n"                                                       \
        "  stw 9, 32(1)\n"                                                       \
        "  stw 10, 36(1)\n"                                                      \
        "  stfd 1, 40(1)\n"                                                      \
        "  stfd 2, 48(1)\n"                                                      \
        "  stfd 3, 56(1)\n"                                                      \
        "  stfd 4, 64(1)\n"                                                      \
        "  stfd 5, 72(1)\n"                                                      \
        "  stfd 6, 80(1)\n"                                                      \
        "  stfd 7, 88(1)\n"                                                      \
        "  stfd 8, 96(1)\n"                                                      \
        "  mr 4, 0\n"                                                            \
        "  addi 5, 1, 8\n"                                                       \
        "  lis 6, __real_" #name "@ha\n"                                         \
        "  addi 6, 6, __real_" #name "@l\n"                                      \
        "  lis 3, hl2u_cg_name_" #name "@ha\n"                                   \
        "  addi 3, 3, hl2u_cg_name_" #name "@l\n"                                \
        "  bl HL2U_GX2CoreGuardCheck\n"                                          \
        "  cmpwi 3, 0\n"                                                         \
        "  bne 2f\n"                                                             \
        "  lwz 3, 8(1)\n"                                                        \
        "  lwz 4, 12(1)\n"                                                       \
        "  lwz 5, 16(1)\n"                                                       \
        "  lwz 6, 20(1)\n"                                                       \
        "  lwz 7, 24(1)\n"                                                       \
        "  lwz 8, 28(1)\n"                                                       \
        "  lwz 9, 32(1)\n"                                                       \
        "  lwz 10, 36(1)\n"                                                      \
        "  lfd 1, 40(1)\n"                                                       \
        "  lfd 2, 48(1)\n"                                                       \
        "  lfd 3, 56(1)\n"                                                       \
        "  lfd 4, 64(1)\n"                                                       \
        "  lfd 5, 72(1)\n"                                                       \
        "  lfd 6, 80(1)\n"                                                       \
        "  lfd 7, 88(1)\n"                                                       \
        "  lfd 8, 96(1)\n"                                                       \
        "  lwz 0, 116(1)\n"                                                      \
        "  mtlr 0\n"                                                             \
        "  addi 1, 1, 112\n"                                                     \
        "1:\n"                                                                   \
        "  b __real_" #name "\n"                                                 \
        "2:\n"                                                                   \
        "  lwz 3, 8(1)\n"                                                        \
        "  lwz 4, 12(1)\n"                                                       \
        "  lfd 1, 40(1)\n"                                                       \
        "  lwz 0, 116(1)\n"                                                      \
        "  mtlr 0\n"                                                             \
        "  addi 1, 1, 112\n"                                                     \
        "  blr\n"                                                                \
        "  .size __wrap_" #name ", . - __wrap_" #name "\n"                       \
        "  .popsection\n");

HL2U_GX2_GUARDED(HL2U_GX2_TRAMPOLINE)
#undef HL2U_GX2_TRAMPOLINE
#endif
