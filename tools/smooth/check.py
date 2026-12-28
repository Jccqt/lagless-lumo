"""Quick checks with known answers, without a graphics card:  python check.py ../../training/screenshots"""
import os
import random
import subprocess
import sys
import tempfile

import torch

import data
import recording
from model import Mix, covers, fluid, moved, nearest, opening, other, strips, strips_filled, today
from today import sample, smooth, spots
from train import ROUNDS, eye, load, prepare, regret, winner


def recorded(shots):
    """A made-up recording: 30 fps, a still scene, a cut, 60 fps with a missing frame, then uneven 24 fps."""
    shown = [(0, 0)] + [(0, 12 * k) for k in range(1, 21) for _ in range(2)] + [(0, 240)] * 20
    shown += [(1, 8 * k) for k in range(40)] + [(2, 10 * k) for k in range(12) for _ in range(2 + k % 2)]
    lost = shown.index((1, 160))
    look = lambda at: shots[at[0]].roll(at[1], 2)
    with tempfile.TemporaryDirectory() as folder:
        path = os.path.join(folder, "game.mp4")
        run = subprocess.Popen(["ffmpeg", "-v", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{data.W}x{data.H}", "-r", "60", "-i", "-",
                                "-vf", f"select='not(eq(n,{lost}))'", "-fps_mode", "passthrough", "-c:v", "libx264", "-preset", "veryfast",
                                "-b:v", "20M", "-pix_fmt", "yuv420p", path], stdin=subprocess.PIPE)
        for at in shown:
            run.stdin.write(look(at).permute(1, 2, 0).contiguous().numpy().tobytes())
        run.stdin.close()
        assert run.wait() == 0
        del shown[lost]
        change, when = recording.changes(path)
        assert len(change) == len(shown)
        found, rate = recording.moments(change, when)
        places = [[shown[i] for i in m[:3]] for m in found]
        for a, b, c in places:
            assert a[0] == b[0] == c[0] and b[1] - a[1] == c[1] - b[1] > 0, (a, b, c)
        count = [sum(p[0][0] == k for p in places) for k in range(3)]
        print(f"recording: {rate:.1f} pictures per second, usable moments: {count[0]} at 30 fps, {count[1]} at 60 fps, {count[2]} in the uneven part")
        assert abs(rate - 60) < 1 and count[0] >= 12 and count[1] >= 25 and count[2] == 0
        assert {m[3] for m, p in zip(found, places) if p[0][0] == 0} == {2} and {m[3] for m, p in zip(found, places) if p[0][0] == 1} == {1}
        picked = recording.choose(found, change, 4, 0, False)
        for m, three in zip(picked, recording.pictures(path, picked), strict=True):
            for i, p in zip(m[:3], three):
                off = ((p.float() - look(shown[i]).float()) ** 2).mean()
                wrong = ((p.float() - look((shown[i][0], shown[i][1] + 8)).float()) ** 2).mean()
                assert off < wrong / 4, (i, off, wrong)


def uneven(shots):
    """A made-up clip like recorded PC gameplay: steps of 7 to 14 ms, now and then a picture shown twice, and a cut. The scene slides one
    pixel every millisecond, so the time a picture was drawn can be read from it."""
    steps = [0, 7, 7, 14, 8, 8, 11, 7, 12, 9]
    when = [sum(steps[1:]) * (n // 10) + sum(steps[1: n % 10 + 1]) + 11 * (n // 10) for n in range(260)]
    drawn = [when[n - (n % 13 == 12)] for n in range(len(when))]
    cut = len(when) // 5
    scene = lambda n: 0 if n < cut else 1
    parts = "+".join(f"eq(mod(N,10),{i})*{sum(steps[1: i + 1])}" for i in range(1, 10))
    with tempfile.TemporaryDirectory() as folder:
        for name in (*data.UNSEEN, "core-keeper"):
            os.makedirs(os.path.join(folder, "Shofo", "day", name, "0a1b"))
        paths = {n: os.path.join(folder, "Shofo", "day", n, "0a1b", "video.mkv") for n in (*data.UNSEEN, "core-keeper")}
        run = subprocess.Popen(["ffmpeg", "-v", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{data.W}x{data.H}", "-r", "60", "-i", "-",
                                "-vf", f"settb=1/1000,setpts='{sum(steps[1:]) + 11}*floor(N/10)+{parts}'", *recording.every_picture(), "-enc_time_base", "1:1000",
                                "-c:v", "libx264", "-preset", "veryfast", "-g", "60", "-b:v", "30M", "-pix_fmt", "yuv420p", paths["core-keeper"]], stdin=subprocess.PIPE)
        for n, t in enumerate(drawn):
            run.stdin.write(shots[scene(n)].roll(t, 2).permute(1, 2, 0).contiguous().numpy().tobytes())
        run.stdin.close()
        assert run.wait() == 0
        shown, change, seen = recording.window(paths["core-keeper"], 0)
        assert len(shown) > 30 and all(abs((b - a) * 1000 - (d - c)) < 0.6 for a, b, c, d in zip(seen, seen[1:], when, when[1:])), "wrong times"
        found = recording.even_moments(change, seen)
        for a, b, c in found:
            assert scene(a) == scene(c) and all(drawn[i] == when[i] for i in (a, b, c)), (a, b, c)
            assert abs(when[a] + when[c] - 2 * when[b]) <= 2 and 20 <= when[c] - when[a] <= 50, (a, b, c)
        # A cut, or a picture shown twice, may never be part of a moment.
        jump, times = [0.0] + [2.0] * 40, [i / 100 for i in range(41)]
        jump[20] = 60.0
        assert all(not a < 20 <= c for a, b, c in recording.even_moments(jump, times)) and recording.even_moments([0.0] + [2.0] * 40, times)
        assert not any(i % 2 for m in recording.even_moments([2.0 * (i % 2 == 0) for i in range(41)], times) for i in m)
        # The pictures handed on: the right three, in order, the middle one halfway. Every second one is softened.
        row = lambda p: p[1, 520:540].float()
        count = 0
        for i, three in enumerate(data.game(paths["core-keeper"], 6, 0, (0.3, 1))):
            at = [min(range(700, when[-1] + 1), key=lambda t: (row(p)[:, ::7] - row(shots[1]).roll(t, 1)[:, ::7]).abs().mean().item()) for p in three]
            assert abs(at[0] + at[2] - 2 * at[1]) <= 4 and 18 <= at[2] - at[0] <= 52, at
            count += 1
        assert count >= 5
        for n in data.UNSEEN:
            open(paths[n], "w").close()
        known, unseen = data.split(folder)
        assert list(known) == ["core-keeper"] and set(unseen) == set(data.UNSEEN)
        sharp, soft = shots[0], data.soften((shots[0],) * 3, 720)[0]
        assert soft.shape == sharp.shape and steps_of(soft) < steps_of(sharp)
    print(f"gameplay clip: {len(shown)} pictures in {recording.WINDOW} s, {len(found)} usable moments, {count} of 6 read correctly")


def steps_of(p):
    return p.float().diff(dim=2).abs().mean().item()


def picking():
    """The winner has the highest dB, but only among those that look no worse than today. In a tie, the best look wins."""
    scores = {"fluid look today": (30, 0.10), "round 4": (31, 0.09), "blurry": (33, 0.12), "good": (32, 0.08), "best looking": (31.5, 0.07)}
    assert winner(["blurry", "good", "best looking"], scores) == "good" and winner(["blurry"], scores) == "blurry"
    assert winner(["good", "tied"], {**scores, "tied": (31.97, 0.07)}) == "tied"
    assert all(len(names) == len(set(names)) == 12 for names in ROUNDS.values())
    # Two pictures: showing only the right one costs nothing, half of each costs half of what the wrong one is off.
    answer = torch.rand(1, 3, 16, 16) / 2
    s, two = {"answer": answer, "still": torch.zeros(1, 1, 16, 16, dtype=torch.bool)}, [answer, answer + 0.2]
    cost = lambda right: regret(torch.tensor([right, 1 - right])[None, :, None, None].expand(1, 2, 16, 16), two, s).item()
    assert abs(cost(1.0)) < 1e-6 and abs(cost(0.5) - 0.1) < 1e-5


def seeing(shots):
    """LPIPS: nothing for the same picture, and more for a softer one than for one that is a little brighter."""
    p = shots[1][None, :, 400:656, 800:1056].float() / 255
    for net in ("alex", "vgg"):
        look = eye(net, "cpu")
        same, brighter, softer = (look(q, p).item() for q in (p, (p + 0.02).clamp(0, 1), torch.nn.functional.avg_pool2d(p, 5, 1, 2)))
        print(f"LPIPS ({net}): the same {same:.4f}, a little brighter {brighter:.4f}, softer {softer:.4f}")
        assert same < 1e-6 < brighter < softer


def main():
    torch.manual_seed(0)
    shots = data.screenshots(sys.argv[1])
    recorded(shots)
    uneven(shots)
    picking()
    seeing(shots)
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
        # The true motion of a scene brings both real pictures onto the middle one, except where one of them has it covered.
        for seed in (3, 4, 5):
            *three, v = data.scene(shots[:3], random.Random(seed), "cpu", fast=seed == 5, motion=True)
            assert seed != 3 or torch.equal(three[1], middle)
            a, m, b = (p.float() / 255 for p in three)
            right = lambda u: (torch.minimum(*((p - m).abs().amax(0) for p in moved(a, b, u))) < 12 / 255).float().mean().item()
            print(f"scene {seed}: right with the true motion {right(v):.1%}, with none {right(0 * v):.1%}, the wrong way {right(-v):.1%}")
            assert right(v) > 0.93 and right(v) > right(-v) + 0.03
    print("all right")


if __name__ == "__main__":
    main()
