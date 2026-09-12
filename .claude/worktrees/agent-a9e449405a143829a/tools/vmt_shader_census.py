#!/usr/bin/env python3
"""Tally which shaders the game's own materials ask for.

Which shaders the port has to provide is not a matter of recollection - it is
in the content. This walks the VPK directory trees, reads every .vmt, and
counts the shader each one names, so the fallback table can be driven by what
the game actually references rather than by what a port is expected to need.

A .vmt names its shader as the first quoted (or bare) token in the file, before
the opening brace. Patch materials say "patch" and point at an include, so those
are counted separately - they resolve to whatever they include.

Usage:  vmt_shader_census.py <dir containing *_dir.vpk> [--top N]
"""

import collections
import os
import re
import struct
import sys


def read_vpk_dir(path):
    """Yield (full_path, archive_index, entry_offset, entry_length, preload).

    VPK v1/v2 share this directory layout: a tree of
    extension -> path -> filename, each file ending in a DirectoryEntry.
    Only the tree is parsed; file data lives in the numbered archives.
    """
    with open(path, "rb") as f:
        blob = f.read()

    sig, version = struct.unpack_from("<II", blob, 0)
    if sig != 0x55AA1234:
        raise SystemExit("%s: not a VPK (signature 0x%08x)" % (path, sig))
    if version == 1:
        header = 12
    elif version == 2:
        header = 28
    else:
        raise SystemExit("%s: unsupported VPK version %d" % (path, version))

    pos = header

    def cstr():
        nonlocal pos
        end = blob.index(b"\x00", pos)
        out = blob[pos:end].decode("latin-1")
        pos = end + 1
        return out

    while True:
        ext = cstr()
        if not ext:
            break
        while True:
            folder = cstr()
            if not folder:
                break
            while True:
                name = cstr()
                if not name:
                    break
                (_crc, preload_len, archive_idx,
                 entry_off, entry_len, _term) = struct.unpack_from("<IHHIIH", blob, pos)
                pos += 18
                preload = blob[pos:pos + preload_len]
                pos += preload_len
                full = "%s/%s.%s" % (folder, name, ext) if folder != " " \
                    else "%s.%s" % (name, ext)
                yield full, archive_idx, entry_off, entry_len, preload


# The shader name is the first token before the opening brace, quoted or not,
# skipping // comments.
SHADER_RE = re.compile(r'^\s*(?:"([^"]+)"|([A-Za-z_][\w]*))', re.MULTILINE)


def shader_of(text):
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith("//"):
            continue
        m = SHADER_RE.match(line)
        if m:
            return (m.group(1) or m.group(2))
        return None
    return None


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    root = sys.argv[1]
    top = 40
    if "--top" in sys.argv:
        top = int(sys.argv[sys.argv.index("--top") + 1])

    counts = collections.Counter()
    total = 0
    unreadable = 0

    for dirpath, _dirs, files in os.walk(root):
        for fn in sorted(files):
            if not fn.endswith("_dir.vpk"):
                continue
            dirvpk = os.path.join(dirpath, fn)
            base = dirvpk[:-len("_dir.vpk")]
            archives = {}
            for full, aidx, off, length, preload in read_vpk_dir(dirvpk):
                if not full.endswith(".vmt"):
                    continue
                total += 1
                data = preload
                if length:
                    if aidx == 0x7FFF:
                        src = dirvpk
                    else:
                        src = "%s_%03d.vpk" % (base, aidx)
                    if src not in archives:
                        try:
                            archives[src] = open(src, "rb")
                        except IOError:
                            archives[src] = None
                    fh = archives[src]
                    if fh is None:
                        unreadable += 1
                        continue
                    # In the dir file itself, entries are offset past the tree.
                    fh.seek(off if aidx != 0x7FFF else off)
                    data = preload + fh.read(length)
                try:
                    name = shader_of(data.decode("latin-1"))
                except Exception:
                    name = None
                counts[(name or "<unparsed>").lower()] += 1
            for fh in archives.values():
                if fh:
                    fh.close()

    print("%d .vmt files across the mounted VPKs (%d unreadable)\n" % (total, unreadable))
    print("%-34s %6s  %s" % ("shader", "count", "share"))
    for name, n in counts.most_common(top):
        print("%-34s %6d  %5.1f%%" % (name, n, 100.0 * n / max(total, 1)))


if __name__ == "__main__":
    main()
