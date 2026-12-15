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
    Log(L"Settings loaded from %s", SettingsFilePath().c_str());
}

void SaveSettings(const Options& o) {
    const std::wstring path = SettingsFilePath();
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        // Start the file as UTF-16 so device names in any language survive.
        HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            const wchar_t header[] = L"\xFEFF; Lagless Lumo settings. Delete this file to reset.\r\n";
            DWORD written = 0;
            WriteFile(file, header, static_cast<DWORD>(sizeof(header) - sizeof(wchar_t)), &written,
                      nullptr);
            CloseHandle(file);
        }
    }

    auto write = [&](const wchar_t* key, const std::wstring& value) {
        return WritePrivateProfileStringW(kSection, key, value.c_str(), path.c_str()) != FALSE;
    };
    auto flag = [](bool b) { return std::wstring(b ? L"1" : L"0"); };

    bool ok = write(L"Device", o.deviceName);
    ok = write(L"Resolution", std::to_wstring(o.width) + L"x" + std::to_wstring(o.height)) && ok;
    ok = write(L"Fps", std::to_wstring(o.fps)) && ok;
    ok = write(L"Format", PixelFormatName(o.format)) && ok;
    ok = write(L"Sound", flag(o.audio)) && ok;
    ok = write(L"SoundInput", o.audioDeviceName) && ok;
    ok = write(L"Vsync", flag(o.vsync)) && ok;
    ok = write(L"FullRange", flag(o.fullRange)) && ok;
    ok = write(L"StartFullscreen", flag(o.fullscreen)) && ok;
    ok = write(L"ShowStats", flag(o.showStats)) && ok;
    if (!ok) Log(L"Could not save the settings to %s", path.c_str());
}

void ResetSettings() {
    DeleteFileW(SettingsFilePath().c_str());
}

}  // namespace lumo
