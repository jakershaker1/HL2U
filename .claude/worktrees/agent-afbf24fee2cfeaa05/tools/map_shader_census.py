#!/usr/bin/env python3
"""Which shaders does ONE map actually need, and which of those are missing?

The whole-VPK census (vmt_shader_census.py) answers "what does Half-Life 2
contain", which is a different and much larger question than "what does the map
I am about to draw ask for". 5205 materials ship; a map uses a few hundred, and
which few hundred decides what is worth implementing next.

This resolves a map's real material set - world brush faces from the BSP's
texdata, and model materials from every MDL the map places - looks each one up
in the mounted VPKs (and in loose files, which override), reads the shader it
names, and prints the tally split into what the port registers and what it does
not.

A material naming an unregistered shader is NOT a missing material. It resolves
fine and answers IsErrorMaterial() with false; only the shader is substituted,
with shader_error, which sets no render state at all. That is why it shows up
on screen as broken depth or culling rather than as a missing texture.

Usage:  map_shader_census.py <content dir> <map name> [<map name> ...]
        map_shader_census.py <content dir> --all
"""

import collections
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vmt_shader_census import read_vpk_dir, shader_of  # noqa: E402


# What wiiu_*.cpp actually registers, by the name a VMT would write.
# Kept as the lowercase VMT spelling because that is what is being matched.
REGISTERED = {
    "lightmappedgeneric",
    "vertexlitgeneric",
    "unlitgeneric",
    "unlittwotexture",
    "sky",
    "modulate",
    "decalmodulate",
    "worldvertextransition",
    "water",
    "water_dx60",
    "water_dx70",
    "water_dx80",
    "water_dx81",
    "water_dx90",
    "world3d",
    "vertexcolor",
    # "patch" is not a shader - it is an include directive that resolves to
    # whatever it points at. Followed, not counted.
}


class Content(object):
    """The mounted VPKs plus loose files, with loose files winning."""

    def __init__(self, root):
        self.root = root
        self.index = {}          # lowercase path -> (dir_vpk, archive, off, len, preload)
        for name in sorted(os.listdir(root)):
            if not name.endswith("_dir.vpk"):
                continue
            path = os.path.join(root, name)
            for full, archive, off, length, preload in read_vpk_dir(path):
                self.index.setdefault(full.lower().replace("\\", "/"),
                                      (path, archive, off, length, preload))
        self._archives = {}

    def read(self, rel):
        rel = rel.lower().replace("\\", "/")

        # Loose files override the VPKs, the same way the engine mounts them.
        loose = os.path.join(self.root, rel.replace("/", os.sep))
        if os.path.exists(loose):
            with open(loose, "rb") as f:
                return f.read()

        hit = self.index.get(rel)
        if not hit:
            return None
        dir_vpk, archive, off, length, preload = hit
        if length == 0:
            return preload
        base = dir_vpk[:-len("_dir.vpk")]
        arc = "%s_%03d.vpk" % (base, archive)
        f = self._archives.get(arc)
        if f is None:
            if not os.path.exists(arc):
                return preload or None
            f = open(arc, "rb")
            self._archives[arc] = f
        f.seek(off)
        return preload + f.read(length)


def bsp_lump(path, index):
    with open(path, "rb") as f:
        head = f.read(1036)
        off, length = struct.unpack_from("<II", head, 8 + index * 16)
        f.seek(off)
        return f.read(length)


def map_world_materials(path):
    """texdata name strings - one per unique brush material in the map."""
    # LUMP_TEXDATA_STRING_DATA = 43, LUMP_TEXDATA_STRING_TABLE = 44
    data = bsp_lump(path, 43)
    table = bsp_lump(path, 44)
    out = []
    for i in range(len(table) // 4):
        off = struct.unpack_from("<i", table, i * 4)[0]
        if 0 <= off < len(data):
            end = data.index(b"\x00", off)
            out.append(data[off:end].decode("latin-1"))
    return out


def map_model_paths(path):
    """Every studio model the map places: static props plus entity "model" keys."""
    models = set()

    ents = bsp_lump(path, 0).decode("latin-1")
    for m in re.finditer(r'"model"\s+"([^"]+)"', ents):
        name = m.group(1)
        if name.lower().endswith(".mdl"):
            models.add(name.lower().replace("\\", "/"))

    # The sprp game lump's dictionary is a flat list of 128-byte names.
    game = bsp_lump(path, 35)
    if len(game) >= 4:
        count = struct.unpack_from("<i", game, 0)[0]
        for i in range(count):
            base = 4 + i * 16
            if base + 16 > len(game):
                break
            ident, _flags, _ver, off, length = struct.unpack_from("<iHHii", game, base)
            if ident != 0x73707270:  # 'sprp'
                continue
            with open(path, "rb") as f:
                f.seek(off)
                blob = f.read(length)
            if len(blob) < 4:
                break
            ndict = struct.unpack_from("<i", blob, 0)[0]
            for d in range(ndict):
                s = 4 + d * 128
                if s + 128 > len(blob):
                    break
                name = blob[s:s + 128].split(b"\x00")[0].decode("latin-1")
                if name:
                    models.add(name.lower().replace("\\", "/"))
    return models


def mdl_materials(blob):
    """(texture name, search path) pairs out of an MDL header.

    A model's materials are not full paths. The MDL carries bare texture names
    and a separate list of directories to try, and the real material is the
    cross product - which is why a model can resolve on one mod and not on
    another with identical files.
    """
    if len(blob) < 0x100:
        return []
    numtex, texindex = struct.unpack_from("<ii", blob, 204)
    numdir, dirindex = struct.unpack_from("<ii", blob, 212)

    names = []
    for i in range(numtex):
        base = texindex + i * 64
        if base + 8 > len(blob):
            break
        nameoff = struct.unpack_from("<i", blob, base)[0]
        p = base + nameoff
        if 0 <= p < len(blob):
            end = blob.index(b"\x00", p)
            names.append(blob[p:end].decode("latin-1"))

    dirs = []
    for i in range(numdir):
        base = dirindex + i * 4
        if base + 4 > len(blob):
            break
        off = struct.unpack_from("<i", blob, base)[0]
        if 0 <= off < len(blob):
            end = blob.index(b"\x00", off)
            dirs.append(blob[off:end].decode("latin-1"))
    return [(n, dirs) for n in names]


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    root = sys.argv[1]
    names = sys.argv[2:]

    content = Content(root)
    maps_dir = os.path.join(root, "maps")
    if names == ["--all"]:
        names = [f[:-4] for f in sorted(os.listdir(maps_dir))
                 if f.endswith(".bsp")]

    grand = collections.Counter()
    grand_maps = collections.defaultdict(set)
    example = {}

    for name in names:
        bsp = os.path.join(maps_dir, name + ".bsp")
        if not os.path.exists(bsp):
            print("%s: no such map" % name)
            continue

        wanted = []          # (material path, origin)
        for tex in map_world_materials(bsp):
            wanted.append(("materials/%s.vmt" % tex.lower(), "world"))

        for mdl in map_model_paths(bsp):
            blob = content.read(mdl)
            if not blob:
                continue
            for tex, dirs in mdl_materials(blob):
                for d in dirs:
                    p = ("materials/%s%s.vmt" % (d, tex)).lower()
                    p = p.replace("\\", "/").replace("//", "/")
                    if p in content.index or os.path.exists(
                            os.path.join(root, p.replace("/", os.sep))):
                        wanted.append((p, "model"))
                        break

        tally = collections.Counter()
        seen = set()
        for path, origin in wanted:
            if path in seen:
                continue
            seen.add(path)
            blob = content.read(path)
            if blob is None:
                continue
            shader = shader_of(blob.decode("latin-1", "replace"))
            if not shader:
                continue
            shader = shader.lower()

            # A patch material names no shader of its own; follow its include.
            if shader == "patch":
                inc = re.search(r'"?include"?\s+"([^"]+)"',
                                blob.decode("latin-1", "replace"), re.I)
                if not inc:
                    continue
                blob = content.read(inc.group(1))
                if blob is None:
                    continue
                shader = (shader_of(blob.decode("latin-1", "replace")) or "").lower()
                if not shader:
                    continue

            tally[shader] += 1
            if shader not in REGISTERED:
                grand_maps[shader].add(name)
                example.setdefault(shader, path)

        missing = {s: c for s, c in tally.items() if s not in REGISTERED}
        for s, c in missing.items():
            grand[s] += c

        print("== %-22s %4d material(s), %d shader(s), %d missing"
              % (name, sum(tally.values()), len(tally), sum(missing.values())))
        for s, c in sorted(missing.items(), key=lambda kv: -kv[1]):
            print("     %-32s %4d" % (s, c))

    if len(names) > 1:
        print()
        print("== across %d map(s): unregistered shaders by material count" % len(names))
        print("   %-30s %6s %5s  %s" % ("shader", "mats", "maps", "example"))
        for s, c in sorted(grand.items(), key=lambda kv: -kv[1]):
            print("   %-30s %6d %5d  %s"
                  % (s, c, len(grand_maps[s]), example.get(s, "")))


if __name__ == "__main__":
    main()
