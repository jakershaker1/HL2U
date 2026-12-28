//=============================================================================
// fs_core_wiiu.cpp - "fscore0": every file call of the image made on core 0
// (docs/HARDWARE_TEST.md section 8, the whole-console freeze).
//
// A diagnostic switch, off unless hl2u_map.txt has the word "fscore0". Aroma's
// ContentRedirection plugin serves a file call with its IO thread on the
// calling core, and the IPC to the file system goes out on that core too. The
// freeze of 2026-12-27 took core 2 while such a read was being served there.
// With the switch on, no file call runs on core 1 or 2.
//
// All file access in the image is wut's devoptab, which uses the FSA functions
// below and nothing else; the link wraps each one (HL2U_FS_CORE_WRAPS,
// engine_port/CMakeLists.txt: keep the two lists in step). A wrapper posts its
// arguments, from the caller's stack, to one thread created on core 0 and
// sleeps until the call has run. There is no lock to be left held by a thread
// that is suspended (the emergency exit), and calls run in the order posted.
// The WHB mount and the title-file reads before start-up are not covered.
//=============================================================================

#include <coreinit/core.h>
#include <coreinit/event.h>
#include <coreinit/messagequeue.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <stdint.h>
#include <string.h>

#include "platform_wiiu.h"

namespace {

// Every wrapped function takes at most seven 32-bit integer or pointer
// arguments and returns one 32-bit value.
typedef uint32_t (*FsFn_t)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);

struct FsRequest_t {
    FsFn_t m_pfn;
    uint32_t m_nArg[7];
    uint32_t m_nResult;
    OSEvent m_Done;
};

const int kQueueSize = 32;
const uint32_t kStackSize = 128u * 1024u;

OSMessageQueue s_Queue;
OSMessage s_Messages[kQueueSize];
OSThread s_Thread __attribute__((aligned(16)));
uint8_t s_Stack[kStackSize] __attribute__((aligned(16)));
volatile bool s_bActive = false;

// Written by the core-0 thread only.
volatile uint32_t s_nCalls = 0;
volatile uint32_t s_nOffCore = 0;     // ran on another core: must stay 0
volatile uint32_t s_nMaxUs = 0;
FsRequest_t* volatile s_pCurrent = NULL;

int FsThread(int, const char**) {
    for (;;) {
        OSMessage msg;
        OSReceiveMessage(&s_Queue, &msg, OS_MESSAGE_FLAGS_BLOCKING);
        FsRequest_t* r = (FsRequest_t*)msg.message;
        s_pCurrent = r;
        const OSTime t0 = OSGetSystemTime();
        const uint32_t* a = r->m_nArg;
        r->m_nResult = r->m_pfn(a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
        const uint32_t nUs = (uint32_t)OSTicksToMicroseconds(OSGetSystemTime() - t0);
        if (nUs > s_nMaxUs) {
            s_nMaxUs = nUs;
        }
        if (OSGetCoreId() != 0) {
            s_nOffCore = s_nOffCore + 1;
        }
        s_nCalls = s_nCalls + 1;
        s_pCurrent = NULL;
        OSSignalEvent(&r->m_Done);    // r is gone once this is seen
    }
    return 0;
}

uint32_t FsCall(FsFn_t pfn, uint32_t a0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0,
                uint32_t a4 = 0, uint32_t a5 = 0, uint32_t a6 = 0) {
    if (!s_bActive || OSGetCurrentThread() == &s_Thread) {
        return pfn(a0, a1, a2, a3, a4, a5, a6);
    }
    FsRequest_t r;
    r.m_pfn = pfn;
    const uint32_t aArgs[7] = { a0, a1, a2, a3, a4, a5, a6 };
    memcpy(r.m_nArg, aArgs, sizeof(aArgs));
    r.m_nResult = 0;
    OSInitEvent(&r.m_Done, FALSE, OS_EVENT_MODE_AUTO);
    OSMessage msg;
    memset(&msg, 0, sizeof(msg));
    msg.message = &r;
    OSSendMessage(&s_Queue, &msg, OS_MESSAGE_FLAGS_BLOCKING);
    OSWaitEvent(&r.m_Done);
    return r.m_nResult;
}

} // namespace

// The prototypes are the raw register view of the FSA functions, so
// <coreinit/filesystem_fsa.h> is not included here.
#define HL2U_FS_REAL(fn) extern "C" uint32_t __real_##fn(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
#define HL2U_FS_WRAP1(fn) HL2U_FS_REAL(fn) extern "C" uint32_t __wrap_##fn(uint32_t a) { return FsCall(__real_##fn, a); }
#define HL2U_FS_WRAP2(fn) HL2U_FS_REAL(fn) extern "C" uint32_t __wrap_##fn(uint32_t a, uint32_t b) { return FsCall(__real_##fn, a, b); }
#define HL2U_FS_WRAP3(fn) HL2U_FS_REAL(fn) extern "C" uint32_t __wrap_##fn(uint32_t a, uint32_t b, uint32_t c) { return FsCall(__real_##fn, a, b, c); }
#define HL2U_FS_WRAP6(fn) HL2U_FS_REAL(fn) extern "C" uint32_t __wrap_##fn(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f) { return FsCall(__real_##fn, a, b, c, d, e, f); }
#define HL2U_FS_WRAP7(fn) HL2U_FS_REAL(fn) extern "C" uint32_t __wrap_##fn(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g) { return FsCall(__real_##fn, a, b, c, d, e, f, g); }

HL2U_FS_WRAP1(FSAAddClient)
HL2U_FS_WRAP1(FSADelClient)
HL2U_FS_WRAP3(FSAGetDeviceInfo)
HL2U_FS_WRAP6(FSAMount)
HL2U_FS_WRAP3(FSAUnmount)
HL2U_FS_WRAP2(FSAChangeDir)
HL2U_FS_WRAP3(FSAChangeMode)
HL2U_FS_WRAP2(FSACloseFile)
HL2U_FS_WRAP2(FSACloseDir)
HL2U_FS_WRAP3(FSAReadDir)
HL2U_FS_WRAP3(FSAOpenDir)
HL2U_FS_WRAP2(FSARewindDir)
HL2U_FS_WRAP3(FSAGetStatFile)
HL2U_FS_WRAP2(FSAFlushFile)
HL2U_FS_WRAP3(FSAMakeDir)
HL2U_FS_WRAP3(FSAGetStat)
HL2U_FS_WRAP7(FSAOpenFileEx)
HL2U_FS_WRAP6(FSAReadFile)
HL2U_FS_WRAP3(FSARename)
HL2U_FS_WRAP2(FSARemove)
HL2U_FS_WRAP3(FSASetPosFile)
HL2U_FS_WRAP3(FSAGetFreeSpaceSize)
HL2U_FS_WRAP2(FSATruncateFile)
HL2U_FS_WRAP6(FSAWriteFile)

namespace wiiu {

void startFsCore0() {
    if (s_bActive) {
        return;
    }
    OSInitMessageQueue(&s_Queue, s_Messages, kQueueSize);
    // Above the engine's job threads (priority 16), which share core 0.
    if (!OSCreateThread(&s_Thread, FsThread, 0, NULL, s_Stack + kStackSize, kStackSize, 14,
                        OS_THREAD_ATTRIB_AFFINITY_CPU0)) {
        HL2U_LogPrintf("HL2U: fscore0: OSCreateThread failed; file calls stay on their own cores\n");
        return;
    }
    OSSetThreadName(&s_Thread, "hl2u_fscore0");
    OSResumeThread(&s_Thread);
    s_bActive = true;
    HL2U_LogPrintf("HL2U: fscore0: every file call now runs on core 0 (thread %p)\n",
                   (void*)&s_Thread);
}

bool fsCore0Stats(uint32_t* pCalls, uint32_t* pOffCore, uint32_t* pMaxUs, bool* pBusy) {
    *pCalls = s_nCalls;
    *pOffCore = s_nOffCore;
    *pMaxUs = s_nMaxUs;
    *pBusy = s_pCurrent != NULL;
    return s_bActive;
}

} // namespace wiiu
