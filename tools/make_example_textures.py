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


def star(n=128):
    """A crisp 4-point starburst with soft diagonal cross-glints and glowing core."""
    y, x = np.mgrid[0:n, 0:n].astype(np.float32) / n * 2.0 - 1.0
    r = np.sqrt(x * x + y * y)
    mask = np.clip((1.0 - r) / 0.22, 0, 1)
    ax, ay = np.abs(x), np.abs(y)
    main = np.exp(-ay * 16.0) * np.exp(-ax * 2.4) + np.exp(-ax * 16.0) * np.exp(-ay * 2.4)
    dx, dy = np.abs(x + y) * 0.7071, np.abs(x - y) * 0.7071
    diag = 0.45 * (np.exp(-dy * 18.0) * np.exp(-dx * 4.5) + np.exp(-dx * 18.0) * np.exp(-dy * 4.5))
    core = np.exp(-r * r * 14.0)
    return white(np.clip((core + main * 0.95 + diag) * mask, 0, 1))


def petal(n=128):
    """A soft organic blossom petal with a notched tip and subtle central crease."""
    y, x = np.mgrid[0:n, 0:n].astype(np.float32) / n * 2.0 - 1.0
    # Teardrop/heart petal oriented vertically (stem at bottom y=+0.82, notched tip at y=-0.78)
    v = (y + 0.78) / 1.60  # 0 at tip, 1 at base
    width = 0.62 * np.maximum(np.sin(np.clip(v, 0, 1) * math.pi), 0.0) ** 0.72 * (1.0 - 0.22 * v)
    notch = 0.16 * np.exp(-((x / 0.18) ** 2)) * np.exp(-((v / 0.16) ** 2))
    inside_y = (v >= notch) & (v <= 1.0)
    dx = np.abs(x) / np.maximum(width, 1e-4)
    edge = np.clip((1.0 - dx) / 0.12, 0, 1) * np.clip((v - notch) / 0.08, 0, 1) * np.clip((1.0 - v) / 0.10, 0, 1)
    edge = np.where(inside_y, edge, 0.0)
    vein = 0.88 + 0.12 * np.exp(-((x / 0.12) ** 2)) - 0.08 * np.abs(x)
    img = white(edge * vein).filter(ImageFilter.GaussianBlur(0.6))
    return img


def shard(n=128, columns=2, rows=2):
    """A 2x2 atlas of four faceted crystal / ice / debris shards."""
    s = 2
    sheet = Image.new("RGBA", (n * columns, n * rows))
    polys = [
        [(0.50, 0.08), (0.76, 0.42), (0.58, 0.92), (0.28, 0.56)],
        [(0.34, 0.10), (0.74, 0.28), (0.68, 0.88), (0.22, 0.66)],
        [(0.52, 0.06), (0.82, 0.50), (0.46, 0.94), (0.24, 0.44)],
        [(0.40, 0.12), (0.78, 0.38), (0.62, 0.86), (0.26, 0.72), (0.18, 0.34)],
    ]
    for i, poly in enumerate(polys):
        cell = Image.new("L", (n * s, n * s), 0)
        d = ImageDraw.Draw(cell)
        pts = [(px * n * s, py * n * s) for px, py in poly]
        d.polygon(pts, fill=245)
        # Subtle brighter internal facet edge for crystalline readability.
        cx = sum(p[0] for p in pts) / len(pts)
        cy = sum(p[1] for p in pts) / len(pts)
        for p in pts[:2]:
            d.line([(cx, cy), p], fill=255, width=2 * s)
        a = np.asarray(cell.resize((n, n), Image.LANCZOS).filter(ImageFilter.GaussianBlur(0.5)), np.float32) / 255
        sheet.paste(white(a), ((i % columns) * n, (i // columns) * n))
    return sheet


def slash(n=256):
    """A sweeping crescent sword-slash arc with sharp outer edge and wispy trail."""
    y, x = np.mgrid[0:n, 0:n].astype(np.float32) / n * 2.0 - 1.0
    r = np.sqrt(x * x + y * y)
    ang = np.arctan2(y, x)  # centered along +X (ang = 0)
    # Taper thickness along angle [-1.75, +1.75] rad
    arc_env = np.clip(1.0 - (np.abs(ang) / 1.75) ** 1.8, 0, 1)
    outer = 0.88
    inner = outer - 0.42 * arc_env
    # Sharp leading edge near outer radius, feathered trailing fade toward inner radius
    lead = np.clip((outer - r) / 0.05, 0, 1)
    trail = np.clip((r - inner) / np.maximum(outer - inner, 1e-3), 0, 1) ** 1.4
    # Subtle streaky energy bands along the arc
    streaks = 0.80 + 0.20 * np.sin(r * 38.0 + ang * 4.0)
    a = np.where((r <= outer) & (r >= inner), lead * trail * arc_env * streaks, 0.0)
    core_edge = np.exp(-((r - (outer - 0.05)) / 0.035) ** 2) * arc_env
    return white(np.clip(a * 1.15 + core_edge * 0.6, 0, 1))


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    for name, img in (
        ("flame", flame()),
        ("smoke", smoke()),
        ("runes", runes()),
        ("circle", circle()),
        ("ring", ring()),
        ("star", star()),
        ("petal", petal()),
        ("shard", shard()),
        ("slash", slash()),
    ):
        path = os.path.join(OUT, name + ".png")
        img.save(path, optimize=True)
        print(path, img.size)
