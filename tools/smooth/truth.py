"""How much would a perfect motion search gain? No training, only made-up scenes, where the true motion is known.

Every look and model works twice: with the motion Smooth mode finds today, and with the true motion. The models learned with today's
motion, so what they gain here is the least a better search could give them after training again.

    python truth.py --model models/c16-fill-start-mixed.txt --pictures ../../training/screenshots --fast
"""
import argparse
import os
import random

import numpy as np
import torch
import torch.nn.functional as F

import data
from limit import pick
from model import ASIDE, NEAR, PICTURES, RULES, aside, false_edges, fill, fluid, moved, saved
from today import GATE, LOOK, around, luma, sample, shrink, smooth, spots


def perfect(a, b, s, v, sharp):
    """s with the true motion v [2,h,w] in the place of the one found. It is still kept at 1/4 size, as in the app, and trusted where both
    pictures look alike. sharp: the two moved pictures follow the true motion of every pixel instead."""
    small = v[:, 2::4, 2::4]
    y, x = (g + 0.5 for g in spots(*small.shape[1:], small))
    hx, hy = small[0] / 8, small[1] / 8
    off = (sample(s["before"], x - hx, y - hy) - sample(shrink(luma(b), 4), x + hx, y + hy)).abs() * 255
    trust = around(around(torch.exp(-around(off, 1, "mean") / LOOK), 1, "min"), 2, "mean")
    fy, fx = (g + 0.5 for g in spots(*a.shape[1:], a))
    older, newer = moved(a, b, v if sharp else sample(small, fx / 4, fy / 4))
    s = {**s, "motion": small, "trust": trust, "older": older, "newer": newer}
    return {**s, **aside(a, b, s)}


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--model", required=True, nargs="+")
    a.add_argument("--pictures", required=True)
    a.add_argument("--game", default="final-fantasy-resonance")
    a.add_argument("--fast", action="store_true")
    a.add_argument("--count", type=int, default=12)
    a.add_argument("--seed", type=int, default=5012)
    o = a.parse_args()
    nets, shots, r = saved(o.model), data.screenshots(os.path.join(o.pictures, o.game)), random.Random(o.seed)
    looks = {"fluid look": fluid, "nearest motion": RULES["nearest motion"], **nets}
    rows, wrong, used = {}, [], 0
    with torch.no_grad():
        for _ in range(o.count):
            *three, v = data.scene(shots, r, "cpu", fast=o.fast, motion=True)
            a, m, b = (p.float() / 255 for p in three)
            s = smooth(a, b)
            if s["share"] > GATE:
                continue
            used += 1
            hard = ((F.interpolate(s["trust"][None], scale_factor=4) < 0.5) | (F.interpolate(s["marks"][None], scale_factor=4) > 0.1))[0, 0]
            # How far from its true place the motion puts things in the made-up picture: half the error of the whole step.
            far = (s["motion"] - v[:, 2::4, 2::4]).norm(dim=0) / 2
            sure = s["trust"][0] > 0.7
            wrong.append([(far[k] > limit).float().mean().item() for k in (torch.ones_like(sure), sure, ~sure) for limit in (1, 4, 16)] + [(~sure).float().mean().item()])
            kinds = {"found today": {**s, **aside(a, b, s)}, "true motion": perfect(a, b, s, v, False), "true, every pixel": perfect(a, b, s, v, True)}
            for kind, q in kinds.items():
                batch = {n: t[None] for n, t in q.items() if torch.is_tensor(t)}
                shown = {n: look(batch)[0].clamp(0, 1) for n, look in looks.items()}
                shown["best pick (limit)"] = torch.where(q["still"], b, pick([q[n] for n in (*PICTURES, *ASIDE, *NEAR)] + [fill(batch)[0][0]], m))
                for n, p in shown.items():
                    off = ((p - m) ** 2).mean(0)
                    rows.setdefault((n, kind), []).append((off.mean().item(), off[hard].mean().item() if hard.sum() > 2000 else np.nan, off[~hard].mean().item(),
                                                          (false_edges(p[None], m[None]) * 255 > 8).float().mean().item()))
    print(f"{'fast scenes' if o.fast else 'game scenes'}: {used} pictures")
    w = np.nanmean(np.array(wrong), 0)
    print(f"{w[9]:.1%} of the picture has motion that is not trusted. Things end up in the wrong place by more than")
    print(f"{'':28}{'1 pixel':>10}{'4 pixels':>10}{'16 pixels':>10}")
    for i, n in enumerate(("everywhere", "where it is trusted", "where it is not")):
        print(f"{n:28}" + "".join(f"{k:10.1%}" for k in w[3 * i: 3 * i + 3]))
    print(f"{'':28}{'motion':20}{'dB':>8}{'hard places':>13}{'the rest':>10}{'false edges':>13}")
    for (n, kind), q in rows.items():
        q = np.array(q)
        db = -10 * np.log10(np.nanmean(q[:, :3], 0))
        print(f"{n:28}{kind:20}" + "{:8.2f}{:13.2f}{:10.2f}".format(*db) + f"{q[:, 3].mean() * 1e6:13.0f}")


if __name__ == "__main__":
    main()
