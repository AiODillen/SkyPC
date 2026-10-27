#!/usr/bin/env python3
"""Draws the start screen's background: our own art (no game assets), a sunrise sky with soft clouds, stars and a floating
island. Writes game/ui/res/prelaunch-bg.png (1920x1080; the screen shows it 'cover', anchored left, under a dark gradient
on the menu side). Needs Pillow: python tools/gen_start_art.py"""
import math
import os
import random

from PIL import Image, ImageChops, ImageDraw, ImageFilter

W, H = 1920, 1080
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'game', 'ui', 'res', 'prelaunch-bg.png')
STOPS = [(0.0, (10, 24, 60)), (0.45, (38, 84, 150)), (0.72, (120, 150, 200)), (0.88, (255, 190, 120)), (1.0, (255, 226, 150))]


def lerp(a, b, t):
    return tuple(a[i] + (b[i] - a[i]) * t for i in range(3))


def sky():
    img = Image.new('RGB', (W, H))
    px = img.load()
    for y in range(H):
        t = y / (H - 1)
        for k in range(len(STOPS) - 1):
            if STOPS[k][0] <= t <= STOPS[k + 1][0]:
                u = (t - STOPS[k][0]) / (STOPS[k + 1][0] - STOPS[k][0])
                c = tuple(int(v) for v in lerp(STOPS[k][1], STOPS[k + 1][1], u))
                break
        for x in range(W):
            px[x, y] = c
    return img


def glow(img, cx, cy, radius, colour, strength):
    layer = Image.new('L', (W, H), 0)
    ImageDraw.Draw(layer).ellipse([cx - radius, cy - radius, cx + radius, cy + radius], fill=int(255 * strength))
    layer = layer.filter(ImageFilter.GaussianBlur(radius / 2.2))
    return Image.composite(Image.new('RGB', (W, H), colour), img, layer)


def clouds(img, rng, count, y0, y1, alpha, scale):
    layer = Image.new('L', (W, H), 0)
    d = ImageDraw.Draw(layer)
    for _ in range(count):
        cx, cy = rng.randint(0, W), rng.randint(y0, y1)
        for _ in range(rng.randint(5, 9)):
            rx, ry = rng.randint(70, 170) * scale, rng.randint(22, 50) * scale
            ox, oy = rng.randint(-150, 150) * scale, rng.randint(-18, 18) * scale
            d.ellipse([cx + ox - rx, cy + oy - ry, cx + ox + rx, cy + oy + ry], fill=255)
    layer = layer.filter(ImageFilter.GaussianBlur(14 * scale)).point(lambda v: int(v * alpha))
    return Image.composite(Image.new('RGB', (W, H), (255, 244, 230)), img, layer)


def island(img, cx, cy, size):
    layer = Image.new('L', (W, H), 0)
    d = ImageDraw.Draw(layer)
    top = [(cx - size, cy)]
    for i in range(1, 12):
        top.append((cx - size + 2 * size * i / 12, cy - size * 0.10 * math.sin(math.pi * i / 12) - (i % 2) * size * 0.015))
    top.append((cx + size, cy))
    under = [(cx + size, cy)]
    for i in range(1, 9):
        t = i / 9
        under.append((cx + size * (1 - t) * (1 if i % 2 else 0.9), cy + size * 0.75 * math.sin(t * math.pi / 2) ** 0.8))
    under.append((cx, cy + size * 0.85))
    for i in range(8, 0, -1):
        t = i / 9
        under.append((cx - size * (1 - t) * (0.9 if i % 2 else 1), cy + size * 0.75 * math.sin(t * math.pi / 2) ** 0.8))
    d.polygon(top + under, fill=255)
    layer = layer.filter(ImageFilter.GaussianBlur(1.2))
    dark = Image.new('RGB', (W, H), (22, 34, 70))
    img = Image.composite(dark, img, layer)
    # grass on the top surface, warm rock below it
    band = Image.new('L', (W, H), 0)
    ImageDraw.Draw(band).rectangle([0, 0, W, cy + size * 0.045], fill=255)
    grass = ImageChops.multiply(layer, band)
    img = Image.composite(Image.new('RGB', (W, H), (96, 168, 98)), img, grass)
    rock = ImageChops.subtract(layer, band)
    lit = Image.new('L', (W, H), 0)
    ImageDraw.Draw(lit).polygon([(cx - size, cy), (cx - size * 0.1, cy), (cx - size * 0.35, cy + size)], fill=110)
    img = Image.composite(Image.new('RGB', (W, H), (176, 128, 96)), img, ImageChops.multiply(rock, lit.filter(ImageFilter.GaussianBlur(8))))
    return img


def main():
    rng = random.Random(7)
    img = sky()
    img = glow(img, 1450, 900, 520, (255, 200, 120), 0.75)
    d = ImageDraw.Draw(img)
    for _ in range(170):  # stars, only in the dark top
        x, y = rng.randint(0, W), int(rng.random() ** 2.2 * H * 0.5)
        v = rng.randint(150, 255)
        r = rng.choice([1, 1, 1, 2])
        d.ellipse([x - r, y - r, x + r, y + r], fill=(v, v, min(255, v + 10)))
    img = clouds(img, rng, 7, 520, 760, 0.55, 1.0)
    img = island(img, 1330, 470, 190)
    img = island(img, 1720, 250, 70)
    img = clouds(img, rng, 9, 760, 1040, 0.9, 1.4)
    # the menu side (left) is darkened so the text reads over the bright clouds
    shade = Image.linear_gradient('L').rotate(90).resize((W, H)).transpose(Image.FLIP_LEFT_RIGHT)  # 255 at the left
    shade = shade.point(lambda v: int(max(0, v - 70) * 0.78 if v > 70 else 0))
    img = Image.composite(Image.new('RGB', (W, H), (8, 18, 46)), img, shade)
    img.save(OUT, optimize=True)
    print('wrote', os.path.normpath(OUT), os.path.getsize(OUT), 'bytes')


if __name__ == '__main__':
    main()
