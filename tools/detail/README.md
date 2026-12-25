# Detail model: training

An experiment: a very small network that redraws edges after [Unstretch](../../SETTINGS.md#unstretch)
has solved for the picture the game drew. The app doesn't use it yet. It has to beat Unstretch on games
it was not trained on, within 2 ms of graphics card time for everything together.

- `data.py` makes training pairs from the [screenshots](../../training/screenshots/README.md). Each one is
  shrunk to half size, which gives a crisp known answer. That is drawn smaller, stretched twice and solved.
- `model.py` holds the network and a copy of what the app does today, to compare with.
- `train.py` trains on one game and tests on the other.
- `sweep.py` does that for several versions, both ways round, and prints one table.
- `astext.py` turns a trained model into text to copy out of the notebook, and back.
- `real.py` runs trained models on real captures, to look at.
- `speed.cs` times each design's work on this PC's graphics card (`dotnet run tools/detail/speed.cs`).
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

## Round 2

Run on Google Colab (T4) on December 24, 2026: 24,000 steps each. **Simulated**, on the same test pictures as round 1.

| Model | Two by two | Enlarging step | Tested on Final Fantasy | Tested on Digimon |
| --- | --- | --- | ---: | ---: |
| Unstretch today | | FSR 1 | 30.67 / 0.9681 | 29.91 / 0.9469 |
| 8 channels, 2 layers | no | FSR 1 | 32.18 / 0.9754 | 31.17 / 0.9578 |
| **8 channels, 2 layers** | no | plain | **32.45 / 0.9771** | **31.33 / 0.9598** |
| 12 channels, 2 layers | yes | FSR 1 | 31.45 / 0.9719 | 30.71 / 0.9538 |
| 12 channels, 2 layers | yes | plain | 31.71 / 0.9738 | 30.49 / 0.9519 |
| 16 channels, 2 layers | yes | FSR 1 | 31.65 / 0.9734 | 30.82 / 0.9548 |
| 16 channels, 2 layers | yes | plain | 31.99 / 0.9749 | 30.87 / 0.9555 |

The smallest design does best, and better without FSR 1's step. It matches round 1's 16 channels, which were too slow.
Working on two by two pixels at a time costs too much quality.

Round 3 trains that design four ways, to stop the halos described under [Speed](#speed): as it is, never going past the
small pixels around, with an extra cost for halos, and that with more noise in the training pictures.

## Round 3

Run on Google Colab (T4) on December 25, 2026: round 2's winner, 24,000 steps each. **Simulated**. Halos are the pixels
more than 8 levels past everything the known answer has around them.

| Version | Tested on Final Fantasy | Halos | Tested on Digimon | Halos |
| --- | ---: | ---: | ---: | ---: |
| Unstretch today | 30.67 / 0.9681 | 0.16% | 29.91 / 0.9469 | 0.27% |
| As it is | 32.46 / 0.9772 | 0.18% | 31.32 / 0.9591 | 0.26% |
| **Held between the small pixels around** | 31.92 / 0.9760 | **0.08%** | 31.07 / 0.9572 | **0.11%** |
| Extra cost for halos | 32.27 / 0.9763 | 0.10% | 31.13 / 0.9577 | 0.15% |
| Extra cost and more noise | 32.10 / 0.9731 | 0.11% | 31.10 / 0.9527 | 0.15% |

**Measured** on five real captures of Final Fantasy Resonance, with the models trained on Digimon. There is no known answer
here. Halos are pixels past the captured brightness within two pixels.

| Version | Past by 8 levels | Past by 20 levels | Strong edges, against the capture |
| --- | ---: | ---: | ---: |
| Unstretch today | 1.54% | 0.122% | 1.07 times as steep |
| As it is | 1.95% | 0.364% | 1.12 |
| **Held between the small pixels around** | **1.02%** | **0.061%** | 1.10 |
| Extra cost for halos | 1.33% | 0.210% | 1.10 |
| Extra cost and more noise | 0.89% | 0.153% | 1.10 |

**Decision:** the held version is the best of them: a little crisper than Unstretch today, with fewer halos. Side by
side, the difference is hard to see even at three times the size, so it stays out of the app for now. Round 1's model with 155 times
as many numbers scored only about 1 dB higher, so a bigger network on one picture is not the way to a clear step up.

## Speed

**Measured** on a GTX 1660 Ti on December 24, 2026 with `speed.cs`: Direct3D 11 timestamps, made-up weights,
outside the app. The budget for reconstruction is 2 ms and Unstretch takes about 1.15 ms of it, so the model has
about 0.85 ms.

| Channels, layers | Two by two | 1216 × 684 drawn | 1384 × 778 drawn |
| --- | --- | ---: | ---: |
| 8, 1 | no | 0.67 ms | 0.83 ms |
| 8, 2 | no | 0.85 ms | 1.07 ms |
| 8, 4 | no | 1.21 ms | 1.52 ms |
| 16, 2 | no | 2.07 ms | 2.66 ms |
| 12, 2 | yes | 0.77 ms | 0.96 ms |
| 16, 2 | yes | 0.98 ms | 1.21 ms |
| 16, 4 | yes | 1.33 ms | 1.67 ms |
| 24, 2 | yes | 1.91 ms | 2.44 ms |

Round 1's 16 channels do not fit. Leaving out FSR 1's enlarging step would free some time, not measured yet.

On five real captures of Final Fantasy Resonance, the 16 channel model looks slightly crisper than Unstretch today.
It also goes further past the captured brightness around edges: more than 20 levels on 0.04 to 0.71% of
pixels, against 0.01 to 0.24% today.
