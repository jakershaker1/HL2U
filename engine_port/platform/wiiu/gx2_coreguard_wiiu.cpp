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
// Pure-CPU helpers (GX2Init*Reg, GX2CalcSurfaceSizeAndAlignment,
// GX2InitTextureRegs, GX2GetLastSubmittedTimeStamp, GX2GetRetiredTimeStamp,
// GX2WaitTimeStamp, GX2GetSwapStatus, ...) are not wrapped.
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
    X(GX2RDestroyBufferEx)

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

// Read by every trampoline (asm below). 1 = check the core.
volatile int g_nHL2UGX2CoreGuard = 1;

// The slow half: called by the trampolines with the guarded function's name
// (a string the trampoline carries, one per function, so pointers compare),
// its caller's return address and its first argument.
void HL2U_GX2CoreGuardCheck(const char* pszName, uint32_t nCaller, uint32_t nArg0) {
    if (s_nGX2Core == kNoCore) {
        // Nothing before GX2Init can be on the wrong core; GX2Init itself
        // fixes the core.
        if (strcmp(pszName, "GX2Init") == 0) {
            s_nGX2Core = OSGetCoreId();
        }
        return;
    }
    const uint32_t nCore = OSGetCoreId();
    if (nCore == s_nGX2Core) {
        return;
    }
    if ((nArg0 & ~kInvalidateModeCPU) == 0 && strcmp(pszName, "GX2Invalidate") == 0) {
        return;     // CPU flush only: DCFlushRange, no packet
    }
    const uint32_t n = __sync_add_and_fetch(&s_nViolations, 1);
    if (__sync_lock_test_and_set(&s_nInReport, 1) != 0) {
        return;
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
}

} // extern "C"

namespace wiiu {

uint32_t gx2CoreGuardViolations() {
    return s_nViolations;
}

void gx2CoreGuardEnable(bool bEnable) {
    g_nHL2UGX2CoreGuard = bEnable ? 1 : 0;
}

} // namespace wiiu

//-----------------------------------------------------------------------------
// The trampolines. __wrap_<name>: if the guard is on, save the argument
// registers (r3-r10, f1-f8: GX2SetViewport and GX2ClearColor take floats),
// call HL2U_GX2CoreGuardCheck("<name>", LR, r3), restore them; then
// tail-branch to __real_<name> with LR still the original caller's, so the
// real function returns straight to it. Not one instruction of a guarded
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
        "  mr 5, 3\n"                                                            \
        "  mr 4, 0\n"                                                            \
        "  lis 3, hl2u_cg_name_" #name "@ha\n"                                   \
        "  addi 3, 3, hl2u_cg_name_" #name "@l\n"                                \
        "  bl HL2U_GX2CoreGuardCheck\n"                                          \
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
        "  .size __wrap_" #name ", . - __wrap_" #name "\n"                       \
        "  .popsection\n");

HL2U_GX2_GUARDED(HL2U_GX2_TRAMPOLINE)
#undef HL2U_GX2_TRAMPOLINE
#endif
