#include "platform_wiiu.h"

#include <whb/gfx.h>
#include <whb/log.h>
#include <whb/log_cafe.h>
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
    // OSReport-backed logging: shows up in Cemu's log window.
    WHBLogCafeInit();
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
    WHBLogCafeDeinit();
}

bool isRunning() {
    return WHBProcIsRunning();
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
