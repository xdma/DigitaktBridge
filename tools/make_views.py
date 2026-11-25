#!/usr/bin/env python3
"""make_views.py - DT Track's small "Digitakt screen" pictures as MPC film strips (vertical, frame 0 at
the top, drawn at native size: the MPC does not scale film-strip frames).

Spike (2026-11-25): one strip, the filter's response for 32 Freq steps x 4 Reso steps = 128 frames,
frame = (Freq / 4) * 4 + Reso / 32, as DTTrack.cpp computes it in the DTTRACK_TEST_VIEW build.

Usage: python3 tools/make_views.py <out_dir>
Pure Python (no PIL): a tiny RGB canvas and a PNG writer.
"""
import math
import os
import struct
import sys
import zlib

W, H = 400, 120
BG = (0x14, 0x14, 0x15)
GRID = (0x2c, 0x2c, 0x2e)
LINE = (0xd3, 0x11, 0x45)
FILL_ALPHA = 0.22
F_LO, F_HI = 20.0, 20000.0
DB_TOP, DB_BOTTOM = 18.0, -36.0


def png(path, w, h, rows, alpha=False):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + r for r in rows)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6 if alpha else 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        f.write(chunk(b"IEND", b""))


def mix(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t + 0.5) for i in range(3))


def seg_dist(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    l2 = dx * dx + dy * dy
    t = 0.0 if l2 == 0 else max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / l2))
    qx, qy = ax + t * dx - px, ay + t * dy - py
    return math.sqrt(qx * qx + qy * qy)


def x_of_freq(f):
    return (math.log(f / F_LO) / math.log(F_HI / F_LO)) * (W - 1)


def y_of_db(db):
    return (DB_TOP - db) / (DB_TOP - DB_BOTTOM) * (H - 1)


def curve_frame(ys, width=2.4):
    """One frame: grid, the area under the curve, the curve (anti-aliased)."""
    px = [[BG] * W for _ in range(H)]
    for f in (100.0, 1000.0, 10000.0):
        x = int(round(x_of_freq(f)))
        for y in range(H):
            px[y][x] = GRID
    y0 = int(round(y_of_db(0.0)))
    for x in range(W):
        px[y0][x] = GRID
    half = width / 2.0
    for x in range(W):
        yc = ys[x]
        top = max(0, int(math.floor(yc)))
        for y in range(top, H):   # fill below the curve
            px[y][x] = mix(px[y][x], LINE, FILL_ALPHA * (1.0 if y > yc else (y + 1 - yc)))
        neigh = [ys[max(0, x - 1)], yc, ys[min(W - 1, x + 1)]]
        lo = int(max(0, math.floor(min(neigh) - width - 1)))
        hi = int(min(H - 1, math.ceil(max(neigh) + width + 1)))
        for y in range(lo, hi + 1):
            d = min(seg_dist(x, y, x - 1, neigh[0], x, yc), seg_dist(x, y, x, yc, x + 1, neigh[2]))
            c = max(0.0, min(1.0, half + 0.5 - d))
            if c > 0:
                px[y][x] = mix(px[y][x], LINE, c)
    return [bytes(v for p in row for v in p) for row in px]


def lowpass_db(f, fc, q):
    r = f / fc
    mag = 1.0 / math.sqrt((1.0 - r * r) ** 2 + (r / q) ** 2)
    return 20.0 * math.log10(max(mag, 1e-6))


def filter_strip(out):
    rows = []
    for fi in range(32):
        fc = F_LO * (F_HI / F_LO) ** ((fi * 4 + 2) / 127.0)
        for ri in range(4):
            q = 0.6 + (ri / 3.0) ** 1.5 * 7.0
            ys = []
            for x in range(W):
                f = F_LO * (F_HI / F_LO) ** (x / (W - 1))
                ys.append(max(-2.0, min(H + 2.0, y_of_db(lowpass_db(f, fc, q)))))
            rows += curve_frame(ys)
    path = os.path.join(out, "view_filter.png")
    png(path, W, H * 128, rows)
    return path


def test_strips(out):
    """Device check (plan Task 1): a strip taller than 16384 px and a semi-transparent overlay."""
    fw, fh, n = 400, 160, 128
    rows = []
    for i in range(n):
        bar = int((i + 1) / n * (fw - 20))
        for y in range(fh):
            if 60 <= y < 100:
                rows.append(bytes(v for x in range(fw) for v in (LINE if 10 <= x < 10 + bar else GRID)))
            else:
                rows.append(bytes(BG) * fw)
    png(os.path.join(out, "view_tall.png"), fw, fh * n, rows)
    ow, oh = 400, 120
    band = bytes((255, 255, 255, 128))
    clear = bytes((0, 0, 0, 0))
    orows = [b"".join(band if 120 <= x < 280 else clear for x in range(ow)) for _ in range(oh)]
    png(os.path.join(out, "view_overlay.png"), ow, oh, orows, alpha=True)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    os.makedirs(sys.argv[1], exist_ok=True)
    p = filter_strip(sys.argv[1])
    print("wrote", p, os.path.getsize(p), "bytes")
    test_strips(sys.argv[1])
