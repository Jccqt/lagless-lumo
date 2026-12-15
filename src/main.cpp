// Lagless Lumo: a simple, low-latency viewer for HDMI capture cards.
#include <windows.h>
#include <mfapi.h>

#include <string>

#include "app.h"
#include "device_info.h"
#include "log.h"
#include "options.h"
#include "video_capture.h"

namespace {

// Without this, Windows may stretch the window on high-DPI screens,
// which blurs the picture.
void EnableDpiAwareness() {
    using SetContextFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    auto setContext = reinterpret_cast<SetContextFn>(
        reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
    if (setContext) {
        setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    } else {
        SetProcessDPIAware();
    }
}

void PrintDeviceList() {
    std::wstring out = L"\nVideo capture devices:\n";
    const auto videos = lumo::EnumerateVideoDevices();
    if (videos.empty()) out += L"  (none found)\n";
    const int chosen = lumo::ChooseVideoDevice(videos, -1, L"");
    for (const auto& v : videos) {
        out += L"  [" + std::to_wstring(v.index) + L"] " + v.name +
               (v.index == chosen ? L"   <- used by default\n" : L"\n");
        const auto formats = lumo::ListVideoFormats(v);
        for (const auto& f : formats) out += L"        " + f.Describe() + L"\n";
    }

    out += L"\nAudio inputs:\n";
    const auto audios = lumo::EnumerateAudioCaptureDevices();
    if (audios.empty()) out += L"  (none found)\n";
    const lumo::VideoDevice* chosenVideo =
        chosen >= 0 ? &videos[static_cast<size_t>(chosen)] : nullptr;
    const int chosenAudio = lumo::ChooseAudioDevice(audios, chosenVideo, L"");
    for (size_t i = 0; i < audios.size(); ++i) {
        out += L"  " + audios[i].name +
               (static_cast<int>(i) == chosenAudio ? L"   <- used by default\n" : L"\n");
    }
    out += L"\n";
    lumo::ConsolePrint(out);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    EnableDpiAwareness();
    lumo::LogInit();
    lumo::Log(L"Lagless Lumo %S", LUMO_VERSION);

    lumo::Options options;
    std::wstring error;
    if (!lumo::ParseOptions(options, error)) {
        lumo::ConsolePrint(error + L"\n\n" + lumo::HelpText());
        MessageBoxW(nullptr, (error + L"\n\nRun LaglessLumo.exe --help for the options.").c_str(),
                    L"Lagless Lumo", MB_OK | MB_ICONWARNING);
        lumo::LogShutdown();
        return 2;
    }
    if (options.help) {
        lumo::ConsolePrint(lumo::HelpText());
        lumo::LogShutdown();
        return 0;
    }

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(hr)) {
        lumo::Log(L"COM failed to start: %s", lumo::HrToString(hr).c_str());
        return 1;
    }
    hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) {
        lumo::Log(L"Media Foundation failed to start: %s", lumo::HrToString(hr).c_str());
        MessageBoxW(nullptr,
                    L"Media Foundation is not available. On Windows N editions, install the "
                    L"Media Feature Pack.",
                    L"Lagless Lumo", MB_OK | MB_ICONERROR);
        CoUninitialize();
        return 1;
    }

    int exitCode = 0;
    if (options.list) {
        PrintDeviceList();
    } else {
        lumo::App app(options);
        exitCode = app.Run();
    }

    MFShutdown();
    CoUninitialize();
    lumo::Log(L"Exiting.");
    lumo::LogShutdown();
    return exitCode;
}
