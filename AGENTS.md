# Working on Lagless Lumo

Lagless Lumo is a Windows capture card viewer built with C++, Media Foundation and Direct3D 11.
The main priority is low delay from capture to display.

## Before making changes

- Read [CONTRIBUTING.md](CONTRIBUTING.md) and check the working tree. Keep unrelated changes
  intact. Use a topic branch and a short commit message such as `docs: update the roadmap`.
- See [README.md](README.md#building-from-source) for the source map and
  [SETTINGS.md](SETTINGS.md) for current behavior. Update the settings guide in the same
  change whenever a setting changes.
- For picture enhancement, find the relevant [roadmap milestone](ROADMAP.md#development-milestones).
  Check its dependencies, existing evidence and completion criteria before choosing the next task.
  Roadmap proposals are experimental until implemented and verified.

## Protect the live picture

- Keep capture focused on the newest frame. Recording, screenshots, logging and diagnostic
  readbacks must stay out of the critical path. Preserve the direct path with enhancements off.
- Keep enhancement optional, offline and PC-side. Cap enhanced output at 1920 × 1080 and
  60 fps. Keep a portable D3D11 path when vendor-specific acceleration is unavailable.
- Use only real frames for motion and reconstruction history. Reset temporal state on signal
  loss, cuts and incompatible format changes. Drop late synthetic frames before delaying live video.
- Keep private gameplay footage, logs, local settings and build output out of commits. Screenshots
  the owner has approved for training go in [training/screenshots](training/screenshots/README.md),
  one folder per game.
  For Restore weights, follow the [training and export instructions](tools/restore/README.md).

## Verify the change

For documentation, check local links, anchors and changed diagrams or equations. Review
the diff and run `git diff --cached --check` after staging.

For code, use the [Windows CI workflow](.github/workflows/build.yml) as the reference.
Run from the repository root with Visual Studio's C++ desktop tools and CMake installed.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
$test = Start-Process -FilePath .\build\Release\LaglessLumo.exe -ArgumentList '--self-test' -Wait -PassThru -NoNewWindow
if ($test.ExitCode -ne 0) { throw "Self-test failed with exit code $($test.ExitCode)" }
```

The self-test uses WARP for shader correctness. Measure latency and GPU cost on real hardware.
For timing or picture changes, compare the same scenes with enhancements off and on against
the [performance budgets](ROADMAP.md#performance-budgets). Keep Digimon Story Time Stranger
and Final Fantasy Resonance in the regression suite.

## Leave evidence for the next session

Update the relevant roadmap tasks as work progresses. Record the build, test setup, comparison,
results, regressions and next step. Link benchmark evidence before checking a performance or
quality task. Distinguish measurements from simulations and targets. If a test could not run,
say what remains unverified and leave that item open.

## After pushing

Always open a GitHub pull request after pushing a topic branch. If the branch already has
an open PR, use it for follow-up pushes. Default to a draft targeting `main` unless the user
specifies otherwise. Include the checks performed and share the PR link with the user.
