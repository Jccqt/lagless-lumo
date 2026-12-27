"""Quick checks with known answers, without a graphics card:  python check.py ../../training/screenshots"""
import random
import sys

import torch

import data
from model import Mix, covers, fluid, nearest, opening, other, strips, strips_filled, today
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
        # Left half moves by 20, right half stands still. Near the edge, each side should be offered the other's motion.
        v = torch.zeros(2, 60, 80)
        v[0, :, :40] = 20
        swapped = other(v, torch.ones(1, 60, 80))
        assert torch.equal(swapped[0, 30, 30:50], 20 - v[0, 30, 30:50]) and torch.equal(swapped[0, 30, :10], v[0, 30, :10])
        # That edge closes. Turned around it opens, and far from it nothing happens.
        shut, open_ = (opening(f, torch.ones(1, 60, 80))[0, 30] for f in (v, v.flip(2)))
        assert (shut[37:43] < 0).all() and (open_[37:43] > 0).all() and shut[5] == open_[5] == 0
        # A strip in the middle can't be trusted: each half of it belongs to the side it is closer to.
        lost = torch.ones(1, 60, 80)
        lost[:, :, 32:48] = 0
        near, found = nearest(v, lost, range(1, 25))
        assert found.all() and torch.equal(near[0, 30], v[0, 30])
        # The lighter search skips distances, so it may take the wrong side within two places (8 pixels) of the middle.
        near, found = nearest(v, lost)
        assert found.all() and torch.equal(near[0, 30, :38], v[0, 30, :38]) and torch.equal(near[0, 30, 42:], v[0, 30, 42:])
        # A patch slides 24 pixels right over a still background. Just right of it only the older picture still shows the background.
        ground, patch = shots[1][:, :240, :320].float() / 255, shots[2][:, :240, :160].float() / 255
        a, b = ground.clone(), ground.clone()
        a[:, :, :148] = patch[:, :, 12:]
        b[:, :, 24:172] = patch[:, :, 12:]
        here, away = torch.zeros(2, 60, 80), torch.zeros(2, 60, 80)
        here[0] = 24
        c = covers(a, b, here, away, here)[:, 10:50, 40:42].mean((1, 2))
        print(f"follows the patch: older {c[0]:.3f}, newer {c[1]:.3f}")
        assert c[1] < 0.01 < c[0]
        for how in ((False, False), (True, False), (False, True), (False, True, True, True), (False, True, True, True, True), (False, True, False, True, True, "fill"), (False, True, False, True, True, "pair")):
            off = (Mix(8, 1, *how)(whole) - today(whole)).abs()
            print(f"untrained model against today: {off.mean() * 255:.3f} levels on average")
            assert off.mean() * 255 < 0.2
        # A large square slides 60 pixels right over a still picture. Beside its left and right edge the rule should find the background.
        ground, patch = shots[1].float() / 255, shots[2].float() / 255
        three = []
        for t in (-30, 0, 30):
            p = ground.clone()
            p[:, 300:800, 700 + t: 1200 + t] = patch[:, 300:800, 700:1200]
            three.append((p * 255).round().byte())
        items, _ = prepare([three], "cpu", True)
        whole = load(items)
        near = lambda p: -10 * torch.log10(((p - whole["answer"]) ** 2)[..., 340:760, [*range(650, 750), *range(1150, 1250)]].mean()).item()
        print("beside the edges: " + ", ".join(f"{n} {near(way(whole)):.1f} dB" for n, way in (("fluid look", fluid), ("nearest motion", strips), ("filled", strips_filled))))
        assert near(strips(whole)) > near(fluid(whole)) + 1
        older, middle, newer = data.scene(shots[:3], random.Random(3), "cpu")
        assert older.shape == middle.shape == newer.shape == (3, data.H, data.W) and not torch.equal(older, newer)
    print("all right")


if __name__ == "__main__":
    main()
