#!/usr/bin/env python3
"""Summarise the 'HL2U: vprof' lines of a log (tools/bench/README.md, "The VPROF log").

    python tools/bench/vprof_summary.py <log> [<log> ...] [--skip-first N] [--top N]

Per map: the main thread's ms/frame by VPROF budget group (exclusive), the
largest scopes (inclusive/exclusive), ParallelProcess work and join wait, and
job-worker busy time per core, averaged over the map's 2 s windows (weighted
by frames). The first N windows after each map change are dropped (default 2,
as perf_summary.py does). Use the SD-card log (hl2u_log.txt): the lines are
long and the UDP log may cut them.

The line formats are written by HL2U_VProfReport (engine_port/platform/wiiu/
vprof_lite_wiiu.cpp); keep the two in step.
"""
import argparse
import re
from collections import OrderedDict, defaultdict

HEAD = re.compile(r"HL2U: vprof: (?P<map>\S+) n (?P<n>\d+) \| frame (?P<frame>[\d.]+) "
                  r"scoped (?P<scoped>[\d.]+) unscoped (?P<unscoped>-?[\d.]+) \| groups excl:(?P<groups>.*)$")
GROUPS2 = re.compile(r"HL2U: vprof groups2: (?P<map>\S+) \|(?P<groups>.*)$")
GROUP = re.compile(r" (?P<name>.+?) (?P<ms>\d+\.\d\d)(?= |$)")
NODES = re.compile(r"HL2U: vprof nodes\d: (?P<map>\S+) \(incl/excl ms, calls per frame\):(?P<rest>.*)$")
NODE = re.compile(r" (?P<name>.+?) (?P<incl>\d+\.\d\d)/(?P<excl>\d+\.\d\d) x(?P<calls>[\d.]+)(?= |$)")
JOBS = re.compile(r"HL2U: vprof jobs: (?P<map>\S+) \| pp main work (?P<work>[\d.]+) join wait (?P<join>[\d.]+) \| "
                  r"worker busy core0 (?P<c0>[\d.]+) \((?P<j0>[\d.]+) jobs\) core2 (?P<c2>[\d.]+) \((?P<j2>[\d.]+) jobs\) "
                  r"core1 (?P<c1>[\d.]+) \| scopes (?P<scopes>\d+) overflow (?P<ovf>\d+) \|(?P<rest>.*)$")
PP = re.compile(r" (?P<name>.+?) (?P<work>\d+\.\d\d)\+(?P<join>\d+\.\d\d) x(?P<calls>[\d.]+) items (?P<items>[\d.]+)(?= |$)")


class MapStats:
    def __init__(self):
        self.windows = 0
        self.frames = 0
        self.sum = defaultdict(float)      # scalar fields, frame-weighted
        self.groups = defaultdict(float)
        self.nodes = defaultdict(lambda: [0.0, 0.0, 0.0])
        self.pp = defaultdict(lambda: [0.0, 0.0, 0.0, 0.0])
        self.jobs_frames = 0
        self.node_frames = 0

    def avg(self, key, frames=None):
        f = frames if frames is not None else self.frames
        return self.sum[key] / f if f else 0.0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("logs", nargs="+")
    ap.add_argument("--skip-first", type=int, default=2)
    ap.add_argument("--top", type=int, default=14)
    args = ap.parse_args()

    maps = OrderedDict()
    last_map, since, cur_n, keep = None, 0, 0, False
    for path in args.logs:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            for line in f:
                line = line.rstrip("\r\n")
                m = HEAD.search(line)
                if m:
                    name = m.group("map")
                    if name != last_map:
                        last_map, since = name, 0
                    since += 1
                    keep = since > args.skip_first
                    if not keep:
                        continue
                    st = maps.setdefault(name, MapStats())
                    n = int(m.group("n"))
                    cur_n = n
                    st.windows += 1
                    st.frames += n
                    for k in ("frame", "scoped", "unscoped"):
                        st.sum[k] += float(m.group(k)) * n
                    for g in GROUP.finditer(m.group("groups")):
                        st.groups[g.group("name")] += float(g.group("ms")) * n
                    continue
                if not keep:
                    continue
                m = GROUPS2.search(line)
                if m and m.group("map") in maps:
                    st = maps[m.group("map")]
                    for g in GROUP.finditer(m.group("groups")):
                        st.groups[g.group("name")] += float(g.group("ms")) * cur_n
                    continue
                m = NODES.search(line)
                if m and m.group("map") in maps:
                    st = maps[m.group("map")]
                    if line.find("nodes1:") >= 0:
                        st.node_frames += cur_n
                    for nd in NODE.finditer(m.group("rest")):
                        e = st.nodes[nd.group("name")]
                        e[0] += float(nd.group("incl")) * cur_n
                        e[1] += float(nd.group("excl")) * cur_n
                        e[2] += float(nd.group("calls")) * cur_n
                    continue
                m = JOBS.search(line)
                if m and m.group("map") in maps:
                    st = maps[m.group("map")]
                    st.jobs_frames += cur_n
                    for k in ("work", "join", "c0", "j0", "c2", "j2", "c1", "scopes"):
                        st.sum["jobs_" + k] += float(m.group(k)) * cur_n
                    for p in PP.finditer(m.group("rest")):
                        e = st.pp[p.group("name")]
                        for i, k in enumerate(("work", "join", "calls", "items")):
                            e[i] += float(p.group(k)) * cur_n

    for name, st in maps.items():
        if not st.frames:
            continue
        print("== %s: %d windows, %d frames | main thread %.2f ms/frame, in VPROF scopes %.2f, outside %.2f"
              % (name, st.windows, st.frames, st.avg("frame"), st.avg("scoped"), st.avg("unscoped")))
        print("   groups (exclusive ms/frame):")
        for g, v in sorted(st.groups.items(), key=lambda kv: -kv[1])[:args.top]:
            print("     %-34s %6.2f" % (g, v / st.frames))
        nf = st.node_frames or st.frames
        print("   scopes (inclusive / exclusive ms/frame, calls/frame; a scope missing from a window's top 24 counts 0 there):")
        for nd, e in sorted(st.nodes.items(), key=lambda kv: -kv[1][0])[:args.top]:
            print("     %-46s %6.2f %6.2f %7.1f" % (nd, e[0] / nf, e[1] / nf, e[2] / nf))
        jf = st.jobs_frames
        if jf:
            print("   jobs: ParallelProcess main work %.2f + join wait %.2f ms/frame | workers busy core0 %.2f (%.1f jobs) core2 %.2f (%.1f jobs) ms/frame | %d scopes/frame"
                  % (st.avg("jobs_work", jf), st.avg("jobs_join", jf), st.avg("jobs_c0", jf), st.avg("jobs_j0", jf),
                     st.avg("jobs_c2", jf), st.avg("jobs_j2", jf), st.avg("jobs_scopes", jf)))
            for p, e in sorted(st.pp.items(), key=lambda kv: -(kv[1][0] + kv[1][1])):
                print("     %-42s work %5.2f join %5.2f calls %4.1f items %6.1f" % (p, e[0] / jf, e[1] / jf, e[2] / jf, e[3] / jf))
        print()


if __name__ == "__main__":
    main()
