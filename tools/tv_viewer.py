#!/usr/bin/env python3
"""Live window on the Wii U's TV output (USB capture card) with L/R audio meters.

    <venv>\\Scripts\\python.exe tools/tv_viewer.py            # device 1, 1920x1080
    <venv>\\Scripts\\python.exe tools/tv_viewer.py --device 0 --width 2560 --height 1440

Needs opencv-python, sounddevice and numpy (in a venv, as for capture_tv.py).
Windows' multi-app camera access lets this run beside tools/capture_tv.py.

Keys: q / Esc quit, s save a full-size PNG to %TEMP%, r reopen the card
(video and audio) now.

Hotplug: unplugging the card is survived. With no frame for 2 s the video is
reopened every 2 s; with no audio block for 2 s the audio device list is
re-read and the input reopened every 3 s. The window says "reconnecting".

Meters: RMS level (bar, green / yellow from -12 / red from -3) and peak
(white line, held 1.5 s) per channel in dBFS, -60..0, from the card's audio
input ("Digital Audio Interface (UGREEN ...)"); the box above a meter turns
red for 1.5 s after a clipped sample. "--" means silence or no audio.
"""

import argparse
import os
import sys
import tempfile
import threading
import time

try:
    import cv2
    import numpy as np
except ImportError:
    sys.exit("tv_viewer: needs opencv-python and numpy (pip install, in a venv)")
try:
    import sounddevice as sd
except ImportError:
    sd = None

DB_FLOOR = -60.0
METER_W = 150


class Levels:
    """RMS and held peak per channel, updated from the audio callback."""

    def __init__(self):
        self.lock = threading.Lock()
        self.rms = [DB_FLOOR, DB_FLOOR]
        self.hold = [DB_FLOOR, DB_FLOOR]
        self.hold_t = [0.0, 0.0]
        self.clip = [0.0, 0.0]
        self.status = "audio: starting"
        self.last_t = 0.0

    def update(self, block):
        now = time.time()
        with self.lock:
            for c in range(2):
                x = block[:, min(c, block.shape[1] - 1)]
                r = float(np.sqrt(np.mean(x * x))) if x.size else 0.0
                p = float(np.max(np.abs(x))) if x.size else 0.0
                rdb = 20 * np.log10(max(r, 1e-6))
                pdb = 20 * np.log10(max(p, 1e-6))
                # Fast attack, slower release, so the bar is readable.
                self.rms[c] = rdb if rdb > self.rms[c] else self.rms[c] * 0.8 + rdb * 0.2
                if pdb >= self.hold[c] or now - self.hold_t[c] > 1.5:
                    self.hold[c] = pdb
                    self.hold_t[c] = now
                if p >= 0.999:
                    self.clip[c] = now
            self.last_t = now

    def snapshot(self):
        with self.lock:
            return list(self.rms), list(self.hold), list(self.clip), self.status, self.last_t


def find_audio_device(name_hint):
    """The card's input device, preferring WASAPI, then MME, then anything."""
    apis = sd.query_hostapis()
    cands = []
    for i, d in enumerate(sd.query_devices()):
        if d["max_input_channels"] < 1 or name_hint.lower() not in d["name"].lower():
            continue
        api = apis[d["hostapi"]]["name"]
        rank = 0 if "WASAPI" in api else 1 if "MME" in api else 2
        cands.append((rank, i, d, api))
    cands.sort(key=lambda t: (t[0], t[1]))
    return cands[0] if cands else None


def stop_audio(stream):
    if stream is None:
        return
    try:
        stream.abort()
        stream.close()
    except Exception:  # noqa: BLE001 - the device may already be gone
        pass


def reset_portaudio():
    """Re-read the device list (PortAudio caches it), after a replug."""
    try:
        sd._terminate()
        sd._initialize()
    except Exception:  # noqa: BLE001
        pass


def start_audio(levels, name_hint, rate):
    levels.last_t = time.time()     # grace period before the staleness check
    if sd is None:
        levels.status = "audio: sounddevice not installed"
        return None
    found = find_audio_device(name_hint)
    if found is None:
        levels.status = "audio: no input matching '%s'" % name_hint
        return None
    _, idx, dev, api = found
    ch = min(2, dev["max_input_channels"])

    def cb(indata, frames, t, status):
        levels.update(indata)

    for sr in dict.fromkeys((rate, int(dev["default_samplerate"]))):
        try:
            st = sd.InputStream(device=idx, channels=ch, samplerate=sr, blocksize=1024,
                                dtype="float32", callback=cb)
            st.start()
            levels.status = "audio: %s (%s, %d Hz, %d ch)" % (dev["name"][:40], api, sr, ch)
            return st
        except Exception as e:  # noqa: BLE001 - report it and try the next rate
            levels.status = "audio: %s" % e
    return None


def db_to_y(db, top, bottom):
    db = max(DB_FLOOR, min(0.0, db))
    return int(bottom - (db - DB_FLOOR) / -DB_FLOOR * (bottom - top))


def draw_meters(panel, levels):
    h = panel.shape[0]
    panel[:] = (24, 24, 24)
    rms, hold, clip, status, last_t = levels.snapshot()
    top, bottom = 40, h - 60
    now = time.time()
    stale = now - last_t > 1.0
    y12 = db_to_y(-12, top, bottom)
    y3 = db_to_y(-3, top, bottom)
    for c, label in enumerate(("L", "R")):
        x0 = 22 + c * 60
        x1 = x0 + 38
        cv2.rectangle(panel, (x0, top), (x1, bottom), (50, 50, 50), -1)
        y = db_to_y(DB_FLOOR if stale else rms[c], top, bottom)
        if y < bottom:
            cv2.rectangle(panel, (x0, max(y, y12)), (x1, bottom), (60, 200, 60), -1)
        if y < y12:
            cv2.rectangle(panel, (x0, max(y, y3)), (x1, y12), (40, 210, 230), -1)
        if y < y3:
            cv2.rectangle(panel, (x0, y), (x1, y3), (50, 50, 230), -1)
        if not stale:
            yp = db_to_y(hold[c], top, bottom)
            cv2.line(panel, (x0, yp), (x1, yp), (255, 255, 255), 2)
        clipping = now - clip[c] < 1.5
        cv2.rectangle(panel, (x0, top - 22), (x1, top - 6), (40, 40, 230) if clipping else (60, 60, 60), -1)
        cv2.putText(panel, label, (x0 + 12, bottom + 22), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (230, 230, 230), 2)
        txt = "--" if stale or rms[c] <= DB_FLOOR + 0.5 else "%.0f" % rms[c]
        cv2.putText(panel, txt, (x0 + 2, bottom + 46), cv2.FONT_HERSHEY_SIMPLEX, 0.55, (200, 200, 200), 1)
    for db in (0, -6, -12, -20, -30, -40, -50, -60):
        y = db_to_y(db, top, bottom)
        cv2.line(panel, (62, y), (80, y), (120, 120, 120), 1)
        cv2.putText(panel, str(db), (122, y + 4), cv2.FONT_HERSHEY_SIMPLEX, 0.35, (150, 150, 150), 1)
    cv2.putText(panel, "dBFS", (96, top - 10), cv2.FONT_HERSHEY_SIMPLEX, 0.4, (150, 150, 150), 1)
    return status


def open_video(index, width, height):
    cap = cv2.VideoCapture(index, cv2.CAP_DSHOW)
    if not cap.isOpened():
        cap.release()
        return None
    cap.set(cv2.CAP_PROP_FRAME_WIDTH, width)
    cap.set(cv2.CAP_PROP_FRAME_HEIGHT, height)
    cap.set(cv2.CAP_PROP_BUFFERSIZE, 1)
    return cap


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--device", type=int, default=int(os.environ.get("HL2U_CAPTURE_DEVICE", "1")))
    ap.add_argument("--width", type=int, default=1920)
    ap.add_argument("--height", type=int, default=1080)
    ap.add_argument("--audio", default="UGREEN", help="substring of the audio input's name")
    ap.add_argument("--rate", type=int, default=48000)
    ap.add_argument("--window", type=int, default=1280, help="video width in the window")
    args = ap.parse_args()

    cap = open_video(args.device, args.width, args.height)
    if cap is None:
        print("tv_viewer: capture device %d does not open yet; retrying every 2 s" % args.device, flush=True)

    levels = Levels()
    stream = start_audio(levels, args.audio, args.rate)

    title = "Wii U TV (capture card)"
    cv2.namedWindow(title, cv2.WINDOW_NORMAL)
    vw = args.window
    vh = vw * 9 // 16
    cv2.resizeWindow(title, vw + METER_W, vh + 28)

    fps_t, fps_n, fps = time.time(), 0, 0.0
    frame = None
    last_ok = time.time()
    last_video_try = 0.0
    last_audio_try = time.time()
    video_state = "ok" if cap is not None else "reconnecting"
    try:
        while True:
            now = time.time()
            ok = False
            if cap is not None:
                ok, f = cap.read()
                now = time.time()
                if ok:
                    frame = f
                    fps_n += 1
                    last_ok = now
                    video_state = "ok"
                elif now - last_ok > 2.0:
                    # Unplugged (or the driver stalled): drop it and reopen.
                    cap.release()
                    cap = None
                    frame = None
                    video_state = "reconnecting"
                    print("tv_viewer: video lost; reconnecting", flush=True)
            if cap is None and now - last_video_try >= 2.0:
                last_video_try = now
                cap = open_video(args.device, args.width, args.height)
                if cap is not None:
                    last_ok = time.time()
                    print("tv_viewer: video reopened", flush=True)
            if cap is None:
                time.sleep(0.03)    # keep the window responsive, not spinning

            # Audio: no callback for 2 s means the device went away.
            if sd is not None and now - levels.last_t > 2.0 and now - last_audio_try >= 3.0:
                last_audio_try = now
                stop_audio(stream)
                stream = None
                reset_portaudio()
                levels.status = "audio: reconnecting"
                stream = start_audio(levels, args.audio, args.rate)
                if stream is None:
                    levels.last_t = 0.0     # retry on the next round
                else:
                    print("tv_viewer: %s" % levels.status, flush=True)
            if now - fps_t >= 1.0:
                fps, fps_n, fps_t = fps_n / (now - fps_t), 0, now

            if frame is not None:
                video = cv2.resize(frame, (vw, vh), interpolation=cv2.INTER_AREA)
            else:
                video = np.zeros((vh, vw, 3), np.uint8)
                msg = "reconnecting to the capture card..." if cap is None else "no signal"
                cv2.putText(video, msg, (40, 80), cv2.FONT_HERSHEY_SIMPLEX, 1.2, (200, 200, 200), 2)
            panel = np.zeros((vh, METER_W, 3), np.uint8)
            status = draw_meters(panel, levels)
            bar = np.full((28, vw + METER_W, 3), 16, np.uint8)
            info = "%s   video %s %s %.0f fps  mean %.0f   %s" % (
                time.strftime("%H:%M:%S"), video_state,
                "%dx%d" % (frame.shape[1], frame.shape[0]) if frame is not None else "-",
                fps, float(frame.mean()) if frame is not None else 0.0, status)
            cv2.putText(bar, info, (8, 19), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (210, 210, 210), 1)
            cv2.imshow(title, np.vstack([np.hstack([video, panel]), bar]))

            k = cv2.waitKey(1) & 0xFF
            if k in (ord("q"), 27):
                break
            if k == ord("s") and frame is not None:
                p = os.path.join(tempfile.gettempdir(), "hl2u_tv_%s.png" % time.strftime("%Y%m%d_%H%M%S"))
                cv2.imwrite(p, frame)
                print("saved", p, flush=True)
            if k == ord("r"):
                if cap is not None:
                    cap.release()
                cap, frame, last_video_try = None, None, 0.0
                video_state = "reconnecting"
                levels.last_t = 0.0
                last_audio_try = 0.0
            if cv2.getWindowProperty(title, cv2.WND_PROP_VISIBLE) < 1:
                break
    finally:
        stop_audio(stream)
        if cap is not None:
            cap.release()
        cv2.destroyAllWindows()
    return 0


if __name__ == "__main__":
    sys.exit(main())
