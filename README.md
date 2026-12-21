<p align="center"><img src="assets/logo.png" alt="Lagless Lumo logo: a hand-drawn screen with a glowing firefly" width="128"></p>

# Lagless Lumo

**Lagless Lumo is a free, open-source, low-latency capture card viewer for Windows: play your
Nintendo Switch (or any HDMI console) on your PC screen through a USB capture card with almost no
delay, and record or screenshot it without slowing the picture. A lightweight OBS alternative for
playing, not streaming.**

[![Build](https://github.com/Jccqt/lagless-lumo/actions/workflows/build.yml/badge.svg)](https://github.com/Jccqt/lagless-lumo/actions/workflows/build.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
![Windows 10 and 11](https://img.shields.io/badge/Windows-10%20%7C%2011-informational)

> **Status: early version (0.1).** It builds and runs, and testing on real hardware has just
> started. Bug reports with your log file are very welcome.

**[1080p60 enhancement roadmap](ROADMAP.md)** — We're exploring how your PC can make Switch
games look sharper and move more smoothly while keeping the low-delay viewer available.
See [Labs](SETTINGS.md#labs) for what you can try today.

## What it does

- **Shows your console on your PC with the least delay.** The app itself adds about 0.5 ms.
- **Plays the sound** through your speakers or headphones.
- **Records to MP4** with your graphics card's video encoder, so the live picture never waits.
- **Takes screenshots** as PNG files, with one key.
- **Remembers your settings**, so it opens the way you left it.
- **Game presets** for Nintendo Switch games, so you don't have to know what vsync is.
- **Optional extras, off by default:** Restore, which sharpens 720p games the Switch stretches to
  1080p; FSR 1 upscaling for big screens; and Smooth mode, which shows 30 fps games at 60 for about
  17 ms more delay. See [SETTINGS.md](SETTINGS.md).
- **Comes back by itself** if the signal drops, for example when you undock the Switch.
- **One small exe.** No installer, no account, no internet.

## Quick start

**You need:** Windows 10 or 11 (64-bit), a USB capture card that Windows sees as a camera (most
cards are), a USB 3 port, and a graphics card with Direct3D 11 (almost every PC from the last
10 years).

1. **Get the app.** There are no releases yet. Open the
   [Actions tab](https://github.com/Jccqt/lagless-lumo/actions/workflows/build.yml), click the
   newest run with a green check, and download **LaglessLumo-windows-x64** under **Artifacts** (you
   need to be signed in to GitHub). Unzip it anywhere, for example in Downloads.
2. **Connect.** Console HDMI to the card's **HDMI IN**, card to a **USB 3** port (often blue).
   Close other apps that might use the card (OBS, Discord, the Camera app, browser tabs).
3. **Run `LaglessLumo.exe`.** It finds the card and the fastest format by itself. Press **F** for
   fullscreen.

Nothing is installed. To remove it, delete the folder.

## How to use it

- **Settings:** click the **gear button** in the top-right corner, or press **Tab**. In fullscreen
  the button hides so nothing covers the game, and **Tab** still opens the settings.
- **Fullscreen:** press **F**, press **Alt+Enter**, or double-click the picture. **Esc** leaves it.
- **Record:** press **Ctrl+R** to start, and again to stop.
- **Screenshot:** press **P**.

| Key | What it does |
| --- | --- |
| Tab | Open or close the settings |
| F (or Alt+Enter, or double-click) | Fullscreen on or off |
| Esc | Close the settings, or leave fullscreen |
| M | Mute or unmute |
| V | Vsync on or off |
| R | Switch between limited (TV) and full (PC) color range |
| I | Show or hide the stats in the title bar |
| P | Take a screenshot |
| Ctrl+R | Start or stop recording |

**Every key can be changed** in Settings > Hotkeys. None of the defaults use the F1 to F12 keys,
since not every keyboard has them.

**The settings** have six tabs: **Video**, **Sound**, **Display**, **Recording**, **Hotkeys** and
**Labs** (picture experiments: upscaling, Restore and Smooth mode).
The most used options come first. **[SETTINGS.md](SETTINGS.md) explains every setting** in plain
words.

**Recordings and screenshots** go in the **Recordings** and **Screenshots** folders next to the
app, named with the date and time. You can pick another folder in Settings > Recording.

## Game presets

Not sure which settings to use? Pick your game in **Settings > Display > Game preset**.

| Vsync off: lowest delay | Vsync on: no tearing |
| --- | --- |
| Mario Kart 8 Deluxe | Zelda: Breath of the Wild |
| Super Smash Bros. Ultimate | Zelda: Tears of the Kingdom |
| Splatoon 3 | Animal Crossing: New Horizons |
| | Pokemon Scarlet and Violet |
| | Super Mario Odyssey |

Fast games where every millisecond counts get vsync off. Slower games, where a clean picture
matters more, get vsync on. [What vsync is](SETTINGS.md#vsync).

## Tested on

| Part | Model |
| --- | --- |
| Graphics card | NVIDIA GeForce GTX 1660 Ti |
| Processor | AMD Ryzen 5 3600 |
| Memory | 16 GB |
| Capture card | Acasis VC-002 Pro |
| Console | Nintendo Switch, newer model with the longer battery (HAC-001(-01)), 1080p60 |
| Monitor | 120 Hz, no G-Sync or FreeSync |

Other capture cards should work too. If you try one, please open an issue saying how it went, so it
can be added here.

## Why it's fast

- **Raw video.** It asks the card for uncompressed video, so nothing has to be unpacked.
- **Newest frame only.** If a newer frame arrives before the last one is shown, the old one is
  skipped. Frames never wait in a line.
- **Straight to the screen.** The picture is converted on the graphics card and shown the moment
  it's ready.
- **Extras stay out of the way.** Recording and screenshots run on their own threads. The live
  picture hands them a frame it already has and never waits for them.

The title bar shows the **in-app delay**: from a frame arriving to it being handed to Windows. The
card, the USB cable and your monitor add their own delay on top, which no app can measure.

## FAQ

**Is there a lower-latency way to play Nintendo Switch on a PC than OBS?**
Yes. OBS is made for streaming and recording, so it mixes scenes and keeps a few frames in a
queue. Lagless Lumo only shows the newest frame, which keeps the delay as low as your capture card
allows.

**Which capture cards work?**
Most USB capture cards that show up in the Windows Camera app (called UVC cards). It has been tested
with the Acasis VC-002 Pro. Cards that send uncompressed video (NV12 or YUY2) give the lowest delay.

**Can I record my gameplay?**
Yes. Press **Ctrl+R**. It records an MP4 with sound, using your graphics card's encoder when it can.

**Does recording add delay?**
It's built not to. The recorder gets a copy of each frame after the picture already has it, and
works on its own thread. If the encoder falls behind, it skips a frame in the recording, never on
your screen.

**Why is my picture washed out or too dark?**
Press **R** to switch the color range. See [Full color range](SETTINGS.md#full-color-range).

**Is it free?**
Yes, free and open source under the MIT license. No ads, no account.

**Does it work on Mac or Linux?**
Not yet. It uses Windows parts (Media Foundation and Direct3D 11) to stay fast.

## If Windows blocks the app

The app is not code-signed yet, so Windows may stop it.

- **"Windows protected your PC" (SmartScreen):** click **More info**, then **Run anyway**.
- **A message about Smart App Control:** there is no "run anyway" button, and building the app
  yourself does not help, because Smart App Control can block programs compiled on your own PC too.
  You can run it on a PC where Smart App Control is off, or turn it off under
  **Windows Security > App & browser control > Smart App Control settings**. Before you do: on older
  Windows 11 builds it cannot be turned back on without resetting Windows. Microsoft says recent
  updates removed that limit, so update Windows first if you want to be able to turn it back on.

There is no date yet for a signed build. The exe on the Actions page is built from this source by
GitHub, so you can check exactly what you run.

## Troubleshooting

The log file `lagless-lumo.log` sits next to `LaglessLumo.exe`. Please attach it to bug reports.

| What you see | What to try |
| --- | --- |
| "No capture card found" | Try another USB 3 port, and check the card shows up in the Windows Camera app. |
| "Could not open" the device | Another app is using it. Close OBS, Discord, the Camera app and browser tabs, then pick the device again in Settings > Video. |
| "Waiting for video" or a black picture | Check the HDMI cable and that the console is on and docked. The picture comes back by itself. Copy-protected (HDCP) video shows as black. |
| A note about MJPEG or a low frame rate | The card is sending compressed or slower video. Pick NV12 or YUY2 in Settings > Video, and use a USB 3 port. |
| Wrong device | Pick it in Settings > Video > Device, or run `--list` and use `--device`. |
| Colors washed out or too dark | Press R. |
| No sound | Pick the card in Settings > Sound > Sound input. Check the Windows default output too. |
| The app closed by itself | A report called `lagless-lumo-crash.txt` is saved next to the app. Please attach it to a bug report. |

## Command-line options

Most people never need these. Run `LaglessLumo.exe --list` from Command Prompt or PowerShell to
see every capture device, its formats and the audio inputs.

| Option | Meaning |
| --- | --- |
| `--device <n or name>` | Video device, by number from `--list` or part of its name |
| `--resolution <WxH>` | `1920x1080` (default), `1080p`, `720p`, `4k`, ... |
| `--fps <n>` | Frame rate, default `60` |
| `--format <f>` | `auto` (default), `nv12`, `yuy2`, `mjpg` or `rgb24` |
| `--audio <name>` | Audio input to play, by part of its name |
| `--no-audio` | No sound |
| `--fullscreen` | Start fullscreen |
| `--vsync` | Start with vsync on |
| `--full-range` | Start with full (PC) color range |
| `--help` | Show all options |

They apply to that one run only and don't change your saved settings.

## Building from source

You need Visual Studio 2022 or newer (with **Desktop development with C++**) and CMake 3.20 or
newer.

```
cmake -S . -B build -A x64
cmake --build build --config Release
```

The app is at `build\Release\LaglessLumo.exe`.

| File in `src/` | Job |
| --- | --- |
| `main.cpp` | Starts up, reads options, prints `--list` |
| `app.cpp` | Window, render thread, keys, settings panel, recording and screenshot controls |
| `video_capture.cpp` | Opens the card, picks the format, keeps only the newest frame |
| `renderer.cpp` | Direct3D 11: uploads the frame, converts it to RGB, shows it, draws the settings |
| `overlay.cpp` | Where the settings button, panel and messages go on screen |
| `audio_passthrough.cpp` | Plays the card's sound on your speakers |
| `recorder.cpp` | Records MP4 files on its own thread |
| `screenshot.cpp`, `frame_copy.cpp` | Saves PNG screenshots; copies frames for the recorder and screenshots |
| `hotkeys.cpp` | The changeable keys |
| `crash_report.cpp` | Saves a report if the app closes because of an error |
| `device_info.cpp` | Finds the card and its matching audio input |
| `options.cpp`, `settings.cpp`, `paths.cpp`, `log.cpp` | Command-line options, the settings file, save folders and the log file |

## Contributing

Contributions that keep Lagless Lumo simple and fast are welcome. [CONTRIBUTING.md](CONTRIBUTING.md)
is one short page.

## How it started

Lagless Lumo was started by [Jccqt](https://github.com/Jccqt), and its early version was built with
Claude Duet, Anthropic's assistant app.

## License

[MIT](LICENSE). The FSR 1 upscaler is AMD's code, also under the MIT license; see
[third_party/fsr1](third_party/fsr1). Restore's network was trained for this app (see
[tools/restore](tools/restore)); its design follows Anime4K's small CNN shaders (MIT, bloc97).
