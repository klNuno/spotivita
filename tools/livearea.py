"""Draws the page the console shows before the app starts.

    livearea.py    common_data/sce_sys/livearea/contents/{bg0,startup}.png

The console only installs pictures of these exact sizes with a palette of at
most 256 colours.
"""
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

DATA = Path(__file__).parents[1] / "common_data"
OUT = DATA / "sce_sys/livearea/contents"
GREEN = (30, 215, 96)
FINE = 3   # drawn larger, then reduced


def font(weight, size):
    return ImageFont.truetype(str(DATA / f"PlusJakartaSans-{weight}.ttf"), size * FINE)


def record(draw, x, y, r):
    """A record with its grooves, a lighter band every few songs."""
    def ring(radius, **kw):
        draw.ellipse([(c + s * radius) * FINE for s in (-1, 1) for c in (x, y)], **kw)
    ring(r, fill=(18, 18, 18), outline=(52, 52, 52), width=2 * FINE)
    for step in range(12, int(r * 0.62), 7):
        light = 58 if step % 49 == 5 else 30
        ring(r - step, outline=(light, light, light), width=FINE)
    ring(r * 0.35, fill=GREEN)
    ring(r * 0.30, outline=(24, 172, 77), width=FINE)
    ring(r * 0.045, fill=(0, 0, 0))


def save(picture, size, name):
    small = picture.resize(size, Image.LANCZOS)
    small.quantize(256, dither=Image.Dither.NONE).save(OUT / name, optimize=True)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    page = Image.new("RGB", (840 * FINE, 500 * FINE), (0, 0, 0))
    draw = ImageDraw.Draw(page)
    record(draw, 690, 400, 330)
    draw.text((48 * FINE, 40 * FINE), "Spotivita", (255, 255, 255), font("Bold", 58))
    draw.text((51 * FINE, 116 * FINE), "Your Spotify library, on the Vita", (179, 179, 179), font("Medium", 25))
    save(page, (840, 500), "bg0.png")

    gate = Image.new("RGB", (280 * FINE, 158 * FINE), (24, 24, 24))
    draw = ImageDraw.Draw(gate)
    x, y, r = 140, 66, 40
    draw.ellipse([(x - r) * FINE, (y - r) * FINE, (x + r) * FINE, (y + r) * FINE], GREEN)
    draw.polygon([((x + dx) * FINE, (y + dy) * FINE) for dx, dy in ((-11, -18), (-11, 18), (19, 0))], (0, 0, 0))
    save(gate, (280, 158), "startup.png")


if __name__ == "__main__":
    main()
