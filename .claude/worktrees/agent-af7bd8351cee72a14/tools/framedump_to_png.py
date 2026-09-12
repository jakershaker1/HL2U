#!/usr/bin/env python3
"""Turn a raw frame dump from the console into a PNG.

wiiu::requestFrameDump writes the TV colour buffer after retiling it to
LINEAR_ALIGNED. This is the other half of that: it reads what the GPU actually
produced, which is a stronger claim than a screenshot of the emulator window -
no host scaling, no colour management, and no dependency on which window
happened to hold the foreground.

Everything is big-endian: the header words because Espresso wrote them, and
nothing in the pixel data because it is byte-addressed.

Usage:  framedump_to_png.py <dump.raw> <out.png>
"""

import struct
import sys
import zlib

MAGIC = 0x48324644  # 'H2FD'

# The formats this can decode, as (name, bytes-per-texel, channel order in
# increasing address order). GX2 names a surface format by channel sizes, not
# by memory order, so the mapping is written out rather than inferred.
FORMATS = {
    0x01A: ("UNORM_R8_G8_B8_A8", 4, (0, 1, 2, 3)),
    0x01B: ("UNORM_R10G10B10A2", 4, None),
    0x81A: ("SRGB_R8_G8_B8_A8", 4, (0, 1, 2, 3)),
}


def write_png(path, width, height, rgb_rows):
    """Minimal PNG writer - avoids requiring Pillow on the host."""
    raw = b"".join(b"\x00" + row for row in rgb_rows)

    def chunk(tag, data):
        body = tag + data
        return (struct.pack(">I", len(data)) + body +
                struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF))

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 6))
    png += chunk(b"IEND", b"")

    with open(path, "wb") as f:
        f.write(png)


def load(path):
    with open(path, "rb") as f:
        blob = f.read()

    if len(blob) < 20:
        raise SystemExit("%s: too short to hold a header" % path)

    magic, width, height, pitch, fmt = struct.unpack(">5I", blob[:20])
    if magic != MAGIC:
        raise SystemExit(
            "%s: bad magic 0x%08x (expected 0x%08x) - not a frame dump, or "
            "the endianness assumption is wrong" % (path, magic, MAGIC))

    if fmt not in FORMATS:
        raise SystemExit("%s: unhandled surface format 0x%x" % (path, fmt))

    name, bpt, order = FORMATS[fmt]
    if order is None:
        raise SystemExit("%s: format %s is not decodable here" % (path, name))

    expected = width * height * bpt
    body = blob[20:]
    if len(body) < expected:
        raise SystemExit("%s: expected %d pixel bytes, found %d - the dump was "
                         "truncated" % (path, expected, len(body)))

    # Sliced rather than looped per pixel: a 1080p frame is two million
    # texels, and the obvious loop takes long enough to discourage using this.
    rows = []
    ri, gi, bi, _ = order
    for y in range(height):
        src = body[y * width * bpt:(y + 1) * width * bpt]
        row = bytearray(width * 3)
        row[0::3] = src[ri::bpt]
        row[1::3] = src[gi::bpt]
        row[2::3] = src[bi::bpt]
        rows.append(bytes(row))

    return width, height, pitch, name, rows


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)

    width, height, pitch, name, rows = load(sys.argv[1])
    write_png(sys.argv[2], width, height, rows)
    print("%s -> %s (%dx%d, pitch %d, %s)" %
          (sys.argv[1], sys.argv[2], width, height, pitch, name))


if __name__ == "__main__":
    main()
