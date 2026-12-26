"""How good could a mixing model get with more pictures to choose from? No training, only the known answer.

Every 8x8 square takes the picture closest to the answer. That is not possible live: it is the most that choosing
can give. "wrong shift" adds two useless pictures, because more choices always score a little higher.

    python limit.py --model models/c16-l2-mix-3.txt --pictures ../../training/screenshots --fast
"""
import argparse
import os

import numpy as np
import torch
import torch.nn.functional as F

import data
from model import PICTURES, fluid, saved
from today import GATE, sample, smooth, spots

SQUARE = 8


def moved(a, b, v):
    """Both real pictures moved halfway by v [2,h,w], in full-size pixels."""
    y, x = (g + 0.5 for g in spots(*a.shape[1:], a))
    return sample(a, x - v[0] / 2, y - v[1] / 2), sample(b, x + v[0] / 2, y + v[1] / 2)


def full(v, by, size):
    y, x = (g + 0.5 for g in spots(*size, v))
    return sample(v, x / by, y / by)


def other(v, trust):
    """The trusted motion within 96 pixels that differs most from the motion here: the other side of an edge."""
    best, most = v.clone(), torch.full_like(v[:1], 2.0)
    h, w = v.shape[1:]
    y, x = (g.long() for g in spots(h, w, v))
    for far in (4, 8, 16, 24):
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1)):
            jy, jx = (y + dy * far).clamp(0, h - 1), (x + dx * far).clamp(0, w - 1)
            there, sure = v[:, jy, jx], trust[:, jy, jx] > 0.7
            off = (there - v).norm(dim=0, keepdim=True)
            take = sure & (off > most)
            best, most = torch.where(take, there, best), torch.where(take, off, most)
    return best


def pick(pictures, answer):
    """Every square from the picture that is closest there."""
    p = torch.stack(pictures)
    off = F.avg_pool2d(((p - answer) ** 2).mean(1, keepdim=True), SQUARE)
    i = F.interpolate(off.argmin(0, keepdim=True).float(), scale_factor=SQUARE).long()
    return p.gather(0, i.expand(1, *p.shape[1:]))[0]


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--model", required=True)
    a.add_argument("--pictures", required=True)
    a.add_argument("--film", default="")
    a.add_argument("--part", type=float, nargs=2, default=(420, 580))
    a.add_argument("--fast", action="store_true")
    a.add_argument("--count", type=int, default=8)
    a.add_argument("--seed", type=int, default=700)
    o = a.parse_args()
    (name, net), = saved([o.model]).items()
    triples = data.film(o.film, *o.part, o.count, 21) if o.film else data.scenes(
        os.path.join(o.pictures, "final-fantasy-resonance"), o.count, o.seed, "cpu", o.fast)
    rows, r = {}, torch.Generator().manual_seed(0)
    with torch.no_grad():
        for a, m, b in triples:
            a, m, b = (p.float() / 255 for p in (a, m, b))
            s = smooth(a, b)
            if s["share"] > GATE:
                continue
            size = a.shape[1:]
            v, blocks = full(s["motion"], 4, size), full(s["block"], 2, size)
            aside = full(other(s["motion"], s["trust"]), 4, size)
            wrong = v + full(torch.randn(2, size[0] // 32 + 1, size[1] // 32 + 1, generator=r) * 12, 32, size)
            now = [s[n] for n in PICTURES]
            more = {"block guess": moved(a, b, blocks), "other side": moved(a, b, aside), "wrong shift": moved(a, b, wrong)}
            batch = {n: t[None] for n, t in s.items() if torch.is_tensor(t)}
            shown = {"fluid look": fluid(batch)[0], name: net(batch)[0], "best of today's 4": pick(now, m)}
            for n, two in more.items():
                shown["and " + n] = pick(now + list(two), m)
            shown["and both"] = pick(now + [*more["block guess"], *more["other side"]], m)
            hard = (F.interpolate(s["trust"][None], scale_factor=4) < 0.5) | (F.interpolate(s["marks"][None], scale_factor=4) > 0.1)
            for n, p in shown.items():
                off = ((torch.where(s["still"], b, p.clamp(0, 1)) - m) ** 2).mean(0)
                rows.setdefault(n, []).append((off.mean().item(), off[hard[0, 0]].mean().item() if hard.sum() > 2000 else np.nan))
    print(f"{'film' if o.film else 'fast scenes' if o.fast else 'game scenes'}: {len(rows['fluid look'])} pictures")
    print(f"{'':24}{'dB':>8}{'hard places':>13}")
    for n, r in rows.items():
        print(f"{n:24}" + "{:8.2f}{:13.2f}".format(*(-10 * np.log10(np.nanmean(r, 0)))))


if __name__ == "__main__":
    main()
