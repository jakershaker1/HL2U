#!/usr/bin/env python3
"""Shared capture-card input: raw YUY2 decoded as BT.709 limited range.

The UGREEN 25773 always delivers YUY2 (it ignores an MJPG request), and
OpenCV's own YUY2 -> BGR conversion uses the wrong matrix (BT.601), which
shifts saturated colours (green 0,255,0 arrives as 23,255,12) and clips
them. So the card is opened through Media Foundation with
CAP_PROP_CONVERT_RGB = 0, which hands over the raw bytes (Y0 U Y1 V, one
(1, w*h*2) uint8 row), and they are decoded here:

    Y' = (Y - 16) / 219,  Cb = (U - 128) / 224,  Cr = (V - 128) / 224
    BT.709: R = Y' + 1.5748 Cr, G = Y' - 0.1873 Cb - 0.4681 Cr, B = Y' + 1.8556 Cb

Chroma is 4:2:2 and co-sited with the even pixels: even pixels take their
own sample, odd pixels the mean of the two neighbours. 4:2:2 also means the
card cannot deliver 1-px colour detail (red/blue 1-px columns arrive at
about 27% contrast); no calibration can bring that back.

Two decoders:
  decode_yuy2()  float32 BGR on a 0..255 scale, NOT clipped (limited range has
                 head- and footroom). For measuring. ~20 ms per 1080p frame.
  Capture.read() uint8 BGR for viewing and saving, ~8 ms: the YUV planes are
                 assembled as uint8 and one cv2.transform does matrix and
                 offset in floating point and clips once, at the end.

The capture calibration (tools/capture_calibration.json, fitted by
capture_calibrate.py on top of this decode: per-channel tone curves, then a
3x3 matrix) goes into Capture.read() in one of two ways (Corrector.mode):
  "fold"  the tone curves are straight lines (within 0.5 code over the data):
          they and the matrix are folded into the decode's 3x4 matrix, so a
          calibrated frame costs the same as an uncalibrated one, with a
          single clip at the end.
  "lut"   otherwise: decode to uint8 (one clip, of values outside 0..255),
          cv2.LUT into a 16-bit table (the tone curve, 1/64-code steps),
          cv2.transform (the matrix), clip. About 2x the cost of "fold".
Corrector.apply() is the exact float version used on measurements.

    import capture_io
    cap = capture_io.open_capture(1)          # raw 709 first, else DirectShow BGR
    ok, img = cap.read()                      # uint8 BGR, calibrated if a calibration exists
    ok, f = cap.read_float()                  # float32 BGR, unclipped, uncalibrated
    cap.release()

If the raw path does not open (or does not give w*h*2 bytes), DirectShow is
used (OpenCV's BGR, MJPG/YUY2 request) and Capture.kind says "dshow"; the
calibration is not applied there (it was fitted on the raw decode).
docs/HARDWARE_TEST.md 9.5/9.6.
"""

import json
import os
import threading
import time
from concurrent.futures import ThreadPoolExecutor

# Media Foundation's hardware transforms make opening the card take ~30 s;
# without them it opens in about a second. Must be set before OpenCV's MSMF
# backend starts up.
os.environ.setdefault("OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS", "0")

import cv2  # noqa: E402
import numpy as np  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_CALIB = os.path.join(HERE, "capture_calibration.json")


def ycbcr_to_rgb_matrix(kr=0.2126, kb=0.0722, limited=True):
    """3x4 [M | offset] taking (Y, U, V) codes to R, G, B on a 0..255 scale."""
    kg = 1.0 - kr - kb
    to_rgb = np.array([[1.0, 0.0, 2 * (1 - kr)],
                       [1.0, -2 * kb * (1 - kb) / kg, -2 * kr * (1 - kr) / kg],
                       [1.0, 2 * (1 - kb), 0.0]])
    if limited:
        sy, sc, oy = 255.0 / 219.0, 255.0 / 224.0, 16.0
    else:
        sy, sc, oy = 1.0, 1.0, 0.0
    m = to_rgb @ np.diag([sy, sc, sc])
    off = -m @ np.array([oy, 128.0, 128.0])
    return np.hstack([m, off[:, None]])


def rgb_to_ycbcr_matrix(kr=0.2126, kb=0.0722):
    """3x4 inverse of ycbcr_to_rgb_matrix (limited range), for tests."""
    m = ycbcr_to_rgb_matrix(kr, kb)
    inv = np.linalg.inv(m[:, :3])
    return np.hstack([inv, (-inv @ m[:, 3])[:, None]])


# YUV -> BGR (rows reordered for OpenCV's channel order).
M709_BGR = ycbcr_to_rgb_matrix()[[2, 1, 0]].astype(np.float64)


def decode_yuy2(raw, width, height, matrix_bgr=M709_BGR):
    """Raw YUY2 bytes (w*h*2 of them, any shape) -> float32 BGR HxWx3, unclipped."""
    b = np.asarray(raw, np.uint8).reshape(height, width // 2, 4)
    yuv = np.empty((height, width, 3), np.float32)
    yuv[..., 0] = b[..., 0::2].reshape(height, width)
    for c, src in ((1, b[..., 1]), (2, b[..., 3])):
        ch = src.astype(np.float32)
        dst = yuv[:, :, c]
        dst[:, 0::2] = ch
        odd = dst[:, 1::2]
        np.add(ch[:, :-1], ch[:, 1:], out=odd[:, :-1])
        odd[:, :-1] *= 0.5
        odd[:, -1] = ch[:, -1]
    return cv2.transform(yuv, np.asarray(matrix_bgr, np.float32))


def _chroma_up_u8(c, height, width):
    nxt = np.empty_like(c)
    nxt[:, :-1] = c[:, 1:]
    nxt[:, -1] = c[:, -1]
    return cv2.merge([c, cv2.addWeighted(c, 0.5, nxt, 0.5, 0)]).reshape(height, width)


def yuv444_u8(raw, width, height):
    """Raw YUY2 -> uint8 HxWx3 (Y, U, V) with co-sited chroma interpolation
    (odd-pixel chroma rounded to the nearest code)."""
    r = np.asarray(raw, np.uint8)
    y = cv2.cvtColor(r.reshape(height, width, 2), cv2.COLOR_YUV2GRAY_YUY2)
    _, u, _, v = cv2.split(r.reshape(height, width // 2, 4))
    return cv2.merge([y, _chroma_up_u8(u, height, width), _chroma_up_u8(v, height, width)])


def decode_yuy2_u8(raw, width, height, matrix_bgr=M709_BGR):
    """Raw YUY2 -> uint8 BGR. One cv2.transform: float maths, one clip."""
    return cv2.transform(yuv444_u8(raw, width, height), np.asarray(matrix_bgr, np.float32))


def to_u8(img_f):
    """float BGR -> uint8, rounded and clipped to 0..255."""
    _, pos = cv2.threshold(np.asarray(img_f, np.float32), 0, 0, cv2.THRESH_TOZERO)
    return cv2.convertScaleAbs(pos)


# ------------------------------------------------------------------ calibration

class Corrector:
    """A capture calibration: per-channel tone curve (lut[c][i] is the console
    value for captured code lut_x0 + i, linear in between, straight-line
    continued beyond), then a 3x3 matrix, all in RGB order."""

    FOLD_TOL = 1.0   # codes: tone curves this close to a straight line are folded
                     # (live 2026-12-11: 0.53 off; folding changed patch dE76 by 0.02)

    def __init__(self, calib):
        self.lut = np.asarray(calib["lut"], np.float64)
        self.x0 = float(calib.get("lut_x0", 0))
        self.M = np.asarray(calib["matrix"], np.float64)
        n = self.lut.shape[1]
        self.codes = self.x0 + np.arange(n)
        lo, hi = calib.get("lut_data_range", [16.0, 240.0])
        lo, hi = max(lo, self.codes[0]), min(hi, self.codes[-1])
        # Straight-line fit of each tone curve over the codes the data covered.
        sel = (self.codes >= lo) & (self.codes <= hi)
        self.affine = []
        self.fold_err = 0.0
        for c in range(3):
            a, b = np.polyfit(self.codes[sel], self.lut[c][sel], 1)
            self.affine.append((a, b))
            self.fold_err = max(self.fold_err, float(np.abs(a * self.codes[sel] + b - self.lut[c][sel]).max()))
        self.mode = "fold" if self.fold_err <= self.FOLD_TOL else "lut"
        # BGR versions.
        self.m_bgr = self.M[::-1, ::-1].astype(np.float32)
        tab = np.stack([self.curve(np.arange(256.0), c) for c in (2, 1, 0)], -1)   # BGR
        self.lut_f32 = tab.astype(np.float32).reshape(1, 256, 3)
        # The "lut" display path in 16 bits (about 1.5x faster than float32):
        # table = (curve + 64) * 64, i.e. 1/64-code steps, -64..959 codes;
        # the matrix is scaled back and the +64 offset removed in the same
        # transform, whose uint16 result is clipped once more to uint8.
        self.lut_u16 = np.clip(np.rint((tab + 64.0) * 64.0), 0, 65535).astype(np.uint16).reshape(1, 256, 3)
        mb = self.M[::-1, ::-1] / 64.0
        self.m16 = np.hstack([mb, (-mb.sum(1) * 64.0 * 64.0)[:, None]]).astype(np.float32)

    def curve(self, x, c):
        """Tone curve of RGB channel c at captured values x (float, any range)."""
        x = np.asarray(x, np.float64)
        t, xs = self.lut[c], self.codes
        y = np.interp(x, xs, t)
        k = min(16, len(xs) - 1)
        lo_s = (t[k] - t[0]) / (xs[k] - xs[0])
        hi_s = (t[-1] - t[-1 - k]) / (xs[-1] - xs[-1 - k])
        y = np.where(x < xs[0], t[0] + (x - xs[0]) * lo_s, y)
        y = np.where(x > xs[-1], t[-1] + (x - xs[-1]) * hi_s, y)
        return y

    def apply_rgb(self, rgb):
        """Exact correction of float RGB values (any shape [..., 3]), unclipped."""
        rgb = np.asarray(rgb, np.float64)
        lin = np.stack([self.curve(rgb[..., c], c) for c in range(3)], -1)
        return lin @ self.M.T

    def apply(self, img_f):
        """Exact correction of a float BGR image, unclipped (slow: measuring only)."""
        out = self.apply_rgb(np.asarray(img_f)[..., ::-1])
        return out[..., ::-1].astype(np.float32)

    def folded(self, base_bgr=M709_BGR):
        """3x4 BGR matrix = calibration (straight-line curves + matrix) o base."""
        a = np.array([self.affine[c][0] for c in (2, 1, 0)])
        b = np.array([self.affine[c][1] for c in (2, 1, 0)])
        base = np.asarray(base_bgr, np.float64)
        lin = np.hstack([a[:, None] * base[:, :3], (a * base[:, 3] + b)[:, None]])
        Mb = self.M[::-1, ::-1]
        return np.hstack([Mb @ lin[:, :3], (Mb @ lin[:, 3])[:, None]])

    def describe(self):
        return "%s (tone curves within %.2f codes of straight)" % (self.mode, self.fold_err)


def load_corrector(path=DEFAULT_CALIB, kind="raw709"):
    """A Corrector for the calibration at `path`, or None if there is none or
    it was fitted on another capture path."""
    if not path or not os.path.exists(path):
        return None
    with open(path) as f:
        calib = json.load(f)
    if calib.get("capture_kind", "raw709") != kind:
        print("capture_io: %s was fitted on the %s path, not %s; not applied" % (
            path, calib.get("capture_kind"), kind))
        return None
    return Corrector(calib)


# ------------------------------------------------------------------ the card

class Capture:
    """One open card. kind is "raw709" (MSMF raw YUY2, decoded here) or
    "dshow" (OpenCV's own BGR conversion)."""

    def __init__(self, cap, kind, width, height, corrector=None):
        self.cap, self.kind, self.width, self.height = cap, kind, width, height
        self.set_corrector(corrector)
        self._thr = None

    def start_reader(self):
        """Read raw frames on a thread of their own, so the card is drained
        while the caller decodes: read() then decodes the newest raw frame.
        Without it, read-then-decode on one thread gave 55 fps from a 60 fps
        card (2026-12-11); with it, 60."""
        if self.kind != "raw709" or self._thr is not None:
            return self
        self._cv = threading.Condition()
        self._slot, self._slot_seq, self._taken_seq, self._stop = None, 0, 0, False
        self._thr = threading.Thread(target=self._reader, daemon=True)
        self._thr.start()
        return self

    def _reader(self):
        while not self._stop:
            f = self._raw_direct()
            with self._cv:
                if f is not None:
                    self._slot, self._slot_seq = f, self._slot_seq + 1
                self._cv.notify_all()
            if f is None:
                time.sleep(0.005)

    def set_corrector(self, corrector):
        self.corrector = corrector
        self._fold = corrector.folded().astype(np.float32) if corrector is not None and corrector.mode == "fold" else None

    def grab(self):
        return self.cap.grab()

    def _raw(self, timeout=2.0):
        if self._thr is None:
            return self._raw_direct()
        with self._cv:
            self._cv.wait_for(lambda: self._slot_seq != self._taken_seq, timeout)
            if self._slot_seq == self._taken_seq:
                return None
            self._taken_seq = self._slot_seq
            return self._slot

    def _raw_direct(self):
        ok, f = self.cap.read()
        if not ok or f is None or f.size != self.width * self.height * 2:
            return None
        return f

    def read_float(self):
        """float32 BGR, unclipped and uncalibrated (dshow: OpenCV's uint8 as float)."""
        if self.kind == "raw709":
            f = self._raw()
            return (False, None) if f is None else (True, decode_yuy2(f, self.width, self.height))
        ok, f = self.cap.read()
        return (ok, f.astype(np.float32) if ok else None)

    def read(self):
        """uint8 BGR, calibrated when a corrector is set."""
        if self.kind != "raw709":
            return self.cap.read()
        f = self._raw()
        if f is None:
            return False, None
        return True, self.decode(f)

    BANDS = 4   # rows are independent (4:2:2 is horizontal): decode in bands on threads
    _pool = None

    def decode(self, raw):
        """Raw YUY2 -> uint8 BGR (calibrated if a corrector is set)."""
        h, w = self.height, self.width
        if self.BANDS <= 1 or h % self.BANDS:
            return self._decode_band(raw, h)
        if Capture._pool is None:
            Capture._pool = ThreadPoolExecutor(self.BANDS, thread_name_prefix="capture_io")
        rows = np.asarray(raw, np.uint8).reshape(h, w * 2)
        step = h // self.BANDS
        out = np.empty((h, w, 3), np.uint8)

        def band(i):
            out[i * step:(i + 1) * step] = self._decode_band(rows[i * step:(i + 1) * step], step)

        list(Capture._pool.map(band, range(self.BANDS)))
        return out

    def _decode_band(self, raw, height):
        if self.corrector is None:
            return decode_yuy2_u8(raw, self.width, height)
        if self._fold is not None:
            return decode_yuy2_u8(raw, self.width, height, self._fold)
        u8 = decode_yuy2_u8(raw, self.width, height)
        c = self.corrector
        return cv2.convertScaleAbs(cv2.transform(cv2.LUT(u8, c.lut_u16), c.m16))

    def release(self):
        if self._thr is not None:
            self._stop = True
            self._thr.join(timeout=2)
        self.cap.release()

    def describe(self):
        cal = (" calibrated: " + self.corrector.describe()) if self.corrector is not None else ""
        return "%s %dx%d%s" % (self.kind, self.width, self.height, cal)


def open_raw(index, width=1920, height=1080, fps=60):
    cap = cv2.VideoCapture(index, cv2.CAP_MSMF)
    if not cap.isOpened():
        cap.release()
        return None
    cap.set(cv2.CAP_PROP_FOURCC, cv2.VideoWriter_fourcc(*"YUY2"))
    cap.set(cv2.CAP_PROP_FRAME_WIDTH, width)
    cap.set(cv2.CAP_PROP_FRAME_HEIGHT, height)
    cap.set(cv2.CAP_PROP_FPS, fps)
    cap.set(cv2.CAP_PROP_CONVERT_RGB, 0)
    for _ in range(5):
        ok, f = cap.read()
        if ok and f is not None and f.size == width * height * 2:
            return cap
    cap.release()
    return None


def open_dshow(index, width=1920, height=1080, fps=60, fourcc="MJPG"):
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
    cap.set(cv2.CAP_PROP_BUFFERSIZE, 1)
    # The first frames after opening can be stale or black: drop a few.
    for _ in range(5):
        cap.read()
    return cap


def open_capture(index=1, width=1920, height=1080, fps=60, fourcc="MJPG", raw=True,
                 calibrated=True, calib_path=DEFAULT_CALIB):
    """Capture or None. raw=True tries MSMF raw YUY2 (BT.709 decode) first,
    then DirectShow; calibrated=True loads calib_path if it exists (raw only)."""
    if raw:
        cap = open_raw(index, width, height, fps)
        if cap is not None:
            return Capture(cap, "raw709", width, height,
                           load_corrector(calib_path) if calibrated else None)
    cap = open_dshow(index, width, height, fps, fourcc)
    if cap is None:
        return None
    ok, f = cap.read()
    if not ok:
        cap.release()
        return None
    return Capture(cap, "dshow", f.shape[1], f.shape[0], None)
