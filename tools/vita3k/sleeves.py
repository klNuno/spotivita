"""Record sleeves and portraits for the made-up library of showcase.py.

Everything is drawn from shapes here, so the pictures of the project page show
no real artist. Run it alone to see them all: sleeves.py OUT.png
"""
import math
import random
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageOps

BIG = 1280   # drawn twice as large as the 640 px file, then reduced


def blend(a, b, t):
    return tuple(round(x + (y - x) * t) for x, y in zip(a, b))


def ramp(top, bottom, angle=0):
    """A gradient, turned by an angle in degrees."""
    mask = Image.linear_gradient("L").resize((BIG * 2, BIG * 2))
    mask = mask.rotate(angle).crop((BIG // 2, BIG // 2, BIG * 3 // 2, BIG * 3 // 2))
    return ImageOps.colorize(ImageOps.autocontrast(mask), top, bottom)


def grain(image, amount=14):
    noise = Image.effect_noise(image.size, amount).convert("RGB")
    return ImageChops.overlay(image, Image.blend(Image.new("RGB", image.size, (128, 128, 128)), noise, 0.55))


def disc(draw, x, y, r, fill, **more):
    draw.ellipse((x - r, y - r, x + r, y + r), fill, **more)


def low_sun():
    image = ramp((255, 94, 87), (255, 196, 113))
    draw = ImageDraw.Draw(image)
    disc(draw, BIG / 2, BIG * 0.46, BIG * 0.27, (255, 241, 208))
    for i in range(7):   # the sun sinks behind bands of water
        y = BIG * (0.47 + i * 0.045)
        draw.rectangle((0, y, BIG, y + BIG * (0.006 + i * 0.005)), blend((255, 145, 98), (255, 190, 112), i / 7))
    draw.rectangle((0, BIG * 0.76, BIG, BIG), (46, 25, 74))
    for i in range(9):
        w = BIG * (0.30 - i * 0.028)
        y = BIG * (0.785 + i * 0.022)
        draw.rounded_rectangle((BIG / 2 - w, y, BIG / 2 + w, y + BIG * 0.007), 5, blend((255, 170, 110), (46, 25, 74), i / 10))
    return image


def pulse():
    """A sound wave of rounded bars, mirrored around the middle."""
    image = ramp((18, 20, 48), (10, 10, 24))
    draw = ImageDraw.Draw(image)
    bars = 21
    for i in range(bars):
        x = BIG * (0.14 + 0.72 * i / (bars - 1))
        t = abs(i - bars // 2) / (bars // 2)
        h = BIG * (0.05 + 0.30 * (1 - t) ** 1.3 * (0.55 + 0.45 * math.cos(i * 1.7)))
        draw.rounded_rectangle((x - 15, BIG / 2 - h, x + 15, BIG / 2 + h), 15,
                               blend((255, 92, 138), (96, 214, 255), i / (bars - 1)))
    return image


def quarters():
    paper, inks = (244, 236, 219), [(231, 76, 60), (31, 78, 121), (242, 178, 51), (24, 24, 27)]
    image = Image.new("RGB", (BIG, BIG), paper)
    draw = ImageDraw.Draw(image)
    rng = random.Random(11)
    cell = BIG // 4
    for gx in range(4):
        for gy in range(4):
            x, y, ink = gx * cell, gy * cell, inks[rng.randrange(4)]
            turn = rng.randrange(4)
            if rng.random() < 0.22:
                disc(draw, x + cell / 2, y + cell / 2, cell * 0.34, ink)
                continue
            cx, cy = x + cell * (turn in (1, 2)), y + cell * (turn in (2, 3))
            draw.pieslice((cx - cell, cy - cell, cx + cell, cy + cell), turn * 90, turn * 90 + 90, ink)
            draw.pieslice((cx - cell / 2, cy - cell / 2, cx + cell / 2, cy + cell / 2), turn * 90, turn * 90 + 90, paper)
    return image


def haze(*blobs, base=(20, 10, 40)):
    image = Image.new("RGB", (BIG, BIG), base)
    for x, y, r, color in blobs:
        glow = Image.new("L", (BIG, BIG), 0)
        disc(ImageDraw.Draw(glow), BIG * x, BIG * y, BIG * r, 255)
        image.paste(color, mask=glow.filter(ImageFilter.GaussianBlur(BIG * 0.11)))
    return image


def aurora():
    return grain(haze((0.2, 0.25, 0.32, (255, 79, 139)), (0.85, 0.3, 0.3, (112, 72, 255)),
                      (0.55, 0.8, 0.34, (255, 167, 81)), (0.12, 0.9, 0.2, (61, 220, 255))), 22)


def orbit():
    image = ramp((22, 24, 52), (52, 27, 92))
    draw = ImageDraw.Draw(image)
    rng = random.Random(3)
    for _ in range(130):
        disc(draw, rng.uniform(0, BIG), rng.uniform(0, BIG), rng.uniform(1, 4), (196, 200, 240))
    for i, r in enumerate((0.19, 0.27, 0.35, 0.43)):
        box = (BIG * (0.5 - r), BIG * (0.5 - r), BIG * (0.5 + r), BIG * (0.5 + r))
        draw.ellipse(box, outline=(150, 140, 220), width=4)
        a = (0.6, 2.4, 4.1, 5.5)[i]
        disc(draw, BIG * (0.5 + r * math.cos(a)), BIG * (0.5 + r * math.sin(a)), BIG * (0.022 + 0.009 * i),
             ((255, 205, 112), (255, 118, 117), (116, 235, 213), (162, 155, 254))[i])
    disc(draw, BIG / 2, BIG / 2, BIG * 0.11, (255, 236, 179))
    return image


def windows():
    image = ramp((16, 24, 48), (64, 46, 104))
    draw = ImageDraw.Draw(image)
    rng = random.Random(8)
    disc(draw, BIG * 0.74, BIG * 0.2, BIG * 0.075, (250, 240, 214))
    x = 0
    while x < BIG:
        w, top = rng.choice((150, 190, 230)), rng.uniform(0.3, 0.62) * BIG
        draw.rectangle((x, top, x + w - 10, BIG), (12, 14, 30))
        for wy in range(int(top) + 36, BIG, 62):
            for wx in range(int(x) + 24, int(x) + w - 44, 44):
                if rng.random() < 0.42:
                    draw.rectangle((wx, wy, wx + 22, wy + 32), rng.choice(((255, 209, 102), (255, 170, 92), (255, 232, 178))))
        x += w
    return image


def petals():
    image = Image.new("RGB", (BIG, BIG), (253, 232, 226))
    for ring, (n, size, color) in enumerate(((14, 0.40, (244, 114, 118)), (11, 0.29, (250, 164, 122)), (8, 0.18, (255, 214, 140)))):
        for i in range(n):
            leaf = Image.new("L", (BIG, BIG), 0)
            ImageDraw.Draw(leaf).ellipse((BIG * 0.5, BIG * (0.5 - size * 0.17), BIG * (0.5 + size), BIG * (0.5 + size * 0.17)), 255)
            leaf = leaf.rotate(360 / n * i + ring * 11, Image.BICUBIC)
            image.paste(blend(color, (120, 30, 80), 0.10 * (i % 2)), mask=leaf)
    disc(ImageDraw.Draw(image), BIG / 2, BIG / 2, BIG * 0.06, (108, 38, 82))
    return image


def paper_sea():
    image = ramp((190, 233, 232), (120, 200, 214))
    disc(ImageDraw.Draw(image), BIG * 0.68, BIG * 0.25, BIG * 0.10, (255, 250, 232))
    tones = ((92, 180, 200), (52, 143, 176), (28, 103, 143), (15, 66, 106), (9, 38, 70))
    for i, tone in enumerate(tones):
        wave = [(x, BIG * (0.42 + i * 0.12 + 0.045 * math.sin(x / BIG * (5.5 + i) + i * 1.9))) for x in range(0, BIG + 8, 8)]
        shade = Image.new("L", (BIG, BIG), 0)
        ImageDraw.Draw(shade).polygon([(x, y - 14) for x, y in wave] + [(BIG, BIG), (0, BIG)], 90)
        image.paste((10, 34, 60), mask=shade.filter(ImageFilter.GaussianBlur(16)))
        ImageDraw.Draw(image).polygon([*wave, (BIG, BIG), (0, BIG)], tone)
    return image


def halftone():
    image = Image.new("RGB", (BIG, BIG), (255, 214, 10))
    draw = ImageDraw.Draw(image)
    step = BIG / 26
    for i in range(27):
        for j in range(27):
            x, y = i * step + (j % 2) * step / 2, j * step
            d = math.hypot(x - BIG * 0.42, y - BIG * 0.44) / BIG
            r = step * 0.62 * max(0.0, 1 - d * 1.75)
            if r > 1:
                disc(draw, x, y, r, (214, 40, 57))
    return image


def tunnel():
    image = Image.new("RGB", (BIG, BIG), (10, 10, 12))
    draw = ImageDraw.Draw(image)
    for i in range(15):
        r = BIG * (0.70 - i * 0.047)
        cx, cy = BIG * (0.5 + 0.011 * i), BIG * (0.5 - 0.008 * i)
        disc(draw, cx, cy, r, blend((29, 185, 164), (240, 246, 160), i / 14) if i % 2 else (10, 10, 12))
    return image


def dunes():
    image = ramp((255, 226, 190), (244, 162, 120))
    draw = ImageDraw.Draw(image)
    disc(draw, BIG * 0.3, BIG * 0.27, BIG * 0.09, (255, 252, 240))
    for i, tone in enumerate(((226, 125, 96), (196, 88, 80), (150, 58, 70), (92, 34, 58))):
        crest = [(x, BIG * (0.50 + i * 0.12 - 0.09 * math.sin(x / BIG * math.pi * (1.1 + 0.25 * i) + i * 2.1))) for x in range(0, BIG + 8, 8)]
        draw.polygon([*crest, (BIG, BIG), (0, BIG)], tone)
    return image


def stripes():
    image = Image.new("RGB", (BIG, BIG), (247, 243, 233))
    draw = ImageDraw.Draw(image)
    for i, color in enumerate(((38, 70, 83), (42, 157, 143), (233, 196, 106), (244, 162, 97), (231, 111, 81))):
        r = BIG * (0.86 - i * 0.13)
        disc(draw, BIG * 0.08, BIG * 1.0, r, color)
        disc(draw, BIG * 0.08, BIG * 1.0, r - BIG * 0.075, (247, 243, 233))
    return image


def portrait(back, skin, hair, shirt, style):
    """A flat drawn head and shoulders, for the round pictures of artists."""
    image = Image.new("RGB", (BIG, BIG), back)
    draw = ImageDraw.Draw(image)
    disc(draw, BIG / 2, BIG * 0.5, BIG * 0.40, blend(back, (255, 255, 255), 0.22))
    c, y = BIG / 2, BIG * 0.42
    if style in ("long", "bob"):   # the hair behind the neck
        end = 0.84 if style == "long" else 0.62
        draw.rounded_rectangle((c - BIG * 0.205, y - BIG * 0.12, c + BIG * 0.205, BIG * end), 150, hair)
    if style == "curls":
        for i in range(12):
            a = math.pi * (0.92 + i * 0.106)
            disc(draw, c + BIG * 0.175 * math.cos(a), y - BIG * 0.03 + BIG * 0.175 * math.sin(a), BIG * 0.085, hair)
    draw.ellipse((BIG * 0.17, BIG * 0.69, BIG * 0.83, BIG * 1.35), shirt)
    draw.rounded_rectangle((c - BIG * 0.065, y + BIG * 0.08, c + BIG * 0.065, BIG * 0.76), 80, blend(skin, (60, 20, 30), 0.22))
    draw.rounded_rectangle((c - BIG * 0.145, y - BIG * 0.17, c + BIG * 0.145, y + BIG * 0.19), 180, skin)
    top = (c - BIG * 0.165, y - BIG * 0.225, c + BIG * 0.165, y + BIG * 0.12)
    if style == "crop":
        draw.pieslice(top, 180, 360, hair)
        draw.rectangle((c - BIG * 0.165, y - BIG * 0.06, c - BIG * 0.135, y + BIG * 0.03), hair)
        draw.rectangle((c + BIG * 0.135, y - BIG * 0.06, c + BIG * 0.165, y + BIG * 0.03), hair)
    elif style in ("long", "bob"):
        draw.chord(top, 172, 318, hair)
        draw.chord(top, 262, 368, hair)
    elif style == "cap":
        draw.pieslice(top, 180, 360, hair)
        draw.rounded_rectangle((c - BIG * 0.02, y - BIG * 0.075, c + BIG * 0.25, y - BIG * 0.035), 20, blend(hair, (0, 0, 0), 0.3))
    if style in ("crop", "bob"):   # headphones
        draw.arc((c - BIG * 0.20, y - BIG * 0.27, c + BIG * 0.20, y + BIG * 0.15), 180, 360, (28, 28, 34), 30)
        for side in (-1, 1):
            x = c + side * BIG * 0.175
            draw.rounded_rectangle((x - 42, y - BIG * 0.055, x + 42, y + BIG * 0.075), 36, (28, 28, 34))
    if style in ("curls", "cap"):   # round dark glasses
        for side in (-1, 1):
            disc(draw, c + side * BIG * 0.068, y + BIG * 0.015, BIG * 0.052, (28, 28, 34))
        draw.line((c - 40, y + BIG * 0.01, c + 40, y + BIG * 0.01), (28, 28, 34), 14)
    return image


SLEEVES = [low_sun, pulse, aurora, quarters, orbit, paper_sea, windows, petals, halftone, dunes, tunnel, stripes]
PORTRAITS = [((36, 74, 110), (214, 158, 122), (30, 22, 34), (242, 178, 51), "bob"),
             ((229, 102, 78), (122, 76, 54), (28, 20, 24), (250, 236, 214), "curls"),
             ((52, 143, 116), (246, 206, 176), (184, 84, 46), (24, 44, 58), "long"),
             ((104, 84, 190), (240, 196, 164), (32, 28, 46), (255, 138, 120), "crop"),
             ((240, 184, 72), (168, 110, 78), (178, 48, 58), (40, 52, 92), "cap")]


def sleeve(i, side):
    return SLEEVES[i]().resize((side, side), Image.LANCZOS)


def face(i, side):
    return portrait(*PORTRAITS[i]).resize((side, side), Image.LANCZOS)


if __name__ == "__main__":
    pictures = [sleeve(i, 300) for i in range(len(SLEEVES))] + [face(i, 300) for i in range(len(PORTRAITS))]
    sheet = Image.new("RGB", (6 * 310, 3 * 310))
    for n, picture in enumerate(pictures):
        sheet.paste(picture, (n % 6 * 310, n // 6 * 310))
    sheet.save(sys.argv[1])
