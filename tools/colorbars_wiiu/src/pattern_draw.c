#include "pattern_draw.h"
#include "../pattern_ops.h"

#include <string.h>

static void put(uint8_t *p, const uint8_t c[3])
{
   p[0] = c[0];
   p[1] = c[1];
   p[2] = c[2];
   p[3] = 0xFF;
}

void pattern_draw(uint8_t *pixels, uint32_t pitch, uint32_t width, uint32_t height)
{
   static const uint8_t black[3] = { 0, 0, 0 };
   uint32_t i, x, y;

   for (y = 0; y < height; y++)
      for (x = 0; x < pitch; x++)
         put(pixels + 4 * (y * pitch + x), black);

   for (i = 0; i < PATTERN_NUM_OPS; i++) {
      const PatternOp *op = &kPatternOps[i];
      uint32_t x1 = op->x + op->w, y1 = op->y + op->h;
      if (x1 > width) x1 = width;
      if (y1 > height) y1 = height;
      for (y = op->y; y < y1; y++) {
         uint8_t *row = pixels + 4 * y * pitch;
         for (x = op->x; x < x1; x++) {
            uint32_t dx = x - op->x, dy = y - op->y;
            uint8_t *p = row + 4 * x;
            switch (op->kind) {
            case OP_RECT:
               put(p, op->c0);
               break;
            case OP_HRAMP: {
               uint32_t v = dx / op->scale;
               uint8_t c[3];
               if (v > 255) v = 255;
               c[0] = c[1] = c[2] = (uint8_t)v;
               put(p, c);
               break;
            }
            case OP_CHECKER:
               put(p, ((dx + dy) & 1) ? op->c1 : op->c0);
               break;
            case OP_COLUMNS:
               put(p, (dx & 1) ? op->c1 : op->c0);
               break;
            case OP_ROWS:
               put(p, (dy & 1) ? op->c1 : op->c0);
               break;
            }
         }
      }
   }
}
