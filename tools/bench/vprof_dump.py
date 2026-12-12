#!/usr/bin/env python3
"""Reads the hl2u_vprof_dump output of a log (tools/bench/README.md, "The
VPROF dump") and the perf lines between the tour's 'prof2 begin/end' markers.

    python tools/bench/vprof_dump.py hl2u_log.txt [--top 25] [--tag SUBSTR]
                                     [--families] [--detail] [--csv OUT]

For every dump tag (prof2_tour.txt: <map>_v1, <map>_v2): frame / scoped /
unscoped ms, the largest sites by exclusive ms per frame, the budget-group
families, ParallelProcess, workers and thread CPU time. For every
'prof2 begin/end' stretch (also <map>_v0, the profiler off): the frame-
weighted fps, frame, cpu, wait and gpu of the perf lines inside it.
"""
import argparse
import re
from collections import OrderedDict, defaultdict

FAMILIES = OrderedDict([
    ("world", ["World Rendering", "Displacement_Rendering", "Overlays", "3D Skybox",
               "Brush_Model_Rendering", "Occlusion"]),
    ("models", ["Other_Model_Rendering", "Static_Prop_Rendering", "Detail_Prop_Rendering",
                "Fast Path Model Rendering", "Light_Cache"]),
    ("anim", ["Client_Animation"]),
    ("shadow", ["Shadow_Rendering", "Flashlight Shadows", "Dynamic_Light_Rendering"]),
    ("fx", ["Particle/Effect_Rendering", "Particle Simulation", "Ropes"]),
    ("view", ["CViewRender::Render", "ClientLeafSystem", "ComputeTranslucentRenderLeaf",
              "BuildRenderablesList", "DrawOpaqueRenderables", "DrawTranslucentRenderables",
              "PreRender"]),
    ("vgui", ["VGUI"]),
    ("sound", ["Sound", "CBaseEntity::EmitSound"]),
    ("srvsim", ["Game", "NPCs", "Physics", "Server Animation", "Player"]),
    ("net", ["Networking", "ComputeClientPacks", "CheckTransmit"]),
    ("clsim", ["Client Simulation", "Prediction", "Interpolation", "Input"]),
    ("shader", ["Mesh_Draw_Shader"]),
    ("gx2", ["GX2_Backend_Pass"]),
    ("swap", ["Swap_Buffers"]),
])
GROUP_FAMILY = {g: f for f, gs in FAMILIES.items() for g in gs}

R_DUMP = re.compile(r"HL2U: vdump: (\S+) map (\S+) frames (\d+) secs ([\d.]+) \| frame ([\d.]+) "
                    r"scoped ([\d.]+) unscoped (-?[\d.]+) \| detail (\d) \| scopes (\d+) overflow (\d+)")
R_SITE = re.compile(r"HL2U: vsite: (\S+) ([\d.]+) ([\d.]+) ([\d.]+) d(\d) (.*?)\|(.*)$")
R_PP = re.compile(r"HL2U: vpp: (\S+) work ([\d.]+) join ([\d.]+) calls ([\d.]+) items ([\d.]+) \| (.*)$")
R_WORK = re.compile(r"HL2U: vworkers: (\S+) (.*)$")
R_THR = re.compile(r"HL2U: vthread: (\S+) (.*)$")
R_MARK = re.compile(r"HL2U: prof2 (begin|end) (\S+)")
R_PERF = re.compile(r"HL2U: perf: (\S+) .*?\| frame avg ([\d.]+) p95 ([\d.]+) max ([\d.]+) \| "
                    r"cpu avg ([\d.]+) max ([\d.]+) \| wait avg ([\d.]+) \| gpu (?:avg ([\d.]+)|n/a).*?"
                    r"host in/sv/cl/rend/snd/cldll/exec ([\d./]+) .*?\| n (\d+)")


def parse(path):
    dumps = OrderedDict()
    stretches = OrderedDict()
    open_tag = None
    for raw in open(path, encoding="utf-8", errors="replace"):
        line = raw.rstrip("\r\n")
        i = line.find("HL2U: ")
        if i < 0:
            continue
        line = line[i:]
        m = R_MARK.search(line)
        if m:
            if m.group(1) == "begin":
                open_tag = m.group(2)
                stretches[open_tag] = []
            elif open_tag == m.group(2):
                open_tag = None
            continue
        m = R_PERF.match(line)
        if m and open_tag:
            host = [float(x) for x in m.group(9).split("/")]
            stretches[open_tag].append(dict(
                frame=float(m.group(2)), p95=float(m.group(3)), cpu=float(m.group(5)),
                wait=float(m.group(7)), gpu=float(m.group(8)) if m.group(8) else 0.0,
                host=host, n=int(m.group(10))))
            continue
        m = R_DUMP.match(line)
        if m:
            dumps[m.group(1)] = dict(
                map=m.group(2), frames=int(m.group(3)), secs=float(m.group(4)),
                frame=float(m.group(5)), scoped=float(m.group(6)), unscoped=float(m.group(7)),
                detail=int(m.group(8)), scopes=int(m.group(9)), overflow=int(m.group(10)),
                sites=[], pp=[], workers="", threads=[])
            continue
        m = R_SITE.match(line)
        if m and m.group(1) in dumps:
            dumps[m.group(1)]["sites"].append(dict(
                excl=float(m.group(2)), incl=float(m.group(3)), calls=float(m.group(4)),
                detail=int(m.group(5)), group=m.group(6), name=m.group(7)))
            continue
        m = R_PP.match(line)
        if m and m.group(1) in dumps:
            dumps[m.group(1)]["pp"].append((m.group(6), float(m.group(2)), float(m.group(3)),
                                            float(m.group(4)), float(m.group(5))))
            continue
        m = R_WORK.match(line)
        if m and m.group(1) in dumps:
            dumps[m.group(1)]["workers"] = m.group(2)
            continue
        m = R_THR.match(line)
        if m and m.group(1) in dumps:
            dumps[m.group(1)]["threads"].append(m.group(2))
    return dumps, stretches


def stretch_summary(rows):
    n = sum(r["n"] for r in rows)
    if not n:
        return None
    avg = lambda k: sum(r[k] * r["n"] for r in rows) / n
    host = [sum(r["host"][i] * r["n"] for r in rows) / n for i in range(7)]
    fr = avg("frame")
    return dict(n=n, fps=1000.0 / fr if fr else 0, frame=fr, p95=avg("p95"), cpu=avg("cpu"),
                wait=avg("wait"), gpu=avg("gpu"), host=host)


def families(d):
    fam = defaultdict(float)
    for s in d["sites"]:
        fam[GROUP_FAMILY.get(s["group"], "other:" + s["group"])] += s["excl"]
    return fam


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--top", type=int, default=25)
    ap.add_argument("--tag", default="")
    ap.add_argument("--families", action="store_true", help="print the family table only")
    ap.add_argument("--detail", action="store_true", help="also list detail-1 sites in v2 dumps")
    ap.add_argument("--csv", help="write every site of every dump to this CSV")
    a = ap.parse_args()
    dumps, stretches = parse(a.log)

    print("== stretches (perf lines between prof2 markers; ms, frame-weighted)")
    print("%-22s %5s %6s %6s %6s %6s %6s %6s  host sv/cl/rend/snd/cldll" %
          ("tag", "n", "fps", "frame", "p95", "cpu", "wait", "gpu"))
    for tag, rows in stretches.items():
        if a.tag not in tag:
            continue
        s = stretch_summary(rows)
        if not s:
            print("%-22s (no perf lines)" % tag)
            continue
        print("%-22s %5d %6.1f %6.2f %6.2f %6.2f %6.2f %6.2f  %s" % (
            tag, s["n"], s["fps"], s["frame"], s["p95"], s["cpu"], s["wait"], s["gpu"],
            "/".join("%.1f" % h for h in s["host"][1:6])))

    if a.families:
        keys = list(FAMILIES) + ["other"]
        print("\n== families (exclusive ms/frame)")
        print("%-22s %6s %6s %6s" % ("tag", "frame", "unsc", "maxd") + "".join(" %6s" % k for k in keys))
        for tag, d in dumps.items():
            if a.tag not in tag:
                continue
            fam = families(d)
            other = sum(v for k, v in fam.items() if k.startswith("other:"))
            print("%-22s %6.2f %6.2f %6d" % (tag, d["frame"], d["unscoped"], d["detail"]) +
                  "".join(" %6.2f" % fam.get(k, 0.0) for k in FAMILIES) + " %6.2f" % other)
        return

    for tag, d in dumps.items():
        if a.tag not in tag:
            continue
        print("\n== %s (%s): %d frames, %.1f s | frame %.2f scoped %.2f unscoped %.2f | detail %d | "
              "scopes/f %d overflow %d" % (tag, d["map"], d["frames"], d["secs"], d["frame"],
                                          d["scoped"], d["unscoped"], d["detail"], d["scopes"],
                                          d["overflow"]))
        sites = d["sites"] if (a.detail or not d["detail"]) else d["sites"]
        print("   %-50s %-26s %7s %7s %7s" % ("site", "group", "excl", "incl", "calls"))
        for s in sites[:a.top]:
            print("   %-50s %-26s %7.3f %7.3f %7.1f%s" % (s["name"][-50:], s["group"][:26], s["excl"],
                                                       s["incl"], s["calls"], " d1" if s["detail"] else ""))
        fam = families(d)
        print("   families: " + ", ".join("%s %.2f" % (k, v) for k, v in
                                          sorted(fam.items(), key=lambda x: -x[1]) if v >= 0.05))
        for p in d["pp"]:
            print("   pp %-40s work %.3f join %.3f calls %.2f items %.1f" % (p[0][:40], p[1], p[2], p[3], p[4]))
        if d["workers"]:
            print("   workers " + d["workers"])
        for t in d["threads"]:
            print("   thread " + t)

    if a.csv:
        with open(a.csv, "w") as f:
            f.write("tag,map,detail,excl,incl,calls,site_detail,group,name\n")
            for tag, d in dumps.items():
                for s in d["sites"]:
                    f.write('%s,%s,%d,%.4f,%.4f,%.2f,%d,"%s","%s"\n' % (
                        tag, d["map"], d["detail"], s["excl"], s["incl"], s["calls"], s["detail"],
                        s["group"], s["name"].replace('"', "'")))


if __name__ == "__main__":
    main()
