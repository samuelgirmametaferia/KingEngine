"""Works out a displacement map for each scanned material from its normal map and
stores it in the blue channel of arm.jpg (occlusion, roughness, height).

usage: heights.py assets/campus/pbr   (needs numpy and Pillow)
"""
import pathlib
import sys

import numpy as np
from PIL import Image


def height_of(normal):
    """The surface whose slopes fit the normals best (Frankot and Chellappa)."""
    n = normal.astype(float) / 127.5 - 1
    z = np.clip(n[..., 2], 0.2, 1)
    dx, dy = -n[..., 0] / z, n[..., 1] / z  # green points up the picture
    dx, dy = dx - dx.mean(), dy - dy.mean()
    fy, fx = (np.fft.fftfreq(s)[:, None] if i == 0 else np.fft.fftfreq(s)[None] for i, s in enumerate(dx.shape))
    square = fx ** 2 + fy ** 2
    square[0, 0] = 1
    spectrum = (-1j * fx * np.fft.fft2(dx) - 1j * fy * np.fft.fft2(dy)) / (2 * np.pi * square)
    # Slopes say little about broad swells; leave those out.
    spectrum *= square / (square + (3 / dx.shape[0]) ** 2)
    h = np.real(np.fft.ifft2(spectrum))
    low, high = np.percentile(h, [1, 99])
    return np.clip((h - low) / max(high - low, 1e-6), 0, 1)


for folder in sorted(p for p in pathlib.Path(sys.argv[1]).iterdir() if p.is_dir()):
    arm = np.asarray(Image.open(folder / "arm.jpg").convert("RGB")).copy()
    arm[..., 2] = np.round(height_of(np.asarray(Image.open(folder / "normal.jpg").convert("RGB"))) * 255)
    Image.fromarray(arm).save(folder / "arm.jpg", quality=88, subsampling=0)
    print(folder.name, "mean height %.2f" % (arm[..., 2].mean() / 255))
