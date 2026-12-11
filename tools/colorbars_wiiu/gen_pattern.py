#!/usr/bin/env python3
"""The calibration pattern's layout: the ONE place it is defined.

    python tools/colorbars_wiiu/gen_pattern.py

writes, next to this file,
    pattern.json   - the draw list and the measurement patches (read by
                     tools/capture_calibrate.py)
    pattern_ops.h  - the same draw list as a C table (compiled into the
                     Wii U app, rasterised by pattern_draw.c)
Both outputs are committed; run this again after changing the layout.

The draw list is painted in order onto a black 1920x1080 canvas. Op kinds:
    rect     x y w h  r g b          solid fill
    hramp    x y w h  scale          value (px - x) // scale, grey
    checker  x y w h  r0 g0 b0 r1 g1 b1   ((px - x) + (py - y)) & 1 picks c1
    columns  x y w h  r0 g0 b0 r1 g1 b1   (px - x) & 1 picks c1
    rows     x y w h  r0 g0 b0 r1 g1 b1   (py - y) & 1 picks c1
Everything is in pattern pixels; there is no scaling or filtering anywhere.
"""

import json
import os

W, H = 1920, 1080
PATTERN_VERSION = 1

OPS = []
PATCHES = []

KIND = {"rect": 0, "hramp": 1, "checker": 2, "columns": 3, "rows": 4}


def rect(x, y, w, h, rgb):
    OPS.append({"op": "rect", "x": x, "y": y, "w": w, "h": h, "c0": list(rgb), "c1": [0, 0, 0], "scale": 0})


def two(kind, x, y, w, h, c0, c1):
    OPS.append({"op": kind, "x": x, "y": y, "w": w, "h": h, "c0": list(c0), "c1": list(c1), "scale": 0})


def patch(name, group, x, y, w, h, rgb):
    rect(x, y, w, h, rgb)
    PATCHES.append({"name": name, "group": group, "x": x, "y": y, "w": w, "h": h, "rgb": list(rgb)})


# 3x5 pixel font (rows top to bottom, 3 bits each, MSB = left column).
FONT = {
    "0": [7, 5, 5, 5, 7], "1": [2, 6, 2, 2, 7], "2": [7, 1, 7, 4, 7], "3": [7, 1, 7, 1, 7],
    "4": [5, 5, 7, 1, 1], "5": [7, 4, 7, 1, 7], "6": [7, 4, 7, 5, 7], "7": [7, 1, 1, 1, 1],
    "8": [7, 5, 7, 5, 7], "9": [7, 5, 7, 1, 7], "C": [7, 4, 4, 4, 7], "A": [2, 5, 7, 5, 5],
    "L": [4, 4, 4, 4, 7], "V": [5, 5, 5, 5, 2], "R": [6, 5, 6, 5, 5], "G": [7, 4, 5, 5, 7],
    "B": [6, 5, 6, 5, 6], "Y": [5, 5, 2, 2, 2], "M": [5, 7, 7, 5, 5], "W": [5, 5, 7, 7, 5],
    "K": [5, 5, 6, 5, 5], "-": [0, 0, 7, 0, 0], " ": [0, 0, 0, 0, 0],
}


def text(s, x, y, scale, rgb):
    """Each lit font cell becomes one rect; runs in a row are merged."""
    for ch in s:
        rows = FONT[ch]
        for r, bits in enumerate(rows):
            c = 0
            while c < 3:
                if bits & (4 >> c):
                    run = 1
                    while c + run < 3 and bits & (4 >> (c + run)):
                        run += 1
                    rect(x + c * scale, y + r * scale, run * scale, scale, rgb)
                    c += run
                else:
                    c += 1
        x += 4 * scale


def text_width(s, scale):
    return len(s) * 4 * scale - scale


WHITE = (255, 255, 255)

# ---------------------------------------------------------------- bars
# x 64..1856 is the content width (1792 = 256 * 7, the ramp's width).
X0, CW = 64, 1792
BAR_NAMES = ["white", "yellow", "cyan", "green", "magenta", "red", "blue", "black"]
BAR_RGB1 = [(1, 1, 1), (1, 1, 0), (0, 1, 1), (0, 1, 0), (1, 0, 1), (1, 0, 0), (0, 0, 1), (0, 0, 0)]
bw = CW // 8
for row, (level, y) in enumerate([(191, 72), (255, 176)]):
    pct = 75 if level == 191 else 100
    for i, (n, c) in enumerate(zip(BAR_NAMES, BAR_RGB1)):
        patch("bar%d_%s" % (pct, n), "bars", X0 + i * bw, y, bw, 100, tuple(v * level for v in c))

# ---------------------------------------------------------------- grey steps
GREYS = [0, 8, 16, 24, 32, 48, 64, 96, 128, 160, 192, 208, 224, 235, 240, 248, 255]
pitch, pw = 105, 96
gx = X0 + (CW - (pitch * (len(GREYS) - 1) + pw)) // 2
for i, v in enumerate(GREYS):
    patch("grey_%03d" % v, "grey", gx + i * pitch, 300, pw, 96, (v, v, v))

# ---------------------------------------------------------------- ramp
RAMP = {"x": X0, "y": 420, "w": 256 * 7, "h": 64, "scale": 7}
OPS.append({"op": "hramp", "x": RAMP["x"], "y": RAMP["y"], "w": RAMP["w"], "h": RAMP["h"],
            "c0": [0, 0, 0], "c1": [0, 0, 0], "scale": RAMP["scale"]})

# ---------------------------------------------------------------- colour patches
COLS = [("red", (1, 0, 0)), ("green", (0, 1, 0)), ("blue", (0, 0, 1)),
        ("cyan", (0, 1, 1)), ("magenta", (1, 0, 1)), ("yellow", (1, 1, 0))]
LEVELS = [(100, 255), (75, 191), (50, 128), (25, 64)]
cpitch, cw = CW // 12, 136
for r in range(2):
    for half in range(2):
        pct, lv = LEVELS[r * 2 + half]
        for i, (n, c) in enumerate(COLS):
            x = X0 + (half * 6 + i) * cpitch + (cpitch - cw) // 2
            patch("%s_%d" % (n, pct), "colour", x, 508 + r * 112, cw, 100, tuple(v * lv for v in c))

# ---------------------------------------------------------------- near black / near white
NB = list(range(0, 21, 2))
NW = list(range(235, 256, 2)) + [255]
NW = sorted(set(NW))
npitch, nw_ = 80, 76
for i, v in enumerate(NB):
    patch("nblack_%03d" % v, "nearblack", X0 + i * npitch, 740, nw_, 96, (v, v, v))
wx0 = X0 + CW - (len(NW) - 1) * npitch - nw_
for i, v in enumerate(NW):
    patch("nwhite_%03d" % v, "nearwhite", wx0 + i * npitch, 740, nw_, 96, (v, v, v))

# ---------------------------------------------------------------- sharpness / chroma
SHARP_Y, SHARP_H = 860, 148
two("checker", X0, SHARP_Y, 256, SHARP_H, (0, 0, 0), WHITE)
two("columns", X0 + 272, SHARP_Y, 256, SHARP_H, (255, 0, 0), (0, 0, 255))
two("rows", X0 + 544, SHARP_Y, 128, SHARP_H, (0, 0, 0), WHITE)
two("columns", X0 + 688, SHARP_Y, 128, SHARP_H, (0, 0, 0), WHITE)
# Their expected mean (what a blur-to-average would give) is in the JSON
# under "sharpness" for the report; they are not fitted.
SHARP = [
    {"name": "checker_bw_1px", "x": X0, "y": SHARP_Y, "w": 256, "h": SHARP_H},
    {"name": "columns_rb_1px", "x": X0 + 272, "y": SHARP_Y, "w": 256, "h": SHARP_H},
    {"name": "rows_bw_1px", "x": X0 + 544, "y": SHARP_Y, "w": 128, "h": SHARP_H},
    {"name": "columns_bw_1px", "x": X0 + 688, "y": SHARP_Y, "w": 128, "h": SHARP_H},
]

# ---------------------------------------------------------------- CAL label
LABEL = "CAL"
ls = 28
lx = X0 + 840
text(LABEL, lx, SHARP_Y + 4, ls, WHITE)
text("V%d" % PATTERN_VERSION, lx + text_width(LABEL, ls) + 40, SHARP_Y + 4 + 5 * ls - 5 * 8, 8, WHITE)
# A mid-grey reference block with a 1px white frame next to the label.
patch("grey_mid_label", "grey", X0 + CW - 200, SHARP_Y + 20, 200, 108, (128, 128, 128))

# ---------------------------------------------------------------- geometry
# 1-px white border on the very edge pixels.
rect(0, 0, W, 1, WHITE)
rect(0, H - 1, W, 1, WHITE)
rect(0, 0, 1, H, WHITE)
rect(W - 1, 0, 1, H, WHITE)
# Corner L markers, 3 px thick, 48 px arms, inset 16 px. Colours tell the
# corners apart (TL white, TR red, BL green, BR blue).
CORNERS = []
for (cx, cy, sx, sy, col) in [(16, 16, 1, 1, WHITE), (W - 17, 16, -1, 1, (255, 0, 0)),
                              (16, H - 17, 1, -1, (0, 255, 0)), (W - 17, H - 17, -1, -1, (0, 0, 255))]:
    # horizontal arm
    hx = cx if sx > 0 else cx - 47
    hy = cy if sy > 0 else cy - 2
    rect(hx, hy, 48, 3, col)
    vx = cx if sx > 0 else cx - 2
    vy = cy if sy > 0 else cy - 47
    rect(vx, vy, 3, 48, col)
    CORNERS.append({"x": cx, "y": cy, "rgb": list(col)})

# Rulers: 1-px lines parallel to each edge at distance d = 8, 16, ..., 56
# from it, each labelled with d (3x5 digits). Two per edge, near the corners.
RULERS = []
for d in range(8, 64, 8):
    ln = 24 if d % 32 == 0 else 14
    lab = str(d)
    # top and bottom edges: horizontal lines at y = d and y = H-1-d
    for x in (96, W - 96 - 40):
        rect(x, d, ln, 1, WHITE)
        text(lab, x + ln + 3, d - 2, 1, WHITE)
        rect(x, H - 1 - d, ln, 1, WHITE)
        text(lab, x + ln + 3, H - 1 - d - 2, 1, WHITE)
    # left and right edges: vertical lines at x = d and x = W-1-d; the
    # labels (centred under their line) alternate between two rows so that
    # neighbours 8 px apart do not touch.
    for y in (96, H - 96 - 40):
        ly = y + 27 + (7 if (d // 8) % 2 == 0 else 0)
        half = 3 if len(lab) == 2 else 1
        rect(d, y, 1, ln, WHITE)
        text(lab, d - half, ly, 1, WHITE)
        rect(W - 1 - d, y, 1, ln, WHITE)
        text(lab, W - 1 - d - half, ly, 1, WHITE)
    RULERS.append(d)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    doc = {
        "version": PATTERN_VERSION,
        "width": W,
        "height": H,
        "note": "generated by tools/colorbars_wiiu/gen_pattern.py - edit that, not this",
        "ops": OPS,
        "patches": PATCHES,
        "ramp": RAMP,
        "sharpness": SHARP,
        "corners": CORNERS,
        "ruler_distances": RULERS,
    }
    with open(os.path.join(here, "pattern.json"), "w", newline="\n") as f:
        json.dump(doc, f, indent=1)
        f.write("\n")
    lines = [
        "/* Generated by tools/colorbars_wiiu/gen_pattern.py - edit that, not this. */",
        "#pragma once",
        "#include <stdint.h>",
        "",
        "#define PATTERN_W %d" % W,
        "#define PATTERN_H %d" % H,
        "#define PATTERN_VERSION %d" % PATTERN_VERSION,
        "",
        "enum { OP_RECT = 0, OP_HRAMP = 1, OP_CHECKER = 2, OP_COLUMNS = 3, OP_ROWS = 4 };",
        "",
        "typedef struct PatternOp {",
        "   uint8_t kind, scale;",
        "   uint16_t x, y, w, h;",
        "   uint8_t c0[3], c1[3];",
        "} PatternOp;",
        "",
        "static const PatternOp kPatternOps[] = {",
    ]
    for o in OPS:
        lines.append("   { %d, %d, %d, %d, %d, %d, { %d, %d, %d }, { %d, %d, %d } }," % (
            KIND[o["op"]], o["scale"], o["x"], o["y"], o["w"], o["h"], *o["c0"], *o["c1"]))
    lines += ["};", "", "#define PATTERN_NUM_OPS (sizeof(kPatternOps) / sizeof(kPatternOps[0]))", ""]
    with open(os.path.join(here, "pattern_ops.h"), "w", newline="\n") as f:
        f.write("\n".join(lines))
    print("pattern: %d ops, %d patches" % (len(OPS), len(PATCHES)))


if __name__ == "__main__":
    main()
