#!/usr/bin/env python3
"""Generate clean, original WUHB menu icon and splash PNGs for HL2U.

Produces:
  assets/meta/icon.png        (128x128)
  assets/meta/tv_splash.png   (1280x720)
  assets/meta/drc_splash.png  (854x480)

Uses only Python's standard library (struct + zlib) and contains only original
geometric artwork and block typography (no Valve trademarks or copyrighted art).
"""

import os
import struct
import zlib

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
OUT_DIR = os.path.join(REPO, "assets", "meta")

# Crisp 5x7 block glyphs for titles/subtitles
GLYPHS = {
    "H": ["10001", "10001", "10001", "11111", "10001", "10001", "10001"],
    "L": ["10000", "10000", "10000", "10000", "10000", "10000", "11111"],
    "2": ["01110", "10001", "00001", "00110", "01000", "10000", "11111"],
    "U": ["10001", "10001", "10001", "10001", "10001", "10001", "01110"],
    "W": ["10001", "10001", "10001", "10101", "10101", "11011", "10001"],
    "I": ["01110", "00100", "00100", "00100", "00100", "00100", "01110"],
    "P": ["11110", "10001", "10001", "11110", "10000", "10000", "10000"],
    "O": ["01110", "10001", "10001", "10001", "10001", "10001", "01110"],
    "R": ["11110", "10001", "10001", "11110", "10100", "10010", "10001"],
    "T": ["11111", "00100", "00100", "00100", "00100", "00100", "00100"],
    "B": ["11110", "10001", "10001", "11110", "10001", "10001", "11110"],
    "E": ["11111", "10000", "10000", "11110", "10000", "10000", "11111"],
    "A": ["01110", "10001", "10001", "11111", "10001", "10001", "10001"],
    "F": ["11111", "10000", "10000", "11110", "10000", "10000", "10000"],
    "-": ["00000", "00000", "00000", "01110", "00000", "00000", "00000"],
    " ": ["00000", "00000", "00000", "00000", "00000", "00000", "00000"],
}


def write_png(path, width, height, rgba_bytes):
    def chunk(tag, data):
        return (
            struct.pack(">I", len(data))
            + tag
            + data
            + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
        )

    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)
        raw.extend(rgba_bytes[y * stride : (y + 1) * stride])

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + chunk(b"IEND", b"")
    )
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fp:
        fp.write(png)


class Canvas:
    def __init__(self, w, h):
        self.w = w
        self.h = h
        self.buf = bytearray(w * h * 4)

    def fill_gradient(self, top_rgb, bot_rgb):
        w, h, buf = self.w, self.h, self.buf
        for y in range(h):
            t = y / max(1, h - 1)
            r = int(top_rgb[0] * (1.0 - t) + bot_rgb[0] * t)
            g = int(top_rgb[1] * (1.0 - t) + bot_rgb[1] * t)
            b = int(top_rgb[2] * (1.0 - t) + bot_rgb[2] * t)
            row = bytes((r, g, b, 255)) * w
            i = y * w * 4
            buf[i : i + w * 4] = row

    def fill_rect(self, x0, y0, rw, rh, rgb):
        x1 = min(self.w, max(0, x0 + rw))
        y1 = min(self.h, max(0, y0 + rh))
        x0 = max(0, x0)
        y0 = max(0, y0)
        if x1 <= x0 or y1 <= y0:
            return
        span = bytes((rgb[0], rgb[1], rgb[2], 255)) * (x1 - x0)
        w4 = self.w * 4
        for y in range(y0, y1):
            i = y * w4 + x0 * 4
            self.buf[i : i + (x1 - x0) * 4] = span

    def draw_text_centered(self, cy, text, scale, rgb, spacing=1):
        adv = 5 + spacing
        total_w = (len(text) * adv - spacing) * scale
        x0 = (self.w - total_w) // 2
        for idx, ch in enumerate(text):
            rows = GLYPHS.get(ch, GLYPHS[" "])
            gx = x0 + idx * adv * scale
            for ry, row in enumerate(rows):
                for rx, bit in enumerate(row):
                    if bit == "1":
                        self.fill_rect(gx + rx * scale, cy + ry * scale, scale, scale, rgb)


def build_icon():
    c = Canvas(128, 128)
    c.fill_gradient((26, 30, 38), (14, 16, 20))
    # Outer amber border frame
    b = 5
    orange = (242, 126, 28)
    c.fill_rect(6, 6, 116, b, orange)
    c.fill_rect(6, 122 - b, 116, b, orange)
    c.fill_rect(6, 6, b, 116, orange)
    c.fill_rect(122 - b, 6, b, 116, orange)
    # Center "HL2" + "WII U"
    c.draw_text_centered(34, "HL2U", 5, (248, 142, 38), spacing=1)
    c.fill_rect(22, 79, 84, 2, (82, 90, 104))
    c.draw_text_centered(88, "BETA", 2, (224, 230, 238), spacing=2)
    write_png(os.path.join(OUT_DIR, "icon.png"), c.w, c.h, c.buf)


def build_splash(filename, w, h, main_scale, sub_scale):
    c = Canvas(w, h)
    c.fill_gradient((24, 28, 35), (12, 14, 18))
    bar_w = int(w * 0.44)
    bar_x = (w - bar_w) // 2
    cy = h // 2 - main_scale * 5
    c.fill_rect(bar_x, cy - main_scale * 3, bar_w, max(3, main_scale // 3), (242, 126, 28))
    c.draw_text_centered(cy, "HL2U", main_scale, (248, 142, 38), spacing=2)
    sub_y = cy + main_scale * 9
    c.draw_text_centered(sub_y, "WII U PORT - BETA", sub_scale, (220, 226, 236), spacing=2)
    c.fill_rect(bar_x, sub_y + sub_scale * 11, bar_w, max(2, sub_scale // 2), (68, 76, 88))
    write_png(os.path.join(OUT_DIR, filename), c.w, c.h, c.buf)


def main():
    build_icon()
    build_splash("tv_splash.png", 1280, 720, main_scale=14, sub_scale=3)
    build_splash("drc_splash.png", 854, 480, main_scale=10, sub_scale=2)
    for f in ("icon.png", "tv_splash.png", "drc_splash.png"):
        p = os.path.join(OUT_DIR, f)
        print(f"wrote {p} ({os.path.getsize(p)} bytes)")


if __name__ == "__main__":
    main()
