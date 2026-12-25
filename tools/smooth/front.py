"""Tests what happens just ahead of a moving character when the camera stands still.

The app copies pixels that were still for six real pictures from the newer one. That protects HUD text, but the
background just ahead of a character was still too. Every scene here also has text that stays, and text that
changes in the newest picture.

    python front.py --pictures ../../training/screenshots --out front
"""
import argparse
import os
import random

import numpy as np
import torch
import torch.nn.functional as F
from PIL import Image, ImageDraw, ImageFont

import data
from model import bright, fluid, today
from still import LINES
from train import load, prepare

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


def rules(s, long, changed):
    """Which pixels each rule copies from the newer real picture."""
    trust = F.interpolate(s["trust"], scale_factor=4)
    marks = F.interpolate(s["marks"], scale_factor=4)
    return {
        "still for six": s["still"] | long,
        "and still now": s["still"] | (long & ~changed),
        "or not trusted": s["still"] | (long & ~(changed & (trust > 0.5))),
        "or marked": s["still"] | (long & ~(changed & (marks < 0.5))),
        "no history": s["still"],
    }


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--pictures", required=True)
    a.add_argument("--count", type=int, default=8)
    a.add_argument("--out", required=True)
    o = a.parse_args()
    os.makedirs(o.out, exist_ok=True)
    torch.manual_seed(0)
    shots, r = data.screenshots(os.path.join(o.pictures, "final-fantasy-resonance")), random.Random(12)
    kept, before, after = text(LINES, 60), text(LINES, 1020), text(LINES[::-1], 1020)
    put = lambda p, t: (p * (1 - t[1]) + t[0] * t[1]).round().to(torch.uint8)
    times = [t - LONG - 0.5 for t in range(LONG + 1)] + [0.0, 0.5]
    rows, sheet, used = {}, [], 0
    with torch.no_grad():
        for _ in range(o.count):
            seen = data.scene(shots, r, "cpu", times, camera=False)
            seen = [put(put(p, kept), before if t < 0 else after) for p, t in zip(seen, times)]
            real = [bright(p.float()[None]) for p in seen[:-2]]
            long = torch.stack([(p - q).abs() < SAME for p, q in zip(real, real[1:])]).all(0)
            older, middle, newer = seen[-3:]
            changed = (bright(newer.float()[None]) - real[-1]).abs() >= SAME
            items, _ = prepare([(older, middle, newer)], "cpu", True)
            if not items:
                continue
            used += 1
            s = load(items)
            older, newer = older.float()[None] / 255, newer.float()[None] / 255
            still_text = kept[1][None] > 0.5
            new_text = torch.maximum(before[1], after[1])[None] > 0.5
            near = F.max_pool2d(torch.maximum(kept[1][None], new_text.float()), 9, 1, 4) > 0
            front = long & changed & ~near
            back = ~long & changed & ~near
            shown = {}
            for look, way in (("clean", today), ("fluid", fluid)):
                for rule, copy in rules(s, long, changed).items():
                    p = shown[look, rule] = way({**s, "still": copy}).clamp(0, 1)
                    off = (p - s["answer"]).abs().amax(1, keepdim=True) * 255
                    double = torch.minimum((p - older).abs().amax(1, keepdim=True), (p - newer).abs().amax(1, keepdim=True)) * 255
                    square = ((p - s["answer"]) ** 2).mean(1, keepdim=True)
                    rows.setdefault((look, rule), []).append([
                        square[front].mean().item(), (off[front] > 16).float().mean().item(), (off[back] > 16).float().mean().item(),
                        (off[still_text] > 16).float().mean().item(), (double[new_text] > 40).float().mean().item(),
                        square[~new_text].mean().item(), front.float().mean().item()])
            # The place with the most front edge that the app gets wrong, then a piece of the changed text.
            miss = ((shown["fluid", "still for six"] - s["answer"]).abs().amax(1, keepdim=True) * 255 > 16) & front
            most = F.avg_pool2d(miss.float(), (200, 260), (20, 20))[0, 0]
            places = [[v * 20 for v in divmod(int(most.argmax()), most.shape[1])]] + ([(80, 1010)] if used < 3 else [])
            for y, x in places:
                for look in ("clean", "fluid"):
                    pieces = [shown[look, n] for n in ("still for six", "and still now", "or not trusted", "or marked")]
                    sheet.append(torch.cat([p[0, :, y: y + 200, x: x + 260] for p in (older, *pieces, s["answer"], newer)], 2))
    print(f"game scenes with a still camera: {used} pictures")
    print(f"{'look':7}{'rule':17}{'front edge dB':>14}{'front wrong':>13}{'back wrong':>12}{'still text wrong':>18}{'new text double':>17}{'whole dB':>10}")
    for (look, rule), r in rows.items():
        r = np.nanmean(r, 0)
        db = lambda e: -10 * np.log10(e)
        print(f"{look:7}{rule:17}{db(r[0]):14.2f}{r[1]:13.1%}{r[2]:12.1%}{r[3]:18.2%}{r[4]:17.1%}{db(r[5]):10.2f}")
    print(f"front edges cover {r[6]:.2%} of the picture")
    print("columns in front.png: older, still for six, and still now, or not trusted, or marked, answer, newer. Rows: clean, fluid")
    Image.fromarray((torch.cat(sheet, 1) * 255).round().byte().permute(1, 2, 0).numpy()).save(os.path.join(o.out, "front.png"))


if __name__ == "__main__":
    main()
