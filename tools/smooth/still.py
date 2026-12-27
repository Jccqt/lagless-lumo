"""Tests ways to decide which pixels are still (copied from the newer real picture).

Smooth mode used to call a pixel still when its brightness was the same in both real pictures. On moving text
and edges that also happens by chance, and left specks. "today" is the rule the app uses now. The rule is there
for HUD text, so every picture here also gets still text on top of the moving scene.

    python still.py --pictures ../../training/screenshots --film film.mp4 --out still
"""
import argparse
import os

import numpy as np
import torch
import torch.nn.functional as F
from PIL import Image, ImageDraw, ImageFont

import data
from model import RULES, bright, fluid, saved, today
from train import load, prepare

LINES = ("HP 4821 / 5000   MP 312", "Attack   Magic   Items   Defend", "Go to Olderion, the aquapolis", "x3   12:45   Lv 27")


def label():
    """Still HUD text: white with a dark outline. Returns its colour and where it is."""
    look, place = Image.new("RGB", (data.W, data.H)), Image.new("L", (data.W, data.H))
    for i, line in enumerate(LINES * 2):
        at, font = (60 + 960 * (i % 2), 90 + 240 * (i // 2)), ImageFont.load_default(30 + 4 * (i % 3))
        ImageDraw.Draw(look).text(at, line, "white", font, stroke_width=2, stroke_fill=(16, 16, 24))
        ImageDraw.Draw(place).text(at, line, 255, font, stroke_width=2, stroke_fill=255)
    turn = lambda p: torch.from_numpy(np.array(p)).reshape(data.H, data.W, -1).permute(2, 0, 1)
    return turn(look), turn(place).float() / 255


def around(p, reach, how):
    p = F.pad(p, (reach,) * 4, mode="replicate")
    return -F.max_pool2d(-p, 2 * reach + 1, 1) if how == "all" else F.avg_pool2d(p, 2 * reach + 1, 1)


def rules(older, newer, s):
    """Every rule says which pixels to copy. older and newer are the two real pictures."""
    same = ((bright(older) - bright(newer)).abs() * 255 < 2).float()
    colour = same * ((older - newer).abs().amax(1, keepdim=True) * 255 < 6).float()
    now = colour * (around(colour, 1, "mean") > 5.5 / 9).float()
    # Something passed over a flat panel: both real pictures show the panel, but the moved ones agree on something else.
    agree = (s["older"] - s["newer"]).abs().amax(1, keepdim=True) * 255
    differ = ((s["older"] + s["newer"]) / 2 - newer).abs().amax(1, keepdim=True) * 255
    trust = F.interpolate(s["trust"], scale_factor=4, mode="bilinear")
    passing = lambda least, off: ((trust > least) & (agree < off) & (differ > 2 * off)).float()
    return {
        "brightness only": same,
        "never": torch.zeros_like(same),
        "colour too": colour,
        "all of 3x3": around(same, 1, "all"),
        "6 of 3x3": same * (around(same, 1, "mean") > 5.5 / 9).float(),
        "all of 5x5": around(same, 2, "all"),
        "15 of 5x5": same * (around(same, 2, "mean") > 14.5 / 25).float(),
        "today": now,
        **{f"today, passing {least} {off}": now * (1 - passing(least, off)) for least in (0.25, 0.5, 0.8) for off in (8, 16)},
        "colour, 15 of 5x5": colour * (around(colour, 2, "mean") > 14.5 / 25).float(),
    }


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--model", nargs="+", default=["models/c16-l2-mix.txt"], help="the first one is also tested with the changes to today's rule")
    a.add_argument("--pictures", required=True)
    a.add_argument("--film", default="")
    a.add_argument("--part", type=float, nargs=2, default=(420, 540))
    a.add_argument("--count", type=int, default=8)
    a.add_argument("--seed", type=int, default=12)
    a.add_argument("--out", required=True)
    o = a.parse_args()
    os.makedirs(o.out, exist_ok=True)
    nets = saved(o.model)
    name = next(iter(nets))
    nets.update(RULES)
    look, place = label()
    triples = data.film(o.film, *o.part, o.count, o.seed) if o.film else data.scenes(
        os.path.join(o.pictures, "final-fantasy-resonance"), o.count, o.seed, "cpu")
    rows, sheet, used = {}, [], 0
    with torch.no_grad():
        for triple in triples:
            triple = [(p * (1 - place) + look * place).round().to(torch.uint8) for p in triple]
            items, _ = prepare([triple], "cpu", True)
            if not items:
                continue
            used += 1
            s = load(items)
            older, _, newer = (p.float()[None] / 255 for p in triple)
            text = place[None] > 0.5
            near = (F.max_pool2d(place[None], 9, 1, 4) > 0) & ~text
            chosen = rules(older, newer, s)
            shown = {}
            for look_name, way in (("clean", today), ("fluid", fluid), *nets.items()):
                for rule, still in chosen.items():
                    if look_name in nets and not (rule.startswith("today") and look_name == name or rule == "today"):
                        continue
                    p = way({**s, "still": still > 0.5}).clamp(0, 1)
                    shown[look_name, rule] = p
                    off = (p - s["answer"]).abs().amax(1, keepdim=True) * 255
                    # A speck: badly wrong, while most pixels around it are right.
                    bad = (off > 40).float()
                    speck = (bad > 0) & (around(bad, 2, "mean") < 0.4)
                    rows.setdefault((look_name, rule), []).append([
                        speck[~text & ~near].float().mean().item() * 1e6, (off[text] > 16).float().mean().item(),
                        (off[near] > 16).float().mean().item(), ((p - s["answer"]) ** 2)[(~text).expand_as(p)].mean().item()])
            # The piece where the first model has the most pixels that are badly wrong and right in the fluid look.
            wrong = {n: (shown[n, "today"] - s["answer"]).abs().amax(1, keepdim=True) * 255 > 40 for n in (name, "fluid")}
            most = F.avg_pool2d((wrong[name] & ~wrong["fluid"]).float(), (200, 260), (20, 20))[0, 0]
            y, x = (v * 20 for v in divmod(int(most.argmax()), most.shape[1]))
            sheet.append(torch.cat([p[0, :, y: y + 200, x: x + 260] for p in (
                shown["clean", "today"], shown["fluid", "today"], *(shown[n, "today"] for n in (name, "moved everywhere", "middle one")), s["answer"])], 2))
    print(f"{'film' if o.film else 'game scenes'}: {used} pictures with still text on top")
    print(f"{'look':20}{'rule':24}{'specks per million':>20}{'still text wrong':>18}{'beside text wrong':>19}{'dB':>8}")
    for (name, rule), r in rows.items():
        r = np.mean(r, 0)
        print(f"{name:20}{rule:24}{r[0]:20.0f}{r[1]:18.2%}{r[2]:19.2%}{-10 * np.log10(r[3]):8.2f}")
    Image.fromarray((torch.cat(sheet, 1) * 255).round().byte().permute(1, 2, 0).numpy()).save(os.path.join(o.out, "still.png"))


if __name__ == "__main__":
    main()
