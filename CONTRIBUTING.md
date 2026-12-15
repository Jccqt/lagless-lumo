# Contributing to Lagless Lumo

Thanks for wanting to help. Lagless Lumo has one goal: show a capture card's picture and sound with
the lowest delay possible, in a small program that anyone can read and trust. Changes that keep it
fast and simple are the easiest to accept.

## Getting set up

1. Install [Visual Studio 2022](https://visualstudio.microsoft.com/) with the
   **Desktop development with C++** workload (it includes CMake and the Windows SDK).
2. Fork the repository and clone your fork.
3. Build:

   ```
   cmake -S . -B build -G "Visual Studio 17 2022" -A x64
   cmake --build build --config Release
   ```

4. Run `build\Release\LaglessLumo.exe --list` from a terminal to check that your capture card is found.

Debug builds work the same way with `--config Debug`. Define `LUMO_D3D_DEBUG` to turn on the Direct3D
debug layer (it needs the Graphics Tools optional feature in Windows).

No capture card? Most webcams work for testing everything except real capture-card formats:
`LaglessLumo.exe --device <webcam number> --resolution 1280x720 --fps 30`.

## How it works

```
capture card --USB--> Media Foundation source reader  (video_capture.cpp, capture thread)
                         | newest frame only
                         v
                     main loop: wait for swap chain, then for a new frame   (app.cpp)
                         |
                         v
                     Direct3D 11: upload, YUV -> RGB, scale, present        (renderer.cpp)

card audio input --WASAPI--> default speakers                               (audio_passthrough.cpp)
```

- The capture thread calls `ReadSample` in a loop and keeps only the newest sample.
- The main loop waits on the swap chain's frame-latency object (maximum latency 1), then on the
  new-frame event, so a frame is drawn the moment it arrives and never waits behind another.
- The renderer copies the frame into dynamic textures, converts it with a pixel shader (BT.709), then
  draws it letterboxed into a flip-model swap chain.
- Audio is read from the card's WASAPI input and written to the default output. If more than about
  40 ms is queued, a packet is dropped so the delay cannot grow.

## Code style

- C++17, Windows APIs only (Media Foundation, WASAPI, Direct3D 11). Please don't add libraries
  without talking about it in an issue first. Fewer dependencies keep the app easy to build and trust.
- Formatting follows `.clang-format` (4 spaces, 100 columns). Run `clang-format -i` on the files
  you changed.
- Names: `PascalCase` for types and functions, `camelCase` for variables, `trailingUnderscore_` for
  class members, `kPascalCase` for constants. Everything lives in the `lumo` namespace.
- Use `Microsoft::WRL::ComPtr` for COM objects, and check every `HRESULT` that can fail.
- Log failures with `Log(...)` and `HrToString(hr)` so users can send us useful log files.
- Comments explain *why*, especially for anything that affects delay.
- Keep messages to users in plain words.

## Latency comes first

If your change touches the capture, render or audio path, please say in the pull request how it
affects delay. The title bar's in-app delay and frame counts are a good first check. For the whole
chain, film a TV (connected directly) and the PC screen together with a phone's slow-motion camera
and compare. Changes that add buffering, extra copies or extra threads in the frame path need a good
reason.

## Sending a pull request

1. Create a branch for your change. Nothing is committed straight to `main`, not even by
   maintainers: every change goes through a pull request.
2. Keep each pull request about one thing. Small, focused commits with clear messages help review.
3. Make sure it builds without new warnings. GitHub Actions builds every pull request on Windows and
   uploads the `.exe`, so reviewers can try it.
4. Fill in the pull request template: what changed, why, and how you tested it (card, Windows
   version, GPU).
5. Be ready for questions. Review is about the code, never about you.

## Reporting bugs

Open an issue with the bug report template and include:

- `lagless-lumo.log` (next to the `.exe`)
- the output of `LaglessLumo.exe --list`
- your capture card, GPU, and Windows version
- what you expected and what happened

## Ideas for a first contribution

- Remember the last device and settings between runs.
- Pick the audio output device, not only the default one.
- A small on-screen stats overlay as an option instead of the title bar.
- Hardware MJPEG decoding through a Media Foundation D3D11 device manager.
- Support for HDR (P010) capture formats.
- Testing on other capture cards and adding what you learn to the README.

If you want to work on something bigger, open an issue first so we can agree on the approach.

## How the project started

The early version of Lagless Lumo was built with Claude Duet, Anthropic's assistant app. From here on
it is a normal open-source project: contributions are welcome whether or not you use AI tools, as
long as you understand, test and can explain what you submit.

## License

By contributing, you agree that your contributions are licensed under the [MIT License](LICENSE).
