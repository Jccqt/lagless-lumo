# Training screenshots

Screenshots of Switch 1 games, for training and testing picture enhancement. One folder per game.

| Folder | Pictures | What the game does |
| --- | ---: | --- |
| [final-fantasy-resonance](final-fantasy-resonance) | 12 | [Stretches twice, menus at 1080p](../../ROADMAP.md#first-real-captures-final-fantasy-resonance) |
| [digimon-story-time-stranger](digimon-story-time-stranger) | 15 | [Draws at 720p, not a plain filter](../../ROADMAP.md#first-real-captures-digimon-story-time-stranger). `22-15-46` is the title screen |

All were saved by Lagless Lumo at 1920 × 1080 on December 23, 2026 with enhancements off. The file
name is the date and time.

## Add more

1. Take them with enhancements off and the title bar showing **NV12** or **YUY2**.
2. Put them in the folder for that game, named in lower case with dashes. Add a row to the table.
3. Look at every picture first. This repository is public, so leave out player names, friend lists,
   chat and the Switch home menu.

## Use them

- These are what the capture card saw, not sharp targets. Training also needs a sharper version of
  the same scene, or a [simulated stretch](../../ROADMAP.md#training-recipe).
- Pictures used for training can't also [judge the result](../../ROADMAP.md#training-sources). The
  [detail model](../../tools/detail/README.md) trains on one folder and tests on the other. Record the split
  for any other use before the first run.
- The pictures belong to the games' publishers. The project's MIT license doesn't cover them.
