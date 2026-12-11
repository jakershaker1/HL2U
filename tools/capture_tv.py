#!/usr/bin/env python3
"""Grab what the Wii U's TV output shows, through a USB capture card.

    python tools/capture_tv.py --list                      # which camera indices give frames
    python tools/capture_tv.py --out shots                 # one frame -> shots/tv_<time>.png
    python tools/capture_tv.py --out load --every 0.5 --seconds 90
                                                           # a frame every 0.5 s for 90 s

The card (a UGREEN 25773 on the test PC) is a DirectShow camera to Windows;
OpenCV reads it by index. Needs opencv-python - install it into a venv, not
the system Python:

    C:\\Python314\\python.exe -m venv <dir>\\venv
    <dir>\\venv\\Scripts\\python.exe -m pip install opencv-python
    <dir>\\venv\\Scripts\\python.exe tools/capture_tv.py --list

Each saved frame's name has its time since the start; with --every the
script also prints one line per frame with its mean brightness and how much
it differs from the previous one, so a black screen (mean ~0), a frozen
picture (diff 0) and a moving one are told apart without opening the files.
docs/HARDWARE_TEST.md section 9.5.
"""

import argparse
import os
import sys
import time

try:
    import cv2
except ImportError:
    sys.exit("capture_tv: needs opencv-python (pip install opencv-python, in a venv)")


def open_cam(index, width, height):
    cap = cv2.VideoCapture(index, cv2.CAP_DSHOW)
    if not cap.isOpened():
        return None
    if width and height:
        cap.set(cv2.CAP_PROP_FRAME_WIDTH, width)
        cap.set(cv2.CAP_PROP_FRAME_HEIGHT, height)
    # The first frames after opening can be stale or black: drop a few.
    for _ in range(5):
        cap.read()
    return cap


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--device", type=int, default=int(os.environ.get("HL2U_CAPTURE_DEVICE", "0")),
                    help="camera index (default 0 or $HL2U_CAPTURE_DEVICE)")
    ap.add_argument("--list", action="store_true", help="probe indices 0-5 and print what each gives")
    ap.add_argument("--out", default=".", help="directory for the PNGs")
    ap.add_argument("--prefix", default="tv")
    ap.add_argument("--every", type=float, default=0.0, help="seconds between frames (0 = one frame)")
    ap.add_argument("--seconds", type=float, default=60.0, help="how long to record with --every")
    ap.add_argument("--width", type=int, default=1920)
    ap.add_argument("--height", type=int, default=1080)
    args = ap.parse_args()

    if args.list:
        for i in range(6):
            cap = open_cam(i, args.width, args.height)
            if cap is None:
                print("device %d: not there" % i)
                continue
            ok, frame = cap.read()
            if ok:
                print("device %d: %dx%d, mean brightness %.1f" % (i, frame.shape[1], frame.shape[0], frame.mean()))
            else:
                print("device %d: opens, no frame" % i)
            cap.release()
        return 0

    cap = open_cam(args.device, args.width, args.height)
    if cap is None:
        sys.exit("capture_tv: device %d does not open (try --list)" % args.device)
    os.makedirs(args.out, exist_ok=True)
    t0 = time.time()
    prev = None
    n = 0
    try:
        while True:
            ok, frame = cap.read()
            t = time.time() - t0
            if not ok:
                print("%7.2f s: no frame" % t, flush=True)
            else:
                path = os.path.join(args.out, "%s_%07.2f.png" % (args.prefix, t))
                cv2.imwrite(path, frame)
                small = cv2.resize(frame, (160, 90))
                diff = float(cv2.absdiff(small, prev).mean()) if prev is not None else -1.0
                prev = small
                print("%7.2f s: %s mean %.1f diff %.1f" % (t, path, frame.mean(), diff), flush=True)
                n += 1
            if args.every <= 0 or t >= args.seconds:
                break
            # Keep reading (not sleeping) so the driver's buffer stays fresh.
            target = t0 + n * args.every
            while time.time() < target:
                cap.grab()
    finally:
        cap.release()
    return 0


if __name__ == "__main__":
    sys.exit(main())
