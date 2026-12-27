//=============================================================================
// screenshot_wiiu.cpp - the debug kit's screenshots (platform_wiiu.h,
// requestScreenshot / onFrameComplete; docs/HARDWARE_TEST.md section 9).
//
// Asked for by the console command "hl2u_screenshot [name] [tv|drc|both]"
// (src/engine/remote_debug.cpp) or the remote console's "!shot" (which works
// before the engine console exists). Taken at onFrameComplete: Present, after
// both passes are closed and before the swap, so the colour buffers hold the
// finished frame (on the port's own path, wiiu::endFrame).
//
// For each buffer asked for (TV: WHBGfx's TV colour buffer, the engine's back
// buffer; GamePad: WHBGfx's DRC colour buffer, what Present mirrored or drew
// there):
//   1. GX2CopySurface into a LINEAR_ALIGNED surface of the same format in
//      MEM2 (the colour buffers are tiled), prefilled with a sentinel byte;
//   2. GX2DrawDone, then DCInvalidateRange over the copy, since Espresso's
//      caches are not coherent with Latte's writes;
//   3. a sentinel check over the first row: still intact means the GPU never
//      wrote it - Cemu, which keeps render targets in host memory, always
//      lands here, and says so instead of producing a blank picture;
//   4. 24-bit uncompressed TGA (top-left origin), written to
//      sd:/wiiu/hl2u/screenshots/<name>_tv.tga / <name>_drc.tga and/or
//      handed to remoteSendBlob for the remote-console clients.
// When the readback fails and a stream was asked for, a short text blob
// "<name>_<tv|drc>.err" with the reason is sent instead, so the PC side
// (tools/hw_shot.py) does not wait for nothing.
//
// Cost: two surface copies, a GPU drain and the encode on the frame it runs
// (tens of ms), plus the SD write (about a second per 2.7 MB TV image).
// Nothing at all on frames without a request.
//
// The GX2CopySurface clobbers GPU state the backend does not track, which is
// harmless here: the next frame begins with WHBGfxBeginRenderTV's
// GX2SetContextState, which reloads every shadowed register.
//=============================================================================

#include "platform_wiiu.h"

#include <coreinit/cache.h>
#include <coreinit/fastmutex.h>
#include <coreinit/time.h>
#include <gx2/enum.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/surface.h>
#include <whb/gfx.h>
#include <whb/sdcard.h>

#include <sys/stat.h>

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

const uint8_t     kSentinel = 0xAB;
volatile bool     g_bPending = false;
unsigned          g_nFlags = 0;
char              g_szName[64];
unsigned          g_nShots = 0;
OSFastMutex       g_Mutex;

// Before main: requestScreenshot can come from the rcon thread or the main one.
struct MutexInit_t {
    MutexInit_t() { OSFastMutex_Init(&g_Mutex, "hl2u_shot"); }
} g_MutexInit;

void SanitiseName(const char* pszIn, char* pszOut, size_t nOut) {
    size_t o = 0;
    for (const char* p = pszIn ? pszIn : ""; *p && o + 1 < nOut; ++p) {
        const char ch = *p;
        const bool bOk = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                         (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
        pszOut[o++] = bOk ? ch : '_';
    }
    pszOut[o] = '\0';
}

void SendError(const char* pszFile, const char* pszWhy) {
    const size_t n = strlen(pszWhy);
    char* p = (char*)malloc(n + 1);
    if (!p) {
        return;
    }
    memcpy(p, pszWhy, n + 1);
    char szName[96];
    snprintf(szName, sizeof(szName), "%s.err", pszFile);
    wiiu::remoteSendBlob(szName, p, (uint32_t)n);
}

// One colour buffer -> a malloc'd TGA. NULL with pszWhy filled on failure.
uint8_t* CaptureTga(const GX2ColorBuffer* pBuffer, uint32_t& nTga, char* pszWhy, size_t nWhy) {
    if (!pBuffer || pBuffer->surface.width == 0 || pBuffer->surface.height == 0 ||
        !pBuffer->surface.image) {
        snprintf(pszWhy, nWhy, "no colour buffer");
        return NULL;
    }
    const GX2Surface& src = pBuffer->surface;
    const unsigned nFormat = (unsigned)src.format;
    if (nFormat != GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8 &&
        nFormat != GX2_SURFACE_FORMAT_SRGB_R8_G8_B8_A8) {
        snprintf(pszWhy, nWhy, "colour buffer format 0x%x is not RGBA8", nFormat);
        return NULL;
    }
    if (src.aa != GX2_AA_MODE1X) {
        snprintf(pszWhy, nWhy, "multisampled colour buffer (aa %d)", (int)src.aa);
        return NULL;
    }

    GX2Surface linear;
    memset(&linear, 0, sizeof(linear));
    linear.dim = GX2_SURFACE_DIM_TEXTURE_2D;
    linear.width = src.width;
    linear.height = src.height;
    linear.depth = 1;
    linear.mipLevels = 1;
    linear.format = src.format;
    linear.aa = GX2_AA_MODE1X;
    linear.use = GX2_SURFACE_USE_TEXTURE;
    linear.tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
    GX2CalcSurfaceSizeAndAlignment(&linear);
    linear.image = memalign(linear.alignment, linear.imageSize);
    if (!linear.image) {
        snprintf(pszWhy, nWhy, "out of memory for a %u-byte linear copy", (unsigned)linear.imageSize);
        return NULL;
    }
    memset(linear.image, kSentinel, linear.imageSize);
    DCFlushRange(linear.image, linear.imageSize);

    GX2CopySurface(&src, 0, 0, &linear, 0, 0);
    GX2DrawDone();
    DCInvalidateRange(linear.image, linear.imageSize);

    const uint8_t* pRow0 = (const uint8_t*)linear.image;
    bool bIntact = true;
    for (uint32_t i = 0; i < linear.width * 4; ++i) {
        if (pRow0[i] != kSentinel) {
            bIntact = false;
            break;
        }
    }
    if (bIntact) {
        free(linear.image);
        snprintf(pszWhy, nWhy, "the GPU never wrote the copy (render targets are not readable "
                               "from the CPU on this target - Cemu)");
        return NULL;
    }

    const uint32_t w = linear.width, h = linear.height;
    nTga = 18 + w * h * 3;
    uint8_t* pTga = (uint8_t*)malloc(nTga);
    if (!pTga) {
        free(linear.image);
        snprintf(pszWhy, nWhy, "out of memory for a %u-byte TGA", (unsigned)nTga);
        return NULL;
    }
    memset(pTga, 0, 18);
    pTga[2] = 2;                        // uncompressed true-colour
    pTga[12] = (uint8_t)(w & 255);
    pTga[13] = (uint8_t)(w >> 8);
    pTga[14] = (uint8_t)(h & 255);
    pTga[15] = (uint8_t)(h >> 8);
    pTga[16] = 24;
    pTga[17] = 0x20;                    // top-left origin
    uint8_t* pOut = pTga + 18;
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* pIn = (const uint8_t*)linear.image + (size_t)y * linear.pitch * 4;
        for (uint32_t x = 0; x < w; ++x, pIn += 4, pOut += 3) {
            pOut[0] = pIn[2];
            pOut[1] = pIn[1];
            pOut[2] = pIn[0];
        }
    }
    free(linear.image);
    return pTga;
}

void TakeOne(const char* pszName, const char* pszWhich, const GX2ColorBuffer* pBuffer,
             unsigned nFlags) {
    char szFile[96];
    snprintf(szFile, sizeof(szFile), "%s_%s.tga", pszName, pszWhich);
    const OSTime t0 = OSGetTime();
    uint32_t nTga = 0;
    char szWhy[160] = { 0 };
    uint8_t* pTga = CaptureTga(pBuffer, nTga, szWhy, sizeof(szWhy));
    const OSTime t1 = OSGetTime();
    if (!pTga) {
        HL2U_LogPrintf("HL2U: screenshot: %s FAILED: %s\n", szFile, szWhy);
        if (nFlags & wiiu::kScreenshotStream) {
            SendError(szFile, szWhy);
        }
        return;
    }
    bool bSaved = false;
    if (nFlags & wiiu::kScreenshotSave) {
        char szDir[256], szPath[320];
        snprintf(szDir, sizeof(szDir), "%s/" HL2U_SD_DIR "/screenshots", WHBGetSdCardMountPath());
        mkdir(szDir, 0777);
        snprintf(szPath, sizeof(szPath), "%s/%s", szDir, szFile);
        if (FILE* fp = fopen(szPath, "wb")) {
            bSaved = fwrite(pTga, 1, nTga, fp) == nTga;
            fclose(fp);
        }
        if (!bSaved) {
            HL2U_LogPrintf("HL2U: screenshot: could not write %s\n", szPath);
        }
    }
    const OSTime t2 = OSGetTime();
    bool bSent = false;
    if (nFlags & wiiu::kScreenshotStream) {
        bSent = wiiu::remoteSendBlob(szFile, pTga, nTga);   // takes pTga
        pTga = NULL;
    }
    free(pTga);
    const int w = pBuffer->surface.width, h = pBuffer->surface.height;
    HL2U_LogPrintf("HL2U: screenshot: %s %dx%d, %u bytes: capture %u ms%s%s\n", szFile, w, h,
                   (unsigned)nTga, (unsigned)OSTicksToMilliseconds(t1 - t0),
                   bSaved ? ", saved to " HL2U_SD_DIR "/screenshots/" : "",
                   (nFlags & wiiu::kScreenshotStream)
                       ? (bSent ? ", streaming to the remote console" : ", no remote client to stream to")
                       : "");
    if (bSaved) {
        HL2U_LogPrintf("HL2U: screenshot: SD write %u ms\n",
                       (unsigned)OSTicksToMilliseconds(t2 - t1));
    }
}

} // namespace

namespace wiiu {

bool requestScreenshot(const char* pszName, unsigned nFlags) {
    OSFastMutex_Lock(&g_Mutex);
    if (g_bPending) {
        OSFastMutex_Unlock(&g_Mutex);
        return false;
    }
    char szName[48];
    SanitiseName(pszName, szName, sizeof(szName));
    if (!szName[0]) {
        snprintf(szName, sizeof(szName), "shot%03u", ++g_nShots);
    }
    strncpy(g_szName, szName, sizeof(g_szName) - 1);
    if (!(nFlags & (kScreenshotTV | kScreenshotDRC))) {
        nFlags |= kScreenshotTV | kScreenshotDRC;
    }
    if (!(nFlags & (kScreenshotSave | kScreenshotStream))) {
        nFlags |= kScreenshotSave | kScreenshotStream;
    }
    g_nFlags = nFlags;
    g_bPending = true;
    OSFastMutex_Unlock(&g_Mutex);
    HL2U_LogPrintf("HL2U: screenshot: '%s' requested (%s%s%s%s), taken after this frame\n",
                   g_szName, (nFlags & kScreenshotTV) ? "tv " : "",
                   (nFlags & kScreenshotDRC) ? "drc " : "", (nFlags & kScreenshotSave) ? "save " : "",
                   (nFlags & kScreenshotStream) ? "stream" : "");
    return true;
}

void onFrameComplete() {
    debugFrameTick();
    if (!g_bPending) {
        return;
    }
    char szName[64];
    OSFastMutex_Lock(&g_Mutex);
    memcpy(szName, g_szName, sizeof(szName));
    const unsigned nFlags = g_nFlags;
    OSFastMutex_Unlock(&g_Mutex);
    if (nFlags & kScreenshotTV) {
        TakeOne(szName, "tv", WHBGfxGetTVColourBuffer(), nFlags);
    }
    if (nFlags & kScreenshotDRC) {
        TakeOne(szName, "drc", WHBGfxGetDRCColourBuffer(), nFlags);
    }
    HL2U_LogPrintf("HL2U: screenshot: '%s' done\n", szName);
    g_bPending = false;
}

}  // namespace wiiu
