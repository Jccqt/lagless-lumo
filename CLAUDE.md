@AGENTS.md

# Notes for Claude

[AGENTS.md](AGENTS.md) holds the shared rules. Change them there so every agent follows the same
version. This file covers what Claude sessions here also need.

## Leave working features alone

The direct viewer path, Restore, Smooth mode and FSR 1 already work. Build new enhancement work
beside them as an opt-in Labs feature. Replace one only when the user asks and the
[roadmap](ROADMAP.md#development-milestones) links evidence that the new version is better.

## Build and test

- Check for CMake and the Visual Studio C++ tools before promising a local build. If either is
  missing, push the topic branch and use the
  [Windows workflow](.github/workflows/build.yml), which builds and tests every push.
- Say where a result came from: local build, GitHub build, WARP or a real GPU.
- Put video datasets, Python environments and training output on a drive with room, outside Git.
  Approved screenshots go in [training/screenshots](training/screenshots/README.md).

## Be exact about evidence

- Label every number as measured, simulated or a target. Never report a simulation as a result
  from real hardware or gameplay.
- Try the math before a network when the problem can be solved directly. Test it on a known answer,
  then on real captures.
- Verify claims about a game's resolution or frame rate with a capture. Published reports conflict.
- The user is building this for players. Explain results in plain words and lead with what changes
  on screen.
