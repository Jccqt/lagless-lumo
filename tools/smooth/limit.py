"""How good could a mixing model get with more pictures to choose from? No training, only the known answer.

Every 8x8 square takes the picture closest to the answer. That is not possible live: it is the most that choosing
can give. "wrong shift" adds two useless pictures, because more choices always score a little higher.

    python limit.py --model models/c16-l2-mix-3-edges.txt --pictures ../../training/screenshots --fast
"""
import argparse
import os

import numpy as np
import torch
import torch.nn.functional as F

import data
from model import ASIDE, PICTURES, aside, filled, fluid, full, middle, moved, saved
from today import GATE, smooth

SQUARE = 8


def pick(pictures, answer):
    """Every square from the picture that is closest there."""
    p = torch.stack(pictures)
    off = F.avg_pool2d(((p - answer) ** 2).mean(1, keepdim=True), SQUARE)
    i = F.interpolate(off.argmin(0, keepdim=True).float(), scale_factor=SQUARE).long()
    return p.gather(0, i.expand(1, *p.shape[1:]))[0]


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--model", required=True, nargs="+")
    a.add_argument("--pictures", required=True)
    a.add_argument("--game", default="final-fantasy-resonance")
    a.add_argument("--film", default="")
    a.add_argument("--part", type=float, nargs=2, default=(420, 580))
    a.add_argument("--fast", action="store_true")
    a.add_argument("--count", type=int, default=8)
    a.add_argument("--seed", type=int, default=700)
    o = a.parse_args()
    nets = saved(o.model)
    triples = data.film(o.film, *o.part, o.count, 21) if o.film else data.scenes(
        os.path.join(o.pictures, o.game), o.count, o.seed, "cpu", o.fast)
    rows, r = {}, torch.Generator().manual_seed(0)
    with torch.no_grad():
        for a, m, b in triples:
            a, m, b = (p.float() / 255 for p in (a, m, b))
            s = smooth(a, b)
            if s["share"] > GATE:
                continue
            size = a.shape[1:]
            v, blocks = full(s["motion"], 4, size), full(s["block"], 2, size)
            s.update(aside(a, b, s))
            wrong = v + full(torch.randn(2, size[0] // 32 + 1, size[1] // 32 + 1, generator=r) * 12, 32, size)
            now = [s[n] for n in PICTURES]
            more = {"block guess": moved(a, b, blocks), "other side": [s[n] for n in ASIDE], "wrong shift": moved(a, b, wrong)}
            batch = {n: t[None] for n, t in s.items() if torch.is_tensor(t)}
            shown = {"fluid look": fluid(batch)[0], **{n: net(batch)[0] for n, net in nets.items()}, "best of today's 4": pick(now, m)}
            for n, two in more.items():
                shown["and " + n] = pick(now + list(two), m)
            near_older, near_newer, fill, found = filled(a, b, s)
            shown["and nearest side"] = pick(now + [near_older, near_newer], m)
            shown["and nearest side, filled"] = pick(now + [fill], m)
            shown["and other and nearest side"] = pick(now + [*more["other side"], near_older, near_newer], m)
            # No network: today's pictures where the motion is trusted, the filled one or a soft mix of it where it is not.
            trust, half = full(s["trust"], 4, size), (s["older"] + s["newer"]) / 2
            sure = (trust / 0.7).clamp(0, 1)
            shown["rule: moved, blend"] = torch.lerp(s["blend"], half, sure)
            shown["rule: moved, filled"] = torch.lerp(torch.lerp(s["blend"], fill, found), half, sure)
            shown["rule: moved, half filled"] = torch.lerp(torch.lerp(s["blend"], fill, found / 2), half, sure)
            mid = middle(s["blend"], near_older, near_newer)
            shown["rule: moved, middle of nearest"] = torch.lerp(torch.lerp(s["blend"], mid, found), half, sure)
            shown["and both"] = pick(now + [*more["block guess"], *more["other side"]], m)
            hard = (F.interpolate(s["trust"][None], scale_factor=4) < 0.5) | (F.interpolate(s["marks"][None], scale_factor=4) > 0.1)
            for n, p in shown.items():
                off = ((torch.where(s["still"], b, p.clamp(0, 1)) - m) ** 2).mean(0)
                rows.setdefault(n, []).append((off.mean().item(), off[hard[0, 0]].mean().item() if hard.sum() > 2000 else np.nan))
    print(f"{'film' if o.film else 'fast scenes' if o.fast else 'game scenes'}: {len(rows['fluid look'])} pictures")
    print(f"{'':32}{'dB':>8}{'hard places':>13}")
    for n, r in rows.items():
        print(f"{n:32}" + "{:8.2f}{:13.2f}".format(*(-10 * np.log10(np.nanmean(r, 0)))))


if __name__ == "__main__":
    main()
