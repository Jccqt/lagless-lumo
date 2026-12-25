"""Compares trained models with both looks Smooth mode has today, and draws the hardest pieces side by side.

    python judge.py --model models/c16-l2-mix-2.txt --pictures ../../training/screenshots --film film.mp4 --out judged
"""
import argparse
import os

import numpy as np
import torch
import torch.nn.functional as F
from PIL import Image

import data
from model import PICTURES, bright, finish, fluid, saved, shares, today
from train import load, prepare


def side_only(s):
    """No network: marked places show the older and newer picture, both moved, half and half."""
    k = shares({**s, "marks": torch.zeros_like(s["marks"])})
    m = F.interpolate(s["marks"], scale_factor=4)
    mix = sum(k[:, i: i + 1] * s[n] for i, n in enumerate(PICTURES))
    return finish(s, mix * (1 - m) + m * (s["older"] + s["newer"]) / 2)


def half(s):
    """No network: the older and newer picture, both moved, half and half everywhere."""
    return finish(s, (s["older"] + s["newer"]) / 2)


def agreeing(s, level=12):
    """No network: half and half where the two moved pictures show the same thing, the soft blend elsewhere."""
    apart = F.avg_pool2d(F.pad(bright((s["older"] - s["newer"]).abs()), (2,) * 4, mode="replicate"), 5, 1) * 255
    k = torch.exp(-apart / level)
    return finish(s, k * (s["older"] + s["newer"]) / 2 + (1 - k) * s["blend"])


def steps(p):
    """How strong the edges are at each pixel."""
    b = F.pad(bright(p), (0, 1, 0, 1), mode="replicate")
    return (b[:, :, :-1, 1:] - b[:, :, :-1, :-1]).abs() + (b[:, :, 1:, :-1] - b[:, :, :-1, :-1]).abs()


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--model", required=True, nargs="+", help="the first one also picks which pieces are drawn")
    a.add_argument("--pictures", required=True)
    a.add_argument("--film", default="")
    a.add_argument("--part", type=float, nargs=2, default=(420, 580))
    a.add_argument("--count", type=int, default=6)
    a.add_argument("--seed", type=int, default=12, help="which game scenes to make")
    a.add_argument("--backwards", action="store_true", help="swap the older and newer picture: a fair model gains as much")
    a.add_argument("--out", required=True)
    a.add_argument("--device", default="cpu")
    o = a.parse_args()
    os.makedirs(o.out, exist_ok=True)
    nets = saved(o.model, o.device)
    name = next(iter(nets))
    ways = {"newer real picture": lambda s: s["real"], "clean look": today, "fluid look": fluid,
            "moved in marked places": side_only, "moved everywhere": half, "moved where they agree": agreeing, **nets}
    if o.film:
        source, triples = "film", data.film(o.film, *o.part, o.count, 11)
    else:
        source, triples = "game scenes", data.scenes(os.path.join(o.pictures, "final-fantasy-resonance"), o.count, o.seed, o.device)
    if o.backwards:
        source, triples = source + " backwards", ((c, b, a) for a, b, c in triples)
    with torch.no_grad():
        items, skipped = prepare(triples, o.device, True)
        print(f"{source}: {len(items)} pictures, {skipped} left out")
        rows, sheet = {n: [] for n in ways}, []
        for i in items:
            s = load([i])
            marked = (F.interpolate(s["marks"], scale_factor=4) > 0.1) & ~s["still"]
            unsure = (F.interpolate(s["trust"], scale_factor=4) < 0.5) & ~marked & ~s["still"]
            places = {"all": torch.ones_like(marked), "marked": marked, "unsure": unsure, "rest": ~marked & ~unsure & ~s["still"]}
            shown = {n: way(s).clamp(0, 1) for n, way in ways.items()}
            goal = steps(s["answer"])
            for n, p in shown.items():
                off = ((p - s["answer"]) ** 2).mean(1, keepdim=True)
                rows[n].append([off[m].mean().item() if m.sum() > 2000 else np.nan for m in places.values()]
                               + [(steps(p)[marked].mean() / goal[marked].mean()).item() if marked.sum() > 2000 else np.nan])
            # The piece where the fluid look is furthest off, then where the model is, then where the model loses most to it.
            miss = {n: F.avg_pool2d(((shown[n] - s["answer"]) ** 2).mean(1, keepdim=True), (200, 260), (20, 20))[0, 0]
                    for n in ("fluid look", name)}
            for worst in (*miss.values(), miss[name] - miss["fluid look"]):
                y, x = (v * 20 for v in divmod(int(worst.argmax()), worst.shape[1]))
                sheet.append(torch.cat([p[0, :, y: y + 200, x: x + 260] for p in
                                        (shown["clean look"], shown["fluid look"], *(shown[n] for n in nets), s["answer"])], 2))
        print(f"{'dB in each kind of place':24}" + "".join(f"{p:>9}" for p in places) + "   edges in marked places")
        for n, r in rows.items():
            r = np.array(r, dtype=float)
            db = [-10 * np.log10(np.nanmean(c)) for c in r[:, :-1].T]
            print(f"{n:24}" + "".join(f"{v:9.2f}" for v in db) + f"   {np.nanmean(r[:, -1]):.2f} of the answer's")
        for n in nets:
            gain = [10 * np.log10(f[0] / m[0]) for f, m in zip(rows["fluid look"], rows[n]) if f[0] and m[0]]
            print(f"{n} against the fluid look, picture by picture: better on {sum(g > 0 for g in gain)} of {len(gain)}, "
                  f"{min(gain):+.2f} to {max(gain):+.2f} dB, average {np.mean(gain):+.2f}")
        print("columns in the picture: clean look, fluid look,", ", ".join(nets), "and the answer")
        print("share of the picture:", ", ".join(f"{p} {np.mean([w for w in q]):.1%}" for p, q in _share(items).items()))
    big = torch.cat(sheet, 1).clamp(0, 1)
    Image.fromarray((big * 255).round().byte().permute(1, 2, 0).cpu().numpy()).save(
        os.path.join(o.out, source.replace(" ", "-") + ".png"))


def _share(items):
    out = {"marked": [], "unsure": [], "still": []}
    for i in items:
        s = load([i])
        marked = (F.interpolate(s["marks"], scale_factor=4) > 0.1) & ~s["still"]
        out["marked"].append(marked.float().mean().item())
        out["unsure"].append(((F.interpolate(s["trust"], scale_factor=4) < 0.5) & ~marked & ~s["still"]).float().mean().item())
        out["still"].append(s["still"].float().mean().item())
    return out


if __name__ == "__main__":
    main()
