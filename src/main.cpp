// Lagless Lumo: a simple, low-latency viewer for HDMI capture cards.
#include <windows.h>
#include <mfapi.h>
#include <timeapi.h>

#include <string>

#include "app.h"
#include "crash_report.h"
#include "device_info.h"
#include "log.h"
#include "options.h"
#include "self_test.h"
#include "settings.h"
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

// Asks Windows to treat this process as time-critical: a higher priority
// class, no power throttling ("efficiency mode") when the window is in the
// background, and a 1 ms system timer. Each step is best effort.
void RaiseProcessPriority() {
    if (!SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS)) {
        lumo::Log(L"Could not raise the process priority.");
    }

#ifndef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
#define PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION 0x4
#endif
    PROCESS_POWER_THROTTLING_STATE throttling = {};
    throttling.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    throttling.ControlMask =
        PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    throttling.StateMask = 0;  // never throttle
    if (!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &throttling,
                               sizeof(throttling))) {
        // Older Windows 10 builds do not know the timer flag; try without it.
        throttling.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
        SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &throttling,
                              sizeof(throttling));
    }

    timeBeginPeriod(1);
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
    lumo::InstallCrashHandler();

    // Saved settings first, then the command line on top, for this run only.
    lumo::Options saved;
    lumo::LoadSettings(saved);
    lumo::Options options = saved;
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
    if (options.selfTest) {
        const int code = lumo::RunSelfTest(options.selfTestGpu);
        lumo::LogShutdown();
        return code;
    }

    if (!options.pictureIn.empty()) {
        const int code =
            lumo::RunOnPicture(options.pictureIn, options.pictureOut, options.pictureRestore);
        lumo::LogShutdown();
        return code;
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
        RaiseProcessPriority();
        // Run Media Foundation's own worker threads (where the card's frames
        // are read) under the Windows multimedia scheduler too.
        DWORD mfTask = 0;
        const bool mfMmcss = SUCCEEDED(MFRegisterPlatformWithMMCSS(L"Capture", &mfTask, 0));
        lumo::App app(options, saved);
        exitCode = app.Run();
        if (mfMmcss) MFUnregisterPlatformFromMMCSS();
        timeEndPeriod(1);
    }

    MFShutdown();
    CoUninitialize();
    lumo::Log(L"Exiting.");
    lumo::LogShutdown();
    return exitCode;
}
