<p align="center"><img src="assets/logo.png" alt="Lagless Lumo logo: a hand-drawn screen with a glowing firefly" width="128"></p>

# Lagless Lumo

[![Build](https://github.com/Jccqt/lagless-lumo/actions/workflows/build.yml/badge.svg)](https://github.com/Jccqt/lagless-lumo/actions/workflows/build.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
![Windows 10 and 11](https://img.shields.io/badge/Windows-10%20%7C%2011-informational)

**A small, open-source, low-latency viewer for HDMI capture cards on Windows.**

Plug a game console (like a Nintendo Switch) into a USB capture card, open Lagless Lumo, and play on
your PC screen with as little delay as your hardware allows.

> **Status: early version (0.1).** It builds and runs, and testing on real hardware has just
> started. Bug reports with your log file are very welcome.

## What Lagless Lumo is and isn't

| It is | It isn't |
| --- | --- |
| A window that shows your capture card's video and plays its sound | A recorder or streaming tool |
| Tuned for the lowest delay: raw video when the card offers it, newest frame only, no queues | A place for overlays, filters or effects |
| One small exe that uses only what Windows already has | Something that needs an installer, an account or the internet |

Every change to the project is measured against this: it should keep the app simple and the delay
low.

## Why it's fast

- **Raw video.** It asks the card for uncompressed video when it can, so nothing has to be unpacked.
- **Newest frame only.** If a newer frame arrives before the last one is shown, the old one is
  dropped. Frames never wait in a line.
- **Straight to the screen.** The picture is converted on the graphics card and shown the moment
  it's ready, with vsync off by default.
- **First in line.** The app asks Windows to treat it like a game: high priority, no power saving,
  and a precise timer.

In testing, the app itself adds about 0.5 ms from a frame arriving to it being handed to Windows.
The card, the USB link and your monitor add their own delay on top.

## Quick start

**You need** Windows 10 or 11 (64-bit), a USB capture card that Windows sees as a camera (most UVC
cards), a USB 3 port, and a graphics card with Direct3D 11.

1. **Get the app.** There are no releases yet. Open the
   [Actions tab](https://github.com/Jccqt/lagless-lumo/actions/workflows/build.yml), click the
   newest run with a green check, and download **LaglessLumo-windows-x64** under **Artifacts** (you
   need to be signed in to GitHub). Unzip it anywhere.
2. **Connect.** Console HDMI to the card's **HDMI IN**, card to a USB 3 port. Close other apps that
   might use the card (OBS, Discord, the Camera app, browser tabs).
3. **Run `LaglessLumo.exe`.** It finds the card and its best low-delay format by itself. Press
   **F11** for fullscreen.

Nothing is installed. To remove it, delete the folder.

## Tested on

| Part | Model |
| --- | --- |
| Graphics card | NVIDIA GeForce GTX 1660 Ti |
| Processor | AMD Ryzen 5 3600 |
| Memory | 16 GB |
| Capture card | Acasis VC-002 Pro |
| Console | Nintendo Switch, newer model with the longer battery (HAC-001(-01)), 1080p60 |
| Monitor | 120 Hz, no G-Sync or FreeSync |

Other UVC capture cards should work too. If you try one, please open an issue saying how it went,
so it can be added here.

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

## Using it

Move the mouse over the picture and a small **bar** fades in at the bottom. It shows the capture
format and the delay, and has three buttons: **settings**, **fullscreen** and **mute**. It hides by
itself after a few seconds, so nothing covers the picture while you play.

Press **Tab** (or click the gear) to open the **settings panel** on the right. Click a row to change
it. Press **Tab** or **Esc**, or click outside the panel, to close it.

| Key or mouse | What it does |
| --- | --- |
| Tab | Open or close the settings panel |
| F11, Alt+Enter, or double-click the picture | Fullscreen on or off |
| Esc | Close the panel, or leave fullscreen |
| M | Mute or unmute |
| V | Vsync on or off |
| R | Switch between limited (TV) and full (PC) color range |
| I | Show or hide the stats in the title bar |

**Settings.** The panel picks the video device, capture format, sound input, vsync, color range,
stats and start in fullscreen. **Everything you change is remembered**, along with mute and the
window's size and place, so the app opens the way you left it. Settings are saved in
`lagless-lumo.ini` next to the exe. Command-line options override them for one run only. **[SETTINGS.md](SETTINGS.md) explains every
setting**, what it does to the delay, and when to change it.

If something is wrong, such as no card found or no signal, a message shows in the middle of the
window saying what to try.

The title bar shows the capture format, frame rates, skipped frames and the **in-app delay** (from a
frame arriving to it being handed to Windows). Every 10 seconds the log file notes the average
delay, the worst 1% of frames, the highest delay, how many frames took over 1 ms, and which step
the time went to.

**Options.** Run `LaglessLumo.exe --list` from Command Prompt or PowerShell to see every capture
device, its formats and the audio inputs. If the terminal prompt comes back before the list ends,
press Enter.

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

**For the lowest delay:** use 1080p at 60 fps (a Nintendo Switch sends at most 1080p60, which the
card passes uncompressed), play fullscreen with vsync off, and plug the card straight into the PC
rather than through a hub. The bar and panel add a little delay only while they show.

## Troubleshooting

The log file `lagless-lumo.log` sits next to `LaglessLumo.exe`. Please attach it to bug reports.

| What you see | What to try |
| --- | --- |
| "No capture card found" | Try another USB 3 port, and check the card shows up in the Windows Camera app. |
| "Could not open" the device | Another app is using it. Close OBS, Discord, the Camera app and browser tabs, then pick the device again in the panel. |
| "Waiting for video" or a black picture | Check the HDMI cable and that the console is on and docked. Copy-protected (HDCP) video shows as black. |
| Wrong device | Press Tab and pick it under Video > Device, or run `--list` and use `--device`. |
| Colors washed out or too dark | Press R. |
| No sound | Press Tab and pick the card under Sound > Sound input. Check the Windows default output too. |
| Small clicks in the sound | Lagless Lumo drops a tiny bit of sound to stay in sync. Tell us if it happens often. |

## Building from source

You need Visual Studio 2022 or newer (with **Desktop development with C++**) and CMake 3.20 or newer.

```
cmake -S . -B build -A x64
cmake --build build --config Release
```

The app is at `build\Release\LaglessLumo.exe`.

| File in `src/` | Job |
| --- | --- |
| `main.cpp` | Starts up, reads options, prints `--list` |
| `app.cpp` | Window, render thread, keys, settings panel, title-bar stats |
| `video_capture.cpp` | Opens the card, picks the format, keeps only the newest frame |
| `renderer.cpp` | Direct3D 11: uploads the frame, converts it to RGB, shows it, draws the bar and panel |
| `overlay.cpp` | Where the bar, panel and messages go on screen |
| `audio_passthrough.cpp` | Plays the card's sound on your speakers |
| `device_info.cpp` | Finds the card and its matching audio input |
| `options.cpp`, `settings.cpp`, `log.cpp` | Command-line options, the settings file and the log file |

## Contributing

Contributions that keep Lagless Lumo simple and fast are welcome. [CONTRIBUTING.md](CONTRIBUTING.md)
is one short page.

## How it started

Lagless Lumo was started by [Jccqt](https://github.com/Jccqt), and its early version was built with
Claude Duet, Anthropic's assistant app.

## License

[MIT](LICENSE)
