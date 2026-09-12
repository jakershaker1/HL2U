#!/usr/bin/env python3
"""Print a BSP's lump table, host-side, as the reference for bsp_probe.

The device's byteswap has no independent witness: if it is wrong, every number
it prints is wrong together and self-consistently. This reads the same file on
the host, where no swapping happens at all, and prints the same table in the
same format. Diff the two.

    python tools/bsp_lumps.py path/to/background01.bsp

The output lines are prefixed the same way the on-device probe prefixes its
own, so a diff of the two is a diff of the numbers:

    python tools/bsp_lumps.py map.bsp > host.txt
    # strip the device log down to its "HL2U: bsp:" lines
    grep '^HL2U: bsp:' device.log > device.txt
    diff host.txt device.txt

This is deliberately a separate implementation rather than a shared one. A
table generated from the same source as the thing it is checking would agree
with it whether or not either was right.

Reading the output: a count printed as "1140" is a whole number of elements
and the struct size here agrees with the file. One printed as "1995+8?" does
not divide evenly, which means the struct layout disagrees with the file --
a different fault from a byte order one, and one this catches on the host
before it can be mistaken for a swap bug on device.

Two lumps divide evenly under both of their version's struct sizes, so the
remainder test cannot disambiguate them on its own. Cross-check instead:

  LUMP_LEAFS          LUMP_LEAFMINDISTTOWATER holds exactly one unsigned short
                      per leaf, so its length / 2 is the leaf count. On
                      background01 that is 1140, which matches the 56-byte
                      version-0 leaf (63840/56) and rules out the 32-byte
                      version-1 one (which would give 1995).

  LUMP_WORLDLIGHTS    Does not divide evenly under version 1 on stock content
                      (528/100), only under version 0 (528/88 = 6). Upstream's
                      offline swapper only ever had a table for version 1.

See docs/WORLD.md section 2.5.
"""

import argparse
import os
import struct
import sys

HEADER_LUMPS = 64
IDBSPHEADER = 0x50534256  # 'VBSP' little-endian
MINBSPVERSION = 19
BSPVERSION = 21

# Index -> (name, element size, version-dependent).
#
# Element sizes are sizeof() the on-disk struct. They are written out here
# rather than derived, because deriving them from the C++ would defeat the
# point of an independent check.
LUMPS = [
    ("LUMP_ENTITIES", 0),
    ("LUMP_PLANES", 20),                       # Vector normal, float dist, int type
    ("LUMP_TEXDATA", 32),
    ("LUMP_VERTEXES", 12),
    ("LUMP_VISIBILITY", 0),
    ("LUMP_NODES", 32),
    ("LUMP_TEXINFO", 72),
    ("LUMP_FACES", 56),
    ("LUMP_LIGHTING", 4),                      # ColorRGBExp32
    ("LUMP_OCCLUSION", 0),
    ("LUMP_LEAFS", -1),                        # version-dependent: 32 (v1) / 56 (v0)
    ("LUMP_FACEIDS", 2),
    ("LUMP_EDGES", 4),
    ("LUMP_SURFEDGES", 4),
    ("LUMP_MODELS", 48),
    ("LUMP_WORLDLIGHTS", -1),                  # version-dependent: 100 (v1) / 88 (v0)
    ("LUMP_LEAFFACES", 2),
    ("LUMP_LEAFBRUSHES", 2),
    ("LUMP_BRUSHES", 12),
    ("LUMP_BRUSHSIDES", 8),
    ("LUMP_AREAS", 8),
    ("LUMP_AREAPORTALS", 12),
    ("LUMP_UNUSED0", 0),
    ("LUMP_UNUSED1", 0),
    ("LUMP_UNUSED2", 0),
    ("LUMP_UNUSED3", 0),
    ("LUMP_DISPINFO", 176),
    ("LUMP_ORIGINALFACES", 56),
    ("LUMP_PHYSDISP", 0),
    ("LUMP_PHYSCOLLIDE", 0),
    ("LUMP_VERTNORMALS", 12),
    ("LUMP_VERTNORMALINDICES", 2),
    ("LUMP_DISP_LIGHTMAP_ALPHAS", 0),
    ("LUMP_DISP_VERTS", 20),
    ("LUMP_DISP_LIGHTMAP_SAMPLE_POSITIONS", 0),
    ("LUMP_GAME_LUMP", 0),
    ("LUMP_LEAFWATERDATA", 12),                # 4+4+2, padded to 4-byte alignment
    ("LUMP_PRIMITIVES", 10),
    ("LUMP_PRIMVERTS", 12),
    ("LUMP_PRIMINDICES", 2),
    ("LUMP_PAKFILE", 0),
    ("LUMP_CLIPPORTALVERTS", 12),
    ("LUMP_CUBEMAPS", 16),
    ("LUMP_TEXDATA_STRING_DATA", 0),
    ("LUMP_TEXDATA_STRING_TABLE", 4),
    ("LUMP_OVERLAYS", 352),
    ("LUMP_LEAFMINDISTTOWATER", 2),
    ("LUMP_FACE_MACRO_TEXTURE_INFO", 2),
    ("LUMP_DISP_TRIS", 2),
    ("LUMP_PHYSCOLLIDESURFACE", 0),
    ("LUMP_WATEROVERLAYS", 1120),              # aFaces[256], not [64]
    ("LUMP_LEAF_AMBIENT_INDEX_HDR", 4),
    ("LUMP_LEAF_AMBIENT_INDEX", 4),
    ("LUMP_LIGHTING_HDR", 4),
    ("LUMP_WORLDLIGHTS_HDR", -1),              # version-dependent, as above
    ("LUMP_LEAF_AMBIENT_LIGHTING_HDR", 28),
    ("LUMP_LEAF_AMBIENT_LIGHTING", 28),
    ("LUMP_XZIPPAKFILE", 0),
    ("LUMP_FACES_HDR", 56),
    ("LUMP_MAP_FLAGS", 4),
    ("LUMP_OVERLAY_FADES", 8),
]

# Pad out to HEADER_LUMPS so an index is always valid.
while len(LUMPS) < HEADER_LUMPS:
    LUMPS.append(("LUMP_UNUSED%d" % len(LUMPS), 0))

LUMP_LIGHTING = 8
LUMP_LEAFS = 10
LUMP_MODELS = 14
LUMP_WORLDLIGHTS = 15
LUMP_LIGHTING_HDR = 53
LUMP_WORLDLIGHTS_HDR = 54

LUMP_WORLDLIGHTS_VERSION = 1

# The named counts bsp_probe prints, in its order.
NAMED_COUNTS = [
    (3, "vertexes"),
    (12, "edges"),
    (13, "surfedges"),
    (1, "planes"),
    (7, "faces"),
    (6, "texinfo"),
    (2, "texdata"),
    (10, "leafs"),
    (5, "nodes"),
    (14, "models"),
    (26, "dispinfo"),
]


def element_size(lump_id, version):
    """sizeof() one element, or 0 where there is no fixed element size.

    Two lumps are version-dispatched, and stock HL2 content is version 0 for
    both -- so the version-0 sizes are the ones that get used, not the
    fallback.
    """
    if lump_id == LUMP_LEAFS:
        # Version 0 leaves carry the ambient light cube inline (6 x
        # ColorRGBExp32 = 24 bytes); version 1 moved it out to its own lump
        # and the struct shrank from 56 to 32.
        return 56 if version == 0 else 32
    if lump_id in (LUMP_WORLDLIGHTS, LUMP_WORLDLIGHTS_HDR):
        # Version 1 added Vector shadow_cast_offset: 88 -> 100.
        return 88 if version < LUMP_WORLDLIGHTS_VERSION else 100
    return LUMPS[lump_id][1]


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("bsp", help="path to a .bsp file")
    args = ap.parse_args()

    path = args.bsp
    size = os.path.getsize(path)

    with open(path, "rb") as f:
        raw = f.read(8 + HEADER_LUMPS * 16 + 4)

    ident, version = struct.unpack_from("<ii", raw, 0)
    if ident != IDBSPHEADER:
        print("not a BSP: ident 0x%08x, expected 0x%08x" % (ident, IDBSPHEADER),
              file=sys.stderr)
        return 1
    if not (MINBSPVERSION <= version <= BSPVERSION):
        print("BSP version %d outside supported range %d..%d"
              % (version, MINBSPVERSION, BSPVERSION), file=sys.stderr)
        return 1

    lumps = []
    for i in range(HEADER_LUMPS):
        ofs, ln, ver, _uncompressed = struct.unpack_from("<iiii", raw, 8 + i * 16)
        lumps.append((ofs, ln, ver))

    revision, = struct.unpack_from("<i", raw, 8 + HEADER_LUMPS * 16)

    p = "HL2U: bsp:"
    # Printed the way the device names it -- "maps/<name>.bsp", the path it
    # asked the filesystem for -- rather than wherever the file happens to sit
    # on this host, so the two outputs diff cleanly.
    print("%s maps/%s" % (p, os.path.basename(path)))
    print("%s   version %d, revision %d, %d bytes on disk" % (p, version, revision, size))
    print("%s   id  %-36s %10s %10s %3s %9s" % (p, "lump", "offset", "length", "ver", "count"))

    for i, (ofs, ln, ver) in enumerate(lumps):
        if ln == 0:
            continue
        fits = ofs >= 0 and ln > 0 and ofs + ln <= size
        esz = element_size(i, ver)
        if esz == 0:
            count = "-"
        elif ln % esz:
            count = "%d+%d?" % (ln // esz, ln % esz)
        else:
            count = "%d" % (ln // esz)
        print("%s   %2d  %-36s %10d %10d %3d %9s%s"
              % (p, i, LUMPS[i][0], ofs, ln, ver, count,
                 "" if fits else "   <- OUTSIDE FILE"))

    for lump_id, label in NAMED_COUNTS:
        ofs, ln, ver = lumps[lump_id]
        esz = element_size(lump_id, ver)
        print("%s   %-10s %d" % (p, label, (ln // esz) if esz else 0))

    print("%s   %-10s %d luxels LDR, %d luxels HDR"
          % (p, "lighting", lumps[LUMP_LIGHTING][1] // 4, lumps[LUMP_LIGHTING_HDR][1] // 4))

    # The world model: mins, maxs, origin, headnode, firstface, numfaces.
    ofs, ln, _ver = lumps[LUMP_MODELS]
    if ln >= 48:
        with open(path, "rb") as f:
            f.seek(ofs)
            model = f.read(48)
        mins = struct.unpack_from("<3f", model, 0)
        maxs = struct.unpack_from("<3f", model, 12)
        numfaces = struct.unpack_from("<i", model, 44)[0]
        vsize = [maxs[i] - mins[i] for i in range(3)]
        print("%s   world bounds  (%.1f %.1f %.1f) .. (%.1f %.1f %.1f)"
              % (p, mins[0], mins[1], mins[2], maxs[0], maxs[1], maxs[2]))
        print("%s   world size    %.1f x %.1f x %.1f, %d submodels, "
              "%d faces in the world model"
              % (p, vsize[0], vsize[1], vsize[2], ln // 48, numfaces))

    print("%s probe ok" % p)
    return 0


if __name__ == "__main__":
    sys.exit(main())
