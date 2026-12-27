"""Why does a trained model choose wrong? Splits its error by cause, with the known answer. No training.

    python why.py --model models/c16-l2-aside-edges.txt --pictures ../../training/screenshots --fast

"Lost" is how much further off the model is than the closest of its six pictures in every 8x8 square.
"""
import argparse
import os

import numpy as np
import torch
import torch.nn.functional as F

import data
from limit import SQUARE, pick
from model import ASIDE, PICTURES, aside, false_edges, finish, fluid, full, larger, moved, other, saved
from today import GATE, smooth, spots

ALL = PICTURES + ASIDE
TILE = 32


def mean(p, by):
    return F.avg_pool2d(p, by)


def cost(p, t, by, edges=2):
    """The training loss, for every square of by pixels."""
    soft = lambda d: torch.sqrt(d * d + 1e-6).mean(1, keepdim=True)
    dy = F.pad(soft(p.diff(dim=2) - t.diff(dim=2)), (0, 0, 0, 1))
    dx = F.pad(soft(p.diff(dim=3) - t.diff(dim=3)), (0, 1, 0, 0))
    return mean(soft(p - t) + 0.5 * (dy + dx) + edges * false_edges(p, t), by)


def nearby(v, trust, roll=False):
    """Every motion the search of other() looks at. roll: the same ones from half a picture away, as useless choices."""
    h, w = v.shape[1:]
    y, x = (g.long() for g in spots(h, w, v))
    field, sure = (v.roll((h // 2, w // 2), (1, 2)), trust.roll((h // 2, w // 2), (1, 2))) if roll else (v, trust)
    for far in (4, 8, 16, 24):
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1)):
            jy, jx = (y + dy * far).clamp(0, h - 1), (x + dx * far).clamp(0, w - 1)
            yield torch.where(sure[:, jy, jx] > 0.7, field[:, jy, jx], v)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--model", required=True, nargs="+")
    p.add_argument("--pictures", required=True)
    p.add_argument("--game", default="final-fantasy-resonance")
    p.add_argument("--fast", action="store_true")
    p.add_argument("--film", default="")
    p.add_argument("--part", type=float, nargs=2, default=(420, 580))
    p.add_argument("--count", type=int, default=12)
    p.add_argument("--seed", type=int, default=2500)
    p.add_argument("--any", type=int, default=5, help="pictures for the slow test of every nearby motion")
    o = p.parse_args()
    nets, sums, whole, table, done = saved(o.model), {}, {}, {}, 0
    triples = data.film(o.film, *o.part, o.count, o.seed) if o.film else data.scenes(os.path.join(o.pictures, o.game), o.count, o.seed, "cpu", o.fast)

    def add(name, key, value):
        sums.setdefault(name, {}).setdefault(key, []).append(float(value))

    with torch.no_grad():
        for a, m, b in triples:
            a, m, b = (q.float() / 255 for q in (a, m, b))
            s = smooth(a, b)
            if s["share"] > GATE:
                continue
            done += 1
            s.update(aside(a, b, s))
            batch, t = {n: q[None] for n, q in s.items() if torch.is_tensor(q)}, m[None]
            off = lambda q: ((q - t) ** 2).mean(1, keepdim=True)
            each = torch.cat([mean(off(finish(batch, batch[n])), SQUARE) for n in ALL], 1)
            best = each.amin(1, keepdim=True)
            base = fluid(batch)
            flat, flat_cost = mean(off(base), SQUARE), cost(base, t, TILE)
            up = lambda n: mean(F.interpolate(batch[n], scale_factor=4), SQUARE)
            jump = lambda v: F.interpolate(F.max_pool2d(torch.stack([v.diff(dim=1, append=v[:, -1:]).norm(dim=0), v.diff(dim=2, append=v[:, :, -1:]).norm(dim=0)]).amax(0)[None, None], 3, 1, 1), scale_factor=4)
            # The motion aside looked up, once more, to see where it jumps.
            away = other(s["motion"], s["trust"])
            jumps = (mean((jump(away) > 8).float(), SQUARE) > 0.5) & (mean((jump(s["motion"]) > 8).float(), SQUARE) < 0.5)
            kinds = {"marked": up("marks") > 0.1, "not trusted": (up("trust") < 0.5) & (up("marks") <= 0.1),
                     "two motions nearby": up("differ") > 8 / 32, "aside motion jumps, own does not": jumps,
                     "answer near white": mean((m.amin(0) > 0.94).float()[None, None], SQUARE) > 0.5,
                     "still pixels": mean(batch["still"].float(), SQUARE) > 0.5,
                     "aside is the closest": each[:, 4:].amin(1, keepdim=True) < 0.7 * each[:, :4].amin(1, keepdim=True)}
            first = batch
            for name, net in nets.items():
                batch = net.extra(first)
                k = net.choice(batch, larger(net.small(net.look(batch))))
                show = lambda k: finish(batch, sum(k[:, i: i + 1] * batch[n] for i, n in enumerate(ALL)))
                shown = show(k)
                e, share = mean(off(shown), SQUARE), mean(k, SQUARE)
                lost, total = (e - best).clamp_min(0), e.sum()
                add(name, "lost to the closest picture, of all error", lost.sum() / total)
                harm = (e - flat).clamp_min(0)
                add(name, "worse than fluid, of all error", harm.sum() / total)
                add(name, "worse than fluid, squares", (harm > 1e-4).float().mean())
                add(name, "half of that harm sits in this share of squares", (harm.flatten().sort(descending=True).values.cumsum(0) < harm.sum() / 2).float().mean())
                most, i = share.max(1, keepdim=True)
                theirs, bad = each.gather(1, i), 1e-4
                wrong = (most > 0.6) & (theirs > 2 * best + bad)
                add(name, "lost: sure of a wrong picture", lost[wrong].sum() / lost.sum())
                add(name, "lost: mixes several", lost[most <= 0.6].sum() / lost.sum())
                add(name, "lost: sure of about the right one", lost[(most > 0.6) & ~wrong].sum() / lost.sum())
                harmed = harm > 1e-4
                add(name, "harm: a picture twice as close was there", harm[(best < e / 2) & harmed].sum() / harm.sum())
                add(name, "harm: sure of a wrong picture", harm[wrong].sum() / harm.sum())
                add(name, "harm: mixes several", harm[most <= 0.6].sum() / harm.sum())
                for i, n in enumerate(ALL):
                    add(name, f"harm: most of it is {n}", harm[share.argmax(1, keepdim=True) == i].sum() / harm.sum())
                for n, where in kinds.items():
                    add(name, f"place: {n}: squares", where.float().mean())
                    add(name, f"place: {n}: lost", lost[where].sum() / lost.sum())
                    add(name, f"place: {n}: harm", harm[where].sum() / harm.sum())
                # Does the training loss see the harm? Squares of 32 pixels that are clearly further off than the fluid look.
                worse = (mean(off(shown), TILE) - mean(off(base), TILE)) * 1.0
                clear = worse > 2e-4
                mine = cost(shown, t, TILE)
                add(name, "loss prefers the model where it is clearly worse", (worse * (mine < flat_cost))[clear].sum() / worse[clear].sum().clamp_min(1e-9))
                better = worse < -2e-4
                add(name, "loss prefers the fluid look where the model is clearly better", (worse * (mine > flat_cost))[better].sum() / worse[better].sum().clamp_max(-1e-9))
                # Rules that need no training: be less sure, or go back to the fluid look.
                tries = {"as it is": shown}
                logs = torch.log(k.clamp_min(1e-9))
                for heat in (0.5, 1.5, 2, 3):
                    tries[f"choice softened by {heat}"] = show(torch.softmax(logs / heat, 1))
                # The rule of opening on top of the trained choice: towards the newer picture where a gap opens, the older where it closes.
                gap = larger(batch["gap"][:, :1])
                for push in (1, 3, 9):
                    tries[f"gap rule, strength {push}"] = show(torch.softmax(logs + push * gap * gap.new_tensor((0, 0, 0, 0, -1, 1))[:, None, None], 1))
                # One decision at a time made right in every square, the others as the model has them.
                near = F.interpolate(each, scale_factor=SQUARE)

                def right(groups):
                    """Inside every group of pictures, all of the group's weight goes to the closest one."""
                    out = k.clone()
                    for g in groups:
                        won = F.one_hot(near[:, g].argmin(1), len(g)).permute(0, 3, 1, 2)
                        out[:, g] = k[:, g].sum(1, keepdim=True) * won
                    return show(out)
                tries["right side: older or newer (needs the answer)"] = right(([1, 2], [4, 5]))
                tries["right motion: own or the neighbour's (needs the answer)"] = right(([1, 4], [2, 5]))
                tries["right side and motion (needs the answer)"] = right(([1, 2, 4, 5],))
                tries["right side, only for the neighbour's (needs the answer)"] = right(([4, 5],))
                moves = k[:, [1, 2, 4, 5]].sum(1, keepdim=True)
                use = (near[:, [1, 2, 4, 5]].amin(1, keepdim=True) < near[:, [0, 3]].amin(1, keepdim=True)).float()
                still = k[:, [0, 3]].sum(1, keepdim=True)
                part = torch.where(torch.tensor([0, 1, 1, 0, 1, 1])[:, None, None] > 0, use / moves.clamp_min(1e-6), (1 - use) / still.clamp_min(1e-6))
                tries["right amount of blend (needs the answer)"] = show(k * part)
                # Which picture has the most weight, and which was closest, by how much was lost there.
                grid = torch.stack([torch.stack([lost[(share.argmax(1, keepdim=True) == i) & (each.argmin(1, keepdim=True) == j)].sum() for j in range(6)]) for i in range(6)])
                table[name] = table.get(name, 0) + grid / lost.sum()
                apart = lambda x, y: mean((x - y).abs().mean(1, keepdim=True), 4)
                spread = sum(mean(k[:, i: i + 1], 4) * apart(batch[n], shown) for i, n in enumerate(ALL))
                for limit in (4, 8, 16):
                    g = larger((spread * 255 / limit).clamp(0, 1))
                    tries[f"fluid where its pictures disagree by {limit}"] = finish(batch, torch.lerp(shown, base, g))
                    g = larger((apart(shown, base) * 255 / limit / 2).clamp(0, 1))
                    tries[f"half fluid where it is {2 * limit} from it"] = finish(batch, torch.lerp(shown, base, g / 2))
                tile = F.interpolate((mean(off(shown), TILE) > mean(off(base), TILE)).float(), scale_factor=TILE)
                tile = F.pad(tile, (0, t.shape[3] - tile.shape[3], 0, t.shape[2] - tile.shape[2]), mode="replicate")
                tries["fluid wherever that is closer (needs the answer)"] = torch.lerp(shown, base, tile)
                tries["closest picture in every square (needs the answer)"] = pick([finish(batch, batch[n])[0] for n in ALL], m)[None]
                for n, q in tries.items():
                    whole.setdefault(name, {}).setdefault(n, []).append((off(q).mean().item(), (false_edges(q, t) * 255 > 8).float().mean().item()))
            if done <= o.any:
                size, mine = a.shape[1:], [finish(batch, batch[n])[0] for n in ALL]
                for n, roll in (("with every nearby motion", False), ("with as many useless ones", True)):
                    top, low = pick(mine, m), None
                    for v in nearby(s["motion"], s["trust"], roll):
                        top = pick([top, *(torch.where(s["still"], b, q) for q in moved(a, b, full(v, 4, size)))], m)
                    whole.setdefault("the closest of", {}).setdefault(n, []).append((off(top[None]).mean().item(), 0))
                whole["the closest of"].setdefault("the six pictures", []).append((off(pick(mine, m)[None]).mean().item(), 0))
    print(f"{'film' if o.film else o.game + (', fast scenes' if o.fast else ', game scenes')}: {done} pictures (simulated)")
    for name, rows in sums.items():
        print(f"\n{name}")
        for key, v in rows.items():
            print(f"  {key:66}{np.nanmean(v):8.1%}")
    for name, grid in table.items():
        print(f"\n{name}: share of what is lost. Down: the picture with the most weight. Across: the closest one\n{'':12}" + "".join(f"{n:>12}" for n in ALL))
        for n, row in zip(ALL, grid / done):
            print(f"{n:12}" + "".join(f"{v.item():12.1%}" for v in row))
    for name, rows in whole.items():
        print(f"\n{name:60}{'dB':>8}{'false edges':>13}")
        for key, v in rows.items():
            v = np.array(v).mean(0)
            print(f"  {key:58}{-10 * np.log10(v[0]):8.2f}{v[1] * 1e6:13.0f}")


if __name__ == "__main__":
    main()
