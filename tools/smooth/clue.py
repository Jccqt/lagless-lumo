"""What holds a trained model back? Two questions, without training.

1. Has it learned its pictures by heart? Its gain on scenes it learned from, on new ones from the same game, and on
   another game. A large drop means it needs more pictures.
2. Beside a moving thing, one real picture often shows what the other has covered. How often does the model lean to the
   right one, and how often does simple math on the motion (hidden in model.py) know it?

    python clue.py --model models/c16-l2-aside-edges.txt --pictures ../../training/screenshots --fast
"""
import argparse
import os

import numpy as np
import torch
import torch.nn.functional as F

import data
from model import clues, fluid, larger, saved
from train import load, prepare


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--model", required=True)
    a.add_argument("--pictures", required=True)
    a.add_argument("--fast", action="store_true")
    a.add_argument("--count", type=int, default=10)
    o = a.parse_args()
    (name, net), = saved([o.model]).items()
    learned = 5 if o.fast else 1  # the seeds train.py uses
    kinds = [("learned from", "digimon-story-time-stranger", learned), ("new, same game", "digimon-story-time-stranger", 900),
             ("new, another game", "final-fantasy-resonance", 900)]
    found = {}
    print(f"{name}, {'fast' if o.fast else 'game'} scenes: gain over the fluid look")
    with torch.no_grad():
        for kind, game, seed in kinds:
            items, _ = prepare(data.scenes(os.path.join(o.pictures, game), o.count, seed, "cpu", o.fast), "cpu", True)
            gain = []
            for i in items:
                s = load([i])
                off = lambda p: ((p - s["answer"]) ** 2).mean().item()
                gain.append(10 * np.log10(off(fluid(s)) / off(net(s))))
                k = F.avg_pool2d(net.choice(s, larger(net.small(clues(s, net.aside, net.hides)))), 4)
                math = s["hidden"][:, :1] - s["hidden"][:, 1:]
                free = F.avg_pool2d(s["still"].float(), 4) == 0
                for pair, at in (("older", "newer"), 1), (("aside_older", "aside_newer"), 4):
                    miss = [F.avg_pool2d((s[n] - s["answer"]).abs().mean(1, keepdim=True), 4) for n in pair]
                    # One of the two is clearly right and the other clearly wrong.
                    clear = free & (torch.minimum(*miss) < 0.03) & ((miss[0] - miss[1]).abs() > 0.08)
                    newer = (miss[0] > miss[1])[clear]
                    found.setdefault((kind, pair[0]), []).append(torch.stack([
                        newer.float(), (k[:, at + 1: at + 2] > k[:, at: at + 1])[clear].float(), math[clear]]))
            print(f"  {kind:20}{np.mean(gain):+.2f} dB on average ({min(gain):+.2f} to {max(gain):+.2f})", flush=True)
    print("squares of 4x4 where one of the two real pictures is right and the other wrong")
    for (kind, pair), parts in found.items():
        newer, leans, math = torch.cat(parts, 1)
        if not len(newer):
            continue
        knows = math.abs() > 0.3
        right = lambda guess, where: (guess == newer.bool())[where].float().mean().item()
        print(f"  {kind:20}{'local motion' if pair == 'older' else 'other side':14}{len(newer) / o.count:8.0f} per picture; the model leans right "
              f"{right(leans > 0.5, slice(None)):.0%}; the math knows {knows.float().mean():.0%}, there it is right {right(math > 0, knows):.0%} "
              f"and the model {right(leans > 0.5, knows):.0%}")


if __name__ == "__main__":
    main()
