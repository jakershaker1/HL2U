/* Host check: writes the pattern as raw RGBA (1920x1080x4) to argv[1], so
 * tools/capture_calibrate.py selftest can compare it byte for byte with its
 * own renderer. Build: gcc -O2 -o t test_pattern_draw.c pattern_draw.c */
#include "pattern_draw.h"
#include "../pattern_ops.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
   uint8_t *buf = malloc(PATTERN_W * PATTERN_H * 4);
   FILE *f;
   if (argc < 2 || !buf) return 2;
   pattern_draw(buf, PATTERN_W, PATTERN_W, PATTERN_H);
   f = fopen(argv[1], "wb");
   if (!f) return 1;
   fwrite(buf, 1, PATTERN_W * PATTERN_H * 4, f);
   fclose(f);
   return 0;
}
