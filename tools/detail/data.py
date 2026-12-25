"""Makes training pairs for the detail model from screenshots.

A screenshot is shrunk to half size, which leaves a crisp picture: the known
answer. That is drawn smaller, stretched twice with noise and rounding like
Final Fantasy Resonance does, and solved the way Unstretch does. The model
gets the solved small picture and learns to give back the known answer.
"""
import glob
import os

import numpy as np
import torch
from PIL import Image

FULL = (960, 540)                                   # half of 1080p
MID = (864, 486)                                    # 90%, as in the game
HEIGHTS = (292, 304, 316, 328, 340, 352, 366, 389)  # half of 584 to 778
LAMBDA = 1e-2                                       # kLiveLambda in native_grid.cpp
TAPS = 13                                           # kRecoverTaps


def bilinear(low, high):
    """high x low: one line enlarged with pixel edges lined up."""
    centre = (np.arange(high) + 0.5) * low / high - 0.5
    start = np.floor(centre).astype(int)
    m = np.zeros((high, low))
    for k in (0, 1):
        np.add.at(m, (np.arange(high), np.clip(start + k, 0, low - 1)),
                  1 - np.abs(centre - (start + k)))
    return m


def shrink(high, low, kind):
    """low x high: area average, or the sharper Lanczos."""
    if kind == "area":
        edges = np.arange(low + 1) * high / low
        p = np.arange(high)
        m = np.clip(np.minimum(edges[1:, None], p + 1) - np.maximum(edges[:-1, None], p), 0, None)
    else:
        scale = high / low
        d = (np.arange(high) + 0.5 - (np.arange(low)[:, None] + 0.5) * scale) / scale
        m = np.where(np.abs(d) < 3, np.sinc(d) * np.sinc(d / 3), 0)
    return m / m.sum(1, keepdims=True)


def twice(low, mid, high):
    return bilinear(mid, high) @ bilinear(low, mid)


def recover(low, mid, high):
    """low x high: the solve Unstretch uses, cut to its 13 taps."""
    u = twice(low, mid, high)
    m = np.linalg.solve(u.T @ u + LAMBDA * np.eye(low), u.T)
    centre = ((np.arange(low) + 0.5) * high / low).astype(int)
    first = np.clip(centre - TAPS // 2, 0, high - TAPS)
    p = np.arange(high)
    m = np.where((p >= first[:, None]) & (p < first[:, None] + TAPS), m, 0)
    return m / m.sum(1, keepdims=True)


def luma(path):
    rgb = np.asarray(Image.open(path).convert("RGB"), dtype=np.float32)
    return rgb @ np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)


def pictures(folders):
    paths = [p for f in folders for p in sorted(glob.glob(os.path.join(f, "*.png")))]
    return paths, np.stack([luma(p) for p in paths])


class Pairs:
    """All pictures of one drawn size: solved [n,1,h,w], captured and truth [n,1,H,W], 0 to 1."""

    def __init__(self, full, height, kind, device, seed, size=FULL, mid=MID, grain=0.5):
        self.low = (round(height * 16 / 9), height)
        self.high = size
        gen = torch.Generator(device).manual_seed(seed)
        t = lambda m: torch.tensor(m, dtype=torch.float32, device=device)
        apply = lambda y, x, p: y @ p @ x.T
        noise = lambda p, s: torch.randn(p.shape, device=device, generator=gen) * s
        drawn = apply(t(shrink(size[1], height, kind)), t(shrink(size[0], self.low[0], kind)), full)
        drawn = drawn.clamp(0, 255).round()
        up = [(t(bilinear(l, m)), t(bilinear(m, h))) for l, m, h in zip(self.low, mid, size)]
        between = apply(up[1][0], up[0][0], drawn).round()
        self.captured = apply(up[1][1], up[0][1], between)
        # Noise of half a level, or with a larger grain a different amount for every picture.
        much = 0.5 if grain <= 0.5 else 0.5 + (grain - 0.5) * torch.rand((len(full), 1, 1), device=device, generator=gen)
        self.captured = (self.captured + noise(self.captured, much)).round().clamp(0, 255)
        rec = [t(recover(l, m, h)) for l, m, h in zip(self.low, mid, size)]
        self.solved = apply(rec[1], rec[0], self.captured)[:, None] / 255
        self.model = apply(up[1][1] @ up[1][0], up[0][1] @ up[0][0], self.solved[:, 0])[:, None]
        self.captured = self.captured[:, None] / 255
        self.truth = full[:, None] / 255


def half_size(pics, device):
    p = torch.tensor(pics, device=device)
    y = torch.tensor(shrink(1080, 540, "area"), dtype=torch.float32, device=device)
    x = torch.tensor(shrink(1920, 960, "area"), dtype=torch.float32, device=device)
    return y @ p @ x.T
