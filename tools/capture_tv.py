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
Camera sharing is OFF for the card (Windows Settings > Cameras > UGREEN 25773
> Advanced camera options), because only exclusive access gives 1080p at
60 fps. So only one program can open the card. When tools/tv_viewer.py has it,
this script reads the viewer's newest frame (%TEMP%\\hl2u_tv_latest.png,
written about every 0.5 s) instead, if it is under 3 s old. The output is the
same, and each line says "(viewer)". --no-viewer turns that off.

docs/HARDWARE_TEST.md section 9.5.
"""

import argparse
import os
import sys
import tempfile
import time

try:
    import cv2
except ImportError:
    sys.exit("capture_tv: needs opencv-python (pip install opencv-python, in a venv)")


SHARED_PNG = os.path.join(tempfile.gettempdir(), "hl2u_tv_latest.png")
SHARED_TXT = os.path.join(tempfile.gettempdir(), "hl2u_tv_latest.txt")


def viewer_frame(max_age=3.0):
    """(time, frame) of tv_viewer.py's newest shared frame, or None if stale."""
    try:
        with open(SHARED_TXT) as f:
            t = float(f.read().split()[0])
    except (OSError, ValueError, IndexError):
        return None
    if time.time() - t > max_age:
        return None
    frame = cv2.imread(SHARED_PNG)
    return (t, frame) if frame is not None else None


def open_cam(index, width, height, fps=60, fourcc="MJPG"):
    cap = cv2.VideoCapture(index, cv2.CAP_DSHOW)
    if not cap.isOpened():
        cap.release()
        return None
    if fourcc:
        cap.set(cv2.CAP_PROP_FOURCC, cv2.VideoWriter_fourcc(*fourcc))
    if fps:
        cap.set(cv2.CAP_PROP_FPS, fps)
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
    ap.add_argument("--fps", type=int, default=60)
    ap.add_argument("--fourcc", default="MJPG")
    ap.add_argument("--no-viewer", action="store_true", help="never use tv_viewer.py's shared frame")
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

    cap = open_cam(args.device, args.width, args.height, args.fps, args.fourcc)
    if cap is not None:
        ok, _ = cap.read()
        if not ok:
            cap.release()
            cap = None
    if cap is None:
        if args.no_viewer or viewer_frame() is None:
            sys.exit("capture_tv: device %d does not open (in use? is tools/tv_viewer.py running? "
                     "try --list)" % args.device)
        return from_viewer(args)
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


def from_viewer(args):
    """The card is held by tools/tv_viewer.py: save its shared frames instead."""
    os.makedirs(args.out, exist_ok=True)
    t0 = time.time()
    prev = None
    last_t = None
    n = 0
    while True:
        got = viewer_frame()
        t = time.time() - t0
        if got is None:
            print("%7.2f s: no frame (viewer's frame is stale or gone)" % t, flush=True)
        elif got[0] != last_t:
            last_t, frame = got
            path = os.path.join(args.out, "%s_%07.2f.png" % (args.prefix, t))
            cv2.imwrite(path, frame)
            small = cv2.resize(frame, (160, 90))
            diff = float(cv2.absdiff(small, prev).mean()) if prev is not None else -1.0
            prev = small
            print("%7.2f s: %s mean %.1f diff %.1f (viewer, %.1f s old)" % (
                t, path, frame.mean(), diff, time.time() - last_t), flush=True)
            n += 1
        if args.every <= 0 or t >= args.seconds:
            break
        target = t0 + max(n, 1) * args.every
        time.sleep(max(0.05, target - time.time()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
