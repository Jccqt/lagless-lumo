#include "options.h"

#include <windows.h>
#include <shellapi.h>

#include <cwchar>
#include <cwctype>

namespace lumo {
namespace {

bool ParseInt(const wchar_t* text, int& value) {
    wchar_t* end = nullptr;
    long v = std::wcstol(text, &end, 10);
    if (end == text || *end != L'\0' || v < 0 || v > 100000) return false;
    value = static_cast<int>(v);
    return true;
}

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

}  // namespace

// Accepts "1920x1080", "1080p", "720p", "4k".
bool ParseResolution(const std::wstring& text, int& w, int& h) {
    std::wstring t = Lower(text);
    if (t == L"4k" || t == L"2160p") { w = 3840; h = 2160; return true; }
    if (t == L"1440p") { w = 2560; h = 1440; return true; }
    if (t == L"1080p") { w = 1920; h = 1080; return true; }
    if (t == L"720p") { w = 1280; h = 720; return true; }
    size_t x = t.find(L'x');
    if (x == std::wstring::npos) return false;
    return ParseInt(t.substr(0, x).c_str(), w) && ParseInt(t.substr(x + 1).c_str(), h) && w > 0 &&
           h > 0;
}

bool ParsePixelFormat(const std::wstring& text, PixelFormat& format) {
    const std::wstring f = Lower(text);
    if (f == L"auto") format = PixelFormat::Auto;
    else if (f == L"nv12") format = PixelFormat::NV12;
    else if (f == L"yuy2" || f == L"yuyv") format = PixelFormat::YUY2;
    else if (f == L"mjpg" || f == L"mjpeg") format = PixelFormat::MJPG;
    else if (f == L"rgb24") format = PixelFormat::RGB24;
    else return false;
    return true;
}

const wchar_t* PixelFormatName(PixelFormat format) {
    switch (format) {
        case PixelFormat::NV12: return L"NV12";
        case PixelFormat::YUY2: return L"YUY2";
        case PixelFormat::MJPG: return L"MJPG";
        case PixelFormat::RGB24: return L"RGB24";
        default: return L"auto";
    }
}

const wchar_t* UpscalerIniName(UpscalerKind kind) {
    switch (kind) {
        case UpscalerKind::Fsr1: return L"fsr1";
        case UpscalerKind::Fsr1Sharp: return L"fsr1-sharp";
        default: return L"off";
    }
}

bool ParseUpscaler(const std::wstring& text, UpscalerKind& kind) {
    const std::wstring t = Lower(text);
    if (t == L"off" || t == L"none") kind = UpscalerKind::Off;
    else if (t == L"fsr1" || t == L"fsr") kind = UpscalerKind::Fsr1;
    else if (t == L"fsr1-sharp") kind = UpscalerKind::Fsr1Sharp;
    else return false;
    return true;
}

std::wstring HelpText() {
    return LR"(Lagless Lumo - a simple, low-latency viewer for HDMI capture cards.

Usage: LaglessLumo.exe [options]

Settings chosen in the app's menu are saved in lagless-lumo.ini next to the exe.
Options given here override them for this run only.

  --list                  List video and audio capture devices and their formats, then exit.
  --device <n|name>       Video device to use, by number from --list or part of its name.
                          Default: the first device that looks like a capture card.
  --resolution <WxH>      Capture resolution, e.g. 1920x1080, 1080p, 720p, 4k. Default 1920x1080.
  --fps <n>               Capture frame rate. Default 60.
  --format <f>            auto, nv12, yuy2, mjpg or rgb24. Default auto (prefers uncompressed NV12/YUY2).
  --audio <name>          Audio input to play, by part of its name. Default: the card's own audio.
  --no-audio              Do not play audio.
  --fullscreen            Start in fullscreen.
  --vsync                 Start with vsync on (no tearing, up to one screen refresh more delay).
  --full-range            Treat the video as full-range (PC levels) instead of limited (TV levels).
  --upscaler <u>          off, fsr1 or fsr1-sharp. Default off.
  --smooth                Start with Smooth mode on (in-between frames for 30 fps games).
  --smooth-look <l>       clean or fluid: how Smooth mode shows what it can't follow. Default clean.
  --smooth-motion <m>     precise or blocks: precise also follows per-pixel motion where it checks out. Default precise.
  --smooth-timing <t>     steady or even: even also smooths games that don't hold a steady 30 fps. Default steady.
  --restore               Start with Restore on (undoes the console stretching a 720p game).
  --unstretch             Start with Unstretch on (sharper games that stretch their picture twice).
  --self-test             Test the upscaler and Smooth mode on made-up pictures, then exit.
  --self-test-gpu         The same on this PC's graphics card, with its timing.
  --unstretch-picture <in.png> <out.png>
                          Run Unstretch on a saved screenshot, then exit.
  --restore-picture <in.png> <out.png>
                          The same with Restore, to compare the two.
  --help                  Show this help.

Keys (the defaults; change them in Settings > Hotkeys):
  Tab or the gear button         Settings
  F, Alt+Enter, double-click     Toggle fullscreen
  Esc                            Close settings or leave fullscreen
  M                              Mute or unmute audio
  V                              Toggle vsync
  R                              Toggle full/limited color range
  I                              Show or hide stats in the window title
  P                              Take a screenshot
  Ctrl+R                         Start or stop recording
)";
}

bool ParseOptions(Options& o, std::wstring& error) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return true;

    bool ok = true;
    auto needValue = [&](int& i) -> const wchar_t* {
        if (i + 1 >= argc) {
            error = std::wstring(L"Missing value after ") + argv[i];
            ok = false;
            return nullptr;
        }
        return argv[++i];
    };

    for (int i = 1; i < argc && ok; ++i) {
        std::wstring arg = Lower(argv[i]);
        if (arg.rfind(L"/", 0) == 0) arg = L"--" + arg.substr(1);
        if (arg.rfind(L"-", 0) == 0 && arg.rfind(L"--", 0) != 0) arg = L"-" + arg;

        if (arg == L"--help" || arg == L"--?" || arg == L"--h") {
            o.help = true;
        } else if (arg == L"--list") {
            o.list = true;
        } else if (arg == L"--device") {
            if (const wchar_t* v = needValue(i)) {
                int index = 0;
                o.deviceFromSettings = false;
                if (ParseInt(v, index)) {
                    o.deviceIndex = index;
                    o.deviceName.clear();
                } else {
                    o.deviceName = v;
                }
            }
        } else if (arg == L"--resolution" || arg == L"--res") {
            if (const wchar_t* v = needValue(i)) {
                if (!ParseResolution(v, o.width, o.height)) {
                    error = std::wstring(L"Could not read resolution: ") + v;
                    ok = false;
                }
            }
        } else if (arg == L"--fps") {
            if (const wchar_t* v = needValue(i)) {
                if (!ParseInt(v, o.fps) || o.fps == 0) {
                    error = std::wstring(L"Could not read frame rate: ") + v;
                    ok = false;
                }
            }
        } else if (arg == L"--format") {
            if (const wchar_t* v = needValue(i)) {
                if (!ParsePixelFormat(v, o.format)) {
                    error = std::wstring(L"Unknown format: ") + v;
                    ok = false;
                }
            }
        } else if (arg == L"--audio") {
            if (const wchar_t* v = needValue(i)) o.audioDeviceName = v;
        } else if (arg == L"--no-audio") {
            o.audio = false;
            o.audioDeviceName.clear();
        } else if (arg == L"--fullscreen") {
            o.fullscreen = true;
        } else if (arg == L"--vsync") {
            o.vsync = true;
        } else if (arg == L"--full-range") {
            o.fullRange = true;
        } else if (arg == L"--upscaler") {
            if (const wchar_t* v = needValue(i)) {
                if (!ParseUpscaler(v, o.upscaler)) {
                    error = std::wstring(L"Unknown upscaler: ") + v;
                    ok = false;
                }
            }
        } else if (arg == L"--smooth") {
            o.smooth = true;
        } else if (arg == L"--smooth-look") {
            if (const wchar_t* v = needValue(i)) {
                const std::wstring look = v;
                if (look == L"clean" || look == L"fluid") {
                    o.smoothFluid = look == L"fluid";
                } else {
                    error = L"Unknown Smooth mode look: " + look + L" (use clean or fluid)";
                    ok = false;
                }
            }
        } else if (arg == L"--smooth-motion") {
            if (const wchar_t* v = needValue(i)) {
                const std::wstring motion = v;
                if (motion == L"precise" || motion == L"blocks") {
                    o.smoothPrecise = motion == L"precise";
                } else {
                    error = L"Unknown Smooth mode motion: " + motion + L" (use precise or blocks)";
                    ok = false;
                }
            }
        } else if (arg == L"--smooth-timing") {
            if (const wchar_t* v = needValue(i)) {
                const std::wstring timing = v;
                if (timing == L"steady" || timing == L"even") {
                    o.smoothEven = timing == L"even";
                } else {
                    error = L"Unknown Smooth mode timing: " + timing + L" (use steady or even)";
                    ok = false;
                }
            }
        } else if (arg == L"--restore") {
            o.restore = true;
        } else if (arg == L"--unstretch") {
            o.unstretch = true;
        } else if (arg == L"--unstretch-picture" || arg == L"--restore-picture") {
            if (i + 2 < argc) {
                o.pictureRestore = arg == L"--restore-picture";
                o.pictureIn = argv[++i];
                o.pictureOut = argv[++i];
            } else {
                error = arg + L" needs two file names";
                ok = false;
            }
        } else if (arg == L"--self-test") {
            o.selfTest = true;
        } else if (arg == L"--self-test-gpu") {
            o.selfTest = o.selfTestGpu = true;
        } else {
            error = std::wstring(L"Unknown option: ") + argv[i];
            ok = false;
        }
    }

    LocalFree(argv);
    return ok;
}

}  // namespace lumo
