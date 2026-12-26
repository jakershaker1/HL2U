#!/usr/bin/env python3
"""Take a screenshot of HL2U on a real Wii U and fetch it to the PC.

    python tools/hw_shot.py                       # TV + GamePad -> ./hw_shots/shotNNN_{tv,drc}.png
    python tools/hw_shot.py menu --tv --out C:/tmp/shots
    python tools/hw_shot.py lamp --console        # through the hl2u_screenshot console command
    python tools/hw_shot.py lamp --ftp            # game NOT running: fetch sd:/wiiu/hl2u/screenshots/lamp_*.tga

Mid-game (the default) the picture comes back over the remote-console
connection (TCP 4406): "!shot" asks the kit for one directly, which works
from the first frame, before the engine console exists; --console sends
"hl2u_screenshot" instead, which needs the engine up. Either way the console
also writes sd:/wiiu/hl2u/screenshots/<name>_tv.tga / _drc.tga unless
--nosave. Saved here as .tga (as sent) and .png. Under Cemu the readback is
impossible and the console answers with a .err blob saying so.
docs/HARDWARE_TEST.md section 9.
"""

import argparse
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hw_kit  # noqa: E402


def save(out_dir, name, data):
    os.makedirs(out_dir, exist_ok=True)
    path = os.path.join(out_dir, name)
    with open(path, "wb") as f:
        f.write(data)
    if name.endswith(".tga"):
        png = path[:-4] + ".png"
        with open(png, "wb") as f:
            f.write(hw_kit.tga_to_png(data))
        return png
    return path


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("name", nargs="?", default="", help="file name stem (letters, digits, _ -)")
    ap.add_argument("--host", default=hw_kit.DEFAULT_HOST)
    ap.add_argument("--tv", action="store_true", help="TV only")
    ap.add_argument("--drc", action="store_true", help="GamePad only")
    ap.add_argument("--out", default="hw_shots", help="directory for the files (default ./hw_shots)")
    ap.add_argument("--console", action="store_true", help="use the hl2u_screenshot console command")
    ap.add_argument("--nosave", action="store_true", help="do not write it to the SD card as well")
    ap.add_argument("--ftp", action="store_true", help="fetch an earlier one from the SD card over FTP")
    ap.add_argument("--wait", type=float, default=30.0, help="seconds to wait for it (default 30)")
    args = ap.parse_args()

    which = ["tv"] if args.tv and not args.drc else ["drc"] if args.drc and not args.tv else ["tv", "drc"]

    if args.ftp:
        if not args.name:
            sys.exit("hw_shot: --ftp needs the name")
        ok = True
        for w in which:
            fname = "%s_%s.tga" % (args.name, w)
            url = "ftp://%s/fs/vol/external01/wiiu/hl2u/screenshots/%s" % (args.host, fname)
            r = subprocess.run(["curl", "-sS", "--fail", "--user", os.environ.get("HL2U_FTP_USER", "anonymous:"), url], capture_output=True)
            if r.returncode != 0:
                print("hw_shot: %s: %s" % (fname, r.stderr.decode().strip()), file=sys.stderr)
                ok = False
                continue
            print(save(args.out, fname, r.stdout))
        return 0 if ok else 1

    con = hw_kit.connect_or_die(args.host)
    flags = [] if which == ["tv", "drc"] else which
    if args.nosave:
        flags.append("nosave")
    if args.console:
        con.send_line(" ".join(["hl2u_screenshot", args.name] + flags).replace("  ", " "))
    else:
        con.send_line(" ".join(["!shot", args.name] + flags).replace("  ", " "))

    want = len(which)
    got, failed = 0, 0
    deadline = time.time() + args.wait
    try:
        for ev in con.events(args.wait):
            if ev[0] == "line":
                if "HL2U: screenshot:" in ev[1] or "HL2U: rcon:" in ev[1]:
                    print(ev[1])
                if "one is already pending" in ev[1] or "!shot refused" in ev[1]:
                    return 1
                continue
            _, name, data = ev
            if name.endswith(".err"):
                print("hw_shot: %s: %s" % (name[:-4], data.decode("utf-8", "replace")), file=sys.stderr)
                failed += 1
            else:
                print(save(args.out, name, data))
                got += 1
            if got + failed >= want:
                break
            if time.time() > deadline:
                break
    except (ConnectionError, TimeoutError) as e:
        print("hw_shot: %s" % e, file=sys.stderr)
    finally:
        con.close()
    if got < want:
        print("hw_shot: got %d of %d pictures" % (got, want), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
