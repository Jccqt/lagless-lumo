"""Pictures to learn from: three in a row, where the middle one is the known answer.

- film: a 60 fps film. Every second picture is hidden.
- scenes: a game screenshot slides past while pieces of other screenshots, glows and a
  HUD move over it. Every position is known, so the middle picture is exact.
- games: recorded gameplay at 60 fps or more. The middle picture is hidden.
"""
import glob
import math
import os
import random
import subprocess
from collections import deque
from concurrent.futures import ThreadPoolExecutor

import numpy as np
import torch
import torch.nn.functional as F
from PIL import Image

import recording
from today import sample, spots

H, W = 1080, 1920
# Never learned from. Written down before round 7: 3D creatures, pixel art, effects, and many small movers with a still camera.
UNSEEN = ("palworld", "stardew-valley", "hades", "overcooked-2")
PICK, FINAL = (0, 0.4), (0.6, 1)  # the part of an unseen game that picks a winner, and the part that gives its score


def screenshots(folder):
    files = sorted(glob.glob(os.path.join(folder, "**", "*.png"), recursive=True))
    out = []
    for f in files:
        p = Image.open(f).convert("RGB")
        if p.size == (W, H):
            out.append(torch.from_numpy(np.array(p)).permute(2, 0, 1))
    if len(out) < 2:
        raise SystemExit(f"Need at least two {W} x {H} screenshots in {folder}")
    return out


def film(path, start, end, count, seed):
    """Yields (older, middle, newer) from places spread between start and end seconds."""
    r = random.Random(seed)

    def read(t):
        return subprocess.run(["ffmpeg", "-v", "error", "-ss", f"{t:.3f}", "-i", path, "-frames:v", "5", "-f", "rawvideo",
                               "-pix_fmt", "rgb24", "-s", f"{W}x{H}", "-"], stdout=subprocess.PIPE, check=True).stdout

    # Four at a time, because finding a place in the film is slow. The order stays the same.
    places = iter([start + (end - start) * (i + r.random()) / count for i in range(count)])
    with ThreadPoolExecutor(4) as pool:
        waiting = deque(pool.submit(read, t) for _, t in zip(range(4), places))
        while waiting:
            raw = waiting.popleft().result()
            waiting.extend(pool.submit(read, t) for _, t in zip(range(1), places))
            if len(raw) < 5 * H * W * 3:
                continue
            p = torch.from_numpy(np.frombuffer(raw, np.uint8)[: 5 * H * W * 3].reshape(5, H, W, 3).copy()).permute(0, 3, 1, 2)
            yield (p[1], p[2], p[3])


def clips(folder):
    """game -> its clip, from a folder like .../palworld/10b9a9803ac0/video.mkv"""
    found = sorted(glob.glob(os.path.join(folder, "**", "video.mkv"), recursive=True))
    return {os.path.basename(os.path.dirname(os.path.dirname(f))): f for f in found}


def split(folder):
    """The clips to learn from and the unseen ones."""
    found = clips(folder)
    missing = [n for n in UNSEEN if n not in found]
    if missing or len(found) <= len(UNSEEN):
        raise SystemExit(f"Missing clips in {folder}: {', '.join(missing) or 'the games to learn from'}")
    return {n: f for n, f in found.items() if n not in UNSEEN}, {n: found[n] for n in UNSEEN}


def soften(three, lines):
    """As if the game drew fewer lines and the console stretched them, which is how most Switch games look."""
    p = torch.stack(three).float()
    p = F.interpolate(p, (lines, lines * 16 // 9), mode="bilinear", antialias=True, align_corners=False)
    p = F.interpolate(p, (H, W), mode="bilinear", align_corners=False)
    return tuple(p.round().clamp(0, 255).to(torch.uint8))


def game(path, count, seed, part=(0, 1)):
    """Yields (older, middle, newer) from places spread over a part of one clip. Every second one is softened like a Switch game."""
    long = recording.length(path)
    start, step = part[0] * long, (part[1] - part[0]) * long / count
    read = lambda i: recording.moment(path, start + i * step, start + (i + 1) * step, random.Random(f"{seed} {i}"))
    with ThreadPoolExecutor(4) as pool:
        waiting, places = deque(), iter(range(count))
        waiting.extend(pool.submit(read, i) for _, i in zip(range(4), places))
        for i in range(count):
            three = waiting.popleft().result()
            waiting.extend(pool.submit(read, j) for _, j in zip(range(1), places))
            if three is not None:
                three = tuple(torch.from_numpy(p.copy()).permute(2, 0, 1) for p in three)
                yield soften(three, (720, 684)[i // 2 % 2]) if i % 2 else three


def blob(y, x, size, r_seed):
    """A lumpy shape with a soft edge, about size pixels across, centred on 0."""
    r = random.Random(r_seed)
    angle, far = torch.atan2(y, x), torch.sqrt(x * x + y * y)
    edge = size / 2 * (0.75 + sum(r.uniform(0, 0.12) * torch.sin(k * angle + r.uniform(0, 6.3)) for k in (2, 3, 5, 9)))
    return (edge - far + 0.5).clamp(0, 1)


def travel(x, y, pan, grow, movers, hud):
    """The true motion of a scene at every pixel of its middle picture."""
    v = torch.stack([pan[0] + (x - W / 2) * grow, pan[1] + (y - H / 2) * grow])
    for m in movers:
        dx, dy = x - m["at"][0], y - m["at"][1]
        ends = []
        for t in (-0.5, 0.5):
            a, g = m["turn"] * t, 1 + m["grow"] * t
            ends.append(torch.stack([m["by"][0] * t + g * (dx * math.cos(a) - dy * math.sin(a)), m["by"][1] * t + g * (dy * math.cos(a) + dx * math.sin(a))]))
        v = torch.where(blob(dy, dx, m["size"], m["seed"]) > 0.5, ends[1] - ends[0], v)
    if hud:
        hx, hy, hw, hh, _ = hud
        v[:, hy: hy + hh, hx: hx + hw] = 0
    return v


def scene(shots, r, device, times=(-0.5, 0.0, 0.5), camera=True, fast=False, motion=False):
    """One made-up scene. Returns its picture at every time: older, middle and newer unless told otherwise.
    fast: with one to three large things that move fast, like a character close to the camera.
    motion: also how far everything the middle picture shows moves from the older to the newer one, [2,h,w] in pixels. Glows don't count."""
    pick = lambda: r.choice(shots).to(device).float() / 255
    y, x = (g + 0.5 for g in spots(H, W, torch.zeros(1, device=device)))
    back, zoom = pick(), r.uniform(1.1, 1.4)
    quick = lambda top: top * r.random() ** 1.5 * r.choice((-1, 1))
    pan, grow = (quick(60), quick(24)), r.uniform(-0.01, 0.01)
    if not camera:
        pan, grow = (0, 0), 0
    movers = []
    for _ in range(r.randint(1, 3) if fast else r.randint(1, 6)):
        size = r.uniform(250, 600) if fast else r.uniform(50, 420)
        movers.append(dict(look=pick(), size=size, seed=r.random(), at=(r.uniform(0, W), r.uniform(0, H)),
                           by=(r.uniform(30, 90) * r.choice((-1, 1)), r.uniform(-50, 50)) if fast else (quick(70), quick(40)), turn=r.uniform(-0.08, 0.08), grow=r.uniform(-0.04, 0.04),
                           cut=(r.uniform(size, W - size), r.uniform(size, H - size))))
    glows = [dict(at=(r.uniform(0, W), r.uniform(0, H)), by=(quick(50), quick(50)), size=r.uniform(10, 160),
                  light=(r.uniform(0, 0.9), r.uniform(0, 0.9)), colour=[r.uniform(0.3, 1) for _ in range(3)])
             for _ in range(r.choice((0, 0, 1, 3, 8)))]
    hud = None
    if r.random() < 0.6:
        hw, hh = r.randint(120, 600), r.randint(40, 200)
        hud = (r.randint(0, W - hw), r.randint(0, H - hh), hw, hh, pick())
    noise = r.choice((0, 0.5, 1.0)) / 255
    grain = torch.Generator(device).manual_seed(int(zoom * 1e12))  # the same scene always gets the same noise
    out = []
    for t in times:
        z = zoom * (1 + grow * t)
        p = sample(back, W / 2 + (x - W / 2 - pan[0] * t) / z, H / 2 + (y - H / 2 - pan[1] * t) / z)
        for m in movers:
            dx, dy = x - m["at"][0] - m["by"][0] * t, y - m["at"][1] - m["by"][1] * t
            a, g = m["turn"] * t, 1 + m["grow"] * t
            u, v = (dx * math.cos(a) + dy * math.sin(a)) / g, (dy * math.cos(a) - dx * math.sin(a)) / g
            k = blob(v, u, m["size"], m["seed"])
            p = p * (1 - k) + k * sample(m["look"], u + m["cut"][0], v + m["cut"][1])
        for g in glows:
            dx, dy = x - g["at"][0] - g["by"][0] * t, y - g["at"][1] - g["by"][1] * t
            light = g["light"][0] + (g["light"][1] - g["light"][0]) * min(max(t + 0.5, 0), 1)
            p = p + light * torch.exp(-(dx * dx + dy * dy) / g["size"] ** 2) * p.new_tensor(g["colour"])[:, None, None]
        if hud:
            hx, hy, hw, hh, look = hud
            p[:, hy: hy + hh, hx: hx + hw] = look[:, hy: hy + hh, hx: hx + hw]
        if t and noise:
            p = p + noise * torch.randn(p.shape, generator=grain, device=p.device)
        out.append((p.clamp(0, 1) * 255).round().to(torch.uint8))
    return (*out, travel(x, y, pan, grow, movers, hud)) if motion else tuple(out)


def scenes(folder, count, seed, device, fast=False):
    shots, r = screenshots(folder), random.Random(seed)
    for _ in range(count):
        yield scene(shots, r, device, fast=fast)
