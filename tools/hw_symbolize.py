#!/usr/bin/env python3
"""Turn the addresses in a HL2U hang/crash report into function + file:line.

    python tools/hw_symbolize.py hl2u_log.txt
    python tools/hw_symbolize.py --elf build/engine_port/hl2u.elf wiiu_udp.log
    python tools/hw_symbolize.py 0x0213abcd 0x02200010      # bare addresses
    some-command | python tools/hw_symbolize.py -

Reads the "HL2U: watchdog:" / "HL2U: crash:" lines the debug kit logs
(engine_port/platform/wiiu/debugkit_wiiu.cpp) and prints each with what
powerpc-eabi-addr2line makes of its address, using the build's .elf. Must be
the .elf of the build that ran: check the commit in the log's first lines.

The report's "HL2U: dbg: anchor HL2U_LogPrintf=0x..." line is compared with
that symbol's address in the .elf, and any difference (the image loaded
somewhere other than its link address) is taken off every address first.
Saved LRs (#0, #1, ...) are looked up at LR-4, the call instruction, so the
line printed is the call, not the one after it. Only the LAST report in the
log is resolved unless --all. docs/HARDWARE_TEST.md section 9.
"""

import argparse
import os
import re
import subprocess
import sys

TOOLS = os.environ.get("DEVKITPPC_BIN", "/c/devkitPro/devkitPPC/bin")
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def tool(name):
    for cand in (os.path.join(TOOLS, name), os.path.join(TOOLS, name + ".exe"),
                 os.path.join("C:/devkitPro/devkitPPC/bin", name + ".exe")):
        if os.path.exists(cand):
            return cand
    return name


def elf_symbol(elf, name):
    r = subprocess.run([tool("powerpc-eabi-nm"), "--defined-only", elf], capture_output=True, text=True)
    for line in r.stdout.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == name:
            return int(parts[0], 16)
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("inputs", nargs="+", help="log file(s), '-' for stdin, or bare 0x addresses")
    ap.add_argument("--elf", default=os.path.join(REPO, "build", "engine_port", "hl2u.elf"))
    ap.add_argument("--all", action="store_true", help="every report in the log, not just the last")
    args = ap.parse_args()

    if not os.path.exists(args.elf):
        sys.exit("hw_symbolize: no %s (pass --elf)" % args.elf)

    bare = [a for a in args.inputs if re.fullmatch(r"0x[0-9a-fA-F]+", a)]
    lines = []
    for src in args.inputs:
        if src in bare:
            continue
        if src == "-":
            lines += sys.stdin.read().splitlines()
        else:
            with open(src, "r", encoding="utf-8", errors="replace") as f:
                lines += f.read().splitlines()

    report_rx = re.compile(r"HL2U: (watchdog|crash|dbg): ")
    if not args.all and lines:
        # From the last report's first line on.
        starts = [i for i, l in enumerate(lines)
                  if "HL2U: watchdog: HANG" in l or re.search(r"HL2U: crash: .* exception", l)]
        if starts:
            lines = lines[starts[-1]:]

    slide = 0
    anchor_rx = re.compile(r"HL2U: dbg: anchor HL2U_LogPrintf=0x([0-9a-fA-F]+)")
    anchors = [int(m.group(1), 16) for l in lines for m in [anchor_rx.search(l)] if m]
    if anchors:
        linked = elf_symbol(args.elf, "HL2U_LogPrintf")
        if linked is None:
            print("hw_symbolize: HL2U_LogPrintf not in %s; assuming no slide" % args.elf, file=sys.stderr)
        else:
            slide = anchors[-1] - linked
            if slide:
                print("hw_symbolize: image slide %+#x (anchor %#x, linked %#x)" % (slide, anchors[-1], linked))

    addr_rx = re.compile(r"(#\w+|pc=|lr=)?\s*0x([0-9a-fA-F]{8})")
    jobs = []      # (line index or None, label, runtime address, lookup address)
    for i, l in enumerate(lines):
        if not report_rx.search(l) or "anchor" in l or "| " in l:
            continue
        for m in addr_rx.finditer(l):
            a = int(m.group(2), 16)
            if not (0x01000000 <= a < 0x10000000):
                continue
            label = m.group(1) or ""
            look = a - slide
            if label.startswith("#") and label not in ("#pc", "#lr"):
                look -= 4
            jobs.append((i, label, a, look))
    for a in bare:
        v = int(a, 16)
        jobs.append((None, "", v, v - slide))

    if not jobs:
        print("hw_symbolize: no report addresses found")
        return 1

    r = subprocess.run([tool("powerpc-eabi-addr2line"), "-f", "-C", "-i", "-p", "-e", args.elf] +
                       ["%#x" % j[3] for j in jobs], capture_output=True, text=True)
    # -i can give several lines per address ("(inlined by)"); they follow it.
    out, cur = [], None
    for l in r.stdout.splitlines():
        if l.lstrip().startswith("(inlined by)") and cur is not None:
            out[-1] += "\n" + " " * 14 + l.strip()
        else:
            out.append(l.strip())
            cur = l
    resolved = {}
    for j, text in zip(jobs, out):
        resolved.setdefault(j[0], []).append((j[1], j[2], text))

    if None in resolved:
        for _, a, text in resolved[None]:
            print("0x%08x  %s" % (a, text))
    for i, l in enumerate(lines):
        if not report_rx.search(l):
            continue
        print(l)
        for label, a, text in resolved.get(i, []):
            print("      -> %s0x%08x %s" % (label if label.endswith("=") else "", a, text))
    return 0


if __name__ == "__main__":
    sys.exit(main())
