# Detail model: training

An experiment: a very small network that redraws edges after [Unstretch](../../SETTINGS.md#unstretch)
has solved for the picture the game drew. The app doesn't use it yet. It has to beat Unstretch on games
it was not trained on, within 2 ms of graphics card time for everything together.

- `data.py` makes training pairs from the [screenshots](../../training/screenshots/README.md). Each one is
  shrunk to half size, which gives a crisp known answer. That is drawn smaller, stretched twice and solved.
- `model.py` holds the network and a copy of what the app does today, to compare with.
- `train.py` trains on one game and tests on the other.
- `sweep.py` does that for several sizes, both ways round, and prints one table.
- `colab.ipynb` runs the sweep on Google Colab:
  [open it](https://colab.research.google.com/github/Jccqt/lagless-lumo/blob/feat/detail-model/tools/detail/colab.ipynb).

Needs Python with numpy, pillow and torch. All scores are simulated, on half-size pictures.
