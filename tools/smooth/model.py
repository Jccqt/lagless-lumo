"""The mixing model: decides, place by place, which picture Smooth mode should trust."""
import math
import os

import torch
import torch.nn as nn
import torch.nn.functional as F

from astext import read
from today import sample, shrink, spots

PICTURES = ("blend", "older", "newer", "real")
ASIDE = ("aside_older", "aside_newer")  # the same two, moved like the other side of a nearby edge
NEAR = ("near_older", "near_newer")  # and moved like the nearest place where the motion can be trusted
CLUES = 9


def bright(p):
    return p[:, :1] * 0.2126 + p[:, 1:2] * 0.7152 + p[:, 2:3] * 0.0722


def steps(p):
    """How strong the edges are at each pixel."""
    b = F.pad(bright(p), (0, 1, 0, 1), mode="replicate")
    return (b[:, :, :-1, 1:] - b[:, :, :-1, :-1]).abs() + (b[:, :, 1:, :-1] - b[:, :, :-1, :-1]).abs()


def false_edges(p, answer):
    """How much stronger each edge is than any the answer has within two pixels. Broken-up pieces show up here."""
    return F.relu(steps(p) - F.max_pool2d(steps(answer), 5, 1, 2))


def moved(a, b, v):
    """Both real pictures moved halfway by v [2,h,w], in full-size pixels."""
    y, x = (g + 0.5 for g in spots(*a.shape[1:], a))
    return sample(a, x - v[0] / 2, y - v[1] / 2), sample(b, x + v[0] / 2, y + v[1] / 2)


def full(v, by, size):
    y, x = (g + 0.5 for g in spots(*size, v))
    return sample(v, x / by, y / by)


def other(v, trust, field=None):
    """The trusted motion within 96 pixels that differs most from v: the other side of an edge.
    field: where to look for motions, when that is not v itself."""
    field = v if field is None else field
    best, most = v.clone(), torch.full_like(v[:1], 2.0)
    h, w = v.shape[1:]
    y, x = (g.long() for g in spots(h, w, v))
    for far in (4, 8, 16, 24):
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1)):
            jy, jx = (y + dy * far).clamp(0, h - 1), (x + dx * far).clamp(0, w - 1)
            there, sure = field[:, jy, jx], trust[:, jy, jx] > 0.7
            off = (there - v).norm(dim=0, keepdim=True)
            take = sure & (off > most)
            best, most = torch.where(take, there, best), torch.where(take, off, most)
    return best


def opening(v, trust, how="near"):
    """Do the motions on both sides of here pull apart? Above 0: a gap opens, and only the newer picture shows what appears in
    it. Below 0: it closes, and only the older picture still shows what gets covered. In full-size pixels.
    how: which pair of opposite places counts: the near ones most, or only the one that differs most."""
    h, w = v.shape[1:]
    y, x = (g.long() for g in spots(h, w, v))
    total, weight, most = torch.zeros_like(v[:1]), torch.zeros_like(v[:1]), torch.zeros_like(v[:1])
    for far in (4, 8, 16, 24):
        for dx, dy in ((1, 0), (0, 1), (1, 1), (1, -1)):
            at = lambda f, side: f[:, (y + side * dy * far).clamp(0, h - 1), (x + side * dx * far).clamp(0, w - 1)]
            sure = (at(trust, 1) > 0.7) & (at(trust, -1) > 0.7)
            apart = at(v, 1) - at(v, -1)
            apart = (apart[:1] * dx + apart[1:] * dy) / (dx * dx + dy * dy) ** 0.5
            total, weight = total + sure * apart / far, weight + sure / far
            most = torch.where(sure & (apart.abs() > most.abs()), apart, most)
    return total / weight.clamp_min(1e-6) if how == "near" else most


RINGS = (1, 2, 4, 6, 9, 12, 16, 20, 24)  # how far to look, in 1/4-size pixels


def nearest(v, trust, rings=RINGS, ways=8, sure=0.7):
    """The nearest motion that can be trusted, within 96 pixels, and 1 where there is one. A moving edge leaves a strip that can't be
    followed, from where the edge was to where it will be. Halfway in time the edge is in the middle of that strip,
    so every place in it belongs to the side it is closer to, whichever of the two is in front."""
    h, w = v.shape[1:]
    y, x = (g.long() for g in spots(h, w, v))
    best, found = v.clone(), (trust > sure).float()
    for far in rings:
        ring, most = best.clone(), torch.zeros_like(trust)
        for i in range(ways):
            turn = 2 * math.pi * i / ways
            dx, dy = round(far * math.cos(turn)), round(far * math.sin(turn))
            jy, jx = (y + dy).clamp(0, h - 1), (x + dx).clamp(0, w - 1)
            there = trust[:, jy, jx]
            take = (there > sure) & (there > most)
            ring, most = torch.where(take, v[:, jy, jx], ring), torch.where(take, there, most)
        new = (found == 0) & (most > 0)
        best, found = torch.where(new, ring, best), torch.where(new, 1.0, found)
    return best, found


def fill(s):
    """The two pictures of NEAR as one, without a network: from the newer one where a gap opens, the older one where it closes.
    Then the same the wrong way around. 8 pixels of gap are enough to choose only one."""
    side = (larger(s["gap"][:, :1]) * 4).clamp(-1, 1) / 2 + 0.5
    return torch.lerp(s[NEAR[0]], s[NEAR[1]], side), torch.lerp(s[NEAR[1]], s[NEAR[0]], side)


def follows(a, b, v, u, by):
    """Moved by v, does each real picture show something that moves by u instead? a and b are by times smaller than full size.
    Returns how far off that is for the older and the newer one: close to 0 where it does."""
    y, x = (g + 0.5 for g in spots(*a.shape[1:], a))
    out = []
    for p, q, side in ((a, b, -1), (b, a, 1)):
        px, py = x + side * v[0] / 2 / by, y + side * v[1] / 2 / by
        out.append((sample(p, px, py) - sample(q, px - side * u[0] / by, py - side * u[1] / by)).abs().mean(0, keepdim=True))
    return out


def covers(a, b, v, away, mover):
    """Beside a moving thing, one real picture often shows what the other has covered. This tells the two apart:
    both numbers for the pictures of aside, and the difference for the older and newer one. mover: the trusted motion
    nearby that differs most from away. The motion right here, v, is often a poor guess beside an edge."""
    a, b = shrink(a, 4), shrink(b, 4)
    older, newer = follows(a, b, v, away, 4)
    return torch.cat([*follows(a, b, away, mover, 4), newer - older])


def aside(a, b, s):
    """Two more pictures to choose from. Around a moving character, the background follows the motion a bit further out."""
    v = other(s["motion"], s["trust"])
    older, newer = moved(a, b, full(v, 4, a.shape[1:]))
    near, _ = nearest(s["motion"], s["trust"])
    near_older, near_newer = moved(a, b, full(near, 4, a.shape[1:]))
    return {"aside_older": older, "aside_newer": newer, "near_older": near_older, "near_newer": near_newer,
            "near_differ": ((near - s["motion"]).norm(dim=0, keepdim=True) / 32).clamp(0, 2), "covers": covers(a, b, s["motion"], v, other(v, s["trust"], s["motion"])),
            "gap": torch.cat([opening(s["motion"], s["trust"], how) for how in ("near", "most")]).div(32).clamp(-2, 2),
            "differ": ((v - s["motion"]).norm(dim=0, keepdim=True) / 32).clamp(0, 2)}


def clues(s, more=False, covers=False, gap=False):
    """What the model looks at, at 1/4 size. s holds batches of today.smooth's results. more: with the pictures of aside.
    covers: with the clue of covers. gap: with the clue of opening."""
    small = lambda name: F.avg_pool2d(bright(s[name]), 4)
    blend, older, newer, real = (small(n) for n in PICTURES)
    apart = F.avg_pool2d(bright((s["older"] - s["newer"]).abs()), 4)
    seen = [blend - 0.5, older - blend, newer - blend, real - blend, s["before"] - blend,
            apart, s["trust"], s["marks"], (s["fit"] / 64).clamp(0, 2)]
    if more:
        seen += [small(n) - blend for n in ASIDE]
        seen += [F.avg_pool2d(bright((s[ASIDE[0]] - s[ASIDE[1]]).abs()), 4), s["differ"]]
    if covers:
        seen.append(s["covers"])
    if gap:
        seen.append(s["gap"])
    return torch.cat(seen, 1)


def larger(p):
    return F.interpolate(p, scale_factor=4, mode="bilinear", align_corners=False)


def shares(s):
    """How much today's Smooth mode takes from each of the four pictures."""
    trust, marks = larger(s["trust"]), F.interpolate(s["marks"], scale_factor=4)
    left = 1 - marks
    return torch.cat([(1 - trust) * left, trust * left / 2, trust * left / 2, marks], 1)


def finish(s, picture):
    return torch.where(s["still"], s["real"], picture)


def today(s):
    k = shares(s)
    return finish(s, sum(k[:, i: i + 1] * s[n] for i, n in enumerate(PICTURES)))


def fluid(s):
    """The fluid look: as today, but marked places keep the soft blend."""
    return today({**s, "marks": torch.zeros_like(s["marks"])})


def rule(how):
    """A look without a network. how gets the trust and the pictures, and returns the mix."""
    def look(s):
        half = (s["older"] + s["newer"]) / 2
        return finish(s, how(larger(s["trust"]), s["blend"], half, s["older"], s["newer"]))
    return look


def middle(blend, older, newer):
    """The middle one of the three, for each colour."""
    return torch.maximum(torch.minimum(older, newer), torch.minimum(torch.maximum(older, newer), blend))


def strips(s):
    """Beside moving edges, the middle one of the soft blend and the two pictures of NEAR. No network."""
    half = (s["older"] + s["newer"]) / 2
    return finish(s, torch.lerp(middle(s["blend"], s[NEAR[0]], s[NEAR[1]]), half, (larger(s["trust"]) / 0.7).clamp(0, 1)))


def strips_filled(s):
    """The same with half the soft blend and half the picture of fill."""
    half = (s["older"] + s["newer"]) / 2
    return finish(s, torch.lerp((s["blend"] + fill(s)[0]) / 2, half, (larger(s["trust"]) / 0.7).clamp(0, 1)))


RULES = {
    "moved everywhere": rule(lambda trust, blend, half, older, newer: half),
    "blend if no trust": rule(lambda trust, blend, half, older, newer: torch.lerp(blend, half, (trust * 4).clamp(0, 1))),
    "at least half moved": rule(lambda trust, blend, half, older, newer: torch.lerp(blend, half, (1 + trust) / 2)),
    "middle one": rule(lambda trust, blend, half, older, newer: middle(blend, older, newer)),
    "middle if no trust": rule(lambda trust, blend, half, older, newer: torch.lerp(middle(blend, older, newer), half, trust)),
    "nearest motion": strips,
    "nearest motion, filled": strips_filled,
}


class Mix(nn.Module):
    """A few small layers at 1/4 size. They change how much each picture counts and,
    with moves, shift the older and newer one by up to 8 pixels. With aside, there are
    two more pictures to choose from. covers and gap add the clues of those names, and wide makes
    every layer look further out. near takes the pictures of NEAR instead: "pair" as they are, "fill" as fill makes them. start: before
    training, the extra pictures already count as much as the blend where the motion can't be trusted. It can only show what the real pictures hold, and before training it does what the app does today, except with start."""

    def __init__(self, channels=16, layers=2, moves=True, aside=False, covers=False, wide=False, gap=False, near="", start=False):
        super().__init__()
        conv = lambda a, b, far=1: nn.Conv2d(a, b, 3, padding=far, dilation=far, padding_mode="replicate")
        assert not (moves and aside) and (aside or not (covers or gap or near or start))
        self.moves, self.aside, self.covers, self.gap, self.near, self.start = moves, aside, covers, gap, near, start
        self.first = conv(CLUES + 4 * aside + 3 * covers + 2 * gap, channels)
        self.mid = nn.ModuleList(conv(channels, channels, 2 ** (i + 1) if wide else 1) for i in range(layers))
        self.last = conv(channels, 8 if moves else 6 if aside else 4)
        nn.init.zeros_(self.last.weight)
        nn.init.zeros_(self.last.bias)

    def extra(self, s):
        """s with the two extra pictures this model uses."""
        if not self.near:
            return s
        two = fill(s) if self.near == "fill" else [s[n] for n in NEAR]
        return {**s, **dict(zip(ASIDE, two)), "differ": s["near_differ"]}

    def look(self, s):
        """The clues this model uses, from the result of extra."""
        return clues(s, self.aside, self.covers, self.gap)

    def small(self, seen):
        """The network itself, at 1/4 size: from clues to changes."""
        f = F.relu(self.first(seen))
        for conv in self.mid:
            f = F.relu(conv(f)) + f
        return self.last(f)

    def choice(self, s, out):
        """How much every picture counts at every pixel, from the network's changes at full size."""
        share = shares(s)
        if self.start:
            sure = (larger(s["trust"]) / 0.7).clamp(0, 1)
            half, rest = sure / 2, (1 - sure) / 2
            two = (rest, 0 * rest) if self.near == "fill" else (rest / 2, rest / 2)
            share = torch.cat([rest, half, half, 0 * rest, *two], 1)
        elif self.aside:
            share = torch.cat([share, torch.zeros_like(share[:, :2])], 1)
        return torch.softmax(torch.log(share + 1e-3) + out[:, :share.shape[1]], 1)

    def parts(self, s, small=None):
        """How much every picture counts at every pixel, and those pictures."""
        s = self.extra(s)
        out = larger(self.small(self.look(s)) if small is None else small)
        pictures = [s[n] for n in PICTURES]
        if self.moves:
            _, _, h, w = out.shape
            y, x = torch.meshgrid(torch.arange(h, device=out.device) + 0.5, torch.arange(w, device=out.device) + 0.5,
                                  indexing="ij")
            shift = 8 * torch.tanh(out[:, 4:] / 8)
            for i, d in ((1, shift[:, :2]), (2, shift[:, 2:])):
                grid = torch.stack([2 * (x + d[:, 0]) / w - 1, 2 * (y + d[:, 1]) / h - 1], -1)
                pictures[i] = F.grid_sample(pictures[i], grid, padding_mode="border", align_corners=False)
        if self.aside:
            pictures += [s[n] for n in ASIDE]
        return self.choice(s, out), pictures

    def forward(self, s, small=None):
        """small: changes worked out elsewhere, to compare the app's shaders with this."""
        k, pictures = self.parts(s, small)
        return finish(s, sum(k[:, i: i + 1] * p for i, p in enumerate(pictures)))


def saved(paths, device="cpu"):
    """file name -> trained model, for every text file with one model in it."""
    out = {}
    for path in paths:
        with open(path, encoding="utf-8") as f:
            (options, weights), = read(f.read()).values()
        net = Mix(**options).to(device)
        net.load_state_dict({k: torch.from_numpy(v) for k, v in weights.items()})
        out[os.path.splitext(os.path.basename(path))[0]] = net
    return out
