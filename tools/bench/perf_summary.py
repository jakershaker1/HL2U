#!/usr/bin/env python3
"""Summarise the 'HL2U: perf:' lines of a log (tools/bench/README.md).

    python tools/bench/perf_summary.py <log> [<log> ...] [--skip-first N] [--target-fps F]

Reads a Cemu log (%APPDATA%\\Cemu\\log.txt), a hardware UDP log or the SD-card
log - any text where the lines appear, whatever prefix they carry. Prints one
row per (hl2u_gpu_pipeline, map), in the order the maps were first seen, then
the maps under the target frame rate.

The line format is written by HL2U_PerfLog (engine_port/src/engine/
debug_overlay.cpp); keep the two in step.
"""
import argparse
import re
import sys
from collections import OrderedDict

PERF = re.compile(
    r"HL2U: perf: (?P<map>\S+) pos (?P<pos>-?\d+ -?\d+ -?\d+) \| fps (?P<fps>[\d.]+) \| "
    r"frame avg (?P<favg>[\d.]+) p95 (?P<fp95>[\d.]+) max (?P<fmax>[\d.]+) \| "
    r"cpu avg (?P<cavg>[\d.]+) max (?P<cmax>[\d.]+) \| wait avg (?P<wavg>[\d.]+) \| "
    r"gpu (?:avg (?P<gavg>[\d.]+) max (?P<gmax>[\d.]+)|n/a) \| "
    r"draws (?P<draws>\d+) prims (?P<prims>\d+)k \| "
    r"host in/sv/cl/rend/snd/cldll/exec (?P<host>[\d./]+) \| "
    r"pipe (?P<pipe>\d+) gw (?P<gw>\d+) df (?P<df>\d+) \| n (?P<n>\d+)")
# Optional (builds from the per-draw CPU work, docs/RENDERER.md section 14 on):
# GX2 state calls per frame.
GX = re.compile(r"\| gx sh (?P<sh>\d+) snap (?P<snap>\d+) reg (?P<reg>\d+) ufm (?P<ufm>\d+) "
                r"tex (?P<tex>\d+) vb (?P<vb>\d+)")
GX_NAMES = ["sh", "snap", "reg", "ufm", "tex", "vb"]
SPIKE = re.compile(r"HL2U: perf spike: frame \d+ (?P<ms>[\d.]+) ms")
HOST_NAMES = ["in", "sv", "cl", "rend", "snd", "cldll", "exec"]


def mean(xs):
    return sum(xs) / len(xs) if xs else 0.0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("logs", nargs="+")
    ap.add_argument("--skip-first", type=int, default=2,
                    help="perf lines to drop after each map change (post-load hitches); default 2")
    ap.add_argument("--target-fps", type=float, default=59.0,
                    help="a map whose average fps is below this is listed as under 60; default 59")
    args = ap.parse_args()

    rows = OrderedDict()   # (pipe, map) -> dict of lists
    spikes = {}            # (pipe, map) -> count
    last_key = None
    since_change = 0
    for path in args.logs:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            for line in f:
                m = PERF.search(line)
                if m:
                    key = (int(m.group("pipe")), m.group("map"))
                    if key != last_key:
                        last_key = key
                        since_change = 0
                    since_change += 1
                    if since_change <= args.skip_first:
                        continue
                    r = rows.setdefault(key, {k: [] for k in
                                              ("fps", "favg", "fp95", "fmax", "cavg", "cmax", "wavg",
                                               "gavg", "gmax", "draws", "prims", "host", "gw", "frames",
                                               "gx")})
                    r["fps"].append(float(m.group("fps")))
                    r["favg"].append(float(m.group("favg")))
                    r["fp95"].append(float(m.group("fp95")))
                    r["fmax"].append(float(m.group("fmax")))
                    r["cavg"].append(float(m.group("cavg")))
                    r["cmax"].append(float(m.group("cmax")))
                    r["wavg"].append(float(m.group("wavg")))
                    if m.group("gavg") is not None:
                        r["gavg"].append(float(m.group("gavg")))
                        r["gmax"].append(float(m.group("gmax")))
                    r["draws"].append(int(m.group("draws")))
                    r["prims"].append(int(m.group("prims")))
                    r["host"].append([float(x) for x in m.group("host").split("/")])
                    r["gw"].append(int(m.group("gw")))
                    r["frames"].append(int(m.group("n")))
                    g = GX.search(line)
                    if g:
                        r["gx"].append([int(g.group(k)) for k in GX_NAMES])
                    continue
                s = SPIKE.search(line)
                if s and last_key is not None:
                    spikes[last_key] = spikes.get(last_key, 0) + 1

    if not rows:
        print("no 'HL2U: perf:' lines found (hl2u_perflog 0, or not in a map?)")
        return 1

    hdr = ("pipe  %-20s %5s %6s %6s %6s %6s %6s %6s %6s %6s %6s %6s %5s %5s  %s" %
           ("map", "lines", "fpsmin", "fpsavg", "frm95", "worst", "cpuavg", "cpumax",
            "wait", "gpuavg", "gpumax", "draws", "kprim", "spike", "host avg in/sv/cl/rend/snd/cldll/exec"))
    print(hdr)
    print("-" * len(hdr))
    under = []
    for (pipe, mp), r in rows.items():
        # Frame-weighted average fps: total frames over total frame time.
        tot_frames = sum(r["frames"])
        tot_ms = sum(a * n for a, n in zip(r["favg"], r["frames"]))
        fps_avg = 1000.0 * tot_frames / tot_ms if tot_ms else 0.0
        gavg = "%6.1f" % mean(r["gavg"]) if r["gavg"] else "   n/a"
        gmax = "%6.1f" % max(r["gmax"]) if r["gmax"] else "   n/a"
        host = [mean([h[i] for h in r["host"]]) for i in range(len(HOST_NAMES))]
        print("%4d  %-20s %5d %6.1f %6.1f %6.1f %6.1f %6.1f %6.1f %6.1f %s %s %6d %6d %5d  %s" %
              (pipe, mp, len(r["fps"]), min(r["fps"]), fps_avg, max(r["fp95"]), max(r["fmax"]),
               mean(r["cavg"]), max(r["cmax"]), mean(r["wavg"]), gavg, gmax,
               int(mean(r["draws"])), int(mean(r["prims"])), spikes.get((pipe, mp), 0),
               "/".join("%.1f" % h for h in host)))
        if r["gx"]:
            gx = [mean([x[i] for x in r["gx"]]) for i in range(len(GX_NAMES))]
            print("      %-20s gx per frame: %s" % ("", "  ".join("%s %d" % (n, v) for n, v in zip(GX_NAMES, gx))))
        if sum(r["gw"]):
            print("      %-20s pipeline write-guard waits: %d" % ("", sum(r["gw"])))
        if fps_avg < args.target_fps:
            under.append((pipe, mp, fps_avg))

    print()
    for pipe in sorted(set(p for p, _ in rows)):
        lst = ["%s (%.1f)" % (mp, fps) for p, mp, fps in under if p == pipe]
        print("pipe %d: maps under %.0f fps: %s" % (pipe, args.target_fps, ", ".join(lst) if lst else "none"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
