"""The mixing model: decides, place by place, which picture Smooth mode should trust."""
import os

import torch
import torch.nn as nn
import torch.nn.functional as F

from astext import read
from today import sample, spots

PICTURES = ("blend", "older", "newer", "real")
ASIDE = ("aside_older", "aside_newer")  # the same two, moved like the other side of a nearby edge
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


def hidden(v, away, trust, field=None):
    """Which real picture has this spot covered by the thing beside it?
    Looks up the motion half the difference between the two motions away, on both sides: 1 is the motion here, -1 the
    motion away. First minus second: above 0, the older picture has it covered. Below 0, the newer one has."""
    field = v if field is None else field
    h, w = v.shape[1:]
    y, x = (g + 0.5 for g in spots(h, w, v))
    apart = v - away
    size = (apart * apart).sum(0, keepdim=True)
    out = []
    for side in (1, -1):
        px, py = x + side * apart[0] / 8, y + side * apart[1] / 8
        like = (((sample(field, px, py) - away) * apart).sum(0, keepdim=True) / size.clamp(min=1)).clamp(0, 1)
        out.append((2 * like - 1) * sample(trust, px, py) * (size > 4))
    return torch.cat(out)


def aside(a, b, s):
    """Two more pictures to choose from. Around a moving character, the background follows the motion a bit further out."""
    v = other(s["motion"], s["trust"])
    older, newer = moved(a, b, full(v, 4, a.shape[1:]))
    return {"aside_older": older, "aside_newer": newer, "hidden": hidden(s["motion"], v, s["trust"]), "differ": ((v - s["motion"]).norm(dim=0, keepdim=True) / 32).clamp(0, 2)}


def clues(s, more=False, hides=False):
    """What the model looks at, at 1/4 size. s holds batches of today.smooth's results. more: with the pictures of aside.
    hides: with what is covered in which picture."""
    small = lambda name: F.avg_pool2d(bright(s[name]), 4)
    blend, older, newer, real = (small(n) for n in PICTURES)
    apart = F.avg_pool2d(bright((s["older"] - s["newer"]).abs()), 4)
    seen = [blend - 0.5, older - blend, newer - blend, real - blend, s["before"] - blend,
            apart, s["trust"], s["marks"], (s["fit"] / 64).clamp(0, 2)]
    if more:
        seen += [small(n) - blend for n in ASIDE]
        seen += [F.avg_pool2d(bright((s[ASIDE[0]] - s[ASIDE[1]]).abs()), 4), s["differ"]]
    if hides:
        seen.append(s["hidden"])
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


RULES = {
    "moved everywhere": rule(lambda trust, blend, half, older, newer: half),
    "blend if no trust": rule(lambda trust, blend, half, older, newer: torch.lerp(blend, half, (trust * 4).clamp(0, 1))),
    "at least half moved": rule(lambda trust, blend, half, older, newer: torch.lerp(blend, half, (1 + trust) / 2)),
    "middle one": rule(lambda trust, blend, half, older, newer: middle(blend, older, newer)),
    "middle if no trust": rule(lambda trust, blend, half, older, newer: torch.lerp(middle(blend, older, newer), half, trust)),
}


class Mix(nn.Module):
    """A few small layers at 1/4 size. They change how much each picture counts and,
    with moves, shift the older and newer one by up to 8 pixels. With aside, there are
    two more pictures to choose from. hides adds the clue of hidden, and wide makes
    every layer look further out. It can only show what the real pictures hold, and before training it does what the app does today."""

    def __init__(self, channels=16, layers=2, moves=True, aside=False, hides=False, wide=False):
        super().__init__()
        conv = lambda a, b, far=1: nn.Conv2d(a, b, 3, padding=far, dilation=far, padding_mode="replicate")
        assert not (moves and aside) and (aside or not hides)
        self.moves, self.aside, self.hides = moves, aside, hides
        self.first = conv(CLUES + 4 * aside + 2 * hides, channels)
        self.mid = nn.ModuleList(conv(channels, channels, 2 ** (i + 1) if wide else 1) for i in range(layers))
        self.last = conv(channels, 8 if moves else 6 if aside else 4)
        nn.init.zeros_(self.last.weight)
        nn.init.zeros_(self.last.bias)

    def small(self, seen):
        """The network itself, at 1/4 size: from clues to changes."""
        f = F.relu(self.first(seen))
        for conv in self.mid:
            f = F.relu(conv(f)) + f
        return self.last(f)

    def choice(self, s, out):
        """How much every picture counts at every pixel, from the network's changes at full size."""
        share = shares(s)
        if self.aside:
            share = torch.cat([share, torch.zeros_like(share[:, :2])], 1)
        return torch.softmax(torch.log(share + 1e-3) + out[:, :share.shape[1]], 1)

    def forward(self, s, small=None):
        """small: changes worked out elsewhere, to compare the app's shaders with this."""
        out = larger(self.small(clues(s, self.aside, self.hides)) if small is None else small)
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
        k = self.choice(s, out)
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
