#!/usr/bin/env python3
"""Scores a rendering against a photograph taken from the same place.

    photo_match.py photo.jpg render.png [side_by_side.png]

Four parts, each from 0 to 1, and their plain average:
  structure  SSIM of the brightness at 384x256
  colour     how close each 1/96 of the picture is in colour (CIEDE2000, 40 counts as 0)
  tones      overlap of the lightness, green-red and blue-yellow histograms
  edges      correlation of blurred edge maps
"""
import sys
import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter, sobel
from skimage.color import deltaE_ciede2000, rgb2lab
from skimage.metrics import structural_similarity


def load(path, size):
    return np.asarray(Image.open(path).convert("RGB").resize(size, Image.LANCZOS), dtype=np.float64) / 255


def grey(image):
    return image @ [0.2126, 0.7152, 0.0722]


def score(photo, render):
    a, b = load(photo, (384, 256)), load(render, (384, 256))
    structure = max(structural_similarity(grey(a), grey(b), data_range=1.0), 0)
    la, lb = rgb2lab(load(photo, (96, 64))), rgb2lab(load(render, (96, 64)))
    colour = float(np.clip(1 - deltaE_ciede2000(la, lb) / 40, 0, 1).mean())
    la, lb = rgb2lab(a), rgb2lab(b)
    tones = np.mean([np.minimum(*(np.histogram(x[..., c], bins=32, range=r)[0] / x[..., c].size for x in (la, lb))).sum()
                     for c, r in ((0, (0, 100)), (1, (-50, 50)), (2, (-50, 50)))])
    ea, eb = (gaussian_filter(np.hypot(sobel(grey(x), 0), sobel(grey(x), 1)), 2) for x in (a, b))
    edges = max(float(np.corrcoef(ea.ravel(), eb.ravel())[0, 1]), 0)
    return {"structure": structure, "colour": colour, "tones": float(tones), "edges": edges}


if __name__ == "__main__":
    parts = score(sys.argv[1], sys.argv[2])
    print("  ".join(f"{k} {v:.3f}" for k, v in parts.items()), f" overall {np.mean(list(parts.values())):.3f}")
    if len(sys.argv) > 3:
        a, b = (Image.open(p).convert("RGB").resize((1536, 1024), Image.LANCZOS) for p in sys.argv[1:3])
        out = Image.new("RGB", (1536, 2048))
        out.paste(a, (0, 0))
        out.paste(b, (0, 1024))
        out.save(sys.argv[3])
