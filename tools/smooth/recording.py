"""Finds moments in a recorded game that can test Smooth mode: three new pictures in a row, equally far apart in time,
while something moves. The middle one is hidden and is the right answer.

A game often shows a picture for two or more captures, and a recording can miss a frame. Both would make the hidden
picture a wrong answer, so repeats, uneven steps and cuts are left out.
"""
import functools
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
GAP, SHORT, LONG, HALFWAY = 1 / 60, 0.010, 0.025, 0.0015  # for clips without a steady rate, in seconds: see even_moments
WINDOW = 0.35  # seconds to read around a place in a clip


@functools.lru_cache(None)
def every_picture():
    """How to ask this ffmpeg for every picture at its own time. The name changed in version 5.1."""
    test = ["ffmpeg", "-v", "quiet", "-f", "lavfi", "-i", "color=s=16x16:d=0.1", "-fps_mode", "passthrough", "-f", "null", "-"]
    return ["-fps_mode" if subprocess.run(test, stdin=subprocess.DEVNULL).returncode == 0 else "-vsync", "passthrough"]


def ffmpeg(path, filters, *more, stderr=None, before=()):
    try:
        return subprocess.Popen(["ffmpeg", "-hide_banner", "-nostats", "-nostdin", "-loglevel", "info" if stderr else "error", *before, "-i", path,
                                 "-map", "0:v:0", "-vf", filters, *every_picture(), *more, "-f", "rawvideo", "-"],
                                stdout=subprocess.PIPE, stderr=stderr, bufsize=1 << 24)
    except FileNotFoundError:
        raise SystemExit("ffmpeg was not found. Install it, then open a new terminal.")


def times(log):
    """When every picture was shown (seconds), from what showinfo wrote. Also returns the text."""
    log.seek(0)
    text = log.read().decode("utf-8", "replace")
    return [float(t) for t in re.findall(r"\bpts_time:\s*([-\d.]+)", text)], text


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
        when, text = times(log)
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


def even_moments(change, when):
    """Like moments, for a clip without a steady rate: the older and newer picture are each about 1/60 s from the middle one, and
    it is halfway between them. So hiding it leaves the steps of a 30 fps game."""
    change, when = np.asarray(change), np.asarray(when)
    near = np.array([change[max(0, i - 3): i + 4].max() for i in range(len(change))])
    least = MOVES * min(1, float(np.median(np.diff(when))) / GAP)  # a faster clip changes less from picture to picture
    new = [i for i in range(1, len(change)) if change[i] > max(least, REPEAT * near[i])]
    out = []
    for b in new:
        older = [a for a in new if SHORT <= when[b] - when[a] <= LONG]
        newer = [c for c in new if SHORT <= when[c] - when[b] <= LONG]
        both = [(a, c) for a in older for c in newer if abs(when[a] + when[c] - 2 * when[b]) <= HALFWAY]
        if both:
            a, c = min(both, key=lambda p: abs(when[p[1]] - when[p[0]] - 2 * GAP))
            first, second = change[a + 1: b + 1].sum(), change[b + 1: c + 1].sum()
            if min(first, second) > EVEN * max(first, second):
                out.append((a, b, c))
    return out


def length(path):
    """Seconds of video in a clip."""
    return float(subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", path],
                                stdout=subprocess.PIPE, check=True).stdout)


def window(path, start):
    """All pictures of WINDOW seconds from start on, at full size [n,H,W,3], how much each changes, and when it was shown.
    Wider or taller pictures are cut to 16:9, not squashed."""
    out, small, size = [], [], W * H * 3
    with tempfile.TemporaryFile() as log:
        run = ffmpeg(path, f"scale={W}:{H}:force_original_aspect_ratio=increase,crop={W}:{H},showinfo=checksum=0", "-pix_fmt", "rgb24",
                     stderr=log, before=("-ss", f"{start:.3f}", "-t", str(WINDOW)))
        while len(raw := run.stdout.read(size)) == size:
            p = np.frombuffer(raw, np.uint8).reshape(H, W, 3)
            out.append(p)
            by = H // SMALL_H
            small.append(p[..., 1].reshape(SMALL_H, by, SMALL_W, by).mean((1, 3), dtype=np.float32))
        code = run.wait()
        when, text = times(log)
    if code or len(when) != len(out):
        raise SystemExit(f"Could not read {path}:\n" + "\n".join(text.splitlines()[-5:]))
    return out, [0.0] + [float(np.abs(b - a).mean()) for a, b in zip(small, small[1:])], when


def moment(path, start, end, r):
    """One usable (older, middle, newer) from a random place between start and end seconds, or None after a few tries."""
    for _ in range(6):
        shown, change, when = window(path, r.uniform(start, max(start, end - WINDOW)))
        found = even_moments(change, when) if len(shown) > 2 else []
        if found:
            return tuple(shown[i] for i in r.choice(found))
    return None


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
