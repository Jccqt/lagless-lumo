"""Trains the mixing model in several versions and compares each with today's Smooth mode.

    python train.py --pictures ../../training/screenshots --film film.mp4 --games shofo --out runs

Learns from scenes made of Digimon screenshots, the first part of the film, and recorded gameplay.
Tested on scenes made of Final Fantasy screenshots, the last part of the film, and four games it never learns from.
Round 7 asked whether real gameplay helps: every design learned from made-up scenes and film, from gameplay, and from half of each.
Round 8 asks whether another cost makes the model choose better. It learns from half of each, as the winners of round 7 did.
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
from model import ASIDE, NEAR, PICTURES, RULES, Mix, aside, false_edges, finish, fluid, saved, today
from today import GATE, smooth

# How many channels, then: the extra picture of fill in model.py, counting from the start. real: learns only from recorded gameplay.
# mixed: half of every step is gameplay. again: another start, to see how much is luck. choose and lpips add a cost, see fit.
# Other parts a name can have are in main. The most useful ones come first, in case a run stops early.
ROUNDS = {7: [f"c{size}-fill-start{learn}{again}" for again in ("", "-again") for learn in ("-mixed", "-real", "") for size in (16, 8)],
          8: [f"c{size}-fill-start-mixed{cost}{again}" for again in ("", "-again") for cost in ("-choose-lpips", "-choose", "-lpips") for size in (16, 8)]}
VERSIONS = ROUNDS[max(ROUNDS)]
EDGES, CHOOSE, LPIPS = 2, 1, 0.1
PIECE, PIECES = 384, 3  # to learn from: this many squares of this size from every triple, so many more triples fit
BEFORE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "models")
WHOLE = PICTURES + ASIDE + NEAR + ("answer",)
EARLIER = {"round 4": "c16-l2-aside-edges", "round 6": "c16-fill-start", "round 7": "c16-fill-start-mixed", "round 7, small": "c8-fill-start-mixed"}  # name in the table -> file in models
TIE = 0.05  # dB: less than this is luck, so LPIPS decides
SMALL = ("trust", "marks", "fit", "before", "differ", "covers", "gap", "near_differ")


def place(item, size, r):
    """Two tries for a square: keep the one with more places that are hard to follow."""
    h, w = item["answer"].shape[1:]
    tries = [(int(r.integers((w - size) // 4 + 1)) * 4, int(r.integers((h - size) // 4 + 1)) * 4) for _ in range(2)]
    worth = [(1 - item["trust"][:, y // 4: (y + size) // 4: 4, x // 4: (x + size) // 4: 4].float()).mean() for x, y in tries]
    return tries[int(worth[1] > worth[0])]


def prepare(triples, device, keep_all, cut=None, leave=(), home=None):
    """Runs today's Smooth mode on every triple and keeps what the model needs. cut: only keep a few squares, picked with it.
    leave: pictures no model needs, to save memory. home: where to keep them, if not on device."""
    out, skipped = [], 0
    for a, m, b in triples:
        a, m, b = (p.to(device).float() / 255 for p in (a, m, b))
        s = smooth(a, b)
        # Smooth mode shows the real picture when most can't be followed, so there is nothing to mix.
        if s["share"] > GATE or (not keep_all and s["still"].float().mean() > 0.97):
            skipped += 1
            continue
        s.update(aside(a, b, s), answer=m)
        one = {n: (s[n].clamp(0, 1) * 255).round().to(torch.uint8) for n in WHOLE if n not in leave}
        one.update({n: s[n].half() for n in SMALL}, still=s["still"])
        for x, y in [place(one, PIECE, cut) for _ in range(PIECES)] if cut else ():
            by = lambda n: 4 if n in SMALL else 1
            out.append({n: v[:, y // by(n): (y + PIECE) // by(n), x // by(n): (x + PIECE) // by(n)].clone() for n, v in one.items()})
        if not cut:
            out.append({n: v.to(home or device) for n, v in one.items()})
    return out, skipped


def load(items, spots=None, size=0, device=None):
    """A batch: whole pictures, or squares of size pixels at the given (left, top). device: where to, if they are kept elsewhere."""
    out = {}
    for n in items[0]:
        by = 4 if n in SMALL else 1
        cut = [i[n] if spots is None else i[n][:, y // by: (y + size) // by, x // by: (x + size) // by]
               for i, (x, y) in zip(items, spots or [(0, 0)] * len(items))]
        t = torch.stack(cut)
        t = t if device is None else t.to(device)
        out[n] = t if n == "still" else t.float() / 255 if n in WHOLE else t.float()
    return out


def ssim(a, b):
    m = lambda p: F.avg_pool2d(p, 8, 4)
    ma, mb = m(a), m(b)
    va, vb, ab = m(a * a) - ma * ma, m(b * b) - mb * mb, m(a * b) - ma * mb
    return ((2 * ma * mb + 1e-4) * (2 * ab + 9e-4) / ((ma ** 2 + mb ** 2 + 1e-4) * (va + vb + 9e-4))).mean().item()


def eye(net, device):
    """LPIPS: how different two pictures look, from a network trained on what people see. Lower is better. dB alone rewards blur."""
    import lpips
    look = lpips.LPIPS(net=net, pretrained=False, verbose=False)  # without its own small weights, whose old file format PyTorch refuses by default
    path = os.path.join(os.path.dirname(lpips.__file__), "weights", "v0.1", net + ".pth")
    left = look.load_state_dict(torch.load(path, map_location="cpu", weights_only=False), strict=False)
    missing = [k for k in left.missing_keys if k.startswith("lin") and not k.startswith("lins.")]  # lins: a second name for the same numbers
    assert not left.unexpected_keys and not missing, f"LPIPS did not load: {missing} {left.unexpected_keys}"
    look = look.to(device).eval().requires_grad_(False)
    return lambda p, answer: look(p * 2 - 1, answer * 2 - 1).mean()


@torch.no_grad()
def score(show, items, device=None, seen=None):
    """Whole picture dB and SSIM, dB only where the motion could not be trusted, false edges per million pixels, and LPIPS
    with seen from eye."""
    rows = []
    for i in items:
        s = load([i], device=device)
        p, off = show(s).clamp(0, 1), None
        off = ((p - s["answer"]) ** 2).mean(1, keepdim=True)
        hard = ((F.interpolate(s["trust"], scale_factor=4) < 0.5) | (F.interpolate(s["marks"], scale_factor=4) > 0.1)) & ~s["still"]
        db = lambda e: -10 * np.log10(max(e, 1e-7))
        rows.append((db(off.mean().item()), ssim(p, s["answer"]),
                     db(off[hard].mean().item()) if hard.sum() > 2000 else np.nan,
                     (false_edges(p, s["answer"]) * 255 > 8).float().mean().item() * 1e6,
                     seen(p, s["answer"]).item() if seen else np.nan))
    rows = np.array(rows)
    return tuple(float(np.nanmean(c)) if np.isfinite(c).any() else np.nan for c in rows.T)


def best_pick(s):
    """Not possible live: every pixel from whichever of the four pictures is closest to the answer."""
    p = torch.stack([s[n] for n in PICTURES])
    i = ((p - s["answer"]) ** 2).mean(2, keepdim=True).argmin(0, keepdim=True)
    return p.gather(0, i.expand(1, *p.shape[1:]))[0]


def regret(k, pictures, s):
    """What is lost by not showing only the closest picture, in every 8 x 8 square. A soft blend of a right and a wrong picture pays for
    the wrong one, where the cost of the finished picture forgives it."""
    live = (~s["still"]).float()
    off = torch.cat([F.avg_pool2d((p - s["answer"]).abs().mean(1, keepdim=True) * live, 8) for p in pictures], 1)
    return (F.avg_pool2d(k, 8) * (off - off.amin(1, keepdim=True))).sum(1).mean()


def fit(net, sources, steps, batch, size, seed, edges, choose=0, look=None):
    """sources: lists of squares. Every step takes equally many from each. choose: how much regret counts. look: from eye, an extra cost
    for looking different."""
    r = np.random.default_rng(seed)
    opt = torch.optim.AdamW(net.parameters(), 3e-3, weight_decay=1e-4)
    plan = torch.optim.lr_scheduler.OneCycleLR(opt, 3e-3, total_steps=steps, pct_start=max(0.05, 3 / steps))
    edge, start = 32, time.time()
    for step in range(steps):
        pick = [items[j] for items in sources for j in r.integers(len(items), size=batch // len(sources))]
        s = load(pick, [place(i, size, r) for i in pick], size)
        turn = [d for d in (2, 3) if r.random() < 0.5]
        if turn:
            s = {n: v.flip(turn) for n, v in s.items()}
        k, pictures = net.parts(s)
        shown = finish(s, sum(k[:, i: i + 1] * p for i, p in enumerate(pictures)))
        p, t = (q[:, :, edge:-edge, edge:-edge] for q in (shown, s["answer"]))
        soft = lambda d: torch.sqrt(d * d + 1e-6).mean()
        loss = soft(p - t) + 0.5 * (soft(p.diff(dim=2) - t.diff(dim=2)) + soft(p.diff(dim=3) - t.diff(dim=3)))
        if edges:
            loss = loss + edges * false_edges(p, t).mean()
        if choose:
            loss = loss + choose * regret(k, pictures, s)
        if look:
            loss = loss + LPIPS * look(p, t)
        opt.zero_grad(set_to_none=True)
        loss.backward()
        opt.step()
        plan.step()
        if step % max(1, steps // 10) == 0:
            print(f"step {step}: {loss.item():.5f}, {time.time() - start:.0f} s", flush=True)
    memory = f", most memory used {torch.cuda.max_memory_allocated() / 1e9:.1f} GB" if torch.cuda.is_available() else ""
    print(f"done in {time.time() - start:.0f} s{memory}", flush=True)


@torch.no_grad()
def picture(shows, items, path, device=None):
    """The hardest 320 x 240 piece of a few test pictures: every look in shows, then the answer."""
    rows = []
    for i in items:
        s = load([i], device=device)
        worst = F.avg_pool2d(((today(s) - s["answer"]) ** 2).mean(1, keepdim=True), (240, 320), (40, 40))[0, 0]
        y, x = divmod(int(worst.argmax()), worst.shape[1])
        cut = lambda p: p[0, :, y * 40: y * 40 + 240, x * 40: x * 40 + 320]
        rows.append(torch.cat([cut(p) for p in (*(show(s) for show in shows), s["answer"])], 2))
    p = (torch.cat(rows, 1).clamp(0, 1) * 255).round().byte().permute(1, 2, 0).cpu().numpy()
    Image.fromarray(p).save(path)


def winner(names, scores):
    """The highest dB among those that look no worse than the fluid look and round 4 (LPIPS), and the best look among those that tie
    with it. If none looks good enough, the one that looks best."""
    limit = min(scores[n][1] for n in ("fluid look today", "round 4"))
    good = [n for n in names if not scores[n][1] > limit]
    top = max((scores[n][0] for n in good), default=0)
    return min([n for n in good if scores[n][0] > top - TIE] or names, key=lambda n: scores[n][1])


def average(scores):
    """dB and LPIPS over the unseen games, or over everything without them."""
    rows = [r for n, r in scores.items() if n in data.UNSEEN] or list(scores.values())
    return sum(r[0] for r in rows) / len(rows), sum(r[4] for r in rows) / len(rows)


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--pictures", required=True, help="folder with one folder of screenshots per game")
    a.add_argument("--film", default="", help="a 60 fps film, or leave it out")
    a.add_argument("--film-parts", type=float, nargs=4, default=(15, 400, 420, 580), help="learn from, to, test from, to (seconds)")
    a.add_argument("--out", required=True)
    a.add_argument("--steps", type=int, default=24000)
    a.add_argument("--count", type=int, default=240, help="triples to learn from, for each source")
    a.add_argument("--fast", type=int, default=320, help="more triples to learn from, with large things that move fast")
    a.add_argument("--film-count", type=int, default=240, help="triples to learn from in the film")
    a.add_argument("--games", default="", help="a folder with clips of recorded gameplay, see data.clips, or leave it out")
    a.add_argument("--game-count", type=int, default=24, help="triples to learn from, for each game")
    a.add_argument("--game-tests", type=int, default=12, help="triples to pick a winner on, and as many to score it on, for each unseen game")
    a.add_argument("--tests", type=int, default=16, help="triples to test on, for each source")
    a.add_argument("--batch", type=int, default=8)
    a.add_argument("--round", type=int, choices=ROUNDS, help="train the versions of this round")
    a.add_argument("--versions", nargs="+", default=VERSIONS)
    a.add_argument("--seed", type=int, default=0, help="another start and order, to see how much is luck")
    a.add_argument("--device", default="cuda")
    o = a.parse_args()
    if o.round:
        o.versions = ROUNDS[o.round]
    parts = {v: v.split("-") for v in o.versions}
    if not o.games and any({"real", "mixed"} & set(p) for p in parts.values()):
        raise SystemExit("These versions learn from recorded gameplay: give --games a folder.")
    os.makedirs(o.out, exist_ok=True)
    torch.manual_seed(0)
    start, cut = time.time(), np.random.default_rng(1)
    clock = lambda: f"{time.time() - start:.0f} s"
    leave = ASIDE if all({"pair", "fill"} & set(p) for p in parts.values()) else ()
    shots = lambda name: os.path.join(o.pictures, name)
    learn = lambda triples: prepare(triples, o.device, False, cut, leave)
    test = lambda triples: prepare(triples, o.device, True, home="cpu")  # whole pictures: too many for the graphics card
    made, real, final = [], [], {}
    seen = eye("alex", o.device) if o.games else None
    with torch.no_grad():
        for what, count, seed, fast in (("scenes", o.count, 1, False), ("fast scenes", o.fast, 5, True)):
            more, skipped = learn(data.scenes(shots("digimon-story-time-stranger"), count, seed, o.device, fast))
            print(f"squares of {what} to learn from: {len(more)}, left out {skipped}, {clock()}", flush=True)
            made += more
        tests = {name: test(data.scenes(shots("final-fantasy-resonance"), o.tests, seed, o.device, fast))[0]
                 for name, seed, fast in (("game scenes", 2, False), ("fast scenes", 6, True))}
        if o.film:
            more, skipped = learn(data.film(o.film, *o.film_parts[:2], o.film_count, 3))
            print(f"squares of film to learn from: {len(more)}, left out {skipped}, {clock()}", flush=True)
            made += more
            tests["film"] = test(data.film(o.film, *o.film_parts[2:], o.tests, 4))[0]
        if o.games:
            known, unseen = data.split(o.games)
            for name, path in known.items():
                more, skipped = learn(data.game(path, o.game_count, 8))
                print(f"squares of {name} to learn from: {len(more)}, left out {skipped} of {len(more) // PIECES + skipped} moments, {clock()}", flush=True)
                real += more
            for name, path in unseen.items():
                (tests[name], lost), (final[name], late) = (test(data.game(path, o.game_tests, 9, part)) for part in (data.PICK, data.FINAL))
                count = len(tests[name]) + len(final[name])
                print(f"{name}, never learned from: {count} moments to test on. Smooth mode gives up on {lost + late} more, {clock()}", flush=True)
            if not real or not all(tests[n] and final[n] for n in unseen):
                raise SystemExit("A game has no usable moments.")
    tests = {n: t for n, t in tests.items() if t}
    if not made or not tests:
        raise SystemExit("No usable pictures were left.")
    print("to test on:", ", ".join(f"{len(t)} {n}" for n, t in tests.items()), clock(), flush=True)
    rate = lambda show, where: {n: score(show, t, o.device, seen) for n, t in where.items()}
    line = lambda name, where, r: f"{name:28} {where:14} {r[0]:7.2f} {r[1]:8.4f} {r[2]:11.2f} {r[3]:11.0f} {r[4]:8.4f}"
    head = f"{'':28} {'tested on':14} {'dB':>7} {'SSIM':>8} {'hard places':>11} {'false edges':>11} {'LPIPS':>8}"
    table, scores = [head], {}
    before = saved([os.path.join(BEFORE, n + ".txt") for n in EARLIER.values()], o.device)
    looks = {"newer real picture": lambda s: s["real"], "clean look today": today, "fluid look today": fluid,
             **{n: RULES[n] for n in ("nearest motion", "nearest motion, filled")}, "best pick (limit)": best_pick,
             **{n: before[f] for n, f in EARLIER.items()}}
    for name, show in looks.items():
        results = rate(show, tests)
        scores[name] = average(results)
        table += [line(name, n, r) for n, r in results.items()]
    print("\n".join(table), flush=True)
    text, nets = {}, {}
    for name, more in parts.items():
        seed = o.seed + ("again" in more)
        torch.manual_seed(seed)
        options = {"channels": int(more[0][1:]), "layers": 3 if "deep" in more else 2, "moves": False, "aside": True, "covers": "covers" in more, "wide": "wide" in more, "gap": "gap" in more,
                   "near": "pair" if "pair" in more else "fill" if "fill" in more else "", "start": "start" in more}
        net = Mix(**options).to(o.device)
        print(f"\n=== {name}, {sum(p.numel() for p in net.parameters())} numbers", flush=True)
        sources = [real] if "real" in more else [made, real] if "mixed" in more else [made]
        fit(net, sources, o.steps, o.batch, 288, seed, EDGES, CHOOSE if "choose" in more else 0, eye("vgg", o.device) if "lpips" in more else None)
        results = rate(net, tests)
        nets[name], scores[name] = net, average(results)
        table += [line(name, n, r) for n, r in results.items()]
        print("\n".join([head, *table[-len(tests):]]), flush=True)
        torch.save({"options": options, "weights": net.state_dict(),
                    "unseen": results}, os.path.join(o.out, name + ".pt"))
        text[name] = write(name, options, {k: v.cpu().numpy() for k, v in net.state_dict().items()})
        print(f"\nKept here in case the run stops early:\n{text[name]}", flush=True)
    best = [winner([n for n in nets if parts[n][0] == size], scores) for size in sorted({p[0] for p in parts.values()})]
    table += ["", "Average over the unseen games, first part, to pick a winner:" if final else "Average over all tests:"]
    table += [f"{n:28} {db:7.2f} dB {off:8.4f} LPIPS{'   <- best of its size' if n in best else ''}" for n, (db, off) in scores.items()]
    if final:
        # Only the winners see the last part of each unseen game, so this score played no part in picking them.
        table += ["", "The last part of the unseen games, for the winners only:", head]
        for name in ("clean look today", "fluid look today", "best pick (limit)", *EARLIER, *best):
            results = rate({**looks, **nets}[name], final)
            table += [line(name, n, r) for n, r in results.items()] + [line(name, "average", np.mean(list(results.values()), 0))]
    for n, t in (final or tests).items():
        picture([fluid, before[EARLIER["round 4"]], *(nets[b] for b in best)], t[:4], os.path.join(o.out, f"look-{n.replace(' ', '-')}.png"), o.device)
    text = "\n".join(table) + "\n\n" + "\n".join(text[n] for n in best)
    print("\n##### COPY FROM HERE TO THE END #####\n" + text + "\n##### END #####", flush=True)
    print("columns in the look- pictures: fluid look, round 4,", ", ".join(best), "and the answer")
    with open(os.path.join(o.out, "results.txt"), "w") as f:
        f.write(text + "\n")


if __name__ == "__main__":
    main()
