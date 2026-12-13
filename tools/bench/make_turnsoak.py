#!/usr/bin/env python3
"""Turn soak for the hardware hang hunt (docs/HARDWARE_TEST.md 10.4).

Writes a cmdscript that turns the view every PERIOD seconds (yaw 0, 180, 90,
270, ...) for MINUTES on each map in turn, with a perf line every few seconds.
The first map comes from the map line; the rest load with `map` + @waitload.

  python tools/bench/make_turnsoak.py out.txt --maps d2_coast_08 d3_c17_01 \
      --minutes 20 --period 1.5 [--setup "hl2u_gpu_pipeline 1"] [--selftest]

Map line: `d2_coast_08 engine htm cmdscript <out.txt>`. --selftest adds a
12 s `hl2u_debug_hang` at 20 s on the first map, to check the watchdog's
hang dump arrives (the main thread recovers).
"""
import argparse

ap = argparse.ArgumentParser()
ap.add_argument("out")
ap.add_argument("--maps", nargs="+", required=True)
ap.add_argument("--minutes", type=float, default=20)
ap.add_argument("--period", type=float, default=1.5)
ap.add_argument("--setup", default="")
ap.add_argument("--selftest", action="store_true")
a = ap.parse_args()

yaws = [180, 0, 90, 270]
lines = []
for i, m in enumerate(a.maps):
    lines.append(f"# --- {m}")
    setup = "sv_cheats 1; god; notarget; hl2u_perflog 1; setang 0 0 0"
    if a.setup:
        setup += "; " + a.setup
    lines.append(f"0      {setup}")
    t = 8.0
    if i == 0 and a.selftest:
        lines.append("20     echo HL2U: turnsoak selftest hang; hl2u_debug_hang 12")
        t = 40.0
    end = t + a.minutes * 60
    n = 0
    while t < end:
        y = yaws[n % 4]
        cmd = f"setang 0 {y} 0"
        if n % 40 == 0:
            cmd = f"echo HL2U: turnsoak {m} turn {n}; " + cmd
        lines.append(f"{t:.2f}  {cmd}")
        t += a.period
        n += 1
    if i + 1 < len(a.maps):
        lines.append(f"{t:.2f}  echo HL2U: turnsoak {m} done {n} turns; map {a.maps[i + 1]}")
        lines.append(f"{t + 0.5:.2f}  @waitload")
    else:
        lines.append(f"{t:.2f}  echo HL2U: turnsoak finished; {m} {n} turns")
open(a.out, "w", newline="\n").write("\n".join(lines) + "\n")
print(a.out, len([l for l in lines if not l.startswith('#')]), "lines")
