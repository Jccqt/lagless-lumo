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
- `compare.py` and `shaders.cs` compare that copy with the app's own shaders.
- `judge.py` compares a trained model with both looks Smooth mode has.
- `still.py` tests safer rules for pixels that count as still.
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

**A second bug: characters shown twice when the camera stands still, now fixed.** To protect HUD text, Smooth mode also
copied every pixel that was still for six real pictures. The background just ahead of a walking character was still
too, so the character's front edge jumped to its new place while the rest moved halfway. Now a long-still pixel that
just changed is copied only if its new content did not come from somewhere nearby in the older picture. `front.py` on
eight game scenes that played no part in choosing the rule
([GitHub run](https://github.com/Jccqt/lagless-lumo/actions/runs/51790400597)):

| Look and rule | Front edge wrong | Text that just changed shows a double | Picture |
| --- | ---: | ---: | ---: |
| Clean, before | 49.7% | 0.1% | 27.61 dB |
| **Clean, now** | 36.3% | 0.2% | 28.10 dB |
| Fluid, before | 49.7% | 2.7% | 28.96 dB |
| **Fluid, now** | 27.3% | 7.5% | 30.85 dB |
| Fluid, never copy a changed pixel | 22.8% | 52.4% | 31.23 dB |

The app's own shader (WARP, a made-up character walking 12 pixels a frame) went from 58.2 to 37.7 levels off at the
front edge in the clean look, and to 11.7 in the fluid look. The clean look gains less because it shows the newer picture
where no guess fits. Some front edges keep a few small wrong pieces. In the fluid look, a little more of the text that
just changed doubles for one picture. The time on a graphics card is not measured. Training is not affected:
`today.py` leaves the HUD history out.

**Next:** train again. `today.py` now has the fixed rule, and the table also shows the fluid look. The model is only
worth building into the app if it clearly beats the fluid look, in the numbers and in the pictures.

## Still open

- Neither source is real captured gameplay at 60 fps, which the roadmap asks for before judging the result.
- The time on a graphics card.
