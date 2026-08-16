#include "platform_wiiu.h"

#include <whb/gfx.h>
#include <whb/log.h>
#include <whb/log_cafe.h>
#include <whb/proc.h>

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
