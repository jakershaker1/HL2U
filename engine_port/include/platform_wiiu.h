#pragma once

#include <stdint.h>

//------------------------------------------------------------------------------
// The tallest back buffer the port renders into: 720 or 1080. THE switch for
// render resolution - nothing else hardcodes one.
//
// GX2's TV *render* mode is independent of the TV's *scan* mode: a 1280x720
// buffer set with GX2_TV_RENDER_MODE_WIDE_720P is scaled to a 1080 output by
// the console. WHBGfxInit() picks its render mode from
// GX2GetSystemTVScanMode() and cannot be told otherwise, so the port answers
// that one call for it (__wrap_GX2GetSystemTVScanMode, platform_wiiu.cpp):
// with 720 here a 1080i/1080p console reports 720p, and WHBGfx builds its scan
// buffer, colour buffer and depth buffer at 1280x720. With 1080 the call
// passes through and the back buffer follows the console (1920x1080 on a 1080
// output). A 480 console renders 854x480 either way.
//
// 720 is the default because it is what the hardware realistically sustains
// for HL2 and it nearly halves the full-frame render targets
// (docs/RENDERER.md sections 3.5 and 8.6). Override with
// -DHL2U_RENDER_HEIGHT=1080 on the compiler command line.
//------------------------------------------------------------------------------
#ifndef HL2U_RENDER_HEIGHT
#define HL2U_RENDER_HEIGHT 720
#endif

//------------------------------------------------------------------------------
// The port's one log entry point, for text that does not come through Valve's
// spew: TRACEINIT, stdio, Sys_Error, the net bring-up breadcrumbs.
//
// Every WHBLog sink gets it: OSReport (Cemu's log window), UDP port 4405
// (udplogserver on hardware) and the SD card log file. Before this, TRACEINIT
// and stdout called OSReport directly, which on hardware nobody can see - the
// reason a hardware hang's UDP log stopped at the last Msg() rather than the
// last init step.
//
// The text is literal, not a format string: a '%' in it survives (WHBLog's
// OSReport sink would otherwise read it as one, main.cpp's HL2USpewOutput has
// the history). A missing trailing newline is added. C linkage, so vendored
// engine files declare it themselves rather than include this header.
//
// HL2U_LogPrintf formats first (vsnprintf, 1 KiB), then does the same.
//
// The SD file is <sd>/wiiu/hl2u/hl2u_log.txt, opened by wiiu::init() (the
// previous run's is kept as hl2u_log_prev.txt). It is a buffered FILE pushed to
// the card every few lines, and at once, with an fsync, for breadcrumb lines
// (TRACEINIT, "HL2U: net", WARNING, FATAL), so a hang leaves its last step on
// the card. HL2U_LogFlush forces that by hand.
//------------------------------------------------------------------------------
#ifdef __cplusplus
extern "C" {
#endif
void HL2U_LogWrite(const char* pszText);
void HL2U_LogPrintf(const char* pszFormat, ...) __attribute__((format(printf, 1, 2)));
void HL2U_LogFlush(void);
void HL2U_WriteFatalCrash(const char* pszKind, const char* pszMsg);
void HL2U_DebugHeartbeat(void);

// HL2U: the off-main-thread watch (platform_wiiu.cpp; docs/RENDERER.md 17,
// host_thread_mode). HL2U_NoteOffMainThread: called by main-thread-only engine
// entry points; off the main thread it counts the call and logs the first
// few ("HL2U: offmain: ..."), on it it does nothing. HL2U_OffMainThreadCount:
// the running count (the perf line's "offm").
void HL2U_NoteOffMainThread(const char* pszWhat, const char* pszName);
unsigned int HL2U_OffMainThreadCount(void);

// HL2U: the console's own message pump and exit (platform_wiiu.cpp, "ProcUI").
// C linkage for the same reason as the log: vendored engine files declare
// these themselves.
//
// HL2U_ProcessSystemMessages - pump ProcUI once. Main thread only (elsewhere
// it does nothing). Inside it the HOME button menu runs: the call blocks
// while the app is in the background and returns once it is back in the
// foreground. If the OS has told the app to exit ("Close software", power),
// it does not return: it runs HL2U_ExitToSystemMenu.
//
// HL2U_ExitToSystemMenu - leave the app the way the console expects, from
// anywhere, without running anything's teardown: audio stopped, GPU idle,
// SYSLaunchMenu, ProcUI pumped to EXITING, WHBGfx/ProcUI shut down, then the
// process exit. Never returns. Off the main thread it parks the calling
// thread and the main thread's next HL2U_ProcessSystemMessages does the exit.
void HL2U_ProcessSystemMessages(void);
void HL2U_ExitToSystemMenu(const char* pszWhy) __attribute__((noreturn));

// HL2U: the remote debug kit's ways out (platform_wiiu.cpp, "ProcUI").
//
// HL2U_EmergencyExit - the same exit as HL2U_ExitToSystemMenu, run on the
// CALLING thread whatever it is, for when the main thread cannot run it (hung
// or crashed). Call it from a thread on core 1 (ProcUI's core): the debug
// kit's exit thread. bGpuHung skips every step that waits for the GPU
// (GX2DrawDone, WHBGfxShutdown). Never returns.
//
// HL2U_RelaunchHomebrew - main thread only: leave through Aroma's RPX loader
// (RL_LaunchHomebrew) with the bundle at pszSdPath, a path relative to the
// SD root ("wiiu/hl2u/hl2u_next.wuhb"), instead of SYSLaunchMenu. Returns
// 0, having done nothing, when the loader is not there (Cemu, no Aroma);
// otherwise it does not return.
//
// HL2U_LogSetEmergency - from now on the log sinks take their locks with a
// timeout and write without them if it runs out, so a thread that died
// holding one cannot silence the hang/crash report.
void HL2U_EmergencyExit(const char* pszWhy, int bGpuHung) __attribute__((noreturn));
int HL2U_RelaunchHomebrew(const char* pszSdPath);
void HL2U_LogSetEmergency(void);
// HL2U_LogClearEmergency - back to normal locking (the watchdog, on recovery).
void HL2U_LogClearEmergency(void);
// HL2U: the next OSCreateThread this thread makes with ANY affinity (wut's
// pthreads) gets core nCore (0-2) instead; -1 clears it (gx2_servant_wiiu.cpp).
void HL2U_SetNextThreadCore(int nCore);
// HL2U: hang breadcrumbs (debugkit_wiiu.cpp). One entry in a lock-free ring
// of the last 128: time, calling thread, a four-character id, an argument.
// Put one before every place a thread can wait (GPU, flip, SD log, ...); the
// watchdog's HANG dump prints the ring, so the last crumb of the hung thread
// says what it was waiting for. About 20 cycles; any thread, any time.
void HL2U_Crumb(unsigned int nId, unsigned int nArg);
#define HL2U_CRUMB_ID(a, b, c, d) \
    ((unsigned int)(a) << 24 | (unsigned int)(b) << 16 | (unsigned int)(c) << 8 | (unsigned int)(d))
#ifdef __cplusplus
}
#endif

struct OSThread;    // coreinit/thread.h

namespace wiiu {

// ProcUI + GX2 (via WHBGfx) lifecycle.
bool init();
void shutdown();

// True until the OS asks the app to exit (HOME menu, etc), or the app asks
// for itself via requestExit().
bool isRunning();

// Ask to shut down at the end of this frame. This is what gameui's Quit
// button reaches; there is no other way for the app to end itself.
void requestExit();

// HL2U: what the foreground cycle does to the layers above this one.
// pfnRelease runs on the main thread when the app gives up the foreground
// (HOME menu, and on the way out), pfnAcquire when it gets it back, and
// pfnQuit once, first thing in HL2U_ExitToSystemMenu. The engine path sets
// them to pause/resume/stop its audio device (src/engine/engine_launcher.cpp).
// Any may be NULL.
void setForegroundHooks(void (*pfnRelease)(), void (*pfnAcquire)(), void (*pfnQuit)());

// HL2U: the exit's "GX2 side first" hook (docs/RENDERER.md 16). With a
// queued material system the exit sequence calls pfnEnter on the main thread
// before its first GX2 call: the engine's takes the material system's lock
// (CMaterialSystem::Lock waits for the queued frame), so the MatQueue thread
// is idle while the exit runs. pfnLeave is kept for symmetry and unused.
// Main thread only; either may be NULL.
void setGX2CoreHooks(void (*pfnEnter)(), void (*pfnLeave)());

// HL2U: test runs only. Remote-driven runs (cmdscript / padscript / "nodim"
// in hl2u_map.txt) send no controller input, so the system dims the screen
// after a few minutes and powers the console off later. This turns both off
// for the rest of the process (IMDisableDim / IMDisableAPD) and puts back
// whatever was on at exit. Normal play never calls it: the user's own
// dimming and auto power-off settings stay in charge.
void holdPowerForTestRun(const char* pszWhy);

// HL2U: "fscore0" in hl2u_map.txt (a diagnostic for the whole-console freeze):
// from here on every file call runs on one core-0 thread (fs_core_wiiu.cpp).
void startFsCore0();
// Calls run so far, how many ran off core 0 (must be 0), the longest one, and
// whether one is running now. False when the switch is off.
bool fsCore0Stats(uint32_t* pCalls, uint32_t* pOffCore, uint32_t* pMaxUs, bool* pBusy);

// Move the calling thread to nCore (0-2): set its affinity to that core
// alone, then yield (and if needed sleep) until the scheduler has moved it.
// False if it is not there after about 10 ms.
// HL2U: REFUSED (false, logged once, OSSetThreadAffinity never called) for
// the app's default core-1 thread: on the console its OSSetThreadAffinity
// froze the whole system, 3 times out of 3 (2026-12-11). A thread created
// with OSCreateThread does not freeze but does not move either; only Cemu
// moves threads. Choose a thread's core when it is created.
bool moveCurrentThreadToCore(uint32_t nCore);

// The GX2 core guard (gx2_coreguard_wiiu.cpp): link wraps that log every
// command-writing GX2 call made off GX2's core. ConVar hl2u_gx2_coreguard.
// With core2main they forward such calls to the GX2 servant instead.
uint32_t gx2CoreGuardViolations();
void gx2CoreGuardEnable(bool bEnable);
void gx2CoreGuardSetForwarding(bool bForward);
// The core GX2Init ran on (1), or 1 before it ran.
uint32_t gx2Core();

//------------------------------------------------------------------------------
// HL2U: core2main (gx2_servant_wiiu.cpp, docs/RENDERER.md 16). The engine on
// a thread created on core 2; the default core-1 thread is the GX2/ProcUI
// servant, and GX2 calls made off core 1 are forwarded to it.
//------------------------------------------------------------------------------
// From main() on the default thread after init(): create the engine thread on
// core 2 (this thread's priority), run pfnBody(argc, argv) on it, and serve
// forwarded calls here until it returns. Returns pfnBody's result.
int runOnEngineThread(int (*pfnBody)(int, char**), int argc, char** argv);
bool servantActive();               // the servant loop is running
bool onServant();                   // ... and this is the servant
struct OSThread* servantThread();
struct OSThread* engineThread();
void servantLogState(const char* pszTag);   // slot and flags, one log line (hang reports)
// Run pfn(nArg) on the servant and return its result (directly when there is
// no servant, or on it). Blocks until done.
uint32_t runOnServant(uint32_t (*pfn)(uint32_t), uint32_t nArg);
// The emergency exit is under way: forwards stop waiting for a producer
// mutex a suspended thread may hold.
void servantSetEmergency();
// The servant crashed: stop forwarding (best effort from then on).
void servantDisable();
// How long a producer / the servant spins before it sleeps (us; -1 = keep).
void setForwardSpin(int nProducerUs, int nServantUs);
struct ForwardStats {
    uint32_t m_nForwards;       // forwarded calls so far
    uint64_t m_nTicks;          // OSTime the producers spent inside them
    uint32_t m_nSleeps;         // forwards where the producer had to block
};
void getForwardStats(ForwardStats& out);
// mat_queue_mode 2 frames handed to the MatQueue thread and not yet played
// back (cmaterialsystem.cpp). The servant's ProcUI release waits for 0
// before WHBGfx frees the TV/DRC buffers (engine_launcher.cpp).
void queuedFrameBegin();
void queuedFrameEnd();
bool waitQueuedFramesIdle(uint32_t nMaxMs);
// The main thread is now pThread (the engine thread, core2main): ProcUI's
// "main thread" checks, the debug kit's heartbeat and watchdog.
void setEngineMainThread(struct OSThread* pThread);

// Log what MEM1/MEM2/the foreground bucket have free, and the largest single
// block each can still hand out at GX2 alignment. Call it around whatever you
// are trying to size - the useful number is almost always the delta between
// two of these, not one on its own.
void reportMemory(const char* pszWhen);

// A cheap memory snapshot for the on-screen debug overlay (about 20 us; the
// probing in reportMemory costs milliseconds and is for logs, not for a HUD).
// All byte counts. A heap that cannot be queried reads 0 in every field.
//
//   m*Total / m*Free   the coreinit heap's data range and its free total
//                      (MEM2: the block malloc grows into with sbrk; the base
//                      heap above it always reads 0 free)
//                      (MEMGetTotalFreeSizeForExpHeap)
//   m*Largest          the largest block it can hand out at GX2's 256-byte
//                      alignment (MEMGetAllocatableSizeForExpHeapEx)
//   mMalloc*           newlib's view of the C heap the port allocates from
//                      (mallinfo): bytes in use, free chunks inside the arena,
//                      and the arena size. This is the number that moves when
//                      the engine allocates, see reportMemory's comment.
struct MemoryStats {
    uint32_t mMem2Total, mMem2Free, mMem2Largest;
    uint32_t mMem1Total, mMem1Free;
    uint32_t mFGTotal, mFGFree;
    uint32_t mMallocUsed, mMallocFree, mMallocArena;
};
void getMemoryStats(MemoryStats& out);

// Dimensions of the TV colour buffer WHBGfx created - the back buffer. The
// one answer to "how big is the screen": the material system's mode, the
// engine's videomode, the viewport, vgui's layout and every full-frame render
// target are all sized from it. Returns false before init().
//
// Its height is at most HL2U_RENDER_HEIGHT (below): 1280x720 by default,
// whatever the console's TV output is.
bool getTVSize(int& width, int& height);

// Ask for the next completed TV frame to be written to pszPath as a raw dump.
//
// Screen-grabbing the emulator window is not a reliable way to see what the
// console drew: it depends on the window holding the OS foreground, which
// another application can refuse to give up, and it captures the host's
// scaling and colour handling rather than the GPU's output. This reads the
// colour buffer itself.
//
// The scanout surface is tiled, so this is not a memcpy - GX2CopySurface
// retiles it into a LINEAR_ALIGNED copy first, which is the same path a
// texture-to-texture blit takes. Costs a full-surface copy on the frame it
// runs, so it is a debug facility, not something to leave enabled.
//
// Format is a small header (see kFrameDumpMagic) followed by tightly packed
// rows; tools/framedump_to_png.py turns one into a PNG.
//
// Does not work under Cemu, and says so in the log rather than writing a blank
// file: the emulator keeps render targets in host GPU memory and never writes
// them back to emulated RAM, so the CPU reads zeroes from a colour buffer the
// screen is visibly displaying. Capture the emulator window there instead.
// The same limit applies to any future IShaderAPI::ReadPixels.
void requestFrameDump(const char* pszPath);

// True while a dump is queued but not yet written, so a caller can hold a
// deterministic pose until the frame it asked for has actually been captured.
bool isFrameDumpPending();

// Per-frame render loop, one GX2 frame per begin/end pair.
void beginFrame();
void clearScreens(float r, float g, float b, float a);
void endFrame();

//------------------------------------------------------------------------------
// HL2U: the remote debug kit (docs/HARDWARE_TEST.md section 9): what lets a
// session on the PC drive and watch the console without anyone's hands.
//
// debugkit_wiiu.cpp
//   - Remote console: a TCP listener on port 4406 (its own thread, core 2)
//     that accepts private-LAN peers only. Each text line it receives is a
//     console command, run on the MAIN thread by pumpRemoteCommands() (from
//     HL2U_ProcessSystemMessages, i.e. every frame and every loading-screen
//     pump) through the handler setRemoteCommandHandler() installed - the
//     engine's command buffer (src/engine/remote_debug.cpp). Lines received
//     before that are queued. Every log line goes back to every connected
//     client, so a command's output arrives on the socket that sent it. Lines
//     starting with '!' are the kit's own (see debugkit_wiiu.cpp): !ping,
//     !status, !shot, !put (write a file under sd:/wiiu/hl2u/), !launch.
//     The words "norcon" / "nowatchdog" / "nocrashhandler" in hl2u_map.txt
//     turn the three parts off; the ConVar hl2u_rcon does at run time.
//   - Watchdog: a thread on core 0 watching debugHeartbeat(). No heartbeat
//     for hl2u_watchdog seconds (default 10) logs "HL2U: watchdog: HANG"
//     with the main thread's registers and back chain, the last log lines
//     and the GPU's timestamps; still none at hl2u_watchdog_exit seconds
//     (default 30, 0 = never) leaves to the Wii U menu (HL2U_EmergencyExit).
//   - Crash handler: DSI/ISI/program exceptions log the same report and take
//     the same way out.
// screenshot_wiiu.cpp
//   - requestScreenshot(): after the frame (onFrameComplete, from Present)
//     the TV and/or GamePad colour buffers are copied to linear memory, read
//     back, and written as .tga to sd:/wiiu/hl2u/screenshots/ and/or sent to
//     the remote-console clients (remoteSendBlob).
//------------------------------------------------------------------------------
void debugKitInit();
void debugHeartbeat();
void setRemoteCommandHandler(void (*pfnExecute)(const char* pszLine));
void pumpRemoteCommands();
void setRemoteConsoleEnabled(bool bEnabled);
void setWatchdog(int nHangSeconds, int nExitSeconds);
void watchdogPause(bool bPaused);
// The MatQueue thread (mat_queue_mode 2; materialsystem/cmaterialsystem.cpp),
// or NULL: the watchdog's HANG report shows its registers and back chain too,
// and the emergency exit suspends it with the main thread. Any thread.
void debugSetRenderThread(struct OSThread* pThread);
// The main thread now runs on nCore (moveCurrentThreadToCore). Does nothing
// (see debugkit_wiiu.cpp).
void debugMainThreadMoved(uint32_t nCore);
// The main thread is pThread from now on (core2main's engine thread): the
// watchdog's heartbeat owner, the thread its snapshot and the emergency exit
// look at.
void debugSetMainThread(struct OSThread* pThread);
// Suspend the MatQueue thread if it is not the caller (the emergency exit, on
// the servant, which shares core 1 with it).
void debugSuspendRenderThread();

// Queue pData (nBytes, from malloc) for every connected client, framed as
// "\x01HL2U-BLOB <bytes> <name>\n" followed by the bytes. Takes ownership:
// the kit frees it once sent. False (and freed) when nobody is connected.
bool remoteSendBlob(const char* pszName, void* pData, uint32_t nBytes);
int remoteClientCount();

enum {
    kScreenshotTV     = 1 << 0,
    kScreenshotDRC    = 1 << 1,
    kScreenshotSave   = 1 << 2,   // write sd:/wiiu/hl2u/screenshots/<name>_{tv,drc}.tga
    kScreenshotStream = 1 << 3,   // send to the remote-console clients
};
// Any thread. pszName NULL or empty picks "shot<n>". False if one is pending.
bool requestScreenshot(const char* pszName, unsigned nFlags);
// The frame is complete and not yet swapped (Present; endFrame on the port's
// own path). The thread that owns the GX2 device: the main thread, or the
// MatQueue thread with mat_queue_mode 2.
void onFrameComplete();
// The watchdog's frame counter (onFrameComplete calls it; !status reports it).
void debugFrameTick();

}
