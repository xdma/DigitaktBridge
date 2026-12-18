#!/usr/bin/env python3
"""make_tile.py - writes DT Track's two small MPC pictures into plugins/DTTrack/browser_images/, which build.py
copies into Plugin Skins/browser_images/ (deps/mpc-plugin-sdk/docs/plugin-images.md):

    soundsmode.png   270 x 110, the plugin's tile in Sounds mode: "DT Track" big and centred on a picture in the
                     skin's poster style (tools/dt_art.py), corners rounded by 4 px
    trackedit.png    64 x 64, the TRACK EDIT button on the Main mode panel: a close-up of the same motif in a
                     circle, with the MPC's white arrow (the SDK's skin_art.track_edit_icon)

The pictures are drawn with the skin's own rasteriser and colours (tools/raster.py, tools/dt_art.py) and the name in
Titillium Web Bold through CoreText (tools/text_masks.swift, so macOS only), then finished with Pillow.

Usage (from the repository root):
    python3 tools/make_tile.py              # writes both images
    python3 tools/make_tile.py --preview    # also plugins/DTTrack/build/tile-grid.png: the tile in a mock
                                            # 4 x 4 Sounds mode grid, and the icon on the Main mode grey
Re-run it when the art changes, then build again.
"""
import argparse
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.append(os.path.join(ROOT, "deps", "mpc-plugin-sdk", "tools"))   # after tools/: raster, dt_art stay ours
import dt_art  # noqa: E402
from raster import Canvas, text_masks  # noqa: E402

try:
    from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont
except ImportError:
    sys.exit("make_tile.py needs Pillow: python3 -m pip install pillow")
import skin_art  # noqa: E402  (the SDK's Track Edit icon: circle, arrow, the validator's rules)

PLUGIN = os.path.join(ROOT, "plugins", "DTTrack")
OUT_DIR = os.path.join(PLUGIN, "browser_images")
PREVIEW = os.path.join(PLUGIN, "build", "tile-grid.png")

NAME = "DT Track"                  # as in plugin.json
TILE_W, TILE_H = 270, 110          # the Sounds mode grid cell; the MPC draws the image unscaled
CORNER = 4                         # the MPC's own tiles have this corner radius
S = 2                              # pictures are drawn at twice the size, then scaled down
NAME_WIDTH = 0.76                  # the name's ink spans this much of the tile's width (guide: 60-80 %)
NAME_SIZES = range(96, 132, 2)     # Titillium Bold sizes tried (at 2x) to reach NAME_WIDTH
GLOW_RADIUS = 4                    # px at 1x: the soft black halo behind the name
GLOW_ALPHA = 0.6
ICON_PICTURE = 256                 # the icon's picture is drawn at this size; track_edit_icon scales it to 64


# ---- the pictures (raster.Canvas, at 2x)

def tile_picture():
    """The tile without the name: the skin's dark ground with its poster shapes pushed to the edges, a teal band
    on the left, the rust ring with its cream core in the bottom right (FLTR's and MAIN's motif) and the yellow
    dot, and a lit red pad, leaving the dark middle calm behind the name."""
    w, h = TILE_W * S, TILE_H * S
    c = Canvas(w, h, dt_art.BG)
    c.rect(-10, -60, 74, 360, dt_art.TEAL, angle=-18)
    c.circle(w + 6, h + 10, 150, dt_art.RUST)
    c.circle(w + 6, h + 10, 104, dt_art.BG)
    c.circle(w + 6, h + 10, 62, dt_art.CREAM)
    c.circle(w - 44, 40, 15, dt_art.YELLOW)
    c.rect(106, h - 36, 44, 18, dt_art.RED, radius=4)
    return c


def icon_picture():
    """The icon's close-up of the same motif, filling the circle: the rust ring round a dark centre (where the
    white arrow sits), the teal band across its lower half, the yellow dot at the top left."""
    n = ICON_PICTURE
    c = Canvas(n, n, dt_art.RUST)
    c.rect(-30, 120, 360, 70, dt_art.TEAL, angle=-35)
    c.circle(n / 2, n / 2, 84, dt_art.BG)
    c.ring(n / 2, n / 2, 84, 6, dt_art.CREAM)
    c.circle(52, 52, 13, dt_art.YELLOW)
    return c


def to_image(c):
    return Image.frombytes("RGBA", (c.w, c.h), c.rgba_bytes())


# ---- the name

def mask_image(m):
    return Image.frombytes("L", (m.w, m.h), bytes(m.cov))


def name_mask(target_w):
    """The name in Titillium Web Bold at the largest size whose ink is at most target_w wide (2x pixels),
    cropped to its ink (so it centres on the letters, not on the line's ascent and descent)."""
    specs = [(NAME, "Bold", s) for s in NAME_SIZES]
    masks = text_masks(specs)
    best = None
    for spec in specs:
        img = mask_image(masks[spec])
        ink = img.crop(img.getbbox())
        if ink.width <= target_w:
            best = (spec[2], ink)
    if best is None:
        sys.exit("make_tile.py: the name does not fit even at size %d" % NAME_SIZES[0])
    return best


def draw_name(tile, ink):
    """The name centred on the tile (2x image), white over a soft black glow."""
    x, y = (tile.width - ink.width) // 2, (tile.height - ink.height) // 2
    pad = GLOW_RADIUS * S * 3
    halo = Image.new("L", (ink.width + 2 * pad, ink.height + 2 * pad), 0)
    halo.paste(ink.filter(ImageFilter.MaxFilter(3)), (pad, pad))
    halo = halo.filter(ImageFilter.GaussianBlur(GLOW_RADIUS * S)).point(lambda v: int(v * GLOW_ALPHA))
    black = Image.new("RGBA", halo.size, (0, 0, 0, 0))
    black.putalpha(halo)
    tile.alpha_composite(black, (x - pad, y - pad))
    white = Image.new("RGBA", ink.size, (255, 255, 255, 0))
    white.putalpha(ink)
    tile.alpha_composite(white, (x, y))
    return x, y


def round_corners(img, radius):
    w, h = img.size
    big = Image.new("L", (w * 4, h * 4), 0)
    ImageDraw.Draw(big).rounded_rectangle((0, 0, w * 4 - 1, h * 4 - 1), radius=radius * 4, fill=255)
    out = img.copy()
    out.putalpha(ImageChops.multiply(out.getchannel("A"), big.resize((w, h), Image.LANCZOS)))
    return out


def make_tile():
    tile = to_image(tile_picture())
    size, ink = name_mask(int(NAME_WIDTH * TILE_W * S))
    draw_name(tile, ink)
    tile = round_corners(tile.resize((TILE_W, TILE_H), Image.LANCZOS), CORNER)
    print("name: Titillium Web Bold %d, ink %d x %d px = %.0f %% of the tile's width, %.0f %% of its height"
          % (size // S, ink.width // S, ink.height // S, 100.0 * ink.width / (TILE_W * S), 100.0 * ink.height / (TILE_H * S)))
    return tile


def make_icon(path):
    icon, info = skin_art.track_edit_icon(to_image(icon_picture()), path)
    print("icon: arrow glow %s, rim chroma %.0f, rim contrast %.2f (%s)"
          % ("on" if info["glow"] else "off", info["edge_chroma"], info["edge_contrast"],
             "stands out from the Main mode grey" if info["edge_ok"] else "WARNING: too grey round its edge"))
    return icon


# ---- preview: the tile in a mock Sounds mode grid (layout as the SDK's make_tile.py), the icon on the grey

NEIGHBOURS = ["Mellow Keys", "Bass Unit", "Pad Lab", "Drum Kit", "Choir", "Pluck Box", "Organ",
              "Brass Section", "Lead", "Strings", "FM Bells", "Sub Bass", "Arp Machine", "Tape Flute", "Grand"]
GRID_GAP_X, GRID_GAP_Y, GRID_MARGIN = 14, 29, 22
BUTTON_W, BUTTON_H = 194, 70       # the TRACK EDIT button the icon is centred in, unscaled


def grey_tile(name, font):
    cell = Image.new("RGBA", (TILE_W, TILE_H), (0, 0, 0, 0))
    d = ImageDraw.Draw(cell)
    d.rounded_rectangle((0, 0, TILE_W - 1, TILE_H - 1), radius=CORNER, fill=(255, 255, 255, 26))
    d.text((TILE_W / 2, TILE_H / 2), name, font=font, fill=(255, 255, 255, 255), anchor="mm")
    return cell


def write_preview(tile, icon, path, slot=5):
    grid_w = GRID_MARGIN * 2 + 4 * TILE_W + 3 * GRID_GAP_X
    grid_h = GRID_MARGIN * 2 + 4 * TILE_H + 3 * GRID_GAP_Y
    sheet = Image.new("RGBA", (grid_w, grid_h + BUTTON_H + 2 * GRID_MARGIN))
    top, bottom = (76, 18, 62), (23, 0, 13)    # the Sounds mode page's dark purple
    for y in range(grid_h):
        t = y / (grid_h - 1)
        ImageDraw.Draw(sheet).line([(0, y), (grid_w, y)], fill=tuple(int(a + (b - a) * t) for a, b in zip(top, bottom)) + (255,))
    font = ImageFont.truetype(os.path.join(ROOT, "tools", "fonts", "TitilliumWeb-Regular.ttf"), 30)
    names = iter(NEIGHBOURS)
    for i in range(16):
        x = GRID_MARGIN + (i % 4) * (TILE_W + GRID_GAP_X)
        y = GRID_MARGIN + (i // 4) * (TILE_H + GRID_GAP_Y)
        sheet.alpha_composite(tile if i == slot else grey_tile(next(names), font), (x, y))
    # Below the grid: the Main mode panel's grey with the TRACK EDIT button and the icon in it.
    ImageDraw.Draw(sheet).rectangle((0, grid_h, grid_w, sheet.height), fill=(30, 30, 30, 255))
    bx, by = GRID_MARGIN, grid_h + GRID_MARGIN
    ImageDraw.Draw(sheet).rounded_rectangle((bx, by, bx + BUTTON_W - 1, by + BUTTON_H - 1), radius=6,
                                            fill=skin_art.MAIN_MODE_GREY + (255,))
    sheet.alpha_composite(icon, (bx + (BUTTON_W - icon.width) // 2, by + (BUTTON_H - icon.height) // 2))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    sheet.convert("RGB").save(path)


def main():
    ap = argparse.ArgumentParser(description="Write DT Track's Sounds mode tile and Track Edit icon.")
    ap.add_argument("--preview", action="store_true", help="also write %s" % os.path.relpath(PREVIEW, ROOT))
    args = ap.parse_args()
    os.makedirs(OUT_DIR, exist_ok=True)
    tile = make_tile()
    tile_path = os.path.join(OUT_DIR, "soundsmode.png")
    tile.save(tile_path, optimize=True)
    icon_path = os.path.join(OUT_DIR, "trackedit.png")
    icon = make_icon(icon_path)
    for p in (tile_path, icon_path):
        print("wrote %s (%.0f KB)" % (os.path.relpath(p, ROOT), os.path.getsize(p) / 1024.0))
    if args.preview:
        write_preview(tile, icon, PREVIEW)
        print("wrote %s" % os.path.relpath(PREVIEW, ROOT))


if __name__ == "__main__":
    main()
