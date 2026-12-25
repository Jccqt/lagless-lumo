"""Runs trained models on real captures, at full size, next to what the app does today.

    python real.py --out DIR --models a.pt b.pt -- picture.png:1216x684 ...

The drawn size comes from Unstretch (`LaglessLumo --unstretch-picture`). There is
no known answer for a real capture, so these pictures are for looking at.
"""
import argparse
import os
import sys

import numpy as np
import torch
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from data import luma, recover, twice
from model import BASES, Detail, easu, places, today, trust


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--out", required=True)
    a.add_argument("--models", nargs="+", required=True)
    a.add_argument("--device", default="cuda")
    a.add_argument("pictures", nargs="+")
    o = a.parse_args()
    os.makedirs(o.out, exist_ok=True)
    nets = {}
    for path in o.models:
        saved = torch.load(path, map_location=o.device, weights_only=True)
        s = saved["options"]
        net = Detail(s["channels"], s["layers"], s["terms"], s.get("pack", 1), s.get("hold", False)).to(o.device)
        net.load_state_dict(saved["weights"])
        nets[os.path.splitext(os.path.basename(path))[0]] = net, BASES[s.get("base", "easu")]
    t = lambda m: torch.tensor(m, dtype=torch.float32, device=o.device)
    for item in o.pictures:
        path, size = item.rsplit(":", 1)
        w, h = map(int, size.split("x"))
        rgb = np.asarray(Image.open(path).convert("RGB"), dtype=np.float32) / 255
        cap = t(luma(path))[None, None] / 255
        solved = t(recover(h, 972, 1080)) @ cap @ t(recover(w, 1728, 1920)).T
        model = t(twice(h, 972, 1080)) @ solved @ t(twice(w, 1728, 1920)).T
        ys, xs = places(h, 1080, 0, 1080, o.device)[None], places(w, 1920, 0, 1920, o.device)[None]
        with torch.no_grad():
            base = easu(solved, ys, xs)
            keep = trust(cap, model)
            results = {"captured": cap, "today": today(cap, model, base)}
            for name, (net, under) in nets.items():
                results[name] = cap + keep * (net(solved, ys, xs, under(solved, ys, xs)) - cap)
        stem = os.path.splitext(os.path.basename(path))[0].split(" ")[-1]
        for name, p in results.items():
            change = (p - cap)[0, 0].cpu().numpy()[..., None]
            Image.fromarray((np.clip(rgb + change, 0, 1) * 255).round().astype(np.uint8)).save(
                os.path.join(o.out, f"{stem}-{name}.png"))
            print(f"{stem} {name:20} changed {np.abs(change).mean() * 255:.2f} levels on average")


if __name__ == "__main__":
    main()
