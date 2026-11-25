#!/usr/bin/env python3
"""make_views.py - DT Track's small "Digitakt screen" pictures as MPC film strips.

Each strip is vertical, frame 0 at the top, drawn at native size (the MPC does not scale film-strip
frames). Frame counts of the computed pictures come from plugins/DTTrack/src/views.h (read below), so
the plugin's frame numbers and these pictures agree. On the Live III, strips up to 20480 px tall render
(docs/feasibility.md step 9); every strip here stays within that.

Usage: python3 tools/make_views.py <out_dir>
Pure Python (no PIL): a small RGB raster and a PNG writer.
"""
import math
import os
import re
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VIEWS_H = os.path.join(ROOT, "plugins", "DTTrack", "src", "views.h")
MAX_STRIP_PX = 20480
# The MPC decodes all strips once, shared by every instance (feasibility.md step 10): keep the total
# small, since that memory is also the MPC's sample memory (Dima: about 120 MB).
MEMORY_BUDGET_BYTES = 125_000_000

BG = (0x14, 0x14, 0x15)
GRID = (0x2c, 0x2c, 0x2e)
DIM = (0x5a, 0x5a, 0x5e)
LINE = (0xd3, 0x11, 0x45)
FILL = 0.22


def read_constants(path=VIEWS_H):
    return {m.group(1): int(m.group(2))
            for m in re.finditer(r"constexpr int (k\w+) = (\d+);", open(path).read())}


K = read_constants()
LFO_FRAMES = K["kLfoWaves"] * K["kLfoDepthLevels"] * K["kLfoSpeedSteps"]

# file: (width, frame height, frames). make_skin.py places them.
STRIPS = {
    "view_src_wave.png": (1200, 240, 16),
    "view_src_window.png": (1200, 24, K["kSrcStartSteps"] * K["kSrcLengthSteps"]),
    "view_fltr_curve.png": (560, 110, K["kFltrFreqSteps"] * K["kFltrResoSteps"]),
    "view_fltr_env.png": (320, 100, K["kFenvDepthLevels"] * K["kFenvDecaySteps"]),
    "view_amp_pan.png": (420, 60, 33),
    "view_amp_vol.png": (420, 60, 33),
    "view_fx_bar.png": (110, 260, 33),
    "view_fx_drive.png": (420, 260, 16),
    "view_lfo.png": (900, 64, LFO_FRAMES),
}


# ---- raster ----

class Img:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.px = bytearray(bytes(BG) * (w * h))

    def put(self, x, y, c, a=1.0):
        if 0 <= x < self.w and 0 <= y < self.h and a > 0:
            i = (y * self.w + x) * 3
            if a >= 1:
                self.px[i:i + 3] = bytes(c)
            else:
                for k in range(3):
                    self.px[i + k] = int(self.px[i + k] + (c[k] - self.px[i + k]) * a + 0.5)

    def hline(self, y, c, x0=0, x1=None):
        x1 = self.w if x1 is None else x1
        if 0 <= y < self.h:
            i = (y * self.w + x0) * 3
            self.px[i:i + 3 * (x1 - x0)] = bytes(c) * (x1 - x0)

    def vline(self, x, c, y0=0, y1=None):
        for y in range(y0, self.h if y1 is None else y1):
            self.put(x, y, c)

    def rect(self, x0, y0, x1, y1, c, a=1.0):
        for y in range(max(0, y0), min(self.h, y1)):
            if a >= 1:
                self.hline(y, c, max(0, x0), min(self.w, x1))
            else:
                for x in range(max(0, x0), min(self.w, x1)):
                    self.put(x, y, c, a)

    def disc(self, cx, cy, r, c):
        for y in range(int(cy - r - 1), int(cy + r + 2)):
            for x in range(int(cx - r - 1), int(cx + r + 2)):
                d = math.hypot(x - cx, y - cy)
                self.put(x, y, c, max(0.0, min(1.0, r + 0.5 - d)))

    def curve(self, ys, base=None, width=2.4):
        """An anti-aliased polyline through one y per column; filled towards `base` (a y) if given."""
        half = width / 2.0
        w = self.w
        if base is not None:
            for x in range(w):
                yc = ys[x]
                lo, hi = (yc, base) if yc < base else (base, yc)
                for y in range(max(0, int(math.floor(lo))), min(self.h, int(math.ceil(hi)) + 1)):
                    cov = min(1.0, y + 1 - lo, hi - y) if hi - lo > 1 else 0.5
                    self.put(x, y, LINE, FILL * max(0.0, cov))
        for x in range(w):
            a, b, c = ys[max(0, x - 1)], ys[x], ys[min(w - 1, x + 1)]
            lo = int(max(0, math.floor(min(a, b, c) - width - 1)))
            hi = int(min(self.h - 1, math.ceil(max(a, b, c) + width + 1)))
            for y in range(lo, hi + 1):
                d = min(seg_dist(x, y, x - 1, a, x, b), seg_dist(x, y, x, b, x + 1, c))
                self.put(x, y, LINE, max(0.0, min(1.0, half + 0.5 - d)))

    def rows(self):
        return [bytes(self.px[y * self.w * 3:(y + 1) * self.w * 3]) for y in range(self.h)]


def seg_dist(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    l2 = dx * dx + dy * dy
    t = 0.0 if l2 == 0 else max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / l2))
    return math.hypot(ax + t * dx - px, ay + t * dy - py)


def png(path, w, h, rows):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + r for r in rows)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        f.write(chunk(b"IEND", b""))


def level_amount(level, levels):
    """A bipolar level index (middle = 0) as -1..1."""
    half = levels // 2
    return (level - half) / half


# ---- the pictures (each returns one frame) ----

F_LO, F_HI = 20.0, 20000.0


def src_wave(w, h, i, n):
    img = Img(w, h)
    mid = h // 2
    img.hline(mid, GRID)
    gain = 0.04 + 0.96 * i / (n - 1)
    for x in range(w):
        t = x / w
        env = math.exp(-5.0 * t) * 0.85 + 0.12 * math.exp(-1.2 * t)
        wob = 0.6 + 0.4 * abs(math.sin(t * 173.0) * math.sin(t * 61.0 + 1.3))
        a = int(env * wob * gain * (h / 2 - 6))
        for y in range(mid - a, mid + a + 1):
            img.put(x, y, LINE, 0.85)
    return img


def src_window(w, h, i, n):
    img = Img(w, h)
    s, l = divmod(i, K["kSrcLengthSteps"])
    start = s / K["kSrcStartSteps"]
    end = start + (1.0 - start) * (l + 1) / K["kSrcLengthSteps"]
    y0, y1 = h // 2 - 5, h // 2 + 5
    img.rect(0, y0, w, y1, GRID)
    xs, xe = int(start * (w - 1)), max(int(start * (w - 1)) + 2, int(end * (w - 1)))
    img.rect(xs, y0, xe, y1, LINE, 0.55)
    for x in (xs, xe - 1):
        img.rect(x - 1, 0, x + 2, h, LINE)
    return img


def fltr_curve(w, h, i, n):
    img = Img(w, h)
    db_top, db_bottom = 18.0, -36.0
    y_of = lambda db: (db_top - db) / (db_top - db_bottom) * (h - 1)
    x_of = lambda f: math.log(f / F_LO) / math.log(F_HI / F_LO) * (w - 1)
    for f in (100.0, 1000.0, 10000.0):
        img.vline(int(round(x_of(f))), GRID)
    img.hline(int(round(y_of(0.0))), GRID)
    fi, ri = divmod(i, K["kFltrResoSteps"])
    fc = F_LO * (F_HI / F_LO) ** ((fi + 0.5) / K["kFltrFreqSteps"])
    q = 0.6 + (ri / (K["kFltrResoSteps"] - 1)) ** 1.5 * 7.0
    ys = []
    for x in range(w):
        r = F_LO * (F_HI / F_LO) ** (x / (w - 1)) / fc
        mag = 1.0 / math.sqrt((1.0 - r * r) ** 2 + (r / q) ** 2)
        ys.append(max(-2.0, min(h + 2.0, y_of(20.0 * math.log10(max(mag, 1e-6))))))
    img.curve(ys, base=h - 1)
    return img


def fltr_env(w, h, i, n):
    img = Img(w, h)
    lv, d = divmod(i, K["kFenvDecaySteps"])
    amount = level_amount(lv, K["kFenvDepthLevels"])
    mid = (h - 1) / 2
    img.hline(int(mid), GRID)
    tau = 0.03 + (d / (K["kFenvDecaySteps"] - 1)) ** 2 * 0.6
    attack = 0.04
    ys = []
    for x in range(w):
        t = x / (w - 1)
        e = t / attack if t < attack else math.exp(-(t - attack) / tau)
        ys.append(mid - amount * e * (mid - 6))
    img.curve(ys, base=mid)
    return img


def amp_pan(w, h, i, n):
    img = Img(w, h)
    y = h // 2
    img.rect(16, y - 1, w - 16, y + 2, DIM)
    img.rect(w // 2 - 1, y - 10, w // 2 + 2, y + 11, DIM)
    img.disc(16 + (w - 33) * i / (n - 1), y, 11, LINE)
    return img


def amp_vol(w, h, i, n):
    img = Img(w, h)
    y0, y1 = h // 2 - 10, h // 2 + 10
    img.rect(16, y0, w - 16, y1, GRID)
    img.rect(16, y0, 16 + int((w - 32) * i / (n - 1)), y1, LINE)
    return img


def fx_bar(w, h, i, n):
    img = Img(w, h)
    x0, x1 = w // 2 - 22, w // 2 + 22
    img.rect(x0, 6, x1, h - 6, GRID)
    img.rect(x0, h - 6 - int((h - 12) * i / (n - 1)), x1, h - 6, LINE)
    return img


def fx_drive(w, h, i, n):
    img = Img(w, h)
    img.hline(h // 2, GRID)
    img.vline(w // 2, GRID)
    g = 0.001 + (i / (n - 1)) * 6.0
    ys = []
    for x in range(w):
        u = (x / (w - 1)) * 2 - 1
        ys.append((h - 1) / 2 - math.tanh(g * u) / math.tanh(g) * ((h - 1) / 2 - 12))
    img.curve(ys)
    return img


RANDOM_STEPS = [0.6, -0.3, 0.9, -0.8, 0.1, -0.5, 0.4, -0.95]


def wave_value(wave, t):
    f = t - math.floor(t)
    if wave == 0:   # TRI
        return 1.0 - 4.0 * abs(f - 0.5)
    if wave == 1:   # SIN
        return math.sin(2 * math.pi * f)
    if wave == 2:   # SQR
        return 1.0 if f < 0.5 else -1.0
    if wave == 3:   # SAW (falling)
        return 1.0 - 2.0 * f
    if wave == 4:   # EXP
        return 2.0 * math.exp(-5.0 * f) - 1.0
    if wave == 5:   # RMP (rising)
        return 2.0 * f - 1.0
    return RANDOM_STEPS[int(f * len(RANDOM_STEPS)) % len(RANDOM_STEPS)]   # RND


def lfo(w, h, i, n):
    img = Img(w, h)
    wave, rest = divmod(i, K["kLfoDepthLevels"] * K["kLfoSpeedSteps"])
    lv, sp = divmod(rest, K["kLfoSpeedSteps"])
    amount = level_amount(lv, K["kLfoDepthLevels"])
    periods = (1, 2, 4)[sp]
    mid = (h - 1) / 2
    img.hline(int(mid), GRID)
    ys = [mid - amount * wave_value(wave, x / w * periods) * (mid - 6) for x in range(w)]
    img.curve(ys)
    return img


DRAW = {
    "view_src_wave.png": src_wave,
    "view_src_window.png": src_window,
    "view_fltr_curve.png": fltr_curve,
    "view_fltr_env.png": fltr_env,
    "view_amp_pan.png": amp_pan,
    "view_amp_vol.png": amp_vol,
    "view_fx_bar.png": fx_bar,
    "view_fx_drive.png": fx_drive,
    "view_lfo.png": lfo,
}


def strip(out, name):
    w, fh, n = STRIPS[name]
    if fh * n > MAX_STRIP_PX:
        sys.exit("%s would be %d px tall (max %d)" % (name, fh * n, MAX_STRIP_PX))
    rows = []
    for i in range(n):
        rows += DRAW[name](w, fh, i, n).rows()
    path = os.path.join(out, name)
    png(path, w, fh * n, rows)
    return path


def generate(out, names=None):
    os.makedirs(out, exist_ok=True)
    return [strip(out, name) for name in (names or STRIPS)]


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    for p in generate(sys.argv[1]):
        print("wrote", p, os.path.getsize(p), "bytes")
