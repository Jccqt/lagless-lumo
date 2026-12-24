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
# channels, layers, terms. The last one is far too slow for the app: it shows
# how much there is to gain at all.
SIZES = [(8, 1, 8), (8, 2, 8), (8, 2, 12), (8, 4, 8), (16, 2, 8), (64, 8, 12)]


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--pictures", required=True)
    a.add_argument("--out", default="runs")
    a.add_argument("--steps", type=int, default=6000)
    o = a.parse_args()
    os.makedirs(o.out, exist_ok=True)
    here = os.path.dirname(os.path.abspath(__file__))
    table = []
    for channels, layers, terms in SIZES:
        for train, test in (("digimon", "ff"), ("ff", "digimon")):
            name = f"c{channels}-l{layers}-t{terms}-{train}"
            path = os.path.join(o.out, name + ".pt")
            if not os.path.exists(path):
                print(f"\n=== {name}", flush=True)
                subprocess.run([sys.executable, os.path.join(here, "train.py"),
                                "--train", os.path.join(o.pictures, GAMES[train]),
                                "--test", os.path.join(o.pictures, GAMES[test]),
                                "--out", path, "--steps", str(o.steps), "--channels", str(channels),
                                "--layers", str(layers), "--terms", str(terms)], check=True)
            table.append((name, test, torch.load(path, map_location="cpu", weights_only=True)["unseen"]))
    lines = [f"{'model':22} {'tested on':10} {'captured':>9} {'today':>7} {'model':>7}   SSIM today / model   edges today / model"]
    for name, test, r in table:
        lines.append(f"{name:22} {test:10} {r['captured'][0]:9.2f} {r['today'][0]:7.2f} {r['model'][0]:7.2f}"
                     f"   {r['today'][1]:.4f} / {r['model'][1]:.4f}     {r['today'][2]:.3f} / {r['model'][2]:.3f}")
    text = "\n".join(lines)
    print("\n" + text)
    with open(os.path.join(o.out, "results.txt"), "w") as f:
        f.write(text + "\n")


if __name__ == "__main__":
    main()
