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
- `recording.ps1` judges the models on a game you recorded, in one step. `recording.py` finds the moments it uses.
- `still.py` tests safer rules for pixels that count as still.
- `clue.py` tests which clue knows the right one of two pictures, without training.
- `limit.py` asks how much better any model could get with more pictures to choose from, without training.
- `why.py` splits a trained model's error by cause, without training.
- `truth.py` asks how much a perfect motion search would gain, on scenes whose true motion is known, without training.
- `front.py` tests what happens just ahead of a moving character when the camera stands still.
- `check.py` tests all of it on pictures with known answers. GitHub runs it on every push that changes this folder.

**To train:** open the [notebook on Google Colab](https://colab.research.google.com/github/Jccqt/lagless-lumo/blob/main/tools/smooth/colab.ipynb)
and follow the steps at its top. It needs the L4 GPU and a free Hugging Face account. Trainings with the `lpips` cost take about 40 minutes each there,
the others about 5.

## Where the pictures come from

Every sample is three pictures in a row. The middle one is hidden and is the right answer.

| Source | Learn from | Test on |
| --- | --- | --- |
| Made-up scenes from the [approved screenshots](../../training/screenshots/README.md): a sliding background with moving shapes, glows and a HUD | Digimon Story Time Stranger | Final Fantasy Resonance |
| *Big Buck Bunny*, 60 fps version | 0:15 to 6:40 | 7:00 to 9:40 |
| Recorded PC gameplay, from round 7 on: [24 games, five minutes each](https://huggingface.co/datasets/Shofo/shofo-gameplay-24-games) | 20 games | Palworld, Stardew Valley, Hades and Overcooked! 2 |

Big Buck Bunny is © 2008 Blender Foundation, [www.blender.org](https://peach.blender.org/about/), 60 fps version © 2013
Janus B. Kristensen, under [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/). The notebook downloads it from
[Blender's own site](https://download.blender.org/demo/movies/BBB/). It is not in this repository.

**Recorded gameplay.** The clips have 60 to 169 pictures a second (median of each game), at uneven times. `recording.py` takes three pictures about
1/60 s apart, so hiding the middle one leaves the steps of a 30 fps game. Every second group of three is shrunk to 720 or 684 lines and
stretched back, because most Switch games are softer than PC games.

- **License:** the uploader, Shofo, gives the clips an MIT license that allows training and commercial use. Its page does not mention
  permission from the publishers of the games. The clips are not in this repository and are not used on GitHub.
- **It is not Switch footage.** Many of these games are played with a mouse, which turns the camera faster than a stick does.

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

**Why the models choose wrong** (all simulated). `why.py` splits the error of a trained model by cause, on 8 to 12 pictures
of each kind ([first run](https://github.com/Jccqt/lagless-lumo/actions/runs/52050284789), [second run](https://github.com/Jccqt/lagless-lumo/actions/runs/52051618770)). Most of the numbers are for `c16-l2-aside-edges`:

| Suspect | Finding | Cause? |
| --- | --- | --- |
| The places beside moving edges | In scenes, the 17% to 22% of the picture where two motions meet holds 74% to 87% of the error that a better choice would avoid | **Yes** |
| The pictures on offer there | The model mostly shows the soft blend where a neighbour's motion was right: 43% to 52% of the avoidable error in scenes | **Yes** |
| The loss | It prefers the model where the model is clearly worse than the fluid look in only 1% to 5% of that harm | No |
| The scenes to learn from | On new scenes from the game it learned from, as much of the error is avoidable as on the test game | No |
| Jumps in the hard choice of `other()` | 1% of the avoidable error in fast scenes | No |
| Very bright areas | 2% of the avoidable error in fast scenes | No, though they look bad |
| Only the side (older or newer) or only the motion is wrong | Making one of them right everywhere gives at most 0.4 dB, and sometimes nothing | Not alone |

**Falling back to the fluid look does not help.** Going back wherever the fluid look is closer, which needs the answer, gives 0.04 to 0.4 dB.
Every real rule for it that was tried made fast scenes worse.

**The right motion is the nearest one, not the most different one.** A moving edge leaves a strip that can't be followed, from where the
edge was to where it will be. Halfway in time the edge is in the middle of that strip, so every place belongs to the side it is closer to.
`other()` offered the motion that differs most instead. Which real picture to use follows from the motions too: where they pull apart, only the
newer one shows what appears, and where they close in, only the older one still shows what gets covered. That picks the right one
of two 69% of the time in game scenes and 80% in large, fast ones, where `c16-covers-wide-again` manages 60% and 66%
([GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/52050648810)).

`nearest` and `fill` in `model.py` make one picture from this, without a network. `check.py` tests it on a square that slides over a still
picture: beside its edges the fluid look scores 22.1 dB and the new rules 23.6 and 24.7 dB. `judge.py` on twelve pictures of each kind
([GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/52052595049)):

| | Game scenes | Large, fast things | Film | False edges per million (fast) |
| --- | ---: | ---: | ---: | ---: |
| Fluid look | 28.12 dB | 27.37 dB | 30.23 dB | 2,213 |
| **No network: nearest motion** | 29.88 dB | 29.78 dB | 32.18 dB | 2,388 |
| `c16-l2-aside-edges` (round 4) | 30.19 dB | 30.01 dB | 32.72 dB | 2,158 |

In the pictures, the rule keeps things that the fluid look and round 4 smear, such as a sword and hair at the edge of a moving shape. It
leaves jagged lines where the two sides meet, and more false edges than the fluid look. On
[eight other pictures of each kind](https://github.com/Jccqt/lagless-lumo/actions/runs/52053837221) it was
0.1 dB behind round 4 in game scenes and 0.9 dB behind with large, fast things.
That run also tested the lighter search used from here on, with 72 reads per place instead of 224. It costs 0.04 to 0.15 dB, because it can take
the wrong side within 8 pixels of the middle of a strip.

**The rule is not ready for the app by itself.** With still text on top, in game scenes, it has more specks than the fluid look (1,599 against
1,397 per million) and more wrong still text (7.32% against 6.19%). On film it has slightly less of both
([GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/52056846533)). A model that uses its picture could inherit that, so point 3 of
the bar below matters.

**Short trainings with the new picture** (small models, 1,500 steps, 48 scenes, no film, four starts each, 16 test pictures of each kind;
[first](https://github.com/Jccqt/lagless-lumo/actions/runs/52050766382), [second](https://github.com/Jccqt/lagless-lumo/actions/runs/52052595018) and [third run](https://github.com/Jccqt/lagless-lumo/actions/runs/52053837208)). "Counts from the start" means that the extra pictures
begin with as much weight as the blend, instead of almost none:

| | Game scenes | Large, fast things | Each start (fast) |
| --- | ---: | ---: | --- |
| As round 5 (`c8-covers-wide`) | 31.17 dB | 30.39 dB | 30.63, 29.73, 30.62, 30.56 |
| With the clue about gaps instead (`c8-gap-wide`) | 31.36 dB | 30.46 dB | 30.59, 30.11, 30.54, 30.60 |
| As round 5, counts from the start | 31.07 dB | 30.46 dB | 30.42, 30.47, 30.67, 30.27 |
| Both pictures of the nearest motion, and the clue | 31.79 dB | 31.14 dB | 31.14, 31.02, 31.22, 31.19 |
| **The new picture, counts from the start (`c8-fill-start`)** | 32.03 dB | 31.26 dB | 31.21, 31.36, 31.27, 31.21 |
| The same, with the clue and the wider view | 31.47 dB | 30.97 dB | 30.91, 31.17, 31.05, 30.75 |
| The same as that, with the slower search | 31.88 dB | 31.19 dB | 31.08, 31.18, 31.29, 31.20 |
| `c16-l2-aside-edges`, fully trained | 32.26 dB | 31.21 dB | |

- **The pictures on offer were the problem.** The new one gives about 0.9 dB, more than another start changes. The clue and the
  weight at the start give nothing clear by themselves.
- **The simplest version is the best one.** The model itself does not have to see the clue, or look further out.
- **It holds with four fresh starts** ([GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/52055559158)): 31.31, 31.23, 31.30 and 31.28 dB on
  large, fast things, against 30.59, 30.47, 29.48 and 30.39 dB as round 5. In game scenes, 32.12 against 30.87 dB on average.
- **A few minutes of training now match round 4 on large, fast things.** They stay 0.1 dB behind it in game scenes. Whether a long run adds
  to that is what round 6 has to show.

**Sixth training run.** Both sizes of the simplest version, two starts each, 24,000 steps, and the pictures of round 5. It took about 30
minutes on Colab.
The bar, set before the run. All of it is judged in one GitHub run, on scenes no run has used before (`judge.py` seeds 3012, 3300 backwards
and 3500 fast with 24 pictures, `still.py` seed 3012), against `c16-l2-aside-edges`, the best model so far:

1. Large, fast things: at least 0.3 dB more, no more false edges than the fluid look, and no blocky pieces to see.
2. Game scenes, new scenes backwards and film: at most 0.1 dB lower.
3. Specks and wrong still text: no more than the fluid look.
4. At least 0.2 dB better than the rule without a network on game scenes and on large, fast things. Otherwise the rule is the better choice.

**Result: it missed its bar, by the first point.** The new models score higher than round 4 in every kind of scene, but not cleanly enough.
The best of each size was picked from the Colab table, then judged on new pictures
([GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/52071313139)). All of it is simulated, and the scenes are not those of the tables
above, so compare only inside this one:

| | Game scenes | New scenes backwards | Film | Large, fast things | False edges per million (fast) | Specks per million (scenes) | Wrong still text (scenes) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Fluid look | 28.71 dB | 29.94 dB | 23.78 dB | 27.64 dB | 2,015 | 1,079 | 5.57% |
| No network: nearest motion | 29.96 dB | 31.64 dB | 24.24 dB | 29.38 dB | 2,384 | 1,221 | 6.35% |
| `c16-l2-aside-edges` (round 4) | 30.23 dB | 31.93 dB | 24.34 dB | 29.62 dB | 2,265 | 1,055 | 5.17% |
| **`c16-fill-start`** | 30.37 dB | 32.13 dB | 24.56 dB | 29.93 dB | 2,189 | 1,064 | 5.09% |
| `c8-fill-start` | 30.35 dB | 32.04 dB | 24.49 dB | 29.84 dB | 2,201 | 1,068 | 5.38% |

| The bar | `c16-fill-start` | `c8-fill-start` |
| --- | --- | --- |
| 1. Fast: at least 0.3 dB more than round 4 | Met, just: 0.31 dB | Missed: 0.22 dB |
| 1. Fast: no more false edges than the fluid look | **Missed: 9% more** | **Missed: 9% more** |
| 1. Fast: no blocky pieces to see | **Missed** | **Missed** |
| 2. Other scenes: at most 0.1 dB lower than round 4 | Met: 0.14 to 0.22 dB higher | Met: 0.11 to 0.15 dB higher |
| 3. Specks and wrong still text: no more than the fluid look | Met, on film too | Met, on film too |
| 4. At least 0.2 dB better than the rule without a network | Met: 0.41 dB in game scenes, 0.55 dB fast | Met: 0.39 and 0.46 dB |

- **What it looks like.** In several of the 24 fast pictures, pieces that round 4 breaks up or smears are now cleaner, such as a coat
  behind a moving edge and the grass between two hills. In others, ragged or blocky pieces still show along the edge of a large mover.
- **One scene goes wrong in every model.** A character with a white sword, behind a large dark shape, ends up smeared and doubled. The
  fluid look keeps it whole and is 2.4 to 2.7 dB better there. It is better in none of the other 23 fast scenes.
- **The long run added less than the short ones suggested.** Against round 5 the new picture gave 1.05 dB in short trainings. Against round 4,
  after a full training, it gives 0.31 dB.
- **There is still room, but in choosing.** On eight large, fast scenes, always taking the closest picture, with the new one on offer, would give
  31.04 dB. `c16-fill-start` gets 29.46 dB.
- **On film the rule keeps up.** "Nearest motion, filled" scores 24.66 dB there, 0.1 dB more than `c16-fill-start`. It has more specks and wrong
  still text than the fluid look in game scenes, so it is not ready either.

So the models stay out of the app, and `mix.hlsl` does not get the new picture yet. If a later model passes, that picture has to be added there,
matched with PyTorch, and timed on the GTX 1660 Ti. The target is still about 0.9 ms. The new search reads 72 places where `other()` reads 32, at 1/4
size, and the clue about gaps 32 more. What that costs is not measured.

**Seventh training run: does real gameplay help?** Six rounds on made-up scenes ended up gaining a few tenths of a dB each, so this one
changes only what the models learn from. Round 6's design in both sizes learns from made-up scenes and film, from recorded gameplay, and
from half of each. Two starts each, 24,000 steps.

Four games are never learned from. The first 40% of each clip picks a winner of each size: the highest dB among the models whose LPIPS is no worse
than that of the fluid look and round 4. LPIPS estimates how different two pictures look to people, because dB alone rewards blur. The last 40% gives
the winner its score. The bar, set before the run, against `c16-l2-aside-edges` (round 4):

1. The four games: at least 0.3 dB more on average, and no game worse than the fluid look.
2. The four games: LPIPS no worse than the fluid look or round 4, no more false edges than the fluid look, and no blocky pieces to see.
3. Made-up scenes and film: at most 0.2 dB lower.
4. Specks and wrong still text: no more than the fluid look.

If real gameplay gains less than 0.1 dB over made-up scenes, or less than another start changes, then the pictures to learn from are not what holds the
models back, and the motion search is the next suspect.

**Result: real gameplay is not what was missing.** The models missed the bar. All numbers are measured on the PC clips with the
training scripts, outside the app. First the part that picks winners, averaged over the four games and over two sizes with two starts each:

| Learned from | Picture | LPIPS | False edges per million |
| --- | ---: | ---: | ---: |
| Fluid look, for comparison | 31.77 dB | 0.0510 | 1,706 |
| Round 4, for comparison | 32.37 dB | 0.0474 | 1,972 |
| Made-up scenes and film | 32.43 dB | 0.0461 | 1,936 |
| **Half of each** | 32.45 dB | 0.0471 | 1,725 |
| Real gameplay only | 32.24 dB | 0.0511 | 1,510 |

- **Half real gameplay gained 0.02 dB,** where 0.1 dB was the least that counts. Real gameplay alone lost 0.19 dB, and more on made-up scenes.
- **It does draw cleaner edges:** 11% fewer false edges with half real gameplay. LPIPS is slightly worse.
- **The small model does as well as the large one** on these games, with a third of the numbers.

Then the last part of the four games, which played no part in picking the winners:

| | Average | Palworld | Stardew Valley | Hades | Overcooked! 2 | LPIPS | False edges per million |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Clean look | 28.19 dB | 25.19 | 29.67 | 24.35 | 33.55 | 0.0633 | 6,588 |
| Fluid look | 31.79 dB | 28.65 | 34.55 | 28.10 | 35.85 | 0.0529 | 2,041 |
| `c16-l2-aside-edges` (round 4) | 32.43 dB | 29.09 | 34.58 | 29.83 | 36.21 | 0.0492 | 2,160 |
| `c16-fill-start` (round 6) | 32.44 dB | 29.08 | 34.57 | 29.91 | 36.20 | 0.0484 | 2,208 |
| **`c16-fill-start-mixed`** | 32.42 dB | 29.09 | 34.64 | 29.80 | 36.17 | 0.0489 | 2,052 |
| **`c8-fill-start-mixed`** | 32.44 dB | 29.09 | 34.61 | 29.86 | 36.18 | 0.0492 | 2,013 |
| Closest picture for every pixel, not possible live | 36.46 dB | 33.30 | 37.51 | 33.30 | 41.72 | 0.0349 | 4,281 |

Made-up scenes and film are simulated, on new pictures and all in the same
[GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/52204065872):

| | Game scenes | New scenes backwards | Film | Film backwards | Large, fast things | False edges per million (fast) | Specks per million (scenes) | Wrong still text (scenes) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Fluid look | 29.75 dB | 28.23 dB | 29.68 dB | 30.93 dB | 28.19 dB | 2,188 | 1,467 | 6.27% |
| `c16-l2-aside-edges` (round 4) | 30.90 dB | 30.16 dB | 31.23 dB | 32.30 dB | 28.92 dB | 2,394 | 1,483 | 6.37% |
| `c16-fill-start` (round 6) | 31.24 dB | 30.37 dB | 31.44 dB | 32.34 dB | 29.32 dB | 2,316 | 1,497 | 6.35% |
| **`c16-fill-start-mixed`** | 31.19 dB | 30.36 dB | 30.81 dB | 32.37 dB | 29.23 dB | 2,270 | 1,555 | 6.97% |
| **`c8-fill-start-mixed`** | 31.14 dB | 30.34 dB | 30.80 dB | 32.39 dB | 29.29 dB | 2,285 | 1,564 | 6.67% |

| The bar | `c16-fill-start-mixed` | `c8-fill-start-mixed` |
| --- | --- | --- |
| 1. At least 0.3 dB more than round 4 | **Missed: 0.00 dB** | **Missed: 0.01 dB** |
| 1. No game worse than the fluid look | Met | Met |
| 2. LPIPS no worse than the fluid look or round 4 | Met | Met: the same as round 4 |
| 2. No more false edges than the fluid look | **Missed: 0.6% more** | Met: 1% fewer |
| 2. No blocky pieces to see | **Missed** | **Missed** |
| 3. Made-up scenes and film: at most 0.2 dB lower than round 4 | **Missed on film: 0.42 dB lower** | **Missed on film: 0.43 dB lower** |
| 4. Specks and wrong still text: no more than the fluid look | **Missed in scenes**, met on film | **Missed in scenes**, met on film |

- **The models do beat the fluid look on real gameplay,** by about 0.6 dB on average: 1.7 dB in Hades, 0.4 dB in Palworld, 0.3 dB in Overcooked! 2 and
  under 0.1 dB in Stardew Valley.
- **In the hardest pieces,** they keep glowing rings in Hades and the cook's hat in Overcooked! 2 that the fluid look loses. A flowing tail and a
  creature close to the camera in Palworld stay ragged, softer than in round 4. In one Stardew Valley piece they smear a railing that the fluid look keeps.
- **Real gameplay costs a little elsewhere.** There are 6% to 7% more specks than in the fluid look, and a little more wrong still text. The loss on film
  comes mostly from a few of the twelve pictures: the average gain over the fluid look, picture by picture, is the same as round 4's.
- **The hardest made-up pieces fail in the same way for everyone** (looked at three of the eight parts of the fast-scene picture). Where a large shape passes over
  text, the letters break up in the fluid look and in every model, and the shape's edge lands in the wrong place. On one soft background the models also
  draw blocky patches that the fluid look keeps smooth.
- **Rounds 4, 6 and 7 all stop at the same 32.4 dB** on these games. More steps, bigger models, another picture and other pictures to learn from did not move it.

**Eighth training run: does another cost make it choose better?** Every model learns from half made-up and half real pictures, because
that draws the fewest false edges without losing dB. Three costs are added to today's, in both sizes with two starts each, 24,000 steps:

- `choose`: a soft blend pays for the wrong picture in it.
- `lpips`: looking different costs something.
- Both together.

The models of round 7 are the same without those costs, so they are compared in the same table. The bar stays as in round 7. When two models are less than
0.05 dB apart, the one with the better LPIPS wins, because that little is luck. Decided before the run: a cost helps if, with both starts, it either gains
0.1 dB, or lowers LPIPS by 0.0020 while losing at most 0.05 dB. If neither cost helps, training is not what holds the models back. There is no long ninth
round, because its condition was that real gameplay gains at least 0.1 dB. **The motion search is next either way.**

**Result: neither cost helps.** Measured on the PC clips with the training scripts, outside the app. First the part that picks winners, averaged over
the four games. Each cell has both starts:

| Cost added to today's | Size | Picture | LPIPS | False edges per million |
| --- | --- | ---: | ---: | ---: |
| None (round 7's winner) | c16 | 32.46 dB | 0.0469 | 1,748 |
| None (round 7's winner) | c8 | 32.47 dB | 0.0473 | 1,711 |
| `choose` | c16 | 32.30 / 32.34 dB | 0.0468 / 0.0469 | 2,006 / 1,982 |
| `choose` | c8 | 32.34 / 32.24 dB | 0.0466 / 0.0472 | 2,016 / 2,018 |
| **`lpips`** | c16 | 32.46 / 32.44 dB | 0.0461 / 0.0461 | 1,822 / 1,813 |
| **`lpips`** | c8 | 32.42 / 32.40 dB | 0.0463 / 0.0466 | 1,852 / 1,795 |
| Both | c16 | 32.33 / 32.32 dB | 0.0466 / 0.0466 | 1,997 / 2,017 |
| Both | c8 | 32.34 / 32.29 dB | 0.0462 / 0.0468 | 2,058 / 2,026 |

- **`lpips` lowers LPIPS by 0.0006 to 0.0009,** where 0.0020 was the least that counts. It draws 4% to 8% more false edges.
- **`choose` loses 0.12 to 0.23 dB** and draws 13% to 18% more false edges. Making the model commit to one picture makes its mistakes harder.

Then the last part of the four games, which played no part in picking the winners:

| | Average | Palworld | Stardew Valley | Hades | Overcooked! 2 | LPIPS | False edges per million |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Fluid look | 31.79 dB | 28.65 | 34.55 | 28.10 | 35.85 | 0.0529 | 2,041 |
| `c16-l2-aside-edges` (round 4) | 32.43 dB | 29.09 | 34.58 | 29.83 | 36.21 | 0.0492 | 2,160 |
| `c16-fill-start-mixed` (round 7) | 32.42 dB | 29.09 | 34.64 | 29.80 | 36.17 | 0.0489 | 2,052 |
| **`c16-fill-start-mixed-lpips`** | 32.44 dB | 29.08 | 34.59 | 29.84 | 36.25 | 0.0482 | 2,118 |
| **`c8-fill-start-mixed-lpips`** | 32.38 dB | 29.04 | 34.54 | 29.78 | 36.17 | 0.0485 | 2,176 |

Made-up scenes and film are simulated, with the same pictures as in round 7's table, all in the same
[GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/52287679429):

| | Game scenes | New scenes backwards | Film | Film backwards | Large, fast things | False edges per million (fast) | Specks per million (scenes) | Wrong still text (scenes) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Fluid look | 29.75 dB | 28.23 dB | 29.68 dB | 30.93 dB | 28.19 dB | 2,188 | 1,467 | 6.27% |
| `c16-l2-aside-edges` (round 4) | 30.90 dB | 30.17 dB | 31.23 dB | 32.30 dB | 28.92 dB | 2,394 | 1,483 | 6.37% |
| `c16-fill-start-mixed` (round 7) | 31.19 dB | 30.36 dB | 30.81 dB | 32.37 dB | 29.23 dB | 2,270 | 1,555 | 6.97% |
| **`c16-fill-start-mixed-lpips`** | 31.27 dB | 30.34 dB | 30.91 dB | 32.35 dB | 29.33 dB | 2,278 | 1,517 | 6.63% |
| **`c8-fill-start-mixed-lpips`** | 31.16 dB | 30.27 dB | 31.04 dB | 32.38 dB | 29.27 dB | 2,324 | 1,506 | 6.67% |

| The bar | `c16-fill-start-mixed-lpips` | `c8-fill-start-mixed-lpips` |
| --- | --- | --- |
| 1. At least 0.3 dB more than round 4 | **Missed: 0.01 dB** | **Missed: 0.05 dB less** |
| 1. No game worse than the fluid look | Met | **Missed by 0.01 dB** in Stardew Valley |
| 2. LPIPS no worse than the fluid look or round 4 | Met | Met |
| 2. No more false edges than the fluid look | **Missed: 4% more** | **Missed: 7% more** |
| 2. No blocky pieces to see | Not looked at | Not looked at |
| 3. Made-up scenes and film: at most 0.2 dB lower than round 4 | **Missed on film: 0.32 dB lower** | Met: 0.19 dB lower on film |
| 4. Specks and wrong still text: no more than the fluid look | **Missed in scenes**, met on film | **Missed in scenes**, met on film |

Longer runs, bigger models, another picture, other pictures to learn from and other costs have now all been tried. **Rounds 4, 6, 7 and 8 all stop at 32.4 dB on real games.**

**Would a better motion search help?** `truth.py` answers that without training. In a made-up scene the true motion is known, so every look and model can
work with it instead of the motion found today. Simulated, 12 new pictures of each kind, in the same GitHub run:

| | Game scenes: found today | True motion | Gain | Large, fast things: found today | True motion | Gain |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Fluid look | 28.17 dB | 29.29 dB | 1.12 | 29.23 dB | 29.92 dB | 0.69 |
| Nearest motion, a rule without a network | 30.09 dB | 31.00 dB | 0.91 | 30.05 dB | 30.88 dB | 0.83 |
| `c16-l2-aside-edges` (round 4) | 30.53 dB | 31.45 dB | 0.92 | 30.32 dB | 30.74 dB | 0.42 |
| `c16-fill-start-mixed` (round 7) | 30.70 dB | 31.47 dB | 0.77 | 30.63 dB | 31.35 dB | 0.72 |
| `c16-fill-start-mixed-lpips` | 30.66 dB | 31.56 dB | 0.90 | 30.68 dB | 31.27 dB | 0.59 |
| Closest picture in every square, not possible live | 32.46 dB | 33.14 dB | 0.68 | 33.59 dB | 34.11 dB | 0.52 |

- **Yes, by at most 0.4 to 0.9 dB for these models as they are.** A real search will get only part of that. Training again on better motion could add some,
  because these models learned from today's faulty motion.
- **Where today's motion is trusted, it is right:** only about 1% of it puts things more than one pixel off. The faults are in the 21% to 23% of the picture that
  is not trusted. There, more than 60% is over one pixel off and almost 40% over four pixels. Part of that is glows and places that only one of the two real
  pictures shows, where no search can find a match.
- **A finer motion field is not needed.** True motion for every pixel gains only about 0.1 dB over true motion at today's 1/4 size.
- **It does not clean up false edges.** With true motion the models draw up to 12% more of them, and never clearly fewer.
- **Choosing keeps its own room.** Even with true motion the models stay 1.6 to 3.4 dB behind the closest picture. Rounds 6 to 8 could not close that gap.

So the next work is better motion in the places that are not trusted, tried without training first. Another training is worth running only when a new
search gains there.

**A model that passes still has to prove itself on a Switch.** Whether the smearing matters at the speeds of a real Switch game is not known, and
neither is the time on a graphics card. Round 4 already runs as shaders, so `time.ps1` can time that one first.

`mix.hlsl` does not have the new clue or the wider view. Since the models that use them are no better, it does not need them.

**A choice that can flip.** The two extra pictures use one of several nearby motions. In one test pair, picture noise alone changed
which one won, and shaders and PyTorch then differed by 0.7 dB. The test scenes now have the same noise every time. In live
video such a flip could show as flicker. That is not measured.

## Judge a real game

Made-up scenes can't show whether the smearing matters at the speeds real games have. A recording can:

1. In Lagless Lumo, press **Ctrl+R** and play for two or three minutes with plenty of movement: a turning camera, running,
   a fight. A game that runs at 60 fps is best.
2. Once only: install [Python 3](https://www.python.org/downloads/), then `python -m pip install torch numpy pillow` and
   `winget install Gyan.FFmpeg`. Open a new terminal after that.
3. Run this from the repository root, with your own folder. A folder means the newest recording in it:

```powershell
powershell -ExecutionPolicy Bypass -File tools\smooth\recording.ps1 "D:\Videos\Recordings"
```

It hides every second new picture, lets each look and model make it up, and compares that with the hidden one: once at 24 moments
spread over the recording, once at the 24 that change most. The numbers and the worst pieces go in a folder next to the recording.
**Everything stays on your PC.** Keep that folder out of Git.

- Repeated pictures, missed frames, uneven steps and cuts are left out, because the hidden picture would then be a wrong answer.
- **At 60 fps** this is the same game as if it ran at 30 fps, which is what Smooth mode is for. **At 30 fps** the step is twice as
  large as in the app, so the test is harder than live play.
- The HUD history is not part of it, so still text looks worse here than in the app.
- It runs on the processor, so expect about ten minutes (an estimate). It does not measure speed. `time.ps1` does that.

## Still open

- A better motion search where today's motion is not trusted. `truth.py` says how much there is to gain.
- No recording from a Switch has been judged yet. The [tool for it](#judge-a-real-game) is ready.
- The time on a graphics card, for the model and for the two fixes.
