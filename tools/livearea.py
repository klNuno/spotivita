"""Puts logo.svg in its places, and draws the page before the app starts.

    uv run --with pillow --with resvg-py tools/livearea.py

    common_data/sce_sys/icon0.png
    common_data/sce_sys/livearea/contents/{bg0,startup}.png
    common_data/logo-{oled,light,aero}.png, on the sign-in screen, at its size there
    docs/logo-{dark,light}.svg, on the page of the repository

The console only installs pictures of these exact sizes with a palette of at
most 256 colours.
"""
import io
from pathlib import Path

import resvg_py
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).parents[1]
DATA = ROOT / "common_data"
SYSTEM = DATA / "sce_sys"
OUT = SYSTEM / "livearea/contents"
GREEN = (30, 215, 96)
WHITE, BLACK = "#fff", "#0d0d0d"
CARD = (24, 24, 24)   # white on dark: the console has no light mode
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


def drawing(colour):
    return (ROOT / "tools/logo.svg").read_text().replace('color="#fff"', f'color="{colour}"')


def logo(colour, width):
    """The logo without a ground, at the size it is shown."""
    return Image.open(io.BytesIO(bytes(resvg_py.svg_to_bytes(svg_string=drawing(colour), width=width))))


def card(size, width, middle):
    """The logo on the dark card of the console."""
    picture, mark = Image.new("RGBA", size, CARD), logo(WHITE, width)
    picture.alpha_composite(mark, ((size[0] - mark.width) // 2, middle - mark.height // 2))
    return picture.convert("RGB")


def save(picture, path):
    picture.quantize(256, dither=Image.Dither.NONE).save(path, optimize=True)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    page = Image.new("RGB", (840 * FINE, 500 * FINE), (0, 0, 0))
    draw = ImageDraw.Draw(page)
    record(draw, 690, 400, 330)
    draw.text((48 * FINE, 40 * FINE), "Spotivita", WHITE, font("Bold", 58))
    draw.text((51 * FINE, 116 * FINE), "Your Spotify library, on the Vita", (179, 179, 179), font("Medium", 25))
    save(page.resize((840, 500), Image.LANCZOS), OUT / "bg0.png")

    # The console writes "Start" under the logo, and cuts the icon to a disc.
    save(card((280, 158), 156, 60), OUT / "startup.png")
    save(card((128, 128), 114, 64), SYSTEM / "icon0.png")
    for look, colour, width in ("oled", WHITE, 115), ("light", BLACK, 115), ("aero", WHITE, 82):
        logo(colour, width).save(DATA / f"logo-{look}.png", optimize=True)
    for mode, colour in ("dark", WHITE), ("light", BLACK):
        (ROOT / f"docs/logo-{mode}.svg").write_text(drawing(colour))


if __name__ == "__main__":
    main()
