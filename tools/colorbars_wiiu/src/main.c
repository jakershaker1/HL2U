/* colorbars: a fixed calibration pattern on the Wii U's TV output, for
 * calibrating the HDMI capture card (tools/capture_calibrate.py).
 *
 * How the pixels get to the TV:
 *   1. WHBGfxInit sets up the TV chain. For a 1080i/1080p TV scan mode it
 *      uses GX2_TV_RENDER_MODE_WIDE_1080P with a 1920x1080
 *      UNORM_R8_G8_B8_A8 colour buffer and scan buffer (720p: 1280x720,
 *      480: 854x480).
 *   2. Once, the CPU paints the pattern (pattern_draw.c, layout from
 *      gen_pattern.py) into a LINEAR_ALIGNED R8G8B8A8 surface in MEM2 of
 *      exactly the colour buffer's size, then flushes it from the CPU cache.
 *   3. Every frame GX2CopySurface copies that surface into WHB's TV colour
 *      buffer (same size, same format: a 1:1 retile, no filtering, no sRGB),
 *      and WHBGfxFinishRender copies the colour buffer to the scan buffer
 *      (GX2CopyColorBufferToScanBuffer) and swaps.
 *   On the first frame the colour buffer is copied back into a second linear
 *   surface and compared with the source byte for byte; the log says how
 *   many pixels differ (expect 0).
 *
 * Runs until HOME -> close, or until another app is launched (e.g. by
 * wiiload): both arrive as a ProcUI exit, which ends WHBProcIsRunning.
 * Auto power-down and screen dimming are switched off while it runs (an
 * unattended pattern otherwise ends with the console powering itself off)
 * and switched back on at exit if they were on.
 */
#include <coreinit/cache.h>
#include <coreinit/energysaver.h>
#include <coreinit/memdefaultheap.h>
#include <coreinit/time.h>
#include <gx2/display.h>
#include <gx2/enum.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/state.h>
#include <gx2/surface.h>
#include <whb/gfx.h>
#include <whb/log.h>
#include <whb/log_udp.h>
#include <whb/proc.h>

#include <stdint.h>
#include <string.h>

#include "pattern_draw.h"
#include "../pattern_ops.h"

static const char *scan_mode_name(GX2TVScanMode m)
{
   switch (m) {
   case GX2_TV_SCAN_MODE_NONE: return "none";
   case GX2_TV_SCAN_MODE_576I: return "576i";
   case GX2_TV_SCAN_MODE_480I: return "480i";
   case GX2_TV_SCAN_MODE_480P: return "480p";
   case GX2_TV_SCAN_MODE_720P: return "720p";
   case GX2_TV_SCAN_MODE_1080I: return "1080i";
   case GX2_TV_SCAN_MODE_1080P: return "1080p";
   default: return "?";
   }
}

/* The console powers itself off after about an hour with no input (APD) and
 * dims the TV after a few minutes (Dim); a calibration pattern must stay up
 * unattended. Both are switched off here, and only what this app switched
 * off is switched back on at exit. */
static BOOL sApdWasOn, sDimWasOn;

static void energysaver_off(void)
{
   uint32_t apd = 0, dim = 0;
   IMError e1 = IMIsAPDEnabled(&apd);
   IMError e2 = IMIsDimEnabled(&dim);
   if (e1 == 0 && apd) {
      IMError r = IMDisableAPD();
      sApdWasOn = (r == 0);
      WHBLogPrintf("colorbars: auto power-down was on; IMDisableAPD -> %d", (int)r);
   } else {
      WHBLogPrintf("colorbars: auto power-down: %s (IMIsAPDEnabled -> %d)", apd ? "on" : "off", (int)e1);
   }
   if (e2 == 0 && dim) {
      IMError r = IMDisableDim();
      sDimWasOn = (r == 0);
      WHBLogPrintf("colorbars: screen dimming was on; IMDisableDim -> %d", (int)r);
   } else {
      WHBLogPrintf("colorbars: screen dimming: %s (IMIsDimEnabled -> %d)", dim ? "on" : "off", (int)e2);
   }
}

static void energysaver_restore(void)
{
   if (sApdWasOn)
      WHBLogPrintf("colorbars: IMEnableAPD -> %d", (int)IMEnableAPD());
   if (sDimWasOn)
      WHBLogPrintf("colorbars: IMEnableDim -> %d", (int)IMEnableDim());
}

static BOOL make_linear(GX2Surface *s, uint32_t w, uint32_t h)
{
   memset(s, 0, sizeof(*s));
   s->dim = GX2_SURFACE_DIM_TEXTURE_2D;
   s->width = w;
   s->height = h;
   s->depth = 1;
   s->mipLevels = 1;
   s->format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
   s->aa = GX2_AA_MODE1X;
   s->use = GX2_SURFACE_USE_TEXTURE;
   s->tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
   GX2CalcSurfaceSizeAndAlignment(s);
   s->image = MEMAllocFromDefaultHeapEx(s->imageSize, s->alignment);
   return s->image != NULL;
}

/* Copies the TV colour buffer back into `back` and compares with `src`
 * (only the visible width of each row; the pitch padding is not compared). */
static void readback_check(const GX2Surface *src, GX2Surface *back, GX2Surface *tv)
{
   uint32_t y, x, bad = 0, first_x = 0, first_y = 0;
   GX2CopySurface(tv, 0, 0, back, 0, 0);
   GX2DrawDone();
   /* The GPU wrote it: drop any stale CPU cache lines before reading. */
   DCInvalidateRange(back->image, back->imageSize);
   for (y = 0; y < src->height; y++) {
      const uint8_t *a = (const uint8_t *)src->image + 4 * y * src->pitch;
      const uint8_t *b = (const uint8_t *)back->image + 4 * y * back->pitch;
      for (x = 0; x < src->width; x++) {
         if (memcmp(a + 4 * x, b + 4 * x, 3) != 0) {
            if (!bad) { first_x = x; first_y = y; }
            bad++;
         }
      }
   }
   if (bad) {
      const uint8_t *a = (const uint8_t *)src->image + 4 * (first_y * src->pitch + first_x);
      const uint8_t *b = (const uint8_t *)back->image + 4 * (first_y * back->pitch + first_x);
      WHBLogPrintf("colorbars: readback: %u pixels differ; first at %u,%u want %u,%u,%u got %u,%u,%u",
                   bad, first_x, first_y, a[0], a[1], a[2], b[0], b[1], b[2]);
   } else {
      WHBLogPrintf("colorbars: readback: colour buffer matches the pattern exactly (%ux%u)",
                   src->width, src->height);
   }
}

int main(int argc, char **argv)
{
   GX2Surface src, back;
   GX2ColorBuffer *tv;
   GX2TVScanMode scan;
   BOOL have_back;
   uint32_t frame = 0;
   OSTime t0;

   (void)argc;
   (void)argv;
   WHBProcInit();
   WHBLogUdpInit();
   WHBLogPrintf("colorbars: start, pattern v%d %dx%d, %d ops",
                PATTERN_VERSION, PATTERN_W, PATTERN_H, (int)PATTERN_NUM_OPS);
   energysaver_off();

   if (!WHBGfxInit()) {
      WHBLogPrintf("colorbars: WHBGfxInit failed");
      while (WHBProcIsRunning()) {}
      energysaver_restore();
      WHBLogUdpDeinit();
      WHBProcShutdown();
      return 1;
   }

   scan = GX2GetSystemTVScanMode();
   tv = WHBGfxGetTVColourBuffer();
   WHBLogPrintf("colorbars: TV scan mode %d (%s); TV colour/scan buffer %ux%u format 0x%x "
                "tile %d pitch %u aa %d",
                (int)scan, scan_mode_name(scan), tv->surface.width, tv->surface.height,
                (unsigned)tv->surface.format, (int)tv->surface.tileMode, tv->surface.pitch,
                (int)tv->surface.aa);
   if (tv->surface.width != PATTERN_W || tv->surface.height != PATTERN_H)
      WHBLogPrintf("colorbars: WARNING: the TV buffer is not %dx%d; the pattern is clipped, "
                   "not scaled. Set the console's TV resolution to 1080p for calibration.",
                   PATTERN_W, PATTERN_H);

   if (!make_linear(&src, tv->surface.width, tv->surface.height)) {
      WHBLogPrintf("colorbars: out of memory for the pattern surface");
      while (WHBProcIsRunning()) {}
      WHBGfxShutdown();
      energysaver_restore();
      WHBLogUdpDeinit();
      WHBProcShutdown();
      return 1;
   }
   have_back = make_linear(&back, tv->surface.width, tv->surface.height);
   WHBLogPrintf("colorbars: linear source %ux%u pitch %u size %u align %u",
                src.width, src.height, src.pitch, src.imageSize, src.alignment);

   pattern_draw((uint8_t *)src.image, src.pitch, src.width, src.height);
   GX2Invalidate(GX2_INVALIDATE_MODE_CPU | GX2_INVALIDATE_MODE_TEXTURE, src.image, src.imageSize);

   WHBGfxClearColor(0.0f, 0.0f, 0.0f, 1.0f);
   t0 = OSGetTime();
   while (WHBProcIsRunning()) {
      /* WHB's buffers are re-acquired after the HOME menu: fetch each frame. */
      tv = WHBGfxGetTVColourBuffer();

      WHBGfxBeginRender();

      WHBGfxBeginRenderTV();
      GX2CopySurface(&src, 0, 0, &tv->surface, 0, 0);
      GX2SetContextState(WHBGfxGetTVContextState());
      WHBGfxFinishRenderTV();

      WHBGfxBeginRenderDRC();
      WHBGfxFinishRenderDRC();

      WHBGfxFinishRender();

      if (frame == 0 && have_back)
         readback_check(&src, &back, &tv->surface);
      frame++;
      if (frame % 600 == 0)
         WHBLogPrintf("colorbars: %u frames, %.1f s", frame,
                      (double)OSTicksToMilliseconds(OSGetTime() - t0) / 1000.0);
   }

   WHBLogPrintf("colorbars: exit after %u frames", frame);
   if (have_back)
      MEMFreeToDefaultHeap(back.image);
   MEMFreeToDefaultHeap(src.image);
   WHBGfxShutdown();
   energysaver_restore();
   WHBLogUdpDeinit();
   WHBProcShutdown();
   return 0;
}
