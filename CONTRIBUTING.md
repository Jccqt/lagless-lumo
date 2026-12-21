# Contributing to Lagless Lumo

Thanks for helping. This page is short on purpose: read it once and you're ready.

## The one rule: never slow down the live picture

Lagless Lumo exists to show a capture card's picture with the least delay possible. Everything
else, like recording and screenshots, has to stay out of its way.

- **Welcome:** bug fixes, lower delay, support for more capture cards, clearer messages and docs.
- **Welcome, if it runs off to the side:** features like recording, which take a frame the picture
  already has and do their work on their own thread, so the picture never waits for them.
- **Not a fit:** streaming, scenes, overlays, filters, accounts, network features, or big new
  libraries. Those make the app bigger and slower, so they belong in a different app.

For work on Restore, upscaling or Smooth mode, start with the [1080p60 roadmap](ROADMAP.md).
Compare the changed build with enhancements off and on against the
[performance budgets](ROADMAP.md#performance-budgets). Include the test setup, frame times and
any visible regressions in your pull request.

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

```
build\Release\LaglessLumo.exe --device <number from --list> --resolution 1280x720 --fps 30
```

If Windows won't run the exe you built, see
[If Windows blocks the app](README.md#if-windows-blocks-the-app).

## Find your way around

- The code is in `src/`, one file per job. The table in the README's
  [Building from source](README.md#building-from-source) section says which file does what.
- Every setting is explained in [SETTINGS.md](SETTINGS.md). If you add or change a setting, update
  that page in the same pull request.

## Send a pull request

1. **Fork the repository and make a branch.** Nothing is committed straight to `main`.
2. **One change per pull request.** Small ones are reviewed faster.
3. **Match the code around you.** `.clang-format` handles the formatting.
4. **Build with no new warnings.** GitHub builds every pull request on Windows and attaches the exe,
   so others can try it.
5. **Say how you tested it:** your capture card, graphics card and Windows version. If you touched
   capture, drawing, sound or recording, say whether the in-app delay in the title bar went up or
   down.
6. **Commit messages:** short, starting with what kind of change it is, like `fix: ...`,
   `feat: ...` or `docs: ...`.

## Found a bug?

Open an issue with the bug report template. Please attach:

- `lagless-lumo.log` (next to the exe),
- `lagless-lumo-crash.txt` if the app closed by itself,
- the output of `LaglessLumo.exe --list`.

If the bug is a security problem, open an issue asking for a private contact instead, without the
details.

## How the project started

Lagless Lumo was started by [Jccqt](https://github.com/Jccqt), and its early version was built with
Claude Duet, Anthropic's assistant app. Contributions are welcome whether or not you use AI tools,
as long as you understand, have tested, and can explain what you submit.

## License

By contributing, you agree that your work is released under the [MIT License](LICENSE).
