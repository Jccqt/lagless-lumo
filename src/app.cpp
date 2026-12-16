#include "app.h"

#include <avrt.h>
#include <mfapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdio>

#include "log.h"
#include "settings.h"

namespace lumo {
namespace {

constexpr wchar_t kWindowClass[] = L"LaglessLumoWindow";
constexpr wchar_t kAppName[] = L"Lagless Lumo";

// Settings menu commands. Lists use a base number plus their position.
enum : UINT {
    kCmdDevice = 1000,      // + device position (up to 999)
    kCmdFormatAuto = 2000,
    kCmdFormat = 2001,      // + format position (up to 998)
    kCmdSound = 3000,
    kCmdMute = 3001,
    kCmdSoundAuto = 3002,
    kCmdSoundInput = 3100,  // + input position (up to 899)
    kCmdVsync = 4000,
    kCmdFullRange,
    kCmdShowStats,
    kCmdFullscreen,
    kCmdStartFullscreen,
    kCmdReset,
};

constexpr int kDefaultWidth = 1920;
constexpr int kDefaultHeight = 1080;
constexpr int kDefaultFps = 60;

bool ToPixelFormat(const GUID& subtype, PixelFormat& format) {
    if (subtype == MFVideoFormat_NV12) format = PixelFormat::NV12;
    else if (subtype == MFVideoFormat_YUY2) format = PixelFormat::YUY2;
    else if (subtype == MFVideoFormat_MJPG) format = PixelFormat::MJPG;
    else if (subtype == MFVideoFormat_RGB24) format = PixelFormat::RGB24;
    else return false;
    return true;
}

bool SameFormat(const VideoFormat& a, const VideoFormat& b) {
    return a.subtype == b.subtype && a.width == b.width && a.height == b.height &&
           a.fpsNum * static_cast<uint64_t>(b.fpsDen) == b.fpsNum * static_cast<uint64_t>(a.fpsDen);
}

std::wstring FormatLabel(const VideoFormat& f) {
    wchar_t text[128];
    _snwprintf_s(text, _countof(text), _TRUNCATE, L"%ux%u  %.0f fps  %s%s", f.width, f.height,
                 f.Fps(), SubtypeName(f.subtype).c_str(),
                 f.subtype == MFVideoFormat_MJPG    ? L"  (compressed, adds delay)"
                 : f.subtype == MFVideoFormat_RGB24 ? L"  (converted, adds delay)"
                                                    : L"");
    return text;
}

}  // namespace

void DelayStats::Add(const double stages[kStageCount]) {
    double total = 0.0;
    for (int i = 0; i < kStageCount; ++i) {
        total += stages[i];
        stageSum[i] += stages[i];
        stageMax[i] = std::max(stageMax[i], stages[i]);
    }
    if (frames == 0 || total > totalMax) {
        totalMax = total;
        for (int i = 0; i < kStageCount; ++i) slowest[i] = stages[i];
    }
    totalSum += total;
    frames++;
    if (total > 1.0) overOneMs++;
    const int bin = std::min(kBins - 1, static_cast<int>(total / kBinMs));
    if (histogram[bin] < 0xFFFF) histogram[bin]++;
}

double DelayStats::Percentile(double share) const {
    if (frames == 0) return 0.0;
    const double wanted = share * frames;
    uint32_t seen = 0;
    for (int i = 0; i < kBins; ++i) {
        seen += histogram[i];
        if (seen >= wanted) return (i + 1) * kBinMs;  // the top of this bin
    }
    return totalMax;
}

App::App(const Options& options, const Options& saved) : options_(options), saved_(saved) {
    QueryPerformanceFrequency(&qpcFrequency_);
}

App::~App() {
    StopRenderThread();
    StopDevices();
    renderer_.Shutdown();
    if (stopEvent_) CloseHandle(stopEvent_);
    if (wakeEvent_) CloseHandle(wakeEvent_);
    if (hwnd_) DestroyWindow(hwnd_);
}

void App::ShowError(const std::wstring& text) {
    Log(L"%s", text.c_str());
    std::wstring body = text + L"\n\nDetails are in the log file:\n" + LogFilePath();
    MessageBoxW(hwnd_, body.c_str(), kAppName, MB_OK | MB_ICONERROR);
}

int App::Run() {
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    wakeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!stopEvent_ || !wakeEvent_ || !CreateMainWindow()) {
        ShowError(L"Could not create the window.");
        return 1;
    }
    if (!renderer_.Init(hwnd_)) {
        ShowError(L"Could not start Direct3D 11. Please update your graphics driver.");
        return 1;
    }
    renderer_.SetVsync(options_.vsync);
    renderer_.SetFullRange(options_.fullRange);

    // If the card cannot be opened, the error is shown and the window stays
    // open, so another device or format can be picked in the settings menu.
    StartDevices();

    ShowWindow(hwnd_, SW_SHOW);
    if (options_.fullscreen) ToggleFullscreen();

    if (!StartRenderThread()) {
        ShowError(L"Could not start the render thread.");
        return 1;
    }

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    titleStart_ = now.QuadPart;
    SetTimer(hwnd_, 1, 1000, nullptr);  // title-bar stats

    MSG msg;
    while (!quitPosted_ && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    KillTimer(hwnd_, 1);
    StopRenderThread();
    StopDevices();
    return 0;
}

bool App::CreateMainWindow() {
    HINSTANCE instance = GetModuleHandleW(nullptr);

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = &App::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc)) return false;

    // A 1280x720 picture area, centered on the main screen.
    const DWORD style = WS_OVERLAPPEDWINDOW;
    RECT rc = {0, 0, 1280, 720};
    AdjustWindowRect(&rc, style, FALSE);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    const int x = std::max(0, (GetSystemMetrics(SM_CXSCREEN) - w) / 2);
    const int y = std::max(0, (GetSystemMetrics(SM_CYSCREEN) - h) / 2);

    hwnd_ = CreateWindowExW(0, kWindowClass, kAppName, style, x, y, w, h, nullptr, nullptr,
                            instance, this);
    return hwnd_ != nullptr;
}

bool App::StartDevices() {
    const auto videoDevices = EnumerateVideoDevices();
    if (videoDevices.empty()) {
        ShowError(L"No video capture device was found.\n\nCheck that the capture card is "
                  L"plugged into a USB 3 port and shows up in the Windows Camera app.");
        return false;
    }
    for (const auto& d : videoDevices) {
        Log(L"Video device %d: %s", d.index, d.name.c_str());
    }

    int videoIndex = ChooseVideoDevice(videoDevices, options_.deviceIndex, options_.deviceName);
    if (videoIndex < 0 && options_.deviceFromSettings) {
        // The saved device is not plugged in: use the best one there is.
        Log(L"The saved video device \"%s\" was not found; choosing one automatically.",
            options_.deviceName.c_str());
        videoIndex = ChooseVideoDevice(videoDevices, -1, L"");
    }
    if (videoIndex < 0) {
        ShowError(L"The video device you asked for was not found. Run LaglessLumo.exe --list "
                  L"to see the devices.");
        return false;
    }
    video_ = videoDevices[static_cast<size_t>(videoIndex)];
    videoName_ = video_.name;
    Log(L"Using video device %d: %s", video_.index, video_.name.c_str());

    if (!capture_.Open(video_, options_)) {
        ShowError(L"Could not open \"" + video_.name +
                  L"\".\n\nAnother app (OBS, Discord, the Camera app, a browser) may be using it. "
                  L"Close it and try again.");
        return false;
    }
    if (!capture_.Start()) {
        ShowError(L"Could not start capturing.");
        return false;
    }
    captureRunning_ = true;
    StartAudio();
    return true;
}

void App::StartAudio() {
    if (!options_.audio || !captureRunning_) return;
    const auto audioDevices = EnumerateAudioCaptureDevices();
    for (const auto& a : audioDevices) Log(L"Audio input: %s", a.name.c_str());
    const int audioIndex = ChooseAudioDevice(audioDevices, &video_, options_.audioDeviceName);
    if (audioIndex >= 0) {
        audio_.Start(audioDevices[static_cast<size_t>(audioIndex)]);
    } else if (!options_.audioDeviceName.empty()) {
        Log(L"Audio: no input matches \"%s\". Run with --list to see inputs.",
            options_.audioDeviceName.c_str());
    } else {
        Log(L"Audio: could not find the capture card's audio input. Use --audio \"name\" "
            L"to pick one from --list.");
    }
}

void App::StopDevices() {
    audio_.Stop();
    capture_.Stop();
    captureRunning_ = false;
}

// Reopens the capture card with the current options, for example after a
// different device or format was picked in the settings menu.
void App::RestartDevices() {
    StopRenderThread();
    const bool muted = audio_.Muted();
    StopDevices();
    StartDevices();  // shows its own error; the window stays open either way
    audio_.SetMuted(muted);
    StartRenderThread();
    UpdateTitle();
}

bool App::StartRenderThread() {
    if (renderThread_) return true;
    ResetEvent(stopEvent_);
    renderThread_ = CreateThread(nullptr, 0, &App::RenderThreadProc, this, 0, nullptr);
    return renderThread_ != nullptr;
}

void App::StopRenderThread() {
    if (!renderThread_) return;
    SetEvent(stopEvent_);
    // Keep handling window messages while waiting: Windows may need this
    // thread to answer the render thread's swap chain calls.
    for (;;) {
        DWORD r = MsgWaitForMultipleObjects(1, &renderThread_, FALSE, 5000, QS_ALLINPUT);
        if (r == WAIT_OBJECT_0) break;
        if (r == WAIT_OBJECT_0 + 1) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    quitPosted_ = true;
                    continue;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            continue;
        }
        Log(L"The render thread did not stop in time.");
        break;
    }
    CloseHandle(renderThread_);
    renderThread_ = nullptr;
}

void App::WakeRenderThread() {
    if (wakeEvent_) SetEvent(wakeEvent_);
}

DWORD WINAPI App::RenderThreadProc(void* param) {
    // Drawing is as time-critical as capturing.
    DWORD taskIndex = 0;
    HANDLE task = AvSetMmThreadCharacteristicsW(L"Games", &taskIndex);
    if (task) AvSetMmThreadPriority(task, AVRT_PRIORITY_HIGH);
    else SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    static_cast<App*>(param)->RenderLoop();
    if (task) AvRevertMmThreadCharacteristics(task);
    return 0;
}

// Waits for a new frame and for room in the swap chain at the same time. A
// new frame is copied to the GPU the moment it arrives, even while the swap
// chain is still busy, and shown as soon as the swap chain has room. A
// frame never waits behind another: a newer one replaces it.
void App::RenderLoop() {
    const HANDLE frameEvent = captureRunning_ ? capture_.FrameEvent() : nullptr;
    const HANDLE swapEvent = renderer_.FrameLatencyWaitable();
    const double toMs = 1000.0 / static_cast<double>(qpcFrequency_.QuadPart);

    bool swapReady = false;
    bool redraw = true;
    bool pending = false;
    LONGLONG arrival = 0, taken = 0, uploaded = 0;
    Microsoft::WRL::ComPtr<IMFSample> retired;  // released at the end of each pass
    renderer_.Resize();

    for (;;) {
        HANDLE handles[4];
        DWORD count = 0;
        handles[count++] = stopEvent_;
        handles[count++] = wakeEvent_;
        const DWORD frameIndex = frameEvent ? count : MAXDWORD;
        if (frameEvent) handles[count++] = frameEvent;
        const DWORD swapIndex = (!swapReady && swapEvent) ? count : MAXDWORD;
        if (swapIndex != MAXDWORD) handles[count++] = swapEvent;

        const DWORD r = WaitForMultipleObjects(count, handles, FALSE, INFINITE);
        if (r == WAIT_FAILED) {
            Log(L"The render thread could not wait: error %lu.", GetLastError());
            break;
        }
        const DWORD index = r - WAIT_OBJECT_0;
        if (index == 0) break;

        // Claim whatever else is already signaled, without waiting.
        bool gotFrame = index == frameIndex;
        bool gotSwap = index == swapIndex;
        if (!gotFrame && frameEvent && WaitForSingleObject(frameEvent, 0) == WAIT_OBJECT_0) {
            gotFrame = true;
        }
        if (!gotSwap && swapIndex != MAXDWORD && WaitForSingleObject(swapEvent, 0) == WAIT_OBJECT_0) {
            gotSwap = true;
        }
        if (gotSwap) swapReady = true;
        if (index == 1) {
            renderer_.Resize();  // does nothing if the size is unchanged
            redraw = true;
        }

        if (gotFrame) {
            CapturedFrame frame;
            if (capture_.TakeLatest(frame)) {
                LARGE_INTEGER t;
                QueryPerformanceCounter(&t);
                const LONGLONG takenNow = t.QuadPart;
                if (renderer_.UploadFrame(frame)) {
                    QueryPerformanceCounter(&t);
                    if (pending) framesOverwritten_++;  // the screen never showed it
                    pending = true;
                    arrival = frame.arrivalQpc;
                    taken = takenNow;
                    uploaded = t.QuadPart;
                }
                // The frame is on the GPU now. Handing its buffer back to Media
                // Foundation waits until after it is shown, so that work never
                // sits between the copy and the present.
                retired = std::move(frame.sample);
            }
        }

        if (swapReady && (pending || redraw)) {
            LARGE_INTEGER start, end;
            QueryPerformanceCounter(&start);
            if (!renderer_.Present()) {
                PostMessageW(hwnd_, WM_APP + 1, 0, 0);  // tell the window thread
                break;
            }
            QueryPerformanceCounter(&end);
            if (pending) {
                const double stages[kStageCount] = {
                    (taken - arrival) * toMs, (uploaded - taken) * toMs,
                    (start.QuadPart - uploaded) * toMs, (end.QuadPart - start.QuadPart) * toMs};
                std::lock_guard<std::mutex> lock(statsMutex_);
                titleStats_.Add(stages);
                logStats_.Add(stages);
            }
            swapReady = false;
            pending = false;
            redraw = false;
        }
        retired.Reset();
    }
}

void App::ShowSettingsMenu(POINT pt) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    auto check = [](bool on) -> UINT { return on ? MF_CHECKED : MF_UNCHECKED; };

    // Video device
    menuVideoDevices_ = EnumerateVideoDevices();
    HMENU devices = CreatePopupMenu();
    for (size_t i = 0; i < menuVideoDevices_.size() && i < 999; ++i) {
        const VideoDevice& d = menuVideoDevices_[i];
        AppendMenuW(devices, MF_STRING | check(captureRunning_ && d.index == video_.index),
                    kCmdDevice + i, d.name.c_str());
    }
    if (menuVideoDevices_.empty()) AppendMenuW(devices, MF_STRING | MF_GRAYED, 0, L"(none found)");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(devices), L"Video device");

    // Capture format: every format the card offers, in its own order.
    menuFormats_.clear();
    HMENU formats = CreatePopupMenu();
    const bool automatic = options_.format == PixelFormat::Auto &&
                           options_.width == kDefaultWidth && options_.height == kDefaultHeight &&
                           options_.fps == kDefaultFps;
    std::wstring autoLabel = L"Automatic (1080p60, uncompressed)";
    if (captureRunning_) autoLabel += L"  -  now " + FormatLabel(capture_.NativeFormat());
    AppendMenuW(formats, MF_STRING | check(automatic), kCmdFormatAuto, autoLabel.c_str());
    AppendMenuW(formats, MF_SEPARATOR, 0, nullptr);
    if (captureRunning_) {
        for (const VideoFormat& f : capture_.Formats()) {
            PixelFormat pf;
            if (!ToPixelFormat(f.subtype, pf) || menuFormats_.size() >= 998) continue;
            bool duplicate = false;
            for (const auto& seen : menuFormats_) duplicate = duplicate || SameFormat(seen, f);
            if (duplicate) continue;
            AppendMenuW(formats,
                        MF_STRING | check(!automatic && SameFormat(f, capture_.NativeFormat())),
                        kCmdFormat + menuFormats_.size(), FormatLabel(f).c_str());
            menuFormats_.push_back(f);
        }
    }
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(formats), L"Capture format");

    // Sound
    menuAudioDevices_ = EnumerateAudioCaptureDevices();
    HMENU sound = CreatePopupMenu();
    AppendMenuW(sound, MF_STRING | check(options_.audio), kCmdSound, L"Play sound");
    AppendMenuW(sound, MF_STRING | check(audio_.Muted()) | (audio_.Running() ? 0 : MF_GRAYED),
                kCmdMute, L"Mute\tM");
    AppendMenuW(sound, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(sound, MF_STRING | check(options_.audioDeviceName.empty()), kCmdSoundAuto,
                L"Automatic (the card's own input)");
    for (size_t i = 0; i < menuAudioDevices_.size() && i < 899; ++i) {
        const AudioDevice& a = menuAudioDevices_[i];
        AppendMenuW(sound, MF_STRING | check(a.name == options_.audioDeviceName),
                    kCmdSoundInput + i, a.name.c_str());
    }
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sound), L"Sound");

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | check(renderer_.Vsync()), kCmdVsync,
                L"Vsync (smoother, about one frame more delay)\tV");
    AppendMenuW(menu, MF_STRING | check(renderer_.FullRange()), kCmdFullRange,
                L"Full color range (PC levels)\tR");
    AppendMenuW(menu, MF_STRING | check(options_.showStats), kCmdShowStats,
                L"Show stats in the title bar\tI");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | check(fullscreen_), kCmdFullscreen, L"Fullscreen\tF11");
    AppendMenuW(menu, MF_STRING | check(options_.fullscreen), kCmdStartFullscreen,
                L"Start in fullscreen");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdReset, L"Reset all settings");

    // The menu runs on this thread; the picture keeps playing on the render thread.
    const UINT command = static_cast<UINT>(TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, hwnd_, nullptr));
    DestroyMenu(menu);  // also destroys the submenus
    if (command) HandleMenuCommand(command);
}

void App::HandleMenuCommand(UINT command) {
    if (command >= kCmdDevice && command < kCmdDevice + menuVideoDevices_.size()) {
        const VideoDevice& d = menuVideoDevices_[command - kCmdDevice];
        if (captureRunning_ && d.index == video_.index) return;
        options_.deviceIndex = d.index;  // exact device for this run
        options_.deviceName = d.name;
        options_.deviceFromSettings = false;
        saved_.deviceName = d.name;  // found again by name next time
        saved_.deviceFromSettings = true;
        SaveSettings(saved_);
        Log(L"Settings: video device \"%s\".", d.name.c_str());
        RestartDevices();
    } else if (command == kCmdFormatAuto) {
        for (Options* o : {&options_, &saved_}) {
            o->format = PixelFormat::Auto;
            o->width = kDefaultWidth;
            o->height = kDefaultHeight;
            o->fps = kDefaultFps;
        }
        SaveSettings(saved_);
        Log(L"Settings: automatic capture format.");
        RestartDevices();
    } else if (command >= kCmdFormat && command < kCmdFormat + menuFormats_.size()) {
        const VideoFormat& f = menuFormats_[command - kCmdFormat];
        for (Options* o : {&options_, &saved_}) {
            ToPixelFormat(f.subtype, o->format);
            o->width = static_cast<int>(f.width);
            o->height = static_cast<int>(f.height);
            o->fps = static_cast<int>(f.Fps() + 0.5);
        }
        SaveSettings(saved_);
        Log(L"Settings: capture format %s.", f.Describe().c_str());
        RestartDevices();
    } else if (command == kCmdSound) {
        options_.audio = saved_.audio = !options_.audio;
        SaveSettings(saved_);
        Log(L"Settings: sound %s.", options_.audio ? L"on" : L"off");
        audio_.Stop();
        StartAudio();
        UpdateTitle();
    } else if (command == kCmdMute) {
        audio_.SetMuted(!audio_.Muted());
        UpdateTitle();
    } else if (command == kCmdSoundAuto ||
               (command >= kCmdSoundInput && command < kCmdSoundInput + menuAudioDevices_.size())) {
        const std::wstring name =
            command == kCmdSoundAuto ? L"" : menuAudioDevices_[command - kCmdSoundInput].name;
        options_.audioDeviceName = saved_.audioDeviceName = name;
        options_.audio = saved_.audio = true;
        SaveSettings(saved_);
        Log(L"Settings: sound input %s.", name.empty() ? L"automatic" : name.c_str());
        audio_.Stop();
        StartAudio();
        UpdateTitle();
    } else if (command == kCmdVsync) {
        SetVsync(!renderer_.Vsync());
    } else if (command == kCmdFullRange) {
        SetFullRange(!renderer_.FullRange());
    } else if (command == kCmdShowStats) {
        SetShowStats(!options_.showStats);
    } else if (command == kCmdFullscreen) {
        ToggleFullscreen();
    } else if (command == kCmdStartFullscreen) {
        options_.fullscreen = saved_.fullscreen = !options_.fullscreen;
        SaveSettings(saved_);
    } else if (command == kCmdReset) {
        if (MessageBoxW(hwnd_, L"Reset all settings to their defaults?", kAppName,
                        MB_YESNO | MB_ICONQUESTION) != IDYES) {
            return;
        }
        ResetSettings();
        saved_ = Options{};
        options_ = Options{};
        renderer_.SetVsync(options_.vsync);
        renderer_.SetFullRange(options_.fullRange);
        Log(L"Settings reset to defaults.");
        RestartDevices();
    }
}

// The keys and the menu share these, so both save the choice.
void App::SetVsync(bool on) {
    renderer_.SetVsync(on);
    options_.vsync = saved_.vsync = on;
    SaveSettings(saved_);
    Log(L"Vsync %s.", on ? L"on" : L"off");
    UpdateTitle();
}

void App::SetFullRange(bool on) {
    renderer_.SetFullRange(on);
    WakeRenderThread();  // redraw with the new colors
    options_.fullRange = saved_.fullRange = on;
    SaveSettings(saved_);
    Log(L"Color range: %s.", on ? L"full" : L"limited");
    UpdateTitle();
}

void App::SetShowStats(bool on) {
    options_.showStats = saved_.showStats = on;
    SaveSettings(saved_);
    UpdateTitle();
}

void App::UpdateTitle() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const double seconds =
        static_cast<double>(now.QuadPart - titleStart_) / static_cast<double>(qpcFrequency_.QuadPart);
    if (seconds <= 0.0) return;

    DelayStats stats;
    {
        std::lock_guard<std::mutex> lock(statsMutex_);
        stats = titleStats_;
        titleStats_ = DelayStats{};
    }
    const uint64_t skippedNow = capture_.FramesReplaced() + framesOverwritten_.load();
    const uint64_t captured = capture_.FramesCaptured() - titleCapturedStart_;
    const uint64_t skipped = skippedNow - titleSkippedStart_;
    const double avgMs = stats.frames ? stats.totalSum / stats.frames : 0.0;

    wchar_t title[512];
    if (!options_.showStats) {
        _snwprintf_s(title, _countof(title), _TRUNCATE, L"%s", kAppName);
    } else if (!captureRunning_) {
        _snwprintf_s(title, _countof(title), _TRUNCATE, L"%s  |  no video  |  right-click for settings", kAppName);
    } else if (!capture_.Connected()) {
        _snwprintf_s(title, _countof(title), _TRUNCATE,
                     L"%s  |  %s disconnected, reconnecting...", kAppName, videoName_.c_str());
    } else {
        const VideoFormat& f = capture_.NativeFormat();
        _snwprintf_s(
            title, _countof(title), _TRUNCATE,
            L"%s  |  %ux%u %s %.0f Hz  |  in %.0f fps, shown %.0f fps, skipped %llu  |  "
            L"in-app delay %.1f ms (max %.1f)  |  vsync %s  |  %s range%s",
            kAppName, f.width, f.height, SubtypeName(f.subtype).c_str(), f.Fps(),
            captured / seconds, stats.frames / seconds, static_cast<unsigned long long>(skipped),
            avgMs, stats.totalMax, renderer_.Vsync() ? L"on" : L"off",
            renderer_.FullRange() ? L"full" : L"limited",
            !audio_.Running() ? L"  |  no audio" : (audio_.Muted() ? L"  |  muted" : L""));
    }
    SetWindowTextW(hwnd_, title);

    titleStart_ = now.QuadPart;
    titleCapturedStart_ = capture_.FramesCaptured();
    titleSkippedStart_ = skippedNow;
}

// Writes where the delay went to the log, so a spike can be traced to the
// step that caused it.
void App::LogDelay() {
    DelayStats s;
    {
        std::lock_guard<std::mutex> lock(statsMutex_);
        s = logStats_;
        logStats_ = DelayStats{};
    }
    if (s.frames == 0) return;
    const double n = static_cast<double>(s.frames);
    Log(L"Delay, last 10 s: avg %.2f ms, worst 1%% %.2f ms, max %.2f ms, over 1 ms %u of %u "
        L"frames. Avg/max per step: "
        L"wake %.2f/%.2f, copy %.2f/%.2f, wait %.2f/%.2f, present %.2f/%.2f. Slowest frame: "
        L"wake %.2f, copy %.2f, wait %.2f, present %.2f.",
        s.totalSum / n, s.Percentile(0.99), s.totalMax, s.overOneMs, s.frames,
        s.stageSum[kStageWake] / n,
        s.stageMax[kStageWake], s.stageSum[kStageCopy] / n, s.stageMax[kStageCopy],
        s.stageSum[kStageWait] / n, s.stageMax[kStageWait], s.stageSum[kStagePresent] / n,
        s.stageMax[kStagePresent], s.slowest[kStageWake], s.slowest[kStageCopy],
        s.slowest[kStageWait], s.slowest[kStagePresent]);
}

void App::ToggleFullscreen() {
    if (!fullscreen_) {
        GetWindowPlacement(hwnd_, &windowedPlacement_);
        MONITORINFO mi = {sizeof(mi)};
        GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLongPtrW(hwnd_, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(hwnd_, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
        fullscreen_ = true;
    } else {
        SetWindowLongPtrW(hwnd_, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPlacement(hwnd_, &windowedPlacement_);
        SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER |
                         SWP_FRAMECHANGED);
        fullscreen_ = false;
    }
    WakeRenderThread();  // it resizes the swap chain to the new window size
}

LRESULT CALLBACK App::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    App* app = nullptr;
    if (msg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lp);
        app = static_cast<App*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        app->hwnd_ = hwnd;
    } else {
        app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (app) return app->HandleMessage(hwnd, msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT App::HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) WakeRenderThread();
            return 0;

        case WM_TIMER:
            UpdateTitle();
            if (++titleTicks_ % 10 == 0) LogDelay();
            return 0;

        case WM_APP + 1:  // the render thread stopped because the GPU failed
            ShowError(L"The graphics device stopped working.");
            PostQuitMessage(1);
            return 0;

        case WM_ERASEBKGND:
            return 1;  // Direct3D paints the whole window

        case WM_SETCURSOR:
            if (fullscreen_ && LOWORD(lp) == HTCLIENT) {
                SetCursor(nullptr);  // no mouse pointer over the game
                return TRUE;
            }
            break;

        case WM_CONTEXTMENU: {  // right-click, or the keyboard's menu key
            POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (pt.x != -1 || pt.y != -1) {
                // Right-clicks on the title bar keep the usual window menu.
                POINT client = pt;
                RECT rc = {};
                ScreenToClient(hwnd, &client);
                GetClientRect(hwnd, &rc);
                if (!PtInRect(&rc, client)) break;
            } else {
                RECT rc = {};
                GetClientRect(hwnd, &rc);
                pt = {rc.right / 2, rc.bottom / 2};
                ClientToScreen(hwnd, &pt);
            }
            ShowSettingsMenu(pt);
            return 0;
        }

        case WM_LBUTTONDBLCLK:
            ToggleFullscreen();
            return 0;

        case WM_SYSKEYDOWN:
            if (wp == VK_RETURN && (lp & (1 << 29))) {  // Alt+Enter
                ToggleFullscreen();
                return 0;
            }
            break;

        case WM_SYSCHAR:
            if (wp == VK_RETURN) return 0;  // no beep after Alt+Enter
            break;

        case WM_KEYDOWN:
            if (lp & (1 << 30)) return 0;  // ignore key repeat
            switch (wp) {
                case VK_F11: ToggleFullscreen(); return 0;
                case VK_ESCAPE:
                    if (fullscreen_) ToggleFullscreen();
                    return 0;
                case 'M':
                    audio_.SetMuted(!audio_.Muted());
                    Log(L"Audio %s.", audio_.Muted() ? L"muted" : L"unmuted");
                    UpdateTitle();
                    return 0;
                case 'V':
                    SetVsync(!renderer_.Vsync());
                    return 0;
                case 'R':
                    SetFullRange(!renderer_.FullRange());
                    return 0;
                case 'I':
                    SetShowStats(!options_.showStats);
                    return 0;
                case VK_TAB: {
                    RECT rc = {};
                    GetClientRect(hwnd, &rc);
                    POINT pt = {rc.right / 2, rc.bottom / 2};
                    ClientToScreen(hwnd, &pt);
                    ShowSettingsMenu(pt);
                    return 0;
                }
                default:
                    break;
            }
            break;

        case WM_CLOSE:
            PostQuitMessage(0);
            return 0;

        case WM_DESTROY:
            hwnd_ = nullptr;
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace lumo
