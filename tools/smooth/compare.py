"""Compares today.py with the app's own shaders (see shaders.cs).

    python compare.py write DIR ../../training/screenshots     makes pairs of pictures
    python compare.py check DIR                                compares, once shaders.cs has run on them
"""
import glob
import os
import sys

import numpy as np
import torch

import data
from model import today
from train import load, prepare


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


if __name__ == "__main__":
    main()
