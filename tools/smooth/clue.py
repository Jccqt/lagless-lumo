"""Beside a moving thing, one real picture often shows what the other has covered. Which clue knows the right one?

Compares ways to guess it, without training. 50% is a coin flip. Far below 50% is as good as far above it: a network can
learn to turn a clue around. "needed" counts only places where the pair beats every other picture.

    python clue.py --model models/c16-l2-aside-edges.txt --pictures ../../training/screenshots --fast
"""
import argparse
import os

import torch
import torch.nn.functional as F

import data
from model import ASIDE, PICTURES, aside, clues, follows, full, larger, opening, other, saved
from today import GATE, sample, smooth, spots


def small(p):
    return F.avg_pool2d(p[None], 4)[0]


def blur(p, by):
    return F.avg_pool2d(p[None], by, 1, by // 2, count_include_pad=False)[0] if by > 1 else p


def towards(v, trust, mover):
    """Which way the nearby mover lies: the mean direction to trusted places that move like it, the nearest counting most."""
    h, w = v.shape[1:]
    y, x = (g.long() for g in spots(h, w, v))
    to = torch.zeros_like(v)
    for far in (4, 8, 16, 24):
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1)):
            jy, jx = (y + dy * far).clamp(0, h - 1), (x + dx * far).clamp(0, w - 1)
            like = ((v[:, jy, jx] - mover).norm(dim=0, keepdim=True) < 4) & (trust[:, jy, jx] > 0.7)
            to = to + like * v.new_tensor([dx, dy])[:, None, None] / (dx * dx + dy * dy) ** 0.5 / far
    return to


def leaves(v, trust, own, mover):
    """Above 0 where the mover goes away from here, so that only the newer picture shows this place. Below 0 where it comes closer."""
    to = towards(v, trust, mover)
    return ((mover - own) * to).sum(0, keepdim=True) / to.norm(dim=0, keepdim=True).clamp_min(1e-6)


def fields(s, own, mover):
    """The same question put to the two motion fields: whose place there moves like the mover, and whose moves like own?"""
    h, w = own.shape[1:]
    y, x = (g + 0.5 for g in spots(h, w, own))
    old = sample(s["forth"], x - own[0] / 8, y - own[1] / 8)
    new = -sample(s["back"], x + own[0] / 8, y + own[1] / 8)
    far = lambda p, q: (p - q).norm(dim=0, keepdim=True)
    taken = far(new, mover) - far(old, mover)
    kept = far(old, own) - far(new, own)
    return taken, kept, taken + kept


def ways(a, b, s):
    """name -> for both pairs, a number that says how much better the newer picture follows the motion of the pair's other side."""
    v, trust = s["motion"], s["trust"]
    away = other(v, trust)
    back = other(away, trust, v)  # the trusted motion nearby that differs most from away
    qa, qb, size = small(a), small(b), a.shape[1:]
    out = {}
    for name, here in (("local", v), ("trusted", back)):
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
    pairs = ((back, away), (away, back))
    out["which way the mover goes"] = tuple(leaves(v, trust, own, mover) for own, mover in pairs)
    for i, n in enumerate(("mover", "own", "both")):
        out[f"motion fields, {n}"] = tuple(fields(s, own, mover)[i] for own, mover in pairs)
    for how in ("near", "most"):
        out[f"gap opens, {how}"] = (opening(v, trust, how),) * 2
    unit = lambda g: g / g.abs().median().clamp_min(1e-6)
    way, field, look = (out[n] for n in ("which way the mover goes", "motion fields, both", "follows, 1/4 size, trusted, 5x5"))
    mix = lambda *all: tuple(sum(unit(g).clamp(-3, 3) for g in one) for one in zip(*all))
    gap = out["gap opens, most"]
    out["gap and way"], out["gap and fields"], out["gap and follows"] = mix(gap, way), mix(gap, field), mix(gap, look)
    return out


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--model", required=True)
    p.add_argument("--pictures", required=True)
    p.add_argument("--fast", action="store_true")
    p.add_argument("--needed", action="store_true")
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
            k = F.avg_pool2d(net.choice(batch, larger(net.small(clues(batch, net.aside, net.covers)))), 4)[0]
            guess = {name: (k[2:3] - k[1:2], k[5:6] - k[4:5]), **ways(a, b, s)}
            free = small(s["still"].float()) == 0
            for i, pair in enumerate((("older", "newer"), ("aside_older", "aside_newer"))):
                miss = [small((s[n] - m).abs().mean(0, keepdim=True)) for n in pair]
                # One of the two is clearly right and the other clearly wrong.
                clear = free & (torch.minimum(*miss) < 0.03) & ((miss[0] - miss[1]).abs() > 0.08)
                rest = torch.stack([small((s[n] - m).abs().mean(0, keepdim=True)) for n in PICTURES + ASIDE if n not in pair]).amin(0)
                if o.needed:
                    clear &= torch.minimum(*miss) < rest - 0.03
                truth[i].append((miss[0] > miss[1])[clear])
                for n, g in guess.items():
                    found.setdefault(n, ([], []))[i].append(g[i][clear])
    print(f"{'film' if o.film else 'fast scenes' if o.fast else 'game scenes'}, {len(truth[0])} pictures{', only where needed' if o.needed else ''}. How often the right one of the two, everywhere / on the surest half")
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
