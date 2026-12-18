#!/usr/bin/env python3
"""Draw button.png, the 70x70 mode-menu tile of the DT Track Diagnostics launcher.

    python3 plugins/DTTrack/companion/launcher/make_button.py

A dark rounded square on a transparent background, with "DT" over a pulse line
and a small "DIAG". Drawn at 4x and scaled down for smooth edges. Needs Pillow.
"""
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

SIZE = 70
SCALE = 4
OUT = Path(__file__).resolve().parent / "DT Track Diagnostics" / "button.png"

BOX = (28, 31, 36, 255)
EDGE = (70, 76, 86, 255)
TEXT = (236, 238, 240, 255)
ACCENT = (64, 214, 200, 255)  # turquoise, as on DT Track's skin

FONTS = [
    ("/System/Library/Fonts/HelveticaNeue.ttc", 1),  # Helvetica Neue Bold
    ("/System/Library/Fonts/Helvetica.ttc", 1),
    ("/Library/Fonts/Arial Bold.ttf", 0),
    ("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", 0),
]


def font(px):
    for path, index in FONTS:
        try:
            return ImageFont.truetype(path, px, index=index)
        except OSError:
            continue
    return ImageFont.load_default(px)


def centred_text(draw, text, f, cy, fill, spacing=0):
    """Draw text centred horizontally, its ink centred vertically on cy."""
    s = SIZE * SCALE
    if spacing:
        widths = [draw.textlength(c, font=f) for c in text]
        total = sum(widths) + spacing * (len(text) - 1)
        x = (s - total) / 2
        for c, w in zip(text, widths):
            draw.text((x, cy), c, font=f, fill=fill, anchor="lm")
            x += w + spacing
    else:
        draw.text((s / 2, cy), text, font=f, fill=fill, anchor="mm")


def main():
    s = SIZE * SCALE
    img = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)

    m = 3 * SCALE
    d.rounded_rectangle((m, m, s - m, s - m), radius=12 * SCALE, fill=BOX,
                        outline=EDGE, width=SCALE)

    centred_text(d, "DT", font(25 * SCALE), 24 * SCALE, TEXT)

    # Pulse line: flat, a beat, flat.
    y = 42 * SCALE
    pts = [(14, 0), (27, 0), (31, -6), (36, 7), (40, -3), (43, 0), (56, 0)]
    d.line([(x * SCALE, y + dy * SCALE) for x, dy in pts], fill=ACCENT,
           width=int(2.2 * SCALE), joint="curve")

    centred_text(d, "DIAG", font(10 * SCALE), 54 * SCALE, ACCENT, spacing=SCALE)

    img = img.resize((SIZE, SIZE), Image.LANCZOS)
    img.save(OUT, optimize=True)
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
