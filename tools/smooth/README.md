# Training the Smooth mode mixing model

An experiment for the [AI experiments](../../ROADMAP.md#ai-experiments) in the roadmap. The app does not use it.

Smooth mode has four pictures to choose from at every spot: a soft blend of nearby guesses, the older and the
newer real picture moved halfway, and the newer real picture as it is. Fixed rules decide how to mix them. This
very small network learns to decide instead, mostly around moving characters and effects. It can only show
what the real pictures hold, and before training it does exactly what the rules do.

- `today.py` is a PyTorch copy of Smooth mode's shaders (clean look, precise motion on, without the HUD history).
- `data.py` makes the training pictures.
- `model.py` holds the network.
- `train.py` trains several sizes and prints one table.
- `astext.py` turns a trained model into text to copy out of the notebook, and back.
- `mix.hlsl` is the network as Direct3D 11 shaders. It goes after `src/shaders/frame_gen.hlsl`.
- `time.ps1` times the models on your graphics card, in one step.
- `compare.py` and `shaders.cs` compare `today.py` and the network with those shaders. With `--time`, `shaders.cs` times
  them on a graphics card.
- `judge.py` compares trained models with both looks Smooth mode has, and with rules that need no network.
- `still.py` tests safer rules for pixels that count as still.
- `clue.py` tests which clue knows the right one of two pictures, without training.
- `limit.py` asks how much better any model could get with more pictures to choose from, without training.
- `front.py` tests what happens just ahead of a moving character when the camera stands still.
- `check.py` tests all of it on pictures with known answers. GitHub runs it on every push that changes this folder.

**To train:** open the [notebook on Google Colab](https://colab.research.google.com/github/Jccqt/lagless-lumo/blob/main/tools/smooth/colab.ipynb),
pick the L4 GPU (or T4) under **Runtime > Change runtime type**, and choose **Runtime > Run all**.

## Where the pictures come from

Every sample is three pictures in a row. The middle one is hidden and is the right answer.

| Source | Learn from | Test on |
| --- | --- | --- |
| Made-up scenes from the [approved screenshots](../../training/screenshots/README.md): a sliding background with moving shapes, glows and a HUD | Digimon Story Time Stranger | Final Fantasy Resonance |
| *Big Buck Bunny*, 60 fps version | 0:15 to 6:40 | 7:00 to 9:40 |

Big Buck Bunny is © 2008 Blender Foundation, [www.blender.org](https://peach.blender.org/about/), 60 fps version © 2013
Janus B. Kristensen, under [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/). The notebook downloads it from
[Blender's own site](https://download.blender.org/demo/movies/BBB/). It is not in this repository.

## Results so far

All numbers here are **simulated**: computed on the test pictures above, not measured in the app or in a game.

**The copy is fair.** On three made-up scenes, `today.py` matched the app's own shaders (run on GitHub with WARP)
at 54.7 to 59.9 dB. At most 0.04% of pixels were more than 8 levels apart.

**The first training run** (Colab, 24 pictures from each source):

| | Game scenes | Film |
| --- | ---: | ---: |
| Clean look, today | 22.27 dB | 29.06 dB |
| Smallest model (1,824 numbers) | 29.92 dB | 35.68 dB |
| `c16-l2-mix` (6,532 numbers) | 30.01 dB | 35.87 dB |
| Largest model (305,288 numbers) | 30.00 dB | 35.86 dB |

A bigger model did not help, and neither did letting it move the pictures.

**Most of that gain is not from the model.** The table above leaves out the fluid look, which the app already has.
`judge.py` on six pictures from each source:

| | Game scenes | Film |
| --- | ---: | ---: |
| Clean look, today | 23.22 dB | 21.42 dB |
| Fluid look, today | 30.03 dB | 30.53 dB |
| `c16-l2-mix` | 31.59 dB | 31.76 dB |

dB favours a soft blend over a sharp picture in the wrong place, so it does not settle which look a player prefers.
In the worst pieces, the model looked much like the fluid look.

**Specks, a bug in the app's own rule, now fixed.** Smooth mode copied a pixel from the newer real picture when its
brightness was the same in both real pictures. On moving text and edges that also happens by chance, and left black and
white specks. The first model inherited them. `still.py` tried safer rules on eight game scenes with still text on top (fluid look):

| Rule for a still pixel | Specks per million pixels | Still text wrong | Picture |
| --- | ---: | ---: | ---: |
| Before: same brightness | 3,827 | 3.15% | 27.50 dB |
| Same colour too | 1,982 | 3.20% | 27.97 dB |
| **Now in the app:** same colour, and at least 6 of the 3x3 around it | 1,267 | 5.45% | 28.41 dB |
| Same colour, and at least 15 of the 5x5 around it | 1,183 | 6.73% | 28.49 dB |
| Never copy | 1,112 | 40.05% | 28.70 dB |

In the clean look, the 3x3 colour rule cut the specks from 3,689 to 1,901. On the film the gain was smaller: 1,163 to 951
in the fluid look. The HUD history, which protects text that stays still for six real frames, is not part of this test,
so the harm to still text in the app should be smaller. That is not verified.

The app's own shaders (WARP, clean look) on eight pairs made by sliding the approved screenshots, before and after the
fix: 2,964 to 601 specks per million pixels, still text wrong 2.37% to 2.53%, 31.81 to 34.56 dB.

**With the specks fixed, the same model does better.** `judge.py` again, on six pictures from each source
([GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/51785019661)). The model was not trained again:

| | Game scenes | Film |
| --- | ---: | ---: |
| Clean look | 23.35 dB | 21.47 dB |
| Fluid look | 31.33 dB | 33.88 dB |
| `c16-l2-mix`, trained before the fix | 33.64 dB | 37.95 dB |

**A second bug: characters shown twice when the camera stands still.** The fix waits in
[pull request 21](https://github.com/Jccqt/lagless-lumo/pull/21) for a test in a real game, so the app does not have it yet. To protect HUD
text, Smooth mode also copies every pixel that was still for six real pictures. The background just ahead of a walking
character was still too, so the character's front edge jumps to its new place while the rest moves halfway. With the fix, a
long-still pixel that just changed is copied only if its new content did not come from somewhere nearby in the older picture. `front.py` on
eight game scenes that played no part in choosing the rule
([GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/51790400597)):

| Look and rule | Front edge wrong | Text that just changed shows a double | Picture |
| --- | ---: | ---: | ---: |
| Clean, in the app | 49.7% | 0.1% | 27.61 dB |
| **Clean, with the fix** | 36.3% | 0.2% | 28.10 dB |
| Fluid, in the app | 49.7% | 2.7% | 28.96 dB |
| **Fluid, with the fix** | 27.3% | 7.5% | 30.85 dB |
| Fluid, never copy a changed pixel | 22.8% | 52.4% | 31.23 dB |

With the fix, the app's own shader (WARP, a made-up character walking 12 pixels a frame) went from 58.2 to 37.7 levels off at the
front edge in the clean look, and to 11.7 in the fluid look. The clean look gains less because it shows the newer picture
where no guess fits. Some front edges keep a few small wrong pieces. In the fluid look, a little more of the text that
just changed doubles for one picture. The time on a graphics card is not measured. Training is not affected:
`today.py` leaves the HUD history out.

**The second training run, with the fixed rule** (Colab, 24 pictures from each source):

| | Game scenes | Film |
| --- | ---: | ---: |
| Clean look | 22.44 dB | 29.16 dB |
| Fluid look | 30.46 dB | 36.88 dB |
| `c8-l2-mix` (2,116 numbers) | 32.12 dB | 38.96 dB |
| **`c16-l2-mix`** (6,532 numbers) | 32.12 dB | 39.02 dB |

The bar was set before this run: at least 1.5 dB over the fluid look on both, a gain in the hard places, no more specks
or wrong still text, and cleaner pictures. `judge.py` on twelve pictures from each source, and again on twelve new game
scenes and the same film pictures played backwards. `still.py` on eight pictures with still text on top
([GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/51797491878)):

| | Game scenes | New scenes, backwards | Film | Film, backwards | Specks per million, scenes | Still text wrong, scenes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Fluid look | 29.88 dB | 28.64 dB | 30.96 dB | 30.96 dB | 1,267 | 5.45% |
| No network: moved pictures everywhere | 30.41 dB | 29.07 dB | 33.18 dB | 33.19 dB | 1,523 | 6.45% |
| No network: middle one where not trusted | 30.97 dB | 29.86 dB | 33.06 dB | 33.07 dB | 1,496 | 5.96% |
| **`c16-l2-mix-2`** | 31.91 dB | 30.30 dB | 33.29 dB | 33.35 dB | 1,204 | 4.72% |

- **`c16-l2-mix-2` passes.** `c8-l2-mix-2` does not: on game scenes it had a few more specks (1,282) and more wrong
  still text (5.69%) than the fluid look.
- **On film, most of the gain needs no network.** Showing the two moved pictures half and half everywhere gets within 0.2 dB.
  On game scenes the best free rules get about half of the gain, and they add specks.
- **Training again changed little.** The first model, judged with the fixed rule, scores within 0.1 dB of the new one.
- **In the pictures,** characters, hair, menu text and leaves are clearly cleaner than in the fluid look. Some large
  pieces get blocky patches that the fluid look does not have. Round 3 below found the cause. On the new scenes, 2 of 12 pictures were worse, by up to 2.5 dB.

**The network runs as shaders.** On three game scenes (WARP), `mix.hlsl` and PyTorch given the same clues made pictures at most
0.28 levels apart ([GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/51798179765)). Whole pictures, where the
motion search also differs a little, matched at 40.8 to 55.4 dB, and scored within 0.4 dB of each other against the answer.

**The third training run missed its bar.** Before it, `judge.py` looked for what makes the second model blocky, on twelve
new pictures of each kind ([glows](https://github.com/Jccqt/lagless-lumo/actions/runs/51959351061),
[fast](https://github.com/Jccqt/lagless-lumo/actions/runs/51959820504)). A false edge is one more than 8 levels
stronger than any the answer has within two pixels:

| | Large glows | False edges per million | Large, fast things | False edges per million |
| --- | ---: | ---: | ---: | ---: |
| Fluid look | 26.68 dB | 1,469 | 28.82 dB | 2,352 |
| `c16-l2-mix-2` | 29.31 dB | 1,400 | 30.59 dB | 2,453 |

- **Glows are not the cause.** The model beat the fluid look on all twelve glow pictures, with fewer false edges.
- **Large things that move fast are.** The model still scores higher on all twelve, but it has more false edges, and
  several pictures show blocky pieces around the moving shape.

So this run added 60 such scenes to learn from. It trained both sizes of round 2, with and without an extra cost for false
edges. The bar, set before the run and compared with the numbers of `c16-l2-mix-2` above:

1. Large, fast things: at least 30.89 dB (0.3 more), at most 2,352 false edges (the fluid look), and no blocky pieces to see.
2. Game scenes, new scenes backwards and film: at most 0.1 dB lower.
3. Specks and wrong still text: no more than the fluid look.

**Moving text with pieces missing is a different problem.** Where text slides over a plain panel, a pixel can be panel in
both real pictures and text in between. The rule for still pixels then copies the panel over the text, after the model, so
training cannot fix it. `still.py` tried leaving out pixels where both moved pictures agree on something else, on eight
game scenes and eight film pictures ([GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/51959786744)). Fluid look, game scenes:

| Rule for a still pixel | Specks per million | Still text wrong | Picture |
| --- | ---: | ---: | ---: |
| In the app | 1,265 | 5.45% | 28.42 dB |
| Less where trust is over 0.5, 16 levels | 1,207 | 5.60% | 28.54 dB |
| Less where trust is over 0.8, 16 levels | 1,212 | 5.45% | 28.46 dB |
| Never copy | 1,111 | 40.04% | 28.70 dB |

The gain is small, and on film there is none, so the app keeps its rule for now.

**What came out** (trained on Colab, judged in one [GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/51962321371); its
numbers for the older looks differ a little from the table above, because the picture noise is drawn again):

| | Game scenes | New scenes, backwards | Film | Large, fast things | False edges there | Specks, scenes | Still text wrong, scenes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Fluid look | 29.87 dB | 28.63 dB | 30.96 dB | 28.83 dB | 2,342 | 1,263 | 5.45% |
| `c16-l2-mix-2` | 31.95 dB | 30.29 dB | 33.29 dB | 30.62 dB | 2,421 | 1,205 | 4.69% |
| `c16-l2-mix-3-edges` | 31.91 dB | 30.36 dB | 33.27 dB | 30.57 dB | 2,297 | 1,188 | 5.05% |
| `c8-l2-mix-3-edges` | 31.78 dB | 30.22 dB | 33.30 dB | 30.49 dB | 2,350 | 1,238 | 5.17% |

- **No model gained 0.3 dB on large, fast things.** More scenes of the kind that fails did not help. The extra cost removes
  some false edges, enough for `c16-l2-mix-3-edges` to go just under the fluid look.
- **The small model is now a spare.** `c8-l2-mix-3-edges` meets the numbers of round 2's bar, which `c8-l2-mix-2` missed. It has a third
  of the numbers, in case the large one is too slow. Its pictures have not been looked at.

**Why: the right picture is often not among the four.** Just beside a large moving thing, the background needs the motion from
the other side of the edge. `limit.py` lets every 8x8 square take the closest picture, which only works with the answer
known. Eight new pictures each ([GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/51962703041)):

| The most that choosing can give | Game scenes | Large, fast things | Film |
| --- | ---: | ---: | ---: |
| `c16-l2-mix-3` (a real model) | 29.73 dB | 28.75 dB | 35.76 dB |
| Today's four pictures | 30.52 dB | 29.82 dB | 36.61 dB |
| Two useless ones more | 30.74 dB | 29.99 dB | 36.75 dB |
| **Two more, moved like the other side of the edge** | 31.67 dB | 31.01 dB | 37.15 dB |

**Fourth training run.** It gave the model those two pictures. Same two sizes, with and without the cost
for false edges. The bar is the one of round 3, against `c16-l2-mix-2` in the same GitHub run:

1. Large, fast things: at least 0.3 dB more, no more false edges than the fluid look, and no blocky pieces to see.
2. Game scenes, new scenes backwards and film: at most 0.1 dB lower.
3. Specks and wrong still text: no more than the fluid look.

**Result: a narrow miss, and the best model so far.** Simulated, all in the same
[GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/51967143049):

| | Game scenes | New scenes backwards | Film | Large, fast things | False edges per million (fast) | Specks per million (scenes) | Wrong still text (scenes) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Fluid look | 29.87 dB | 28.61 dB | 30.96 dB | 28.83 dB | 2,339 | 1,259 | 5.44% |
| `c16-l2-mix-2` | 31.94 dB | 30.29 dB | 33.29 dB | 30.53 dB | 2,436 | 1,191 | 4.70% |
| **`c16-l2-aside-edges`** | 32.29 dB | 30.41 dB | 33.37 dB | 30.75 dB | 2,311 | 1,159 | 5.06% |
| `c16-l2-aside` | 32.44 dB | 30.42 dB | 33.43 dB | 30.72 dB | 2,452 | 1,176 | 5.10% |
| `c8-l2-aside-edges` | 32.07 dB | 30.32 dB | 33.38 dB | 30.58 dB | 2,393 | 1,195 | 4.80% |
| `c8-l2-aside` | 32.08 dB | 30.40 dB | 33.22 dB | 30.46 dB | 2,458 | 1,234 | 4.95% |

- On large, fast things `c16-l2-aside-edges` gained 0.22 dB of the 0.3 dB asked for. It meets every other number of the bar.
- The sharp blocks of `c16-l2-mix-2` became small, soft smudges. They are still there to see in some pictures.
- Still text is wrong a little more often than with `c16-l2-mix-2`, but less often than in the fluid look.

**It runs as shaders.** On three game scenes (WARP), `mix.hlsl` and PyTorch differed by at most 0.39 levels when given the same
clues, for both sizes with and without the two extra pictures. Whole pictures came within 0.2 dB of PyTorch
([GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/52021718483)).

**Next: time it on the GTX 1660 Ti.** With the [.NET 10 SDK](https://dotnet.microsoft.com/download/dotnet/10.0) installed and
games closed, run this from the repository root. It changes nothing in the app:

```powershell
powershell -ExecutionPolicy Bypass -File tools\smooth\time.ps1
```

For each model, read "more than the app needs today". The target is about 0.9 ms, so that all of Smooth mode stays within 4.0 ms.
That time decides which size is worth more training. A model becomes a Labs option, off by default, only if it fits
and looks better in a real game.

**What holds round 4 back** (all simulated). `clue.py` looks beside moving things, at places where the two extra pictures are
needed and only one of them is right. A coin flip gets 50%
([GitHub run](https://github.com/Jccqt/lagless-lumo/commit/9cbe9bddc26b0503eacbd6c38047a9dc968f4554/checks)):

| Picks the right one | Game scenes | Large, fast things | Film |
| --- | ---: | ---: | ---: |
| `c16-l2-aside-edges` | 57% | 61% | 64% |
| New clue | 68% | 67% | 49% |
| New clue, on the half where it is surest | 84% | 81% | 45% |

The new clue asks whether a picture shows something that follows the nearby trusted motion of the thing in the way. If so, that
picture has the place covered. Film has only 22 such places per picture, too few to say much.

Short trainings on GitHub's processors, two starts each (1,500 steps, 48 scenes, no film; small models). The rows with the
clue come from the second run. The first run had an earlier form of it, which did about as well
([first](https://github.com/Jccqt/lagless-lumo/actions/runs/52023963340),
[second](https://github.com/Jccqt/lagless-lumo/actions/runs/52024340635)):

| | Game scenes | Large, fast things |
| --- | ---: | ---: |
| As round 4 | 31.12, 31.19 dB | 30.48, 30.68 dB |
| With the clue | 30.94, 30.98 dB | 30.47, 30.62 dB |
| Looking further out | 31.20, 31.42 dB | 30.59, 30.71 dB |
| **Both** | 31.22, 31.56 dB | 30.74, 30.93 dB |

Both together gave the most: about 0.25 dB on large, fast things. Another start alone changes up to 0.35 dB, so this is a
good sign and not proof.

**Fifth training run.** A long one: 60,000 steps instead of 12,000 and 800 groups of three pictures instead of 186. It took
about 70 minutes on Colab. Both sizes have the clue and look further out, with two starts each. One more has three layers, and one
lacks the clue. The bar, set before the run, on scenes no run has used before, against `c16-l2-mix-2` in the same GitHub run:

1. Large, fast things: at least 0.3 dB more, no more false edges than the fluid look, and no blocky pieces to see.
   It also has to beat `c16-l2-aside-edges` there.
2. Game scenes, new scenes backwards and film: at most 0.1 dB lower.
3. Specks and wrong still text: no more than the fluid look.

**Result: it missed its bar, and round 4 stays the best.** The best of each size was picked from the Colab table, then judged on
new pictures, 24 of them for large, fast things ([GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/52044256528)). The scenes are not
those of the tables above, so compare only inside this one:

| | Game scenes | New scenes backwards | Film | Large, fast things | False edges per million (fast) | Specks per million (scenes) | Wrong still text (scenes) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Fluid look | 27.95 dB | 29.79 dB | 27.25 dB | 27.96 dB | 2,048 | 1,397 | 6.19% |
| `c16-l2-mix-2` | 30.02 dB | 31.25 dB | 28.61 dB | 29.73 dB | 2,220 | 1,380 | 5.62% |
| **`c16-l2-aside-edges`** (round 4) | 30.31 dB | 31.26 dB | 28.75 dB | 29.95 dB | 2,087 | 1,389 | 6.04% |
| `c16-covers-wide-again` | 30.04 dB | 31.33 dB | 28.71 dB | 29.89 dB | 2,063 | 1,371 | 5.77% |
| `c8-covers-wide` | 30.07 dB | 31.33 dB | 28.55 dB | 29.90 dB | 2,040 | 1,366 | 6.06% |

- **Large, fast things gained 0.16 and 0.17 dB of the 0.3 dB asked for,** and neither model beats round 4. The large one also has
  slightly more false edges than the fluid look. Points 2 and 3 are met.
- **Blocky pieces still show** in some of the 24 pictures, and now and then a small moving thing is painted over. One very
  bright scene that breaks up in the older models is much cleaner. An
  [earlier judging](https://github.com/Jccqt/lagless-lumo/actions/runs/52029979564) of `c16-covers-wide` had a scene like that where every
  model broke up and the fluid look did not. It also missed the bar, with 0.23 dB.
- **Longer training is not the answer, and neither is size.** Five times the steps and four times the pictures changed little. The small
  model does as well as the large one, with a third of the numbers.
- **The clue helps the choice less than hoped.** Where the extra pictures are needed, `c16-covers-wide-again` picks the right one 60% of
  the time in game scenes and 66% with large, fast things. Round 4 managed 57% and 61%.
- **There is still room.** Always choosing the closest picture would give 31.00 dB on eight large, fast scenes. These models get about 29.

**Before a sixth run,** find out why the models choose wrong, starting with the pictures where they lose to the fluid look. Try each
idea in a short training first. A long run is worth it only if the gain is clearly larger than what another start changes.

`mix.hlsl` does not have the new clue or the wider view. Since the models that use them are no better, it does not need them.

**A choice that can flip.** The two extra pictures use one of several nearby motions. In one test pair, picture noise alone changed
which one won, and shaders and PyTorch then differed by 0.7 dB. The test scenes now have the same noise every time. In live
video such a flip could show as flicker. That is not measured.

## Still open

- Neither source is real captured gameplay at 60 fps, which the roadmap asks for before judging the result.
- The time on a graphics card, for the model and for the two fixes.
