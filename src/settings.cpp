#include "settings.h"

#include <windows.h>

#include <cstdlib>

#include "log.h"

namespace lumo {
namespace {

constexpr wchar_t kSection[] = L"Settings";

std::wstring ReadString(const wchar_t* key, const std::wstring& fallback) {
    wchar_t buffer[512] = {};
    GetPrivateProfileStringW(kSection, key, fallback.c_str(), buffer, _countof(buffer),
                             SettingsFilePath().c_str());
    return buffer;
}

bool ReadBool(const wchar_t* key, bool fallback) {
    return GetPrivateProfileIntW(kSection, key, fallback ? 1 : 0, SettingsFilePath().c_str()) != 0;
}

}  // namespace

std::wstring SettingsFilePath() {
    wchar_t buffer[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    std::wstring path(buffer, len);
    size_t slash = path.find_last_of(L"\\/");
    return (slash == std::wstring::npos ? L"." : path.substr(0, slash)) + L"\\lagless-lumo.ini";
}

void LoadSettings(Options& o) {
    if (GetFileAttributesW(SettingsFilePath().c_str()) == INVALID_FILE_ATTRIBUTES) return;

    o.deviceName = ReadString(L"Device", L"");
    o.deviceFromSettings = !o.deviceName.empty();

    int w = o.width, h = o.height;
    if (ParseResolution(ReadString(L"Resolution", L""), w, h)) {
        o.width = w;
        o.height = h;
    }
    const int fps = GetPrivateProfileIntW(kSection, L"Fps", o.fps, SettingsFilePath().c_str());
    if (fps > 0 && fps <= 1000) o.fps = fps;
    ParsePixelFormat(ReadString(L"Format", L"auto"), o.format);

    o.audio = ReadBool(L"Sound", o.audio);
    o.audioDeviceName = ReadString(L"SoundInput", L"");
    o.vsync = ReadBool(L"Vsync", o.vsync);
    o.fullRange = ReadBool(L"FullRange", o.fullRange);
    o.fullscreen = ReadBool(L"StartFullscreen", o.fullscreen);
    o.showStats = ReadBool(L"ShowStats", o.showStats);
    o.justInTime = ReadBool(L"PresentJustInTime", o.justInTime);
    ParseUpscaler(ReadString(L"Upscaler", L"off"), o.upscaler);
    o.smooth = ReadBool(L"SmoothMode", o.smooth);
    o.smoothFluid = ReadString(L"SmoothLook", L"clean") == L"fluid";
    o.smoothPrecise = ReadString(L"SmoothMotion", L"precise") != L"blocks";
    o.smoothEven = ReadString(L"SmoothTiming", L"steady") == L"even";
    o.restore = ReadBool(L"Restore", o.restore);
    o.unstretch = ReadBool(L"Unstretch", o.unstretch);
    o.muted = ReadBool(L"Muted", o.muted);
    o.preset = ReadString(L"Preset", L"");
    o.saveFolder = ReadString(L"SaveFolder", L"");
    o.recordWhenMinimized = ReadBool(L"RecordWhenMinimized", o.recordWhenMinimized);

    for (int i = 0; i < kHotkeyCount; ++i) {
        const auto action = static_cast<HotkeyAction>(i);
        const std::wstring text = ReadString(HotkeyIniName(action), L"?");
        Hotkey key;
        if (text != L"?" && ParseHotkey(text, key)) o.keys[static_cast<size_t>(i)] = key;
    }

    const std::wstring path = SettingsFilePath();
    const int ww = GetPrivateProfileIntW(kSection, L"WindowWidth", 0, path.c_str());
    const int wh = GetPrivateProfileIntW(kSection, L"WindowHeight", 0, path.c_str());
    if (ww >= 200 && wh >= 150 && ww <= 16384 && wh <= 16384) {  // anything else: the default
        o.windowX = GetPrivateProfileIntW(kSection, L"WindowX", 0, path.c_str());
        o.windowY = GetPrivateProfileIntW(kSection, L"WindowY", 0, path.c_str());
        o.windowWidth = ww;
        o.windowHeight = wh;
        o.windowMaximized = ReadBool(L"WindowMaximized", false);
    }
    Log(L"Settings loaded from %s", SettingsFilePath().c_str());
}

void SaveSettings(const Options& o) {
    // Written to a copy first, which then replaces the file in one step, so a
    // crash or power cut mid-save never leaves a half-written file.
    const std::wstring path = SettingsFilePath();
    const std::wstring temp = path + L".tmp";
    if (!CopyFileW(path.c_str(), temp.c_str(), FALSE)) {
        // No file yet. Start it as UTF-16 so device names in any language survive.
        HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            Log(L"Could not save the settings to %s", path.c_str());
            return;
        }
        const wchar_t header[] = L"\xFEFF; Lagless Lumo settings. Delete this file to reset.\r\n";
        DWORD written = 0;
        WriteFile(file, header, static_cast<DWORD>(sizeof(header) - sizeof(wchar_t)), &written,
                  nullptr);
        CloseHandle(file);
    }

    auto write = [&](const wchar_t* key, const std::wstring& value) {
        return WritePrivateProfileStringW(kSection, key, value.c_str(), temp.c_str()) != FALSE;
    };
    auto flag = [](bool b) { return std::wstring(b ? L"1" : L"0"); };
    auto number = [](int n) { return std::to_wstring(n); };

    bool ok = write(L"Device", o.deviceName);
    ok = write(L"Resolution", number(o.width) + L"x" + number(o.height)) && ok;
    ok = write(L"Fps", number(o.fps)) && ok;
    ok = write(L"Format", PixelFormatName(o.format)) && ok;
    ok = write(L"Sound", flag(o.audio)) && ok;
    ok = write(L"SoundInput", o.audioDeviceName) && ok;
    ok = write(L"Muted", flag(o.muted)) && ok;
    ok = write(L"Vsync", flag(o.vsync)) && ok;
    ok = write(L"FullRange", flag(o.fullRange)) && ok;
    ok = write(L"StartFullscreen", flag(o.fullscreen)) && ok;
    ok = write(L"ShowStats", flag(o.showStats)) && ok;
    ok = write(L"PresentJustInTime", flag(o.justInTime)) && ok;
    ok = write(L"Upscaler", UpscalerIniName(o.upscaler)) && ok;
    ok = write(L"SmoothMode", flag(o.smooth)) && ok;
    ok = write(L"SmoothLook", o.smoothFluid ? L"fluid" : L"clean") && ok;
    ok = write(L"SmoothMotion", o.smoothPrecise ? L"precise" : L"blocks") && ok;
    ok = write(L"SmoothTiming", o.smoothEven ? L"even" : L"steady") && ok;
    ok = write(L"Restore", flag(o.restore)) && ok;
    ok = write(L"Unstretch", flag(o.unstretch)) && ok;
    ok = write(L"Preset", o.preset) && ok;
    ok = write(L"SaveFolder", o.saveFolder) && ok;
    ok = write(L"RecordWhenMinimized", flag(o.recordWhenMinimized)) && ok;
    for (int i = 0; i < kHotkeyCount; ++i) {
        const auto action = static_cast<HotkeyAction>(i);
        ok = write(HotkeyIniName(action), HotkeyText(o.keys[static_cast<size_t>(i)])) && ok;
    }
    if (o.windowWidth > 0) {
        ok = write(L"WindowX", number(o.windowX)) && ok;
        ok = write(L"WindowY", number(o.windowY)) && ok;
        ok = write(L"WindowWidth", number(o.windowWidth)) && ok;
        ok = write(L"WindowHeight", number(o.windowHeight)) && ok;
        ok = write(L"WindowMaximized", flag(o.windowMaximized)) && ok;
    }
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, temp.c_str());  // flush the cache

    if (!ok || !MoveFileExW(temp.c_str(), path.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        Log(L"Could not save the settings to %s", path.c_str());
        DeleteFileW(temp.c_str());
    }
}

void ResetSettings() {
    DeleteFileW(SettingsFilePath().c_str());
}

}  // namespace lumo
