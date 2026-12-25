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
- `check.py` tests all of it on pictures with known answers. GitHub runs it on every push that changes this folder.

**To train:** open the [notebook on Google Colab](https://colab.research.google.com/github/Jccqt/lagless-lumo/blob/feat/smooth-model/tools/smooth/colab.ipynb),
pick the A100 GPU (or L4, or T4) under **Runtime > Change runtime type**, and choose **Runtime > Run all**.

## Where the pictures come from

Every sample is three pictures in a row. The middle one is hidden and is the right answer.

| Source | Learn from | Test on |
| --- | --- | --- |
| Made-up scenes from the [approved screenshots](../../training/screenshots/README.md): a sliding background with moving shapes, glows and a HUD | Digimon Story Time Stranger | Final Fantasy Resonance |
| *Big Buck Bunny*, 60 fps version | 0:15 to 6:40 | 7:00 to 9:40 |

Big Buck Bunny is © 2008 Blender Foundation, [www.blender.org](https://peach.blender.org/about/), 60 fps version © 2013
Janus B. Kristensen, under [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/). The notebook downloads it from
[Blender's own site](https://download.blender.org/demo/movies/BBB/). It is not in this repository.

## Still open

- `today.py` has not been compared with the real shaders on the same pictures.
- Neither source is real captured gameplay at 60 fps, which the roadmap asks for before judging the result.
- The time on a graphics card.
