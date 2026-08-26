#include "platform_wiiu.h"

#include <whb/gfx.h>
#include <whb/log.h>
#include <whb/log_cafe.h>
#include <whb/log_udp.h>
#include <whb/proc.h>

#include <stdlib.h>

// The C++ ABI's handler for calling a pure virtual function. devkitPPC leaves
// it weak-undefined, which resolves to address 0 — so this shows up as a DSI
// exception at PC=0 with no indication of what happened. The engine's
// interfaces are wide (IShaderAPI alone is ~260 methods) and the backend fills
// most of them from generated stub bases, so a missed override is a realistic
// failure. Log before dying so the crash names itself.
extern "C" void __cxa_pure_virtual() {
    WHBLogPrintf("HL2U: FATAL - pure virtual function called. A class was "
                 "instantiated with an unimplemented interface method.");
    abort();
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
    WHBLogCafeInit();
    WHBLogUdpInit();
    WHBProcInit();

    if (!WHBGfxInit()) {
        WHBLogPrintf("HL2U: WHBGfxInit failed.");
        return false;
    }

    WHBLogPrintf("HL2U: WiiU platform layer initialized (ProcUI + GX2 via WHBGfx).");
    return true;
}

void shutdown() {
    WHBLogPrintf("HL2U: WiiU platform layer shutting down.");
    WHBGfxShutdown();
    WHBProcShutdown();
    WHBLogUdpDeinit();
    WHBLogCafeDeinit();
}

bool isRunning() {
    return WHBProcIsRunning();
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

void endFrame() {
    WHBGfxFinishRender();
}

}
