"""Tests what happens just ahead of a moving character when the camera stands still.

The app copies pixels that were still for six real pictures from the newer one. That protects HUD text, but the
background just ahead of a character was still too. Every scene here also has text that stays, and text that
changes in the newest picture.

    python front.py --pictures ../../training/screenshots --out front
"""
import argparse
import os
import random
from concurrent.futures import ProcessPoolExecutor

import numpy as np
import torch
import torch.nn.functional as F
from PIL import Image, ImageDraw, ImageFont

import data
from model import bright, fluid, today
from still import LINES
from today import GATE, sample, smooth, spots

LONG, SAME = 6, 4.0  # kHistoryFrames and kHistoryStill in frame_gen.hlsl


def text(lines, left):
    """White text with a dark outline. Returns its colour and where it is."""
    look, place = Image.new("RGB", (data.W, data.H)), Image.new("L", (data.W, data.H))
    for i, line in enumerate(lines * 2):
        at, font = (left, 90 + 120 * i), ImageFont.load_default(30 + 4 * (i % 3))
        ImageDraw.Draw(look).text(at, line, "white", font, stroke_width=2, stroke_fill=(16, 16, 24))
        ImageDraw.Draw(place).text(at, line, 255, font, stroke_width=2, stroke_fill=255)
    turn = lambda p: torch.from_numpy(np.array(p)).reshape(data.H, data.W, -1).permute(2, 0, 1)
    return turn(look), turn(place).float() / 255


def arrived(s, older, newer, level=16):
    """Compares the newer picture around each pixel with the older one, moved by each nearby guess of at least a
    pixel. A character that walked there was somewhere else before. New text was not. Returns the smallest mean
    miss of nine pixels, two apart, and how many of the nine match at best when the middle one does."""
    guesses = s["guesses"][0]
    gh, gw = guesses.shape[:2]
    y, x = spots(data.H, data.W, older)
    block = lambda g, n: torch.round((g.div(2, rounding_mode="floor") * 2 - 7) / 16).clamp(0, n - 1).long()
    ny, nx = block(y, gh), block(x, gw)
    a, b = bright(older)[0], bright(newer)[0]
    best, most = torch.full((data.H, data.W), 1e9), torch.zeros(data.H, data.W)
    nine = lambda p: F.pad(p[None], (2,) * 4, mode="replicate").unfold(2, 5, 1).unfold(3, 5, 1)[0, 0, :, :, ::2, ::2]
    for k in range(9):
        v = guesses[(ny + k // 3 - 1).clamp(0, gh - 1), (nx + k % 3 - 1).clamp(0, gw - 1)]
        moves = (v ** 2).sum(-1) > 1
        off = (sample(a, x + 0.5 - v[..., 0], y + 0.5 - v[..., 1]) - b).abs() * 255
        same = (off < level).float()
        best = torch.where(moves, torch.minimum(best, nine(off).mean((-1, -2))), best)
        most = torch.where(moves, torch.maximum(most, nine(same).sum((-1, -2)) * same[0]), most)
    return best[None, None], most[None, None]


def rules(s, long, changed, older, newer):
    """Which pixels each rule copies from the newer real picture."""
    miss, match = arrived(s, older, newer)
    _, close = arrived(s, older, newer, 8)
    unless = lambda copy: s["still"] | (long & (~changed | copy))
    return {
        "still for six": s["still"] | long,
        "and still now": unless(torch.zeros_like(long)),
        "came from 16": unless(miss > 16),
        "came from 24": unless(miss > 24),
        "4 of 9 match": unless(match < 4),
        "5 of 9 match": unless(match < 5),
        "6 of 9 match": unless(match < 6),
        "5 of 9 close": unless(close < 5),
    }


SHOWN = ("still for six", "and still now", "came from 16", "5 of 9 match", "5 of 9 close")
put = lambda p, t: (p * (1 - t[1]) + t[0] * t[1]).round().to(torch.uint8)


@torch.no_grad()
def one(job):
    """One scene: the scores of every rule, and pieces of the pictures."""
    folder, i = job
    torch.set_num_threads(1)
    torch.manual_seed(i)
    kept, before, after = text(LINES, 60), text(LINES, 1020), text(LINES[::-1], 1020)
    times = [t - LONG - 0.5 for t in range(LONG + 1)] + [0.0, 0.5]
    seen = data.scene(data.screenshots(folder), random.Random(100 + i), "cpu", times, camera=False)
    seen = [put(put(p, kept), before if t < 0 else after) for p, t in zip(seen, times)]
    real = [bright(p.float()[None]) for p in seen[:-2]]
    long = torch.stack([(p - q).abs() < SAME for p, q in zip(real, real[1:])]).all(0)
    older, middle, newer = seen[-3:]
    changed = (bright(newer.float()[None]) - real[-1]).abs() >= SAME
    s = smooth(*(p.float() / 255 for p in (older, newer)))
    if s["share"] > GATE:
        return {}, []
    s = {n: v[None] for n, v in s.items() if n != "share"}
    s["answer"] = middle.float()[None] / 255
    older, newer = older.float()[None] / 255, newer.float()[None] / 255
    still_text = kept[1][None] > 0.5
    new_text = torch.maximum(before[1], after[1])[None] > 0.5
    near = F.max_pool2d(torch.maximum(kept[1][None], new_text.float()), 9, 1, 4) > 0
    front, back = long & changed & ~near, ~long & changed & ~near
    shown, rows, sheet = {}, {}, []
    choices = rules(s, long, changed, older, newer)
    for look, way in (("clean", today), ("fluid", fluid)):
        moved = way({**s, "still": torch.zeros_like(long)}).clamp(0, 1)
        for rule, copy in choices.items():
            p = torch.where(copy, newer, moved)
            if rule in SHOWN:
                shown[look, rule] = p
            off = (p - s["answer"]).abs().amax(1, keepdim=True) * 255
            double = torch.minimum((p - older).abs().amax(1, keepdim=True), (p - newer).abs().amax(1, keepdim=True)) * 255
            square = ((p - s["answer"]) ** 2).mean(1, keepdim=True)
            rows[look, rule] = [
                square[front].mean().item(), (off[front] > 16).float().mean().item(), (off[back] > 16).float().mean().item(),
                (off[still_text] > 16).float().mean().item(), (double[new_text] > 40).float().mean().item(),
                square[~new_text].mean().item(), front.float().mean().item()]
    # The place with the most front edge that the app gets wrong, then a piece of the changed text.
    miss = ((shown["fluid", "still for six"] - s["answer"]).abs().amax(1, keepdim=True) * 255 > 16) & front
    most = F.avg_pool2d(miss.float(), (200, 260), (20, 20))[0, 0]
    places = [[v * 20 for v in divmod(int(most.argmax()), most.shape[1])]] + ([(80, 1010)] if i < 2 else [])
    for y, x in places:
        for look in ("clean", "fluid"):
            pieces = [shown[look, n] for n in SHOWN]
            row = torch.cat([p[0, :, y: y + 200, x: x + 260] for p in (older, *pieces, s["answer"], newer)], 2)
            sheet.append((row * 255).round().byte().numpy())
    return rows, sheet


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--pictures", required=True)
    a.add_argument("--count", type=int, default=8)
    a.add_argument("--out", required=True)
    o = a.parse_args()
    os.makedirs(o.out, exist_ok=True)
    folder = os.path.join(o.pictures, "final-fantasy-resonance")
    with ProcessPoolExecutor(min(4, os.cpu_count() or 1)) as pool:
        done = [d for d in pool.map(one, [(folder, i) for i in range(o.count)]) if d[0]]
    print(f"game scenes with a still camera: {len(done)} pictures")
    print(f"{'look':7}{'rule':17}{'front edge dB':>14}{'front wrong':>13}{'back wrong':>12}{'still text wrong':>18}{'new text double':>17}{'whole dB':>10}")
    for look, rule in done[0][0]:
        r = np.nanmean([rows[look, rule] for rows, _ in done], 0)
        db = lambda e: -10 * np.log10(e)
        print(f"{look:7}{rule:17}{db(r[0]):14.2f}{r[1]:13.1%}{r[2]:12.1%}{r[3]:18.2%}{r[4]:17.1%}{db(r[5]):10.2f}")
    print(f"front edges cover {r[6]:.2%} of the picture")
    print("columns in front.png: older,", ", ".join(SHOWN) + ", answer, newer. Rows: clean, fluid")
    sheet = np.concatenate([row for _, rows in done for row in rows], 1)
    Image.fromarray(sheet.transpose(1, 2, 0).copy()).save(os.path.join(o.out, "front.png"))


if __name__ == "__main__":
    main()
