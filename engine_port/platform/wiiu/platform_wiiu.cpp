#include "platform_wiiu.h"

#include <whb/gfx.h>
#include <whb/log.h>
#include <coreinit/debug.h>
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

// HL2U: the UDP log sink is the port's own (UdpLogInit below), not WHBLogUdp.
#include <errno.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

// HL2U: the ProcUI section (HOME menu, quit) below.
#include <coreinit/core.h>
#include <coreinit/systeminfo.h>
#include <coreinit/thread.h>
#include <coreinit/title.h>
#include <proc_ui/procui.h>
#include <sndcore2/core.h>
#include <sysapp/launch.h>
#include <coreinit/energysaver.h>  // HL2U: IMDisableDim/APD (holdPowerForTestRun)
#include <coreinit/dynload.h>   // HL2U: RL_LaunchHomebrew (HL2U_RelaunchHomebrew)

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
    HL2U_WriteFatalCrash("pure_virtual", "pure virtual function called");
    HL2U_ExitToSystemMenu("pure_virtual");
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

// HL2U: the debug kit's emergency mode (HL2U_LogSetEmergency). Once set, a
// sink lock that is not free within 200 ms is skipped: the thread holding it
// may be the one that hung or crashed, and the report matters more than a
// torn line.
volatile bool g_bLogEmergency = false;

bool LockLog(OSFastMutex* pMutex) {
    if (!g_bLogEmergency) {
        OSFastMutex_Lock(pMutex);
        return true;
    }
    for (int i = 0; i < 200; ++i) {
        if (OSFastMutex_TryLock(pMutex)) {
            return true;
        }
        OSSleepTicks(OSMillisecondsToTicks(1));
    }
    return false;
}

void UnlockLog(OSFastMutex* pMutex, bool bLocked) {
    if (bLocked) {
        OSFastMutex_Unlock(pMutex);
    }
}

bool IsBreadcrumb(const char* pszMsg) {
    for (const char* p = pszMsg; (p = strstr(p, "HL2U: ")) != NULL; p += 6) {
        const char* pszSub = p + 6;
        if (strncmp(pszSub, "net", 3) == 0 || strncmp(pszSub, "gpu", 3) == 0 ||
            strncmp(pszSub, "watchdog", 8) == 0 || strncmp(pszSub, "crash", 5) == 0 ||
            strncmp(pszSub, "rcon", 4) == 0) {
            return true;
        }
    }
    return strstr(pszMsg, "TRACEINIT") != NULL || strstr(pszMsg, "FATAL") != NULL ||
           strstr(pszMsg, "Sys_Error") != NULL;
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

    HL2U_Crumb(HL2U_CRUMB_ID('S', 'D', 'L', 'k'), (unsigned)o);
    const bool bLocked = LockLog(&g_LogFileMutex);
    // HL2U: not without the lock. Writing unlocked still takes newlib's own
    // FILE lock, which the holder of g_LogFileMutex has too: a watchdog or
    // rcon thread that did that after a hang blocked there for good, so the
    // HANG report stopped after its first line (2026-12-12). Drop the line;
    // the hang dump goes out over its own socket anyway.
    if (!bLocked) {
        HL2U_Crumb(HL2U_CRUMB_ID('S', 'D', 'L', 's'), 0);
        return;
    }
    if (g_pLogFile) {
        HL2U_Crumb(HL2U_CRUMB_ID('S', 'D', 'L', 'w'), (unsigned)o);
        fputs(szLine, g_pLogFile);
        if (o == 0 || szLine[o - 1] != '\n') {
            fputc('\n', g_pLogFile);
        }
        ++g_nLogLinesSinceFlush;
        ++g_nLogLinesSinceSync;
        const OSTime now = OSGetTime();
        if (IsBreadcrumb(szLine) || g_nLogLinesSinceSync >= kLinesPerSync) {
            HL2U_Crumb(HL2U_CRUMB_ID('S', 'D', 'S', 'y'), 0);
            LogFileSyncLocked();
        } else if (g_nLogLinesSinceFlush >= kLinesPerFlush ||
                   OSTicksToMilliseconds(now - g_LogLastSync) >= 1000) {
            HL2U_Crumb(HL2U_CRUMB_ID('S', 'D', 'F', 'l'), 0);
            fflush(g_pLogFile);
            g_nLogLinesSinceFlush = 0;
            g_LogLastSync = now;
        }
    }
    UnlockLog(&g_LogFileMutex, bLocked);
    HL2U_Crumb(HL2U_CRUMB_ID('S', 'D', 'L', 'x'), 0);
}

void CafeLogHandler(const char* pszMsg);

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
    // HL2U: in release builds, hl2u_log.txt is opt-in ("sdlog", "rcon", or
    // "debug" in hl2u_map.txt) to avoid continuous SD fflush/fsync hangs and
    // card wear; any hang or crash still writes sd:/wiiu/hl2u/hl2u_crash.txt.
    // "nosdlog" always suppresses hl2u_log.txt.
    {
        auto hasWord = [](const char* pszText, const char* pszWord) -> bool {
            const size_t n = strlen(pszWord);
            for (const char* p = pszText; (p = strstr(p, pszWord)) != NULL; p += n) {
                const bool bStart = p == pszText || (unsigned char)p[-1] <= ' ';
                const bool bEnd = (unsigned char)p[n] <= ' ';
                if (bStart && bEnd) {
                    return true;
                }
            }
            return false;
        };
        snprintf(szPath, sizeof(szPath), "%s/" HL2U_SD_DIR "/hl2u_map.txt", pszMount);
        char szMap[512] = { 0 };
        if (FILE* fp = fopen(szPath, "r")) {
            szMap[fread(szMap, 1, sizeof(szMap) - 1, fp)] = '\0';
            fclose(fp);
        }
        // Diagnostic: every file call on core 0 (fs_core_wiiu.cpp).
        if (hasWord(szMap, "fscore0")) {
            wiiu::startFsCore0();
        }
#if defined(HL2U_HW_RELEASE)
        // Diagnostic: OSReport as a log sink (CafeLogHandler below).
        if (hasWord(szMap, "cafelog")) {
            WHBAddLogHandler(CafeLogHandler);
            WHBLogPrintf("HL2U: log: cafelog - OSReport is a log sink this run");
        }
#endif
        if (hasWord(szMap, "nosdlog") || strstr(szMap, "nosdlog")) {
            WHBLogPrintf("HL2U: log: nosdlog - no SD log this run");
            return;
        }
#if defined(HL2U_HW_RELEASE)
        if (!hasWord(szMap, "sdlog") && !hasWord(szMap, "rcon") && !hasWord(szMap, "debug")) {
            return;
        }
#endif
    }
    snprintf(szPath, sizeof(szPath), "%s/" HL2U_SD_DIR "/hl2u_log.txt", pszMount);
    snprintf(szPrev, sizeof(szPrev), "%s/" HL2U_SD_DIR "/hl2u_log_prev.txt", pszMount);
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

//------------------------------------------------------------------------------
// The Cafe sink: OSReport, WHBLogCafe's handler with a crumb on each side.
//
// Every whole-console freeze that left a dump of core 1 (docs/HARDWARE_TEST.md
// 8) stopped while a log line was being written, and the line did not reach
// the UDP sink that ran after this one. OSReport ends in the system kernel,
// and nothing shows its output on a retail console, so hardware release builds
// leave it out; "cafelog" in hl2u_map.txt puts it back for a test.
//------------------------------------------------------------------------------
void CafeLogHandler(const char* pszMsg) {
    if (!pszMsg || !pszMsg[0]) {
        return;
    }
    const size_t n = strlen(pszMsg);
    HL2U_Crumb(HL2U_CRUMB_ID('L', 'g', 'C', '0'), (unsigned)n);
    // As WHBLogCafe: a message that ends its line is a format string whose '%'
    // HL2U_LogWrite has doubled; any other is passed as text.
    if (pszMsg[n - 1] == '\n') {
        OSReport(pszMsg);
    } else {
        OSReport("%s\n", pszMsg);
    }
    HL2U_Crumb(HL2U_CRUMB_ID('L', 'g', 'C', '1'), 0);
}

void CloseSdLog() {
    if (!g_pLogFile) {
        return;
    }
    WHBRemoveLogHandler(SdLogHandler);
    const bool bLocked = LockLog(&g_LogFileMutex);
    FILE* pFile = g_pLogFile;
    g_pLogFile = NULL;
    fflush(pFile);
    fclose(pFile);
    UnlockLog(&g_LogFileMutex, bLocked);
}

//------------------------------------------------------------------------------
// The UDP log sink: WHBLogUdp's broadcast to port 4405, made observable.
//
// On the console the UDP stream has stopped partway through start-up (in
// S_Init, right after the AX device and the sound mixer came up) while the
// game, and the SD log, carried on to the menu. WHBLogUdp ignores sendto's
// result, so a socket that stops working goes silent with no trace. This is
// the same broadcast with three differences:
//   - sends are serialised by a mutex; the engine logs from several threads
//     and WHBLog calls its sinks without a lock;
//   - a failed sendto is written to the SD log with its errno and the socket
//     number ("HL2U: log: UDP sendto ..."), the first few times;
//   - the socket is then closed and opened again (at most once a second), so
//     the stream resumes instead of staying dead.
// Under Cemu every broadcast sendto fails (errno 109999), so a Cemu SD log
// shows the first few of these notes; that is the emulator, not the port.
//------------------------------------------------------------------------------
int           g_nUdpSocket = -1;
sockaddr_in   g_UdpAddr;
OSFastMutex   g_UdpMutex;
bool          g_bUdpUp = false;
unsigned      g_nUdpFailures = 0;
unsigned      g_nUdpReopens = 0;
OSTime        g_UdpLastReopen = 0;

bool UdpOpenLocked() {
    const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0) {
        return false;
    }
    int nOne = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, &nOne, sizeof(nOne));
    g_nUdpSocket = s;
    return true;
}

void UdpLogHandler(const char* pszMsg) {
    if (!pszMsg) {
        return;
    }
    const bool bLocked = LockLog(&g_UdpMutex);
    if (g_nUdpSocket < 0) {
        // Dead since a failed send; try again at most once a second.
        if (OSTicksToMilliseconds(OSGetTime() - g_UdpLastReopen) < 1000) {
            UnlockLog(&g_UdpMutex, bLocked);
            return;
        }
        g_UdpLastReopen = OSGetTime();
        if (!UdpOpenLocked()) {
            UnlockLog(&g_UdpMutex, bLocked);
            return;
        }
        ++g_nUdpReopens;
        if (g_nUdpReopens <= 8 || (g_nUdpReopens % 1000) == 0) {
            char szNote[160];
            snprintf(szNote, sizeof(szNote),
                     "HL2U: log: UDP socket reopened as %d (reopen %u, %u failed sends so far)",
                     g_nUdpSocket, g_nUdpReopens, g_nUdpFailures);
            // Straight to the SD sink: WHBLogWrite would come back here.
            SdLogHandler(szNote);
        }
    }
    HL2U_Crumb(HL2U_CRUMB_ID('L', 'g', 'U', '0'), (unsigned)strlen(pszMsg));
    const int r = sendto(g_nUdpSocket, pszMsg, strlen(pszMsg), 0, (sockaddr*)&g_UdpAddr,
                         sizeof(g_UdpAddr));
    HL2U_Crumb(HL2U_CRUMB_ID('L', 'g', 'U', '1'), (unsigned)r);
    if (r < 0) {
        const int nErr = errno;
        ++g_nUdpFailures;
        if (g_nUdpFailures <= 8 || (g_nUdpFailures % 1000) == 0) {
            char szNote[160];
            snprintf(szNote, sizeof(szNote),
                     "HL2U: log: UDP sendto on socket %d failed (errno %d, %u failures) - "
                     "closing it, will reopen",
                     g_nUdpSocket, nErr, g_nUdpFailures);
            SdLogHandler(szNote);
        }
        close(g_nUdpSocket);
        g_nUdpSocket = -1;
        g_UdpLastReopen = OSGetTime();
    }
    UnlockLog(&g_UdpMutex, bLocked);
}

void UdpLogInit() {
    OSFastMutex_Init(&g_UdpMutex, "hl2u_udplog");
    memset(&g_UdpAddr, 0, sizeof(g_UdpAddr));
    g_UdpAddr.sin_family = AF_INET;
    g_UdpAddr.sin_port = htons(4405);
    g_UdpAddr.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    OSFastMutex_Lock(&g_UdpMutex);
    const bool bOpen = UdpOpenLocked();
    OSFastMutex_Unlock(&g_UdpMutex);
    if (bOpen) {
        g_bUdpUp = true;
        WHBAddLogHandler(UdpLogHandler);
    }
}

void UdpLogDeinit() {
    if (!g_bUdpUp) {
        return;
    }
    WHBRemoveLogHandler(UdpLogHandler);
    const bool bLocked = LockLog(&g_UdpMutex);
    if (g_nUdpSocket >= 0) {
        close(g_nUdpSocket);
        g_nUdpSocket = -1;
    }
    UnlockLog(&g_UdpMutex, bLocked);
    g_bUdpUp = false;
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
    const bool bLocked = LockLog(&g_LogFileMutex);
    if (!bLocked) {
        return;     // HL2U: as SdLogHandler - never the FILE without the mutex
    }
    if (g_pLogFile) {
        HL2U_Crumb(HL2U_CRUMB_ID('S', 'D', 'S', 'y'), 1);
        LogFileSyncLocked();
    }
    UnlockLog(&g_LogFileMutex, bLocked);
}

extern "C" void HL2U_LogSetEmergency(void) {
    g_bLogEmergency = true;
}

// HL2U: the watchdog's hang report sets emergency mode; when the main thread
// recovers (a long level load, not a hang) it is cleared again, so the log
// takes its locks normally and an ordinary exit runs the engine's audio stop.
extern "C" void HL2U_LogClearEmergency(void) {
    g_bLogEmergency = false;
}

//------------------------------------------------------------------------------
// HL2U: ProcUI - the HOME button menu, the foreground cycle, and leaving.
//
// The console runs one foreground app, and it talks to it through ProcUI's
// message queue, which only moves when the app's main thread pumps it
// (ProcUIProcessMessages; PumpProcUI below). On the engine path that is
// CGame::DispatchAllStoredGameMessages, once a frame from CEngineAPI's
// PumpMessages, and V_RenderVGuiOnly, once a loading-screen frame - before
// those hooks nothing pumped it once CEngineAPI::Run had the frame loop, so
// HOME was never even seen: the OS queues the request and waits for a pump.
// A pump while the
// app owns the foreground returns at once; one that receives "release" runs
// the RELEASE callbacks (WHBGfx's frees the TV/DRC scan, colour and depth
// buffers in MEM1 and the foreground bucket), acknowledges, and then BLOCKS
// in the background - the HOME menu is up - until "acquire" (WHBGfx's
// callback reallocates the same buffers into the same structs) or "exit".
//
// So the game pauses by not returning from the pump. What has to survive is
// everything outside WHBGfx's MEM1/foreground buffers; this port allocates
// all of its own GPU memory from MEM2 (malloc/memalign - textures, render
// targets, shaders, the D24S8 back-buffer depth of gx2_framebuffer.cpp), so
// none of it moves. The colour/depth images' contents are lost, which is
// fine: every frame redraws them, and every frame starts with
// WHBGfxBeginRenderTV's GX2SetContextState, which reloads all the shadowed
// GPU registers. The pump runs between frames, never inside one.
//
// Leaving (HL2U_ExitToSystemMenu): an app may not just return from main or
// _exit while it owns the foreground - it must ask the OS for the menu
// (SYSLaunchMenu), keep pumping until the release/exit cycle has run, and
// only then shut WHBGfx/ProcUI down and end the process. Doing it the other
// way round (WHBGfxShutdown freeing scan buffers the display still reads, a
// process exit with the foreground held) froze or crashed the console. The
// engine's own teardown is skipped altogether, as Valve's Xbox 360 build did
// in quit_x360 (host_cmd.cpp): nothing in it is needed to leave, and the
// half of it that touches the GPU would run after the foreground is gone.
//
// Every step logs "HL2U: procui: ..." and pushes the SD log to the card, so
// a crash on hardware shows how far it got.
//------------------------------------------------------------------------------
namespace {

OSThread*     g_pMainThread = NULL;     // the thread that ran wiiu::init
bool          g_bFromHBL = false;       // WHBProcInit's own test (below)
bool          g_bProcUIDone = false;    // ProcUIShutdown has run
bool          g_bHBLStop = false;       // HOME under HBL: exit
volatile bool g_bExitInProgress = false;
const char*   g_pszExitPending = NULL;  // an exit asked for off the main thread
OSTime        g_ReleaseTime = 0;
unsigned      g_nForegroundCycles = 0;

void (*g_pfnReleaseHook)() = NULL;
void (*g_pfnAcquireHook)() = NULL;
void (*g_pfnQuitHook)() = NULL;

// HL2U: the exit's GX2-side-first hook (setGX2CoreHooks, platform_wiiu.h).
void (*g_pfnCoreEnterHook)() = NULL;
void (*g_pfnCoreLeaveHook)() = NULL;
uint32_t g_nMainCore = 1;           // the core the main thread started on: ProcUI's and GX2's
OSThread* g_pDefaultThread = NULL;  // the app's default core-1 thread (wiiu::init)

bool OnMainThread() {
    return g_pMainThread && OSGetCurrentThread() == g_pMainThread;
}

// HL2U: the thread that pumps ProcUI and runs the exit's GX2 half: the main
// thread, or with core2main the GX2 servant (the default thread).
bool OnProcUIThread() {
    return wiiu::servantActive() ? wiiu::onServant() : OnMainThread();
}

// The titles WHBProcInit treats as the Homebrew Launcher (the HBL channel and
// the three Mii Maker regions it runs from). There WHBProc turns the HOME
// menu off (OSEnableHomeButtonMenu(FALSE)), HOME means "exit", and leaving is
// SYSRelaunchTitle (WHBProcShutdown) instead of SYSLaunchMenu.
bool IsHBLTitle(uint64_t nTitle) {
    return nTitle == 0x0005000013374842ull ||
           nTitle == 0x000500101004A000ull ||
           nTitle == 0x000500101004A100ull ||
           nTitle == 0x000500101004A200ull;
}

uint32_t ProcReleaseCallback(void*) {
    g_ReleaseTime = OSGetTime();
    wiiu::watchdogPause(true);   // HL2U: the pump blocks in the background
    HL2U_LogPrintf("HL2U: procui: release foreground (HOME menu or exit): pausing audio; "
                   "WHBGfx frees its MEM1/foreground buffers\n");
    if (g_pfnReleaseHook) {
        g_pfnReleaseHook();
    }
    HL2U_LogFlush();
    return 0;
}

uint32_t ProcAcquireCallback(void*) {
    ++g_nForegroundCycles;
    HL2U_LogPrintf("HL2U: procui: acquire foreground (cycle %u, %u ms in the background): "
                   "WHBGfx reallocates its buffers; resuming audio\n",
                   g_nForegroundCycles,
                   g_ReleaseTime ? (unsigned)OSTicksToMilliseconds(OSGetTime() - g_ReleaseTime) : 0u);
    if (g_pfnAcquireHook) {
        g_pfnAcquireHook();
    }
    wiiu::watchdogPause(false);
    HL2U_LogFlush();
    return 0;
}

uint32_t ProcExitCallback(void*) {
    HL2U_LogPrintf("HL2U: procui: exit message from the OS\n");
    HL2U_LogFlush();
    return 0;
}

uint32_t ProcHomeDeniedCallback(void*) {
    HL2U_LogPrintf("HL2U: procui: HOME pressed while the HOME button menu is disabled%s\n",
                   g_bFromHBL ? " (Homebrew Launcher: HOME means exit)" : "");
    if (g_bFromHBL) {
        // WHBProc's own callback does WHBProcStopRunning; PumpProcUI, which
        // does not go through WHBProcIsRunning, reads this instead.
        g_bHBLStop = true;
    }
    return 0;
}

void RegisterProcCallbacks() {
    g_pMainThread = OSGetCurrentThread();
    g_nMainCore = OSGetCoreId();
    const uint64_t nTitle = OSGetTitleID();
    g_bFromHBL = IsHBLTitle(nTitle);
    // After WHBProcInit (ProcUIInitEx); WHBGfxInit adds its own release and
    // acquire callbacks (priority 100) beside these. Their relative order is
    // not load-bearing: the audio hooks touch no GPU memory.
    ProcUIRegisterCallback(PROCUI_CALLBACK_RELEASE, ProcReleaseCallback, NULL, 200);
    ProcUIRegisterCallback(PROCUI_CALLBACK_ACQUIRE, ProcAcquireCallback, NULL, 50);
    ProcUIRegisterCallback(PROCUI_CALLBACK_EXIT, ProcExitCallback, NULL, 200);
    ProcUIRegisterCallback(PROCUI_CALLBACK_HOME_BUTTON_DENIED, ProcHomeDeniedCallback, NULL, 200);
    HL2U_LogPrintf("HL2U: procui: up; title %08x%08x%s, HOME button menu %s, main thread %p core %u\n",
                   (unsigned)(nTitle >> 32), (unsigned)nTitle,
                   g_bFromHBL ? " (Homebrew Launcher)" : "",
                   OSIsHomeButtonMenuEnabled() ? "enabled" : "DISABLED",
                   (void*)g_pMainThread, (unsigned)OSGetCoreId());
}

void EndProcUI(const char* pszWhy) {
    g_bProcUIDone = true;
    WHBProcStopRunning();
    ProcUIShutdown();
    HL2U_LogPrintf("HL2U: procui: %s; ProcUI shut down\n", pszWhy);
    HL2U_LogFlush();
}

// One pump: WHBProcIsRunning's body, with one difference. WHBProcIsRunning
// answers RELEASE_FOREGROUND with ProcUIDrawDoneRelease and returns, so the
// caller draws one more frame - after WHBGfx's release callback has already
// freed the TV/DRC buffers that frame renders into. Here the release is
// acknowledged and the queue pumped again at once, which is where the app
// sits in the background, so nothing draws between the two. Main thread only.
// False once ProcUI has ended (exit), and from then on, without pumping.
bool PumpProcUI() {
    if (g_bProcUIDone) {
        return false;
    }
    if (g_bHBLStop) {
        EndProcUI("HOME under the Homebrew Launcher");
        return false;
    }
    for (;;) {
        const ProcUIStatus status = ProcUIProcessMessages(TRUE);
        if (status == PROCUI_STATUS_EXITING) {
            EndProcUI("EXITING");
            return false;
        }
        if (status == PROCUI_STATUS_RELEASE_FOREGROUND) {
            HL2U_LogPrintf("HL2U: procui: foreground released (ProcUIDrawDoneRelease); "
                           "in the background until the OS gives it back\n");
            HL2U_LogFlush();
            ProcUIDrawDoneRelease();
            continue;
        }
        return true;
    }
}

// HL2U: what asks the OS for the foreground: SYSLaunchMenu, or the RPX
// loader's relaunch (HL2U_RelaunchHomebrew). Returns false if it could not.
typedef bool (*LaunchFn)();
bool LaunchMenu() {
    SYSLaunchMenu();
    return true;
}

// Release the foreground the way the OS wants it gone, from the main thread
// (or the debug kit's exit thread on the main core, HL2U_EmergencyExit).
// Ends with ProcUI shut down. WHBGfx is still to be shut down by the caller.
void LeaveForeground(const char* pszWhy, LaunchFn pfnLaunch = LaunchMenu) {
    if (g_bProcUIDone) {
        HL2U_LogPrintf("HL2U: procui: quit (%s): the OS already ended ProcUI\n", pszWhy);
        HL2U_LogFlush();
        return;
    }
    if (g_bFromHBL) {
        // WHBProc's HBL exit: stop, let WHBProcIsRunning shut ProcUI down,
        // and WHBProcShutdown relaunches the launcher.
        HL2U_LogPrintf("HL2U: procui: quit (%s): Homebrew Launcher - WHBProcStopRunning\n", pszWhy);
        HL2U_LogFlush();
        EndProcUI("quit under the Homebrew Launcher");
        return;
    }
    HL2U_LogPrintf("HL2U: procui: quit (%s): %s; pumping ProcUI until EXITING\n", pszWhy,
                   pfnLaunch == LaunchMenu ? "SYSLaunchMenu" : "relaunch");
    HL2U_LogFlush();
    if (!pfnLaunch()) {
        SYSLaunchMenu();
    }
    const OSTime start = OSGetTime();
    OSTime lastLog = start;
    while (PumpProcUI()) {
        OSSleepTicks(OSMillisecondsToTicks(5));
        // The console releases the foreground well inside a second (the
        // pump then blocks in the background until EXITING, so this loop
        // stops counting). Cemu has no system menu - SYSLaunchMenu is an
        // unimplemented import there and nothing ever arrives - so after a
        // while, end ProcUI here and exit anyway.
        if (OSTicksToMilliseconds(OSGetTime() - start) >= 5000) {
            HL2U_LogPrintf("HL2U: procui: quit (%s): no foreground release 5 s after "
                           "SYSLaunchMenu (an emulator without a system menu?); "
                           "ending ProcUI in the foreground\n", pszWhy);
            EndProcUI("no release");
            break;
        }
        if (OSTicksToMilliseconds(OSGetTime() - lastLog) >= 1000) {
            lastLog = OSGetTime();
            HL2U_LogPrintf("HL2U: procui: quit (%s): still waiting for EXITING after %u ms "
                           "(in foreground: %s)\n", pszWhy,
                           (unsigned)OSTicksToMilliseconds(lastLog - start),
                           ProcUIInForeground() ? "yes" : "no");
            HL2U_LogFlush();
        }
    }
    HL2U_LogPrintf("HL2U: procui: quit (%s): ProcUI exit cycle done after %u ms\n", pszWhy,
                   (unsigned)OSTicksToMilliseconds(OSGetTime() - start));
    HL2U_LogFlush();
}

void RunExit(const char* pszWhy, bool bGpuHung, LaunchFn pfnLaunch) __attribute__((noreturn));

} // namespace

extern "C" void HL2U_ExitToSystemMenu(const char* pszWhy) {
    if (!pszWhy) {
        pszWhy = "exit";
    }

    if (!g_pMainThread) {
        // Before wiiu::init: no ProcUI to leave through.
        _exit(1);
    }

    if (!OnMainThread()) {
        // ProcUI is the main thread's. Leave the request for its next pump
        // and stop this thread here, where it can do no more harm.
        HL2U_LogPrintf("HL2U: procui: quit (%s) asked on thread %p, not the main thread; "
                       "parking it until the main thread's next pump exits\n",
                       pszWhy, (void*)OSGetCurrentThread());
        HL2U_LogFlush();
        if (!g_pszExitPending) {
            g_pszExitPending = pszWhy;
        }
        for (;;) {
            OSSleepTicks(OSSecondsToTicks(1));
        }
    }

    RunExit(pszWhy, false, LaunchMenu);
}

namespace {

// HL2U: wiiu::holdPowerForTestRun's state - which of screen dimming and auto
// power-off it turned off, so the exit puts exactly those back.
bool g_bTestRunDimOff = false;
bool g_bTestRunAPDOff = false;

void RestoreTestRunPower() {
    if (g_bTestRunDimOff) {
        IMEnableDim();
        g_bTestRunDimOff = false;
    }
    if (g_bTestRunAPDOff) {
        IMEnableAPD();
        g_bTestRunAPDOff = false;
    }
}

} // namespace

namespace {

// HL2U: the exit itself, on whatever thread calls it (the main thread, or
// the debug kit's exit thread on the main core). bGpuHung: a hang report
// found the GPU not retiring, so nothing here may wait for it.
void RunExitTail(const char* pszWhy, bool bGpuHung, LaunchFn pfnLaunch) __attribute__((noreturn));

// HL2U: core2main - the exit's GX2/ProcUI half, forwarded to the servant.
struct ExitArgs_t {
    const char* m_pszWhy;
    bool m_bGpuHung;
    LaunchFn m_pfnLaunch;
};
ExitArgs_t g_ExitArgs;

uint32_t RunExitTailOnServant(uint32_t) {
    if (g_bLogEmergency) {
        // The debug kit's exit thread (core 2) suspended the engine thread;
        // the MatQueue thread shares this core and is not running now, so a
        // suspend takes effect at once.
        wiiu::debugSuspendRenderThread();
    }
    RunExitTail(g_ExitArgs.m_pszWhy, g_ExitArgs.m_bGpuHung, g_ExitArgs.m_pfnLaunch);
}

// HL2U: the exit itself, on whatever thread calls it (the main thread, or
// the debug kit's exit thread). bGpuHung: a hang report found the GPU not
// retiring, so nothing here may wait for it.
void RunExit(const char* pszWhy, bool bGpuHung, LaunchFn pfnLaunch) {
    if (g_bExitInProgress) {
        // Something failed inside the exit itself; just end the process.
        HL2U_LogPrintf("HL2U: procui: quit (%s) re-entered during the exit; _exit now\n", pszWhy);
        HL2U_LogFlush();
        _exit(1);
    }
    g_bExitInProgress = true;
    wiiu::watchdogPause(true);
    RestoreTestRunPower();

    HL2U_LogPrintf("HL2U: procui: quit (%s): begin%s%s\n", pszWhy,
                   bGpuHung ? " (GPU hung: no GPU waits)" : "",
                   wiiu::servantActive() && !wiiu::onServant() ? " (core2main: the GX2/ProcUI half "
                                                                 "runs on the servant)" : "");
    HL2U_LogFlush();

    // HL2U: everything from GX2DrawDone on (ProcUI, WHBGfxShutdown) belongs
    // on the main core with nothing else drawing. On the main thread with a
    // queued material system the MatQueue thread may be mid-frame: the
    // engine's hook takes the material system's lock (waits for the queue),
    // and it is never released. The emergency exit suspends both engine
    // threads instead.
    if (OnMainThread() && !g_bLogEmergency) {
        if (g_pfnCoreEnterHook) {
            g_pfnCoreEnterHook();
        }
    }

    // 1. Audio: the engine's device stops its voices, then AX goes down.
    // HL2U: not the engine's half in an emergency exit - it takes the sound
    // system's locks, which the hung or crashed thread may hold.
    if (g_pfnQuitHook && !g_bLogEmergency) {
        g_pfnQuitHook();
    }
    if (AXIsInit()) {
        AXQuit();
    }
    HL2U_LogPrintf("HL2U: procui: quit (%s): audio stopped\n", pszWhy);
    HL2U_LogFlush();

    if (wiiu::servantActive() && !wiiu::onServant()) {
        if (g_bLogEmergency) {
            wiiu::servantSetEmergency();
        }
        g_ExitArgs.m_pszWhy = pszWhy;
        g_ExitArgs.m_bGpuHung = bGpuHung;
        g_ExitArgs.m_pfnLaunch = pfnLaunch;
        wiiu::runOnServant(RunExitTailOnServant, 0);
        for (;;) {     // not reached: the servant ends the process
            OSSleepTicks(OSSecondsToTicks(1));
        }
    }
    RunExitTail(pszWhy, bGpuHung, pfnLaunch);
}

void RunExitTail(const char* pszWhy, bool bGpuHung, LaunchFn pfnLaunch) {
    // 2. The GPU finishes what it has - unless the OS has already taken
    // the foreground (an exit from the HOME menu), and the GPU with it.
    if (!g_bProcUIDone && !bGpuHung) {
        GX2DrawDone();
        HL2U_LogPrintf("HL2U: procui: quit (%s): GPU idle\n", pszWhy);
        HL2U_LogFlush();
    }

    // 3. The foreground goes back to the OS (SYSLaunchMenu -> release -> exit).
    LeaveForeground(pszWhy, pfnLaunch);

    // 4. Then, with nothing on screen of ours, the libraries. GX2Shutdown
    // waits for the GPU, so a hung one is left to the process exit.
    if (!bGpuHung) {
        WHBGfxShutdown();
        HL2U_LogPrintf("HL2U: procui: quit (%s): WHBGfx shut down\n", pszWhy);
    }
    WHBProcShutdown();
    HL2U_LogPrintf("HL2U: procui: quit (%s): ending the process\n", pszWhy);
    CloseSdLog();
    UdpLogDeinit();
    WHBRemoveLogHandler(CafeLogHandler);

    // _exit skips the C++ global destructors (Valve's statics, never shut
    // down) and goes on to wut's own fini - sockets, devoptab, newlib - and
    // coreinit's exit, which is what returning from main does after them.
    _exit(0);
}

// HL2U: HL2U_RelaunchHomebrew's launcher: Aroma's RPX loader, looked up at
// run time (the module is "homebrew_rpx_loader", librpxloader's
// RPXLoader_LaunchHomebrew is a thin wrapper over its RL_LaunchHomebrew).
typedef int (*RLLaunchHomebrewFn)(const char* pszBundlePath);
RLLaunchHomebrewFn g_pfnRLLaunch = NULL;
char g_szRelaunchPath[256] = { 0 };

bool LaunchHomebrew() {
    const int nStatus = g_pfnRLLaunch ? g_pfnRLLaunch(g_szRelaunchPath) : -1;
    HL2U_LogPrintf("HL2U: procui: RL_LaunchHomebrew(%s) = %d%s\n", g_szRelaunchPath, nStatus,
                   nStatus == 0 ? "" : " - falling back to SYSLaunchMenu");
    HL2U_LogFlush();
    return nStatus == 0;
}

} // namespace

extern "C" void HL2U_EmergencyExit(const char* pszWhy, int bGpuHung) {
    if (!pszWhy) {
        pszWhy = "emergency";
    }
    HL2U_LogSetEmergency();
    if (!g_pMainThread) {
        _exit(1);
    }
    RunExit(pszWhy, bGpuHung != 0, LaunchMenu);
}

extern "C" int HL2U_RelaunchHomebrew(const char* pszSdPath) {
    if (!pszSdPath || !pszSdPath[0] || !OnMainThread() || g_bExitInProgress) {
        return 0;
    }
    OSDynLoad_Module hModule = NULL;
    void* pfn = NULL;
    if (OSDynLoad_Acquire("homebrew_rpx_loader", &hModule) != OS_DYNLOAD_OK ||
        OSDynLoad_FindExport(hModule, OS_DYNLOAD_EXPORT_FUNC, "RL_LaunchHomebrew", &pfn) !=
            OS_DYNLOAD_OK || !pfn) {
        HL2U_LogPrintf("HL2U: procui: relaunch %s: Aroma's RPX loader (homebrew_rpx_loader / "
                       "RL_LaunchHomebrew) is not there; not leaving\n", pszSdPath);
        return 0;
    }
    g_pfnRLLaunch = (RLLaunchHomebrewFn)pfn;
    strncpy(g_szRelaunchPath, pszSdPath, sizeof(g_szRelaunchPath) - 1);
    RunExit("relaunch", false, LaunchHomebrew);
    return 1;
}

namespace {

// HL2U: core2main - one ProcUI pump, on the servant (forwarded).
uint32_t PumpProcUIOnServant(uint32_t) {
    return PumpProcUI() ? 1u : 0u;
}

} // namespace

extern "C" void HL2U_ProcessSystemMessages(void) {
    if (!OnMainThread() || g_bExitInProgress) {
        return;
    }
    // HL2U: the debug kit - the watchdog's heartbeat, and the remote
    // console's queued commands run here, on the main thread.
    wiiu::debugHeartbeat();
    wiiu::pumpRemoteCommands();

    // HL2U: core2main - this is the engine thread on core 2. ProcUI is
    // pumped on the servant (core 1), the whole pump forwarded: in the
    // foreground it returns at once; a release blocks it (and this thread)
    // in the background until the OS gives the foreground back. With a
    // queued material system the engine's release hook first waits for the
    // MatQueue thread to finish the frames already handed to it
    // (engine_launcher.cpp); nothing new is queued while this thread waits.
    if (wiiu::servantActive() && !wiiu::onServant()) {
        if (g_pszExitPending) {
            HL2U_ExitToSystemMenu(g_pszExitPending);
        }
        if (!wiiu::runOnServant(PumpProcUIOnServant, 0)) {
            HL2U_ExitToSystemMenu("OS exit");
        }
        return;
    }

    if (g_pszExitPending) {
        HL2U_ExitToSystemMenu(g_pszExitPending);
    }
    if (!PumpProcUI()) {
        // "Close software" from the HOME menu, or the power button.
        HL2U_ExitToSystemMenu("OS exit");
    }
}

namespace wiiu {

void setForegroundHooks(void (*pfnRelease)(), void (*pfnAcquire)(), void (*pfnQuit)()) {
    g_pfnReleaseHook = pfnRelease;
    g_pfnAcquireHook = pfnAcquire;
    g_pfnQuitHook = pfnQuit;
}

void setGX2CoreHooks(void (*pfnEnter)(), void (*pfnLeave)()) {
    g_pfnCoreEnterHook = pfnEnter;
    g_pfnCoreLeaveHook = pfnLeave;
}

void setEngineMainThread(OSThread* pThread) {
    HL2U_LogPrintf("HL2U: procui: main thread is now %p (was %p); ProcUI stays on the default "
                   "thread %p, core %u\n", (void*)pThread, (void*)g_pMainThread,
                   (void*)g_pDefaultThread, (unsigned)g_nMainCore);
    g_pMainThread = pThread;
    debugSetMainThread(pThread);
}

void holdPowerForTestRun(const char* pszWhy) {
    uint32_t nDim = 0, nAPD = 0;
    const IMError eDimQ = IMIsDimEnabled(&nDim);
    const IMError eAPDQ = IMIsAPDEnabled(&nAPD);
    if (eDimQ == 0 && nDim && IMDisableDim() == 0) {
        g_bTestRunDimOff = true;
    }
    if (eAPDQ == 0 && nAPD && IMDisableAPD() == 0) {
        g_bTestRunAPDOff = true;
    }
    HL2U_LogPrintf("HL2U: power: test run (%s): screen dimming %s, auto power-off %s "
                   "until exit\n", pszWhy,
                   g_bTestRunDimOff ? "off" : (eDimQ ? "unknown" : "already off"),
                   g_bTestRunAPDOff ? "off" : (eAPDQ ? "unknown" : "already off"));
}

bool moveCurrentThreadToCore(uint32_t nCore) {
    static const uint32_t s_aAffinity[3] = {
        OS_THREAD_ATTRIB_AFFINITY_CPU0, OS_THREAD_ATTRIB_AFFINITY_CPU1,
        OS_THREAD_ATTRIB_AFFINITY_CPU2 };
    if (nCore > 2) {
        return false;
    }
    OSThread* pSelf = OSGetCurrentThread();
    if (OSGetCoreId() == nCore) {
        return true;
    }
    // HL2U: never for the default core-1 thread - OSSetThreadAffinity on it
    // froze the whole console 3 times out of 3 (2026-12-11, hl2u_coremove_
    // selftest). Cemu moves it happily, which proves nothing.
    if (pSelf == g_pDefaultThread || pSelf == OSGetDefaultThread(1)) {
        static bool s_bLogged = false;
        if (!s_bLogged) {
            s_bLogged = true;
            HL2U_LogPrintf("HL2U: core move to %u REFUSED for the default core-1 thread %p (its "
                           "OSSetThreadAffinity freezes the console); it stays on core %u\n",
                           (unsigned)nCore, (void*)pSelf, (unsigned)OSGetCoreId());
        }
        return false;
    }
    OSSetThreadAffinity(pSelf, s_aAffinity[nCore]);
    // OSSetThreadAffinity reschedules; a yield (equal priority) and, failing
    // that, short sleeps make the scheduler put the thread on its core.
    for (int i = 0; i < 64 && OSGetCoreId() != nCore; ++i) {
        if (i < 8) {
            OSYieldThread();
        } else {
            OSSleepTicks(OSMicrosecondsToTicks(200));
        }
    }
    const bool bOk = OSGetCoreId() == nCore;
    if (bOk && pSelf == g_pMainThread) {
        debugMainThreadMoved(nCore);
    }
    return bOk;
}

bool init() {
    // Two log sinks, because they cover different test environments and
    // WHBLog fans out to every registered one:
    //   Cafe  - OSReport; visible in Cemu's log window, invisible on hardware
    //           without a debugger. Not in hardware release builds
    //           (CafeLogHandler above).
    //   UDP   - broadcasts on port 4405; on real hardware this is the only way
    //           to see any of this output live. Watch it with devkitPro's
    //           udplogserver (see docs/TESTING.md). The port's own sink
    //           (UdpLogInit), which reports and recovers from failed sends.
    // HL2U: and a third, the SD card file (OpenSdLog above), which needs no
    // listener and survives a hang. Port text that used to call OSReport
    // directly goes through HL2U_LogWrite now, so all three see everything.
    g_pDefaultThread = OSGetCurrentThread();
#if !defined(HL2U_HW_RELEASE)
    WHBAddLogHandler(CafeLogHandler);
#endif
    UdpLogInit();
    WHBProcInit();
    OpenSdLog();
    RegisterProcCallbacks();   // HL2U: ProcUI section above
    debugKitInit();            // HL2U: remote console, watchdog, crash handler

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

namespace {
uint32_t ShutdownOnServant(uint32_t) {
    wiiu::shutdown();
    return 0;
}
}

void shutdown() {
    // HL2U: core2main - ProcUI and WHBGfx are the servant's.
    if (servantActive() && !onServant()) {
        runOnServant(ShutdownOnServant, 0);
        return;
    }
    WHBLogPrintf("HL2U: WiiU platform layer shutting down.");
    RestoreTestRunPower();
    // HL2U: give the foreground back first (SYSLaunchMenu and the ProcUI
    // exit cycle) unless the OS has already taken it; shutting WHBGfx down
    // and returning from main while still in the foreground does not get
    // the console back to its menu. The ProcUI section above.
    if (OnProcUIThread()) {
        g_bExitInProgress = true;
        LeaveForeground("shutdown");
    }
    WHBGfxShutdown();
    WHBProcShutdown();
    CloseSdLog();
    UdpLogDeinit();
    WHBRemoveLogHandler(CafeLogHandler);
}

static bool g_bExitRequested = false;

bool isRunning() {
    // Two ways to stop: the OS asking (HOME menu, an eject) and the app
    // asking. gameui's Quit button is the second - without it that button
    // does nothing and looks broken, which is worse than not having it.
    // HL2U: through PumpProcUI, which remembers that ProcUI has ended rather
    // than pump a queue that WHBProcIsRunning has already shut down.
    // HL2U: the port's own loop has no HL2U_ProcessSystemMessages; this is
    // its once-a-frame main-thread point for the debug kit.
    debugHeartbeat();
    pumpRemoteCommands();
    return PumpProcUI() && !g_bExitRequested;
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

    onFrameComplete();   // HL2U: debug kit screenshots (screenshot_wiiu.cpp)
    WHBGfxFinishRender();
}

}

//------------------------------------------------------------------------------
// HL2U: the off-main-thread watch (platform_wiiu.h, HL2U_NoteOffMainThread).
// host_thread_mode (docs/RENDERER.md 17) runs the server frame on a job
// worker. A few engine entry points that are main-thread-only by design
// (material and texture lookup, model loads) call this when they are reached
// from another thread; the first kMaxOffMainLogged distinct (what, thread)
// pairs are logged with the name, every call is counted (the perf line's
// "offm"). Nothing is stopped: it is evidence for the test campaign.
//------------------------------------------------------------------------------
namespace {
const unsigned kMaxOffMainLogged = 32;
volatile uint32_t s_nOffMain = 0;
volatile uint32_t s_nOffMainLogged = 0;
}

extern "C" void HL2U_NoteOffMainThread(const char* pszWhat, const char* pszName) {
    if (OnMainThread()) {
        return;
    }
    __sync_add_and_fetch(&s_nOffMain, 1);
    if (s_nOffMainLogged >= kMaxOffMainLogged) {
        return;
    }
    if (__sync_add_and_fetch(&s_nOffMainLogged, 1) > kMaxOffMainLogged) {
        return;
    }
    OSThread* pSelf = OSGetCurrentThread();
    const char* pszThread = OSGetThreadName(pSelf);
    HL2U_LogPrintf("HL2U: offmain: %s '%s' from thread %p '%s' on core %u%s\n",
                   pszWhat ? pszWhat : "?", pszName ? pszName : "", (void*)pSelf,
                   pszThread ? pszThread : "?", (unsigned)OSGetCoreId(),
                   s_nOffMainLogged == kMaxOffMainLogged ? " (last one logged; the rest are counted)" : "");
}

extern "C" unsigned int HL2U_OffMainThreadCount(void) {
    return s_nOffMain;
}
