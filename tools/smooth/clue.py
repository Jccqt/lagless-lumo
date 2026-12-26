"""Beside a moving thing, one real picture often shows what the other has covered. Which clue knows the right one?

Compares ways to guess it, without training. 50% is a coin flip.

    python clue.py --model models/c16-l2-aside-edges.txt --pictures ../../training/screenshots --fast
"""
import argparse
import os

import torch
import torch.nn.functional as F

import data
from model import aside, bright, clues, full, hidden, larger, other, saved
from today import GATE, sample, smooth, spots


def small(p):
    return F.avg_pool2d(p[None], 4)[0]


def blur(p, by):
    return F.avg_pool2d(p[None], by, 1, by // 2, count_include_pad=False)[0] if by > 1 else p


def follows(a, b, v, u, by):
    """Moved by v, does each real picture show something that really moves by u? Then it shows the thing in the way.
    a, b: both pictures, by times smaller than full size. Returns how badly it follows u, for the older and the newer one."""
    y, x = (g + 0.5 for g in spots(*a.shape[1:], a))
    out = []
    for p, q, side in ((a, b, -1), (b, a, 1)):
        px, py = x + side * v[0] / 2 / by, y + side * v[1] / 2 / by
        out.append((sample(p, px, py) - sample(q, px - side * u[0] / by, py - side * u[1] / by)).abs().mean(0, keepdim=True))
    return out


def ways(a, b, s):
    """name -> for both pairs, a number that is above 0 where the newer picture should be right."""
    v, trust = s["motion"], s["trust"]
    away = other(v, trust)
    back = other(away, trust, v)  # the trusted motion nearby that differs most from away
    qa, qb, size = small(a), small(b), a.shape[1:]
    out = {}
    for name, here in (("local", v), ("trusted", back)):
        h = hidden(here, away, trust, v)
        out[f"motion lookup, {name}"] = (h[:1] - h[1:],) * 2
        for look in (1, 3, 5):
            pairs = []
            for go, block in ((here, away), (away, here)):
                old, new = (blur(m, look) for m in follows(qa, qb, go, block, 4))
                pairs.append(new - old)
            out[f"follows, 1/4 size, {name}, {look}x{look}"] = tuple(pairs)
        pairs = []
        for go, block in ((here, away), (away, here)):
            old, new = (blur(small(m), 3) for m in follows(a, b, full(go, 4, size), full(block, 4, size), 1))
            pairs.append(new - old)
        out[f"follows, full size, {name}, 3x3"] = tuple(pairs)
    return out


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--model", required=True)
    p.add_argument("--pictures", required=True)
    p.add_argument("--fast", action="store_true")
    p.add_argument("--film", default="")
    p.add_argument("--part", type=float, nargs=2, default=(420, 580))
    p.add_argument("--count", type=int, default=12)
    o = p.parse_args()
    (name, net), = saved([o.model]).items()
    found, truth, there = {}, ([], []), 0
    triples = data.film(o.film, *o.part, o.count, 31) if o.film else data.scenes(
        os.path.join(o.pictures, "digimon-story-time-stranger"), o.count, 900, "cpu", o.fast)
    with torch.no_grad():
        for a, m, b in triples:
            a, m, b = (q.float() / 255 for q in (a, m, b))
            s = smooth(a, b)
            if s["share"] > GATE:
                continue
            s.update(aside(a, b, s))
            batch = {n: t[None] for n, t in s.items() if torch.is_tensor(t)}
            k = F.avg_pool2d(net.choice(batch, larger(net.small(clues(batch, net.aside, net.hides)))), 4)[0]
            guess = {name: (k[2:3] - k[1:2], k[5:6] - k[4:5]), **ways(a, b, s)}
            free = small(s["still"].float()) == 0
            for i, pair in enumerate((("older", "newer"), ("aside_older", "aside_newer"))):
                miss = [small((s[n] - m).abs().mean(0, keepdim=True)) for n in pair]
                # One of the two is clearly right and the other clearly wrong.
                clear = free & (torch.minimum(*miss) < 0.03) & ((miss[0] - miss[1]).abs() > 0.08)
                truth[i].append((miss[0] > miss[1])[clear])
                for n, g in guess.items():
                    found.setdefault(n, ([], []))[i].append(g[i][clear])
    print(f"{'film' if o.film else 'fast scenes' if o.fast else 'game scenes'}, {len(truth[0])} pictures. How often the right one of the two, everywhere / on the surest half")
    print(f"{'':36}{'moved locally':>16}{'other side':>16}")
    print(f"{'places per picture':36}" + "".join(f"{sum(len(t) for t in ts) / len(ts):16.0f}" for ts in truth))
    for n, both in found.items():
        cells = []
        for g, t in zip(both, truth):
            g, t = torch.cat(g), torch.cat(t)
            right = (g > 0) == t
            sure = g.abs() >= g.abs().median()
            cells.append(f"{right.float().mean():.0%} / {right[sure].float().mean():.0%}")
        print(f"{n:36}" + "".join(f"{c:>16}" for c in cells))


if __name__ == "__main__":
    main()
