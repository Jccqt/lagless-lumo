# Lagless Lumo settings

This page explains every setting: what it does, when to change it, and how it affects delay.

**Short version:** the defaults are already the fastest choice. Most people never need to change
anything. If you're not sure, pick your game under [Game preset](#game-preset).

## Your settings are remembered

Every change you make is saved the moment you make it. The next time you open Lagless Lumo, it
starts the way you left it, with the window at the same size and place. There's nothing to set up
twice.

- **Where they're saved:** `lagless-lumo.ini`, in the same folder as `LaglessLumo.exe`. Move the
  folder and your settings move with it.
- **Safe to lose power:** each save writes a new copy first and then swaps it in, so the file is
  never left half written.
- **A broken or missing file is fine:** anything Lagless Lumo can't read goes back to its default.
- **To start fresh:** click **Reset all settings** at the bottom of the Display tab, or delete the
  file while the app is closed.

## Where to change settings

| Way | How | Saved for next time? |
| --- | --- | --- |
| **Settings panel** | Click the **gear button** in the top-right corner, or press **Tab** | Yes |
| **Keys** | A single key, like **V** for vsync (listed with each setting below) | Yes |
| **Settings file** | Edit `lagless-lumo.ini`, next to `LaglessLumo.exe`, while the app is closed | Yes |
| **Command-line options** | For example `LaglessLumo.exe --vsync` | No, only for that run |

- **The gear button** is always in the top-right corner of the window. In fullscreen it hides so
  nothing covers the game; press **Tab** (or your settings key) there instead.
- **The panel** opens on the right side. It has six tabs: **Video**, **Sound**, **Display**,
  **Recording**, **Hotkeys** and **Labs**. Click a tab, then click a row to change it. Press **Tab** or
  **Esc**, or click outside the panel, to close it.
- **Command-line options** win over the settings file for one run. Run `LaglessLumo.exe --help` to
  see them all.

## Quick reference

| Setting | Default | Key | Panel tab | In the settings file |
| --- | --- | --- | --- | --- |
| [Video device](#video-device) | Automatic | | Video | `Device` |
| [Format](#format) | Automatic (1080p60, uncompressed) | | Video | `Resolution`, `Fps`, `Format` |
| [Full color range](#full-color-range) | Off (limited) | R | Video | `FullRange` |
| [Play sound](#play-sound) | On | | Sound | `Sound` |
| [Mute](#mute) | Off | M | Sound | `Muted` |
| [Sound input](#sound-input) | Automatic | | Sound | `SoundInput` |
| [Game preset](#game-preset) | None | | Display | `Preset` |
| [Vsync](#vsync) | Off | V | Display | `Vsync` |
| [Present just before refresh](#present-just-before-refresh) | Off | | Display | `PresentJustInTime` |
| [Fullscreen](#fullscreen) | Off | F | Display | (not saved) |
| [Start in fullscreen](#start-in-fullscreen) | Off | | Display | `StartFullscreen` |
| [Stats in the title bar](#stats-in-the-title-bar) | On | I | Display | `ShowStats` |
| [Recording](#start-or-stop-recording) | | Ctrl+R | Recording | |
| [Screenshot](#take-a-screenshot) | | P | Recording | |
| [Upscaling](#upscaling) | Off | | Labs | `Upscaler` |
| [Restore](#restore) | Off | | Labs | `Restore` |
| [Unstretch](#unstretch) | Off | | Labs | `Unstretch` |
| [Smooth mode](#smooth-mode) | Off | | Labs | `SmoothMode` |
| [Smooth mode: fluid look](#smooth-mode-fluid-look) | Off (clean) | | Labs | `SmoothLook` |
| [Smooth mode: precise motion](#smooth-mode-precise-motion) | On | | Labs | `SmoothMotion` |
| [Smooth mode: even timing](#smooth-mode-even-timing) | Off | | Labs | `SmoothTiming` |
| [When the window is minimized](#when-the-window-is-minimized) | Pause the recording | | Recording | `RecordWhenMinimized` |
| [Save folder](#save-folder) | Next to the app | | Recording | `SaveFolder` |
| [Hotkeys](#hotkeys) | See the table | | Hotkeys | `KeySettings`, `KeyFullscreen`, ... |

In the settings file, `1` means on and `0` means off.

---

## Video

### Video device

**What it does:** picks which capture card to show.

- **Default:** automatic. Lagless Lumo picks the device whose name looks most like a capture card
  (words like "capture" or "HDMI").
- **Change it when:** you have more than one camera or capture card and the wrong one shows.
- **Effect on delay:** none.
- **Settings file:** `Device=` part of the device's name, for example `Device=USB3 Video`.
- **Command line:** `--device 1` (a number from `--list`) or `--device "USB3"` (part of the name).

If the saved device isn't plugged in, Lagless Lumo picks one automatically and notes it in the log.

### Format

**What it does:** picks the picture size, frame rate and the kind of data the card sends.

- **Default:** automatic, which asks for 1920x1080 at 60 frames per second and picks the fastest
  data type the card offers at that size.
- **Change it when:** your card or console sends something else, such as 720p.
- **Effect on delay:** big. This is the setting that matters most.
- **Settings file:** `Resolution=1920x1080`, `Fps=60`, `Format=auto`.
- **Command line:** `--resolution 1920x1080` (or `1080p`, `720p`, `4k`), `--fps 60`,
  `--format auto`.

The new format starts right away. You don't need to restart the app.

| Type | What it is | Delay |
| --- | --- | --- |
| **NV12** | Uncompressed. Goes straight to the graphics card | Lowest |
| **YUY2** | Uncompressed. Goes straight to the graphics card | Lowest (a little more data over USB) |
| **MJPG** | Compressed. Windows unpacks every frame first | Higher |
| **RGB24** and others | Windows converts every frame first | Higher |

**Automatic** picks NV12 first, then YUY2, then MJPG, then anything else. A Nintendo Switch sends
at most 1080p60, which most cards pass uncompressed, so **Automatic** is right for it.

**Warning notes.** If the card ends up sending MJPG, or fewer than 60 frames a second, a short note
shows on screen saying what to change. A low frame rate often means the card is on a USB 2 port or
a hub.

### Full color range

**What it does:** tells Lagless Lumo how dark the darkest black and how bright the brightest white
are in the card's video.

- **Default:** off, which means limited range (the TV standard, used by most consoles and cards).
- **Change it when:** the picture looks wrong:
  - **Washed out and grey:** try turning it on.
  - **Too dark, with dark areas crushed to black:** try turning it off.
- **Effect on delay:** none.
- **Key:** R. **Settings file:** `FullRange=1`. **Command line:** `--full-range`.

Tip: match it to the console. If the Switch's TV output is set to **Full**, turn this on. If it's
set to **Limited**, leave it off.

### When the signal drops

If the picture stops (for example, you undock the Switch or turn it off), Lagless Lumo shows
"Waiting for video" and opens the card again by itself after 3 seconds, then every 5 to 10
seconds until the picture is back. The picture comes back on its own. There's nothing to set.

---

## Sound

### Play sound

**What it does:** turns the card's sound on or off.

- **Default:** on.
- **Change it when:** you listen another way, for example with headphones plugged into the console.
- **Effect on delay:** none on the picture.
- **Settings file:** `Sound=1` or `Sound=0`. **Command line:** `--no-audio` (one run).

### Mute

**What it does:** silences the sound without stopping it, so it comes back at once when you unmute.

- **Default:** off. It's remembered, so if you quit while muted, the next start is muted too.
- **Effect on delay:** none.
- **Key:** M. **Settings file:** `Muted=1` or `Muted=0`.

Muting only affects your speakers. A recording still gets the sound.

### Sound input

**What it does:** picks which sound input to play.

- **Default:** automatic. Lagless Lumo finds the input that belongs to the capture card.
- **Change it when:** there is no sound, or it comes from the wrong place (like your microphone).
- **Effect on delay:** none.
- **Settings file:** `SoundInput=` part of the input's name. Empty means automatic.
- **Command line:** `--audio "part of the name"`. `--list` shows every input.

The sound always plays on the Windows default output. To change that, use the Windows sound
settings.

---

## Display

### Game preset

**What it does:** sets vsync for you, based on the game you play.

| Vsync off: lowest delay | Vsync on: no tearing |
| --- | --- |
| Mario Kart 8 Deluxe | Zelda: Breath of the Wild |
| Super Smash Bros. Ultimate | Zelda: Tears of the Kingdom |
| Splatoon 3 | Animal Crossing: New Horizons |
| | Pokemon Scarlet and Violet |
| | Super Mario Odyssey |

- **Default:** none (you set vsync yourself).
- **Change it when:** you don't want to think about vsync. Just pick your game.
- **Settings file:** `Preset=` the game's name, as shown in the panel.

If you change vsync by hand afterwards, the preset goes back to **None**, so the panel never shows
a preset that doesn't match. There's no key for presets on purpose, so you can't switch one by
accident.

### Vsync

**What it does:** waits for your monitor to start a new refresh before showing the next frame, so
the picture never tears (a tear is a line where two frames meet).

- **Default:** off.
- **Change it when:** tearing bothers you more than a little extra delay.
- **Effect on delay:** adds a wait of up to one screen refresh. That depends on your monitor:

  | Monitor | Added wait, on average | Added wait, at most |
  | --- | --- | --- |
  | 60 Hz | about 8 ms | 16.7 ms |
  | 120 Hz | about 4 ms | 8.3 ms |
  | 144 Hz | about 3.5 ms | 6.9 ms |
  | 240 Hz | about 2 ms | 4.2 ms |

- **Key:** V. **Settings file:** `Vsync=1`. **Command line:** `--vsync`.

**Seeing the real cost.** With vsync on, the title bar adds "X of it waiting for the screen". That
is the measured time from the frame being handed to Windows to it reaching the screen. Try vsync on
and off for a few minutes each and compare.

**Why there's no "vsync with no delay".** To avoid a tear, a frame has to wait for the screen's
next refresh. Lagless Lumo's vsync keeps no queue: each frame waits only for that next refresh. On a
monitor without G-Sync or FreeSync, no setting can be both tear-free and add no wait. A faster
monitor shortens the wait (see the table).

### Present just before refresh

**What it does:** with vsync on, a ready frame is held until just before the screen's next refresh,
then handed over. If a newer frame arrives while it waits, the newer one is shown instead.

- **Default:** off.
- **Works only with vsync on.** The row is greyed out while vsync is off.
- **The margin adjusts itself.** It starts at 2 ms before the refresh. If a frame misses its refresh,
  the margin grows by 0.5 ms. While no frame misses, it slowly shrinks again, down to 0.5 ms. Misses
  are noted in the log.
- **Effect on delay:** usually about the same as plain vsync. With a 60 fps console, a newer frame
  rarely arrives in that short wait, so most frames are shown at the same moment either way. It's
  there for people who want to try it.
- **Turn it off when:** you notice stutter, or the log shows many misses.
- **Settings file:** `PresentJustInTime=1`.

### Fullscreen

**What it does:** fills the whole screen with the picture.

- **Default:** off (a window).
- **Change it when:** you play. Fullscreen is the fastest way to show the picture.
- **Effect on delay:** lower. In fullscreen, Windows can hand each frame straight to the screen.
- **Keys:** F or Alt+Enter to switch, Esc to leave. **Mouse:** double-click the picture.

Fullscreen itself isn't remembered, so the app opens in a window unless
[Start in fullscreen](#start-in-fullscreen) is on. In fullscreen, the mouse pointer and the gear
button hide. Press Tab for the settings.

### Start in fullscreen

**What it does:** opens the app straight in fullscreen.

- **Default:** off.
- **Settings file:** `StartFullscreen=1`. **Command line:** `--fullscreen`.

### Stats in the title bar

**What it does:** shows live numbers in the window's title bar: the capture format, frame rates,
skipped frames and the in-app delay.

- **Default:** on.
- **Effect on delay:** none.
- **Key:** I. **Settings file:** `ShowStats=1` or `ShowStats=0`.

The **in-app delay** is the time from a frame arriving from the card to it being handed to Windows.
The card, the USB link and your monitor add their own delay on top, which no app can see.

Every 10 seconds, the log file `lagless-lumo.log` notes the average delay, the worst 1% of frames,
the highest delay, and which step the time went to. This is the most useful thing to attach to a
bug report.

---
## Labs

Picture experiments that run on the graphics card. All are off by default except precise
motion. The Smooth mode options below it only work while Smooth mode is on. The log shows what each one costs every 10
seconds.

### Upscaling

**What it does:** sharpens the picture when the window is bigger than the video, for example a
1080p capture on a 1440p or 4K screen. It uses AMD FSR 1, which finds edges and keeps them crisp
instead of letting them go soft, then sharpens a little.

- **Default:** off (plain smooth scaling, as before).
- **Choices:** **Off**, **FSR 1**, and **FSR 1, extra sharp**.
- **It only runs when the window is bigger than the video.** At the same size or smaller there is
  nothing to enlarge, and sharpening alone made HUD text and outlines look rough, so the picture is
  drawn as if upscaling were off. On a 1080p screen showing 1080p video it does nothing; the log
  says when it starts and stops.
- **It can't add detail the console never sent.** It makes edges look cleaner, not like a
  higher-resolution game. **Extra sharp** sharpens more; plain **FSR 1** is gentler.
- **Effect on delay:** no frames wait for it. It's under 1 ms of work for the graphics card.
- **Settings file:** `Upscaler=fsr1` (or `off`, `fsr1-sharp`).
- **Command line:** `--upscaler fsr1`.

### Restore

**What it does:** makes 720p games look sharper on a 1080p picture. Many Switch games draw at 720p
and the console stretches the picture to 1080p before sending it, which blurs every edge. Restore
is a small neural network made for exactly that stretch: it was trained on Switch footage to undo
it, and it works out where the console's stretch pattern lines up in your picture.

- **Default:** off.
- **It can't add detail the game never drew.** It makes outlines, text and edges crisper, closer to
  what the game drew at 720p, not like a real 1080p game.
- **Other games:** the log says what it found every 10 seconds. A game that draws at 1080p, or at
  another size, gets a general version that sharpens more gently.
- **Effect on delay:** none for frames waiting; it's GPU work on each new frame, and the log shows
  how long it takes on your card.
- **Works with:** Smooth mode (the in-between frames are made from the restored pictures) and FSR 1
  (when the window is bigger than the video).
- **Settings file:** `Restore=1`.
- **Command line:** `--restore`.

### Unstretch

**What it does:** makes games like Final Fantasy Resonance look sharper. That game draws its world at
a size that keeps changing, stretches it to 1728 × 972, then stretches that to 1080p. Each stretch
blurs the picture. Unstretch measures both sizes while you play, works the small picture back out
and enlarges it once, with the edge-aware filter from FSR 1.

- **Default:** off. This is new, so compare it with the setting off.
- **It needs a few seconds of play.** It measures a detailed scene twice before it starts, then
  follows the game when the size changes. Final Fantasy Resonance can change it several times a second
  while you move. Until Unstretch catches up, usually within a fifth of a second, the picture is a little
  less sharp. Every 10 seconds the log says which sizes it saw and how often it was right.
- **Screenshots and recordings don't show it.** They save the picture as it came from the console.
- **Menus and text stay as they are** when the game draws them at full size on top.
- **Other games:** when it doesn't find two stretches, it leaves the picture alone and looks
  again less and less often, up to 12 seconds apart. A game that stretches once from 720p needs
  [Restore](#restore) instead.
- **It can't add detail the game never drew.** Smooth areas such as sky are left almost as they are, so
  they don't gain grain.
- **Up to 1080p only.** Bigger captures are left alone.
- **Effect on delay:** no frames are held back. The measuring runs on the processor in the background.
  The sharpening is graphics card work on each new frame, about 1.2 ms on a GTX 1660 Ti. The log shows how
  long it takes on yours.
- **Works with:** Smooth mode and FSR 1. With Restore also on, Unstretch goes first and Restore only
  runs while Unstretch has found nothing.
- **Settings file:** `Unstretch=1`.
- **Command line:** `--unstretch`.

### Smooth mode

**What it does:** makes 30 fps games look like 60 fps. Many Switch games run at 30 fps, and the
console sends each picture twice. Smooth mode spots the repeats, guesses how everything moved
between two real pictures, and shows a made-up picture halfway between them in the repeat's place.

- **Default:** off.
- **Effect on delay:** real pictures show **about 17 ms later** (one frame of the capture card),
  plus about 1 ms of work for the graphics card. That's the price of any in-between frame: it can
  only be made once the next real picture has arrived. Keep it off for fast games where timing
  matters, like Smash, Splatoon or Mario Kart.
- **It only works on 30 fps games.** A 60 fps game has no repeats, so Smooth mode stays out of the
  way, and so it does for games that run unevenly or below 30. Once it has found the 30 fps
  rhythm, one odd frame doesn't switch it off; two within eight frames do.
  [Even timing](#smooth-mode-even-timing) covers those uneven games. The title bar shows what
  it's doing, for example `smooth: game 30 fps, +30 made/s, real frames +16.8 ms`, and the log
  shows every 10 seconds how many repeats it found and how much of the time it was working.
- **How it guesses motion:** for every pixel it blends what the nearest block guesses show,
  weighting each by how near it is and how well it fits, so edges bend smoothly instead of
  breaking into pieces. With [precise motion](#smooth-mode-precise-motion) (on by default) it also
  follows finer, per-pixel motion wherever that passes two checks.
- **Where it can't tell how something moved,** the [look](#smooth-mode-fluid-look) decides: the
  clean look (the default) shows that area from the newer real picture, so nothing ghosts and that
  area just moves at 30 fps. If most of the picture can't be followed (a fast turn, a cut), the
  whole in-between picture is the newer real one. Still pixels and a still HUD come straight from
  the real picture, and so does most HUD text that just changed. A pixel counts as still when it and
  most of the pixels around it keep the same colour, so moving text and edges don't get specks from
  single pixels that match by chance. When a character walks over a background that was still, its
  front edge moves with it wherever Smooth mode can follow the motion.
- **What it can't fix:** it only has the finished picture, with no help from the game, so a
  character uncovering the background, fast spins and see-through effects can still look a little
  off for one frame. Feet, shadows and particles are the usual places.
- **Sound comes about 17 ms before the picture** while Smooth mode is working, because only the
  picture waits. Most people can't notice a gap that small.
- **If your graphics card can't run it** (older than Direct3D 11), Smooth mode and FSR 1 stay off by
  themselves and the log says why.
- **Settings file:** `SmoothMode=1`.
- **Command line:** `--smooth`.

### Smooth mode: fluid look

**What it does:** changes how Smooth mode shows what it can't follow. Off (the clean look): those
areas show the newer real picture, so they never show a see-through double, but a fast character
can move at 30 fps for a moment. On (the fluid look): those areas stay blended, which keeps motion
smoother but can show a faint double image around fast characters, or for a moment on text that just
changed, like other frame generation tools do.

- **Default:** off (clean).
- **Change it when:** you'd rather have smoother motion and don't mind some ghosting.
- **Settings file:** `SmoothLook=fluid` (or `clean`).
- **Command line:** `--smooth-look fluid`.

### Smooth mode: precise motion

**What it does:** besides its block guesses, Smooth mode works out how every small patch of the
picture moved, in both directions (older to newer, then newer to older). Where the two directions
agree and the two real pictures, each moved halfway, look alike, it follows that finer motion, so
edges and small moving parts stay sharper. Wherever those checks fail, it falls back to the block
guesses, so it never breaks a character into pieces.

- **Default:** on (only matters while Smooth mode is on).
- **How much it helps:** on 19 hard test frames from a Switch recording (two real pictures 66 ms
  apart, twice the usual gap), it scored closer to the true middle picture in every one: by about
  0.3 dB in the fluid look and 0.1 dB in the clean look, where areas it can't follow still show the
  newer real picture so nothing ghosts. A modest gain, not a new kind of picture: what a character
  uncovers, and very fast motion, still can't be followed from the picture alone.
- **Effect on delay:** no frames wait for it. It's extra work for the graphics card on each
  in-between frame; the log shows Smooth mode's GPU time every 10 seconds.
- **Change it when:** you want to compare with block motion only, or your graphics card is slow.
- **Settings file:** `SmoothMotion=precise` (or `blocks`).
- **Command line:** `--smooth-motion blocks`.

### Smooth mode: even timing

**What it does:** keeps Smooth mode working in games that aim for 30 fps but don't hold it. Such a
game often leaves a picture up for three captures instead of two. By itself, Smooth mode pauses
until the rhythm is steady again. With even timing, it goes by when each picture arrived, so a late
one still gets an in-between picture. A small icon moving over a 30 fps game doesn't interrupt it either.

- **Default:** off. Smooth mode then works exactly as described above.
- **Effect on delay:** the same as Smooth mode. A real picture that follows an in-between one waits
  about 17 ms, never longer. In an uneven game more pictures get an in-between one, so more of them wait.
- **How much it helps:** in a replay of the timing of one 17-second Digimon Story Time Stranger
  recording, 90% of the game's new pictures got a useful in-between picture, up from about half.
  That is a simulation of the timing only. It says nothing about how each picture looks.
- **It works from about 20 to 30 fps.** Games that run faster are left alone, and so are pictures
  more than three captures apart. It needs a capture card sending 60 frames a second.
- **What it can't fix:** a late picture still leaves the one before it up a little longer. After a
  longer gap things have moved further, so more areas may be too hard to follow.
- **Settings file:** `SmoothTiming=even` (or `steady`).
- **Command line:** `--smooth-timing even`.



## Recording

### Start or stop recording

**What it does:** records the picture and sound to an MP4 file.

- **Key:** Ctrl+R to start, Ctrl+R again to stop. Or use the first row of the Recording tab.
- **While recording:** the title bar shows a red dot, **REC** and the time.
- **Effect on delay:** none on the live picture, by design. The recorder gets each frame after the
  picture already has it, and does its work on its own thread. If it falls behind, it leaves a frame
  out of the recording, never off your screen.
- **The encoder:** it uses your graphics card's video encoder (for example NVIDIA NVENC) when
  Windows offers one, and the processor if not. The log says which one was used.
- **Quality:** H.264 video at about 20 Mbit/s for 1080p60, and AAC sound at 192 kbit/s.
- **Closing the app while recording** finishes and saves the file first.

If the picture size changes while recording (for example, you pick another format), the recording
stops and the file is saved.

### Take a screenshot

**What it does:** saves the next frame as a PNG file, at the card's full size, with the same colors
as on screen.

- **Key:** P. Or use the Recording tab.
- **Effect on delay:** none. The file is made on its own thread.

### When the window is minimized

**What it does:** decides what a recording does while the window is minimized.

- **Pause the recording (default):** the recording pauses and carries on in the same file when you
  bring the window back.
- **Keep recording:** it keeps going while minimized.
- **Settings file:** `RecordWhenMinimized=0` (pause) or `RecordWhenMinimized=1` (keep recording).

### Save folder

**What it does:** picks where recordings and screenshots are saved.

- **Default:** next to the app: recordings in a **Recordings** folder and screenshots in a
  **Screenshots** folder, both made in the same folder as `LaglessLumo.exe`.
- **To change it:** Settings > Recording > **Change folder...**, then pick any folder. Recordings and
  screenshots both go there.
- **To go back:** **Use the default folder**.
- **Settings file:** `SaveFolder=` the full path, for example `SaveFolder=D:\Videos\Switch`. Empty
  means the default.
- **File names:** the date and time, like `Lagless Lumo 2026-12-16 21-30-05.mp4`.

If the folder you picked is missing (for example, an unplugged drive) or can't be written to, the
default folder is used and a short note says so. If the app's own folder can't be written to
either, files go to your **Videos** (recordings) or **Pictures** (screenshots) folder, in a
**Lagless Lumo** folder.

---

## Hotkeys

Every key can be changed in the **Hotkeys** tab. Click a row, then press the new key. You can use
Ctrl, Shift and Alt with it.

| Action | Default key | In the settings file |
| --- | --- | --- |
| Open settings | Tab | `KeySettings` |
| Fullscreen | F | `KeyFullscreen` |
| Mute | M | `KeyMute` |
| Vsync | V | `KeyVsync` |
| Full color range | R | `KeyColorRange` |
| Stats in the title bar | I | `KeyStats` |
| Take a screenshot | P | `KeyScreenshot` |
| Start or stop recording | Ctrl+R | `KeyRecord` |

- **Backspace** removes a key (the action then has none). **Esc** cancels.
- If you pick a key that another action already uses, the two swap, and a note says so.
- A few keys can't be used because Windows or the app needs them: Esc, Windows, Print Screen, the lock
  keys (Caps, Num, Scroll), Alt+Enter, Alt+F4, Alt+Tab and Alt+Space.
- **Always on:** Esc closes the settings or leaves fullscreen, and Alt+Enter or a double-click
  switches fullscreen.
- **Reset hotkeys to defaults** is at the bottom of the tab.
- **Settings file:** like `KeyRecord=Ctrl+R` or `KeyScreenshot=None`.

None of the defaults use the F1 to F12 keys, because not every keyboard has them.

---

## If the app closes by itself

If Lagless Lumo ever closes because of an error, it saves a report next to the app:

- `lagless-lumo-crash.txt`: what went wrong, in a few lines, and where to report it.
- `lagless-lumo-crash.dmp` and `lagless-lumo-crash.log`: details for the developers.

The next time you open the app, a note tells you the report is there. Please attach these files to
a bug report on the [issues page](https://github.com/Jccqt/lagless-lumo/issues).

---

## Reset all settings

**Panel:** the last row of the Display tab, **Reset all settings**. It asks first, then deletes
`lagless-lumo.ini` and restarts the card with the defaults. Deleting the file yourself while the app
is closed does the same.

---

## Best settings for the lowest delay

> - **Format:** Automatic (1080p60, uncompressed). Avoid MJPG.
> - **Fullscreen:** on.
> - **Vsync:** off. If tearing bothers you, turn it on: it adds up to one screen refresh (8.3 ms at
>   120 Hz).
> - **USB:** plug the card straight into a USB 3 port on the PC, not through a hub.
> - **Close the settings while you play.** The panel is drawn only while it shows.

## For contributors

- Settings live in the `Options` struct in [`src/options.h`](src/options.h). The command line is
  read in [`src/options.cpp`](src/options.cpp) and the settings file in
  [`src/settings.cpp`](src/settings.cpp). Hotkeys are in [`src/hotkeys.cpp`](src/hotkeys.cpp).
- The panel's rows are built in `App::BuildPanelRows` and handled in `App::HandleSettingsCommand`,
  both in [`src/app.cpp`](src/app.cpp). The panel and the gear button are drawn in
  [`src/renderer.cpp`](src/renderer.cpp), laid out in [`src/overlay.cpp`](src/overlay.cpp).
- To add a setting: add it to `Options`, read and write it in `settings.cpp`, add a row in
  `BuildPanelRows`, and add a section to this page in the same shape as the others.
