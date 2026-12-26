"""Trains the mixing model in several versions and compares each with today's Smooth mode.

    python train.py --pictures ../../training/screenshots --film film.mp4 --out runs

Learns from scenes made of Digimon screenshots and the first part of the film.
Tested on scenes made of Final Fantasy screenshots and the last part of the film.
Some scenes have large things that move fast, where the round 2 model could fall apart. Round 4 gives the
model two more pictures to choose from there (aside in model.py).
"""
import argparse
import os
import time

import numpy as np
import torch
import torch.nn.functional as F
from PIL import Image

import data
from astext import write
from model import ASIDE, PICTURES, Mix, aside, false_edges, fluid, saved, today
from today import GATE, smooth

# name, channels, layers, extra cost for false edges.
VERSIONS = [("c16-l2-aside", 16, 2, 0), ("c8-l2-aside-edges", 8, 2, 2),
            ("c16-l2-aside-edges", 16, 2, 2), ("c8-l2-aside", 8, 2, 0)]
BEFORE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "models", "c16-l2-mix-2.txt")
WHOLE = PICTURES + ASIDE + ("answer",)
SMALL = ("trust", "marks", "fit", "before", "differ")


def prepare(triples, device, keep_all):
    """Runs today's Smooth mode on every triple and keeps what the model needs."""
    out, skipped = [], 0
    for a, m, b in triples:
        a, m, b = (p.to(device).float() / 255 for p in (a, m, b))
        s = smooth(a, b)
        # Smooth mode shows the real picture when most can't be followed, so there is nothing to mix.
        if s["share"] > GATE or (not keep_all and s["still"].float().mean() > 0.97):
            skipped += 1
            continue
        s.update(aside(a, b, s), answer=m)
        one = {n: (s[n].clamp(0, 1) * 255).round().to(torch.uint8) for n in WHOLE}
        one.update({n: s[n].half() for n in SMALL}, still=s["still"])
        out.append(one)
    return out, skipped


def load(items, spots=None, size=0):
    """A batch: whole pictures, or squares of size pixels at the given (left, top)."""
    out = {}
    for n in WHOLE + SMALL + ("still",):
        by = 4 if n in SMALL else 1
        cut = [i[n] if spots is None else i[n][:, y // by: (y + size) // by, x // by: (x + size) // by]
               for i, (x, y) in zip(items, spots or [(0, 0)] * len(items))]
        t = torch.stack(cut)
        out[n] = t if n == "still" else t.float() / 255 if n in WHOLE else t.float()
    return out


def ssim(a, b):
    m = lambda p: F.avg_pool2d(p, 8, 4)
    ma, mb = m(a), m(b)
    va, vb, ab = m(a * a) - ma * ma, m(b * b) - mb * mb, m(a * b) - ma * mb
    return ((2 * ma * mb + 1e-4) * (2 * ab + 9e-4) / ((ma ** 2 + mb ** 2 + 1e-4) * (va + vb + 9e-4))).mean().item()


@torch.no_grad()
def score(show, items):
    """Whole picture dB and SSIM, dB only where the motion could not be trusted, false edges per million pixels."""
    rows = []
    for i in items:
        s = load([i])
        p, off = show(s).clamp(0, 1), None
        off = ((p - s["answer"]) ** 2).mean(1, keepdim=True)
        hard = ((F.interpolate(s["trust"], scale_factor=4) < 0.5) | (F.interpolate(s["marks"], scale_factor=4) > 0.1)) & ~s["still"]
        db = lambda e: -10 * np.log10(max(e, 1e-7))
        rows.append((db(off.mean().item()), ssim(p, s["answer"]),
                     db(off[hard].mean().item()) if hard.sum() > 2000 else np.nan,
                     (false_edges(p, s["answer"]) * 255 > 8).float().mean().item() * 1e6))
    return tuple(float(v) for v in np.nanmean(np.array(rows), 0))


def best_pick(s):
    """Not possible live: every pixel from whichever of the four pictures is closest to the answer."""
    p = torch.stack([s[n] for n in PICTURES])
    i = ((p - s["answer"]) ** 2).mean(2, keepdim=True).argmin(0, keepdim=True)
    return p.gather(0, i.expand(1, *p.shape[1:]))[0]


def fit(net, items, steps, batch, size, seed, edges):
    r = np.random.default_rng(seed)
    opt = torch.optim.AdamW(net.parameters(), 3e-3, weight_decay=1e-4)
    plan = torch.optim.lr_scheduler.OneCycleLR(opt, 3e-3, total_steps=steps, pct_start=max(0.05, 3 / steps))
    edge, start = 16, time.time()
    h, w = items[0]["answer"].shape[1:]
    for step in range(steps):
        pick = [items[j] for j in r.integers(len(items), size=batch)]
        # Two tries for each square: keep the one with more places that are hard to follow.
        spots = []
        for i in pick:
            tries = [(int(r.integers((w - size) // 4 + 1)) * 4, int(r.integers((h - size) // 4 + 1)) * 4) for _ in range(2)]
            worth = [(1 - i["trust"][:, y // 4: (y + size) // 4: 4, x // 4: (x + size) // 4: 4].float()).mean() for x, y in tries]
            spots.append(tries[int(worth[1] > worth[0])])
        s = load(pick, spots, size)
        turn = [d for d in (2, 3) if r.random() < 0.5]
        if turn:
            s = {n: v.flip(turn) for n, v in s.items()}
        p, t = (q[:, :, edge:-edge, edge:-edge] for q in (net(s), s["answer"]))
        soft = lambda d: torch.sqrt(d * d + 1e-6).mean()
        loss = soft(p - t) + 0.5 * (soft(p.diff(dim=2) - t.diff(dim=2)) + soft(p.diff(dim=3) - t.diff(dim=3)))
        if edges:
            loss = loss + edges * false_edges(p, t).mean()
        opt.zero_grad(set_to_none=True)
        loss.backward()
        opt.step()
        plan.step()
        if step % max(1, steps // 4) == 0:
            print(f"step {step}: {loss.item():.5f}, {time.time() - start:.0f} s", flush=True)
    print(f"done in {time.time() - start:.0f} s", flush=True)


@torch.no_grad()
def picture(net, items, path):
    """The hardest 320 x 240 piece of a few test pictures: newer, today, model, answer."""
    rows = []
    for i in items:
        s = load([i])
        worst = F.avg_pool2d(((today(s) - s["answer"]) ** 2).mean(1, keepdim=True), (240, 320), (40, 40))[0, 0]
        y, x = divmod(int(worst.argmax()), worst.shape[1])
        cut = lambda p: p[0, :, y * 40: y * 40 + 240, x * 40: x * 40 + 320]
        rows.append(torch.cat([cut(p) for p in (s["real"], today(s), net(s), s["answer"])], 2))
    p = (torch.cat(rows, 1).clamp(0, 1) * 255).round().byte().permute(1, 2, 0).cpu().numpy()
    Image.fromarray(p).save(path)


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--pictures", required=True, help="folder with one folder of screenshots per game")
    a.add_argument("--film", default="", help="a 60 fps film, or leave it out")
    a.add_argument("--film-parts", type=float, nargs=4, default=(15, 400, 420, 580), help="learn from, to, test from, to (seconds)")
    a.add_argument("--out", required=True)
    a.add_argument("--steps", type=int, default=12000)
    a.add_argument("--count", type=int, default=80, help="triples to learn from, for each source")
    a.add_argument("--fast", type=int, default=40, help="more triples to learn from, with large things that move fast")
    a.add_argument("--tests", type=int, default=16, help="triples to test on, for each source")
    a.add_argument("--batch", type=int, default=8)
    a.add_argument("--versions", type=int, default=len(VERSIONS), help="only the first few versions")
    a.add_argument("--device", default="cuda")
    o = a.parse_args()
    os.makedirs(o.out, exist_ok=True)
    torch.manual_seed(0)
    start = time.time()
    game = lambda name: os.path.join(o.pictures, name)
    with torch.no_grad():
        items, skipped = prepare(data.scenes(game("digimon-story-time-stranger"), o.count, 1, o.device), o.device, False)
        print(f"scenes to learn from: {len(items)}, left out {skipped}, {time.time() - start:.0f} s", flush=True)
        more, skipped = prepare(data.scenes(game("digimon-story-time-stranger"), o.fast, 5, o.device, True), o.device, False)
        print(f"fast scenes to learn from: {len(more)}, left out {skipped}, {time.time() - start:.0f} s", flush=True)
        items += more
        tests = {name: prepare(data.scenes(game("final-fantasy-resonance"), o.tests, seed, o.device, fast), o.device, True)[0]
                 for name, seed, fast in (("game scenes", 2, False), ("fast scenes", 6, True))}
        if o.film:
            more, skipped = prepare(data.film(o.film, *o.film_parts[:2], o.count, 3), o.device, False)
            print(f"film to learn from: {len(more)}, left out {skipped}, {time.time() - start:.0f} s", flush=True)
            items += more
            tests["film"] = prepare(data.film(o.film, *o.film_parts[2:], o.tests, 4), o.device, True)[0]
    tests = {n: t for n, t in tests.items() if t}
    if not items or not tests:
        raise SystemExit("No usable pictures were left.")
    print("to test on:", ", ".join(f"{len(t)} {n}" for n, t in tests.items()), f"{time.time() - start:.0f} s", flush=True)
    line = lambda name, where, r: f"{name:22} {where:12} {r[0]:7.2f} {r[1]:8.4f} {r[2]:11.2f} {r[3]:11.0f}"
    table = [f"{'':22} {'tested on':12} {'dB':>7} {'SSIM':>8} {'hard places':>11} {'false edges':>11}"]
    before = saved([BEFORE], o.device)
    for name, show in (("newer real picture", lambda s: s["real"]), ("clean look today", today), ("fluid look today", fluid), ("best pick (limit)", best_pick), *before.items()):
        table += [line(name, n, score(show, t)) for n, t in tests.items()]
    print("\n".join(table), flush=True)
    small = {}
    for name, channels, layers, edges in VERSIONS[: o.versions]:
        torch.manual_seed(0)
        net = Mix(channels, layers, False, True).to(o.device)
        print(f"\n=== {name}, {sum(p.numel() for p in net.parameters())} numbers", flush=True)
        fit(net, items, o.steps, o.batch, 256, 0, edges)
        results = {n: score(net, t) for n, t in tests.items()}
        table += [line(name, n, r) for n, r in results.items()]
        print("\n".join(table[-len(tests):]), flush=True)
        options = {"channels": channels, "layers": layers, "moves": False, "aside": True}
        torch.save({"options": options, "weights": net.state_dict(),
                    "unseen": results}, os.path.join(o.out, name + ".pt"))
        # Remember it with its size and its average score.
        small[name] = (channels, sum(r[0] for r in results.values()) / len(results),
                       write(name, options, {k: v.cpu().numpy() for k, v in net.state_dict().items()}))
        for n, t in tests.items():
            picture(net, t[:4], os.path.join(o.out, f"{name}-{n.replace(' ', '-')}.png"))
    best = [max((n for n in small if small[n][0] == size), key=lambda n: small[n][1]) for size in sorted({v[0] for v in small.values()})]
    rest = [small[n][2] for n in small if n not in best]
    if rest:
        print("\n##### THE OTHER MODELS, only needed if Claude asks for them #####\n" + "\n".join(rest), flush=True)
    text = "\n".join(table) + "\n\n" + "\n".join(small[n][2] for n in best)
    print("\n##### COPY FROM HERE TO THE END #####\n" + text + "\n##### END #####", flush=True)
    with open(os.path.join(o.out, "results.txt"), "w") as f:
        f.write(text + "\n")


if __name__ == "__main__":
    main()
