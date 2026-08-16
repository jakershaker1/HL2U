#pragma once

namespace wiiu {

// ProcUI + GX2 (via WHBGfx) lifecycle.
bool init();
void shutdown();

// True until the OS asks the app to exit (HOME menu, etc).
bool isRunning();

// Per-frame render loop, one GX2 frame per begin/end pair.
void beginFrame();
void clearScreens(float r, float g, float b, float a);
void endFrame();

}
