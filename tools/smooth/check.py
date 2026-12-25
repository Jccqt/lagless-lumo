"""Quick checks with known answers, without a graphics card:  python check.py ../../training/screenshots"""
import random
import sys

import torch

import data
from model import Mix, today
from today import sample, smooth, spots
from train import load, prepare


def main():
    torch.manual_seed(0)
    shots = data.screenshots(sys.argv[1])
    look = shots[0].float() / 255
    y, x = (g + 0.5 for g in spots(data.H, data.W, look))
    # The whole picture slides 24 pixels right and 10 up between the real pictures.
    at = lambda t: sample(look, 960 + (x - 960 - 24 * t) / 1.2, 540 + (y - 540 + 10 * t) / 1.2)
    a, m, b = ((at(t) * 255).round() / 255 for t in (-0.5, 0, 0.5))
    with torch.no_grad():
        s = smooth(a, b)
        sure = s["trust"][0] > 0.8
        v = s["motion"][:, sure].median(1).values
        print(f"motion found: {v[0]:.2f}, {v[1]:.2f} (right answer 24, -10); trusted: {sure.float().mean():.0%}; marked: {s['share']:.1%}")
        assert abs(v[0] - 24) < 0.5 and abs(v[1] + 10) < 0.5 and sure.float().mean() > 0.5
        items, _ = prepare([tuple((p * 255).round().byte() for p in (a, m, b))], "cpu", True)
        whole = load(items)
        db = lambda p: -10 * torch.log10(((p - whole["answer"]) ** 2)[..., 40:-40, 40:-40].mean()).item()
        print(f"newer picture {db(whole['real']):.1f} dB, Smooth mode {db(today(whole)):.1f} dB")
        assert db(today(whole)) > db(whole["real"]) + 6
        for moves in (False, True):
            off = (Mix(8, 1, moves)(whole) - today(whole)).abs()
            print(f"untrained model against today: {off.mean() * 255:.3f} levels on average")
            assert off.mean() * 255 < 0.2
        older, middle, newer = data.scene(shots[:3], random.Random(3), "cpu")
        assert older.shape == middle.shape == newer.shape == (3, data.H, data.W) and not torch.equal(older, newer)
    print("all right")


if __name__ == "__main__":
    main()
