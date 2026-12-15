# Lagless Lumo

**A small, open-source, low-latency viewer for HDMI capture cards on Windows.**

Plug a game console (like a Nintendo Switch) into a USB capture card, open Lagless Lumo, and play on
your PC screen. It shows the picture and plays the sound with as little delay as your hardware
allows, and that is all it does.

| It does | It does not |
| --- | --- |
| Show your capture card's video, fullscreen or in a window | Record or stream |
| Play the card's sound on your speakers | Need an account, an installer or a network connection |
| Pick the lowest-delay format by itself | Add overlays, filters or effects |

> **Status: early version (0.1).** It builds and runs, and testing on real hardware has just
> started. Bug reports with your log file are very welcome.

## Contents

- [Quick start](#quick-start)
- [If Windows blocks the app](#if-windows-blocks-the-app)
- [Using it](#using-it)
- [Getting the lowest delay](#getting-the-lowest-delay)
- [Troubleshooting](#troubleshooting)
- [Why it is fast](#why-it-is-fast)
- [Building from source](#building-from-source)
- [Helping out](#helping-out)

## Quick start

**You need** Windows 10 or 11 (64-bit), a USB capture card that Windows sees as a camera (most
UVC cards), a free USB 3 port, and a graphics card with Direct3D 11.

1. **Get the app.** There are no releases yet, so download the newest build:
   open the [Actions tab](https://github.com/Jccqt/lagless-lumo/actions/workflows/build.yml), click
   the newest run with a green check, and under **Artifacts** download
   **LaglessLumo-windows-x64** (you need to be signed in to GitHub). Unzip it anywhere.
2. **Connect.** Console HDMI to the card's **HDMI IN**, card to a USB 3 port on the PC. Close any
   other app that might be using the card (OBS, Discord, the Camera app, a browser tab).
3. **Run `LaglessLumo.exe`.** It finds the card and its best low-delay format on its own. Press
   **F11** for fullscreen.

Nothing is installed. To remove it, delete the folder.

It is being built and first tried with an Acasis VC-002 Pro card and a GTX 1660 Ti. Other UVC cards
should work too, and a [capture card report](https://github.com/Jccqt/lagless-lumo/issues/new/choose)
telling us how yours does is a big help.

## If Windows blocks the app

The app is not code-signed yet, so Windows may stop it the first time. Which message you see tells
you which feature stopped it.

**"Windows protected your PC" (Microsoft Defender SmartScreen).** Click **More info**, then
**Run anyway**. You only need to do this once per download.

**A message that mentions Smart App Control.**
Smart App Control, on some Windows 11 PCs, blocks any app that is not signed and that Microsoft does
not already know. It has no "run anyway" button, and building the app yourself does not get around
it: it can block programs you compile on your own PC too. Your options are:

- **Run it on a PC where Smart App Control is off or in evaluation mode.** Check under
  **Windows Security > App & browser control > Smart App Control settings**.
- **Turn Smart App Control off** in that same place, if you are comfortable with that. Read this
  first: on older Windows 11 builds, once it is off it cannot be turned back on without resetting or
  reinstalling Windows. Microsoft says recent updates removed that limit, but check that your PC is
  fully updated before you rely on it. Windows Security and Microsoft Defender keep protecting you
  either way.

Lagless Lumo is not signed today, and there is no date for when it will be. The source is
open, and the exe on the Actions page is built from it by GitHub's own servers, so you can check
exactly what you run.

## Using it

### Keys

| Key | What it does |
| --- | --- |
| F11, Alt+Enter, or double-click | Fullscreen on or off |
| Esc | Leave fullscreen |
| M | Mute or unmute |
| V | Vsync on or off |
| R | Switch between limited (TV) and full (PC) color range |
| I | Show or hide the stats in the title bar |

### The title bar

While windowed, the title bar shows the capture format, frames per second coming in and shown, how
many frames were skipped, and the **in-app delay**: the time from a frame arriving from the card to
Lagless Lumo handing it to Windows to display. The card, USB and your monitor add their own delay on
top, so what you feel is higher. To measure the whole chain, see
[Measuring delay](CONTRIBUTING.md#measuring-delay).

### Options

Options are for when the automatic choice is not what you want. Run from Command Prompt or
PowerShell to see the output:

```
LaglessLumo.exe --list
```

This lists every capture device, all of its formats and the audio inputs, and marks the ones it
would use. The same list is saved in `lagless-lumo.log`. The terminal may show its prompt before the
list finishes printing; press Enter to get it back.

| Option | Meaning |
| --- | --- |
| `--device <n or name>` | Video device, by number from `--list` or part of its name |
| `--resolution <WxH>` | `1920x1080` (default), `1080p`, `720p`, `4k`, ... |
| `--fps <n>` | Frame rate, default `60` |
| `--format <f>` | `auto` (default), `nv12`, `yuy2` or `mjpg` |
| `--audio <name>` | Audio input to play, by part of its name |
| `--no-audio` | No sound |
| `--fullscreen` | Start fullscreen |
| `--vsync` | Start with vsync on |
| `--full-range` | Start with full (PC) color range |
| `--help` | Show all options |

Example: `LaglessLumo.exe --resolution 1080p --fps 120 --fullscreen`

## Getting the lowest delay

- **Use 1080p at 60 fps.** On the Acasis VC-002 Pro, uncompressed video (NV12, YUY2) is available at
  1080p60, while 4K60 and 1080p above 60 fps are sent as MJPEG, which adds decoding time. A Nintendo
  Switch sends at most 1080p60, so it fits the uncompressed mode as it is. For a 4K source, set its
  output to 1080p so the card does not have to scale it down.
- **Play fullscreen with vsync off** (the default). If you see tearing lines and prefer smoothness
  over a few milliseconds, press V.
- **Plug the card straight into the PC**, not through a USB hub.

## Troubleshooting

The log file `lagless-lumo.log` sits next to `LaglessLumo.exe`. Please attach it to any bug report.

| What you see | What to try |
| --- | --- |
| "No video capture device was found" | Try another USB 3 port, and check that the card shows up in the Windows Camera app. |
| "Could not open" the device | Another app is using it. Close OBS, Discord, the Camera app and browser tabs, then try again. |
| Black picture | Check the HDMI cable, and that the console is on and docked. Some sources send copy-protected (HDCP) video, which capture cards show as black. |
| The wrong device is used | Run `--list` and pick yours with `--device` and its number or name. |
| Colors look washed out or too dark | Press R to switch the color range. |
| No sound | Run `--list` to see the audio inputs, then pick the card's with `--audio "part of name"`. Also check the Windows default output device. |
| Sound has small clicks now and then | The card and your speakers run on slightly different clocks, so Lagless Lumo drops a tiny bit of sound to stay in sync instead of falling behind. Tell us if it happens often. |
| Windows will not start the app | See [If Windows blocks the app](#if-windows-blocks-the-app). |

## Why it is fast

- **Uncompressed video first.** It picks the card's raw formats (NV12 or YUY2) when they exist, so
  there is no JPEG decoding delay and no compression blur. MJPEG is only used when you ask for a mode
  the card can only send compressed.
- **Newest frame only.** Frames are never queued. If a new frame arrives before the old one is shown,
  the old one is skipped.
- **Color conversion on the graphics card.** Each frame is copied to the GPU once and converted to
  RGB there.
- **Flip-model presentation** with at most one frame queued, and tearing allowed when vsync is off, so
  a frame appears the moment it is ready instead of waiting for the monitor's next refresh.
- **Direct audio passthrough** with WASAPI, keeping about 40 ms or less of sound queued.

The full story, function by function, is in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Building from source

You need Visual Studio 2022 or newer (with **Desktop development with C++**) and CMake 3.20 or newer.

```
cmake -S . -B build -A x64
cmake --build build --config Release
```

The app is at `build\Release\LaglessLumo.exe`. [CONTRIBUTING.md](CONTRIBUTING.md) covers debug
builds, testing without a capture card, and where things live in the code.

## Helping out

You do not need to write code to help:

- **Tell us how your capture card works** with a
  [capture card report](https://github.com/Jccqt/lagless-lumo/issues/new/choose).
- **Report a bug** with your log file, using the bug report form on the same page.
- **Fix or improve something.** [CONTRIBUTING.md](CONTRIBUTING.md) gets you set up and shows where
  to start.

Found a security problem? Please follow [SECURITY.md](SECURITY.md) instead of opening a public
issue.

## How it started

Lagless Lumo was started by [Jccqt](https://github.com/Jccqt), and its early version was built with
Claude Duet, Anthropic's assistant app.

## License

[MIT](LICENSE). Use it, change it and share it; just keep the license notice.
