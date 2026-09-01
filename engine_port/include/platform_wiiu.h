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
