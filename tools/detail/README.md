# Detail model: training

An experiment: a very small network that redraws edges after [Unstretch](../../SETTINGS.md#unstretch)
has solved for the picture the game drew. The app doesn't use it yet. It has to beat Unstretch on games
it was not trained on, within 2 ms of graphics card time for everything together.

- `data.py` makes training pairs from the [screenshots](../../training/screenshots/README.md). Each one is
  shrunk to half size, which gives a crisp known answer. That is drawn smaller, stretched twice and solved.
- `model.py` holds the network and a copy of what the app does today, to compare with.
- `train.py` trains on one game and tests on the other.
- `sweep.py` does that for several sizes, both ways round, and prints one table.
- `real.py` runs trained models on real captures, to look at.
- `colab.ipynb` runs the sweep on Google Colab:
  [open it](https://colab.research.google.com/github/Jccqt/lagless-lumo/blob/feat/detail-model/tools/detail/colab.ipynb).

Needs Python with numpy, pillow and torch. All scores are simulated, on half-size pictures.

## Round 1

Run on Google Colab (T4) on December 24, 2026: 6,000 steps each, trained on one game and tested on the other.
**Simulated**, PSNR in dB and SSIM. The captured picture scores 29.08 / 0.9556 on Final Fantasy Resonance
and 28.27 / 0.9237 on Digimon Story Time Stranger.

| Model | Numbers | Tested on Final Fantasy | Tested on Digimon |
| --- | ---: | ---: | ---: |
| Unstretch today | | 30.67 / 0.9681 | 29.91 / 0.9469 |
| 8 channels, 1 layer | 1,376 | 31.91 / 0.9742 | 30.95 / 0.9561 |
| 8 channels, 2 layers | 1,960 | 32.05 / 0.9749 | 31.07 / 0.9567 |
| 8 channels, 2 layers, 12 terms | 2,252 | 32.05 / 0.9748 | 31.02 / 0.9567 |
| 8 channels, 4 layers | 3,128 | 32.23 / 0.9757 | 31.24 / 0.9586 |
| 16 channels, 2 layers | 6,216 | 32.45 / 0.9764 | 31.38 / 0.9597 |
| 64 channels, 8 layers, 12 terms | 304,012 | 33.49 / 0.9797 | 32.14 / 0.9644 |

Every size beats Unstretch on the game it never saw. The scores hardly differ between seen and unseen
pictures for the small sizes, so they are held back by their size and not by the number of pictures.

Round 2 looks for the same quality at a lower cost: working on two by two pixels at a time, leaving out
FSR 1's enlarging step, and training four times longer.
