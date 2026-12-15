# Contributing to Lagless Lumo

Thank you for taking the time to help. This guide gets you from "I'd like to help" to a merged pull
request, and tells you what reviewers will look for along the way.

**In a hurry?** Build with the two commands in [Set up in five minutes](#set-up-in-five-minutes),
find your change in [Where to make common changes](#where-to-make-common-changes), and open a pull
request. Everything else here is detail you can come back to.

## Contents

- [What Lagless Lumo promises](#what-lagless-lumo-promises)
- [Ways to help without writing code](#ways-to-help-without-writing-code)
- [Set up in five minutes](#set-up-in-five-minutes)
- [Where to make common changes](#where-to-make-common-changes)
- [Picking something to work on](#picking-something-to-work-on)
- [Writing the change](#writing-the-change)
- [Measuring delay](#measuring-delay)
- [Opening a pull request](#opening-a-pull-request)
- [How we treat each other](#how-we-treat-each-other)
- [How the project started](#how-the-project-started)

## What Lagless Lumo promises

Every change is weighed against four promises. If a change keeps all four, it is very likely to be
welcome.

1. **Low delay first.** Nothing is added to the path from the card to the screen unless it pays for
   itself.
2. **Small enough to read.** Someone should be able to read the whole app and trust what it does.
3. **Windows only, no extra libraries.** It uses what Windows already has: Media Foundation,
   WASAPI and Direct3D 11. That keeps the build to one CMake command and the download to one exe.
4. **Nothing leaves your PC.** No network access, no accounts, no telemetry, no recording.

A feature that breaks one of these (for example, streaming to the internet) belongs in a different
app, and that is fine.

## Ways to help without writing code

These help as much as code does:

- **Report how your capture card works.** Use the **Capture card report** issue form. Each report
  tells us which cards work, which formats they offer, and what delay people see. This is the most
  useful thing a new contributor can do.
- **Try new builds.** Every pull request builds an exe on GitHub Actions. Download it from the pull
  request's checks, try it with your card, and leave a comment.
- **Improve the docs.** If something in the README confused you, it will confuse the next person.
  A pull request that fixes one unclear sentence is welcome.
- **Answer questions** in issues when you know the answer.

## Set up in five minutes

**You need:** Windows 10 or 11 (64-bit), [Visual Studio](https://visualstudio.microsoft.com/) 2022
or newer with the **Desktop development with C++** workload (it brings CMake and the Windows SDK),
and Git.

1. Fork the repository on GitHub and clone your fork.
2. Open **Developer PowerShell for VS** (or any terminal where `cmake` works) in the folder and run:

   ```
   cmake -S . -B build -A x64
   cmake --build build --config Release
   ```

3. Check that it finds your card:

   ```
   build\Release\LaglessLumo.exe --list
   ```

4. Run `build\Release\LaglessLumo.exe` and you are ready.

You can also open the folder in Visual Studio ("Open a local folder") or in VS Code with the CMake
Tools extension; both pick up `CMakeLists.txt` on their own.

**Debug builds.** Use `--config Debug`. To have Direct3D explain its errors in the debugger output,
configure a separate folder with the debug layer on (it needs the Windows optional feature
**Graphics Tools**):

```
cmake -S . -B build-debug -A x64 -DLUMO_D3D_DEBUG=ON
cmake --build build-debug --config Debug
```

**No capture card?** A webcam is enough to work on most of the app (window, keys, options,
rendering, YUY2 or NV12 upload):

```
build\Release\LaglessLumo.exe --list
build\Release\LaglessLumo.exe --device <webcam number> --resolution 1280x720 --fps 30
```

**If Windows blocks the exe you built:** Smart App Control can block programs you compile yourself,
not only downloads. See the README's section on Windows blocking the app.

## Where to make common changes

Most first contributions touch only one or two places. Start here, then read
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the full picture.

| I want to... | Start in | Also update |
| --- | --- | --- |
| Add or change a keyboard key | `App::HandleMessage` in `src/app.cpp` (the `WM_KEYDOWN` case) | Keys table in `README.md`, key list in `HelpText` in `src/options.cpp` |
| Add a command-line option | `Options` in `src/options.h`, `ParseOptions` in `src/options.cpp` | `HelpText` and the options table in `README.md` |
| Help it pick a capture card by name | `CaptureCardScore` in `src/device_info.cpp` | Nothing else |
| Change what the title bar shows | `App::UpdateTitle` in `src/app.cpp` | "The title bar" in `README.md` |
| Change how the format is chosen | `VideoCapture::ConfigureFormat` and `SubtypeCost` in `src/video_capture.cpp` | Explain the delay effect in your pull request |
| Support a new pixel format | `SubtypeFor` and `IsUncompressedSupported` in `src/video_capture.cpp`, then `EnsureFrameTextures`, `UploadFrame` and the shaders in `src/renderer.cpp` | `--format` in `HelpText` and `README.md` |
| Change color conversion | The HLSL at the top of `src/renderer.cpp` and `Renderer::ConvertToRgb` | Test both color ranges (R key) |
| Change how much sound is buffered | `kMaxQueuedMs` and `AudioPassthrough::RunSession` in `src/audio_passthrough.cpp` | Explain the delay effect in your pull request |
| Improve an error message | `App::ShowError` calls in `src/app.cpp`, `Log` calls anywhere | Troubleshooting in `README.md` if users will see it |

## Picking something to work on

- Issues labelled **good first issue** are small and well described. **help wanted** issues are
  bigger but nobody is working on them yet.
- Before you start, leave a comment on the issue saying you'd like to take it, so two people don't
  do the same work. If nobody has replied in a week, go ahead.
- For anything that changes how the app behaves, open an issue first and describe your plan in a
  few sentences. Agreeing on the idea before the code saves you from rewriting it. Typo fixes,
  doc fixes and small bug fixes can go straight to a pull request.

Some ideas nobody has started yet:

- Remember the last device and settings between runs.
- Pick the audio output device instead of always using the default one.
- An optional on-screen stats overlay as well as the title bar.
- Hardware MJPEG decoding through a Media Foundation D3D11 device manager.
- HDR (P010) capture formats.

## Writing the change

**Branch.** Create a branch in your fork with a short name that says what it does, such as
`remember-last-device`. Nothing goes straight to `main`, not even from the maintainer: every change
arrives through a pull request.

**Code style.**

- C++17 and Windows APIs only. Ask in an issue before adding any library.
- Formatting comes from `.clang-format` (4 spaces, 100 columns). Run `clang-format -i` on the files
  you changed, and only those, so the diff stays about your change.
- Names: `PascalCase` for types and functions, `camelCase` for local variables, `trailingUnderscore_`
  for class members, `kPascalCase` for constants. Everything lives in the `lumo` namespace.
- Hold COM objects in `Microsoft::WRL::ComPtr`, and check every `HRESULT` that can fail.
- When something fails, `Log(...)` it with `HrToString(hr)`. The log file is often the only thing a
  user can send us, so make each line say what was being tried.
- Comments say *why*, especially when the reason is delay. The code already says *what*.
- Text the user sees should be plain words, not error codes.

**Commits.** Each commit should build on its own and do one thing. Write the message like this:

```
Remember the last capture device between runs

Users with a webcam and a capture card had to pass --device every
time. The chosen device is now saved next to the exe and used when
--device is not given.
```

- The first line says what the commit does, in the imperative ("Add", "Fix", "Remember"), in about
  50 characters and no more than 72, with no full stop.
- After a blank line, the body says why the change was needed and anything a reviewer might wonder
  about. Wrap it at 72 characters.
- While review is going on, small "fix review comment" commits are fine. Tidy them into the commit
  they belong to before the pull request is merged.

**Warnings.** The project builds with `/W4` and no warnings. Keep it that way.

## Measuring delay

Any change to capture, rendering or audio needs a before-and-after number in the pull request.

**Quick check (in-app delay).** Run the app windowed and read the title bar for about a minute
before and after your change, on the same source and settings. Note the average and maximum delay
and the number of skipped frames. This number covers only the time inside Lagless Lumo.

**Full check (what a player feels).** You need a phone that films in slow motion (240 fps is ideal):

1. Show the same picture on a TV connected straight to the console and on Lagless Lumo, side by
   side. An HDMI splitter makes this easy; otherwise use a source with a large on-screen timer.
2. Film both screens together in slow motion for a few seconds.
3. Step through the video frame by frame and count how many video frames the PC screen is behind
   the TV. At 240 fps, each frame is about 4.2 ms.
4. Repeat a few times and take the average, because each run varies by a frame or two.

Say which method you used, your card, GPU and Windows version, and whether vsync was on.

## Opening a pull request

1. Push your branch and open a pull request against `main`.
2. Fill in every part of the template. "Not applicable" is a fine answer; an empty section is not.
3. GitHub Actions builds the app on Windows and attaches the exe. If the build fails, the log shows
   why, and you can push a fix to the same branch.
4. A reviewer reads the change and may ask questions or suggest changes. Reply to each comment,
   push your updates as new commits so the reviewer can see what changed, and let the reviewer mark
   their comments as resolved.
5. When it is approved, the maintainer merges it.

Keep each pull request about one thing. Two small pull requests are reviewed faster than one big
one, and an unrelated cleanup is easier to accept on its own.

**Reporting bugs** uses the **Bug report** issue form, which asks for the log file and `--list`
output. **Security problems** should not go in a public issue: see [SECURITY.md](SECURITY.md).

## How we treat each other

Be patient and kind, in issues, reviews and everywhere else. Review comments are about the code,
never about the person who wrote it. Assume the other person means well; most disagreements are a
missing piece of context. If someone is being treated badly, tell the maintainer, and it will be
dealt with.

## How the project started

Lagless Lumo was started by [Jccqt](https://github.com/Jccqt), and its early version was built with
Claude Duet, Anthropic's assistant app. From here on it is an ordinary open-source project.
Contributions are welcome whether or not you use AI tools, as long as you understand, have tested,
and can explain everything you submit.

## License

By contributing, you agree that your work is released under the project's
[MIT License](LICENSE).
