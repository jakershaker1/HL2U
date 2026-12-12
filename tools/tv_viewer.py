#!/usr/bin/env python3
"""Live window on the Wii U's TV output (USB capture card) with L/R audio meters.

    <venv>\\Scripts\\python.exe tools/tv_viewer.py            # device 1, 1920x1080
    <venv>\\Scripts\\python.exe tools/tv_viewer.py --device 0 --width 2560 --height 1440

Needs opencv-python, sounddevice and numpy (in a venv, as for capture_tv.py).
Windows' multi-app camera access lets this run beside tools/capture_tv.py.

Keys: q / Esc quit, s save a full-size PNG to %TEMP%, r reopen the card
(video and audio) now, c calibration on/off.

Format: 1920x1080 at 60 fps, raw YUY2 through Media Foundation, decoded as
BT.709 limited range by tools/capture_io.py on a reader thread (OpenCV's own
conversion uses BT.601 and shifts saturated colours). If
tools/capture_calibration.json exists it is applied before the final clip
(--no-calib to start without it). --dshow goes back to OpenCV's DirectShow
BGR. 60 fps needs Windows' "Allow multiple apps to use camera" OFF for the
UGREEN card (Settings > Bluetooth & devices > Cameras > UGREEN 25773 >
Advanced camera options); with it on, Windows offers only 30 fps modes. The
status bar shows the path, the card's frame rate and the window's.

Shared frame: with sharing off only one program can open the card, so this
window writes its newest frame (full size) about every 0.5 s to
%TEMP%\\hl2u_tv_latest.png, with hl2u_tv_latest.txt beside it ("<unix time>
<mean> <w>x<h> <kind>", kind raw709, raw709+cal or dshow). tools/capture_tv.py
reads that file when it cannot open the card itself; capture_calibrate.py
measure refuses calibrated shared frames.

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
    import capture_io
    import cv2
    import numpy as np
except ImportError:
    sys.exit("tv_viewer: needs opencv-python and numpy (pip install, in a venv)")
try:
    import sounddevice as sd
except ImportError:
    sd = None

DB_FLOOR = -60.0
SHARED_PNG = os.path.join(tempfile.gettempdir(), "hl2u_tv_latest.png")
SHARED_TXT = os.path.join(tempfile.gettempdir(), "hl2u_tv_latest.txt")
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


class SharedWriter:
    """Writes the newest frame for tools/capture_tv.py on its own thread, so a
    PNG encode (20-40 ms at 1080p) never stalls the window."""

    def __init__(self):
        self.cv = threading.Condition()
        self.frame = None
        threading.Thread(target=self.run, daemon=True).start()

    def put(self, frame, kind="dshow"):
        with self.cv:
            self.frame, self.kind = frame, kind
            self.cv.notify()

    def run(self):
        while True:
            with self.cv:
                while self.frame is None:
                    self.cv.wait()
                frame, self.frame, kind = self.frame, None, self.kind
            try:
                tmp = SHARED_PNG + ".tmp.png"
                if cv2.imwrite(tmp, frame, [cv2.IMWRITE_PNG_COMPRESSION, 1]):
                    os.replace(tmp, SHARED_PNG)
                    with open(SHARED_TXT + ".tmp", "w") as f:
                        f.write("%.3f %.1f %dx%d %s\n" % (time.time(), float(frame.mean()),
                                                         frame.shape[1], frame.shape[0], kind))
                    os.replace(SHARED_TXT + ".tmp", SHARED_TXT)
            except OSError:
                pass    # a reader had it open; the next write wins


class VideoGrabber:
    """Owns the card on its own thread: reads, decodes (capture_io: raw YUY2
    -> BT.709, calibrated if a calibration is loaded) and keeps the newest
    frame, so decoding runs beside the window's drawing. Also does the
    hotplug handling: no frame for 2 s -> reopen every 2 s; stuck below
    10 fps for 5 s after opening -> reopen."""

    def __init__(self, args):
        self.args = args
        self.lock = threading.Lock()
        self.frame, self.seq, self.fps = None, 0, 0.0
        self.state, self.desc = "reconnecting", "-"
        self.reopen_req = False
        self.calib_on = not args.no_calib
        self.calib_changed = False
        self.stop = False
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def latest(self):
        with self.lock:
            return self.frame, self.seq, self.fps, self.state, self.desc

    def reopen(self):
        self.reopen_req = True

    def toggle_calib(self):
        self.calib_on = not self.calib_on
        self.calib_changed = True

    def _open(self):
        a = self.args
        cap = capture_io.open_capture(a.device, a.width, a.height, a.fps, a.fourcc, raw=not a.dshow,
                                      calibrated=self.calib_on, calib_path=a.calib)
        return cap.start_reader() if cap is not None else None

    def run(self):
        cap = None
        last_try = 0.0
        last_ok = opened_t = time.time()
        fps_t, fps_n = time.time(), 0
        last_slow_reopen = 0.0
        while not self.stop:
            now = time.time()
            if self.reopen_req:
                self.reopen_req = False
                if cap is not None:
                    cap.release()
                cap, last_try = None, 0.0
                with self.lock:
                    self.frame, self.state = None, "reconnecting"
            if cap is None:
                if now - last_try < 2.0:
                    time.sleep(0.05)
                    continue
                last_try = now
                cap = self._open()
                if cap is None:
                    continue
                last_ok = opened_t = time.time()
                with self.lock:
                    self.state, self.desc = "ok", cap.describe()
                print("tv_viewer: video opened: %s" % cap.describe(), flush=True)
            if self.calib_changed:
                self.calib_changed = False
                if cap.kind == "raw709":
                    cap.set_corrector(capture_io.load_corrector(self.args.calib) if self.calib_on else None)
                    with self.lock:
                        self.desc = cap.describe()
            ok, f = cap.read()
            now = time.time()
            if ok:
                last_ok = now
                fps_n += 1
                with self.lock:
                    self.frame, self.seq, self.state = f, self.seq + 1, "ok"
            elif now - last_ok > 2.0:
                # Unplugged (or the driver stalled): drop it and reopen.
                cap.release()
                cap = None
                with self.lock:
                    self.frame, self.state = None, "reconnecting"
                print("tv_viewer: video lost; reconnecting", flush=True)
                continue
            if now - fps_t >= 1.0:
                fps = fps_n / (now - fps_t)
                fps_t, fps_n = now, 0
                with self.lock:
                    self.fps = fps
                # The card sometimes opens stuck at ~1 fps with a black
                # picture; reopening fixes it. Also covers "no signal".
                if fps < 10 and now - opened_t > 5 and now - last_slow_reopen > 10:
                    last_slow_reopen = now
                    print("tv_viewer: video stuck at %.0f fps; reopening" % fps, flush=True)
                    self.reopen_req = True
        if cap is not None:
            cap.release()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--device", type=int, default=int(os.environ.get("HL2U_CAPTURE_DEVICE", "1")))
    ap.add_argument("--width", type=int, default=1920)
    ap.add_argument("--height", type=int, default=1080)
    ap.add_argument("--audio", default="UGREEN", help="substring of the audio input's name")
    ap.add_argument("--rate", type=int, default=48000)
    ap.add_argument("--window", type=int, default=1280, help="video width in the window")
    ap.add_argument("--fps", type=int, default=60)
    ap.add_argument("--fourcc", default="MJPG", help="DirectShow fallback only (MJPG, YUY2, NV12; '' = driver default)")
    ap.add_argument("--dshow", action="store_true", help="OpenCV's DirectShow BGR instead of the raw BT.709 decode")
    ap.add_argument("--no-calib", action="store_true", help="start without tools/capture_calibration.json")
    ap.add_argument("--calib", default=capture_io.DEFAULT_CALIB, help="calibration file")
    ap.add_argument("--share-every", type=float, default=0.5, help="seconds between shared-frame writes (0 = off)")
    ap.add_argument("--seconds", type=float, default=0, help="quit after this long (0 = run until closed)")
    args = ap.parse_args()

    grabber = VideoGrabber(args)
    levels = Levels()
    stream = start_audio(levels, args.audio, args.rate)

    title = "Wii U TV (capture card)"
    cv2.namedWindow(title, cv2.WINDOW_NORMAL)
    vw = args.window
    vh = vw * 9 // 16
    cv2.resizeWindow(title, vw + METER_W, vh + 28)

    t_start = time.time()
    disp_t, disp_n, disp_fps = time.time(), 0, 0.0
    last_seq = -1
    last_share = 0.0
    writer = SharedWriter()
    last_audio_try = time.time()
    video = None
    try:
        while True:
            now = time.time()
            frame, seq, cap_fps, video_state, desc = grabber.latest()
            new = frame is not None and seq != last_seq
            if new:
                last_seq = seq
                disp_n += 1
                if args.share_every > 0 and now - last_share >= args.share_every:
                    last_share = now
                    kind = desc.split()[0] if desc != "-" else "dshow"
                    writer.put(frame, kind + ("+cal" if "calibrated" in desc else ""))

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
            if now - disp_t >= 1.0:
                disp_fps, disp_n, disp_t = disp_n / (now - disp_t), 0, now

            if frame is None:
                video = np.zeros((vh, vw, 3), np.uint8)
                msg = "reconnecting to the capture card..." if video_state != "ok" else "no signal"
                cv2.putText(video, msg, (40, 80), cv2.FONT_HERSHEY_SIMPLEX, 1.2, (200, 200, 200), 2)
            elif new or video is None:
                video = cv2.resize(frame, (vw, vh), interpolation=cv2.INTER_AREA)
            panel = np.zeros((vh, METER_W, 3), np.uint8)
            status = draw_meters(panel, levels)
            bar = np.full((28, vw + METER_W, 3), 16, np.uint8)
            info = "%s   %s  %s  card %.0f fps  shown %.0f fps  mean %.0f   %s" % (
                time.strftime("%H:%M:%S"), video_state, desc, cap_fps, disp_fps,
                float(frame.mean()) if frame is not None else 0.0, status)
            cv2.putText(bar, info, (8, 19), cv2.FONT_HERSHEY_SIMPLEX, 0.45, (210, 210, 210), 1)
            cv2.imshow(title, np.vstack([np.hstack([video, panel]), bar]))

            k = cv2.waitKey(1) & 0xFF
            if k in (ord("q"), 27):
                break
            if k == ord("s") and frame is not None:
                p = os.path.join(tempfile.gettempdir(), "hl2u_tv_%s.png" % time.strftime("%Y%m%d_%H%M%S"))
                cv2.imwrite(p, frame)
                print("saved", p, flush=True)
            if k == ord("c"):
                grabber.toggle_calib()
            if k == ord("r"):
                grabber.reopen()
                levels.last_t = 0.0
                last_audio_try = 0.0
            if cv2.getWindowProperty(title, cv2.WND_PROP_VISIBLE) < 1:
                break
            if args.seconds and now - t_start >= args.seconds:
                print("tv_viewer: %s; card %.1f fps, shown %.1f fps" % (desc, cap_fps, disp_fps), flush=True)
                break
    finally:
        grabber.stop = True
        grabber.thread.join(timeout=3)
        stop_audio(stream)
        cv2.destroyAllWindows()
    return 0


if __name__ == "__main__":
    sys.exit(main())
