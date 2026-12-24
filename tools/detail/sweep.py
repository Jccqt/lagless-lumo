"""Trains several sizes of the detail model and prints one table.

    python sweep.py --pictures ../../training/screenshots --out runs

Every size is trained on one game and tested on the other, both ways round, so
no score comes from a picture or a game the model has seen. Finished runs are
kept: start it again after an interruption and it goes on from there.
"""
import argparse
import os
import subprocess
import sys

import torch

GAMES = {"digimon": "digimon-story-time-stranger", "ff": "final-fantasy-resonance"}
# channels, layers, pack, base. Round 1 is in README.md: six plain sizes. This
# round looks for the same quality at a lower cost. The last one is round 1's
# best size that might be fast enough, trained longer.
SIZES = [(8, 2, 1, "easu"), (8, 2, 1, "linear"), (16, 2, 2, "easu"), (16, 2, 2, "linear"),
         (16, 4, 2, "linear"), (24, 2, 2, "linear"), (16, 2, 1, "linear")]


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--pictures", required=True)
    a.add_argument("--out", default="runs")
    a.add_argument("--steps", type=int, default=24000)
    o = a.parse_args()
    os.makedirs(o.out, exist_ok=True)
    here = os.path.dirname(os.path.abspath(__file__))
    table = []
    for channels, layers, pack, base in SIZES:
        for train, test in (("digimon", "ff"), ("ff", "digimon")):
            name = f"c{channels}-l{layers}-p{pack}-{base}-{train}"
            path = os.path.join(o.out, name + ".pt")
            if not os.path.exists(path):
                print(f"\n=== {name}", flush=True)
                subprocess.run([sys.executable, os.path.join(here, "train.py"),
                                "--train", os.path.join(o.pictures, GAMES[train]),
                                "--test", os.path.join(o.pictures, GAMES[test]),
                                "--out", path, "--steps", str(o.steps), "--channels", str(channels),
                                "--layers", str(layers), "--pack", str(pack), "--base", base], check=True)
            saved = torch.load(path, map_location="cpu", weights_only=True)
            table.append((name, test, saved["cost"], saved["unseen"]))
    lines = [f"{'model':26} {'tested on':10} {'cost':>5} {'captured':>9} {'today':>7} {'model':>7}"
             "   SSIM today / model   edges today / model"]
    for name, test, cost, r in table:
        lines.append(f"{name:26} {test:10} {cost:5.0f} {r['captured'][0]:9.2f} {r['today'][0]:7.2f} {r['model'][0]:7.2f}"
                     f"   {r['today'][1]:.4f} / {r['model'][1]:.4f}     {r['today'][2]:.3f} / {r['model'][2]:.3f}")
    text = "\n".join(lines)
    print("\n" + text)
    with open(os.path.join(o.out, "results.txt"), "w") as f:
        f.write(text + "\n")


if __name__ == "__main__":
    main()
