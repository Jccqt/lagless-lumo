# LumoAnalyze

Many Switch games draw below 1080p and the picture is enlarged before it reaches the capture card.
If that was done with a plain filter, the smaller picture can be solved for instead of guessed.
This tool checks screenshots to see whether that works for a game. It reads files only and changes
nothing in the viewer.

## Use it

1. In Lagless Lumo, check that the title bar shows **NV12** or **YUY2**. MJPG adds compression
   noise that hides the pattern. Turn the color range setting to match the console.
2. Press **P** in about ten different scenes of the same game. Pick scenes with plenty of detail.
3. Run the tool on the folder in PowerShell.

```powershell
.\LumoAnalyze.exe .\Screenshots --out .\Analysis
```

## Read the result

| Result | Meaning |
| --- | --- |
| recoverable | One size and filter explain the picture down to capture noise |
| size found, model not exact | A size stands out, but something else changed the picture too |
| no plain stretch found | Drawn at full size, or enlarged another way, such as FSR 1 |
| too little detail to tell | A dark or empty scene. Try another one |

**Leftover error** is what the model can't explain, in brightness levels. Capture noise alone
leaves about 0.5. **Stands out** says how many times lower that is than at nearby sizes.

With `--out`, each screenshot where a size was found gets two grayscale pictures. `-recovered.png`
is the smaller picture. `-leftover.png` shows what didn't fit, made 8 times brighter. A HUD drawn
at full size should appear there while the game world stays dark.

### Games that stretch twice

Some games draw the world small, stretch it to a middle size, then stretch that to 1080p. When one
stretch doesn't explain a picture, the tool looks for two and prints the middle size as well:

```text
drawn at 1216x684, bilinear
stretched twice: to 1728x972, then to full size, bilinear
```

The line below it says how far the middle size stands out and how much of the detail it explains.
Menus and text drawn at full size make up the rest, and the tool leaves them out of the search.
`-recovered.png` then has both stretches undone.

One screenshot proves little. Trust a size when most scenes of a game agree on it. Games with
dynamic resolution can change size from scene to scene.

A noisy card can hide the pattern. In a test with three times the usual noise, the tool guessed the
right size but reported **no plain stretch found**. If the summary shows the same closest guess in
most scenes, treat it as a lead worth checking. Guesses near 1031 lines mean nothing, because sizes
close to 1080 fit almost any picture.

## Limits

- The two-stretch search assumes both filters are bilinear or close to it, on stored values. Its limits were
  set on 28 screenshots from two games, so they may need adjusting for others.
- A picture that is mostly text or a bright flash can hide both sizes. Check that most scenes agree on the
  middle size.
- It checks brightness only. NV12 and YUY2 store less color detail.
- It assumes the picture fills the whole capture. Crop black bars first.
- It knows bilinear, Catmull-Rom, Mitchell and Lanczos-3 filters, on stored values or in linear
  light.
- Thresholds were set on made-up pictures. Real captures may show they need adjusting.

The math and its tests are in [native_grid.h](../../src/native_grid.h) and
[native_grid_test.cpp](../../tests/native_grid_test.cpp). Screenshots to try it on are in
[training/screenshots](../../training/screenshots/README.md).
