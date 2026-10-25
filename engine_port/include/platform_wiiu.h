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
#ifdef __cplusplus
}
#endif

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

}
