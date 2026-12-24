// Options, from the settings file and then the command line.
#pragma once

#include <string>

#include "hotkeys.h"

namespace lumo {

enum class PixelFormat { Auto, NV12, YUY2, MJPG, RGB24 };

// How the picture is scaled to the window. Off is plain bilinear filtering.
enum class UpscalerKind { Off, Fsr1, Fsr1Sharp };

struct Options {
    // Video
    int deviceIndex = -1;          // -1 = pick automatically
    std::wstring deviceName;       // part of the device name to match
    bool deviceFromSettings = false;  // deviceName came from the settings file
    int width = 1920;
    int height = 1080;
    int fps = 60;
    PixelFormat format = PixelFormat::Auto;

    // Audio
    bool audio = true;
    std::wstring audioDeviceName;  // part of the audio input name to match
    bool muted = false;

    // Window size and place, as last left. Width 0 means the default.
    int windowX = 0;
    int windowY = 0;
    int windowWidth = 0;
    int windowHeight = 0;
    bool windowMaximized = false;

    // Display
    bool fullscreen = false;
    bool vsync = false;
    bool fullRange = false;        // treat video as full-range (0-255) YUV
    bool showStats = true;         // stats in the window title
    bool justInTime = false;       // with vsync: hold each frame until just before the refresh
    std::wstring preset;           // game preset picked in the settings, "" = none

    // Picture
    UpscalerKind upscaler = UpscalerKind::Off;
    bool smooth = false;           // Smooth mode: in-between frames for 30 fps games
    bool smoothFluid = false;      // Smooth mode's look where motion can't be followed
    bool smoothPrecise = true;     // Smooth mode also follows per-pixel motion where it checks out
    bool smoothEven = false;       // Smooth mode also works when the game's frame rate is uneven
    bool restore = false;          // Restore: undo the console's stretch of a 720p game
    bool unstretch = false;        // Unstretch: undo both stretches of games that stretch twice

    // Saving
    std::wstring saveFolder;       // where recordings and screenshots go, "" = next to the app
    bool recordWhenMinimized = false;  // false: minimizing pauses the recording

    // Keyboard shortcuts, changeable in the settings.
    HotkeySet keys = DefaultHotkeys();

    // Actions
    bool list = false;
    bool help = false;
    bool selfTest = false;
    bool selfTestGpu = false;      // the self-test on the real graphics card
    std::wstring pictureIn;        // run an enhancement on this screenshot, then exit
    std::wstring pictureOut;       // and write the result here
    bool pictureRestore = false;   // Restore instead of Unstretch
};

// Parses the process command line. On error, returns false and sets error.
bool ParseOptions(Options& options, std::wstring& error);

std::wstring HelpText();

const wchar_t* PixelFormatName(PixelFormat format);

// Shared with the settings file. Return false if the text is not understood.
bool ParseResolution(const std::wstring& text, int& width, int& height);
bool ParsePixelFormat(const std::wstring& text, PixelFormat& format);
const wchar_t* UpscalerIniName(UpscalerKind kind);
bool ParseUpscaler(const std::wstring& text, UpscalerKind& kind);

}  // namespace lumo
