#!/usr/bin/env python3
"""Makes the example effects' textures (examples/textures/*.png). Each is white with its shape in
the alpha, so a particle's color (its color ramp) colors it. Needs Pillow and numpy; only to make
them again, not to build ppedit.

    python3 tools/make_example_textures.py
"""
import math
import os

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

OUT = os.path.join(os.path.dirname(__file__), "..", "examples", "textures")
rng = np.random.default_rng(7)


def noise(size, cells):
    """Smooth value noise in [0, 1]: random cells, bilinearly upscaled."""
    small = rng.random((cells + 1, cells + 1))
    img = Image.fromarray((small * 255).astype(np.uint8)).resize((size, size), Image.BICUBIC)
    return np.asarray(img, dtype=np.float32) / 255


def white(alpha):
    a = (np.clip(alpha, 0, 1) * 255).astype(np.uint8)
    rgb = np.full(a.shape + (3,), 255, np.uint8)
    return Image.fromarray(np.dstack([rgb, a]), "RGBA")


def flame(n=128, columns=4, rows=4):
    """A flipbook: a tongue of flame that flickers and rises, then thins out."""
    sheet = Image.new("RGBA", (n * columns, n * rows))
    y, x = np.mgrid[0:n, 0:n].astype(np.float32) / n
    for f in range(columns * rows):
        t = f / (columns * rows - 1)
        wobble = noise(n, 6) - 0.5
        cx = 0.5 + 0.06 * math.sin(f * 1.7) + 0.08 * wobble
        # a teardrop: wide at the bottom, narrowing to a tip that rises with t
        h = 1 - y  # 0 at the bottom row
        tip = 0.95 - 0.25 * t
        width = 0.45 * (1 - t * 0.4) * np.clip(1 - h / tip, 0, 1) ** 0.6
        body = np.clip(1 - np.abs(x - cx) / np.maximum(width, 1e-3), 0, 1)
        body *= np.clip((h - 0.04) / 0.12, 0, 1)  # soft base
        tongues = np.clip(noise(n, 10) * 1.4 - 0.2 - h * 0.5, 0, 1)
        a = np.clip(body ** 1.1 * (0.7 + 0.5 * tongues) * (1 - t * 0.5) * 1.3, 0, 1)
        sheet.paste(white(a), ((f % columns) * n, (f // columns) * n))
    return sheet


def smoke(n=128):
    """A soft, uneven puff."""
    y, x = np.mgrid[0:n, 0:n].astype(np.float32) / n - 0.5
    d = np.sqrt(x * x + y * y) / 0.5
    puff = np.clip(1 - d, 0, 1) ** 1.6
    a = puff * (0.35 + 0.65 * noise(n, 5)) * (0.7 + 0.3 * noise(n, 12))
    return white(a * 0.9)


def runes(n=64, columns=4, rows=2):
    """An atlas of eight glyphs, drawn large and scaled down for smooth edges."""
    s = 4
    big = Image.new("L", (n * columns * s, n * rows * s), 0)
    d = ImageDraw.Draw(big)
    w = 5 * s
    glyphs = [
        [((0.3, 0.15), (0.3, 0.85)), ((0.3, 0.3), (0.7, 0.15)), ((0.3, 0.5), (0.7, 0.35))],
        [((0.5, 0.15), (0.5, 0.85)), ((0.25, 0.35), (0.75, 0.65)), ((0.75, 0.35), (0.25, 0.65))],
        [((0.3, 0.85), (0.5, 0.15)), ((0.5, 0.15), (0.7, 0.85)), ((0.35, 0.6), (0.65, 0.6))],
        [((0.3, 0.15), (0.3, 0.85)), ((0.7, 0.15), (0.7, 0.85)), ((0.3, 0.5), (0.7, 0.5))],
        [((0.5, 0.15), (0.75, 0.5)), ((0.75, 0.5), (0.5, 0.85)), ((0.5, 0.85), (0.25, 0.5)), ((0.25, 0.5), (0.5, 0.15))],
        [((0.3, 0.15), (0.7, 0.85)), ((0.7, 0.15), (0.3, 0.85)), ((0.5, 0.15), (0.5, 0.85))],
        [((0.35, 0.15), (0.35, 0.85)), ((0.35, 0.15), (0.7, 0.4)), ((0.7, 0.4), (0.35, 0.6)), ((0.35, 0.6), (0.7, 0.85))],
        [((0.25, 0.3), (0.75, 0.3)), ((0.5, 0.3), (0.5, 0.85)), ((0.3, 0.85), (0.7, 0.85))],
    ]
    for i, lines in enumerate(glyphs):
        ox, oy = (i % columns) * n * s, (i // columns) * n * s
        for (x0, y0), (x1, y1) in lines:
            d.line([(ox + x0 * n * s, oy + y0 * n * s), (ox + x1 * n * s, oy + y1 * n * s)], fill=255, width=w, joint="curve")
    a = np.asarray(big.resize((n * columns, n * rows), Image.LANCZOS).filter(ImageFilter.GaussianBlur(0.6)), np.float32) / 255
    return white(a)


def circle(n=512):
    """A summoning circle: two rings, a seven-pointed star, ticks between the rings."""
    s = 2
    big = Image.new("L", (n * s, n * s), 0)
    d = ImageDraw.Draw(big)
    c = n * s / 2

    def ring(r, w):
        d.ellipse([c - r, c - r, c + r, c + r], outline=255, width=w)

    ring(0.47 * n * s, 6 * s)
    ring(0.40 * n * s, 4 * s)
    ring(0.16 * n * s, 3 * s)
    pts = [(c + 0.40 * n * s * math.sin(k * 2 * math.pi / 7), c - 0.40 * n * s * math.cos(k * 2 * math.pi / 7)) for k in range(7)]
    for k in range(7):  # every third point: a {7/3} star
        d.line([pts[k], pts[(k + 3) % 7]], fill=255, width=3 * s)
    for k in range(42):
        a = k * 2 * math.pi / 42
        r0, r1 = 0.41 * n * s, 0.46 * n * s
        d.line([(c + r0 * math.sin(a), c - r0 * math.cos(a)), (c + r1 * math.sin(a), c - r1 * math.cos(a))], fill=255, width=2 * s)
    a = np.asarray(big.resize((n, n), Image.LANCZOS).filter(ImageFilter.GaussianBlur(1.0)), np.float32) / 255
    return white(a)


def ring(n=256):
    """A soft ring: for shockwaves and pulses, flat on the ground."""
    y, x = np.mgrid[0:n, 0:n].astype(np.float32) / n - 0.5
    d = np.sqrt(x * x + y * y) / 0.5
    a = np.clip(1 - np.abs(d - 0.82) / 0.12, 0, 1) ** 1.5 + 0.25 * np.clip(1 - np.abs(d - 0.82) / 0.3, 0, 1)
    return white(np.clip(a, 0, 1))


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    for name, img in (("flame", flame()), ("smoke", smoke()), ("runes", runes()), ("circle", circle()), ("ring", ring())):
        path = os.path.join(OUT, name + ".png")
        img.save(path, optimize=True)
        print(path, img.size)
