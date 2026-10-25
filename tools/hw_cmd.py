#!/usr/bin/env python3
"""Send console commands to HL2U on a real Wii U and print what it logs back.

    python tools/hw_cmd.py "sv_cheats 1" "noclip"          # two commands, 2 s of output
    python tools/hw_cmd.py --wait 10 "map d1_trainstation_02"
    python tools/hw_cmd.py --until "cmdscript: client is in the game" --wait 300 ""
    python tools/hw_cmd.py "!status"                       # the kit's own commands start with !

Each argument is one line for the console's remote console (TCP 4406,
engine_port/platform/wiiu/debugkit_wiiu.cpp): a console command, run on the
main thread through the engine's command buffer, or one of the kit's own
(!ping, !status, !shot, !put, !launch, !quit). Everything the game logs from the
moment of connecting is printed until --wait seconds pass or a line matches
--until. Exit status: 0, 1 if --until never matched, 2 if the console was not
reachable. docs/HARDWARE_TEST.md section 9.
"""

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hw_kit  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("commands", nargs="+", help="command lines (an empty string sends nothing)")
    ap.add_argument("--host", default=hw_kit.DEFAULT_HOST)
    ap.add_argument("--wait", type=float, default=2.0, help="seconds of output to show (default 2)")
    ap.add_argument("--until", help="stop as soon as a line matches this regex")
    ap.add_argument("--quiet", action="store_true", help="print only the line that matched --until")
    args = ap.parse_args()

    con = hw_kit.connect_or_die(args.host)
    for c in args.commands:
        if c:
            con.send_line(c)
    echo = None if args.quiet else print
    try:
        if args.until:
            m = con.wait_for(args.until, args.wait, echo)
            if m and args.quiet:
                print(m.string)
            return 0 if m else 1
        for ev in con.events(args.wait):
            if ev[0] == "line" and echo:
                echo(ev[1])
            elif ev[0] == "blob":
                print("[blob %s, %d bytes, not saved - use hw_shot.py]" % (ev[1], len(ev[2])))
    except ConnectionError as e:
        print("hw_cmd: %s" % e, file=sys.stderr)
        return 3
    finally:
        con.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
