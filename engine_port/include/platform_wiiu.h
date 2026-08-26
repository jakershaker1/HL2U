#pragma once

namespace wiiu {

// ProcUI + GX2 (via WHBGfx) lifecycle.
bool init();
void shutdown();

// True until the OS asks the app to exit (HOME menu, etc).
bool isRunning();

// Dimensions of the TV colour buffer WHBGfx created, which is whatever scan
// mode the console is in - 1080p under Cemu's default. The material system
// has to be configured with these: it borrows this surface rather than
// allocating its own, and vgui lays out against whatever the surface reports.
// Returns false before init().
bool getTVSize(int& width, int& height);

// Per-frame render loop, one GX2 frame per begin/end pair.
void beginFrame();
void clearScreens(float r, float g, float b, float a);
void endFrame();

}
