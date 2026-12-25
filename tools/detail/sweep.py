"""Trains several versions of the detail model and prints one table.

    python sweep.py --pictures ../../training/screenshots --out runs

Every version is trained on one game and tested on the other, both ways round, so
no score comes from a picture or a game the model has seen. Finished runs are
kept: start it again after an interruption and it goes on from there.
"""
import argparse
import os
import subprocess
import sys

import torch

from astext import write

GAMES = {"digimon": "digimon-story-time-stranger", "ff": "final-fantasy-resonance"}
# Rounds 1 and 2 are in README.md. Their winner has 8 channels and 2 layers over a plain
# enlarging. This round looks for the best way to stop the halos it draws around edges.
WINNER = ["--channels", "8", "--layers", "2", "--base", "linear"]
VERSIONS = {"plain": [], "hold": ["--hold"], "calm": ["--calm", "2"], "calm-grain": ["--calm", "2", "--grain", "2"]}


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--pictures", required=True)
    a.add_argument("--out", default="runs")
    a.add_argument("--steps", type=int, default=24000)
    a.add_argument("--device", default="cuda")
    a.add_argument("--skip", type=int, default=1, help="use every n-th drawn size, for a quick check")
    o = a.parse_args()
    os.makedirs(o.out, exist_ok=True)
    here = os.path.dirname(os.path.abspath(__file__))
    table, models = [], []
    for version, extra in VERSIONS.items():
        for train, test in (("digimon", "ff"), ("ff", "digimon")):
            name = f"{version}-{train}"
            path = os.path.join(o.out, name + ".pt")
            if not os.path.exists(path):
                print(f"\n=== {name}", flush=True)
                subprocess.run([sys.executable, os.path.join(here, "train.py"),
                                "--train", os.path.join(o.pictures, GAMES[train]),
                                "--test", os.path.join(o.pictures, GAMES[test]), "--out", path,
                                "--steps", str(o.steps), "--device", o.device, "--skip", str(o.skip), *WINNER, *extra], check=True)
            saved = torch.load(path, map_location="cpu", weights_only=True)
            table.append((name, test, saved["unseen"]))
            if train == "digimon":  # the ones to try on real Final Fantasy captures
                keep = {k: saved["options"][k] for k in ("channels", "layers", "terms", "pack", "base", "hold")}
                models.append(write(name, keep, {k: v.numpy() for k, v in saved["weights"].items()}))
    lines = [f"{'model':20} {'tested on':10} {'captured':>8} {'today':>6} {'model':>6}"
             "   SSIM today / model   edges today / model   halos today / model"]
    for name, test, r in table:
        t, m = r["today"], r["model"]
        lines.append(f"{name:20} {test:10} {r['captured'][0]:8.2f} {t[0]:6.2f} {m[0]:6.2f}   {t[1]:.4f} / {m[1]:.4f}"
                     f"     {t[2]:.3f} / {m[2]:.3f}         {t[3]:.2f}% / {m[3]:.2f}%")
    text = "\n".join(lines) + "\n\n" + "\n".join(models)
    print("\n##### COPY FROM HERE TO THE END #####\n" + text + "\n##### END #####", flush=True)
    with open(os.path.join(o.out, "results.txt"), "w") as f:
        f.write(text + "\n")


if __name__ == "__main__":
    main()
