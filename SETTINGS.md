# Lagless Lumo settings

This page explains every setting: what it does, when to change it, and how it affects delay.

**Short version:** the defaults are already the fastest choice. Most people never need to change
anything.

## Your settings are remembered

Every change you make, in the panel, on the bar or with a key, is saved the moment you make it.
The next time you open Lagless Lumo, it starts the way you left it: the same device, format, sound,
mute, vsync, color range and stats, and the window at the same size and place. There's nothing to
set up twice.

- **Where they're saved:** `lagless-lumo.ini`, in the same folder as `LaglessLumo.exe`. Move the
  folder and your settings move with it.
- **Safe to lose power:** each save writes a new copy first and then swaps it in, so the file is
  never left half written.
- **A broken or missing file is fine:** anything Lagless Lumo can't read goes back to its default.
- **Command-line options don't overwrite them.** They apply to that one run only.
- **To start fresh:** click **Reset all settings** at the bottom of the panel, or delete the file
  while the app is closed.

## Where to change settings

There are four ways. They all change the same settings.

| Way | How | Saved for next time? |
| --- | --- | --- |
| **Settings panel** | Press **Tab**, or click the gear on the bar at the bottom of the window | Yes |
| **Keys** | A single key, like **V** for vsync (listed with each setting below) | Yes |
| **Settings file** | Edit `lagless-lumo.ini`, which sits next to `LaglessLumo.exe` | Yes |
| **Command-line options** | For example `LaglessLumo.exe --vsync` | No, only for that run |

- **The bar** shows when you move the mouse over the window and hides by itself after a few seconds.
  It has three buttons: settings (gear), fullscreen and mute.
- **The panel** opens on the right side of the window. Click a row to change it. Press **Tab** or
  **Esc**, or click outside it, to close it.
- **The settings file** is made the first time you change something. Edit it only while the app is
  closed. Delete it, or click **Reset all settings** in the panel, to go back to the defaults.
- **Command-line options** win over the settings file for one run. Run `LaglessLumo.exe --help` to
  see them all.

## Quick reference

| Setting | Default | Key | In the settings file | Command line |
| --- | --- | --- | --- | --- |
| [Video device](#video-device) | Automatic | | `Device` | `--device` |
| [Format](#format) | Automatic (1080p60, uncompressed) | | `Resolution`, `Fps`, `Format` | `--resolution`, `--fps`, `--format` |
| [Play sound](#play-sound) | On | | `Sound` | `--no-audio` |
| [Mute](#mute) | Off | M | `Muted` | |
| [Sound input](#sound-input) | Automatic | | `SoundInput` | `--audio` |
| [Fullscreen](#fullscreen) | Off | F11 | (not saved) | |
| [Start in fullscreen](#start-in-fullscreen) | Off | | `StartFullscreen` | `--fullscreen` |
| [Vsync](#vsync) | Off | V | `Vsync` | `--vsync` |
| [Full color range](#full-color-range) | Off (limited) | R | `FullRange` | `--full-range` |
| [Stats in the title bar](#stats-in-the-title-bar) | On | I | `ShowStats` | |

In the settings file, `1` means on and `0` means off.

---

## Video

### Video device

**What it does:** picks which capture card to show.

- **Default:** automatic. Lagless Lumo picks the device whose name looks most like a capture card
  (words like "capture" or "HDMI").
- **Change it when:** you have more than one camera or capture card and the wrong one shows.
- **Effect on delay:** none.
- **Panel:** Video > Device, then pick one from the list.
- **Settings file:** `Device=` part of the device's name, for example `Device=USB3 Video`.
- **Command line:** `--device 1` (a number from `--list`) or `--device "USB3"` (part of the name).

If the saved device isn't plugged in, Lagless Lumo picks one automatically and notes it in the log.

### Format

**What it does:** picks the picture size, frame rate and the kind of data the card sends.

- **Default:** automatic, which asks for 1920x1080 at 60 frames per second and picks the fastest
  data type the card offers at that size.
- **Change it when:** your card or console sends something else, such as 720p, or you are testing
  with a webcam.
- **Effect on delay:** big. This is the setting that matters most.
- **Panel:** Video > Format. **Automatic** is at the top, then every format the card offers.
- **Settings file:** `Resolution=1920x1080`, `Fps=60`, `Format=auto`.
- **Command line:** `--resolution 1920x1080` (or `1080p`, `720p`, `4k`), `--fps 60`,
  `--format auto`.

The data types:

| Type | What it is | Delay |
| --- | --- | --- |
| **NV12** | Uncompressed. Goes straight to the graphics card | Lowest |
| **YUY2** | Uncompressed. Goes straight to the graphics card | Lowest (a little more data over USB) |
| **MJPG** | Compressed. Windows unpacks every frame first | Higher |
| **RGB24** and others | Windows converts every frame first | Higher |

**Automatic** picks NV12 first, then YUY2, then MJPG, then anything else.

Cards usually send MJPG only at sizes that are too big for USB without compression, like 4K. A
Nintendo Switch sends at most 1080p60, which most cards pass uncompressed, so **Automatic** is the
right choice for it.

---

## Sound

### Play sound

**What it does:** turns the card's sound on or off.

- **Default:** on.
- **Change it when:** you listen to the console another way, for example with headphones plugged
  into the console or a monitor.
- **Effect on delay:** none on the picture. Sound has its own small delay, kept in sync with the
  picture.
- **Panel:** Sound > Play sound.
- **Settings file:** `Sound=1` or `Sound=0`.
- **Command line:** `--no-audio` turns it off for one run.

### Mute

**What it does:** silences the sound without stopping it, so it comes back at once when you unmute.

- **Default:** off. It's remembered, so if you quit while muted, the next start is muted too.
- **Change it when:** you need quiet for a moment.
- **Effect on delay:** none.
- **Panel:** Sound > Mute. **Key:** M. **Bar:** the speaker button.
- **Settings file:** `Muted=1` or `Muted=0`.

### Sound input

**What it does:** picks which sound input to play.

- **Default:** automatic. Lagless Lumo finds the input that belongs to the capture card.
- **Change it when:** there is no sound, or the sound comes from the wrong place (like your
  microphone).
- **Effect on delay:** none.
- **Panel:** Sound > Sound input, then pick one from the list.
- **Settings file:** `SoundInput=` part of the input's name. Leave it empty for automatic.
- **Command line:** `--audio "part of the name"`. `--list` shows every input.

The sound always plays on the Windows default output (your speakers or headphones). To change that,
use the Windows sound settings.

---

## Display

### Fullscreen

**What it does:** fills the whole screen with the picture.

- **Default:** off (a window).
- **Change it when:** you play. Fullscreen is the fastest way to show the picture.
- **Effect on delay:** lower. In fullscreen, Windows can hand each frame straight to the screen.
- **Panel:** Display > Fullscreen. **Keys:** F11 or Alt+Enter to switch, Esc to leave.
  **Mouse:** double-click the picture. **Bar:** the fullscreen button.

Fullscreen itself isn't remembered, so the app opens in a window unless
[Start in fullscreen](#start-in-fullscreen) is on. The window's size and place are remembered
(`WindowX`, `WindowY`, `WindowWidth`, `WindowHeight`, `WindowMaximized` in the settings file).

In fullscreen, the mouse pointer hides when the bar and panel are hidden. Move the mouse to bring
the bar back.

### Start in fullscreen

**What it does:** opens the app straight in fullscreen.

- **Default:** off.
- **Change it when:** you always play in fullscreen.
- **Effect on delay:** none by itself (see [Fullscreen](#fullscreen)).
- **Panel:** Display > Start in fullscreen.
- **Settings file:** `StartFullscreen=1`.
- **Command line:** `--fullscreen`.

### Vsync

**What it does:** waits for your monitor to start a new refresh before showing the next frame, so
the picture never tears.

- **Default:** off.
- **Change it when:** you see a line across the picture where two frames meet (called tearing) and
  it bothers you more than a little extra delay.
- **Effect on delay:** adds a wait of up to one screen refresh. How long that is depends on your
  monitor, not on the console:

  | Monitor | Added wait, on average | Added wait, at most |
  | --- | --- | --- |
  | 60 Hz | about 8 ms | 16.7 ms |
  | 120 Hz | about 4 ms | 8.3 ms |
  | 144 Hz | about 3.5 ms | 6.9 ms |
  | 240 Hz | about 2 ms | 4.2 ms |

- **Panel:** Display > Vsync. **Key:** V.
- **Settings file:** `Vsync=1`.
- **Command line:** `--vsync`.

**Seeing the real cost.** With vsync on, the title bar adds "X of it waiting for the screen", and
the log's per-step list gets a **screen** step. That is the measured time from the frame being handed
to Windows to it reaching the screen. Turn vsync on and off for a few minutes each and compare the
numbers.

**Why there's no "vsync with no delay".** A tear happens when the screen switches to a new frame in
the middle of drawing. To avoid it, a frame has to wait until the screen starts its next refresh.
Lagless Lumo's vsync already keeps no queue: each frame waits only for that next refresh and is never
held behind another frame. So on a monitor without variable refresh, no setting can be both
tear-free and add no wait.

**What helps:**

- **A faster refresh rate.** The wait is shorter on a faster screen (see the table). If your
  monitor offers more than you use, set it in Windows under **Settings > System > Display >
  Advanced display**.
- **Variable refresh (G-Sync or FreeSync).** A monitor with it shows each frame when it arrives, so
  tearing is rarely visible even with vsync off.
- **A 60 fps source on a 120 Hz screen**, like a Switch, shows each frame for two refreshes. With
  vsync off, a tear can only show during the first of the two, so it's on screen half as long as on
  a 60 Hz monitor.

### Full color range

**What it does:** tells Lagless Lumo how dark the darkest black and how bright the brightest white
are in the card's video.

- **Default:** off, which means limited range (the TV standard, used by most consoles and cards).
- **Change it when:** the picture looks wrong:
  - **Washed out and grey:** try turning it on.
  - **Too dark, with dark areas crushed to black:** try turning it off.
- **Effect on delay:** none.
- **Panel:** Display > Full color range (PC). **Key:** R.
- **Settings file:** `FullRange=1`.
- **Command line:** `--full-range`.

Tip: match it to the console. If the Switch's TV output is set to **Full**, try this on. If it is
set to **Limited**, leave it off.

---

## Stats

### Stats in the title bar

**What it does:** shows live numbers in the window's title bar: the capture format, frame rates,
skipped frames and the in-app delay.

- **Default:** on.
- **Change it when:** you want a clean title bar.
- **Effect on delay:** none.
- **Panel:** Stats > Stats in the title bar. **Key:** I.
- **Settings file:** `ShowStats=1` or `ShowStats=0`.

The **in-app delay** is the time from a frame arriving from the card to it being handed to Windows.
The card, the USB link and your monitor add their own delay on top, which no app can see.

The bar at the bottom of the window shows the format and the delay too, whether this setting is on
or off.

Every 10 seconds, the log file `lagless-lumo.log` notes the average delay, the worst 1% of frames,
the highest delay, how many frames took over 1 ms, and which step the time went to. This is the most
useful thing to attach to a bug report.

---

## Reset all settings

**Panel:** the last row, **Reset all settings**. It asks first, then deletes `lagless-lumo.ini` and
restarts the card with the defaults. Deleting the file yourself while the app is closed does the
same.

---

## Best settings for the lowest delay

> - **Format:** Automatic (1080p60, uncompressed). Avoid MJPG.
> - **Fullscreen:** on.
> - **Vsync:** off. If tearing bothers you, turn it on: it adds up to one screen refresh (8.3 ms at
>   120 Hz).
> - **USB:** plug the card straight into a USB 3 port on the PC, not through a hub.
> - **Hide the bar and panel while you play.** They are drawn only while they show, and drawing
>   them adds a little delay. Both hide by themselves.

## For contributors

- Settings live in the `Options` struct in [`src/options.h`](src/options.h). The command line is
  read in [`src/options.cpp`](src/options.cpp) and the settings file in
  [`src/settings.cpp`](src/settings.cpp).
- The panel's rows are built in `App::BuildPanelRows` and handled in `App::HandleSettingsCommand`,
  both in [`src/app.cpp`](src/app.cpp). The panel and bar are drawn in
  [`src/renderer.cpp`](src/renderer.cpp), laid out in [`src/overlay.cpp`](src/overlay.cpp).
- To add a setting: add it to `Options`, read and write it in `settings.cpp`, add an option in
  `options.cpp` if it helps, add a row in `BuildPanelRows`, and add a section to this page in the
  same shape as the others.
