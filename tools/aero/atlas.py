"""Makes the pictures of the Aero theme.

    atlas.py sprites BLACK.png WHITE.png   common_data/aero.png, from two
                                           captures of atlas.html
    atlas.py sky                           common_data/sky.jpg
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image

DATA = Path(__file__).parents[2] / "common_data"


def sprites(black, white):
    """A pixel seen on black and on white gives its colour and its opacity."""
    on_black, on_white = (np.asarray(Image.open(p).convert("RGB")).astype(float) for p in (black, white))
    alpha = np.clip(1 - (on_white - on_black).mean(2) / 255, 0, 1)
    colour = on_black / np.maximum(alpha, 1 / 255)[..., None]
    # A see-through pixel lends its colour to its neighbours when the sprite is
    # drawn smaller: give it theirs.
    known = alpha > 0.02
    for _ in range(4):
        total, count = np.zeros_like(colour), np.zeros(alpha.shape)
        for shift in ((0, 1), (0, -1), (1, 0), (-1, 0)):
            near = np.roll(known, shift, (0, 1))
            total += np.roll(colour, shift, (0, 1)) * near[..., None]
            count += near
        fill = ~known & (count > 0)
        colour[fill] = total[fill] / count[fill][:, None]
        known |= fill
    colour[~known] = 0
    out = np.dstack([colour, alpha * 255]).clip(0, 255).round().astype(np.uint8)
    Image.fromarray(out).save(DATA / "aero.png", optimize=True)


def sky():
    """Daylight over a shiny floor. The noise hides the steps of 8 bit colour."""
    y, x = np.mgrid[0:544, 0:960].astype(float)
    stops = [(0, (169, 214, 238)), (240, (214, 237, 248)), (312, (246, 251, 253)), (324, (222, 236, 244)),
             (440, (196, 219, 231)), (544, (186, 211, 225))]
    picture = np.dstack([np.interp(y, [s[0] for s in stops], [s[1][c] for s in stops]) for c in range(3)])

    def light(cx, cy, rx, ry, colour, strength):
        fall = np.clip(1 - np.hypot((x - cx) / rx, (y - cy) / ry), 0, 1)
        amount = (strength * fall * fall * (3 - 2 * fall))[..., None]
        picture[:] = picture * (1 - amount) + np.array(colour, float) * amount

    light(880, 0, 760, 300, (112, 194, 236), 0.95)
    light(0, 20, 480, 230, (140, 212, 188), 0.85)
    light(190, 330, 560, 230, (255, 255, 255), 0.95)
    across = x * 0.92 + y * 0.38
    for at, width, strength in ((245, 80, 0.42), (470, 60, 0.30), (560, 26, 0.18)):
        ray = np.clip(1 - np.abs(across - at) / width, 0, 1) * strength * np.clip(1 - y / 360, 0, 1)
        picture = picture + (255 - picture) * ray[..., None]
    picture += np.random.default_rng(7).uniform(-0.8, 0.8, picture.shape[:2])[..., None]
    Image.fromarray(picture.clip(0, 255).round().astype(np.uint8)).save(DATA / "sky.jpg", quality=93, subsampling=0)


if __name__ == "__main__":
    sprites(*sys.argv[2:4]) if sys.argv[1] == "sprites" else sky()
