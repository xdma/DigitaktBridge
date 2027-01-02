#!/usr/bin/env python3
"""test_art.py - the skin's picture tools: raster.py (shapes, PNG writer, text masks) and dt_art.py
(knob ring and cap, pads, page backgrounds).

Run: python3 tools/test_art.py   (the text checks need macOS's swift; they are skipped without it)
"""
import hashlib
import os
import shutil
import struct
import sys
import tempfile
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dt_art  # noqa: E402
import raster  # noqa: E402

failures = []


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)


def read_png(path):
    """(w, h, colour type, rows of bytes) of a PNG written with filter 0 (what raster.write_png writes)."""
    data = open(path, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos, idat, w = 8, b"", 0
    while pos < len(data):
        n = struct.unpack(">I", data[pos:pos + 4])[0]
        tag, body = data[pos + 4:pos + 8], data[pos + 8:pos + 8 + n]
        if tag == b"IHDR":
            w, h, depth, ctype = struct.unpack(">IIBB", body[:10])
        elif tag == b"IDAT":
            idat += body
        pos += 12 + n
    raw = zlib.decompress(idat)
    ch = 4 if ctype == 6 else 3
    rows = [raw[y * (w * ch + 1) + 1:(y + 1) * (w * ch + 1)] for y in range(h)]
    return w, h, ctype, rows


def near(c, hexcol, tol=40):
    ref = raster.hexc(hexcol)
    return all(abs(int(c[i]) - ref[i]) <= tol for i in range(3))


def px(canvas, x, y):
    i = int(y) * canvas.w + int(x)
    return (canvas.r[i], canvas.g[i], canvas.b[i], canvas.a[i])


tmp = tempfile.mkdtemp(prefix="dt-art-test-")
try:
    # PNG writer
    c = raster.Canvas(3, 2, "#102030")
    c.blend(0, (255, 0, 0), 1.0)
    path = os.path.join(tmp, "t.png")
    raster.write_png(path, c.w, c.h, c.rgba_bytes())
    w, h, ctype, rows = read_png(path)
    check(w == 3 and h == 2 and ctype == 6 and rows[0][:4] == bytes([255, 0, 0, 255]) and rows[1][4:8] == bytes([16, 32, 48, 255]),
          "png_roundtrip: size, RGBA, pixels")

    # Ring: frame k of 16 lights exactly k dots (unipolar); bipolar frame 7 of 15 lights only the centre.
    size, acc = dt_art.KNOB, dt_art.RED

    def lit_dots(frame):
        out = []
        for i in range(dt_art.RING_DOTS):
            x, y = dt_art.polar(size / 2.0, size / 2.0, 45 * size / 100.0, dt_art.knob_angle(i / (dt_art.RING_DOTS - 1)))
            out.append(near(px(frame, x, y), acc))
        return out
    uni = dt_art.ring_frames(size, 16, False, acc)
    check(len(uni) == 16 and all(sum(lit_dots(f)) == k for k, f in enumerate(uni[:16]) if k <= 15),
          "ring_unipolar: frame k lights k dots")
    bi = dt_art.ring_frames(size, 15, True, acc)
    centre = lit_dots(bi[7])
    check(len(bi) == 15 and sum(centre) == 1 and centre[7], "ring_bipolar: the middle frame lights only the centre dot")
    check(sum(lit_dots(bi[0])) == 8 and lit_dots(bi[0])[0] and sum(lit_dots(bi[14])) == 8 and lit_dots(bi[14])[14],
          "ring_bipolar: the ends light from the centre to the end")

    # Cap: opaque in the middle, transparent in the corners.
    cap = dt_art.cap_image(size)
    check(cap.w == size and px(cap, size / 2, size / 2)[3] > 0.99 and px(cap, 1, 1)[3] == 0.0, "cap: opaque body, clear corners")

    # The SHOSTAK mark: the approved file, whole, symmetric under a half turn as the drawing is, clear margins.
    with open(dt_art.MARK, "rb") as f:
        digest = hashlib.sha256(f.read()).hexdigest()
    check(digest == "8750e4963ac3e80c822cf7159dfee0702d4a1e02a6d549d95eb9af7533ca81f3", "mark: the approved file, unchanged")
    m = raster.svg_mask(dt_art.MARK, 160)
    at = lambda x, y: m.cov[y * m.w + x]
    check((m.w, m.h) == (160, 160) and not any(at(i, j) for i in range(160) for j in (0, 159)) and
          not any(at(j, i) for i in range(160) for j in (0, 159)), "mark: square, nothing touches the edge")
    check(max(abs(at(x, y) - at(159 - x, 159 - y)) for x in range(160) for y in range(160)) <= 24, "mark: the same after a half turn")
    check(at(80, 20) == 255 and at(79, 139) == 255 and at(84, 50) == 0 and at(75, 109) == 0, "mark: the two halves and the cut between them")

    have_swift = shutil.which("swift") is not None
    if not have_swift:
        print("skip  text checks: no swift (macOS only)")
    else:
        masks = raster.text_masks(dt_art.text_specs())
        m = masks[("DT Track", "Bold", 48)]
        check(m.w > 100 and max(m.cov) > 200, "text_mask: 'DT Track' renders")
        p = dt_art.pad(112, 60, True, acc, masks[("3", "SemiBold", 28)])
        check(p.w == 112 and p.h == 60 and near(px(p, 8, 30), acc), "pad: on is filled with the accent")
        tabs = [t for t, _, _ in dt_art.PAGES]
        check(tabs == ["MAIN", "SRC", "FLTR", "AMP", "FX", "LFO1", "LFO2", "LFO3"], "pages: the eight tabs in order")
        ok = True
        for tab, family, accent in dt_art.PAGES:
            bg = dt_art.background(tab, masks)
            title = sum(1 for y in range(20, 60, 2) for x in range(40, 260, 2) if px(bg, x, y)[0] > 200)
            ok &= bg.w == 1280 and bg.h == 628 and title > 50 and family in ("geometry", "lines")
            right, size = dt_art.mark_right(tab), dt_art.MARK_SIZE
            small = raster.svg_mask(dt_art.MARK, size)
            left, top = right - size, dt_art.MARK_BOTTOM - size
            solid = [(x, y) for y in range(size) for x in range(size) if small.cov[y * size + x] == 255]
            whole = len(solid) > 300 and all(min(px(bg, left + x, top + y)[:3]) > 250 for x, y in solid)
            clear = all(sum(px(bg, x, y)[:3]) < 330 for x in (left - 1, right) for y in range(top, top + size))
            check(whole and clear and right < 1280, "%s: the mark is white, whole and on the dark ground" % tab)
        check(ok, "backgrounds: 1280 x 628 with the title baked in, for every tab")
finally:
    shutil.rmtree(tmp)

print("%d FAILED" % len(failures) if failures else "all passed")
sys.exit(1 if failures else 0)
