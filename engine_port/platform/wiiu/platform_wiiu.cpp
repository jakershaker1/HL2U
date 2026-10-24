#include "platform_wiiu.h"

#include <whb/gfx.h>
#include <whb/log.h>
#include <whb/log_cafe.h>
#include <whb/log_udp.h>
#include <whb/proc.h>

#include <gx2/display.h>
#include <gx2/enum.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/state.h>
#include <gx2/surface.h>

#include <coreinit/memheap.h>
#include <coreinit/memexpheap.h>
#include <coreinit/memfrmheap.h>
#include <coreinit/fastmutex.h>
#include <coreinit/time.h>
#include <whb/sdcard.h>
#include <unistd.h>

#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The C++ ABI's handler for calling a pure virtual function. devkitPPC leaves
// it weak-undefined, which resolves to address 0 — so this shows up as a DSI
// exception at PC=0 with no indication of what happened. The engine's
// interfaces are wide (IShaderAPI alone is ~260 methods) and the backend fills
// most of them from generated stub bases, so a missed override is a realistic
// failure. Log before dying so the crash names itself.
//------------------------------------------------------------------------------
// The render-resolution switch (HL2U_RENDER_HEIGHT, platform_wiiu.h).
//
// The image is linked with -Wl,--wrap=GX2GetSystemTVScanMode
// (engine_port/CMakeLists.txt), so every call to it - WHBGfxInit()'s is the
// one that matters - lands here. WHBGfx turns the answer into a TV render
// mode: 1080i/1080p -> 1920x1080, 480i/480p -> 854x480, anything else ->
// 1280x720. Capping a 1080 answer at 720p therefore makes it build the whole
// TV chain (scan buffer, colour buffer, depth buffer, GX2SetTVBuffer's render
// mode, GX2SetTVScale) at 1280x720, and the console scales that to the real
// output. The real mode is never changed; only what WHBGfx is told.
//------------------------------------------------------------------------------
extern "C" GX2TVScanMode __real_GX2GetSystemTVScanMode(void);

extern "C" GX2TVScanMode __wrap_GX2GetSystemTVScanMode(void) {
    const GX2TVScanMode real = __real_GX2GetSystemTVScanMode();
#if HL2U_RENDER_HEIGHT < 1080
    if (real == GX2_TV_SCAN_MODE_1080I || real == GX2_TV_SCAN_MODE_1080P) {
        return GX2_TV_SCAN_MODE_720P;
    }
#endif
    return real;
}

extern "C" void __cxa_pure_virtual() {
    WHBLogPrintf("HL2U: FATAL - pure virtual function called. A class was "
                 "instantiated with an unimplemented interface method.");
    abort();
}

//------------------------------------------------------------------------------
// The SD card log (platform_wiiu.h, HL2U_LogWrite). A third WHBLog sink next
// to Cafe and UDP, so everything WHBLogPrintf/WHBLogWrite carries - the spew
// from main.cpp's HL2USpewOutput, the engine console display, HL2U_LogWrite -
// lands in the file too.
//
// Cost: a fwrite into a 16 KiB stdio buffer per line. The buffer goes to the
// card (fflush) every kLinesPerFlush lines, and is fsync'd - the step that
// makes it survive a power-off, since FAT's file size is only rewritten then -
// for breadcrumb lines, every kLinesPerSync lines, or after a second without
// one. In steady-state play the engine logs a handful of lines a second, so
// none of this shows up in a frame.
//------------------------------------------------------------------------------
namespace {

FILE*        g_pLogFile = NULL;
char         g_LogFileBuffer[16 * 1024];
OSFastMutex  g_LogFileMutex;
unsigned     g_nLogLinesSinceFlush = 0;
unsigned     g_nLogLinesSinceSync = 0;
OSTime       g_LogLastSync = 0;
const unsigned kLinesPerFlush = 4;
const unsigned kLinesPerSync = 32;

void LogFileSyncLocked() {
    fflush(g_pLogFile);
    fsync(fileno(g_pLogFile));
    g_nLogLinesSinceFlush = 0;
    g_nLogLinesSinceSync = 0;
    g_LogLastSync = OSGetTime();
}

bool IsBreadcrumb(const char* pszMsg) {
    return strstr(pszMsg, "TRACEINIT") || strstr(pszMsg, "HL2U: net") ||
           strstr(pszMsg, "HL2U: gpu") ||
           strstr(pszMsg, "WARNING") || strstr(pszMsg, "FATAL") ||
           strstr(pszMsg, "Sys_Error");
}

void SdLogHandler(const char* pszMsg) {
    if (!g_pLogFile || !pszMsg) {
        return;
    }

    // Everything reaching a WHBLog sink has had '%' doubled for the Cafe sink,
    // which reads its message as a format string; undo that here.
    char szLine[2048];
    size_t o = 0;
    for (const char* p = pszMsg; *p && o + 1 < sizeof(szLine); ++p) {
        szLine[o++] = *p;
        if (p[0] == '%' && p[1] == '%') {
            ++p;
        }
    }
    szLine[o] = '\0';

    OSFastMutex_Lock(&g_LogFileMutex);
    if (g_pLogFile) {
        fputs(szLine, g_pLogFile);
        if (o == 0 || szLine[o - 1] != '\n') {
            fputc('\n', g_pLogFile);
        }
        ++g_nLogLinesSinceFlush;
        ++g_nLogLinesSinceSync;
        if (IsBreadcrumb(szLine) || g_nLogLinesSinceSync >= kLinesPerSync ||
            OSTicksToMilliseconds(OSGetTime() - g_LogLastSync) >= 1000) {
            LogFileSyncLocked();
        } else if (g_nLogLinesSinceFlush >= kLinesPerFlush) {
            fflush(g_pLogFile);
            g_nLogLinesSinceFlush = 0;
        }
    }
    OSFastMutex_Unlock(&g_LogFileMutex);
}

void OpenSdLog() {
    OSFastMutex_Init(&g_LogFileMutex, "hl2u_log");
    // Idempotent (wut keeps the mount); main.cpp's BringUpFileSystem mounts
    // again later and gets the same answer.
    if (!WHBMountSdCard()) {
        WHBLogPrintf("HL2U: log: SD card did not mount; no hl2u_log.txt this run.");
        return;
    }
    const char* pszMount = WHBGetSdCardMountPath();
    char szPath[256], szPrev[256];
    snprintf(szPath, sizeof(szPath), "%s/wiiu/hl2u/hl2u_log.txt", pszMount);
    snprintf(szPrev, sizeof(szPrev), "%s/wiiu/hl2u/hl2u_log_prev.txt", pszMount);
    remove(szPrev);
    rename(szPath, szPrev);
    FILE* pFile = fopen(szPath, "w");
    if (!pFile) {
        WHBLogPrintf("HL2U: log: could not open %s; no SD log this run.", szPath);
        return;
    }
    setvbuf(pFile, g_LogFileBuffer, _IOFBF, sizeof(g_LogFileBuffer));
    g_LogLastSync = OSGetTime();
    g_pLogFile = pFile;
    WHBAddLogHandler(SdLogHandler);
    WHBLogPrintf("HL2U: log: writing %s", szPath);
}

void CloseSdLog() {
    if (!g_pLogFile) {
        return;
    }
    WHBRemoveLogHandler(SdLogHandler);
    OSFastMutex_Lock(&g_LogFileMutex);
    FILE* pFile = g_pLogFile;
    g_pLogFile = NULL;
    fflush(pFile);
    fclose(pFile);
    OSFastMutex_Unlock(&g_LogFileMutex);
}

} // namespace

extern "C" void HL2U_LogWrite(const char* pszText) {
    if (!pszText || !pszText[0]) {
        return;
    }
    // Double every '%' (the Cafe sink formats its message) and end the line,
    // which also keeps the Cafe sink on its formatting path: it only treats a
    // message as a format string when it ends in '\n'.
    char szEscaped[2048];
    size_t o = 0;
    for (const char* p = pszText; *p && o + 3 < sizeof(szEscaped); ++p) {
        szEscaped[o++] = *p;
        if (*p == '%') {
            szEscaped[o++] = '%';
        }
    }
    if (szEscaped[o - 1] != '\n') {
        szEscaped[o++] = '\n';
    }
    szEscaped[o] = '\0';
    WHBLogWrite(szEscaped);
}

extern "C" void HL2U_LogPrintf(const char* pszFormat, ...) {
    char szText[1024];
    va_list args;
    va_start(args, pszFormat);
    vsnprintf(szText, sizeof(szText), pszFormat, args);
    va_end(args);
    HL2U_LogWrite(szText);
}

extern "C" void HL2U_LogFlush(void) {
    if (!g_pLogFile) {
        return;
    }
    OSFastMutex_Lock(&g_LogFileMutex);
    if (g_pLogFile) {
        LogFileSyncLocked();
    }
    OSFastMutex_Unlock(&g_LogFileMutex);
}

namespace wiiu {

bool init() {
    // Two log sinks, because they cover different test environments and
    // WHBLog fans out to every registered one:
    //   Cafe  - OSReport; visible in Cemu's log window, invisible on hardware
    //           without a debugger.
    //   UDP   - broadcasts on port 4405; on real hardware this is the only way
    //           to see any of this output. Watch it with devkitPro's
    //           udplogserver (see docs/TESTING.md).
    // HL2U: and a third, the SD card file (OpenSdLog above), which needs no
    // listener and survives a hang. Port text that used to call OSReport
    // directly goes through HL2U_LogWrite now, so all three see everything.
    WHBLogCafeInit();
    WHBLogUdpInit();
    WHBProcInit();
    OpenSdLog();

    if (!WHBGfxInit()) {
        WHBLogPrintf("HL2U: WHBGfxInit failed.");
        return false;
    }

    {
        int nWidth = 0, nHeight = 0;
        getTVSize(nWidth, nHeight);
        WHBLogPrintf("HL2U: back buffer %dx%d (HL2U_RENDER_HEIGHT %d; console TV scan mode %d)",
                     nWidth, nHeight, (int)HL2U_RENDER_HEIGHT,
                     (int)__real_GX2GetSystemTVScanMode());
    }

    WHBLogPrintf("HL2U: WiiU platform layer initialized (ProcUI + GX2 via WHBGfx).");
    return true;
}

void shutdown() {
    WHBLogPrintf("HL2U: WiiU platform layer shutting down.");
    WHBGfxShutdown();
    WHBProcShutdown();
    CloseSdLog();
    WHBLogUdpDeinit();
    WHBLogCafeDeinit();
}

static bool g_bExitRequested = false;

bool isRunning() {
    // Two ways to stop: the OS asking (HOME menu, an eject) and the app
    // asking. gameui's Quit button is the second - without it that button
    // does nothing and looks broken, which is worse than not having it.
    return WHBProcIsRunning() && !g_bExitRequested;
}

//-----------------------------------------------------------------------------
// How much memory this process can actually get, probed rather than queried.
//
// The obvious approach - MEMGetBaseHeapHandle plus the ExpHeap/FrmHeap size
// accessors - reports 0 free for MEM1, MEM2 and the foreground bucket alike.
// That is not a bug in the query: wut's runtime claims the base heaps at
// startup and hands memory out through its own allocator, so malloc/memalign
// never touch them and the base heaps genuinely have nothing left. The numbers
// are real and describe a pool nothing in this port allocates from.
//
// (getMemoryStats below reads the block wut hands to malloc, which does have
// moving numbers, for the overlay. This probe stays for the log: it asks the
// allocator itself for the largest block at GX2 alignment, which is the
// question that matters for a vertex buffer.)
//
// So this asks the allocator the question directly, which is also the question
// actually worth answering: not "how much is free" but "how large a block can
// a vertex buffer still get". Those differ once the heap is fragmented, and a
// vertex buffer is precisely the large aligned allocation that finds out.
//
// Both probes allocate and immediately free. Nothing is retained.
//-----------------------------------------------------------------------------
namespace {

    // GX2 vertex buffers want 256-byte alignment; probing at 4 would report a
    // block that the real allocation could not use.
    const size_t kProbeAlign = 256;

    bool CanAlloc(size_t nBytes) {
        void* p = memalign(kProbeAlign, nBytes);
        if (!p) {
            return false;
        }
        free(p);
        return true;
    }

}

void reportMemory(const char* pszWhen) {
    // Largest single block, by bisection. Bounded above by 1 GiB because the
    // console does not have more than that for an application and an unbounded
    // search would just walk to the ceiling.
    size_t nLo = 0;
    size_t nHi = 1024u * 1024u * 1024u;

    if (CanAlloc(nHi)) {
        nLo = nHi;
    } else {
        while (nHi - nLo > 256u * 1024u) {
            const size_t nMid = nLo + (nHi - nLo) / 2;
            if (CanAlloc(nMid)) {
                nLo = nMid;
            } else {
                nHi = nMid;
            }
        }
    }

    // Total, by taking 8 MiB chunks until refused and then giving them all
    // back. Larger than the biggest single block whenever the heap is
    // fragmented, and the gap between the two is the useful part.
    const size_t kChunk = 8u * 1024u * 1024u;
    const int kMaxChunks = 256;               // 2 GiB ceiling on the walk
    void* chunks[kMaxChunks];
    int nChunks = 0;

    while (nChunks < kMaxChunks) {
        void* p = memalign(kProbeAlign, kChunk);
        if (!p) {
            break;
        }
        chunks[nChunks++] = p;
    }

    const size_t nTotal = (size_t)nChunks * kChunk;

    for (int i = 0; i < nChunks; ++i) {
        free(chunks[i]);
    }

    WHBLogPrintf("HL2U: mem [%s] largest block %u MiB, total in 8 MiB chunks %u MiB",
                 pszWhen ? pszWhen : "",
                 (unsigned int)(nLo / (1024u * 1024u)),
                 (unsigned int)(nTotal / (1024u * 1024u)));
}

namespace {
    // One heap's data range and what it can still hand out. Expanded heaps
    // report their free total and largest block; frame heaps their
    // allocatable size (one number for both). Anything else reads zero.
    void QueryHeap(MEMHeapHandle h, uint32_t& nTotal, uint32_t& nFree, uint32_t* pLargest) {
        nTotal = nFree = 0;
        if (pLargest) {
            *pLargest = 0;
        }
        if (!h) {
            return;
        }
        if (h->tag == MEM_EXPANDED_HEAP_TAG) {
            nTotal = (uint32_t)((uintptr_t)h->dataEnd - (uintptr_t)h->dataStart);
            nFree = MEMGetTotalFreeSizeForExpHeap(h);
            if (pLargest) {
                *pLargest = MEMGetAllocatableSizeForExpHeapEx(h, (int)kProbeAlign);
            }
        } else if (h->tag == MEM_FRAME_HEAP_TAG) {
            nTotal = (uint32_t)((uintptr_t)h->dataEnd - (uintptr_t)h->dataStart);
            nFree = MEMGetAllocatableSizeForFrmHeapEx(h, (int)kProbeAlign);
            if (pLargest) {
                *pLargest = nFree;
            }
        }
    }

    // MEM2 as malloc sees it.
    //
    // MEMGetBaseHeapHandle(MEM2) reads 0 free for the life of the process:
    // wut's start-up (__init_wut_sbrk_heap) takes everything the base heap has
    // as ONE block and malloc grows into it with sbrk. The base heap's free
    // total is therefore a constant 0 and says nothing; the numbers that move
    // are the block's own - how far the break has come, and what newlib holds
    // free below it. The block is the largest one allocated from the base
    // heap, found once by visiting them.
    struct SbrkRegion_t {
        uintptr_t m_nStart;
        uint32_t m_nSize;
    };

    void VisitBlock(void* pBlock, MEMHeapHandle, void* pContext) {
        SbrkRegion_t* r = (SbrkRegion_t*)pContext;
        const uint32_t nSize = MEMGetSizeForMBlockExpHeap(pBlock);
        if (nSize > r->m_nSize) {
            r->m_nSize = nSize;
            r->m_nStart = (uintptr_t)pBlock;
        }
    }

    bool FindSbrkRegion(SbrkRegion_t& r) {
        static SbrkRegion_t s_Region = { 0, 0 };
        static bool s_bSearched = false;
        if (!s_bSearched) {
            s_bSearched = true;
            MEMHeapHandle h = MEMGetBaseHeapHandle(MEM_BASE_HEAP_MEM2);
            if (h && h->tag == MEM_EXPANDED_HEAP_TAG) {
                MEMVisitAllocatedForExpHeap(h, VisitBlock, &s_Region);
            }
            WHBLogPrintf("HL2U: mem: sbrk region at %08x, %u MiB, break now %08x",
                         (unsigned)s_Region.m_nStart,
                         (unsigned)(s_Region.m_nSize >> 20),
                         (unsigned)(uintptr_t)sbrk(0));
        }
        r = s_Region;
        return r.m_nSize != 0;
    }
}

void getMemoryStats(MemoryStats& out) {
    memset(&out, 0, sizeof(out));
    struct mallinfo mi = mallinfo();
    SbrkRegion_t region;
    if (FindSbrkRegion(region)) {
        const uintptr_t nEnd = region.m_nStart + region.m_nSize;
        const uintptr_t nBrk = (uintptr_t)sbrk(0);
        const uint32_t nHeadroom = nEnd > nBrk ? (uint32_t)(nEnd - nBrk) : 0;
        out.mMem2Total = region.m_nSize;
        out.mMem2Free = nHeadroom + (uint32_t)mi.fordblks;
        // The break can still grow by the headroom, and the free chunk at the
        // top of the arena joins it.
        out.mMem2Largest = nHeadroom + (uint32_t)mi.keepcost;
    }
    QueryHeap(MEMGetBaseHeapHandle(MEM_BASE_HEAP_MEM1), out.mMem1Total, out.mMem1Free, NULL);
    QueryHeap(MEMGetBaseHeapHandle(MEM_BASE_HEAP_FG), out.mFGTotal, out.mFGFree, NULL);

    out.mMallocUsed = (uint32_t)mi.uordblks;
    out.mMallocFree = (uint32_t)mi.fordblks;
    out.mMallocArena = (uint32_t)mi.arena;
}

void requestExit() {
    g_bExitRequested = true;
}

bool getTVSize(int& width, int& height) {
    const GX2ColorBuffer* pTV = WHBGfxGetTVColourBuffer();
    if (!pTV || pTV->surface.width == 0 || pTV->surface.height == 0) {
        return false;
    }

    width = (int)pTV->surface.width;
    height = (int)pTV->surface.height;
    return true;
}

void beginFrame() {
    WHBGfxBeginRender();
}

void clearScreens(float r, float g, float b, float a) {
    WHBGfxBeginRenderTV();
    WHBGfxClearColor(r, g, b, a);
    WHBGfxFinishRenderTV();

    WHBGfxBeginRenderDRC();
    WHBGfxClearColor(r, g, b, a);
    WHBGfxFinishRenderDRC();
}

namespace {

// 'H2FD' - so a truncated or misidentified file is caught by the reader rather
// than being decoded as garbage pixels.
const uint32_t kFrameDumpMagic = 0x48324644u;

// Written over the destination before the copy. If it survives, the GPU never
// wrote - which is a completely different fault from the GPU having written
// a black frame, and the two are indistinguishable in the output otherwise.
const uint8_t kFrameDumpSentinel = 0xAB;

char g_szFrameDumpPath[256] = { 0 };
bool g_bFrameDumpPending = false;

// Retile the scanout surface into a linear copy and write it out.
//
// The GX2DrawDone is the important part: the copy is a GPU operation queued
// behind the frame's own draws, and reading the destination before the GPU has
// retired it would capture whatever the allocator left there.
void WriteFrameDump(const char* pszPath) {
    const GX2ColorBuffer* pTV = WHBGfxGetTVColourBuffer();
    if (!pTV || pTV->surface.width == 0 || pTV->surface.height == 0) {
        WHBLogPrintf("HL2U: frame dump skipped, no TV colour buffer.");
        return;
    }

    GX2Surface linear;
    memset(&linear, 0, sizeof(linear));
    linear.dim = GX2_SURFACE_DIM_TEXTURE_2D;
    linear.width = pTV->surface.width;
    linear.height = pTV->surface.height;
    linear.depth = 1;
    linear.mipLevels = 1;
    linear.format = pTV->surface.format;
    linear.aa = GX2_AA_MODE1X;
    linear.use = GX2_SURFACE_USE_TEXTURE;
    linear.tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
    linear.swizzle = 0;
    GX2CalcSurfaceSizeAndAlignment(&linear);

    linear.image = memalign(linear.alignment, linear.imageSize);
    if (!linear.image) {
        WHBLogPrintf("HL2U: frame dump failed, could not allocate %u bytes.",
                     (unsigned)linear.imageSize);
        return;
    }

    memset(linear.image, kFrameDumpSentinel, linear.imageSize);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU, linear.image, linear.imageSize);

    GX2CopySurface(&pTV->surface, 0, 0, &linear, 0, 0);
    GX2Flush();

    // Wait for the copy, then pull the destination out of the GPU's view of
    // memory. Espresso's caches are not coherent with Latte's, so without the
    // invalidate the CPU can read a stale line.
    GX2DrawDone();
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU, linear.image, linear.imageSize);

    // Cheap check over one row rather than the whole surface: a copy that ran
    // at all overwrites the first row, and a copy that did not leaves it whole.
    bool bSentinelIntact = true;
    const uint8_t* pFirstRow = (const uint8_t*)linear.image;
    for (uint32_t i = 0; i < linear.width * 4; ++i) {
        if (pFirstRow[i] != kFrameDumpSentinel) {
            bSentinelIntact = false;
            break;
        }
    }

    if (bSentinelIntact) {
        // Known to happen under Cemu, which keeps render targets in host GPU
        // memory and never writes them back to emulated RAM - so the CPU reads
        // zeroes from a colour buffer the screen is visibly displaying. No
        // readback path can work there, this one or a future ReadPixels.
        // Saying so is worth more than writing a blank file.
        WHBLogPrintf("HL2U: frame dump ABORTED - the GPU never wrote to the "
                     "destination. The colour buffer is not readable from the "
                     "CPU on this target; capture the display instead.");
        free(linear.image);
        return;
    }

    FILE* pFile = fopen(pszPath, "wb");
    if (!pFile) {
        WHBLogPrintf("HL2U: frame dump failed, could not open %s.", pszPath);
        free(linear.image);
        return;
    }

    // width, height, pitch, format - enough for the reader to lay the rows out
    // without assuming this build's surface size.
    const uint32_t header[5] = {
        kFrameDumpMagic,
        linear.width,
        linear.height,
        linear.pitch,
        (uint32_t)linear.format,
    };
    fwrite(header, sizeof(header), 1, pFile);

    // Pitch is in texels and can exceed width, so rows are written one at a
    // time rather than as one block - otherwise the padding shears the image.
    const uint32_t nBytesPerTexel = 4;
    const uint8_t* pRow = (const uint8_t*)linear.image;
    for (uint32_t y = 0; y < linear.height; ++y) {
        fwrite(pRow, nBytesPerTexel * linear.width, 1, pFile);
        pRow += nBytesPerTexel * linear.pitch;
    }

    fclose(pFile);
    free(linear.image);

    WHBLogPrintf("HL2U: frame dump written to %s (%ux%u, pitch %u, format 0x%x).",
                 pszPath, (unsigned)linear.width, (unsigned)linear.height,
                 (unsigned)linear.pitch, (unsigned)linear.format);
}

}  // namespace

void requestFrameDump(const char* pszPath) {
    if (!pszPath || g_bFrameDumpPending) {
        return;
    }

    strncpy(g_szFrameDumpPath, pszPath, sizeof(g_szFrameDumpPath) - 1);
    g_szFrameDumpPath[sizeof(g_szFrameDumpPath) - 1] = '\0';
    g_bFrameDumpPending = true;
}

bool isFrameDumpPending() {
    return g_bFrameDumpPending;
}

void endFrame() {
    // Before the swap: after it, the surface being read is the one the next
    // frame is about to draw into.
    if (g_bFrameDumpPending) {
        WriteFrameDump(g_szFrameDumpPath);
        g_bFrameDumpPending = false;
    }

    WHBGfxFinishRender();
}

}
