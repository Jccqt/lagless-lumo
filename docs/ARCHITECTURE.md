# How Lagless Lumo works

This page follows one video frame and one slice of sound from the capture card to your screen and
speakers. Read it before you change anything in the capture, render or audio path. The whole app is
about 2,000 lines of C++ in `src/`, so you can also read it top to bottom in an evening.

## The short version

```
                 capture thread                         main (UI) thread
              +-------------------+   newest frame   +------------------------+
 card --USB-->| ReadSample loop   |----------------->| wait: swap chain ready |
              | video_capture.cpp |   (one slot)     | wait: new frame        |
              +-------------------+                  | upload, convert, draw  |
                                                     | Present                |
                                                     | app.cpp, renderer.cpp  |
                                                     +------------------------+

                 audio thread ("Pro Audio" priority)
              +--------------------------------------------+
 card audio ->| WASAPI capture -> at most ~40 ms -> output | -> default speakers
              | audio_passthrough.cpp                      |
              +--------------------------------------------+
```

Three threads, and only one place where they share video data: a single "latest frame" slot.

## Stop 1: picking the device and format

*Files: `device_info.cpp`, `video_capture.cpp`*

- `EnumerateVideoDevices` asks Media Foundation for every video capture device.
  `ChooseVideoDevice` takes the one you named with `--device`, or else scores each name with
  `CaptureCardScore` (words like "capture", "hdmi" or a known card name raise the score, words like
  "webcam" or "virtual" lower it).
- The card's audio input is found by `ChooseAudioDevice`. It first looks for an input on the same
  USB device (Windows calls this the container id), then for an input whose name contains the
  video device's name.
- `VideoCapture::ConfigureFormat` gives every format the card offers a cost: a wrong size costs the
  most, then a wrong frame rate, then the pixel format. NV12 and YUY2 are cheapest because they need
  no decoding. MJPEG is only chosen when nothing uncompressed matches.

## Stop 2: the capture thread

*File: `video_capture.cpp`, `VideoCapture::Run`*

- The thread runs at high priority and calls the Media Foundation source reader's `ReadSample` in a
  blocking loop. Only the video stream is selected; sound takes its own path (stop 4).
- The moment a frame arrives, the thread stamps it with the current time (`arrivalQpc`), puts it in
  the single `latest_` slot and signals `frameEvent_`.
- If the slot still holds a frame nobody has taken, that older frame is thrown away and
  `framesReplaced_` goes up. This is the heart of the design: **frames never wait in a line**. A
  queue would make every frame a little later; dropping a stale frame costs nothing you could see.
- If the card is unplugged, the thread closes the reader and tries to open it again once a second.

## Stop 3: the main loop and the GPU

*Files: `app.cpp` (`App::MainLoop`, `App::OnNewFrame`), `renderer.cpp`*

The main loop waits in two steps, in this order:

1. **Wait until the swap chain can take a frame** (`FrameLatencyWaitable`). The swap chain is
   created with a maximum frame latency of 1, so this wait guarantees there is never more than one
   finished frame waiting for the monitor.
2. **Wait for a new captured frame** (`FrameEvent`), then draw it at once.

Waiting for the swap chain *first* is what keeps the delay low. If the app drew first and then
waited, the frame would sit finished in memory while the newer one was still on its way. Window
messages are handled during both waits, so the window never freezes.

Drawing a frame (`Renderer::UploadFrame`, `ConvertToRgb`, `Present`):

- The frame's bytes are copied once into dynamic textures (two planes for NV12, one for YUY2).
  `CopyRows` handles cards whose rows are padded wider than the picture.
- A pixel shader converts YUV to RGB with BT.709 coefficients, at the frame's own size. The color
  range (limited or full) is a shader constant, which is why the R key can change it instantly.
- A second, simple pass scales the RGB picture into the window with linear filtering and black
  bars to keep its shape.
- `Present` uses a flip-model swap chain (`DXGI_SWAP_EFFECT_FLIP_DISCARD`, two buffers). With vsync
  off it passes `DXGI_PRESENT_ALLOW_TEARING` when the system supports it, so a frame can appear in
  the middle of a monitor refresh instead of waiting for the next one.

After `Present` returns, the app measures **in-app delay**: now minus `arrivalQpc`. That number is
what the title bar shows. It covers stops 2 and 3 only, not the card, USB, the GPU's scan-out or the
monitor.

## Stop 4: sound

*File: `audio_passthrough.cpp`*

- A separate thread registers with Windows as "Pro Audio", opens the card's audio input with WASAPI
  in event mode, and opens the default output device.
- Each captured packet is written straight to the output. Windows converts the sample rate or
  channel count if the speakers differ (`AUTOCONVERTPCM`).
- The card and the speakers each have their own clock, and they never run at exactly the same speed.
  If more than `kMaxQueuedMs` (40 ms) of sound is already waiting in the output, the next packet is
  skipped instead of queued. This keeps the sound from slowly drifting behind the picture, at the
  cost of a tiny click now and then.
- If the device disappears or the default speakers change, the session ends and starts again a
  second later.

## Supporting pieces

| File | What it does |
| --- | --- |
| `main.cpp` | Sets DPI awareness, starts logging, COM and Media Foundation, then runs `--list` or the app |
| `options.cpp` | Parses the command line and holds the `--help` text |
| `log.cpp` | Writes `lagless-lumo.log` next to the exe, and prints to the terminal when there is one |

## Rules that keep it fast

If you change anything above, these are the things a reviewer will check:

- **No new queues in the frame path.** One slot, newest wins.
- **No extra copies of a frame on the CPU.** One upload to the GPU, then everything stays there.
- **No waiting on the main thread** except the two waits described in stop 3.
- **Audio may drop, but never build up.** Keep the cap on queued sound.
- **Measure before and after.** See "Measuring delay" in [CONTRIBUTING.md](../CONTRIBUTING.md).
