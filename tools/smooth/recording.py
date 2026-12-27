"""Finds moments in a recorded game that can test Smooth mode: three new pictures in a row, equally far apart in time,
while something moves. The middle one is hidden and is the right answer.

A game often shows a picture for two or more captures, and a recording can miss a frame. Both would make the hidden
picture a wrong answer, so repeats, uneven steps and cuts are left out. Needs ffmpeg 5.1 or newer.
"""
import random
import re
import subprocess
import tempfile

import numpy as np

W, H = 1920, 1080
SMALL_W, SMALL_H = 320, 180
MOVES = 0.3  # a picture that changes less than this from the last one, in levels on average, is a repeat or a still scene
REPEAT = 0.25  # ... and so is one that changes less than this much of what its neighbours do
EVEN = 0.4  # both steps have to change the picture about as much, or one of them is a cut


def ffmpeg(path, filters, *more, stderr=None):
    try:
        return subprocess.Popen(["ffmpeg", "-hide_banner", "-nostats", "-nostdin", "-loglevel", "info" if stderr else "error", "-i", path,
                                 "-map", "0:v:0", "-vf", filters, "-fps_mode", "passthrough", *more, "-f", "rawvideo", "-"],
                                stdout=subprocess.PIPE, stderr=stderr, bufsize=1 << 24)
    except FileNotFoundError:
        raise SystemExit("ffmpeg was not found. Install it, then open a new terminal.")


def changes(path):
    """How much every picture differs from the one before it, and when it was captured (seconds)."""
    size, out, last = SMALL_W * SMALL_H, [], None
    with tempfile.TemporaryFile() as log:
        run = ffmpeg(path, f"scale={SMALL_W}:{SMALL_H}:flags=area,format=gray,showinfo=checksum=0", stderr=log)
        while len(raw := run.stdout.read(size)) == size:
            now = np.frombuffer(raw, np.uint8).astype(np.int16)
            out.append(0.0 if last is None else np.abs(now - last).mean())
            last = now
        code = run.wait()
        log.seek(0)
        text = log.read().decode("utf-8", "replace")
    when = [float(t) for t in re.findall(r"\bpts_time:\s*([-\d.]+)", text)]
    if code or len(when) != len(out) or len(out) < 3:
        raise SystemExit(f"Could not read {path}:\n" + "\n".join(text.splitlines()[-5:]))
    return np.array(out), np.array(when)


def moments(change, when):
    """Every usable (older, middle, newer) as picture numbers, how many captures apart they are, and captures per second."""
    step = float(np.median(np.diff(when)))
    near = np.array([change[max(0, i - 3): i + 4].max() for i in range(len(change))])
    new = [i for i in range(1, len(change)) if change[i] > max(MOVES, REPEAT * near[i])]
    out = []
    for a, b, c in zip(new, new[1:], new[2:]):
        first, second = (round((when[j] - when[i]) / step) for i, j in ((a, b), (b, c)))
        if first == second and 1 <= first <= 4 and min(change[b], change[c]) > EVEN * max(change[b], change[c]):
            out.append((a, b, c, first))
    return out, 1 / step


def choose(found, change, count, seed, fast):
    """Moments spread over the recording: a random one from every stretch, or with fast the one that changes most."""
    r, out = random.Random(seed), []
    for part in np.array_split(np.arange(len(found)), min(count, len(found))):
        part = [found[i] for i in part]
        out.append(max(part, key=lambda m: change[m[1]] + change[m[2]]) if fast else r.choice(part))
    return out


def pictures(path, picked):
    """Yields (older, middle, newer) at full size for moments in order, reading the recording once."""
    import torch
    wanted = sorted({i for m in picked for i in m[:3]})
    run = ffmpeg(path, "select='" + "+".join(f"eq(n,{i})" for i in wanted) + f"',scale={W}:{H}", "-pix_fmt", "rgb24",
                 "-frames:v", str(len(wanted)))
    held, left = {}, list(picked)
    for i in wanted:
        raw = run.stdout.read(W * H * 3)
        if len(raw) < W * H * 3:
            raise SystemExit(f"Could not read picture {i} of {path}")
        held[i] = torch.from_numpy(np.frombuffer(raw, np.uint8).reshape(H, W, 3).copy()).permute(2, 0, 1)
        while left and left[0][2] == i:
            yield tuple(held[k] for k in left.pop(0)[:3])
            held = {k: p for k, p in held.items() if left and k >= left[0][0]}
    run.stdout.close()
    run.wait()


def triples(path, count, seed, fast=False):
    change, when = changes(path)
    found, rate = moments(change, when)
    if not found:
        raise SystemExit("No usable moments. The recording needs steady movement, not only menus or still scenes.")
    picked = choose(found, change, count, seed, fast)
    clock = lambda i: f"{int(when[i] - when[0]) // 60}:{(when[i] - when[0]) % 60:04.1f}"
    print(f"{len(change)} pictures at {rate:.0f} per second, {len(found)} usable moments, {len(picked)} picked at " + ", ".join(clock(m[1]) for m in picked))
    for apart in sorted({m[3] for m in picked}):
        print(f"  {sum(m[3] == apart for m in picked)} where the game shows about {rate / apart:.0f} new pictures per second"
              + ("" if apart == 1 or rate / apart > 45 else ". Hiding one makes the step twice as large as in the app, so this is harder than live play"))
    yield from pictures(path, picked)
