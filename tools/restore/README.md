# Restore: training and export

Restore is a small neural network (Anime4K-style: 6 layers of 4 channels, about 1.9k
multiply-adds per pixel) that undoes the blur of the Switch stretching a 720p game to 1080p.

- `train.py` trains it from 1080p frames captured from a 720p game (see the comments there for
  how the training pairs are made). The frames it was trained on are not in this repository.
- `restore_weights.npz` holds the trained weights the app uses.
- `export_hlsl.py` turns the weights into `src/shaders/restore.hlsl` and
  `src/restore_weights.inc` (the same weights for the self-test's CPU reference).

The app also measures where the console's 3-pixel stretch pattern lines up in the picture
(`DetectStretch` in `src/frame_gen_logic.cpp`) and gives that to the network.
