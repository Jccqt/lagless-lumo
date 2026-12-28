# Lagless Lumo · 1080p60 enhancement roadmap

**Goal.** Bring the clarity and motion of Switch 1 games closer to their Switch 2 editions on a
PC display. The PC does all extra work. Keep the original low-delay viewer available with one
switch. Cap enhancement at **1920 × 1080 and 60 frames per second**.

**Status.** Updated December 24, 2026. Real captures from two games have been measured, and the first
new feature has run on real hardware. [The plan in short](#the-plan-in-short) shows where things
stand. [Labs](SETTINGS.md#labs) describes the features available today.

[Short plan](#the-plan-in-short) · [Audit](#current-implementation) · [Design](#proposed-pipeline) · [Math](#reconstruction-and-motion) ·
[Budgets](#performance-budgets) · [Testing](#testing-and-evidence) ·
[Milestones](#development-milestones) · [Release](#release-criteria)

## The plan in short

The [phases](#development-milestones) hold the technical detail and the tests each step has to pass.
This table is the same plan in the order the work is being done.

| Step | What it does for the player | Phases | Status |
| ---: | --- | --- | --- |
| 1 | Smooth mode keeps working when a game's frame rate is uneven | [2](#phase-2--adaptive-frame-pacing-and-cadence-detection) | Built, being tested: [pull request 12](https://github.com/Jccqt/lagless-lumo/pull/12) |
| 2 | Smooth mode starts without freezing the picture | None, a bug fix | Built, being tested: [pull request 13](https://github.com/Jccqt/lagless-lumo/pull/13) |
| 3 | Final Fantasy Resonance and similar games look sharper | [1](#phase-1--diagnostics-replay-and-stretch-analysis), [3](#phase-3--exact-recovery-and-1080p-reconstruction) | In progress. The analyzer now [finds both stretches](#first-real-captures-final-fantasy-resonance). Next: undo them live as a Labs option |
| 4 | Fewer ghosts and glitches in added pictures | [4](#phase-4--improved-optical-flow-and-hardware-acceleration), [5](#phase-5--occlusion-aware-frame-generation) | Planned |
| 5 | Digimon Story Time Stranger and similar games look sharper | [6](#phase-6--specialized-lightweight-ai-models) | Planned |
| Maybe | Real detail gathered from several pictures in a row | [7](#phase-7--temporal-super-resolution) | Only if step 4 tracks motion accurately enough |
| 6 | Lumo picks the right settings by itself | [8](#phase-8--automatic-game-aware-enhancement) | Planned |
| 7 | More games tested | [9](#phase-9--performance-optimization-and-compatibility) | Planned |
| 8 | Lighter on the graphics card and steady in long sessions | [9](#phase-9--performance-optimization-and-compatibility) | Planned |
| 9 | A finished release | [10](#phase-10--release-validation-and-stabilization) | Planned |

## What success looks like

A slow camera pan should reveal more stable detail. A moving character should keep a clean
outline as it passes a fence. Dialogue should stay legible. If the game cuts to a menu, show
the real menu immediately. When the PC falls behind, drop optional work first.

HDMI carries the finished picture. Lumo can align observations across time and estimate
intermediate images. It cannot increase game simulation speed, reduce loading times, guarantee
the correct contents of hidden surfaces or give a 30 fps game native 60 fps input response.
For example, [AMD's FSR 3 integration](https://gpuopen.com/fidelityfx-super-resolution-3/)
uses engine motion vectors, depth and UI handling that the capture card cannot supply.

### What is feasible

These are expectations to test. They are not results.

| Goal | Expectation | Reason |
| --- | --- | --- |
| Undo a plain 720p or 900p stretch | Close to exact | The stretch is a [solvable linear system](#recover-the-image-the-game-drew) |
| Cleaner 1080p edges and text | Good | A recovered 720p image is an easier input than a blurred 1080p one |
| Extra real detail | Partial | It exists only across several moving frames. Anything beyond that is a learned guess |
| Smoother motion from 30 fps | Good on pans, weaker on effects | HDMI carries no depth or motion vectors |
| 60 fps input response, better assets, draw distance, loading | Not possible | The console never computes or sends them |
| In-between frames with no added delay | Not possible | The next real frame must arrive first |

| Design constraint | Decision |
| --- | --- |
| Reference PC | GTX 1660 Ti, Ryzen 5 3600, 16 GB RAM, Windows, 120 Hz display |
| Reference input | Docked Switch 1, Acasis VC-002 Pro, USB 3, preferably uncompressed NV12 or YUY2 at 1080p59.94 or 1080p60 |
| Lower-resolution input | Test genuine 720p capture separately from a soft picture inside a 1080p signal |
| Output | Match 59.94 or 60 Hz cadence. On a 120 Hz screen, target 60 presentations per second |
| Latency | Allow one output interval of intentional delay during interpolation. Keep enhancement off by default |
| Compatibility | Offline Direct3D 11 shaders, optional hardware acceleration and graceful fallback on slower GPUs |
| Larger windows | Ordinary display scaling after enhancement. Never allocate a larger enhancement target |

## Current implementation

The following findings come from the source. The reported gameplay symptoms still need
instrumented recordings.

| Verified behavior | Why it matters |
| --- | --- |
| [Renderer](src/renderer.cpp) runs [FSR 1](src/upscaler.cpp) only when the fitted width grows by at least eight pixels. | A 1080p signal filling a 1080p display bypasses the upscaler, even if the game rendered below that resolution. |
| [Restore training](tools/restore/train.py) derives proxy targets from captures and favors a 1.5× stretch. [Restore](src/restorer.cpp) uses phase information for a period of three. | This is evidence of a scaling pattern. It cannot establish the game's exact resolution. Other filters and variable resolution need separate tests. |
| The renderer checks stretch every 30 uploads and [the tracker](src/frame_gen_logic.h) needs eight observations with 75% agreement. | At 60 uploads per second, initial detection takes about 3.5 seconds. Log changes during dynamic resolution shifts. |
| Restore runs during RGB conversion, before the render loop decides whether a capture is unique. [Smooth](src/frame_gen.cpp) receives the resulting RGB image. | Repeated captures can incur repeated work. Compare flow on raw and restored images to test whether sharpening changes motion estimates. |
| [Repeat detection](src/frame_gen_logic.cpp) samples every fourth pixel on both axes. A repeat requires mean difference ≤ 1 and at most 0.5% of samples changing by more than six luma levels. | A 64 × 64 change covers about 0.2% of a 1080p image. Small sprites can be missed. Animated overlays can have the opposite effect. |
| The pacer locks after six alternating captures, unlocks after two breaks in eight, and accepts new-frame gaps of 25–45 ms. [Capture](src/video_capture.cpp) discards the source timestamp. | Unevenly spaced frames and USB arrival jitter can interrupt interpolation even at an average of 30 fps. |
| [Precise motion](src/shaders/motion.hlsl) already checks both directions. [Composition](src/shaders/frame_gen.hlsl) copies the newer frame if over 20% of the image fails the block test. [Presentation stats](src/app.cpp) count the submitted intermediate pass. | A counted interpolation can be a full copy. Measure useful motion, fallback and actual display separately. |

### Scheduling experiment

A ten-second simulation of the baseline pacer used 600 evenly timed captures, an initially
empty history, a new first frame, no cuts and no GPU failures. Each number below is how many
captures a game image lasts before the next image. Repeat each sequence to fill the run.

| Hold sequence | Underlying game fps | Intermediate requests |
| --- | ---: | ---: |
| `2` | 30 | 297 |
| `2, 2, 2, 3, 1` | 30 | 60 |
| `3, 1` | 30 | 0 |
| `2` with every repeat classified as new by a changing HUD | 30 | 0 |
| `1` | 60 | 0 |

These are scheduling predictions. Reproduce them in the baseline test harness before using
them to compare changes. They say nothing about how many images reached the monitor.

### Pacing in a real recording

A 17-second Digimon Story Time Stranger recording made by Lumo on December 23, 2026 holds 1,011 captures.
Lumo's own repeat rule finds 486 new pictures, or 28.8 per second. These are **measured** from the
compressed recording, so small changes may be counted differently live.

| Captures each picture stays on screen | Pictures |
| ---: | ---: |
| 1 | 66 |
| 2, the steady 30 fps rhythm | 330 |
| 3 | 87 |
| More | 2 |

Replaying that rhythm through a copy of `SmoothPacer` is a **simulation**. It adds an in-between frame
for 244 of the 486 pictures, or 50%, and stays locked for 56% of captures. The same copy adds one for 503
of 506 pictures from a perfectly steady 30 fps source. In the least steady second it adds none.

[Pull request 12](https://github.com/Jccqt/lagless-lumo/pull/12) adds a second pacer, `EvenPacer`, as an
option that is off by default. It accepts gaps of two or three captures and ignores small changes over
a repeated picture. This is also a **simulation**, using the recording's arrival times and scene cuts:

| Same 445 pictures, small changes ignored | `SmoothPacer` | `EvenPacer` |
| --- | ---: | ---: |
| Pictures with a useful in-between frame | 258 (58%) | 401 (90%) |
| Real frames skipped because the next came early | 4 | 8 |

A real frame still waits one capture at most. The in-between frame stays halfway, which splits a
three-capture jump into two equal steps. The ideal position there would be two thirds. A 60 fps
source that drops frames at random can pass for 30 fps briefly: 0.06% of real frames are skipped at
15% drops and 1.4% at 35%.

A **live** comparison followed on December 23, 2026: Digimon Story Time Stranger on Switch 1, GTX 1660 Ti,
VC-002Pro at 1080p60 NV12, vsync off, Restore and upscaling off, build `1065138`. The player made one run with
each timing in the same city area while recording. The runs were not identical, and each timing
uses its own rule for what counts as a new picture.

| Lumo's own log, 10-second windows | Today's timing | Even timing |
| --- | ---: | ---: |
| Windows measured | 4 | 6 |
| New pictures with an in-between frame shown | 705 of 1,102 (64%) | 1,521 of 1,651 (92%) |
| Lowest and highest window | 53% to 76% | 79% to 100% |
| Real frame's wait for its slot, average | 17.20 ms | 17.22 ms |
| Longest wait | 17.70 ms | 18.43 ms |
| In-between frame GPU time, average | 3.09 ms | 3.11 ms |
| In-app delay without that wait, average | 0.69 ms | 0.77 ms |

A replay suggests why the lowest even windows dipped: fast camera turns look like scene cuts, so the
real frame shows at once. A second rule now tells turns from cuts by comparing each change with the three
pictures before it. In a **simulated** replay of both runs, all 88 such pictures get an in-between frame.

The player still saw uneven motion. The main cause left is a picture held for three
captures: the in-between and real frames fill two of them and the third shows no movement. That happened 222
times in 51 seconds. Filling it needs one more capture of delay and in-between frames at one third and two thirds.

The same log shows a problem that predates this option. Turning Smooth mode on for the first time held the
picture for 13.1 seconds before it was ready.

### Permanent regression cases

- **Digimon Story Time Stranger.** A player reported mixed glitches with Smooth and Restore
  enabled. [Bandai Namco](https://www.bandainamcoent.com/news/digimon-story-time-stranger-nintendo-switch-systems-graphics-specs)
  lists up to 30 fps for Switch 1 and up to 60 fps for Switch 2 performance mode.
  [RPG Site observed uneven pacing](https://www.rpgsite.net/feature/20936-digimon-story-time-stranger-switch-2-vs-ps5-pro-xbox-steam-deck-pc-ayn-thor).
  Test city turns, characters crossing scenery, battles, particles and cuts. Separate source
  stutter, dropped captures, interpolation errors and GPU overload.
- **Final Fantasy Resonance.** The player saw little change in sharpness or smoothness.
  [Square Enix describes the HD-2D presentation](https://eu.store.square-enix-games.com/final-fantasy-resonance)
  and [RPG Site compares the versions](https://www.rpgsite.net/feature/21588-final-fantasy-resonance-switch-2-vs-steam-deck-full-game-rog-ally-ayn-thor-settings-performance).
  Published accounts agree on a 30 fps target for Switch 1 and conflict on how steadily it holds.
  Measure it here. Test camera scrolling, small sprites, dialogue, animated UI and spell effects.
  Check for missed cadence, whole-frame copies and deliberate stepped animation separately.

## Proposed pipeline

```mermaid
flowchart TD
  A[Switch HDMI] --> B[Latest capture and timestamps]
  B --> C[Raw luma and color]
  B --> D[Original recording and screenshots]
  C --> E[Cadence, cuts and UI masks]
  C --> F[Source height, filter and HUD map]
  C --> G[Bidirectional motion]
  E --> G
  G --> H[Confidence and visibility]
  F --> E
  F --> I[Recover and enlarge real frames up to 1080p]
  H --> I
  E --> I
  I --> J[Enhanced real frame history]
  J --> K[Interpolate at target time]
  H --> K
  E --> L[Presentation scheduler]
  K --> L
  J --> L
  C --> L
  L --> M[Display and Lumo controls]
```

- **Capture** keeps only the newest sample. Preserve source time, arrival time, sequence number
  and format generation. Keep recording and screenshots on their existing independent paths.
- **Analysis** separates changes in the world from HUD activity. Estimate motion on real,
  unsharpened frames. Store vectors in source pixels and convert them to output coordinates
  once when sampling reconstructed images.
- **Recovery** undoes the console's stretch when the model fits. Its leftover error marks pixels
  drawn at 1080p, usually the HUD. Pacing, motion and reconstruction share that map.
- **Reconstruction** processes each unique world frame once. Reuse the result for repeats while
  applying current protected UI pixels. Keep a short history of real observations only.
- **Presentation** selects the newest safe image. Never feed an interpolated image back into
  analysis or reconstruction. Reset history on cuts, disconnects, format or color-range changes,
  incompatible settings and timestamp discontinuities.

### Timing decisions

```mermaid
flowchart TD
  A[Output slot] --> B{Cut, reset or native 60 fps?}
  B -->|Yes| C[Show newest real image]
  B -->|No| D{Target between two reliable real frames?}
  D -->|No| E[Show a real image or repeat the last safe image]
  D -->|Yes| F{Enough time before deadline?}
  F -->|No| C
  F -->|Yes| G[Interpolate trusted regions]
  G --> H[Use real samples for uncertain regions and UI]
  H --> I[Present and record coverage]
```

Carry [Media Foundation sample times](https://learn.microsoft.com/en-us/windows/win32/api/mfreadwrite/nf-mfreadwrite-imfsourcereader-readsample)
in 100 ns units. Map valid, monotonic source times to the local high-resolution clock. Use
arrival times if source times are missing or unreliable. Keep the existing
[DXGI waitable swap chain](https://learn.microsoft.com/en-us/windows/uwp/gaming/reduce-latency-with-dxgi-1-3-swap-chains)
and limit pending work to one real image and its optional intermediate.

For output rate $f$, set $\Delta=1/f$. While interpolating, target source time
$T_* = T_{\mathrm{slot}}-\Delta$ on the aligned clock. Given real frame times $T_0<T_1$,

$$
t = \frac{T_* - T_0}{T_1 - T_0}, \qquad 0 < t < 1.
$$

At a real timestamp use the real image. At steady 30 fps, $t=0.5$ between consecutive
images. Irregular arrivals can leave gaps that one interval of delay cannot cover. Never
extrapolate across those gaps or queue a late intermediate behind its real successor.

## Reconstruction and motion

These equations define candidate algorithms. Fit thresholds on development clips and freeze
them before evaluating held-out games. Benchmark each addition against the simpler path.

### Recover the image the game drew

If a game draws at 720p and the console enlarges it with a fixed linear filter, a 1080p capture
holds more samples than there are unknowns. Solve for the original before asking a network to
guess. For capture $y$, drawn image $x$ of height $h$ and enlargement filter $U_h$,

$$
y = U_h x + n,\qquad
\hat x_h = (U_h^\top U_h + \lambda I)^{-1} U_h^\top y.
$$

The filter is separable, so each axis is a banded system. Find the source height one axis at a
time by enlarging each candidate again and measuring what does not match. Dividing by the noise that a fit of that size
would leave stops large candidates from winning just because they can fit anything.

$$
r(h) = \frac{\operatorname{mean}\left|y - U_h \hat x_h\right|}{\sqrt{1 - h/1080}},\qquad
M(p) = \left[\,\left|y - U_h \hat x_h\right|(p) > \tau\,\right]
$$

A sharp dip in $r$ identifies the height and filter. $M$ marks pixels the model cannot explain,
such as a HUD drawn at 1080p over a 720p world. [Descale](https://github.com/Irrational-Encoding-Wizardry/vapoursynth-descale)
uses the same banded solve to undo upscaling in video.

#### What the simulation shows

A synthetic scene with edges, thin lines and texture was drawn small, enlarged to 240 × 240 pixels
with four common filters, then given 0.5 levels of noise and 8-bit rounding. Heights are scaled to
a 1080-line output. The filter length and linear light rows used random lines of pixels instead. **These numbers are simulated.**

| Check | Result |
| --- | --- |
| Recovered 720p compared with the drawn image | 51–54 dB. Plain downscaling gives 29–34 dB |
| Recovered 900p | 49–52 dB |
| Height search at 720, 774, 810 and 900 lines | Error at the true height is about 5 to 7 times lower than at neighboring heights |
| HUD drawn at 1080p | Mean error 35.8 levels in the HUD box and 0.34 in the world |
| Inverse filter length | 17 taps per axis lose at most 0.3 dB compared with the full solve |
| Wrong filter assumed | 31–44 dB |
| Enlarged in linear light but solved in gamma | 31–34 dB |
| Four frames with exactly known motion | 3.8–4.3 dB above the best simple enlargement |
| Four frames with 0.25–0.5 pixel motion error | From 0.8 dB above to 5.4 dB below it |

The last two rows used one global pan and one noise draw, so treat them as a direction only. They
are the reason [temporal super-resolution](#development-milestones) comes late. It needs motion that
is accurate to a small fraction of a pixel.

**Expected failures.** Recovery does not apply to FSR 1, which
[Splatoon 3 lists in its licenses](https://www.gonintendo.com/comments/5075), to temporal upscalers,
to effects applied after scaling or to MJPG capture. NV12 and YUY2 also store less color detail
than brightness, so solve for brightness only. Use Restore or the original picture in these cases.

#### First real captures: Final Fantasy Resonance

Twelve 1920 × 1080 Switch 1 screenshots, saved by Lumo on December 23, 2026 with enhancements off.
**These numbers are measured**, with one-off scripts that are not in the repository. The pictures are in
[training/screenshots](training/screenshots/final-fantasy-resonance).

| Check | Result |
| --- | --- |
| Outer stretch | Exactly 1728 × 972, or 90%, in 11 of 12 pictures by a separate repeating-pattern test. The twelfth is a question screen over a soft background with an 8-pixel block pattern |
| Inner stretch | A second, changing size below that in 10 of 12: 1037 × 584, 1064 × 599, 1216 × 684, 1282 × 722, 1309 × 737, 1313 × 739 and 1383 × 778. All are close to 16:9, which suggests dynamic resolution |
| Menus and portraits | Drawn over the stretched world without the 90% pattern, so at full 1080p |
| Filter | Bilinear fits best or ties for both stretches in the four pictures compared |
| Leftover error, outer stretch | Median 0.17–0.22 levels, close to rounding noise |
| Leftover error, both stretches solved together | Median 0.42–0.71 levels, so something small is still not modeled |
| Recovered picture | Sprite and rock edges look sharper in two crops. Smooth areas gain faint grain. Not compared with a plain sharpener or Restore |

The game draws the world at a changing size, enlarges it to 972 lines, then enlarges that to 1080.
Extend the model to two filters and solve once:

$$
y = U_{972 \to 1080}\, U_{h \to 972}\, x + n
$$

The analyzer first assumed one stretch. It reported no plain stretch in nine pictures
and an inexact size in three, so its verdict was wrong for this game. A repeating pattern alone is
also ambiguous here. The 972-line step repeats every strong height 108 lines away, so 684 also
appears as 792. Fitting both stretches picks the right one.

**The analyzer now looks for two.** Measured on the same pictures with the GitHub build of
`LumoAnalyze.exe` on December 24, 2026:

| Check | Result |
| --- | --- |
| Ten pictures with two stretches | All ten give 1728 × 972 and the same inner size as the table above |
| Question screen and white battle flash | No two-stretch result. The one-stretch search still reports a size near full height, which means nothing |
| Digimon Story Time Stranger, 14 pictures, plus its title screen and the Switch home menu | No two-stretch result in any |
| Verdict | "Size found, model not exact". The leftover is 0.76–0.89 levels down and 0.97–1.52 across, against about 0.45 on synthetic pictures |

The limits were set on these same 28 pictures, so this is not an independent test. A native 1080p game
is still needed. Twelve made-up full-size scenes gave false alarms until the last stretch also had to
stand out by itself. Four of them are now in the build's checks.

**Unstretch now does this live**, as an opt-in Labs feature beside Restore. The size finder follows the
game on a background thread. The graphics card solves for the small brightness picture, enlarges it with
FSR 1's edge-aware filter, sharpens lightly and keeps the captured pixel wherever the two
stretches don't explain it.

The method was chosen on **simulated** captures: Digimon screenshots shrunk to a known original, stretched
twice, with noise added. Average PSNR in dB and SSIM over seven pictures:

| Method | Drawn at 584 lines | Drawn at 684 lines |
| --- | ---: | ---: |
| Captured picture | 29.07 / 0.9228 | 29.88 / 0.9346 |
| Plain sharpener (RCAS) | 29.84 / 0.9167 | 30.93 / 0.9298 |
| Solve, then Lanczos | 30.66 / 0.9432 | 32.08 / 0.9550 |
| **Solve, then FSR 1 and light sharpening** | **30.76 / 0.9467** | **32.22 / 0.9573** |

A wrong size is safer than it sounds. With the limits used, being 1 to 20 lines off still gave 0.8 to 1.5 dB over
the captured picture in the same kind of simulation, against 2.2 dB at the right size.

**Compared with Restore, also simulated.** Six 1080p pictures made from Digimon screenshots, stretched twice
from three sizes, then run through the shipped shaders on a GTX 1660 Ti. PSNR in dB and SSIM:

| Drawn lines | Captured picture | Restore | Unstretch |
| --- | ---: | ---: | ---: |
| 584 | 28.96 / 0.9114 | 29.73 / 0.9220 | **30.56 / 0.9347** |
| 684 | 29.86 / 0.9255 | 31.02 / 0.9385 | **32.07 / 0.9515** |
| 778 | 30.42 / 0.9340 | 31.88 / 0.9475 | **32.82 / 0.9588** |

Restore was trained for a single stretch from 720p, so this is not the job it was made for.

**Measured** on December 24, 2026 with [GitHub build 51484930572](https://github.com/Jccqt/lagless-lumo/actions/runs/51484930572),
on a GTX 1660 Ti and Ryzen 5 3600, with the same screenshots:

| Check | Result |
| --- | --- |
| Final Fantasy Resonance | The right size in all ten pictures with two stretches. The other two are left alone |
| Digimon, title screen and home menu | All 16 left alone |
| Finding a new size from a wrong one | Right in all ten, in 0.22–0.29 s with four running at once. It took 0.7–1.0 s before |
| From the first frame to a new sharpened size | 0.35–0.37 s on a made-up picture, through the real measuring thread |
| Handing a frame to the measuring thread | 0.14 ms at most, including starting the thread. The lines are copied there, not on the picture's thread |
| Graphics card time at 1080p | 1.15 ms in the middle and 1.36 ms at most, in three runs of about 400 with no game open |
| Grain | Prototype on four pictures: a grain limit close to the shipped one cut the added grain in smooth areas by half or more, with the same detail at edges. In three crops the grain in sky and sand is no longer visible |

The detection limits were set on these same screenshots, so this is not an independent test.

**First live play, measured** on December 24, 2026 with the same build and PC: about 12 minutes through a
capture card, about 8 of them with Unstretch on. Then eight new screenshots from that session, which played no
part in setting the limits.

| Check | Result |
| --- | --- |
| New screenshots | The right 1728 × 972 step in all five Final Fantasy scenes. A menu and two Digimon scenes are left alone |
| How often the game changes its size | Up to three times a second while moving, between 584 and 778 lines. Still for minutes at a time otherwise |
| Following it | One step behind while moving, about 0.35 s each time |
| Wrong find | One, probably: 1680 × 946 by way of 1794 × 1009 for 10 s, before the game itself was running. No picture of it was saved |
| Delay on the processor | 0.32–0.47 ms on average over 10 s at a time with it on, and 0.31–0.47 ms with it off, in stretches without menus open. This leaves out the graphics card time |
| Graphics card time | 1.08–1.19 ms a frame during play |
| By eye, in five zoomed spots | Sprites, rock, trees and grass are crisper. Text and the minimap look the same. Sand and water gain a little fine texture |

**Changed because of that play:** the finder tries sizes near the last one first and skips work it doesn't need.
A drawn size above 90% of the size in between no longer counts. With [GitHub build
51488274272](https://github.com/Jccqt/lagless-lumo/actions/runs/51488274272) on the same PC, a new size takes
0.10–0.15 s instead of 0.30–0.39 s on these screenshots, all 15 sizes stay the same, and the four
sharpened pictures compared are identical.

While it is behind, **simulated** on four pictures drawn at 684 lines: a size 2 to 100 lines off gives 30.4 to
31.1 dB. The right size gives 32.1 dB and the captured picture 29.8 dB. So the picture is less sharp for a moment,
but still better than without Unstretch.

Still open: live play with the faster version, LPIPS, and the full delay with it on and off.

#### First real captures: Digimon Story Time Stranger

Sixteen Switch 1 screenshots, saved the same way on December 23, 2026: fourteen in the game, one title
screen and one Switch home menu. **Measured**, with one-off scripts that are not in the repository.

| Check | Result |
| --- | --- |
| Drawn size | 1280 × 720 in all 14 game pictures. It did not change between scenes |
| Home menu and title screen | Neither shows the 720p pattern |
| Best plain filter | Bilinear, but the median leftover is 0.80–1.27 levels in the five pictures compared. A synthetic bilinear control leaves 0.19 |
| Any fixed linear filter | Ruled out in those five. Aligned pixel windows should have directions with almost no variation. The smallest spread is 2.3–5.3 levels, against 0.4 in the control |
| Where the leftover is | On outlines and edges, in the two crops viewed |
| Recovered picture | Barely sharper than the capture |

**Something like FSR 1, but not proven to be it.** On December 27, 2026 a one-off script fitted a 720p picture through several
enlargers to a 288 × 288 piece of seven pictures, brightness only. This is **measured** on the captures. The control is **simulated**: the same
scene through real FSR 1 in color, then rounded like a capture. Average leftover in levels:

| Enlarger assumed | Seven real pieces | FSR 1 control, six of the scenes |
| --- | ---: | ---: |
| Bilinear | 1.30–2.52 | 0.88–1.68 |
| Catmull-Rom, Mitchell, Lanczos | 1.32–2.73 | Not run |
| FSR 1 with its sharpening | 0.98–2.05 | 0.46–0.81 |

FSR 1 fits better than bilinear in all seven, by 19 to 32%. Real FSR 1 would leave about half of what is left over.

The game draws at 720p, then enlarges it with something that treats edges differently, or adds an
edge effect or sharpening afterward. The exact method has not been identified. **Exact recovery does
not fit this game.** Its fixed 720p grid is still useful: a learned model can take it as known.

### Estimate what degraded the picture

Use this general model when exact recovery does not fit.

$$
Y_t = Q_t(U_t D_t B_t X_t) + n_t = H_t(X_t) + n_t
$$

$X_t$ is the desired image, $B_t$ blur or anti-aliasing, $D_t$ reduced rendering resolution,
$U_t$ enlargement, $Q_t$ capture color conversion and quantization, and $n_t$ residual noise.
$H_t$ combines the degradation steps. Many originals can yield the same capture.

Combine stretch phase, local edge spread and frequency measurements. Test simulated heights
of 540, 600, 648, 720, 810, 900 and 1080 lines plus continuous scale changes. Estimate
degradation per region so a sharp HUD can coexist with a soft world. Favor the original when
evidence is weak. Use [FSR 1](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/super-resolution-spatial/)
for genuine enlargement and compare it with bilinear scaling. Avoid stacking sharpeners.

### Align and combine real observations

$$
\hat X_t = \underset{X}{\arg\min}\;
\sum_{k=0}^{K}\sum_p w_{k,p}\,
\rho\left([H_{t-k}(W_{t\to t-k}X)]_p-Y_{t-k,p}\right)
+\lambda_s R_s(X)+\lambda_t R_t(X)
$$

$$
\rho(r)=\sqrt{r^2+\epsilon^2}
$$

Start with $K=2$ previous real observations. $W$ moves the candidate image into each
observation's coordinates. At pixel $p$, $w_{k,p}$ discounts unreliable observations.
The Charbonnier penalty $\rho$ reduces the influence of large errors. $R_s$ penalizes
ringing and $R_t$ penalizes inconsistent detail after motion alignment.

Approximate the objective with bounded shader passes. Warp earlier samples to the current
frame, clamp them to a plausible current neighborhood, then fuse trusted samples. Clear
history for disocclusions and scale changes. Compare with a single-frame restore on long
static scenes. [Frame-Recurrent Video Super-Resolution](https://arxiv.org/abs/1801.04590)
motivates temporal reuse. [Research on long-term stability](https://arxiv.org/abs/2112.08950)
documents how high-frequency errors can accumulate.

### Check motion in both directions

$$
E_{fb}(p)=\left\|F_{0\to1}(p)+F_{1\to0}(p+F_{0\to1}(p))\right\|_2^2
$$

$$
C(p)=\exp\left(-\frac{E_{fb}}{\sigma_f^2}
-\frac{E_{\mathrm{photo}}}{\sigma_p^2}
-\frac{E_{\mathrm{grad}}}{\sigma_g^2}\right)
$$

$F$ maps a pixel from one real frame to the other. A reliable round trip returns near its
start. Use squared aligned brightness and gradient residuals for the other two errors.
Fit positive scales $\sigma$ to capture noise and motion. Reject out-of-bounds samples.
Evaluate both directions separately and reduce trust near conflicting motion boundaries.

Compare the existing multiscale shader with [AMD's optical flow approach](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/optical-flow/).
Fit robust camera motion first, then refine local deviations near edges at half resolution.
The [GTX 1660 Ti uses TU116](https://www.nvidia.com/en-us/geforce/news/geforce-gtx-1660-ti-advanced-shaders-streaming-multiprocessor/).
[NVIDIA's capability table](https://docs.nvidia.com/video-technologies/optical-flow-sdk/nvofa-application-note/)
lists 4 × 4 vectors and no hardware cost map on Turing, and supports every Turing chip except TU117.
Its 1080p figures on a Turing RTX 6000 range from 225 to 768 fps depending on the preset. The
reference PC has the driver file `nvofapi64.dll`, but no optical flow call has been run on it.
Probe support at runtime using the [NVOF API](https://docs.nvidia.com/video-technologies/optical-flow-sdk/nvofa-programming-guide/index.html).
Compute confidence in Lumo and include synchronization overhead in comparisons.

### Resolve visibility at intermediate positions

Project endpoint motion to the target time. Resolve competing projections using confidence
and alignment error, then derive separate backward sampling coordinates for each source.
For warped colors $A_i$, source visibility $V_i$ and confidence $C_i$ at a target pixel,

$$
a_0=(1-t)V_0C_0,\qquad a_1=tV_1C_1,\qquad
\hat I_t=\frac{a_0 A_0+a_1 A_1}{a_0+a_1}.
$$

Evaluate the division only when the weight sum exceeds $\epsilon$. If only one source sees
the background, use that source. If neither is reliable, use a real sample locally. Preserve
protected UI pixels exactly. Reserve full-frame rejection for cuts or widespread failure.
Most background uncovered by a moving object is visible in one of the two real frames, so choosing
the correct side should remove more ghosting than blending both.
Compare visibility weighting from [Super SloMo](https://arxiv.org/abs/1712.00080)
with collision handling from [Softmax Splatting](https://arxiv.org/abs/2003.05534).
Use [RIFE](https://arxiv.org/abs/2011.06294) as an offline comparison for arbitrary target times.
One port lists its [4.25-lite model](https://huggingface.co/fastforks/rife) at 14–21 ms per 1080p
frame on an RTX 5060 Ti, which rules it out for live use on the reference GPU.

### Follow curved motion

A straight line between two frames is wrong when an object turns or a camera speeds up. One older
real frame $T_{-1}$ supplies the change without waiting for another frame. For evenly spaced frames
and a point at $x_0$ in the older of the two frames being interpolated,

$$
v = F_{0\to1}(x_0),\qquad a = F_{0\to1}(x_0)+F_{0\to-1}(x_0),\qquad
x(t) = x_0 + t\,v - \tfrac{1}{2}t(1-t)\,a.
$$

At $t=0.5$ the correction is $-a/8$. Apply it only where all three frames agree and fall back to a
straight line elsewhere.

## AI experiments

Train two independent small networks. One predicts bounded detail corrections and strength.
The other refines confidence and visibility near motion boundaries. Begin with eight feature
channels and reduced-resolution convolutions. Evaluate each network in isolation.

### Training sources

| Source | Use |
| --- | --- |
| Free PC demos of [Digimon Story Time Stranger](https://store.steampowered.com/app/3815860/Digimon_Story_Time_Stranger_Demo/) and [Final Fantasy Resonance](https://screenrant.com/square-enix-final-fantasy-resonance-free-steam-demo/) | 1080p60 reference footage from the regression games. Check the terms of each demo first |
| Switch games reported to run at native 1080p60, such as [Mario Kart 8 Deluxe](https://www.nintendolife.com/news/2017/03/mario_kart_8_deluxe_runs_at_60fps_in_1080p_when_docked) | Real middle frames and sharp targets. Confirm native resolution with the analyzer |
| Open-source game scenes rendered on the PC | Exact motion and visibility |
| [Recorded PC gameplay](https://huggingface.co/datasets/Shofo/shofo-gameplay-24-games), 24 games at 60 fps and more | Real middle frames for Smooth mode. The uploader gives an MIT license. Permission from the publishers is not mentioned |
| Research sets such as [QRISP](https://www.qualcomm.com/developer/software/qualcomm-rasterized-images-dataset) | Variety, only if the license permits distributing trained weights |

| [Blender open movies](https://studio.blender.org/films/) | Openly licensed characters and motion. Check the license of each film |
| A Switch left running, such as computer-only matches or title screen demos | Real capture footage without anyone playing. Use it mainly for testing |

Prefer rendered scenes and open movies for the general model, since both can be collected without
playing. Avoid videos from streaming sites. Their compression removes the detail the model has to
learn, and their terms and copyright rarely allow this use.

Footage of a regression game used for training cannot also judge the result. Keep separate scenes
for testing and report them apart from unseen games.

Start with one general model. Then test optional weights tuned to a single game.
[DLSS 1.0 was trained per game](https://www.anandtech.com/show/15648), and
[one cloud gaming study](https://arxiv.org/abs/2501.06880) reports a 1.81 dB average gain from
content-specific fine-tuning.

### Training recipe

1. Build paired sequences from owned or licensed high-quality gameplay and synthetic scenes.
   Simulate blur, different sampling kernels and phases, dynamic scaling, chroma subsampling,
   capture noise, compression, overlays and repeat patterns. Include clean identity examples.
2. Split by game before sampling patches. Keep the two priority games in regression testing
   and keep separate unseen games for final evaluation. Record data provenance, split, seed,
   model version and degradation settings. Keep private game footage outside Git. Approved
   screenshots are in [training/screenshots](training/screenshots/README.md).
3. Train on sequences. Use available real middle images as interpolation targets. Optimize
   the following loss with positive weights selected on validation clips.

$$
\mathcal L=\mathcal L_{\mathrm{image}}
+\lambda_g\mathcal L_{\mathrm{gradient}}
+\lambda_t\mathcal L_{\mathrm{temporal}}
+\lambda_h\mathcal L_{\mathrm{HUD}}
+\lambda_o\mathcal L_{\mathrm{overshoot}}
$$

Measure image and edge error against the reference, temporal error over valid aligned pixels,
HUD changes against clean UI and overshoot outside local reference bounds. Review motion at
normal speed as well as numerical scores. The [perception–distortion tradeoff](https://arxiv.org/abs/1711.06077)
explains why sharp-looking results can depart from the source.

Extend [training and export](tools/restore/README.md) to emit HLSL and CPU reference weights.
Check numerical agreement before benchmarking. Keep a shader-only fallback without either
model. Ship a model only if it improves held-out footage within the same budget.

## Performance budgets

**All figures here are proposed engineering targets.** Measure them on the reference PC with
both enhancement features active at 1080p60. Count a demanding frame from conversion through
final composition, including copies, hardware interop and synchronization.

| Stage | GPU planning allowance |
| --- | ---: |
| Conversion and analysis | 0.5 ms |
| Motion and confidence | 2.5 ms |
| Real-frame reconstruction | 2.0 ms |
| Interpolation and occlusion handling | 1.5 ms |
| Sharpening and composition | 0.5 ms |
| **Total** | **7.0 ms** |

- **Time.** Target under 8 ms at the 95th percentile and under 12 ms at the 99th percentile
  for demanding frames. Also report all-frame percentiles and time spent waiting on the CPU.
  Use asynchronous GPU queries. Do not block presentation to read counters.
- **Latency.** At 60 Hz the intentional hold is about 16.67 ms. Track this separately from
  processing, display wait and external capture latency. Preserve the existing direct path
  when disabled. Benchmark at both 60 and 120 Hz with vsync on and off.
- **Memory.** Six current RGBA16F Restore surfaces cost about 94.9 MiB at 1080p
  ($1920 \times 1080 \times 8 \times 6$ bytes), excluding other textures and driver overhead.
  Start with a provisional 256 MiB ceiling for all live enhancement textures and buffers
  above the disabled path. Verify peak allocations including scratch space, histories and
  hardware interop. Track process memory separately. Reuse non-overlapping resources.
- **Overload.** Skip a predicted late intermediate immediately. On sustained budget misses
  disable learned refinement, reduce fine-motion work, then bypass interpolation and costly
  restoration. Restore one tier at a time after sustained headroom. Log transitions and test
  for oscillation. Keep the newest real image available throughout.

## Testing and evidence

Use a repeatable replay suite plus live hardware runs. Include both priority games in every
phase that changes image quality or timing. For release, cover at least 20 games across 3D,
HD-2D, pixel art, racing, fighters, effects-heavy scenes, menus and native 60 fps gameplay.

| Test | Method and evidence |
| --- | --- |
| Frame generation | From genuine 60 unique fps footage, hide alternate frames. Feed the retained frames twice each at 60 Hz and compare generated images to withheld originals. Label cuts, motion boundaries, HUD and disocclusions. |
| Image reconstruction | Degrade known 1080p references to real lower-resolution signals and separately to stretched 1080p. Compare bilinear, FSR 1 where applicable, existing Restore and the candidate. Include native sharp controls. |
| Capture and pacing | Replay 59.94 and 60 Hz, irregular holds, mixed-rate HUD, noisy repeats, timestamp jumps, missed captures, reconnects and 30/60 transitions. Include still scenes and long pans. |
| Live sessions | Repeat the same routes with everything off, Restore only, Smooth only, both together and the candidate. Log game build, card, format, GPU, driver, Windows version, display, settings and commit. |
| Compatibility | Exercise slower GPUs, unavailable NVIDIA features, shader failure, resolution changes, recording, screenshots, minimize/restore, sound sync and one-hour sessions. |

Follow the [MSU interpolation benchmark](https://videoprocessing.ai/benchmarks/video-frame-interpolation.html)
in combining objective and subjective evaluation. Report per-game PSNR and SSIM for fidelity,
LPIPS for perceptual distance, motion-compensated temporal error for flicker, and separate
boundary and HUD errors. Review randomized A/B clips at normal speed. Keep results for the
worst scenes visible alongside medians.

**Count useful interpolation.** Pre-label eligible slots using the reference timeline after
warm-up, excluding cuts and truly static intervals. Count a slot as useful only if a timely
intermediate improves moving-region absolute error over the better of the two unwarped real
frames. Misses, repeats and whole-frame copies stay in the denominator. Report trusted
moving-area coverage separately. On live footage without a reference, label coverage as an
estimate. Never infer useful fps from shader dispatches.

Correlate capture IDs, source and arrival times, decisions, GPU timings and present IDs with
[PresentMon display data](https://github.com/GameTechDev/PresentMon/blob/main/README-ConsoleApplication.md).
Report unknown display times explicitly. Use external high-speed video for any end-to-end
controller-to-screen claim. The app's existing arrival-to-present timing covers only part of it.

## Development milestones

Work in dependency order. Each **Done when** line specifies the evidence needed to close
the phase. A failed experiment can close a research task if the decision and evidence are
recorded. It cannot qualify a feature for release.

### Phase 0 · Research and architecture audit

**Research complete, hardware validation pending.** No dependencies.
Start with [the hardware record](README.md#tested-on) and [Labs](SETTINGS.md#labs).

- [x] Trace capture, upload, restoration, motion, scheduling, presentation and recording.
- [x] Identify the information available over HDMI and review the research above.
- [ ] Confirm actual card formats, refresh rates, driver and GPU capabilities. Collect logs
  and short, reproducible routes for both regression cases.
- [ ] Save about ten screenshots per game from varied scenes in NV12 or YUY2. Cover both
  regression games and one game reported to run at native 1080p. Final Fantasy Resonance is done.

**Done when** both games are documented with observed symptoms, active settings and
baseline build ID. Keep suspected causes separate from verified ones.

### Phase 1 · Diagnostics, replay and stretch analysis

**In progress.** The analyzer in [pull request 11](https://github.com/Jccqt/lagless-lumo/pull/11) needs only the Phase 0 screenshots. The rest depends
on Phase 0. Start in [stretch detection](src/frame_gen_logic.cpp), [capture](src/video_capture.h),
[render loop](src/app.cpp), [composition](src/shaders/frame_gen.hlsl) and [self-test](src/self_test.cpp).

- [ ] Build an offline analyzer that reports the likely source height, filter and confidence
  for a screenshot, and writes the recovered image and HUD map. Test it on known stretches.
- [ ] Run it on both regression games and a native 1080p game. Record the verdict per game,
  including the ones where recovery fails. Final Fantasy Resonance: [two bilinear stretches,
  menus at 1080p](#first-real-captures-final-fantasy-resonance). Digimon Story Time Stranger:
  [fixed 720p, not a plain filter](#first-real-captures-digimon-story-time-stranger). A native 1080p game is still open.
- [ ] Teach the analyzer to find two stretches in a row and to ignore areas drawn at 1080p.
  Check it against the Final Fantasy Resonance sizes and a native 1080p game. The search is built and
  [matches the Final Fantasy Resonance sizes](#first-real-captures-final-fantasy-resonance). The native
  1080p game is still open.
- [ ] Add timestamped replay and diagnostic output before and after enhancement. Retain the
  existing original recording path. Read GPU counters asynchronously.
- [ ] Track unique frames, cadence lock, requests, whole-frame copies, local fallback area,
  skipped presents, display intervals, real-frame hold time and per-stage cost.
- [ ] Reproduce the [scheduling experiment](#scheduling-experiment) on the baseline. Compare
  both games with the four existing combinations of Smooth and Restore.

**Done when** every tested game has a recorded analyzer verdict, replay reproduces all five
request counts, a forced full copy scores zero useful interpolation, and both games have traces
that distinguish the source from Lumo.

### Phase 2 · Adaptive frame pacing and cadence detection

**In progress** in [pull request 12](https://github.com/Jccqt/lagless-lumo/pull/12). Work in [capture](src/video_capture.cpp),
[pacer](src/frame_gen_logic.cpp), [render loop](src/app.cpp) and [logic tests](tests/frame_gen_logic_test.cpp).

- [ ] Carry source timestamps through capture. Track tile changes, noise and independently
  animated overlays. Estimate world cadence over a rolling window, excluding HUD pixels.
- [ ] Replay the [recorded Digimon rhythm](#pacing-in-a-real-recording) as a test. Beat 50% of new
  pictures with a useful in-between frame, without holding real frames longer.
- [ ] Schedule by target time, expire late work and reset on discontinuities. Pass the
  interpolation fraction to the renderer. Until arbitrary times are supported, bypass
  unsupported positions and record why.

**Done when** timing tests cover both input rates, stalls, mixed HUD and 30/60 transitions,
with no unbounded queue, no synthetic frames across cuts and no holds on steady native 60 fps.

### Phase 3 · Exact recovery and 1080p reconstruction

**In progress.** Depends on the Phase 1 analyzer verdicts. Can proceed independently of Phase 2.
Work in [renderer](src/renderer.cpp), [Unstretch](src/unstretch.cpp), [Restore](src/restorer.cpp) and
[upscaler](src/upscaler.cpp). [Results so far](#first-real-captures-final-fantasy-resonance).

- [ ] Follow the drawn size as it changes during play, and hold the last good size when unsure.
  Built. In the first live play it followed every change but ran one step behind while moving. The faster
  version still needs live play.
- [ ] Limit the grain that recovery adds in smooth areas. Built: areas without clear detail are left almost
  as captured. Moving pictures are still open.
- [ ] Run the inverse filter as two short shader passes when the analyzer model fits. Keep
  the original pixels where the HUD map says the model does not apply. Built as Unstretch,
  1.15 ms on the reference GPU.
- [ ] Enlarge the recovered image to 1080p. Compare FSR 1, a plain filter and a small network
  that takes the clean low-resolution image. Keep the existing Restore for everything else.
  The network is an experiment in [tools/detail](tools/detail/README.md) and not in the app. Each size is
  trained on one game and tested on the other.
- [ ] Separate original analysis textures from enhanced outputs. Test sudden scale changes,
  crisp controls and sharp text on soft backgrounds, and the resolution ceiling on resizes.

**Done when** both genuine 720p and stretched 1080p groups improve median LPIPS over existing
Restore and their other baselines, native protected controls remain unchanged, the added cost
is under 2 ms on the reference GPU and no enhancement target exceeds 1920 × 1080.

**Split by game so far.** Final Fantasy Resonance fits exact recovery. Digimon Story Time Stranger needs
the learned path, trained on 720p input with edge-aware enlargement and sharpening.

**If recovery fails** on most tested games, record it, skip the first task and spend this phase
improving the learned Restore with the same comparisons.

### Phase 4 · Improved optical flow and hardware acceleration

**Planned.** Depends on Phase 2. Work in [frame generation](src/frame_gen.cpp),
[motion shaders](src/shaders/motion.hlsl) and [build configuration](CMakeLists.txt).

- [ ] Define one interface returning forward and backward vectors, validity and confidence.
  Compare raw-input shader flow, camera compensation and selective boundary refinement.
- [ ] Prototype the optional NVIDIA backend. Compare quality, latency and memory on identical
  clips. Disable it cleanly when initialization, execution or capability checks fail.

**Done when** known translations, crossing objects and camera pans have measured error and cost,
and a forced backend failure returns to working D3D11 shaders. Retain the portable backend
as default unless hardware wins within budget on the tested configuration.

### Phase 5 · Occlusion-aware frame generation

**Planned.** Depends on Phase 4. Build beside the current Smooth mode, which stays available.
Work in [frame generation](src/frame_gen.h), [composition](src/shaders/frame_gen.hlsl) and
[GPU tests](src/self_test.cpp).

- [ ] Implement target-time projection, visibility weighting and local rejection. Test
  $t=0.25$, $0.5$ and $0.75$ against known motion and exercise zero-weight regions.
- [ ] Add [curved motion](#follow-curved-motion) from one older real frame. Compare it with
  straight-line motion on turns and camera acceleration.
- [ ] Replace the blanket 20% cutoff with measured local fallback and explicit cut handling.
  Test thin objects, revealed backgrounds, transparency, menus and fast turns.

**Done when** held-out boundary error improves over current Smooth, protected HUD pixels
remain exact and Digimon battle comparisons show no new severe distortions.

### Phase 6 · Specialized lightweight AI models

**Planned.** Depends on Phases 3 and 5. Work in [training](tools/restore/train.py),
[export](tools/restore/export_hlsl.py) and [GPU reference tests](src/self_test.cpp).

- [ ] Version the paired data recipe and splits. Train and compare restoration only,
  visibility only, both models and neither model.
- [ ] Export candidates, compare CPU and GPU output, and measure combined cost on the
  reference GPU. Keep training dependencies out of the viewer.
- [ ] After the general models pass, test optional weights tuned to one game. Report the gain
  over the general model on scenes that were not used for tuning.

**Done when** each model has a reproducible report and an adoption or rejection decision.
Require CPU/GPU agreement within one 8-bit level per channel on test patches and improvement
on held-out clips within budget before enabling a model.

### Phase 7 · Temporal super-resolution

**Planned, may be rejected.** Depends on Phases 3 and 4. Work in [renderer](src/renderer.h),
[Restore](src/restorer.cpp) and [motion](src/shaders/motion.hlsl).

- [ ] Measure motion error on real clips first. Stop here if it is too large for the
  [multi-frame gain](#what-the-simulation-shows) to survive.
- [ ] Share motion between reconstruction and interpolation. Test zero, one and two prior
  real frames. Bound reuse by confidence, visibility and local color range.
- [ ] Exercise cuts, scene changes, repeated stills, reconnects and moving foliage. Ensure
  reconstruction also works with frame generation disabled.

**Done when** temporal error improves over Phase 3 on held-out pans without worsening median
LPIPS, stale images after resets or increasing error during a long static replay. A recorded
rejection also closes this phase.

### Phase 8 · Automatic game-aware enhancement

**Planned.** Depends on the decisions in Phases 6 and 7. Work in [options](src/options.h),
[settings](src/settings.cpp), [panel](src/app.cpp) and [settings guide](SETTINGS.md).

- [ ] Offer `Enhancement=off|auto|custom`, `GraphicsStyle=auto|3d|pixel-art` and
  `FrameGeneration=off|adaptive` with matching CLI flags and Labs controls. Default new
  installs to Off. Map existing enabled Labs settings to Custom without changing their values.
- [ ] In Auto, distinguish stable pixel grids, 3D detail and UI using local edges, color and
  motion history. Smooth scrolling backgrounds while preserving deliberate sprite steps.
  Show active processing, estimated coverage, extra delay and fallback reasons.

**Done when** settings survive restart, older profiles retain their behavior, overrides work
on both priority games and turning enhancement off immediately clears held frames and history.

### Phase 9 · Performance optimization and compatibility

**Planned.** Depends on Phase 8. Work in [renderer](src/renderer.cpp),
[frame generation](src/frame_gen.cpp) and [app](src/app.cpp).

- [ ] Reuse textures, eliminate redundant passes on repeats and stress adaptive quality
  changes under GPU contention. Measure the disabled path against the baseline.
- [ ] Run the [test matrix](#testing-and-evidence) on the reference PC and a slower GPU.
  Publish per-game outcomes including bypasses, known issues and worst cases.

**Done when** the reference PC meets the [budgets](#performance-budgets), slower hardware
degrades safely, both games have before/after evidence and the one-hour runs show no drift.

### Phase 10 · Release validation and stabilization

**Planned.** Depends on Phase 9. Work in [CI](.github/workflows/build.yml),
[README](README.md) and [settings guide](SETTINGS.md).

- [ ] Rebuild from a clean checkout, repeat the release suite and review randomized A/B clips.
- [ ] Document hardware requirements, latency, remaining artifacts, known exclusions and how
  to return to the original viewer. Keep failing features experimental or disabled.

**Done when** the [release criteria](#release-criteria) have linked evidence for the candidate
build and player-facing documentation describes only verified behavior.

## Release criteria

These are proposed acceptance thresholds. Record the baseline and candidate against the
same clips, settings and hardware. Averages alone cannot clear a failed priority case.

- [ ] At least 95% of eligible intermediate slots on preselected steady 30 fps motion clips
  pass the useful-interpolation test. Report irregular clips separately.
- [ ] Zero interpolations across labeled cuts and zero generated frames during steady
  native 60 fps tests. Protected opaque HUD pixels match the reference exactly.
- [ ] For each held-out game with reference frames, subtract baseline median LPIPS from
  candidate median LPIPS. The median of those differences must be negative. Neither
  priority case regresses on boundary error, protected text or blind review.
- [ ] Meet the GPU percentiles and memory ceiling. On steady input, median intentional hold
  is within 1 ms of one capture interval during interpolation. No growing queue or A/V drift.
- [ ] With enhancements disabled, repeat three matched runs. The median of the runs'
  95th-percentile arrival-to-present times increases by at most 0.2 ms over baseline,
  with no increase in missed presentations on deterministic replay.
- [ ] Complete the 20-game matrix and one-hour stability tests. No accumulating artifacts,
  sustained memory growth after warm-up, broken recordings or failed signal recovery.
- [ ] Pass the Windows Release build, `ctest --test-dir build -C Release --output-on-failure`
  and `build\Release\LaglessLumo.exe --self-test`. WARP checks correctness. Use real GPUs
  for performance acceptance.

## Keeping the roadmap current

Update the relevant checklist in the same pull request as the work. Record the build,
hardware, clip identifiers, comparison, measured result and remaining issue. Link a report
or PR before checking a performance or quality item. Keep failed approaches and the reason
for reverting them. If a target changes, preserve the original and explain the evidence.

| Phase | Evidence or decision | Next action |
| --- | --- | --- |
| 0 | Source review at `02aacfc` and [synthetic timing predictions](#scheduling-experiment). The capture card and `nvofapi64.dll` are present on the reference PC. No instrumented gameplay results yet. | Collect screenshots and baseline traces for both games. Run an optical flow capability check. |
| 1 | [Synthetic recovery results](#what-the-simulation-shows) from a one-off script that is not in the repository. The analyzer in [pull request 11](https://github.com/Jccqt/lagless-lumo/pull/11) reproduces the size search, recovery and HUD results on synthetic images. The multi-frame rows are not reproduced. [Real Final Fantasy Resonance captures](#first-real-captures-final-fantasy-resonance) show two bilinear stretches, which the analyzer now finds. [Digimon Story Time Stranger](#first-real-captures-digimon-story-time-stranger) is 720p but does not fit a plain filter. | Add a "size known, filter not plain" verdict. Find what still differs in the width. Test a native 1080p game. |
| 2 | [Real recording](#pacing-in-a-real-recording): pictures often stay for three captures, and a simulated replay gets an in-between frame for half of them. In simulation, the even timing option in [pull request 12](https://github.com/Jccqt/lagless-lumo/pull/12) raises that to 90%. A [live run](#pacing-in-a-real-recording) reached 92%, against 64% for today's timing in a similar run, with the same wait and GPU time. | Record the player's view. Confirm live that Smooth mode starts without its 13-second hold, fixed in [pull request 13](https://github.com/Jccqt/lagless-lumo/pull/13). Try filling three-capture holds as a separate option. |
| 5 | [First training run](tools/smooth/README.md#results-so-far) of a mixing model for Smooth mode, simulated: a little better than the fluid look, and not built into the app. It exposed specks on moving text and edges, fixed in [pull request 20](https://github.com/Jccqt/lagless-lumo/pull/20). With the app's shaders on eight simulated pairs, specks fell from 2,964 to 601 per million pixels. A second bug put a character's front edge in its new place, sometimes showing the character twice, when the camera stood still. A fix waits in [pull request 21](https://github.com/Jccqt/lagless-lumo/pull/21): on [eight unseen simulated scenes](tools/smooth/README.md#results-so-far), wrong front edges fell from 49.7% to 36.3% in the clean look and 27.3% in the fluid look. | The [second model](tools/smooth/README.md#results-so-far), simulated, beats the fluid look by 1.7 to 2.4 dB with fewer specks, and runs as shaders on WARP. It gets blocky around large things that move fast. A [third run](tools/smooth/README.md#results-so-far) with more scenes like that did not help. A fourth, which also offers the model the motion from the other side of an edge, is the best so far but narrowly missed its bar: 0.22 dB of the 0.3 dB asked for on large, fast things. It runs as shaders on WARP. A long fifth run, with a clue about which real picture is right beside a mover, missed the same bar and is no better than the fourth, so longer training is not the answer. The [cause](tools/smooth/README.md#results-so-far), simulated: beside moving edges the right picture was often not on offer, or lost to a soft blend. A rule without a network now makes a better one, from the nearest motion that can be trusted. In short trainings it gained about 0.9 dB on large, fast things. A [sixth run](tools/smooth/README.md#results-so-far) with that picture beats the fourth in every kind of simulated scene, by 0.31 dB on large, fast things, but missed its bar: it draws 9% more false edges than the fluid look there, and blocky pieces still show. | Look at both fixes in a real game and measure their GPU time, then merge the second. A [seventh run](tools/smooth/README.md#results-so-far) learned from recorded PC gameplay too, and missed its bar: on four games it never saw it scores the same as the fourth, about 0.6 dB over the fluid look, and it is a little worse on film and still text. So the pictures to learn from are not what holds it back. An [eighth run](tools/smooth/README.md#results-so-far) with two other costs missed it as well and scores the same, so training is not what holds the models back. In made-up scenes with known motion, simulated, a perfect motion search would give the same models 0.4 to 0.9 dB more, nearly all of it where today's motion is not trusted. Improve the search there first, and train again only if that gains. Test the winner on a real 60 fps Switch capture with [`recording.ps1`](tools/smooth/README.md#judge-a-real-game). Time the models on the GTX 1660 Ti with [`time.ps1`](tools/smooth/time.ps1). |
| Order | Exact recovery moved ahead of motion work and temporal super-resolution moved after the learned models. The simulation favors the first and shows the second depends on accurate motion. | One of two real games fits exact recovery. The recording shows that pacing helps whichever upscaler is used. |
