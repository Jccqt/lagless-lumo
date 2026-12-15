# Lagless Lumo

A simple, open-source, low-latency viewer for HDMI capture cards on Windows.

Plug a console (like a Nintendo Switch) into a USB capture card, open Lagless Lumo, and play
on your PC screen. It does one thing: show the picture and play the sound with as little delay as
the hardware allows. No recording, no streaming, no accounts, no network access.

> **Status: early version (0.1).** It builds and runs, but it has only just started being tested on
> real hardware. Bug reports with your log file are very welcome.

## Why it is fast

- **Uncompressed video first.** It picks the card's raw formats (NV12 or YUY2) when they exist, so
  there is no JPEG decoding delay and no compression blur. MJPEG is only used when you ask for a mode
  the card can only send compressed.
- **Newest frame only.** Frames are never queued. If a new frame arrives before the old one is shown,
  the old one is skipped.
- **GPU color conversion.** The frame is copied to the graphics card once and converted to RGB there.
- **Flip-model presentation** with at most one frame queued, and tearing allowed when vsync is off, so
  a frame appears the moment it is ready instead of waiting for the monitor's next refresh.
- **Direct audio passthrough** with WASAPI, keeping about 40 ms or less of sound queued.

## Requirements

- Windows 10 or 11, 64-bit
- A USB capture card that Windows sees as a camera (UVC), plugged into a USB 3 port
- A graphics card with Direct3D 11

It is being built and first tried with an Acasis VC-002 Pro card and a GTX 1660 Ti. Other UVC cards
should work too. Please tell us how yours does.

## Download

There are no releases yet. Every push builds the app on GitHub:

1. Open the [Actions tab](https://github.com/Jccqt/lagless-lumo/actions/workflows/build.yml) and click the newest green run.
2. Under **Artifacts**, download **LaglessLumo-windows-x64** (you need to be signed in to GitHub).
3. Unzip it anywhere and run `LaglessLumo.exe`. Nothing needs to be installed.

Windows SmartScreen may warn about an unknown app, because the build is not signed. Click
**More info**, then **Run anyway**.

## Using it

1. Connect the console's HDMI to the card's **HDMI IN**, and the card to a USB 3 port.
2. Close any other app that uses the card (OBS, Discord, the Camera app, a browser tab).
3. Run `LaglessLumo.exe`. It picks the capture card and its best low-latency format on its own.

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

While windowed, the title bar shows the capture format, the frames per second coming in and shown,
how many frames were skipped, and the **in-app delay**: the time from a frame arriving from the card
to Lagless Lumo handing it to Windows to display. It does not include the card's own delay, USB
transfer, or your monitor, so the delay you feel is higher. To measure the whole chain, film the TV
and the PC screen side by side with a phone's slow-motion camera.

### Options

Run from a terminal (Command Prompt or PowerShell) to see the output:

```
LaglessLumo.exe --list
```

lists every capture device, all its formats, and the audio inputs, and marks the ones it would use.
The same list is saved in `lagless-lumo.log`. The terminal may show its prompt before the list
finishes printing; press Enter to get it back.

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

### Tips for the lowest delay

- **Use 1080p at 60 fps.** On the Acasis VC-002 Pro, uncompressed video (NV12, YUY2) is available at
  1080p60, while 4K60 and 1080p above 60 fps are sent as MJPEG, which adds decoding time. A Nintendo
  Switch sends at most 1080p60, so it fits the uncompressed mode as it is. For a 4K source, set its
  output to 1080p so the card does not have to scale it down.
- Play in **fullscreen** with **vsync off** (the default). Turn vsync on with V if you see tearing
  lines and prefer smoothness over a few milliseconds.
- Plug the card straight into the PC, not through a hub.

## Troubleshooting

The log file `lagless-lumo.log` is written next to `LaglessLumo.exe`. Attach it to bug reports.

- **"No video capture device was found"**: try another USB 3 port, and check that the card shows up in
  the Windows Camera app.
- **"Could not open" the device**: another app is using it. Close OBS, Discord, the Camera app and
  browser tabs, then try again.
- **Black picture**: check the HDMI cable and that the console is on and docked. Some sources send
  copy-protected (HDCP) video, which capture cards show as black.
- **Wrong card picked**: run `--list` and use `--device` with its number or name.
- **Colors look washed out or too dark**: press R to switch the color range.
- **No sound**: run `--list` to see the audio inputs, then pick the card's with `--audio "part of name"`.
  Also check the Windows default output device.
- **Sound slowly gets choppy**: the card and your speakers run on slightly different clocks, and
  Lagless Lumo drops a little audio to stay in sync instead of falling behind. Tell us if this is
  frequent.

## Building from source

You need Visual Studio 2022 or newer (with **Desktop development with C++**) and CMake 3.20 or newer.

```
cmake -S . -B build -A x64
cmake --build build --config Release
```

The app is at `build/Release/LaglessLumo.exe`. You can also open the folder in Visual Studio or VS
Code with the CMake extension.

## How the code is laid out

| File | Job |
| --- | --- |
| `src/main.cpp` | Starts up, reads options, prints `--list` |
| `src/app.cpp` | Window, main loop, keys, title-bar stats |
| `src/video_capture.cpp` | Opens the card with Media Foundation, picks the format, keeps the newest frame |
| `src/renderer.cpp` | Direct3D 11: uploads the frame, converts YUV to RGB, presents |
| `src/audio_passthrough.cpp` | WASAPI: plays the card's audio input on the speakers |
| `src/device_info.cpp` | Finds video and audio devices and matches the card's audio to its video |
| `src/options.cpp`, `src/log.cpp` | Command-line options and logging |

## Contributing

Contributions are welcome. Please read [CONTRIBUTING.md](CONTRIBUTING.md) to get set up.

## How it started

Lagless Lumo was started by [Jccqt](https://github.com/Jccqt), and its early version was built with
Claude Duet, Anthropic's assistant app.

## License

[MIT](LICENSE)
