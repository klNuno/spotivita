"""Draws the logo, and the page the console shows before the app starts.

    livearea.py    common_data/sce_sys/icon0.png
                   common_data/sce_sys/livearea/contents/{bg0,startup}.png
                   common_data/icon_alpha.png, the logo on the sign-in screen

The console only installs pictures of these exact sizes with a palette of at
most 256 colours.
"""
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

DATA = Path(__file__).parents[1] / "common_data"
SYSTEM = DATA / "sce_sys"
OUT = SYSTEM / "livearea/contents"
GREEN = (30, 215, 96)
WHITE = (255, 255, 255)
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


def logo(draw, x, y, width, fine=FINE):
    """A black Vita around x, y, with green headphones on its screen."""
    body, screen, keys = (12, 12, 12), (32, 32, 32), (92, 92, 92)
    unit = width / 100 * fine

    def at(*box):
        return [(c * fine + v * unit) for c, v in zip((x, y, x, y), box)]

    def block(*box, r, fill):
        draw.rounded_rectangle(at(*box), r * unit, fill)

    def disc(cx, cy, r, fill):
        draw.ellipse(at(cx - r, cy - r, cx + r, cy + r), fill)

    block(-50, -25, 50, 25, r=22, fill=body)
    block(-30, -19.5, 30, 19.5, r=2.5, fill=screen)
    block(-44.5, -9.6, -34.5, -6.4, r=1, fill=keys)
    block(-41.1, -13, -37.9, -3, r=1, fill=keys)
    for dx, dy in ((0, -4), (4, 0), (0, 4), (-4, 0)):
        disc(39.5 + dx, -8 + dy, 1.9, keys)
    for side in (-1, 1):
        disc(39.5 * side, 6.5, 3.8, keys)
    draw.arc(at(-13, -14.5, 13, 11.5), 180, 360, GREEN, round(3.6 * unit))
    for left in (-14.5, 6.5):
        block(left, 0.5, left + 8, 14.5, r=3, fill=GREEN)
    draw.rectangle(at(-13, -1.7, -9.4, 5), GREEN)
    draw.rectangle(at(9.4, -1.7, 13, 5), GREEN)


def save(picture, size, path):
    small = picture.resize(size, Image.LANCZOS)
    small.quantize(256, dither=Image.Dither.NONE).save(path, optimize=True)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    page = Image.new("RGB", (840 * FINE, 500 * FINE), (0, 0, 0))
    draw = ImageDraw.Draw(page)
    record(draw, 690, 400, 330)
    draw.text((48 * FINE, 40 * FINE), "Spotivita", WHITE, font("Bold", 58))
    draw.text((51 * FINE, 116 * FINE), "Your Spotify library, on the Vita", (179, 179, 179), font("Medium", 25))
    save(page, (840, 500), OUT / "bg0.png")

    # The console writes "Start" under the logo, and cuts the icon to a disc.
    fine = 8
    gate = Image.new("RGB", (280 * fine, 158 * fine), WHITE)
    logo(ImageDraw.Draw(gate), 140, 64, 160, fine)
    save(gate, (280, 158), OUT / "startup.png")

    icon = Image.new("RGB", (128 * fine, 128 * fine), WHITE)
    logo(ImageDraw.Draw(icon), 64, 64, 110, fine)
    save(icon, (128, 128), SYSTEM / "icon0.png")

    disc = Image.new("RGBA", (200 * fine, 200 * fine), (*WHITE, 0))
    draw = ImageDraw.Draw(disc)
    draw.ellipse((0, 0, 200 * fine - 1, 200 * fine - 1), WHITE)
    logo(draw, 100, 100, 172, fine)
    disc.resize((200, 200), Image.LANCZOS).save(DATA / "icon_alpha.png", optimize=True)


if __name__ == "__main__":
    main()
