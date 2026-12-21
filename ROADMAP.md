# Lagless Lumo · 1080p60 enhancement roadmap

**Goal.** Bring the clarity and motion of Switch 1 games closer to their Switch 2 editions on a
PC display. The PC does all extra work. Keep the original low-delay viewer available with one
switch. Cap enhancement at **1920 × 1080 and 60 frames per second**.

**Status.** Research and source review are complete for baseline `02aacfc`. Hardware validation
is pending. [Start with Phase 0](#development-milestones) and collect a baseline before changing
the renderer. [Labs](SETTINGS.md#labs) describes the features available today.

[Audit](#current-implementation) · [Design](#proposed-pipeline) · [Math](#reconstruction-and-motion) ·
[Budgets](#performance-budgets) · [Testing](#testing-and-evidence) ·
[Milestones](#development-milestones) · [Release](#release-criteria)

## What success looks like

A slow camera pan should reveal more stable detail. A moving character should keep a clean
outline as it passes a fence. Dialogue should stay legible. If the game cuts to a menu, show
the real menu immediately. When the PC falls behind, drop optional work first.

HDMI carries the finished picture. Lumo can align observations across time and estimate
intermediate images. It cannot increase game simulation speed, reduce loading times, guarantee
the correct contents of hidden surfaces or give a 30 fps game native 60 fps input response.
For example, [AMD's FSR 3 integration](https://gpuopen.com/fidelityfx-super-resolution-3/)
uses engine motion vectors, depth and UI handling that the capture card cannot supply.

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
  Test camera scrolling, small sprites, dialogue, animated UI and spell effects. Check for
  missed cadence, whole-frame copies and deliberate stepped animation separately.

## Proposed pipeline

```mermaid
flowchart TD
  A[Switch HDMI] --> B[Latest capture and timestamps]
  B --> C[Raw luma and color]
  B --> D[Original recording and screenshots]
  C --> E[Cadence, cuts and UI masks]
  C --> F[Blur and scale estimates]
  C --> G[Bidirectional motion]
  E --> G
  G --> H[Confidence and visibility]
  F --> I[Reconstruct real frames up to 1080p]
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

### Estimate what degraded the picture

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
suggests a Direct3D 11 hardware path with 4 × 4 vectors and no hardware cost map on Turing.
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
Compare visibility weighting from [Super SloMo](https://arxiv.org/abs/1712.00080)
with collision handling from [Softmax Splatting](https://arxiv.org/abs/2003.05534).
Use [RIFE](https://arxiv.org/abs/2011.06294) as an offline comparison for arbitrary target times.

## AI experiments

Train two independent small networks. One predicts bounded detail corrections and strength.
The other refines confidence and visibility near motion boundaries. Begin with eight feature
channels and reduced-resolution convolutions. Evaluate each network in isolation.

1. Build paired sequences from owned or licensed high-quality gameplay and synthetic scenes.
   Simulate blur, different sampling kernels and phases, dynamic scaling, chroma subsampling,
   capture noise, compression, overlays and repeat patterns. Include clean identity examples.
2. Split by game before sampling patches. Keep the two priority games in regression testing
   and keep separate unseen games for final evaluation. Record data provenance, split, seed,
   model version and degradation settings. Keep private game footage outside Git.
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

**Done when** both games are documented with observed symptoms, active settings and
baseline build ID. Keep suspected causes separate from verified ones.

### Phase 1 · Diagnostics and reproducible benchmarking

**Planned.** Depends on Phase 0. Start in [capture](src/video_capture.h),
[render loop](src/app.cpp), [composition](src/shaders/frame_gen.hlsl) and [self-test](src/self_test.cpp).

- [ ] Add timestamped replay and diagnostic output before and after enhancement. Retain the
  existing original recording path. Read GPU counters asynchronously.
- [ ] Track unique frames, cadence lock, requests, whole-frame copies, local fallback area,
  skipped presents, display intervals, real-frame hold time and per-stage cost.
- [ ] Reproduce the [scheduling experiment](#scheduling-experiment) on the baseline. Compare
  both games with the four existing combinations of Smooth and Restore.

**Done when** replay reproduces all five request counts, a forced full copy scores zero
useful interpolation, and both games have traces that distinguish the source from Lumo.

### Phase 2 · Adaptive frame pacing and cadence detection

**Planned.** Depends on Phase 1. Work in [capture](src/video_capture.cpp),
[pacer](src/frame_gen_logic.cpp), [render loop](src/app.cpp) and [logic tests](tests/frame_gen_logic_test.cpp).

- [ ] Carry source timestamps through capture. Track tile changes, noise and independently
  animated overlays. Estimate world cadence over a rolling window.
- [ ] Schedule by target time, expire late work and reset on discontinuities. Pass the
  interpolation fraction to the renderer. Until arbitrary times are supported, bypass
  unsupported positions and record why.

**Done when** timing tests cover both input rates, stalls, mixed HUD and 30/60 transitions,
with no unbounded queue, no synthetic frames across cuts and no holds on steady native 60 fps.

### Phase 3 · Improved optical flow and hardware acceleration

**Planned.** Depends on Phase 2. Work in [frame generation](src/frame_gen.cpp),
[motion shaders](src/shaders/motion.hlsl) and [build configuration](CMakeLists.txt).

- [ ] Define one interface returning forward and backward vectors, validity and confidence.
  Compare raw-input shader flow, camera compensation and selective boundary refinement.
- [ ] Prototype the optional NVIDIA backend. Compare quality, latency and memory on identical
  clips. Disable it cleanly when initialization, execution or capability checks fail.

**Done when** known translations, crossing objects and camera pans have measured error and cost,
and a forced backend failure returns to working D3D11 shaders. Retain the portable backend
as default unless hardware wins within budget on the tested configuration.

### Phase 4 · Occlusion-aware frame generation

**Planned.** Depends on Phase 3. Work in [frame generation](src/frame_gen.h),
[composition](src/shaders/frame_gen.hlsl) and [GPU tests](src/self_test.cpp).

- [ ] Implement target-time projection, visibility weighting and local rejection. Test
  $t=0.25$, $0.5$ and $0.75$ against known motion and exercise zero-weight regions.
- [ ] Replace the blanket 20% cutoff with measured local fallback and explicit cut handling.
  Test thin objects, revealed backgrounds, transparency, menus and fast turns.

**Done when** held-out boundary error improves over current Smooth, protected HUD pixels
remain exact and Digimon battle comparisons show no new severe distortions.

### Phase 5 · Adaptive 1080p image reconstruction

**Planned.** Depends on Phase 1. Can proceed independently of Phases 2–4.
Work in [renderer](src/renderer.cpp), [Restore](src/restorer.cpp) and [upscaler](src/upscaler.cpp).

- [ ] Separate original analysis textures from enhanced outputs. Choose enlargement,
  same-size restoration or bypass according to measured degradation and viewport.
- [ ] Compare all simulated scales, sudden changes, crisp controls and sharp text on soft
  backgrounds. Verify the resolution ceiling across window resizes.

**Done when** both genuine 720p and stretched 1080p groups improve median LPIPS over their
respective baselines, native protected controls remain unchanged and no enhancement target
exceeds 1920 × 1080.

### Phase 6 · Temporal super-resolution

**Planned.** Depends on Phases 3 and 5. Work in [renderer](src/renderer.h),
[Restore](src/restorer.cpp) and [motion](src/shaders/motion.hlsl).

- [ ] Share motion between reconstruction and interpolation. Test zero, one and two prior
  real frames. Bound reuse by confidence, visibility and local color range.
- [ ] Exercise cuts, scene changes, repeated stills, reconnects and moving foliage. Ensure
  reconstruction also works with frame generation disabled.

**Done when** temporal error improves over Phase 5 on held-out pans without worsening median
LPIPS, stale images after resets or increasing error during a long static replay.

### Phase 7 · Specialized lightweight AI models

**Planned.** Depends on Phases 4 and 6. Work in [training](tools/restore/train.py),
[export](tools/restore/export_hlsl.py) and [GPU reference tests](src/self_test.cpp).

- [ ] Version the paired data recipe and splits. Train and compare restoration only,
  visibility only, both models and neither model.
- [ ] Export candidates, compare CPU and GPU output, and measure combined cost on the
  reference GPU. Keep training dependencies out of the viewer.

**Done when** each model has a reproducible report and an adoption or rejection decision.
Require CPU/GPU agreement within one 8-bit level per channel on test patches and improvement
on held-out clips within budget before enabling a model.

### Phase 8 · Automatic game-aware enhancement

**Planned.** Depends on Phase 7's decisions. Work in [options](src/options.h),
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
| 0 | Source review at `02aacfc` and [synthetic timing predictions](#scheduling-experiment). No instrumented gameplay results yet. | Collect baseline traces for both games and verify hardware optical flow support. |
