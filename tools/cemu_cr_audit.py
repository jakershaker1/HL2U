#!/usr/bin/env python3
"""Find the code shape Cemu's PPC recompiler mis-runs: a volatile CR field
that is set in one basic block and read by `mfcr` in a later one.

Background: docs/CEMU_RECOMPILER_CR_BUG.md. Cemu 2.5/2.6 drop the store of a
compare's CR bits when a later block reads them with `mfcr`, so the `mfcr`
returns stale bits. GCC emits this when it keeps a compare result alive across
a call (`mfcr rN` ... `bl` ... `mtcrf 128,rN`). The build passes
-fno-gcse -fno-cse-follow-jumps to stop it; this script checks what is left.

Two kinds of site are reported:

  restore  `mfcr rN` whose block does not itself set a volatile field
           (cr0, cr1, cr5, cr6, cr7) that a later `mtcrf <mask>,rN` in the
           same function restores. This is the pinned shape.
  read     `mfcr rN` in a block that sets no CR field at all, where rN is
           never given back with `mtcrf`. The value is being used as data
           (the second pinned shape). Prologue saves of cr2-cr4 are not
           reported: their `mtcrf` only restores non-volatile fields.

It is a static over-approximation: it does not check that every path after
the `mfcr` rewrites the field or leaves the function, which is the other half
of what Cemu needs to go wrong.

Usage:
  cemu_cr_audit.py hl2u.elf [--map hl2u.map] [--objdump PATH] [--list]
  cemu_cr_audit.py --disasm file.dis [--map hl2u.map]

With --map (a GNU ld -Map file) sites are split into code this build compiles
and prebuilt libraries (anything under devkitPro), and the exit status is 1
only if a site is in code we compile. Without it, any site exits 1.
"""
import argparse
import bisect
import collections
import os
import re
import subprocess
import sys

VOLATILE_MASK = 0x80 | 0x40 | 0x04 | 0x02 | 0x01      # cr0 cr1 cr5 cr6 cr7
CMP = {"cmpw", "cmpwi", "cmplw", "cmplwi", "cmp", "cmpi", "cmpl", "cmpli",
       "fcmpu", "fcmpo", "mcrf", "mcrfs", "mcrxr"}
CROP = {"crxor", "cror", "crand", "crnor", "creqv", "crnand", "crandc",
        "crorc", "crclr", "crset", "crnot", "crmove"}
FUNC_RE = re.compile(r"^([0-9a-f]+) <(.+)>:$")
INSN_RE = re.compile(r"^\s*([0-9a-f]+):\t(?:[0-9a-f]{2} ){4}\s*\t(\S+)\s*(.*)$")
TARGET_RE = re.compile(r"\b([0-9a-f]+) <")
CRBIT_RE = re.compile(r"^(?:4\*cr(\d)\+)?(lt|gt|eq|so|un)$")


def fields_written(mn, ops):
    """CR fields (0..7) an instruction writes, as a set."""
    first = ops.split(",")[0].strip() if ops else ""
    if mn in CMP:
        m = re.match(r"cr(\d)$", first)
        return {int(m.group(1))} if m else {0}
    if mn in CROP:
        m = CRBIT_RE.match(first)
        if m:
            return {int(m.group(1) or 0)}
        return {int(first) // 4} if first.isdigit() else set(range(8))
    if mn == "mtcrf":
        mask = int(first, 0)
        return {i for i in range(8) if mask & (0x80 >> i)}
    if mn == "mtcr":
        return set(range(8))
    if mn.endswith("."):
        return {1} if mn.startswith("f") else {0}
    return set()


def parse(lines):
    """Yield (name, [(addr, mnemonic, operands), ...]) per function."""
    name, insns = None, []
    for line in lines:
        m = FUNC_RE.match(line)
        if m:
            if name is not None:
                yield name, insns
            name, insns = m.group(2), []
            continue
        m = INSN_RE.match(line)
        if m and name is not None:
            insns.append((int(m.group(1), 16), m.group(2), m.group(3).strip()))
    if name is not None:
        yield name, insns


def audit(name, insns):
    sites = []
    if not any(mn == "mfcr" for _, mn, _ in insns):
        return sites
    targets = set()
    for _, mn, ops in insns:
        if mn.startswith("b"):
            m = TARGET_RE.search(ops)
            if m:
                targets.add(int(m.group(1), 16))
    restores = collections.defaultdict(list)          # reg -> [(index, mask)]
    for i, (_, mn, ops) in enumerate(insns):
        if mn == "mtcrf":
            mask, reg = [s.strip() for s in ops.split(",")]
            restores[reg].append((i, int(mask, 0)))
    nblocks = 1 + sum(1 for a, mn, _ in insns if mn.startswith("b") or a in targets)
    for i, (addr, mn, ops) in enumerate(insns):
        if mn != "mfcr":
            continue
        written = set()
        j = i - 1
        while j >= 0 and not insns[j][1].startswith("b"):
            written |= fields_written(insns[j][1], insns[j][2])
            if insns[j][0] in targets:
                break
            j -= 1
        later = [mask for k, mask in restores.get(ops, []) if k > i]
        vol = 0
        for mask in later:
            vol |= mask & VOLATILE_MASK
        if vol:
            live_in = [f for f in range(8) if vol & (0x80 >> f) and f not in written]
            if live_in:
                sites.append((addr, name, "restore",
                              "cr" + ",cr".join(str(f) for f in live_in), nblocks))
        elif not later and not written:
            # A block that begins with the mfcr (or sets nothing before it) and
            # never hands the value back: the bits are being used as data.
            sites.append((addr, name, "read", "any", nblocks))
    return sites


def load_map(path):
    """[(start, end, object)] from the .text part of a GNU ld map."""
    spans, pending = [], None
    sec_re = re.compile(r"^ \.text\S*\s*$")
    full_re = re.compile(r"^ \.text\S*\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$")
    cont_re = re.compile(r"^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$")
    with open(path, errors="replace") as f:
        for line in f:
            line = line.rstrip("\n")
            m = full_re.match(line)
            if not m and pending:
                m = cont_re.match(line)
            pending = bool(sec_re.match(line))
            if m:
                start, size = int(m.group(1), 16), int(m.group(2), 16)
                if size and start:
                    spans.append((start, start + size, m.group(3).strip()))
    spans.sort()
    return spans


def owner(spans, starts, addr):
    i = bisect.bisect_right(starts, addr) - 1
    if i >= 0 and spans[i][0] <= addr < spans[i][1]:
        return spans[i][2]
    return "?"


def is_prebuilt(obj):
    o = obj.replace("\\", "/").lower()
    return "devkitpro" in o


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("elf", nargs="?")
    ap.add_argument("--disasm", help="read an existing `objdump -d` listing instead")
    ap.add_argument("--map", help="GNU ld map file, to group sites by object")
    ap.add_argument("--objdump", default=os.environ.get("OBJDUMP", "powerpc-eabi-objdump"))
    ap.add_argument("--list", action="store_true", help="print every site, not just counts")
    args = ap.parse_args()
    if not args.elf and not args.disasm:
        ap.error("give an ELF or --disasm")

    if args.disasm:
        stream = open(args.disasm, errors="replace")
    else:
        proc = subprocess.Popen([args.objdump, "-d", args.elf], stdout=subprocess.PIPE,
                                universal_newlines=True, errors="replace")
        stream = proc.stdout

    sites, nfuncs, nmfcr = [], 0, 0
    for name, insns in parse(line.rstrip("\r\n") for line in stream):
        nfuncs += 1
        nmfcr += sum(1 for _, mn, _ in insns if mn == "mfcr")
        sites.extend(audit(name, insns))

    spans = load_map(args.map) if args.map else []
    starts = [s[0] for s in spans]
    ours, prebuilt = [], []
    for site in sites:
        obj = owner(spans, starts, site[0]) if spans else "?"
        (prebuilt if spans and is_prebuilt(obj) else ours).append(site + (obj,))

    print("functions %d, mfcr %d, sites %d (restore %d, read %d)" % (
        nfuncs, nmfcr, len(sites),
        sum(1 for s in sites if s[2] == "restore"), sum(1 for s in sites if s[2] == "read")))
    for title, group in (("code this build compiles", ours), ("prebuilt libraries", prebuilt)):
        if not spans and group is prebuilt:
            continue
        print("%s: %d site(s)" % (title if spans else "all code (no --map)", len(group)))
        by_obj = collections.Counter(os.path.basename(s[5].replace("\\", "/")) for s in group)
        for obj, n in by_obj.most_common():
            print("  %5d  %s" % (n, obj))
        if args.list or group is prebuilt:
            for addr, name, kind, fields, nblocks, obj in sorted(group):
                print("    %08x %-7s %-8s blocks=%-4d %s  [%s]" % (
                    addr, kind, fields, nblocks, name, os.path.basename(obj.replace("\\", "/"))))
    return 1 if ours else 0


if __name__ == "__main__":
    sys.exit(main())
