#!/usr/bin/env python3
"""Summarise a host_thread_mode A/B run (htm_ab.txt; docs/RENDERER.md 17).

    python tools/bench/htm_ab.py <log> [--marker htmab]

Takes the 'HL2U: perf:' lines between 'HL2U: <marker> begin <map>_t<mode><n>'
and the matching 'end' (the first perf line after a begin is dropped: half
of its window is the previous stretch), weights them by their frame count
'n', and prints per map and mode: fps, frame avg/p95, cpu (main thread up to
Present), wait, gpu, the host segments (sv is the server frame wherever it
ran: on the worker with mode 1), and with mode 1 the '| htm' figures (main
thread's wait for the server job per frame, jobs run inline). Then per map
the change from mode 0 to mode 1.

Works on the SD log (hl2u_log.txt) or the UDP log; the Cemu console cuts long
lines, so its log lacks the '| htm' field.
"""
import argparse
import re
from collections import OrderedDict

from perf_summary import PERF, HOST_NAMES

HTM = re.compile(r"\| htm (?P<fr>\d+)/(?P<all>\d+) wait (?P<wait>[\d.]+) inl (?P<inl>\d+) offm (?P<offm>\d+)")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("--marker", default="htmab")
    args = ap.parse_args()
    mark = re.compile(r"HL2U: %s (begin|end) (\S+)_t(\d)(\d*)" % re.escape(args.marker))

    acc = OrderedDict()   # (map, mode) -> sums
    cur = None
    skip = False
    with open(args.log, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            mm = mark.search(line)
            if mm:
                if mm.group(1) == "begin":
                    cur = (mm.group(2), int(mm.group(3)))
                    skip = True
                else:
                    cur = None
                continue
            if cur is None:
                continue
            m = PERF.search(line)
            if not m:
                continue
            if skip:
                skip = False
                continue
            n = int(m.group("n"))
            a = acc.setdefault(cur, {"n": 0, "frame": 0.0, "p95": 0.0, "cpu": 0.0, "wait": 0.0,
                                     "gpu": 0.0, "gn": 0, "host": [0.0] * 7, "hw": 0.0, "hn": 0,
                                     "inl": 0, "offm": 0})
            a["n"] += n
            a["frame"] += float(m.group("favg")) * n
            a["p95"] += float(m.group("fp95")) * n
            a["cpu"] += float(m.group("cavg")) * n
            a["wait"] += float(m.group("wavg")) * n
            if m.group("gavg") is not None:
                a["gpu"] += float(m.group("gavg")) * n
                a["gn"] += n
            for i, v in enumerate(m.group("host").split("/")):
                a["host"][i] += float(v) * n
            h = HTM.search(line)
            if h:
                fr = int(h.group("fr"))
                a["hw"] += float(h.group("wait")) * fr
                a["hn"] += fr
                a["inl"] += int(h.group("inl"))
                a["offm"] += int(h.group("offm"))

    print("%-20s %4s %6s %6s %6s %6s %5s %5s  %-34s %s" % (
        "map", "htm", "fps", "frame", "p95", "cpu", "wait", "gpu",
        "host " + "/".join(HOST_NAMES), "htm wait/inl/offm"))
    res = {}
    for (mp, mode), a in acc.items():
        n = a["n"] or 1
        frame = a["frame"] / n
        row = {"fps": 1000.0 / frame if frame else 0.0, "frame": frame, "cpu": a["cpu"] / n,
               "sv": a["host"][1] / n}
        res[(mp, mode)] = row
        print("%-20s %4d %6.1f %6.1f %6.1f %6.1f %5.1f %5s  %-34s %s" % (
            mp, mode, row["fps"], frame, a["p95"] / n, row["cpu"], a["wait"] / n,
            "%.1f" % (a["gpu"] / a["gn"]) if a["gn"] else "n/a",
            "/".join("%.1f" % (x / n) for x in a["host"]),
            "%.2f/%d/%d" % (a["hw"] / a["hn"], a["inl"], a["offm"]) if a["hn"] else "-"))
    print()
    print("%-20s %8s %8s %8s" % ("map", "fps 0>1", "cpu 0>1", "d cpu"))
    for mp in OrderedDict((k[0], 1) for k in res):
        if (mp, 0) in res and (mp, 1) in res:
            r0, r1 = res[(mp, 0)], res[(mp, 1)]
            print("%-20s %3.1f>%3.1f %3.1f>%3.1f %+8.1f" % (mp, r0["fps"], r1["fps"], r0["cpu"], r1["cpu"],
                                                         r1["cpu"] - r0["cpu"]))


if __name__ == "__main__":
    main()
