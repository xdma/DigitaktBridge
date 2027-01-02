#!/usr/bin/env python3
"""raster.py - a tiny anti-aliased RGBA rasteriser and PNG writer in pure Python (no PIL here).

Shapes are drawn by coverage from a signed distance in pixels (negative inside): cov = clamp(0.5 - d).
Colours are (r, g, b) 0..255 plus an alpha 0..1; compositing is "source over" on straight alpha.
"""
import json
import math
import os
import re
import struct
import subprocess
import tempfile
import zlib


def hexc(s):
    s = s.lstrip("#")
    return tuple(int(s[i:i + 2], 16) for i in (0, 2, 4))


class Canvas:
    def __init__(self, w, h, bg=None):
        self.w, self.h = w, h
        n = w * h
        if bg is None:
            self.r = [0.0] * n; self.g = [0.0] * n; self.b = [0.0] * n; self.a = [0.0] * n
        else:
            c = hexc(bg) if isinstance(bg, str) else bg
            self.r = [float(c[0])] * n; self.g = [float(c[1])] * n; self.b = [float(c[2])] * n; self.a = [1.0] * n

    def blend(self, i, col, cov):
        if cov <= 0.0:
            return
        sa = cov
        da = self.a[i]
        oa = sa + da * (1.0 - sa)
        if oa <= 0.0:
            return
        k = da * (1.0 - sa)
        self.r[i] = (col[0] * sa + self.r[i] * k) / oa
        self.g[i] = (col[1] * sa + self.g[i] * k) / oa
        self.b[i] = (col[2] * sa + self.b[i] * k) / oa
        self.a[i] = oa

    def fill(self, sdf, colour, alpha=1.0, box=None):
        """sdf(x, y) -> signed distance at the pixel centre. box = (x0, y0, x1, y1) limits the scan."""
        col = hexc(colour) if isinstance(colour, str) else colour
        x0, y0, x1, y1 = box if box else (0, 0, self.w, self.h)
        x0 = max(0, int(math.floor(x0)) - 1); y0 = max(0, int(math.floor(y0)) - 1)
        x1 = min(self.w, int(math.ceil(x1)) + 1); y1 = min(self.h, int(math.ceil(y1)) + 1)
        w = self.w
        for y in range(y0, y1):
            py = y + 0.5
            row = y * w
            for x in range(x0, x1):
                d = sdf(x + 0.5, py)
                if d < 0.5:
                    cov = 0.5 - d
                    self.blend(row + x, col, alpha * (cov if cov < 1.0 else 1.0))

    # ---- shapes
    def circle(self, cx, cy, r, colour, alpha=1.0):
        self.fill(lambda x, y: math.hypot(x - cx, y - cy) - r, colour, alpha, (cx - r, cy - r, cx + r, cy + r))

    def ring(self, cx, cy, r, width, colour, alpha=1.0):
        R = r + width
        self.fill(lambda x, y: abs(math.hypot(x - cx, y - cy) - r) - width / 2, colour, alpha, (cx - R, cy - R, cx + R, cy + R))

    def rect(self, x, y, w, h, colour, alpha=1.0, angle=0.0, radius=0.0):
        cx, cy, hw, hh = x + w / 2, y + h / 2, w / 2, h / 2
        ca, sa = math.cos(math.radians(-angle)), math.sin(math.radians(-angle))

        def sdf(px, py):
            dx, dy = px - cx, py - cy
            qx, qy = abs(dx * ca - dy * sa) - hw + radius, abs(dx * sa + dy * ca) - hh + radius
            return math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - radius
        e = math.hypot(hw, hh)
        self.fill(sdf, colour, alpha, (cx - e, cy - e, cx + e, cy + e))

    def polygon(self, pts, colour, alpha=1.0):
        """Convex polygon, points in clockwise screen order."""
        edges = []
        n = len(pts)
        for i in range(n):
            (ax, ay), (bx, by) = pts[i], pts[(i + 1) % n]
            l = math.hypot(bx - ax, by - ay)
            edges.append((ax, ay, (by - ay) / l, -(bx - ax) / l))   # outward normal for clockwise order

        def sdf(x, y):
            return max((x - ax) * nx + (y - ay) * ny for ax, ay, nx, ny in edges)
        xs, ys = [p[0] for p in pts], [p[1] for p in pts]
        self.fill(sdf, colour, alpha, (min(xs), min(ys), max(xs), max(ys)))

    def half_disc(self, cx, cy, r, angle, colour, alpha=1.0):
        """The half of a disc on the side the direction `angle` (degrees, 0 = up, clockwise) points to."""
        nx, ny = math.sin(math.radians(angle)), -math.cos(math.radians(angle))
        self.fill(lambda x, y: max(math.hypot(x - cx, y - cy) - r, -((x - cx) * nx + (y - cy) * ny)),
                  colour, alpha, (cx - r, cy - r, cx + r, cy + r))

    def segment(self, ax, ay, bx, by, width, colour, alpha=1.0):
        vx, vy = bx - ax, by - ay
        ll = vx * vx + vy * vy or 1e-9

        def sdf(x, y):
            t = max(0.0, min(1.0, ((x - ax) * vx + (y - ay) * vy) / ll))
            return math.hypot(x - ax - t * vx, y - ay - t * vy) - width / 2
        m = width
        self.fill(sdf, colour, alpha, (min(ax, bx) - m, min(ay, by) - m, max(ax, bx) + m, max(ay, by) + m))

    def curve(self, f, df, width, colour, alpha=1.0, x0=0, x1=None):
        """y = f(x) drawn as a line of `width`; df = f'."""
        x1 = self.w if x1 is None else x1

        def sdf(x, y):
            return abs(y - f(x)) / math.sqrt(1.0 + df(x) ** 2) - width / 2
        ys = [f(x) for x in range(int(x0), int(x1), 4)]
        self.fill(sdf, colour, alpha, (x0, min(ys) - width - 20, x1, max(ys) + width + 20))

    def concentric(self, cx, cy, r0, step, count, width, colour, alpha_of):
        """`count` rings from r0, `step` apart; alpha_of(i) gives each ring's opacity."""
        col = hexc(colour)
        for y in range(self.h):
            row = y * self.w
            for x in range(self.w):
                d = math.hypot(x + 0.5 - cx, y + 0.5 - cy) - r0
                i = int(round(d / step))
                if i < 0 or i >= count:
                    continue
                e = abs(d - i * step) - width / 2
                if e < 0.5:
                    c = 0.5 - e
                    self.blend(row + x, col, alpha_of(i) * (c if c < 1 else 1))

    def paste(self, other, ox, oy):
        for y in range(other.h):
            for x in range(other.w):
                j = y * other.w + x
                a = other.a[j]
                if a > 0 and 0 <= x + ox < self.w and 0 <= y + oy < self.h:
                    self.blend((y + oy) * self.w + x + ox, (other.r[j], other.g[j], other.b[j]), a)

    def rgba_bytes(self):
        out = bytearray(self.w * self.h * 4)
        for i in range(self.w * self.h):
            o = 4 * i
            out[o] = int(self.r[i] + 0.5) if self.r[i] < 255 else 255
            out[o + 1] = int(self.g[i] + 0.5) if self.g[i] < 255 else 255
            out[o + 2] = int(self.b[i] + 0.5) if self.b[i] < 255 else 255
            out[o + 3] = int(self.a[i] * 255 + 0.5)
        return bytes(out)


def write_png(path, w, h, rgba, alpha=True):
    """rgba: w*h*4 bytes. alpha=False writes RGB (smaller; for opaque backgrounds)."""
    ch = 4 if alpha else 3
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        row = rgba[y * w * 4:(y + 1) * w * 4]
        if alpha:
            raw += row
        else:
            for x in range(w):
                raw += row[4 * x:4 * x + 3]

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6 if alpha else 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def write_strip(path, frames, alpha=True):
    """Frames (Canvases of one size) stacked vertically, frame 0 on top."""
    w, h = frames[0].w, frames[0].h
    write_png(path, w, h * len(frames), b"".join(f.rgba_bytes() for f in frames), alpha)


# ---- text (rendered by CoreText through tools/text_masks.swift; macOS only)

FONT_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fonts")
FONTS = {"Regular": "TitilliumWeb-Regular.ttf", "SemiBold": "TitilliumWeb-SemiBold.ttf", "Bold": "TitilliumWeb-Bold.ttf"}


class Mask:
    def __init__(self, w, h, baseline, cov):
        self.w, self.h, self.baseline, self.cov = w, h, baseline, cov


def svg_mask(path, size, rows=16):
    """The first path of an SVG (absolute M, L, C, Z; filled even-odd) as a Mask, size x size for a square viewBox,
    baseline at the bottom. The shape is taken as it is: no stroke, no hinting."""
    with open(path) as f:
        svg = f.read()
    x0, y0, vw, vh = (float(v) for v in re.search(r'viewBox="([^"]+)"', svg).group(1).split())
    toks = re.findall(r"[A-Za-z]|-?\d+(?:\.\d+)?", re.search(r'\sd="([^"]+)"', svg).group(1))
    k = size / vw
    w, h = int(size), int(math.ceil(vh * k))
    edges, pts, cmd, i = [], [], None, 0
    while i < len(toks):
        if toks[i].isalpha():
            cmd = toks[i]
            i += 1
            if cmd not in "MLCZ":
                raise ValueError("%s: path command %s" % (path, cmd))
            if cmd == "Z":
                edges += zip(pts, pts[1:] + pts[:1])
                pts = []
                continue
        n = 6 if cmd == "C" else 2
        v = [float(t) for t in toks[i:i + n]]
        i += n
        p = [((v[j] - x0) * k, (v[j + 1] - y0) * k) for j in range(0, n, 2)]
        if cmd == "C":
            a, (b, c, d) = pts[-1], p
            for s in range(1, 33):
                t = s / 32.0
                f = ((1 - t) ** 3, 3 * t * (1 - t) ** 2, 3 * t * t * (1 - t), t ** 3)
                pts.append(tuple(f[0] * a[m] + f[1] * b[m] + f[2] * c[m] + f[3] * d[m] for m in (0, 1)))
        else:
            pts.append(p[0])
    cov = bytearray(w * h)
    for y in range(h):
        line = [0.0] * w
        for r in range(rows):
            sy = y + (r + 0.5) / rows
            xs = sorted(a[0] + (sy - a[1]) * (b[0] - a[0]) / (b[1] - a[1]) for a, b in edges if (a[1] <= sy) != (b[1] <= sy))
            for l, e in zip(xs[::2], xs[1::2]):
                for x in range(max(0, int(l)), min(w, int(math.ceil(e)))):
                    line[x] += max(0.0, min(e, x + 1) - max(l, x))
        for x in range(w):
            cov[y * w + x] = min(255, int(round(line[x] * 255.0 / rows)))
    return Mask(w, h, h, cov)


def text_masks(specs):
    """specs: list of (text, weight, size). Returns {spec: Mask}. One swift run for the whole list."""
    specs = list(dict.fromkeys(specs))
    tmp = tempfile.mkdtemp(prefix="dt-text-")
    jobs = [{"font": os.path.join(FONT_DIR, FONTS[w]), "size": float(s), "text": t, "out": os.path.join(tmp, "%d.bin" % i)}
            for i, (t, w, s) in enumerate(specs)]
    with open(os.path.join(tmp, "jobs.json"), "w") as f:
        json.dump(jobs, f)
    here = os.path.dirname(os.path.abspath(__file__))
    try:
        subprocess.check_call(["swift", os.path.join(here, "text_masks.swift"), os.path.join(tmp, "jobs.json")])
        out = {}
        for spec, job in zip(specs, jobs):
            b = open(job["out"], "rb").read()
            w, h, base, _ = struct.unpack("<IIII", b[:16])
            out[spec] = Mask(w, h, base, b[16:16 + w * h])
        return out
    finally:
        for name in os.listdir(tmp):
            os.remove(os.path.join(tmp, name))
        os.rmdir(tmp)


def draw_mask(canvas, m, x, y, colour, alpha=1.0, anchor="left"):
    """Draw mask m with its baseline at y. anchor: left, centre or right of x."""
    col = hexc(colour) if isinstance(colour, str) else colour
    if anchor == "centre":
        x -= m.w / 2.0
    elif anchor == "right":
        x -= m.w
    ox, oy = int(round(x)), int(round(y)) - m.baseline
    for j in range(m.h):
        yy = oy + j
        if yy < 0 or yy >= canvas.h:
            continue
        for i in range(m.w):
            c = m.cov[j * m.w + i]
            xx = ox + i
            if c and 0 <= xx < canvas.w:
                canvas.blend(yy * canvas.w + xx, col, alpha * c / 255.0)
