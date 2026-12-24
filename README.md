<p align="center"><img src="assets/logo.png" alt="Lagless Lumo logo, a screen with a glowing firefly" width="112"></p>

# Lagless Lumo

**Play your Nintendo Switch or another HDMI console on your Windows PC through a USB capture card.**
Lagless Lumo is a free, open-source viewer built for low latency. It plays game audio, records MP4
video and saves PNG screenshots. It runs offline from a single executable, with no installer or account.

[![Build](https://github.com/Jccqt/lagless-lumo/actions/workflows/build.yml/badge.svg)](https://github.com/Jccqt/lagless-lumo/actions/workflows/build.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
![Windows 10 and 11](https://img.shields.io/badge/Windows-10%20%7C%2011-informational)

[Quick start](#quick-start) · [Controls](#how-to-use-it) · [Picture experiments](#picture-experiments) ·
[Troubleshooting](#troubleshooting) · [Build from source](#building-from-source) · [Roadmap](ROADMAP.md)

> **Early version 0.1.** Windows builds are available through GitHub Actions. Testing on real
> hardware is underway. [Reports from other capture cards](#tested-on) are especially useful.

## Why I built Lagless Lumo

I wanted to play my Switch on my PC monitor through a capture card. When I'm timing a jump or
steering through a corner, every frame spent waiting in a queue matters. That's why Lumo gives
the newest capture priority.

My next question is how much a PC can improve the picture from an original Switch. I'm testing
on a Ryzen 5 3600 and a GTX 1660 Ti because I want players to get more out of hardware they
already own. The goal is sharper detail and smoother motion at up to 1080p60, with all the extra
work happening on the PC. The original low-delay view stays available with every enhancement off.

## Quick start

You'll need 64-bit Windows 10 or 11, a Direct3D 11 graphics card, a USB 3 port and a USB capture
card that Windows recognizes as a camera.

1. **Download a build.** Sign in to GitHub and open the
   [Windows builds](https://github.com/Jccqt/lagless-lumo/actions/workflows/build.yml?query=branch%3Amain).
   Choose the latest successful run on `main`. Under **Artifacts**, download
   **LaglessLumo-windows-x64** and extract the ZIP to a writable folder.
2. **Connect the console.** Run an HDMI cable from the Switch dock or console to **HDMI IN** on
   the capture card. Plug the card directly into a USB 3 port on the PC. Close any other app
   using the card, including Windows Camera.
3. **Open `LaglessLumo.exe`.** Lumo selects a video device and audio input automatically. If you
   see a webcam, press **Tab** and choose the capture card under **Video > Device**.
4. **Check the title bar.** For a docked Switch, look for `1920x1080` with `NV12` or
   `YUY2` at `60 Hz`. These formats avoid an extra decoding step. Press **F** for fullscreen.

For the [lowest delay](SETTINGS.md#best-settings-for-the-lowest-delay), start with the defaults.
If you notice a horizontal tear during camera movement, press **V** to try vsync. It can add up
to one display refresh of waiting.

## How to use it

| Default control | Action |
| --- | --- |
| **Tab** | Open or close settings, including in fullscreen |
| **F**, **Alt+Enter** or double-click | Toggle fullscreen |
| **Esc** | Close settings or leave fullscreen |
| **Ctrl+R** | Start or stop an MP4 recording with audio |
| **P** | Save a PNG screenshot at the capture resolution |
| **M** | Mute or unmute playback while keeping recorded audio |
| **V** | Toggle vsync |
| **R** | Switch between limited (TV) and full (PC) color range |
| **I** | Show or hide capture and timing statistics in the title bar |

By default, Lumo saves files in `Recordings` and `Screenshots` next to the app. Change the
[save folder](SETTINGS.md#save-folder) under **Recording** or reassign keys under
[Hotkeys](SETTINGS.md#hotkeys). Lumo saves your preferences in `lagless-lumo.ini`.

### Game presets

Under **Settings > Display > Game preset**, pick a game to set vsync automatically. For example,
*Mario Kart 8 Deluxe* favors a quicker response with vsync off, while *Zelda: Breath of the Wild*
uses vsync to avoid tearing. See the [full preset list](SETTINGS.md#game-preset).

## Picture experiments

Open **Settings > Labs** to try one change at a time. Upscaling, Restore, Unstretch and Smooth
mode are off by default. Start with the symptom you see on screen.

| What you see | What to try | What to expect |
| --- | --- | --- |
| A soft picture when enlarging a smaller capture | [FSR 1 upscaling](SETTINGS.md#upscaling) | Sharpens edges as the picture grows. It skips a 1080p capture shown at 1080p. |
| Soft text or outlines even with a 1080p signal | [Restore](SETTINGS.md#restore) | A small neural network targets blur from stretching a 720p image to 1080p inside the console. Results vary by game. |
| A soft world with sharp menus, as in Final Fantasy Resonance | [Unstretch](SETTINGS.md#unstretch) | Measures a game that stretches its picture twice and undoes both. It leaves other games alone. |
| A 30 fps game repeating frames in a 60 Hz signal | [Smooth mode](SETTINGS.md#smooth-mode) | Estimates an in-between picture when it detects a steady rhythm. This adds about 16.7 ms of intentional delay at 60 Hz while active. |

**For timing-sensitive games, leave Smooth mode off.** It changes how motion looks. The console
still processes input at the game's own rate. Fast turns, particles and objects moving across
each other can cause visible errors. Uneven frame timing can interrupt interpolation.

## How Lumo keeps delay low

- **Capture.** Media Foundation delivers frames to a single latest-frame slot. If a newer frame
  arrives before the renderer takes the old one, it replaces it.
- **Display.** Direct3D 11 converts the captured picture to RGB on the GPU. With Labs off, the
  viewer skips restoration, upscaling shaders and frame generation.
- **Recording.** Separate workers encode video and save screenshots. If the encoder falls
  behind, the recorder can skip frames so the live view can continue.

### What the latency number means

Press **I** in windowed mode to toggle [live statistics](SETTINGS.md#stats-in-the-title-bar).
**In-app delay** tracks work from frame arrival through presentation. With vsync on, the total
includes the wait for the display refresh when Windows can report it. Smooth mode reports its
intentional hold separately. To measure the full delay from a button press to a visible response,
including the console, capture card, USB transfer and monitor, you need an external test.

## Tested on

| Component | Reference setup |
| --- | --- |
| Console | Docked Nintendo Switch HAC-001(-01), 1080p60 output |
| Capture card | Acasis VC-002 Pro over USB 3 |
| PC | AMD Ryzen 5 3600, NVIDIA GeForce GTX 1660 Ti, 16 GB RAM |
| Display | 120 Hz, without G-Sync or FreeSync |

**Using a different card?** [Share a compatibility report](https://github.com/Jccqt/lagless-lumo/issues/new/choose)
even if everything works. Include the card model, Windows version, GPU, format and frame rate
shown in the title bar, and whether video and audio worked. The
[device list](#command-line-options) helps identify which formats your card offers.

## What's next

The [1080p60 roadmap](ROADMAP.md#development-milestones) tracks the work and the evidence needed
for each milestone. The source review is complete. Hardware validation is still underway.
The aim is to get closer to the Switch 2 picture. A PC can't add faster input response, better
textures or shorter loading times.

1. **Establish a baseline.** Repeat the same scenes with enhancements off, Restore only, Smooth
   only and both together. Check for glitches during turns in *Digimon Story Time Stranger* and
   check scrolling, sprites and dialogue in *Final Fantasy Resonance*.
2. **Measure what reaches the screen.** Separate genuinely new intermediate pictures from
   repeated frames. Record GPU time, missed frames and added delay alongside visual results.
3. **Undo the console's stretch.** Many games draw below 1080p and get enlarged. In simulations,
   [solving for the original picture](ROADMAP.md#recover-the-image-the-game-drew) nearly restores it.
   An offline tool will check whether that holds on real captures before the viewer changes.
4. **Improve motion.** Handle uneven frame timing first, then motion along object edges and the
   background that moving characters uncover.

The [performance budgets](ROADMAP.md#performance-budgets) are engineering targets. See
[testing and evidence](ROADMAP.md#testing-and-evidence) for how to reproduce comparisons.

## Troubleshooting

| What you see | What to try |
| --- | --- |
| No capture card found | Check whether Windows Camera can see the card, close Camera, then try another USB 3 port. |
| The device won't open | Close OBS, Discord or browser tabs using the card. Select it again in **Video > Device**. |
| Waiting for video or a black screen | Check power, the dock and HDMI cable. Lumo [retries automatically](SETTINGS.md#when-the-signal-drops). HDCP-protected sources can appear black. |
| MJPEG or low frame rate warning | Connect directly over USB 3. Check **Video > Format** for [NV12 or YUY2](SETTINGS.md#format) at the desired frame rate. |
| Washed-out colors or crushed blacks | Press **R** to match the [color range](SETTINGS.md#full-color-range) to the console output. |
| No sound | Check **Sound > Sound input**, mute and the Windows default playback device. |
| Unexpected exit | Check `lagless-lumo-crash.txt` next to the app and follow the [reporting guide](CONTRIBUTING.md#found-a-bug). |

### If Windows blocks the app

Current builds are unsigned. Verify that the download came from the project's
[Windows builds](https://github.com/Jccqt/lagless-lumo/actions/workflows/build.yml) and check the commit attached to the run.
If your device blocks unsigned software, follow its security policy.

## Command-line options

Open PowerShell in the folder containing the executable. List the available devices first,
then use the number or part of the name of your card. This example selects device 1.

```powershell
.\LaglessLumo.exe --list
.\LaglessLumo.exe --device 1 --resolution 1080p --fps 60 --fullscreen
```

Command-line options override saved preferences for the current run.

| Option | Meaning |
| --- | --- |
| `--device <number or name>` | Select the video input |
| `--resolution <WxH>` | Capture size, default `1920x1080`. Also accepts `720p`, `1080p`, `1440p` and `4k` |
| `--fps <n>` | Requested capture frame rate, default `60` |
| `--format <type>` | `auto` (default), `nv12`, `yuy2`, `mjpg` or `rgb24` |
| `--audio <name>` or `--no-audio` | Select an audio input by partial name or disable playback |
| `--fullscreen` | Start in fullscreen |
| `--vsync` | Enable vsync |
| `--full-range` | Use full (PC) color range |
| `--upscaler <mode>` | `off`, `fsr1` or `fsr1-sharp` |
| `--restore` | Enable Restore |
| `--unstretch` | Enable Unstretch |
| `--smooth` | Enable Smooth mode |
| `--smooth-look <look>` | Choose `clean` or `fluid` for uncertain motion |
| `--smooth-motion <mode>` | Choose `precise` or `blocks` for motion estimation |
| `--smooth-timing <mode>` | Choose `steady` or `even`; even keeps working in uneven 20 to 30 fps games |
| `--self-test` | Run the shader self-test and exit |
| `--self-test-gpu` | Run it on this PC's graphics card, with timing |
| `--unstretch-picture <in> <out>` | Run Unstretch on a saved PNG and write the result as a PNG |
| `--restore-picture <in> <out>` | The same with Restore |
| `--help` | Show all options |

## Building from source

Install Visual Studio 2022 or newer with **Desktop development with C++** and CMake 3.20 or
newer. From the repository root, run these commands in PowerShell.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
$test = Start-Process -FilePath .\build\Release\LaglessLumo.exe -ArgumentList '--self-test' -Wait -PassThru -NoNewWindow
if ($test.ExitCode -ne 0) { throw "Self-test failed with exit code $($test.ExitCode)" }
```

The executable is `build\Release\LaglessLumo.exe`. The [Windows workflow](.github/workflows/build.yml)
runs [frame logic tests](tests/frame_gen_logic_test.cpp) and a [shader self-test](src/self_test.cpp)
using the WARP software renderer. Neither check requires a capture card. Latency and GPU cost
need measurements on real hardware.

### Source map

| Area | Where to start |
| --- | --- |
| Startup and command line | [main.cpp](src/main.cpp), [options.cpp](src/options.cpp) |
| Window, render loop and timing | [app.cpp](src/app.cpp), [overlay.cpp](src/overlay.cpp) |
| Device selection and capture | [device_info.cpp](src/device_info.cpp), [video_capture.cpp](src/video_capture.cpp) |
| Display and audio | [renderer.cpp](src/renderer.cpp), [audio_passthrough.cpp](src/audio_passthrough.cpp) |
| Restore, Unstretch and FSR 1 | [restorer.cpp](src/restorer.cpp), [unstretch.cpp](src/unstretch.cpp), [native_grid.cpp](src/native_grid.cpp), [upscaler.cpp](src/upscaler.cpp), [shaders](src/shaders), [build-time shader compiler](tools/compile_shaders/main.cpp) |
| Frame timing and interpolation | [frame_gen_logic.cpp](src/frame_gen_logic.cpp), [frame_gen.cpp](src/frame_gen.cpp) |
| Recording and screenshots | [frame_copy.cpp](src/frame_copy.cpp), [recorder.cpp](src/recorder.cpp), [screenshot.cpp](src/screenshot.cpp) |
| Preferences and shortcuts | [settings.cpp](src/settings.cpp), [hotkeys.cpp](src/hotkeys.cpp) |
| Paths and diagnostics | [paths.cpp](src/paths.cpp), [log.cpp](src/log.cpp), [crash_report.cpp](src/crash_report.cpp) |

## Contributing

Capture card reports, reproducible bugs, documentation improvements and code changes are welcome.
For a timing or picture issue, include the build, settings and a short sequence of steps that
reproduces it. The file `lagless-lumo.log` next to the executable includes timing summaries
every ten seconds. Review logs for personal information before sharing. Keep private footage
out of the repository.

Read the [contributing guide](CONTRIBUTING.md) before opening a pull request. Changes to recording,
screenshots or diagnostics should keep the live picture responsive.

## Credits and license

[Jccqt](https://github.com/Jccqt) started and maintains Lagless Lumo. The early version was built
with assistance from Claude Duet.

Lagless Lumo is available under the [MIT License](LICENSE). AMD's [FSR 1](third_party/fsr1)
also uses the MIT license. Restore uses a network [trained for Lumo](tools/restore/README.md)
whose design follows bloc97's MIT-licensed Anime4K CNN shaders.
