# Lagless Lumo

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

Nothing is installed. To remove it, delete the folder. It is being tested with an Acasis VC-002 Pro
card and a GTX 1660 Ti; other UVC cards should work too.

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

| Key | What it does |
| --- | --- |
| Right-click or Tab | Settings menu |
| F11, Alt+Enter, or double-click | Fullscreen on or off |
| Esc | Leave fullscreen |
| M | Mute or unmute |
| V | Vsync on or off |
| R | Switch between limited (TV) and full (PC) color range |
| I | Show or hide the stats in the title bar |

**Settings.** The settings menu picks the video device, capture format, sound input, vsync, color
range, stats and start in fullscreen. Your choices (and the V, R and I keys) are saved in
`lagless-lumo.ini` next to the exe. Command-line options override them for one run.

The title bar shows the capture format, frame rates, skipped frames and the **in-app delay** (from a
frame arriving to it being handed to Windows). The card, USB and your monitor add their own delay on
top. Every 10 seconds the log file also notes which step the delay went to.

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
rather than through a hub.

## Troubleshooting

The log file `lagless-lumo.log` sits next to `LaglessLumo.exe`. Please attach it to bug reports.

| What you see | What to try |
| --- | --- |
| "No video capture device was found" | Try another USB 3 port, and check the card shows up in the Windows Camera app. |
| "Could not open" the device | Another app is using it. Close OBS, Discord, the Camera app and browser tabs. |
| Black picture | Check the HDMI cable and that the console is on and docked. Copy-protected (HDCP) video shows as black. |
| Wrong device | Run `--list`, then use `--device` with its number or name. |
| Colors washed out or too dark | Press R. |
| No sound | Run `--list`, then pick the card's input with `--audio "part of name"`. Check the Windows default output too. |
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
| `app.cpp` | Window, render thread, keys, settings menu, title-bar stats |
| `video_capture.cpp` | Opens the card, picks the format, keeps only the newest frame |
| `renderer.cpp` | Direct3D 11: uploads the frame, converts it to RGB, shows it |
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
