"""Trains the detail model on one set of screenshots and tests it on others.

    python train.py --train DIR [DIR ...] --test DIR [DIR ...] --out model.pt

Needs numpy, pillow and torch. The test pictures are never trained on.
"""
import argparse
import os
import sys
import time

import torch
import torch.nn.functional as F

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # Python without an installer leaves this out
from data import HEIGHTS, Pairs, half_size, pictures
from model import BASES, Detail, easu, places, today, trust


def psnr(a, b):
    m = slice(8, -8)
    return (-10 * ((a - b)[..., m, m] ** 2).mean((1, 2, 3)).log10()).mean().item()


def ssim(a, b):
    a, b = a * 255, b * 255
    avg = lambda p: F.avg_pool2d(p, 8, 2)
    ma, mb = avg(a), avg(b)
    va, vb, ab = avg(a * a) - ma * ma, avg(b * b) - mb * mb, avg(a * b) - ma * mb
    return (((2 * ma * mb + 6.5) * (2 * ab + 58.5)) / ((ma * ma + mb * mb + 6.5) * (va + vb + 58.5))).mean().item()


def edges(a, b):
    """Average error in the steps between neighbours, in levels."""
    return 255 * 0.5 * (((a - b).diff(dim=-1)).abs().mean() + ((a - b).diff(dim=-2)).abs().mean()).item()


def whole(pairs):
    n, device = len(pairs.solved), pairs.solved.device
    ys = places(pairs.low[1], pairs.high[1], 0, pairs.high[1], device).expand(n, -1)
    xs = places(pairs.low[0], pairs.high[0], 0, pairs.high[0], device).expand(n, -1)
    return ys, xs


@torch.no_grad()
def test(net, sets, base_name="easu"):
    rows = {}
    for pairs in sets:
        for i in range(0, len(pairs.solved), 4):
            s = slice(i, i + 4)
            ys, xs = (p[s] for p in whole(pairs))
            solved, cap, model, truth = pairs.solved[s], pairs.captured[s], pairs.model[s], pairs.truth[s]
            base = easu(solved, ys, xs)
            keep = trust(cap, model)
            out = {"captured": cap, "today": today(cap, model, base)}
            if net:
                under = BASES[base_name](solved, ys, xs)
                out["model"] = (cap + keep * (net(solved, ys, xs, under) - cap)).clamp(0, 1)
            for name, p in out.items():
                p = (p * 255).round() / 255
                rows.setdefault(name, []).append((psnr(p, truth), ssim(p, truth), edges(p, truth)))
    return {k: [sum(c) / len(c) for c in zip(*v)] for k, v in rows.items()}


def show(title, rows):
    for name, (p, s, e) in rows.items():
        print(f"  {title:14} {name:9} {p:6.2f} dB  SSIM {s:.4f}  edges {e:.3f}", flush=True)


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--train", nargs="+", required=True)
    a.add_argument("--test", nargs="+", required=True)
    a.add_argument("--out", required=True)
    a.add_argument("--steps", type=int, default=6000)
    a.add_argument("--channels", type=int, default=8)
    a.add_argument("--layers", type=int, default=2)
    a.add_argument("--terms", type=int, default=8)
    a.add_argument("--pack", type=int, default=1, help="2: work on two by two pixels at a time")
    a.add_argument("--base", choices=sorted(BASES), default="easu", help="the enlarged picture the model corrects")
    a.add_argument("--skip", type=int, default=1, help="use every n-th drawn size, for a quick check")
    a.add_argument("--seed", type=int, default=0)
    a.add_argument("--device", default="cuda")
    o = a.parse_args()
    torch.manual_seed(o.seed)
    began = time.time()
    names, pics = pictures(o.train)
    full = half_size(pics, o.device)
    sets = [Pairs(full, h, k, o.device, 100 * i + j)
            for i, h in enumerate(HEIGHTS[:: o.skip]) for j, k in enumerate(("area", "lanczos"))]
    _, others = pictures(o.test)
    held = half_size(others, o.device)
    tests = [Pairs(held, h, k, o.device, 7) for h in (298, 346, 380) for k in ("area", "lanczos")]
    print(f"{len(names)} pictures to train on, {len(held)} to test on, {time.time() - began:.0f} s to prepare",
          flush=True)

    net = Detail(o.channels, o.layers, o.terms, o.pack).to(o.device)
    print(f"numbers in the model: {sum(p.numel() for p in net.parameters())}, cost {net.cost():.0f}")
    best = torch.optim.Adam(net.parameters(), 3e-3)
    plan = torch.optim.lr_scheduler.OneCycleLR(best, 3e-3, o.steps, pct_start=0.05)
    size, batch, margin = 64, 24, 6
    for step in range(o.steps):
        pairs = sets[torch.randint(len(sets), ()).item()]
        (lw, lh), (hw, hh) = pairs.low, pairs.high
        n = torch.randint(len(full), (batch,), device=o.device)
        y = torch.randint(hh - size, (batch, 1), device=o.device) + torch.arange(size, device=o.device)
        x = torch.randint(hw - size, (batch, 1), device=o.device) + torch.arange(size, device=o.device)
        cut = lambda p, yy, xx: p[n, 0][torch.arange(batch, device=o.device)[:, None, None],
                                        yy[:, :, None], xx[:, None, :]][:, None]
        truth, cap, model = (cut(p, y, x) for p in (pairs.truth, pairs.captured, pairs.model))
        py, px = (y + 0.5) * lh / hh - 0.5, (x + 0.5) * lw / hw - 0.5
        span = int(size * 389 / 540) + 2 * margin + 2
        sy, sx = py[:, :1].floor().long() - margin, px[:, :1].floor().long() - margin
        ry = (sy + torch.arange(span, device=o.device)).clamp(0, lh - 1)
        rx = (sx + torch.arange(span, device=o.device)).clamp(0, lw - 1)
        small = cut(pairs.solved, ry, rx)
        if step % 2:  # turned and mirrored pictures are as good as new ones
            small, truth, cap, model = (p.transpose(-1, -2) for p in (small, truth, cap, model))
            ys, xs = px - sx, py - sy
        else:
            ys, xs = py - sy, px - sx
        got = cap + trust(cap, model) * (net(small, ys, xs, BASES[o.base](small, ys, xs)) - cap)
        miss = got - truth
        loss = (miss ** 2 + 1e-6).sqrt().mean() + 0.5 * (miss.diff(dim=-1).abs().mean() + miss.diff(dim=-2).abs().mean())
        best.zero_grad(set_to_none=True)
        loss.backward()
        best.step()
        plan.step()
        if step % max(1000, o.steps // 6) == 0:
            print(f"step {step}: {loss.item():.5f}, {time.time() - began:.0f} s", flush=True)
    seen, unseen = test(net, sets[:: len(sets) // 3], o.base), test(net, tests, o.base)
    show("trained on", seen)
    show("never seen", unseen)
    torch.save({"options": vars(o), "weights": {k: v.cpu() for k, v in net.state_dict().items()},
                "seen": seen, "unseen": unseen, "cost": net.cost()}, o.out)
    print(f"done in {time.time() - began:.0f} s", flush=True)


if __name__ == "__main__":
    main()
