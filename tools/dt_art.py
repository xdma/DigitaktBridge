#!/usr/bin/env python3
"""dt_art.py - DT Track's skin pictures: the knob (a ridged cap that turns, inside a ring of dots that
light up to the value), the source pads, and one abstract background per page.

The backgrounds are original abstract compositions in the spirit of the posters Elektron puts in its
boxes (flat geometric shapes, op-art lines, a small palette). Two families alternate over the pages:
"geometry" and "lines". The title "DT Track", the page name and the SHOSTAK mark are baked in (the MPC
does not draw fixed-text labels). Shapes stay away from the title and fade out above the knob row.

Angles: degrees, 0 = up, clockwise. A knob sweeps -135..+135. Backgrounds are designed on a
640 x 314 grid and drawn at twice that, 1280 x 628 (the MPC draws images at their native size).
"""
import math
import os

from raster import Canvas, draw_mask, hexc, svg_mask

BG = "#111113"
CREAM = "#e8dcc4"
RUST = "#b5532f"
TEAL = "#2f6f73"
YELLOW = "#f2c230"
RED = "#d8452e"
BLUE = "#5a7fa6"
ORANGE = "#ff7a1a"
RUST_ORANGE = "#e0703f"
TEAL_LIGHT = "#3f9a9f"

KNOB = 96        # knob size in pixels (ring and cap)
RING_DOTS = 15
# The author's signature: the approved white SHOSTAK mark 02, a byte-for-byte copy. Never redraw, tint or stretch it.
MARK = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "plugins", "DTTrack", "brand", "source", "02-mark-white.svg")
MARK_SIZE = 40
MARK_BOTTOM = 614
SCALE = 2        # backgrounds: the 640 x 314 design grid drawn at this scale

# (tab, family, accent): the accent colours the ring dots and the lit pads of that page.
PAGES = [
    ("MAIN", "geometry", RED),
    ("SRC", "lines", YELLOW),
    ("FLTR", "geometry", RUST_ORANGE),
    ("AMP", "lines", RED),
    ("FX", "geometry", TEAL_LIGHT),
    ("LFO1", "lines", ORANGE),
    ("LFO2", "geometry", BLUE),
    ("LFO3", "lines", YELLOW),
]

DIGIT_SIZE = 28
WORD_SIZE = 22
CAPTIONS = [str(n) for n in range(1, 17)] + ["MAIN", "DELAY", "REVERB", "CHORUS", "INPUT", "GLOBAL", "READ", "REC", "ALL", "DRIVE EXT", "DRIVE INT", "BUILD", "CREATE", "POOL", "DEVICE",
                                                "BD", "SD", "RS/CP", "BT", "LT", "MT/HT", "CH/OH", "CY/CB",
                                                "BUS 1", "BUS 2", "BUS 3", "BUS 4", "SEND 1", "SEND 2", "SEND 3"]


def caption_spec(text):
    return (text, "SemiBold", DIGIT_SIZE if text.isdigit() else WORD_SIZE)


# MAIN's RECORD section: one frame around REC, ALL, the drive switch and the REC line (pixels, 1280 x 628).
REC_PANEL = (36, 354, 1124, 92)
REC_TITLE = ("RECORD", "SemiBold", 20)


def text_specs():
    """Every text the skin bakes in, for one raster.text_masks() call."""
    return ([("DT Track", "Bold", 48), REC_TITLE] +
            [(t, "SemiBold", 22) for t, _, _ in PAGES] + [caption_spec(c) for c in CAPTIONS])


# ---- knob

def polar(cx, cy, r, deg):
    a = math.radians(deg)
    return cx + r * math.sin(a), cy - r * math.cos(a)


def knob_angle(v):
    return -135.0 + 270.0 * v


def lit(t, v, bi):
    """Is the bipolar ring's dot at position t (0..1) lit at value v? (from the centre to v)"""
    lo, hi = min(0.5, v), max(0.5, v)
    return lo - 1e-6 <= t <= hi + 1e-6


def draw_ring(c, size, on, acc, off="#3b3b3e"):
    """on(i) -> is dot i (0 at the minimum end) lit."""
    u = size / 100.0
    cx = cy = size / 2.0
    for i in range(RING_DOTS):
        x, y = polar(cx, cy, 45 * u, knob_angle(i / (RING_DOTS - 1)))
        c.circle(x, y, 3.3 * u, acc if on(i) else off)


def ring_frames(size, n, bi, acc):
    """The ring alone, as film-strip frames: unipolar n = 16 (frame k: the first k dots lit),
    bipolar n = 15 (frame k: from the centre dot to dot k)."""
    out = []
    for k in range(n):
        c = Canvas(size, size)
        if bi:
            v = k / (n - 1)
            draw_ring(c, size, lambda i: lit(i / (RING_DOTS - 1), v, True), acc)
        else:
            draw_ring(c, size, lambda i: i < k, acc)
        out.append(c)
    return out


def draw_cap(c, size, angle):
    u = size / 100.0
    cx = cy = size / 2.0
    hi, lo = hexc("#77777b"), hexc("#232326")
    gx, gy, gr = 40 * u, 35 * u, 70 * u
    R = 35 * u
    col = [0, 0, 0]
    # the body, lit from the upper left
    for y in range(int(cy - R) - 1, int(cy + R) + 2):
        for x in range(int(cx - R) - 1, int(cx + R) + 2):
            px, py = x + 0.5, y + 0.5
            d = math.hypot(px - cx, py - cy) - R
            if d >= 0.5:
                continue
            t = min(1.0, math.hypot(px - gx, py - gy) / gr)
            for k in range(3):
                col[k] = hi[k] + (lo[k] - hi[k]) * t
            c.blend(y * c.w + x, tuple(col), min(1.0, 0.5 - d))
    # ridges around the edge
    ridge = hexc("#151517")
    r0, r1 = 30 * u, 35 * u
    step = 12.0
    for y in range(int(cy - R) - 1, int(cy + R) + 2):
        for x in range(int(cx - R) - 1, int(cx + R) + 2):
            px, py = x + 0.5 - cx, y + 0.5 - cy
            r = math.hypot(px, py)
            if r < r0 - 1 or r > r1 + 1:
                continue
            phi = math.degrees(math.atan2(px, -py)) - angle
            dphi = (phi + step / 2) % step - step / 2
            d = max(abs(math.radians(dphi)) * r - 1.0 * u, r0 - r, r - r1)
            if d < 0.5:
                c.blend(y * c.w + x, ridge, min(1.0, 0.5 - d))
    c.circle(cx, cy, 26.5 * u, "#4a4a4e")
    c.circle(cx, cy, 25.5 * u, "#2b2b2e")
    x, y = polar(cx, cy, 18 * u, angle)
    c.circle(x, y, 4.5 * u, "#f2f2f2")


def cap_image(size):
    """The cap with its dot straight up (the value at the centre): the MPC turns it (RotatingImage)."""
    c = Canvas(size, size)
    draw_cap(c, size, 0.0)
    return c


# ---- pads

def pad(w, h, on, acc, caption, radius=8):
    """A source pad or switch; caption: a raster.Mask, drawn centred."""
    c = Canvas(w, h)
    if on:
        c.rect(0.5, 0.5, w - 1, h - 1, acc, radius=radius)
    else:
        c.rect(0.5, 0.5, w - 1, h - 1, "#3a3a3e", radius=radius)
        c.rect(2, 2, w - 4, h - 4, "#1c1c1f", radius=radius - 1.5)
    if caption is not None:
        draw_mask(c, caption, w / 2.0, h / 2.0 + caption.baseline - caption.h / 2.0,
                  BG if on else "#e8e8ea", anchor="centre")
    return c


# ---- backgrounds

def fade_bottom(c, y0):
    """Darken towards the bottom from y0 (grid units) so the knob row reads on any picture."""
    col = hexc(BG)
    top = int(y0 * SCALE)
    for y in range(top, c.h):
        k = min(1.0, (y - top) / (0.75 * (c.h - top)))
        a = 0.93 * k * k * (3 - 2 * k)   # smoothstep: no visible edge where the fade begins
        row = y * c.w
        for x in range(c.w):
            c.blend(row + x, col, a)


def _main(c, s):
    c.rect(584 * s, 0, 56 * s, 314 * s, TEAL)
    c.circle(640 * s, 314 * s, 78 * s, RUST)
    c.circle(640 * s, 314 * s, 34 * s, CREAM)
    c.circle(584 * s, 52 * s, 9 * s, YELLOW)


def _src(c, s):
    c.concentric(80 * s, 330 * s, 30 * s, 22 * s, 26, 1.6 * s, CREAM, lambda i: max(0.0, 0.5 - i * 0.017))
    c.circle(470 * s, 85 * s, 58 * s, YELLOW)
    c.rect(400 * s, 140 * s, 190 * s, 10 * s, CREAM)
    c.rect(400 * s, 160 * s, 120 * s, 10 * s, RED)


def _fltr(c, s):
    c.circle(520 * s, 40 * s, 170 * s, RUST)
    c.circle(520 * s, 40 * s, 110 * s, BG)
    c.circle(520 * s, 40 * s, 60 * s, CREAM)
    c.rect(240 * s, -40 * s, 70 * s, 250 * s, TEAL, angle=-18)
    c.half_disc(360 * s, 215 * s, 80 * s, 0, CREAM, 0.9)
    c.circle(330 * s, 105 * s, 12 * s, YELLOW)


def _amp(c, s):
    c.concentric(640 * s, 0, 20 * s, 18 * s, 30, 1.6 * s, CREAM, lambda i: max(0.0, 0.55 - i * 0.017))
    c.rect(170 * s, 105 * s, 120 * s, 120 * s, RED)
    c.circle(230 * s, 165 * s, 34 * s, BG)


def _fx(c, s):
    c.polygon([(360 * s, -20 * s), (640 * s, -20 * s), (640 * s, 230 * s)], TEAL)
    c.half_disc(250 * s, 130 * s, 90 * s, 270, RED)
    c.half_disc(250 * s, 130 * s, 90 * s, 90, CREAM)
    c.rect(420 * s, 40 * s, 10 * s, 150 * s, CREAM)
    c.circle(520 * s, 150 * s, 34 * s, YELLOW)


def _lfo1(c, s):
    for k in range(12):
        base = (110 + k * 12) * s
        amp = 18 * s
        c.curve(lambda x, b=base: b + amp * math.sin(x / (45.0 * s)),
                lambda x: amp / (45.0 * s) * math.cos(x / (45.0 * s)),
                1.6 * s, CREAM, max(0.0, 0.6 - k * 0.04))
    c.circle(500 * s, 60 * s, 40 * s, ORANGE)


def _lfo2(c, s):
    cols = [BLUE, CREAM, RED, YELLOW, TEAL]
    for i in range(5):
        c.circle((190 + i * 90) * s, (135 + (30 if i % 2 else -10)) * s, 52 * s, cols[i])
    c.rect(300 * s, 40 * s, 310 * s, 6 * s, CREAM)


def _lfo3(c, s):
    for x in range(150, 900, 16):
        c.segment(x * s, -10 * s, (x - 180) * s, 240 * s, 1.6 * s, CREAM, 0.4)
    c.rect(300 * s, 70 * s, 200 * s, 110 * s, BG)
    c.rect(300 * s, 70 * s, 200 * s, 110 * s, BLUE, 0.9)
    c.circle(500 * s, 180 * s, 22 * s, YELLOW)


_DRAW = {"MAIN": _main, "SRC": _src, "FLTR": _fltr, "AMP": _amp, "FX": _fx, "LFO1": _lfo1, "LFO2": _lfo2, "LFO3": _lfo3}


def mark_right(tab):
    """The mark's right edge: in the corner, on MAIN left of the quarter circle."""
    return 1110 if tab == "MAIN" else 1250


def background(tab, masks):
    """The page picture, 1280 x 628, with "DT Track", the page name and the SHOSTAK mark baked in."""
    s = SCALE
    c = Canvas(640 * s, 314 * s, BG)
    _DRAW[tab](c, s)
    if tab != "MAIN":
        fade_bottom(c, 170)
    draw_mask(c, masks[("DT Track", "Bold", 48)], 36, 56, "#ffffff")
    draw_mask(c, masks[(tab, "SemiBold", 22)], 40, 94, "#f2f2f2", 0.8)
    draw_mask(c, svg_mask(MARK, MARK_SIZE), mark_right(tab), MARK_BOTTOM, "#ffffff", anchor="right")
    if tab == "MAIN":
        x, y, w, h = REC_PANEL
        c.rect(x, y, w, h, "#4a4a4f", radius=12)
        c.rect(x + 2, y + 2, w - 4, h - 4, "#18181b", radius=10.5)
        title = masks[REC_TITLE]
        draw_mask(c, title, x + 20, y + h / 2.0 + title.baseline - title.h / 2.0, RED)
    return c
