"""Compares today.py with the app's own shaders (see shaders.cs).

    python compare.py write DIR ../../training/screenshots     makes pairs of pictures
    python compare.py check DIR [models/NAME.txt]              compares, once shaders.cs has run on them
"""
import glob
import os
import sys

import numpy as np
import torch

import data
from model import clues, saved, today
from train import load, prepare


def network(net, s, f, read):
    """The model's shaders (mix.hlsl) against PyTorch: the same clues in, then the finished picture."""
    small = lambda end, slices: torch.from_numpy(np.fromfile(f.replace("-app.rgba", "-mix." + end), np.float16).astype(np.float32)
                                                 .reshape(slices, data.H // 4, data.W // 4, 4)).permute(0, 3, 1, 2).flatten(0, 1)[None]
    seen, theirs = small("clues", 3 + net.aside)[:, :9 + 4 * net.aside], small("shares", 1 + net.aside)[:, :4 + 2 * net.aside]
    mine = net.small(seen)
    ours = net(s).clamp(0, 1) * 255
    same_clues = (net(s, mine).clamp(0, 1) * 255 - net(s, theirs).clamp(0, 1) * 255).abs()
    app = read(f.replace("-app", "-mix")).float()[None]
    far = (ours - app).abs().amax(1)
    db = lambda a, b: -10 * np.log10(max((((a - b) / 255) ** 2).mean().item(), 1e-9))
    answer = s["answer"] * 255
    print(f"  the network: numbers up to {(mine - theirs).abs().max():.4f} apart, which changes the picture by at most "
          f"{same_clues.max():.2f} levels; clues {(seen - clues(s, net.aside)).abs().mean() * 255:.2f} levels apart on average")
    print(f"  the model's picture: against the answer, shaders {db(app, answer):.2f} dB, PyTorch {db(ours, answer):.2f} dB; "
          f"against each other {db(app, ours):.2f} dB, more than 8 levels apart on {(far > 8).float().mean():.2%} of pixels")
    assert same_clues.max() <= 1, "mix.hlsl does not work out what PyTorch does"
    assert abs(db(app, answer) - db(ours, answer)) < 0.5, "mix.hlsl does not make the same picture"


def main():
    folder = sys.argv[2]
    if sys.argv[1] == "write":
        os.makedirs(folder, exist_ok=True)
        for i, triple in enumerate(data.scenes(os.path.join(sys.argv[3], "final-fantasy-resonance"), 3, 12, "cpu")):
            for name, p in zip(("older", "answer", "newer"), triple):
                p = torch.cat([p, torch.full_like(p[:1], 255)]).permute(1, 2, 0)
                p.contiguous().numpy().tofile(os.path.join(folder, f"{i}-{name}.rgba"))
        return
    read = lambda f: torch.from_numpy(np.fromfile(f, np.uint8).reshape(data.H, data.W, 4)[..., :3].copy()).permute(2, 0, 1)
    db = lambda a, b: -10 * np.log10(max(((a - b) ** 2).mean().item(), 1e-9))
    for f in sorted(glob.glob(os.path.join(folder, "*-app.rgba"))):
        older, answer, newer = (read(f.replace("app", n)) for n in ("older", "answer", "newer"))
        app = read(f).float()[None] / 255
        with torch.no_grad():
            items, _ = prepare([(older, answer, newer)], "cpu", True)
            if not items:
                print(os.path.basename(f), "too much marked in today.py; app shows the newer picture:", torch.equal(read(f), newer))
                continue
            s = load(items)
            mine = today(s).clamp(0, 1)
        off = (mine - app).abs().amax(1) * 255
        print(f"{os.path.basename(f)}: against the answer, app {db(app, s['answer']):.2f} dB, copy {db(mine, s['answer']):.2f} dB; "
              f"copy against app {db(mine, app):.2f} dB, more than 8 levels apart on {(off > 8).float().mean():.2%} of pixels")
        assert abs(db(app, s["answer"]) - db(mine, s["answer"])) < 0.5, "today.py is not a fair copy of the app"
        if len(sys.argv) > 3:
            with torch.no_grad():
                network(*saved(sys.argv[3:4]).values(), s, f, read)


if __name__ == "__main__":
    main()
