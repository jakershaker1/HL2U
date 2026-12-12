#!/usr/bin/env python3
"""Calibrate the TV capture card against the colorbars Wii U app.

The console runs tools/colorbars_wiiu (a fixed 1920x1080 test pattern whose
layout is tools/colorbars_wiiu/pattern.json); this script compares what the
capture card delivers with what the console sent.

    python tools/capture_calibrate.py measure [--frames 60] [--fourcc YUY2] [--out m.json]
    python tools/capture_calibrate.py fit     [--measurement m.json] [--out tools/capture_calibration.json]
    python tools/capture_calibrate.py apply   IN.png OUT.png [--calib ...] [--geometry]
    python tools/capture_calibrate.py report  [--calib ...] [--out-dir DIR]
    python tools/capture_calibrate.py selftest [--c-raw pattern.rgba]

measure   grabs N frames (DirectShow device 1, 1920x1080, 60 fps, MJPG; the
          same opening code as tools/capture_tv.py; if the card is held by
          tools/tv_viewer.py, the viewer's shared frame is used instead),
          averages them, finds the pattern's geometry (offset, scale, pixels
          cropped per edge, whether the 1-px edge border is visible) and
          samples the inner 60% of every patch. --image PNG(s) measures
          saved frames instead of the card.
fit       black/white levels and limited/full range, a 256-entry tone curve
          per channel, a 3x3 colour matrix, errors before/after (RGB and
          CIE76 dE), crushed and clipped ranges.
apply     correct(frame_bgr, calib) for other scripts; the CLI corrects a PNG.
report    report.txt and swatches.png (expected | measured | corrected).
selftest  no hardware: renders the pattern as the app does, distorts it
          (offset/scale/crop, gamma, a colour matrix, limited range, noise,
          MJPG re-encode), and checks that measure + fit recover it.

Needs opencv-python and numpy (a venv; docs/HARDWARE_TEST.md 9.5 and 9.6).
"""

import argparse
import glob
import json
import math
import os
import sys
import time

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import capture_tv  # noqa: E402  (exits with a message if cv2 is missing)
import capture_io  # noqa: E402
import cv2  # noqa: E402

PATTERN_JSON = os.path.join(HERE, "colorbars_wiiu", "pattern.json")
DEFAULT_CALIB = os.path.join(HERE, "capture_calibration.json")
DEFAULT_MEAS = os.path.normpath(os.path.join(HERE, "..", "build", "capture_measurement.json"))

FIT_GROUPS_TONE = ("grey", "nearblack", "nearwhite")
FIT_GROUPS_MATRIX = ("colour", "bars", "grey", "nearblack", "nearwhite")
# A channel within this many codes of the lowest/highest value the capture
# produced anywhere in the pattern is "at a rail": it may have been clipped,
# so it says nothing about where the true value was.
RAIL_TOL = 2.5
# The tone curves are tabulated over captured codes -64..320: the raw BT.709
# decode is not clipped, so values outside 0..255 occur and are corrected.
LUT_X0, LUT_N = -64, 385
LUT_CODES = LUT_X0 + np.arange(LUT_N, dtype=np.float64)


# ------------------------------------------------------------------ pattern

def load_pattern(path=PATTERN_JSON):
    with open(path) as f:
        return json.load(f)


def render_pattern(pat):
    """RGB uint8 HxWx3, painted exactly like colorbars_wiiu/src/pattern_draw.c."""
    img = np.zeros((pat["height"], pat["width"], 3), np.uint8)
    for o in pat["ops"]:
        x, y, w, h = o["x"], o["y"], o["w"], o["h"]
        x1, y1 = min(x + w, pat["width"]), min(y + h, pat["height"])
        if x1 <= x or y1 <= y:
            continue
        dx = np.arange(x1 - x)[None, :]
        dy = np.arange(y1 - y)[:, None]
        c0 = np.array(o["c0"], np.uint8)
        c1 = np.array(o["c1"], np.uint8)
        k = o["op"]
        if k == "rect":
            img[y:y1, x:x1] = c0
            continue
        if k == "hramp":
            v = np.minimum(dx // o["scale"], 255).astype(np.uint8)
            img[y:y1, x:x1] = np.repeat(np.broadcast_to(v, (y1 - y, x1 - x))[..., None], 3, axis=2)
            continue
        if k == "checker":
            sel = ((dx + dy) & 1).astype(bool)
        elif k == "columns":
            sel = np.broadcast_to((dx & 1).astype(bool), (y1 - y, x1 - x))
        elif k == "rows":
            sel = np.broadcast_to((dy & 1).astype(bool), (y1 - y, x1 - x))
        else:
            raise ValueError("unknown op " + k)
        img[y:y1, x:x1] = np.where(sel[..., None], c1, c0)
    return img


def inner(x, w, frac=0.6):
    """[a, b) of the middle `frac` of the span x .. x+w."""
    m = (1.0 - frac) / 2.0
    a = x + int(math.ceil(m * w))
    b = x + int(math.floor((1.0 - m) * w))
    return a, max(b, a + 1)


# ------------------------------------------------------------------ colour maths

def srgb_to_lab(rgb):
    """CIE L*a*b* (D65) of sRGB 0..255 values, any leading shape."""
    c = np.clip(np.asarray(rgb, np.float64) / 255.0, 0, 1)
    lin = np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
    m = np.array([[0.4124564, 0.3575761, 0.1804375],
                  [0.2126729, 0.7151522, 0.0721750],
                  [0.0193339, 0.1191920, 0.9503041]])
    xyz = lin @ m.T / np.array([0.95047, 1.0, 1.08883])
    f = np.where(xyz > (6 / 29) ** 3, np.cbrt(xyz), xyz / (3 * (6 / 29) ** 2) + 4 / 29)
    L = 116 * f[..., 1] - 16
    a = 500 * (f[..., 0] - f[..., 1])
    b = 200 * (f[..., 1] - f[..., 2])
    return np.stack([L, a, b], -1)


def de76(a, b):
    return np.linalg.norm(srgb_to_lab(a) - srgb_to_lab(b), axis=-1)


# ------------------------------------------------------------------ capture

def grab_frames(device=1, n=60, fourcc="MJPG", width=1920, height=1080, fps=60, use_viewer=True, raw=True):
    """(list of BGR frames, description, capture kind). The card first (raw
    YUY2 decoded as BT.709 into unclipped floats, uncalibrated; or OpenCV's
    DirectShow BGR), then tv_viewer's shared frame."""
    cap = capture_io.open_capture(device, width, height, fps, fourcc, raw=raw, calibrated=False)
    if cap is not None:
        frames = []
        try:
            for _ in range(n * 2):
                ok, f = cap.read_float()
                if ok:
                    frames.append(f)
                if len(frames) >= n:
                    break
        finally:
            cap.release()
        if not frames:
            sys.exit("capture_calibrate: device %d opened but gave no frames" % device)
        return frames, "device %d %s" % (device, cap.describe()), cap.kind
    info = capture_tv.viewer_info()
    if not use_viewer or info is None:
        sys.exit("capture_calibrate: device %d does not open and tools/tv_viewer.py's frame "
                 "(%s) is stale or missing" % (device, capture_tv.SHARED_PNG))
    if info.get("calibrated"):
        sys.exit("capture_calibrate: tools/tv_viewer.py holds the card and shares CALIBRATED frames; "
                 "measure needs the raw decode. Restart the viewer with --no-calib, or close it.")
    # The viewer writes about every 0.5 s: take at most 8 distinct frames.
    # They are uint8 (clipped), unlike frames read here.
    want = min(n, 8)
    frames, last = [], None
    t_end = time.time() + want * 0.8 + 3
    while len(frames) < want and time.time() < t_end:
        got = capture_tv.viewer_frame()
        if got is not None and got[0] != last:
            last = got[0]
            frames.append(got[1])
        time.sleep(0.1)
    if not frames:
        sys.exit("capture_calibrate: the viewer's frame went stale")
    return (frames, "tv_viewer shared frame (%s, %s), %d distinct frames" % (
        capture_tv.SHARED_PNG, info.get("kind"), len(frames)), info.get("kind", "unknown"))


def average(frames_bgr):
    acc = np.zeros(frames_bgr[0].shape, np.float64)
    for f in frames_bgr:
        acc += f
    return acc / len(frames_bgr)


# ------------------------------------------------------------------ geometry

def _grey(img_rgb):
    return (img_rgb[..., 0] * 0.299 + img_rgb[..., 1] * 0.587 + img_rgb[..., 2] * 0.114).astype(np.float32)


def find_warp(ref_rgb, cap_rgb):
    """2x3 affine mapping pattern pixel coords -> capture pixel coords (ECC,
    coarse to fine). ECC matches up to a global gain and offset, so the
    levels and the tone curve hardly matter to it."""
    rg, cg = _grey(ref_rgb.astype(np.float32)), _grey(cap_rgb.astype(np.float32))
    H, W = rg.shape
    ch, cw = cg.shape
    warp = np.array([[cw / W, 0, 0], [0, ch / H, 0]], np.float32)
    crit = (cv2.TERM_CRITERIA_EPS | cv2.TERM_CRITERIA_COUNT, 200, 1e-6)
    done = False
    for s in (0.125, 0.25, 0.5, 1.0):
        r = cv2.resize(rg, None, fx=s, fy=s, interpolation=cv2.INTER_AREA)
        c = cv2.resize(cg, None, fx=s, fy=s, interpolation=cv2.INTER_AREA)
        w = warp.copy()
        w[:, 2] *= s
        try:
            _, w = cv2.findTransformECC(r, c, w, cv2.MOTION_AFFINE, crit, None, 5)
        except cv2.error as e:
            print("capture_calibrate: ECC did not converge at scale %g (%s)" % (s, str(e).strip()[:80]))
            continue
        w[:, 2] /= s
        warp = w
        done = True
    if not done:
        raise RuntimeError("geometry: the pattern was not found in the capture")
    return warp.astype(np.float64)


def geometry_report(warp, pat, cap_shape, back_rgb, back_valid):
    W, H = pat["width"], pat["height"]
    ch, cw = cap_shape[:2]
    a, b, tx = warp[0]
    c, d, ty = warp[1]
    # Pattern pixels whose centres land outside the capture, per edge.
    left = max(0.0, (-0.5 - tx) / a + 0.5)
    top = max(0.0, (-0.5 - ty) / d + 0.5)
    right = max(0.0, ((W - 1) * a + tx - (cw - 0.5)) / a + 0.5)
    bottom = max(0.0, ((H - 1) * d + ty - (ch - 0.5)) / d + 0.5)
    g = _grey(back_rgb)

    def border_seen(sl_line, sl_inside, axis):
        # The 1-px line, resampled, spreads over up to 2 px: take the brighter
        # of the two across the edge, averaged along it.
        if back_valid[sl_line].mean() < 0.9:
            return False, float("nan")
        line = float(g[sl_line].max(axis=axis).mean())
        return line > 100.0 and line > float(g[sl_inside].mean()) + 50.0, line

    span_x = slice(200, W - 200)
    span_y = slice(150, H - 150)
    border = {
        "top": border_seen((slice(0, 2), span_x), (slice(3, 6), span_x), 0),
        "bottom": border_seen((slice(H - 2, H), span_x), (slice(H - 6, H - 3), span_x), 0),
        "left": border_seen((span_y, slice(0, 2)), (span_y, slice(3, 6)), 1),
        "right": border_seen((span_y, slice(W - 2, W)), (span_y, slice(W - 6, W - 3)), 1),
    }
    return {
        "warp_pattern_to_capture": warp.tolist(),
        "capture_size": [int(cw), int(ch)],
        "scale": [float(a), float(d)],
        "shear": [float(b), float(c)],
        "offset_px": [float(tx), float(ty)],
        "cropped_pattern_px": {"left": round(float(left), 1), "right": round(float(right), 1),
                               "top": round(float(top), 1), "bottom": round(float(bottom), 1)},
        "edge_border_visible": {k: bool(v[0]) for k, v in border.items()},
        "edge_border_level": {k: (None if math.isnan(v[1]) else round(v[1], 1)) for k, v in border.items()},
        "identity": bool(abs(a - 1) < 1e-3 and abs(d - 1) < 1e-3 and abs(tx) < 0.25 and abs(ty) < 0.25
                         and abs(b) < 1e-3 and abs(c) < 1e-3),
    }


def to_pattern_space(cap_rgb, warp, pat):
    """Resample the capture into pattern coordinates (+ a validity mask)."""
    size = (pat["width"], pat["height"])
    back = cv2.warpAffine(cap_rgb.astype(np.float32), warp, size,
                          flags=cv2.INTER_LINEAR | cv2.WARP_INVERSE_MAP, borderMode=cv2.BORDER_CONSTANT)
    valid = cv2.warpAffine(np.ones(cap_rgb.shape[:2], np.float32), warp, size,
                           flags=cv2.INTER_NEAREST | cv2.WARP_INVERSE_MAP,
                           borderMode=cv2.BORDER_CONSTANT, borderValue=0)
    return back, valid


# ------------------------------------------------------------------ measure

def measure_frames(frames_bgr, pat, source="", ref=None):
    """(measurement dict, averaged BGR float frame)."""
    avg_bgr = average(frames_bgr)
    cap_rgb = avg_bgr[..., ::-1].copy()
    if ref is None:
        ref = render_pattern(pat)
    warp = find_warp(ref, cap_rgb)
    back, valid = to_pattern_space(cap_rgb, warp, pat)
    geo = geometry_report(warp, pat, cap_rgb.shape, back, valid)

    def sample(x, y, w, h):
        x0, x1 = inner(x, w)
        y0, y1 = inner(y, h)
        reg = back[y0:y1, x0:x1].reshape(-1, 3)
        ok = valid[y0:y1, x0:x1].reshape(-1) > 0.5
        if ok.sum() == 0:
            return None, None, 0.0
        return reg[ok].mean(0), reg[ok].std(0), float(ok.mean())

    patches = []
    for p in pat["patches"]:
        m, s, vf = sample(p["x"], p["y"], p["w"], p["h"])
        patches.append({"name": p["name"], "group": p["group"], "expected": p["rgb"],
                        "measured": None if m is None else [round(float(t), 3) for t in m],
                        "std": None if s is None else [round(float(t), 3) for t in s],
                        "valid": round(vf, 3)})
    r = pat["ramp"]
    ramp = []
    for v in range(256):
        m, _, vf = sample(r["x"] + v * r["scale"], r["y"], r["scale"], r["h"])
        ramp.append(None if m is None or vf < 0.9 else [round(float(t), 3) for t in m])
    sharp = []
    for s_ in pat["sharpness"]:
        x0, x1 = inner(s_["x"], s_["w"])
        y0, y1 = inner(s_["y"], s_["h"])
        exp_reg = ref[y0:y1, x0:x1].reshape(-1, 3).astype(np.float64)
        got_reg = back[y0:y1, x0:x1].reshape(-1, 3)
        es, gs = exp_reg.std(0), got_reg.std(0)
        # modulation 1.0 = the 1-px detail arrives at full contrast, 0 = blurred flat.
        sharp.append({"name": s_["name"], "expected_mean": exp_reg.mean(0).round(2).tolist(),
                      "measured_mean": got_reg.mean(0).round(2).tolist(),
                      "modulation": [round(float(g / e), 3) if e > 0 else None for g, e in zip(gs, es)]})
    return {
        "pattern_version": pat["version"],
        "source": source,
        "frames": len(frames_bgr),
        "time": time.strftime("%Y-%m-%d %H:%M:%S"),
        "geometry": geo,
        "patches": patches,
        "ramp": {"expected": list(range(256)), "measured": ramp},
        "sharpness": sharp,
    }, avg_bgr


# ------------------------------------------------------------------ fit

def _pav(y, w):
    """Weighted isotonic (non-decreasing) regression: pool adjacent violators."""
    blocks = []  # [value, weight, count]
    for yi, wi in zip(y, w):
        blocks.append([yi, wi, 1])
        while len(blocks) > 1 and blocks[-2][0] > blocks[-1][0]:
            v2, w2, n2 = blocks.pop()
            v1, w1, n1 = blocks.pop()
            blocks.append([(v1 * w1 + v2 * w2) / (w1 + w2), w1 + w2, n1 + n2])
    out = []
    for v, _, n in blocks:
        out += [v] * n
    return np.array(out)


def tone_points(meas):
    """(console value, captured RGB, weight) from the neutral patches and the ramp."""
    pts = []
    for p in meas["patches"]:
        if p["group"] in FIT_GROUPS_TONE and p["measured"] is not None and p["valid"] > 0.9:
            pts.append((p["expected"][0], p["measured"], 4.0))
    for v, m in zip(meas["ramp"]["expected"], meas["ramp"]["measured"]):
        if m is not None:
            pts.append((v, m, 1.0))
    pts.sort(key=lambda t: t[0])
    e = np.array([t[0] for t in pts], np.float64)
    m = np.array([t[1] for t in pts], np.float64)
    w = np.array([t[2] for t in pts], np.float64)
    return e, m, w


def fit_lut_channel(e, m, w):
    """LUT[code] = the console value that arrives as `code` on this channel
    (monotonic; linear between the measured points)."""
    mono = _pav(m, w)
    # Runs with the same (monotonic) captured value: their mean console value
    # is all the data says about that code.
    xs, ys = [], []
    i = 0
    while i < len(mono):
        j = i
        while j + 1 < len(mono) and abs(mono[j + 1] - mono[i]) < 1e-9:
            j += 1
        xs.append(mono[i])
        ys.append(np.average(e[i:j + 1], weights=w[i:j + 1]))
        i = j + 1
    xs, ys = np.array(xs), np.maximum.accumulate(np.array(ys))
    codes = LUT_CODES
    lut = np.interp(codes, xs, ys)
    # Codes below the darkest / above the brightest grey still occur in
    # colours (a limited-range capture keeps sub-black values): continue the
    # end segments in a straight line (slope over ~16 codes) instead of
    # flattening them. The LUT may then leave 0..255; the result is clipped
    # after the matrix.
    for end in (0, -1):
        x0, y0 = xs[end], ys[end]
        far = np.abs(xs - x0) >= 16
        if not far.any():
            continue
        k = np.nonzero(far)[0][0 if end == 0 else -1]
        slope = (ys[k] - y0) / (xs[k] - x0)
        sel = codes < x0 if end == 0 else codes > x0
        lut[sel] = y0 + (codes[sel] - x0) * max(slope, 0.0)
    return lut, mono


def lut_apply(rgb, lut):
    """Tone curves (tabulated over LUT_CODES) on float RGB values: linear
    between codes, straight-line continued beyond (capture_io.Corrector.curve)."""
    cor = capture_io.Corrector({"lut": np.asarray(lut).tolist(), "lut_x0": LUT_X0, "matrix": np.eye(3).tolist()})
    rgb = np.asarray(rgb, np.float64)
    return np.stack([cor.curve(rgb[..., c], c) for c in range(3)], -1)


def correct_values(rgb, calib):
    """The correction on float RGB values (any range), clipped to 0..255."""
    return np.clip(capture_io.Corrector(calib).apply_rgb(rgb), 0, 255)


def capture_rails(meas):
    vals = [p["measured"] for p in meas["patches"] if p["measured"] is not None]
    vals += [m for m in meas["ramp"]["measured"] if m is not None]
    v = np.array(vals, np.float64)
    return v.min(0), v.max(0)


def at_rail(m, rails):
    m = np.asarray(m, np.float64)
    return (m <= rails[0] + RAIL_TOL) | (m >= rails[1] - RAIL_TOL)


def railed(m, rails):
    return bool(at_rail(m, rails).any())


def stuck_ranges(e, mono, tol=0.5):
    """Console values that arrive stuck at the black end / the white end."""
    crush = e[mono <= mono[0] + tol]
    clip = e[mono >= mono[-1] - tol]
    return ([int(crush.min()), int(crush.max())] if len(crush) > 1 else None,
            [int(clip.min()), int(clip.max())] if len(clip) > 1 else None)


def fit(meas):
    pats = {p["name"]: p for p in meas["patches"]}
    e, m, w = tone_points(meas)
    luts, monos = [], []
    for c in range(3):
        lut, mono = fit_lut_channel(e, m[:, c], w)
        luts.append(lut)
        monos.append(mono)
    luts = np.array(luts)

    black = pats["grey_000"]["measured"]
    white = pats["grey_255"]["measured"]
    g16 = pats["grey_016"]["measured"]
    g235 = pats["grey_235"]["measured"]
    bl, wl = float(np.mean(black)), float(np.mean(white))
    if abs(bl - 16) < 8 and abs(wl - 235) < 10:
        rng = "limited (16-235): the capture keeps video levels; full-range pictures need expanding"
    elif bl < 6 and wl > 248:
        if float(np.mean(g16)) - bl < 4 and wl - float(np.mean(g235)) < 4:
            rng = ("full (0-255) but crushed/clipped: the console sent full range and the card or "
                   "driver expanded it as if it were limited (0-16 and 235-255 lost)")
        else:
            rng = "full (0-255)"
    else:
        rng = "other (black %.1f, white %.1f): neither standard range" % (bl, wl)
    per_ch = []
    for c in range(3):
        cr, cl = stuck_ranges(e, monos[c])
        per_ch.append({"crushed_expected": cr, "clipped_expected": cl})

    # Matrix. Fitted forwards, one captured channel at a time: after the tone
    # curves, captured_c = F[c] . console_rgb, using only the patches whose
    # channel c is not at a rail (a clipped channel is censored data; the
    # patch's other channels still count). The correction is inv(F).
    rails = capture_rails(meas)
    if meas.get("capture_kind") == "raw709":
        # The raw decode is never clipped (YUY2 codes 1..254 decode to about
        # -19..+278): no patch is censored, every channel counts.
        rails = (np.full(3, -np.inf), np.full(3, np.inf))
    rows = [p for p in meas["patches"] if p["group"] in FIT_GROUPS_MATRIX and p["measured"] is not None
            and p["valid"] > 0.9]
    meas_rows = np.array([p["measured"] for p in rows], np.float64)
    lin = lut_apply(meas_rows, luts)
    E = np.array([p["expected"] for p in rows], np.float64)
    rail_mask = at_rail(meas_rows, rails)
    F = np.eye(3)
    fit_counts = []
    for c in range(3):
        use = ~rail_mask[:, c]
        if use.sum() < 6:
            use = np.ones(len(rows), bool)
        F[c], *_ = np.linalg.lstsq(E[use], lin[use, c], rcond=None)
        fit_counts.append(int(use.sum()))
    M = np.linalg.inv(F)
    calib = {"lut": luts.round(4).tolist(), "lut_x0": LUT_X0, "matrix": M.round(6).tolist(),
             "lut_data_range": [round(float(min(mo[0] for mo in monos)), 2),
                                round(float(max(mo[-1] for mo in monos)), 2)]}

    per = []
    for p in meas["patches"]:
        if p["measured"] is None:
            continue
        ex = np.array(p["expected"], np.float64)
        me = np.array(p["measured"], np.float64)
        co = correct_values(me, calib)
        per.append({
            "name": p["name"], "group": p["group"], "expected": p["expected"],
            "measured": p["measured"], "corrected": co.round(2).tolist(),
            "railed": railed(me, rails),
            "before": {"rgb_mean": round(float(np.abs(me - ex).mean()), 2),
                       "rgb_max": round(float(np.abs(me - ex).max()), 2),
                       "de76": round(float(de76(me, ex)), 2)},
            "after": {"rgb_mean": round(float(np.abs(co - ex).mean()), 2),
                      "rgb_max": round(float(np.abs(co - ex).max()), 2),
                      "de76": round(float(de76(co, ex)), 2)},
        })

    def summ(sel):
        if not sel:
            return None
        return {k: {"mean_rgb": round(float(np.mean([s[k]["rgb_mean"] for s in sel])), 2),
                    "max_rgb": round(float(np.max([s[k]["rgb_max"] for s in sel])), 2),
                    "mean_de76": round(float(np.mean([s[k]["de76"] for s in sel])), 2),
                    "max_de76": round(float(np.max([s[k]["de76"] for s in sel])), 2)}
                for k in ("before", "after")}

    unclipped = [s for s in per if not s["railed"]]
    calib.update({
        "version": 1,
        "pattern_version": meas.get("pattern_version"),
        "made": time.strftime("%Y-%m-%d %H:%M:%S"),
        "source": meas.get("source"),
        "capture_kind": meas.get("capture_kind", "raw709"),
        "model": ("corrected_rgb = clip(matrix @ [curve_R(R), curve_G(G), curve_B(B)]), RGB order, "
                  "curve_c(x) = lut[c][x - lut_x0] (linear between entries, straight beyond); "
                  "R, G, B are the capture_io BT.709 decode, unclipped"),
        "levels": {"black": [round(v, 2) for v in black], "white": [round(v, 2) for v in white],
                   "range": rng},
        "channels": dict(zip("RGB", per_ch)),
        "geometry": meas["geometry"],
        "sharpness": meas.get("sharpness"),
        "matrix_fit_patches": fit_counts,
        "rails": [np.round(rails[0], 2).tolist(), np.round(rails[1], 2).tolist()],
        "summary": {"all_patches": summ(per), "unclipped_patches": summ(unclipped),
                    "counts": {"all": len(per), "unclipped": len(unclipped)}},
        "patches": per,
    })
    return calib


# ------------------------------------------------------------------ apply

_CORR_CACHE = {}


def correct(frame_bgr, calib, geometry=False):
    """Colour-correct a captured BGR frame with a calibration dict (as loaded
    by load_calib from tools/capture_calibration.json). frame_bgr may be
    uint8 or the unclipped float32 decode (capture_io.Capture.read_float);
    the float version keeps what lies outside 0..255. With geometry=True the
    frame is also resampled onto the console's 1920x1080 pixel grid (undoing
    the card's offset/scale; cropped edges stay black). Returns BGR uint8.
    Exact but slow (~1 s per 1080p frame); capture_io.Capture.read() does the
    same at video rate."""
    key = id(calib)
    if key not in _CORR_CACHE:
        _CORR_CACHE.clear()
        _CORR_CACHE[key] = capture_io.Corrector(calib)
    img = np.asarray(frame_bgr, np.float32)
    if geometry:
        warp = np.array(calib["geometry"]["warp_pattern_to_capture"], np.float64)
        img = cv2.warpAffine(img, warp, (1920, 1080), flags=cv2.INTER_LINEAR | cv2.WARP_INVERSE_MAP)
    return capture_io.to_u8(_CORR_CACHE[key].apply(img))


def load_calib(path=DEFAULT_CALIB):
    with open(path) as f:
        return json.load(f)


# ------------------------------------------------------------------ report

def write_report(calib, out_dir):
    os.makedirs(out_dir, exist_ok=True)
    s = calib["summary"]
    g = calib["geometry"]
    lines = [
        "capture calibration report (%s, source: %s)" % (calib.get("made"), calib.get("source")),
        "",
        "geometry: scale x %.5f y %.5f, offset %.2f, %.2f px, shear %.5f %.5f" % (
            g["scale"][0], g["scale"][1], g["offset_px"][0], g["offset_px"][1], g["shear"][0], g["shear"][1]),
        "  pattern px cropped: " + ", ".join("%s %.1f" % kv for kv in g["cropped_pattern_px"].items()),
        "  1-px edge border visible: " + ", ".join("%s %s" % (k, "yes" if v else "NO")
                                                   for k, v in g["edge_border_visible"].items()),
        "  pixel-exact geometry (identity): %s" % ("yes" if g["identity"] else "no"),
        "",
        "levels: black %s  white %s" % (calib["levels"]["black"], calib["levels"]["white"]),
        "range: " + calib["levels"]["range"],
    ]
    for ch, v in calib["channels"].items():
        lines.append("  %s: console values crushed to black %s, clipped to white %s" % (
            ch, v["crushed_expected"], v["clipped_expected"]))
    if calib.get("sharpness"):
        lines.append("1-px detail (modulation, 1 = full contrast): " + ", ".join(
            "%s %s" % (sp["name"], [m for m in sp["modulation"] if m is not None]) for sp in calib["sharpness"]))
    M = np.array(calib["matrix"])
    lines += ["", "matrix (after the tone curves; patch channels used per row %s):" % calib["matrix_fit_patches"]]
    lines += ["  [%8.4f %8.4f %8.4f]" % tuple(r) for r in M]
    lut = np.array(calib["lut"])
    lines += ["", "tone curve samples (captured code -> console value):"]
    for code in (0, 16, 32, 64, 128, 192, 235, 255):
        i = code - calib.get("lut_x0", 0)
        lines.append("  %3d -> R %6.1f  G %6.1f  B %6.1f" % (code, lut[0][i], lut[1][i], lut[2][i]))
    lines += ["", "errors                    mean RGB  max RGB  mean dE76  max dE76"]
    for name in ("all_patches", "unclipped_patches"):
        if not s[name]:
            continue
        for k in ("before", "after"):
            v = s[name][k]
            lines.append("  %-17s %-7s %6.2f  %7.2f  %8.2f  %8.2f" % (name, k, v["mean_rgb"], v["max_rgb"],
                                                                      v["mean_de76"], v["max_de76"]))
    lines.append("  (%d patches, %d with no channel at a rail)" % (s["counts"]["all"], s["counts"]["unclipped"]))
    lines += ["", "worst patches after correction:"]
    for p in sorted(calib["patches"], key=lambda p: -p["after"]["de76"])[:8]:
        lines.append("  %-16s exp %-15s meas %-24s corr %-24s dE %5.2f -> %5.2f%s" % (
            p["name"], p["expected"], [round(v, 1) for v in p["measured"]], [round(v, 1) for v in p["corrected"]],
            p["before"]["de76"], p["after"]["de76"], " (at a rail)" if p["railed"] else ""))
    txt = "\n".join(lines) + "\n"
    with open(os.path.join(out_dir, "report.txt"), "w") as f:
        f.write(txt)

    # Swatches: per patch, expected | measured | corrected.
    sw, lab_w, cols = 40, 230, 4
    cell_w, cell_h = lab_w + 3 * sw + 16, sw + 6
    pp = calib["patches"]
    nrows = (len(pp) + cols - 1) // cols
    img = np.full((nrows * cell_h + 30, cols * cell_w, 3), 40, np.uint8)
    cv2.putText(img, "expected | measured | corrected   (dE76 before > after)", (8, 20),
                cv2.FONT_HERSHEY_SIMPLEX, 0.55, (255, 255, 255), 1)
    for i, p in enumerate(pp):
        cx, cy = (i % cols) * cell_w + 6, 30 + (i // cols) * cell_h
        for j, key in enumerate(("expected", "measured", "corrected")):
            rgb = np.clip(np.rint(p[key]), 0, 255).astype(int)
            cv2.rectangle(img, (cx + j * sw, cy), (cx + (j + 1) * sw - 1, cy + sw - 1),
                          (int(rgb[2]), int(rgb[1]), int(rgb[0])), -1)
        cv2.putText(img, "%s %.1f>%.1f" % (p["name"], p["before"]["de76"], p["after"]["de76"]),
                    (cx + 3 * sw + 6, cy + sw // 2 + 5), cv2.FONT_HERSHEY_SIMPLEX, 0.4, (230, 230, 230), 1)
    cv2.imwrite(os.path.join(out_dir, "swatches.png"), img)
    return txt


# ------------------------------------------------------------------ self-test

def bt_matrix(kr, kb):
    """RGB -> YCbCr (full swing) for luma weights kr, kb."""
    kg = 1 - kr - kb
    return np.array([[kr, kg, kb],
                     [-kr / (2 * (1 - kb)), -kg / (2 * (1 - kb)), 0.5],
                     [0.5, -kg / (2 * (1 - kr)), -kb / (2 * (1 - kr))]])


def synth_capture(ref_rgb, warp, matrix, gamma, limited, jpeg_q, noise, n, seed=1):
    """What a card might deliver: colour matrix, optional limited range,
    per-channel gamma, clipping, offset/scale/crop, noise, JPEG (4:2:0)."""
    rng = np.random.default_rng(seed)
    x = ref_rgb.astype(np.float64) @ np.asarray(matrix).T
    if limited:
        x = 16.0 + x * (219.0 / 255.0)
    x = np.clip(x, 0, 255)
    x = 255.0 * (x / 255.0) ** np.asarray(gamma, np.float64)
    H, W = ref_rgb.shape[:2]
    x = cv2.warpAffine(x.astype(np.float32), np.asarray(warp, np.float32), (W, H), flags=cv2.INTER_LINEAR,
                       borderMode=cv2.BORDER_CONSTANT)
    frames = []
    for _ in range(n):
        f = np.clip(np.rint(x + rng.normal(0, noise, x.shape)), 0, 255).astype(np.uint8)[..., ::-1]
        _, enc = cv2.imencode(".jpg", f, [cv2.IMWRITE_JPEG_QUALITY, jpeg_q])
        frames.append(cv2.imdecode(enc, cv2.IMREAD_COLOR))
    return frames


def selftest(args):
    pat = load_pattern(args.pattern)
    ref = render_pattern(pat)
    ok_all = True
    if args.c_raw:
        raw = np.fromfile(args.c_raw, np.uint8)
        c_img = raw.reshape(pat["height"], pat["width"], 4)[..., :3]
        diff = int((c_img != ref).any(-1).sum())
        print("selftest: C rasteriser (pattern_draw.c) vs Python renderer: %d differing pixels" % diff)
        ok_all &= diff == 0
    # A card that decodes BT.709 YCbCr as BT.601 (rows sum to 1: greys stay grey).
    mis = np.linalg.inv(bt_matrix(0.299, 0.114)) @ bt_matrix(0.2126, 0.0722)
    scenarios = [
        ("identity, MJPG only", np.array([[1, 0, 0], [0, 1, 0]], float), np.eye(3), (1, 1, 1), False, 92, 1.0),
        ("709-as-601 matrix, gamma 1.08/1.00/0.93, overscan 1.25% + offset",
         np.array([[1.0125, 0, -14.0], [0, 1.0125, -9.0]]), mis, (1.08, 1.0, 0.93), False, 85, 1.5),
        ("limited range kept (16-235), mild crosstalk, shifted 3/2 px",
         np.array([[1.0, 0, -3.0], [0, 1.0, 2.0]]),
         np.array([[0.96, 0.03, 0.01], [0.02, 0.97, 0.01], [0.0, 0.04, 0.96]]), (1, 1, 1), True, 80, 2.0),
        ("limited range + 709-as-601 + gamma 1.05 on R, overscan 1% + offset",
         np.array([[1.01, 0, -8.0], [0, 1.01, -5.0]]), mis, (1.05, 1, 1), True, 85, 1.5),
    ]
    for idx, (name, warp, matrix, gamma, limited, q, noise) in enumerate(scenarios, 1):
        frames = synth_capture(ref, warp, matrix, gamma, limited, q, noise, args.frames)
        meas, _ = measure_frames(frames, pat, source="selftest: " + name, ref=ref)
        cal = fit(meas)
        g = meas["geometry"]
        werr = np.abs(np.array(g["warp_pattern_to_capture"]) - warp)
        geo_ok = werr[:, :2].max() < 1e-3 and werr[:, 2].max() < 0.3
        u = cal["summary"]["unclipped_patches"]
        n_un, n_all = cal["summary"]["counts"]["unclipped"], cal["summary"]["counts"]["all"]
        col_ok = u["after"]["max_de76"] < 2.0
        ok_all &= geo_ok and col_ok
        print("selftest %d: %s" % (idx, name))
        print("  geometry: scale %.5f %.5f offset %.2f %.2f (true %.5f %.5f %.2f %.2f); cropped %s; "
              "edge border seen %s -> %s" % (
                  g["scale"][0], g["scale"][1], g["offset_px"][0], g["offset_px"][1],
                  warp[0, 0], warp[1, 1], warp[0, 2], warp[1, 2], g["cropped_pattern_px"],
                  [k for k, v in g["edge_border_visible"].items() if v], "ok" if geo_ok else "FAIL"))
        print("  range: %s" % cal["levels"]["range"])
        print("  unclipped patches %d/%d: dE76 before mean %.2f max %.2f -> after mean %.2f max %.2f; "
              "RGB after mean %.2f max %.2f -> %s" % (
                  n_un, n_all, u["before"]["mean_de76"], u["before"]["max_de76"], u["after"]["mean_de76"],
                  u["after"]["max_de76"], u["after"]["mean_rgb"], u["after"]["max_rgb"], "ok" if col_ok else "FAIL"))
        a = cal["summary"]["all_patches"]["after"]
        print("  all patches after: dE76 mean %.2f max %.2f" % (a["mean_de76"], a["max_de76"]))
        if args.out_dir:
            write_report(cal, os.path.join(args.out_dir, "scenario%d" % idx))
    ok_all &= selftest_yuy2(pat, ref, args)
    print("selftest: %s" % ("PASS" if ok_all else "FAIL"))
    return 0 if ok_all else 1


def encode_yuy2(rgb, rng=None, noise=0.0):
    """RGB float HxWx3 -> raw YUY2 bytes as the card sends them: BT.709
    limited range, chroma of each pixel pair taken from the even pixel."""
    h, w = rgb.shape[:2]
    m = capture_io.rgb_to_ycbcr_matrix()
    yuv = rgb.reshape(-1, 3) @ m[:, :3].T + m[:, 3]
    yuv = yuv.reshape(h, w, 3)
    if rng is not None and noise:
        yuv = yuv + rng.normal(0, noise, yuv.shape)
    yuv = np.clip(np.rint(yuv), 0, 255).astype(np.uint8)
    out = np.empty((h, w // 2, 4), np.uint8)
    out[..., 0] = yuv[:, 0::2, 0]
    out[..., 1] = yuv[:, 0::2, 1]
    out[..., 2] = yuv[:, 1::2, 0]
    out[..., 3] = yuv[:, 0::2, 2]
    return out.reshape(1, -1)


def selftest_yuy2(pat, ref, args):
    """The raw path: the console's RGB through a slightly off card (gains,
    a little crosstalk, 4:2:2, noise) into YUY2; capture_io decodes it, measure
    + fit calibrate it, and Capture.read()'s fast path must match the exact
    float correction."""
    h, w = ref.shape[:2]
    rng = np.random.default_rng(5)
    card = np.array([[0.985, 0.01, 0.0], [0.0, 0.99, 0.005], [0.0, 0.015, 0.975]])
    rgb = ref.astype(np.float64) @ card.T + np.array([0.6, -0.4, 0.8])
    raws = [encode_yuy2(rgb, rng, 0.8) for _ in range(args.frames)]
    frames = [capture_io.decode_yuy2(r, w, h) for r in raws]
    meas, _ = measure_frames(frames, pat, source="selftest: raw YUY2 709", ref=ref)
    meas["capture_kind"] = "raw709"
    cal = fit(meas)
    a = cal["summary"]["all_patches"]
    cor = capture_io.Corrector(cal)
    cap = capture_io.Capture(None, "raw709", w, h, cor)
    fast = cap.decode(raws[0])
    exact = correct(frames[0], cal)
    d = np.abs(fast.astype(int) - exact)
    ok = a["after"]["max_de76"] < 2.0 and d.max() <= 3 and d.mean() < 0.2
    print("selftest yuy2: raw BT.709 YUY2 (gains 0.985/0.99/0.975, crosstalk, 4:2:2, noise)")
    print("  all %d patches: dE76 before mean %.2f max %.2f -> after mean %.2f max %.2f" % (
        cal["summary"]["counts"]["all"], a["before"]["mean_de76"], a["before"]["max_de76"],
        a["after"]["mean_de76"], a["after"]["max_de76"]))
    print("  Capture.read() path %s vs exact correction: max %d, mean %.3f codes -> %s" % (
        cor.describe(), d.max(), d.mean(), "ok" if ok else "FAIL"))
    return ok


# ------------------------------------------------------------------ CLI

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pattern", default=PATTERN_JSON)
    sub = ap.add_subparsers(dest="cmd", required=True)

    m = sub.add_parser("measure")
    m.add_argument("--device", type=int, default=1)
    m.add_argument("--frames", type=int, default=60)
    m.add_argument("--fourcc", default="MJPG", help="DirectShow fallback only: MJPG (default) or YUY2")
    m.add_argument("--dshow", action="store_true",
                   help="use OpenCV's DirectShow BGR instead of the raw YUY2 / BT.709 decode")
    m.add_argument("--kind", default="raw709", help="with --image: the path the images came from")
    m.add_argument("--no-viewer", action="store_true", help="never use tv_viewer.py's shared frame")
    m.add_argument("--image", nargs="*", help="measure these PNG(s) (globs ok) instead of the card")
    m.add_argument("--out", default=DEFAULT_MEAS)

    f = sub.add_parser("fit")
    f.add_argument("--measurement", default=DEFAULT_MEAS)
    f.add_argument("--out", default=DEFAULT_CALIB)

    a = sub.add_parser("apply")
    a.add_argument("input")
    a.add_argument("output")
    a.add_argument("--calib", default=DEFAULT_CALIB)
    a.add_argument("--geometry", action="store_true", help="also undo the card's offset/scale")

    r = sub.add_parser("report")
    r.add_argument("--calib", default=DEFAULT_CALIB)
    r.add_argument("--out-dir", default=os.path.normpath(os.path.join(HERE, "..", "build", "capture_report")))

    s = sub.add_parser("selftest")
    s.add_argument("--frames", type=int, default=8)
    s.add_argument("--c-raw", help="raw RGBA written by colorbars_wiiu/src/test_pattern_draw.c, to compare")
    s.add_argument("--out-dir", help="write each scenario's report here")

    args = ap.parse_args()
    if args.cmd == "selftest":
        return selftest(args)
    if args.cmd == "measure":
        pat = load_pattern(args.pattern)
        if args.image:
            paths = [p for g in args.image for p in sorted(glob.glob(g))]
            frames = [cv2.imread(p) for p in paths]
            if not frames or any(fr is None for fr in frames):
                sys.exit("capture_calibrate: cannot read %s" % args.image)
            src = "images: " + ", ".join(paths[:3]) + (" ..." if len(paths) > 3 else "")
            kind = args.kind
        else:
            frames, src, kind = grab_frames(args.device, args.frames, args.fourcc,
                                            use_viewer=not args.no_viewer, raw=not args.dshow)
        meas, avg = measure_frames(frames, pat, source=src)
        meas["capture_kind"] = kind
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        png = os.path.splitext(args.out)[0] + "_avg.png"
        cv2.imwrite(png, np.clip(np.rint(avg), 0, 255).astype(np.uint8))
        meas["average_png"] = png
        with open(args.out, "w") as fh:
            json.dump(meas, fh, indent=1)
        g = meas["geometry"]
        print("measure: %s, %d frames -> %s" % (src, len(frames), args.out))
        print("  geometry: scale %.5f %.5f offset %.2f %.2f cropped %s edge border %s" % (
            g["scale"][0], g["scale"][1], g["offset_px"][0], g["offset_px"][1], g["cropped_pattern_px"],
            g["edge_border_visible"]))
        return 0
    if args.cmd == "fit":
        with open(args.measurement) as fh:
            meas = json.load(fh)
        cal = fit(meas)
        with open(args.out, "w") as fh:
            json.dump(cal, fh, indent=1)
        s_ = cal["summary"]["unclipped_patches"] or cal["summary"]["all_patches"]
        print("fit: range %s" % cal["levels"]["range"])
        print("  dE76 (unclipped patches) before mean %.2f max %.2f -> after mean %.2f max %.2f; saved %s" % (
            s_["before"]["mean_de76"], s_["before"]["max_de76"], s_["after"]["mean_de76"],
            s_["after"]["max_de76"], args.out))
        return 0
    if args.cmd == "apply":
        img = cv2.imread(args.input)
        if img is None:
            sys.exit("capture_calibrate: cannot read " + args.input)
        cv2.imwrite(args.output, correct(img, load_calib(args.calib), geometry=args.geometry))
        print("apply: %s -> %s" % (args.input, args.output))
        return 0
    if args.cmd == "report":
        print(write_report(load_calib(args.calib), args.out_dir), end="")
        print("report: %s" % os.path.abspath(args.out_dir))
        return 0
    return 2


if __name__ == "__main__":
    sys.exit(main())
