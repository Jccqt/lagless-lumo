# Contributing to Lagless Lumo

Thanks for helping. This page is short on purpose: read it once and you are ready.

## The one rule: keep it simple and fast

Lagless Lumo shows a capture card's picture and sound with the least delay possible, and nothing
else. Before you start, check that your idea fits [what Lagless Lumo is and isn't](README.md#what-lagless-lumo-is-and-isnt).

- **Welcome:** bug fixes, lower delay, support for more capture cards, clearer messages and docs.
- **Not a fit:** recording, streaming, overlays, filters, accounts, network features, or new
  libraries. Those make the app bigger and slower, so they belong in a different app.

Not sure? Open an issue and ask before you write the code.

## Build it

You need Windows 10 or 11 and [Visual Studio](https://visualstudio.microsoft.com/) 2022 or newer
with **Desktop development with C++** (it includes CMake). Then, in the project folder:

```
cmake -S . -B build -A x64
cmake --build build --config Release
build\Release\LaglessLumo.exe --list
```

`--list` shows whether your capture card is found. No card? A webcam works for testing:
`build\Release\LaglessLumo.exe --device <number from --list> --resolution 1280x720 --fps 30`.

If Windows will not run the exe you built, see
[If Windows blocks the app](README.md#if-windows-blocks-the-app).

Every setting is explained in [SETTINGS.md](SETTINGS.md). If you add or change one, update that
page in the same pull request.

The code is in `src/`, one file per job (capture, rendering, audio, devices, options). The table in
the README's [Building from source](README.md#building-from-source) section says which is which.

## Send a pull request

1. Fork the repository and create a branch. Nothing is committed straight to `main`, not even by the
   maintainer.
2. Make one change per pull request. Small is faster to review.
3. Match the code around you. `.clang-format` handles the formatting.
4. Make sure it builds with no new warnings. GitHub builds every pull request on Windows and attaches
   the exe so others can try it.
5. In the pull request, say what changed, how you tested it (card, GPU, Windows version), and, if you
   touched capture, rendering or audio, whether the delay in the title bar went up or down.

## Found a bug?

Open an issue with the bug report template. Attach `lagless-lumo.log` (it sits next to the exe) and
paste the output of `LaglessLumo.exe --list`. If the bug is a security problem, open an issue asking
for a private contact instead, without the details.

## How the project started

Lagless Lumo was started by [Jccqt](https://github.com/Jccqt), and its early version was built with
Claude Duet, Anthropic's assistant app. Contributions are welcome whether or not you use AI tools,
as long as you understand, have tested, and can explain what you submit.

## License

By contributing, you agree that your work is released under the [MIT License](LICENSE).
