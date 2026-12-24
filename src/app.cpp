#include "app.h"

#include <avrt.h>
#include <dwmapi.h>
#include <mfapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <memory>

#include "crash_report.h"
#include "paths.h"
#include "log.h"
#include "resource.h"
#include "settings.h"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace lumo {
namespace {

constexpr wchar_t kWindowClass[] = L"LaglessLumoWindow";
constexpr wchar_t kAppName[] = L"Lagless Lumo";

// Settings panel commands. Lists use a base number plus their position.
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
    kCmdJustInTime,
    kCmdSmooth,
    kCmdSmoothFluid,
    kCmdSmoothPrecise,
    kCmdRestore,
    kCmdSmoothEven,
    kCmdUnstretch,
    kCmdExpandDevice = 5000,  // open or close a list in the panel
    kCmdExpandFormat,
    kCmdExpandSound,
    kCmdExpandPreset,
    kCmdExpandUpscaler,
    kCmdExpandLast = kCmdExpandSound + 10,  // room for more lists
    kCmdKey = 6000,           // + hotkey action: wait for a new key
    kCmdResetKeys = 6100,
    kCmdPresetNone = 7000,
    kCmdPreset = 7001,        // + preset position
    kCmdUpscalerOff = 7500,
    kCmdUpscalerFsr1,
    kCmdUpscalerFsr1Sharp,
    kCmdScreenshot = 8000,
    kCmdRecord,
    kCmdMinimizePause,
    kCmdMinimizeKeep,
    kCmdPickFolder,
    kCmdDefaultFolder,
};

// Game presets: a quick way to pick vsync for a game. Fast games keep vsync
// off for the lowest delay; slower games turn it on to stop tearing.
struct GamePreset {
    const wchar_t* name;
    bool vsync;
};
const GamePreset kPresets[] = {
    {L"Mario Kart 8 Deluxe", false},
    {L"Super Smash Bros. Ultimate", false},
    {L"Splatoon 3", false},
    {L"Zelda: Breath of the Wild", true},
    {L"Zelda: Tears of the Kingdom", true},
    {L"Animal Crossing: New Horizons", true},
    {L"Pokemon Scarlet and Violet", true},
    {L"Super Mario Odyssey", true},
};

enum : UINT_PTR { kTimerTitle = 1, kTimerCursor = 2, kTimerToast = 3 };
// Posted to the window thread. A device or format change restarts capture
// from here, never from inside a click, so a second click during the
// restart can not start another restart in the middle of the first.
constexpr UINT kMsgGpuLost = WM_APP + 1;
constexpr UINT kMsgRestart = WM_APP + 2;
constexpr UINT kMsgSaved = WM_APP + 3;     // a screenshot or recording finished saving
constexpr UINT kSysCmdSettings = 0x1000;  // "Settings" in the window's system menu
constexpr UINT kCursorHideMs = 2500;      // in fullscreen the pointer hides this long after it stops

LONGLONG NowQpc() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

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

std::wstring FormatShort(const VideoFormat& f) {
    wchar_t text[96];
    _snwprintf_s(text, _countof(text), _TRUNCATE, L"%ux%u %.0f fps %s", f.width, f.height, f.Fps(),
                 SubtypeName(f.subtype).c_str());
    return text;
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

void DelayStats::Add(const double stages[kStageCount], bool screenKnown) {
    if (!screenKnown) screenUnknown++;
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
    justInTime_ = options_.justInTime;
    renderer_.SetFullRange(options_.fullRange);
    renderer_.SetUpscaler(options_.upscaler);
    smooth_ = options_.smooth;
    smoothEven_ = options_.smoothEven;
    renderer_.SetSmooth(options_.smooth);
    renderer_.SetSmoothFluid(options_.smoothFluid);
    renderer_.SetSmoothPrecise(options_.smoothPrecise);
    renderer_.SetRestore(options_.restore);
    renderer_.SetUnstretch(options_.unstretch);

    // Settings can also be opened from the window's system menu (Alt+Space).
    if (HMENU system = GetSystemMenu(hwnd_, FALSE)) {
        AppendMenuW(system, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(system, MF_STRING, kSysCmdSettings,
                    (L"Settings\t" + KeyText(HotkeyAction::Settings)).c_str());
    }

    if (TakeLastCrash()) {
        Log(L"The last run closed because of an error. Report: %s", CrashReportPath().c_str());
        lastRunCrashed_ = true;
    }

    // If the card cannot be opened, a message says so on screen and the window
    // stays open, so another device or format can be picked in the settings.
    StartDevices();
    audio_.SetMuted(options_.muted);  // as last left

    ShowWindow(hwnd_, saved_.windowWidth > 0 && saved_.windowMaximized ? SW_SHOWMAXIMIZED : SW_SHOW);
    if (options_.fullscreen) ToggleFullscreen();
    ui_.fullscreen = fullscreen_;
    PushOverlay();
    if (lastRunCrashed_) {
        ShowToast(L"Lagless Lumo closed because of an error last time. A report is in "
                  L"lagless-lumo-crash.txt next to the app.",
                  10000);
    } else if (fullscreen_ && !KeyText(HotkeyAction::Settings).empty()) {
        ShowToast(L"Press " + KeyText(HotkeyAction::Settings) + L" for settings. Esc leaves fullscreen.",
                  4000);
    }

    screenshot_.Start(hwnd_, kMsgSaved);
    audio_.SetRecorder(&recorder_);
    if (!StartRenderThread()) {
        ShowError(L"Could not start the render thread.");
        return 1;
    }

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    titleStart_ = now.QuadPart;
    SetTimer(hwnd_, kTimerTitle, 1000, nullptr);  // title-bar stats

    MSG msg;
    while (!quitPosted_ && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    KillTimer(hwnd_, kTimerTitle);
    KillTimer(hwnd_, kTimerCursor);
    KillTimer(hwnd_, kTimerToast);
    if (recorder_.Recording()) Log(L"Closing while recording: finishing the file first.");
    recorder_.Stop();  // a recording in progress is finished and saved
    StopRenderThread();
    screenshot_.Stop();
    SaveWindowPlacement();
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
    wc.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                             GetSystemMetrics(SM_CXICON),
                                             GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON),
                                               GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (!wc.hIcon) wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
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
    if (!hwnd_) return false;

    // The size and place it was last left at, if that is still on a screen.
    if (saved_.windowWidth > 0) {
        RECT last = {saved_.windowX, saved_.windowY, saved_.windowX + saved_.windowWidth,
                     saved_.windowY + saved_.windowHeight};
        if (MonitorFromRect(&last, MONITOR_DEFAULTTONULL)) {
            WINDOWPLACEMENT wp = {sizeof(wp)};
            GetWindowPlacement(hwnd_, &wp);
            wp.rcNormalPosition = last;
            wp.showCmd = SW_HIDE;  // shown later by Run
            SetWindowPlacement(hwnd_, &wp);
        }
    }
    return true;
}

// Remembers the window's size and place for next time.
void App::SaveWindowPlacement() {
    WINDOWPLACEMENT wp = {sizeof(wp)};
    if (fullscreen_) wp = windowedPlacement_;
    else if (!GetWindowPlacement(hwnd_, &wp)) return;
    const RECT& r = wp.rcNormalPosition;
    if (r.right - r.left < 200 || r.bottom - r.top < 150) return;
    const bool maximized = wp.showCmd == SW_SHOWMAXIMIZED || (wp.flags & WPF_RESTORETOMAXIMIZED);
    if (saved_.windowX == r.left && saved_.windowY == r.top &&
        saved_.windowWidth == r.right - r.left && saved_.windowHeight == r.bottom - r.top &&
        saved_.windowMaximized == maximized) {
        return;  // unchanged
    }
    saved_.windowX = r.left;
    saved_.windowY = r.top;
    saved_.windowWidth = r.right - r.left;
    saved_.windowHeight = r.bottom - r.top;
    saved_.windowMaximized = maximized;
    SaveSettings(saved_);
}

bool App::StartDevices() {
    SetVideoMessage(L"", L"");
    const auto videoDevices = EnumerateVideoDevices();
    if (videoDevices.empty()) {
        SetVideoMessage(L"No capture card found",
                        L"Plug the card into a USB 3 port and check that it shows up in the "
                        L"Windows Camera app. Then press Tab and pick it under Video device.");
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
        SetVideoMessage(L"That video device was not found",
                        L"Press Tab and pick one under Video device, or run "
                        L"LaglessLumo.exe --list to see them all.");
        return false;
    }
    video_ = videoDevices[static_cast<size_t>(videoIndex)];
    videoName_ = video_.name;
    Log(L"Using video device %d: %s", video_.index, video_.name.c_str());

    if (!capture_.Open(video_, options_)) {
        SetVideoMessage(L"Could not open " + video_.name,
                        L"Another app (OBS, Discord, the Camera app, a browser) may be using it. "
                        L"Close it, then press Tab and pick the device again.");
        return false;
    }
    if (!capture_.Start()) {
        SetVideoMessage(L"Could not start capturing", L"Details are in the log file:\n" +
                                                         LogFilePath());
        return false;
    }
    captureRunning_ = true;
    captureStartQpc_ = NowQpc();
    lastReopenQpc_ = 0;
    reopenCount_ = 0;
    formatWarned_ = false;
    fpsWarned_ = false;
    lowFpsSeconds_ = 0;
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
    if (restarting_) return;
    restarting_ = true;
    StopRenderThread();
    const bool muted = audio_.Muted();
    StopDevices();
    StartDevices();  // shows its own error; the window stays open either way
    audio_.SetMuted(muted);
    StartRenderThread();
    restarting_ = false;
    UpdateTitle();
    RefreshPanel();
}

void App::RequestRestart() {
    if (restartPosted_) return;
    restartPosted_ = true;
    PostMessageW(hwnd_, kMsgRestart, 0, 0);
}

bool App::StartRenderThread() {
    if (renderThread_) return true;
    ResetEvent(stopEvent_);
    renderThread_ = CreateThread(nullptr, 0, &App::RenderThreadProc, this, 0, nullptr);
    return renderThread_ != nullptr;
}

void App::StopRenderThread() {
    // A local copy: nothing that runs while waiting may swap the handle out.
    const HANDLE thread = renderThread_;
    if (!thread) return;
    SetEvent(stopEvent_);
    // Keep handling window messages while waiting: Windows may need this
    // thread to answer the render thread's swap chain calls. Clicks and keys
    // that arrive meanwhile are dropped, so none of them can start work
    // that needs the render thread (such as a second restart).
    for (;;) {
        DWORD r = MsgWaitForMultipleObjects(1, &thread, FALSE, 5000, QS_ALLINPUT);
        if (r == WAIT_OBJECT_0) break;
        if (r == WAIT_OBJECT_0 + 1) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    quitPosted_ = true;
                    continue;
                }
                const bool input = (msg.message >= WM_KEYFIRST && msg.message <= WM_KEYLAST) ||
                                   (msg.message >= WM_MOUSEFIRST && msg.message <= WM_MOUSELAST);
                if (input) continue;
                if (msg.message == kMsgRestart) {  // handled once this wait is over
                    restartPosted_ = false;
                    RequestRestart();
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
    CloseHandle(thread);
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

    // "Present just before refresh": with vsync on, a ready frame is held
    // until a small margin before the next screen refresh, so a newer frame
    // that arrives in the meantime can still take its place. The margin grows
    // when a frame misses its refresh and slowly shrinks while none do.
    HANDLE holdTimer = CreateWaitableTimerExW(nullptr, nullptr,
                                              CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                              TIMER_ALL_ACCESS);
    if (!holdTimer) holdTimer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    bool holding = false;
    LONGLONG holdUntil = 0, holdVblank = 0, holdPeriod = 0;
    double marginMs = 2.0;
    int goodFrames = 0;
    auto stopHolding = [&] {
        if (holding && holdTimer) CancelWaitableTimer(holdTimer);
        holding = false;
    };
    bool pending = false;
    LONGLONG arrival = 0, taken = 0, uploaded = 0;
    // Smooth mode (see frame_gen_logic.h).
    SmoothPacer steadyPacer;
    EvenPacer evenPacer;  // used instead when even timing is on
    bool evenTiming = smoothEven_.load();
    auto pacerHolding = [&] { return evenTiming ? evenPacer.Holding() : steadyPacer.Holding(); };
    auto pacerLocked = [&] { return evenTiming ? evenPacer.Locked() : steadyPacer.Locked(); };
    auto releasePacer = [&] {
        steadyPacer.Release();
        evenPacer.Release();
    };
    LumaGrid captureGrid, lastNewGrid;
    bool smoothWasOn = false;
    LONGLONG heldArrival = 0;     // arrival of the real frame waiting for its slot
    bool presentingHeld = false;  // the next present shows a real frame that waited
    bool presentingInBetween = false;  // the next present shows an in-between frame
    // The real frame's slot came before its in-between frame reached the
    // screen (vsync was still waiting): show the real one right after it.
    bool realQueued = false;
    // If the repeat that should carry a waiting real frame is late, show the
    // real frame anyway after 1.5 captures.
    const LONGLONG holdTimeout = qpcFrequency_.QuadPart * 25 / 1000;
    auto addSmooth = [&](bool isNew, bool inBetween, double holdMs) {
        std::lock_guard<std::mutex> lock(statsMutex_);
        for (SmoothStats* st : {&titleSmooth_, &logSmooth_}) {
            if (isNew) st->newFrames++;
            if (inBetween) st->inBetween++;
            if (holdMs >= 0.0) {
                st->held++;
                st->holdSum += holdMs;
                st->holdMax = std::max(st->holdMax, holdMs);
            }
        }
    };

    auto addDetect = [&](bool isNew, bool locked, double diff, bool made) {
        std::lock_guard<std::mutex> lock(statsMutex_);
        for (SmoothStats* st : {&titleSmooth_, &logSmooth_}) {
            st->captures++;
            if (!isNew) st->repeats++;
            if (locked) st->locked++;
            if (made) st->made++;
            (isNew ? st->newDiffSum : st->repeatDiffSum) += diff;
        }
    };

    Microsoft::WRL::ComPtr<IMFSample> retired;  // released at the end of each pass
    FrameFormat retiredFormat;
    LONGLONG retiredArrival = 0;

    // With vsync on, a shown frame's stats wait here until Windows says when
    // it reached the screen, which is after the next screen refresh.
    struct ScreenWait {
        bool active = false;
        double stages[kStageCount] = {};
        UINT presentId = 0;
        LONGLONG presentEnd = 0;
        int tries = 0;
        LONGLONG vblank = 0;  // the refresh a held frame aimed for, or 0
        LONGLONG period = 0;
    } screenWait;
    auto addStats = [&](const double stages[kStageCount], bool screenKnown) {
        std::lock_guard<std::mutex> lock(statsMutex_);
        titleStats_.Add(stages, screenKnown);
        logStats_.Add(stages, screenKnown);
    };
    // final: no more chances, so a frame Windows hasn't reported counts as unknown.
    auto resolveScreenWait = [&](bool final) {
        if (!screenWait.active) return;
        LONGLONG shown = 0;
        const Renderer::ShownResult r = renderer_.WhenShown(screenWait.presentId, shown);
        if (r == Renderer::ShownResult::NotYet && !final && ++screenWait.tries < 4) return;
        const bool known = r == Renderer::ShownResult::Shown;
        if (known) {
            screenWait.stages[kStageScreen] =
                std::max(0.0, static_cast<double>(shown - screenWait.presentEnd) * toMs);
            if (screenWait.vblank != 0) {
                const double periodMs = screenWait.period * toMs;
                if (shown > screenWait.vblank + screenWait.period / 2) {
                    // Missed the refresh it aimed for: hold less next time.
                    marginMs = std::min(marginMs + 0.5, periodMs / 2.0);
                    goodFrames = 0;
                    Log(L"Present timing: a frame missed its refresh; margin now %.1f ms.",
                        marginMs);
                } else if (++goodFrames >= 120) {
                    marginMs = std::max(0.5, marginMs - 0.1);
                    goodFrames = 0;
                }
            }
        }
        addStats(screenWait.stages, known);
        screenWait.active = false;
    };

    // The overlay (control bar, settings panel, message) as last handed over
    // by the window thread. It is copied only when it has changed.
    OverlayState overlay;
    uint32_t overlayVersion = 0;
    auto refreshOverlay = [&] {
        if (overlayVersion_.load() == overlayVersion) return;
        std::lock_guard<std::mutex> lock(overlayMutex_);
        overlay = sharedOverlay_;
        overlayVersion = overlayVersion_.load();
    };
    {
        std::lock_guard<std::mutex> lock(overlayMutex_);
        overlay = sharedOverlay_;
        overlayVersion = overlayVersion_.load();
    }

    renderer_.Resize();

    for (;;) {
        HANDLE handles[5];
        DWORD count = 0;
        handles[count++] = stopEvent_;
        handles[count++] = wakeEvent_;
        const DWORD frameIndex = frameEvent ? count : MAXDWORD;
        if (frameEvent) handles[count++] = frameEvent;
        const DWORD swapIndex = (!swapReady && swapEvent) ? count : MAXDWORD;
        if (swapIndex != MAXDWORD) handles[count++] = swapEvent;
        if (holding) handles[count++] = holdTimer;

        DWORD timeout = INFINITE;
        if (pacerHolding()) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            const LONGLONG left = heldArrival + holdTimeout - now.QuadPart;
            timeout = left <= 0 ? 0
                                : static_cast<DWORD>(left * 1000 / qpcFrequency_.QuadPart + 1);
        }
        const DWORD r = WaitForMultipleObjects(count, handles, FALSE, timeout);
        if (r == WAIT_FAILED) {
            Log(L"The render thread could not wait: error %lu.", GetLastError());
            break;
        }
        const DWORD index = r == WAIT_TIMEOUT ? 100 : r - WAIT_OBJECT_0;  // 100: no handle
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
        resolveScreenWait(false);
        if (index == 1) {
            renderer_.Resize();  // does nothing if the size is unchanged
            refreshOverlay();
            redraw = true;
        }

        // Smooth mode turned on or off, or its timing changed: start fresh.
        const bool smoothOn = smooth_.load();
        const bool evenNow = smoothEven_.load();
        if (smoothOn != smoothWasOn || evenNow != evenTiming) {
            steadyPacer.Reset();
            evenPacer.Reset();
            evenTiming = evenNow;
            lastNewGrid = LumaGrid{};
            renderer_.ForgetSmooth();
            presentingHeld = false;
            presentingInBetween = false;
            realQueued = false;
            redraw = true;
            smoothWasOn = smoothOn;
        }
        if (smoothOn && pacerHolding()) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            if (now.QuadPart - heldArrival >= holdTimeout) {
                releasePacer();
                realQueued = false;
                renderer_.ShowInBetween(false);  // the real frame is already on the GPU
                if (pending) framesOverwritten_++;
                pending = true;
                // The wait is counted in Smooth mode's own figures, not in
                // the app's delay steps.
                arrival = taken = uploaded = now.QuadPart;
                presentingHeld = true;
                presentingInBetween = false;
            }
        }

        if (gotFrame) {
            CapturedFrame frame;
            if (capture_.TakeLatest(frame)) {
                LARGE_INTEGER t;
                QueryPerformanceCounter(&t);
                const LONGLONG takenNow = t.QuadPart;
                // An in-between frame still waiting for the screen.
                const bool inBetweenWaiting = smoothOn && presentingInBetween && pending;
                if (renderer_.UploadFrame(frame, smoothOn ? &captureGrid : nullptr)) {
                    QueryPerformanceCounter(&t);
                    bool deferred = false;
                    const LONGLONG keptStamps[3] = {arrival, taken, uploaded};
                    arrival = frame.arrivalQpc;
                    taken = takenNow;
                    uploaded = t.QuadPart;

                    if (smoothOn) {
                        // Is it a new real frame or the card repeating the last one?
                        const LumaDiff diff = CompareLuma(lastNewGrid, captureGrid);
                        const bool isNew = evenTiming ? evenPacer.IsNew(diff) : !IsRepeat(diff);
                        const bool wasHolding = pacerHolding();
                        const double arrivalMs = static_cast<double>(frame.arrivalQpc) * toMs;
                        const SmoothAction action =
                            evenTiming ? evenPacer.OnCapture(isNew, evenPacer.IsCut(), arrivalMs)
                                       : steadyPacer.OnCapture(isNew, IsSceneCut(diff), arrivalMs);
                        bool inBetween = false;
                        if (isNew) {
                            std::swap(lastNewGrid, captureGrid);
                            inBetween = renderer_.PrepareSmooth(action == SmoothAction::ShowInBetween);
                            if (action == SmoothAction::ShowInBetween && !inBetween) releasePacer();
                            QueryPerformanceCounter(&t);
                            uploaded = t.QuadPart;  // making the in-between frame counts as copy time
                        }
                        if (!isNew && wasHolding && inBetweenWaiting) {
                            // Keep the in-between frame; the real one follows it.
                            deferred = true;
                            realQueued = true;
                            arrival = keptStamps[0];  // the stamps stay the in-between frame's
                            taken = keptStamps[1];
                            uploaded = keptStamps[2];
                        } else {
                            renderer_.ShowInBetween(inBetween);
                            presentingInBetween = inBetween;
                            realQueued = false;
                            // The repeat right after an in-between frame shows the
                            // real frame, which waited for this slot.
                            presentingHeld = wasHolding && !isNew;
                            if (inBetween) heldArrival = frame.arrivalQpc;
                            else if (!presentingHeld) heldArrival = 0;
                        }
                        addSmooth(isNew, false, -1.0);
                        addDetect(isNew, pacerLocked(), diff.valid ? diff.mean : 0.0, inBetween);
                    }
                    if (!deferred) {
                        if (pending) framesOverwritten_++;  // the screen never showed it
                        pending = true;
                    }
                }
                // The frame is on the GPU now. Handing its buffer back to Media
                // Foundation waits until after it is shown, so that work never
                // sits between the copy and the present.
                retired = std::move(frame.sample);
                retiredFormat = frame.format;
                retiredArrival = frame.arrivalQpc;
            }
        }

        bool presentNow = swapReady && (pending || redraw);
        if (holding && (!pending || !renderer_.Vsync() || !justInTime_)) stopHolding();
        if (presentNow && pending && !holding && holdTimer && renderer_.Vsync() && justInTime_) {
            holdVblank = 0;
            DWM_TIMING_INFO info = {};
            info.cbSize = sizeof(info);
            if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &info)) &&
                info.qpcRefreshPeriod > 0 && info.qpcVBlank > 0) {
                LARGE_INTEGER now;
                QueryPerformanceCounter(&now);
                const LONGLONG period = static_cast<LONGLONG>(info.qpcRefreshPeriod);
                const LONGLONG margin =
                    static_cast<LONGLONG>(marginMs * static_cast<double>(qpcFrequency_.QuadPart) / 1000.0);
                LONGLONG next = static_cast<LONGLONG>(info.qpcVBlank);
                if (next <= now.QuadPart) next += ((now.QuadPart - next) / period + 1) * period;
                if (next - margin > now.QuadPart) {
                    LARGE_INTEGER due;
                    due.QuadPart = -std::max<LONGLONG>(
                        1, (next - margin - now.QuadPart) * 10000000 / qpcFrequency_.QuadPart);
                    if (SetWaitableTimer(holdTimer, &due, 0, nullptr, nullptr, FALSE)) {
                        holding = true;
                        holdUntil = next - margin;
                        holdVblank = next;
                        holdPeriod = period;
                    }
                }
            }
        }
        if (holding) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            if (now.QuadPart + qpcFrequency_.QuadPart / 10000 >= holdUntil) {  // within 0.1 ms
                holding = false;
            } else {
                presentNow = false;  // keep waiting; a newer frame may still come
            }
        }

        if (presentNow) {
            LARGE_INTEGER start, end;
            QueryPerformanceCounter(&start);
            if (!renderer_.Present(&overlay)) {
                PostMessageW(hwnd_, kMsgGpuLost, 0, 0);  // tell the window thread
                break;
            }
            QueryPerformanceCounter(&end);
            if (pending && presentingInBetween) addSmooth(false, true, -1.0);
            if (pending && presentingHeld && heldArrival != 0) {
                addSmooth(false, false, static_cast<double>(start.QuadPart - heldArrival) * toMs);
                heldArrival = 0;
            }
            presentingInBetween = false;
            presentingHeld = false;
            if (smoothOn) smoothGpuMs_ = renderer_.SmoothGpuMs();
            if (renderer_.RestoreOn()) restoreGpuMs_ = renderer_.RestoreGpuMs();
            if (renderer_.UnstretchOn()) unstretchGpuMs_ = renderer_.UnstretchGpuMs();
            if (pending) {
                const double stages[kStageCount] = {
                    (taken - arrival) * toMs, (uploaded - taken) * toMs,
                    (start.QuadPart - uploaded) * toMs, (end.QuadPart - start.QuadPart) * toMs,
                    0.0};
                if (renderer_.Vsync() && renderer_.LastPresentId() != 0) {
                    resolveScreenWait(true);  // an older frame still waiting gives up
                    screenWait.active = true;
                    std::copy(stages, stages + kStageCount, screenWait.stages);
                    screenWait.presentId = renderer_.LastPresentId();
                    screenWait.presentEnd = end.QuadPart;
                    screenWait.tries = 0;
                    screenWait.vblank = holdVblank;
                    screenWait.period = holdPeriod;
                } else {
                    resolveScreenWait(true);
                    addStats(stages, true);
                }
            }
            swapReady = false;
            pending = false;
            redraw = false;
            holdVblank = 0;
            if (realQueued) {
                // The real frame waited behind its in-between frame: it goes next.
                realQueued = false;
                renderer_.ShowInBetween(false);
                pending = true;
                presentingHeld = true;
                // Counted in Smooth mode's own figures, not the app's delay steps.
                arrival = taken = uploaded = end.QuadPart;
            }
        }
        // A screenshot gets the frame just taken; the copy happens on its own thread.
        if (retired && screenshot_.Wanted()) screenshot_.Offer(retired.Get(), retiredFormat);
        // So does the recorder, which never makes this thread wait.
        if (retired && recorder_.Recording()) {
            recorder_.PushVideo(retired.Get(), retiredFormat, retiredArrival);
        }
        retired.Reset();
        // Changes made while video plays show with the next frame. Copying
        // them here keeps that work out of the way of the frame itself.
        refreshOverlay();
    }
    if (holdTimer) CloseHandle(holdTimer);
}

// ---- Settings panel, settings button and toasts ------------------------------

namespace {

enum PanelTab { kTabVideo, kTabSound, kTabDisplay, kTabRecord, kTabKeys, kTabLabs, kTabCount };

const wchar_t* UpscalerLabel(UpscalerKind kind) {
    switch (kind) {
        case UpscalerKind::Fsr1: return L"FSR 1";
        case UpscalerKind::Fsr1Sharp: return L"FSR 1, extra sharp";
        default: return L"Off";
    }
}
const wchar_t* const kTabNames[kTabCount] = {L"Video",     L"Sound",   L"Display",
                                             L"Recording", L"Hotkeys", L"Labs"};

}  // namespace

// Builds the open tab's rows from the current settings. Lists of devices
// are read when the panel opens, so this is quick enough to run on every
// click. The most used settings come first in each tab.
void App::BuildPanelRows() {
    using Kind = PanelRow::Kind;
    std::vector<PanelRow>& rows = ui_.rows;
    rows.clear();
    ui_.tabs.assign(std::begin(kTabNames), std::end(kTabNames));
    ui_.tab = std::clamp(ui_.tab, 0, kTabCount - 1);
    auto add = [&](Kind kind, std::wstring label, std::wstring value = L"", bool on = false,
                   UINT command = 0, bool enabled = true) {
        PanelRow row;
        row.kind = kind;
        row.label = std::move(label);
        row.value = std::move(value);
        row.on = on;
        row.command = command;
        row.enabled = enabled;
        rows.push_back(std::move(row));
    };

    switch (ui_.tab) {
        case kTabVideo: {
            add(Kind::Choice, L"Device", captureRunning_ ? videoName_ : L"None",
                expanded_ == kCmdExpandDevice, kCmdExpandDevice);
            if (expanded_ == kCmdExpandDevice) {
                for (size_t i = 0; i < menuVideoDevices_.size() && i < 999; ++i) {
                    const VideoDevice& d = menuVideoDevices_[i];
                    add(Kind::Option, d.name, L"", captureRunning_ && d.index == video_.index,
                        kCmdDevice + static_cast<UINT>(i));
                }
                if (menuVideoDevices_.empty()) {
                    add(Kind::Option, L"No devices found", L"", false, 0, false);
                }
            }

            const bool automatic = options_.format == PixelFormat::Auto &&
                                   options_.width == kDefaultWidth &&
                                   options_.height == kDefaultHeight && options_.fps == kDefaultFps;
            std::wstring formatValue = automatic ? L"Automatic" : L"Custom";
            if (captureRunning_) formatValue += L" · " + FormatShort(capture_.NativeFormat());
            add(Kind::Choice, L"Format", formatValue, expanded_ == kCmdExpandFormat,
                kCmdExpandFormat, captureRunning_);
            menuFormats_.clear();
            if (expanded_ == kCmdExpandFormat && captureRunning_) {
                add(Kind::Option, L"Automatic (1080p60, uncompressed)", L"", automatic,
                    kCmdFormatAuto);
                for (const VideoFormat& f : capture_.Formats()) {
                    PixelFormat pf;
                    if (!ToPixelFormat(f.subtype, pf) || menuFormats_.size() >= 998) continue;
                    bool duplicate = false;
                    for (const auto& seen : menuFormats_) duplicate = duplicate || SameFormat(seen, f);
                    if (duplicate) continue;
                    add(Kind::Option, FormatLabel(f), L"",
                        !automatic && SameFormat(f, capture_.NativeFormat()),
                        kCmdFormat + static_cast<UINT>(menuFormats_.size()));
                    menuFormats_.push_back(f);
                }
            }
            add(Kind::Toggle, L"Full color range (PC)", KeyText(HotkeyAction::ColorRange),
                renderer_.FullRange(), kCmdFullRange);
            add(Kind::Note, L"NV12 or YUY2 at 60 fps gives the lowest delay.");
            break;
        }
        case kTabSound: {
            add(Kind::Toggle, L"Play sound", L"", options_.audio, kCmdSound);
            add(Kind::Toggle, L"Mute", KeyText(HotkeyAction::Mute), audio_.Muted(), kCmdMute,
                audio_.Running());
            std::wstring input =
                options_.audioDeviceName.empty() ? L"Automatic" : options_.audioDeviceName;
            add(Kind::Choice, L"Sound input", input, expanded_ == kCmdExpandSound,
                kCmdExpandSound);
            if (expanded_ == kCmdExpandSound) {
                add(Kind::Option, L"Automatic (the card's own input)", L"",
                    options_.audioDeviceName.empty(), kCmdSoundAuto);
                for (size_t i = 0; i < menuAudioDevices_.size() && i < 899; ++i) {
                    const AudioDevice& a = menuAudioDevices_[i];
                    add(Kind::Option, a.name, L"", a.name == options_.audioDeviceName,
                        kCmdSoundInput + static_cast<UINT>(i));
                }
            }
            break;
        }
        case kTabDisplay: {
            add(Kind::Choice, L"Game preset", options_.preset.empty() ? L"None" : options_.preset,
                expanded_ == kCmdExpandPreset, kCmdExpandPreset);
            if (expanded_ == kCmdExpandPreset) {
                add(Kind::Option, L"None (set vsync yourself)", L"", options_.preset.empty(),
                    kCmdPresetNone);
                for (size_t i = 0; i < std::size(kPresets); ++i) {
                    add(Kind::Option,
                        std::wstring(kPresets[i].name) +
                            (kPresets[i].vsync ? L"  ·  vsync on" : L"  ·  vsync off"),
                        L"", options_.preset == kPresets[i].name, kCmdPreset + static_cast<UINT>(i));
                }
            }
            add(Kind::Toggle, L"Vsync (adds up to 1 refresh)", KeyText(HotkeyAction::Vsync),
                renderer_.Vsync(), kCmdVsync);
            add(Kind::Toggle, L"Present just before refresh (vsync only)", L"",
                options_.justInTime, kCmdJustInTime, renderer_.Vsync());
            add(Kind::Toggle, L"Fullscreen", KeyText(HotkeyAction::Fullscreen), fullscreen_,
                kCmdFullscreen);
            add(Kind::Toggle, L"Start in fullscreen", L"", options_.fullscreen,
                kCmdStartFullscreen);
            add(Kind::Toggle, L"Stats in the title bar", KeyText(HotkeyAction::Stats),
                options_.showStats, kCmdShowStats);
            add(Kind::Section, L"");
            add(Kind::Danger, L"Reset all settings", L"", false, kCmdReset);
            break;
        }
        case kTabRecord: {
            if (recorder_.Recording()) {
                const int secs = static_cast<int>(recorder_.Seconds());
                wchar_t label[64];
                _snwprintf_s(label, _countof(label), _TRUNCATE, L"Stop recording (%d:%02d%s)",
                             secs / 60, secs % 60, recorder_.Paused() ? L", paused" : L"");
                add(Kind::Action, label, KeyText(HotkeyAction::Record), false, kCmdRecord);
            } else {
                add(Kind::Action, L"Start recording", KeyText(HotkeyAction::Record), false,
                    kCmdRecord, videoFlowing_.load());
            }
            add(Kind::Action, L"Take a screenshot", KeyText(HotkeyAction::Screenshot), false,
                kCmdScreenshot, videoFlowing_.load());
            add(Kind::Section, L"When the window is minimized");
            add(Kind::Option, L"Pause the recording", L"", !options_.recordWhenMinimized,
                kCmdMinimizePause);
            add(Kind::Option, L"Keep recording", L"", options_.recordWhenMinimized,
                kCmdMinimizeKeep);
            add(Kind::Section, L"Save folder");
            add(Kind::Note, RecordingFolderText());
            add(Kind::Action, L"Change folder...", L"", false, kCmdPickFolder,
                !recorder_.Recording());
            if (!options_.saveFolder.empty()) {
                add(Kind::Action, L"Use the default folder", L"", false, kCmdDefaultFolder,
                    !recorder_.Recording());
            }
            add(Kind::Note, L"Videos are MP4 files and screenshots are PNG files,");
            add(Kind::Note, L"named with the date and time.");
            break;
        }
        case kTabLabs: {
            add(Kind::Note, L"Experiments. The log shows their GPU cost.");
            add(Kind::Choice, L"Upscaling", UpscalerLabel(options_.upscaler),
                expanded_ == kCmdExpandUpscaler, kCmdExpandUpscaler);
            if (expanded_ == kCmdExpandUpscaler) {
                add(Kind::Option, L"Off (plain scaling)", L"",
                    options_.upscaler == UpscalerKind::Off, kCmdUpscalerOff);
                add(Kind::Option, L"FSR 1 (only when the window is bigger than the video)", L"",
                    options_.upscaler == UpscalerKind::Fsr1, kCmdUpscalerFsr1);
                add(Kind::Option, L"FSR 1, extra sharp", L"",
                    options_.upscaler == UpscalerKind::Fsr1Sharp, kCmdUpscalerFsr1Sharp);
            }
            add(Kind::Toggle, L"Restore: sharper 720p games (undoes the Switch's stretch)", L"",
                options_.restore, kCmdRestore);
            add(Kind::Toggle, L"Unstretch: sharper Final Fantasy Resonance and similar", L"",
                options_.unstretch, kCmdUnstretch);
            add(Kind::Toggle, L"Smooth mode: 30 fps games at 60 (adds about 17 ms)", L"",
                options_.smooth, kCmdSmooth);
            add(Kind::Toggle, L"Smooth mode: fluid look (blends what it can't follow)", L"",
                options_.smoothFluid, kCmdSmoothFluid, options_.smooth);
            add(Kind::Toggle, L"Smooth mode: precise motion (checked per-pixel motion)", L"",
                options_.smoothPrecise, kCmdSmoothPrecise, options_.smooth);
            add(Kind::Toggle, L"Smooth mode: even timing (for uneven 20 to 30 fps games)", L"",
                options_.smoothEven, kCmdSmoothEven, options_.smooth);
            break;
        }
        case kTabKeys: {
            for (int i = 0; i < kHotkeyCount; ++i) {
                const auto action = static_cast<HotkeyAction>(i);
                add(Kind::Key, HotkeyLabel(action), HotkeyText(options_.keys[static_cast<size_t>(i)]),
                    capturingKey_ == i, kCmdKey + static_cast<UINT>(i));
            }
            add(Kind::Note, L"Click a key, then press the new one.");
            add(Kind::Note, L"Backspace clears it. Esc cancels.");
            add(Kind::Note, L"Always on: Esc closes settings or leaves fullscreen;");
            add(Kind::Note, L"Alt+Enter or a double-click switches fullscreen.");
            add(Kind::Action, L"Reset hotkeys to defaults", L"", false, kCmdResetKeys);
            break;
        }
        default:
            break;
    }
    add(Kind::Note, L"Every setting is explained in SETTINGS.md.");

    // Keep the scroll position inside the new list.
    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    const OverlayLayout layout =
        LayoutOverlay(static_cast<float>(rc.right), static_cast<float>(rc.bottom),
                      WindowScale(hwnd_), ui_.tabs, rows, 0.0f);
    ui_.scroll = std::clamp(ui_.scroll, 0.0f, layout.MaxScroll());
    if (ui_.hoverRow >= static_cast<int>(rows.size())) ui_.hoverRow = -1;
}

void App::RefreshPanel() {
    ui_.fullscreen = fullscreen_;
    if (ui_.panelOpen) BuildPanelRows();
    PushOverlay();
}

void App::OpenPanel() {
    menuVideoDevices_ = EnumerateVideoDevices();
    menuAudioDevices_ = EnumerateAudioCaptureDevices();
    expanded_ = 0;
    capturingKey_ = -1;
    ui_.scroll = 0.0f;
    ui_.hoverRow = -1;
    ui_.hoverTab = -1;
    ui_.hoverClose = false;
    ui_.hoverButton = false;
    ui_.panelOpen = true;
    BuildPanelRows();
    PushOverlay();
    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
}

void App::ClosePanel() {
    if (!ui_.panelOpen) return;
    ui_.panelOpen = false;
    ui_.hoverRow = -1;
    ui_.hoverTab = -1;
    ui_.hoverClose = false;
    expanded_ = 0;
    capturingKey_ = -1;
    PushOverlay();
}

void App::TogglePanel() {
    if (ui_.panelOpen) ClosePanel();
    else OpenPanel();
}

void App::SelectTab(int tab) {
    if (tab == ui_.tab) return;
    ui_.tab = tab;
    ui_.scroll = 0.0f;
    ui_.hoverRow = -1;
    expanded_ = 0;
    capturingKey_ = -1;
    BuildPanelRows();
    PushOverlay();
}

void App::OnPanelRowClick(size_t index) {
    if (index >= ui_.rows.size()) return;
    const PanelRow row = ui_.rows[index];  // a copy: the rows are rebuilt below
    if (!row.enabled || row.command == 0) return;
    if (row.command >= kCmdExpandDevice && row.command <= kCmdExpandLast) {
        expanded_ = expanded_ == row.command ? 0 : row.command;
        BuildPanelRows();
        PushOverlay();
        return;
    }
    if (row.command >= kCmdKey && row.command < kCmdKey + kHotkeyCount) {
        const int action = static_cast<int>(row.command - kCmdKey);
        capturingKey_ = capturingKey_ == action ? -1 : action;
        BuildPanelRows();
        PushOverlay();
        return;
    }
    if (row.kind == PanelRow::Kind::Option) expanded_ = 0;  // a pick closes the list
    HandleSettingsCommand(row.command);
    RefreshPanel();
}

// Gives an action a new key. A key another action had moves over, and that
// action gets this one's old key, so no two actions ever share a key.
void App::AssignHotkey(int action, const Hotkey& key) {
    const size_t a = static_cast<size_t>(action);
    const Hotkey old = options_.keys[a];
    std::wstring swapped;
    if (!key.Empty()) {
        for (size_t i = 0; i < options_.keys.size(); ++i) {
            if (i != a && options_.keys[i] == key) {
                options_.keys[i] = old;
                swapped = HotkeyText(key) + L" was on \"" +
                          HotkeyLabel(static_cast<HotkeyAction>(i)) + L"\", which now has " +
                          HotkeyText(old) + L".";
            }
        }
    }
    options_.keys[a] = key;
    saved_.keys = options_.keys;
    SaveSettings(saved_);
    Log(L"Hotkey for \"%s\": %s.", HotkeyLabel(static_cast<HotkeyAction>(action)),
        HotkeyText(key).c_str());
    if (!swapped.empty()) ShowToast(swapped, 5000);
    UpdateSystemMenu();
}

// While a hotkey row waits for a key, the next key press goes here.
void App::OnKeyCapture(UINT vk) {
    if (vk == VK_ESCAPE) {
        capturingKey_ = -1;
    } else if (vk == VK_BACK || vk == VK_DELETE) {
        AssignHotkey(capturingKey_, Hotkey{});
        capturingKey_ = -1;
    } else {
        const Hotkey key = HotkeyFromKeyDown(vk);
        if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LSHIFT ||
            vk == VK_RSHIFT || vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_LMENU ||
            vk == VK_RMENU) {
            return;  // a modifier on its own: wait for the rest of the combination
        }
        if (IsReservedHotkey(key)) {
            ShowToast(HotkeyText(key) + L" is kept for Windows or the app. Pick another key.");
            return;
        }
        AssignHotkey(capturingKey_, key);
        capturingKey_ = -1;
    }
    BuildPanelRows();
    PushOverlay();
}

void App::UpdateSystemMenu() {
    if (HMENU system = GetSystemMenu(hwnd_, FALSE)) {
        const std::wstring key = KeyText(HotkeyAction::Settings);
        const std::wstring text = key.empty() ? L"Settings" : L"Settings\t" + key;
        ModifyMenuW(system, kSysCmdSettings, MF_BYCOMMAND | MF_STRING, kSysCmdSettings,
                    text.c_str());
    }
}

void App::ShowToast(const std::wstring& text, UINT ms) {
    Log(L"Note: %s", text.c_str());
    ui_.toast = text;
    SetTimer(hwnd_, kTimerToast, ms, nullptr);
    PushOverlay();
}

OverlayLayout App::CurrentLayout() const {
    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    return LayoutOverlay(static_cast<float>(rc.right), static_cast<float>(rc.bottom),
                         WindowScale(hwnd_), ui_.panelOpen ? ui_.tabs : std::vector<std::wstring>{}, ui_.rows,
                         ui_.scroll);
}

void App::OnMouseMove(int x, int y) {
    // Windows also sends this when nothing moved (for example after a
    // window change), which must not count as the mouse moving.
    if (x == lastMouse_.x && y == lastMouse_.y) return;
    lastMouse_ = {x, y};
    if (!trackingMouse_) {
        TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd_, 0};
        trackingMouse_ = TrackMouseEvent(&tme) != FALSE;
    }
    if (fullscreen_) {
        // The mouse pointer shows while it moves and hides when it rests.
        if (cursorHidden_) SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        cursorHidden_ = false;
        SetTimer(hwnd_, kTimerCursor, kCursorHideMs, nullptr);
    }

    const OverlayLayout layout = CurrentLayout();
    const float fx = static_cast<float>(x), fy = static_cast<float>(y);
    bool hoverButton = false;
    int hoverRow = -1;
    int hoverTab = -1;
    bool hoverClose = false;
    if (ui_.panelOpen) {
        hoverClose = layout.panelClose.Contains(fx, fy);
        for (size_t i = 0; i < layout.tabs.size(); ++i) {
            if (layout.tabs[i].Contains(fx, fy)) hoverTab = static_cast<int>(i);
        }
        if (layout.panelContent.Contains(fx, fy)) {
            for (size_t i = 0; i < layout.rows.size(); ++i) {
                if (layout.rows[i].Contains(fx, fy)) hoverRow = static_cast<int>(i);
            }
        }
    } else if (!fullscreen_) {
        hoverButton = layout.settingsButton.Contains(fx, fy);
    }
    if (hoverButton != ui_.hoverButton || hoverRow != ui_.hoverRow || hoverTab != ui_.hoverTab ||
        hoverClose != ui_.hoverClose) {
        ui_.hoverButton = hoverButton;
        ui_.hoverRow = hoverRow;
        ui_.hoverTab = hoverTab;
        ui_.hoverClose = hoverClose;
        PushOverlay();
    }
}

void App::OnMouseLeave() {
    trackingMouse_ = false;
    lastMouse_ = {-1, -1};
    if (ui_.hoverButton || ui_.hoverRow != -1 || ui_.hoverTab != -1 || ui_.hoverClose) {
        ui_.hoverButton = false;
        ui_.hoverRow = -1;
        ui_.hoverTab = -1;
        ui_.hoverClose = false;
        PushOverlay();
    }
}

bool App::OnClick(int x, int y) {
    const OverlayLayout layout = CurrentLayout();
    const float fx = static_cast<float>(x), fy = static_cast<float>(y);
    if (ui_.panelOpen) {
        if (layout.panelClose.Contains(fx, fy)) {
            ClosePanel();
        } else if (layout.panel.Contains(fx, fy)) {
            for (size_t i = 0; i < layout.tabs.size(); ++i) {
                if (layout.tabs[i].Contains(fx, fy)) {
                    SelectTab(static_cast<int>(i));
                    return true;
                }
            }
            if (layout.panelContent.Contains(fx, fy)) {
                for (size_t i = 0; i < layout.rows.size(); ++i) {
                    if (layout.rows[i].Contains(fx, fy)) {
                        OnPanelRowClick(i);
                        break;
                    }
                }
            }
        } else {
            ClosePanel();  // a click on the video closes the panel
        }
        return true;
    }
    if (!fullscreen_ && layout.settingsButton.Contains(fx, fy)) {
        OpenPanel();
        panelJustOpened_ = true;
        return true;
    }
    return false;
}

void App::OnMouseWheel(int delta) {
    if (!ui_.panelOpen) return;
    const OverlayLayout layout = CurrentLayout();
    const float step = 48.0f * layout.scale * static_cast<float>(delta) / WHEEL_DELTA;
    const float scroll = std::clamp(ui_.scroll - step, 0.0f, layout.MaxScroll());
    if (scroll == ui_.scroll) return;
    ui_.scroll = scroll;
    const POINT mouse = lastMouse_;
    lastMouse_ = {-1, -1};
    OnMouseMove(mouse.x, mouse.y);  // the row under the mouse changed
    PushOverlay();
}

void App::SetVideoMessage(const std::wstring& title, const std::wstring& body) {
    if (title == ui_.messageTitle && body == ui_.messageBody) return;
    if (!title.empty()) Log(L"On screen: %s. %s", title.c_str(), body.c_str());
    ui_.messageTitle = title;
    ui_.messageBody = body;
    PushOverlay();
}

// Keeps the on-screen message in step with the capture card, once a second.
void App::RefreshVideoMessage() {
    if (!captureRunning_) return;  // StartDevices already set the reason
    const LONGLONG now = NowQpc();
    const double freq = static_cast<double>(qpcFrequency_.QuadPart);
    const double sinceStart = static_cast<double>(now - captureStartQpc_) / freq;
    const LONGLONG lastFrame = capture_.LastFrameQpc();
    const double sinceFrame = lastFrame ? static_cast<double>(now - lastFrame) / freq : sinceStart;
    const bool reopening = lastReopenQpc_ && static_cast<double>(now - lastReopenQpc_) / freq < 4.0;
    if (!capture_.Connected() && !reopening) {
        SetVideoMessage(videoName_ + L" was disconnected",
                        L"Plug it back in. Lagless Lumo reconnects by itself.");
    } else if (sinceFrame > 2.0 && sinceStart > 2.0) {
        SetVideoMessage(L"Waiting for video",
                        L"Check the HDMI cable, and that the console is on and docked. The "
                        L"picture comes back by itself. Copy-protected (HDCP) video shows as "
                        L"black.");
    } else if (lastFrame) {
        SetVideoMessage(L"", L"");
    }
}

// Some cards stay connected but stop sending frames after the signal drops
// (a console undocked or switched off), and only start again once they are
// opened again. If no frame has come for a few seconds, the card is opened
// again, and again from time to time while the signal stays away.
void App::WatchCapture() {
    if (!captureRunning_ || restarting_) return;
    const LONGLONG now = NowQpc();
    const double freq = static_cast<double>(qpcFrequency_.QuadPart);
    const LONGLONG lastFrame = capture_.LastFrameQpc();
    if (lastFrame && lastFrame > lastReopenQpc_) reopenCount_ = 0;  // frames came back
    if (!capture_.Connected()) return;  // the capture thread is already reconnecting
    const LONGLONG since = std::max({lastFrame, captureStartQpc_, lastReopenQpc_});
    const double quiet = static_cast<double>(now - since) / freq;
    const double wait = reopenCount_ == 0 ? 3.0 : reopenCount_ < 3 ? 5.0 : 10.0;
    if (quiet < wait) return;
    if (reopenCount_ < 3 || reopenCount_ % 30 == 0) {
        Log(L"No frames for %.0f s: opening the capture card again.", quiet);
    }
    reopenCount_++;
    lastReopenQpc_ = now;
    capture_.Reopen();
}

// Hands the window thread's overlay state to the render thread.
void App::PushOverlay() {
    {
        std::lock_guard<std::mutex> lock(overlayMutex_);
        sharedOverlay_ = ui_;
        overlayVersion_.fetch_add(1);
    }
    // While video plays, the next frame picks the change up, so the render
    // thread is not woken for an extra present that could delay a frame.
    if (!videoFlowing_.load()) WakeRenderThread();
}

void App::ToggleMute() {
    audio_.SetMuted(!audio_.Muted());
    options_.muted = saved_.muted = audio_.Muted();
    SaveSettings(saved_);
    Log(L"Audio %s.", audio_.Muted() ? L"muted" : L"unmuted");
    UpdateTitle();
    RefreshPanel();
}

void App::HandleSettingsCommand(UINT command) {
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
        RequestRestart();
    } else if (command == kCmdFormatAuto) {
        for (Options* o : {&options_, &saved_}) {
            o->format = PixelFormat::Auto;
            o->width = kDefaultWidth;
            o->height = kDefaultHeight;
            o->fps = kDefaultFps;
        }
        SaveSettings(saved_);
        Log(L"Settings: automatic capture format.");
        RequestRestart();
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
        RequestRestart();
    } else if (command == kCmdSound) {
        options_.audio = saved_.audio = !options_.audio;
        SaveSettings(saved_);
        Log(L"Settings: sound %s.", options_.audio ? L"on" : L"off");
        audio_.Stop();
        StartAudio();
        UpdateTitle();
    } else if (command == kCmdMute) {
        ToggleMute();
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
    } else if (command == kCmdPresetNone) {
        options_.preset = saved_.preset = L"";
        SaveSettings(saved_);
        Log(L"Settings: no game preset.");
    } else if (command >= kCmdPreset && command < kCmdPreset + std::size(kPresets)) {
        const GamePreset& p = kPresets[command - kCmdPreset];
        options_.preset = saved_.preset = p.name;
        Log(L"Settings: game preset \"%s\".", p.name);
        SetVsync(p.vsync);  // saves the preset too
        ShowToast(std::wstring(p.name) + (p.vsync ? L": vsync on, no tearing."
                                                   : L": vsync off, lowest delay."));
    } else if (command == kCmdVsync) {
        SetVsync(!renderer_.Vsync());
    } else if (command == kCmdScreenshot) {
        TakeScreenshot();
    } else if (command == kCmdRecord) {
        ToggleRecording();
    } else if (command == kCmdMinimizePause || command == kCmdMinimizeKeep) {
        options_.recordWhenMinimized = saved_.recordWhenMinimized = command == kCmdMinimizeKeep;
        SaveSettings(saved_);
    } else if (command == kCmdPickFolder) {
        PickSaveFolder();
    } else if (command == kCmdDefaultFolder) {
        options_.saveFolder = saved_.saveFolder = L"";
        SaveSettings(saved_);
        Log(L"Save folder: the default, next to the app.");
        ShowToast(L"Recordings and screenshots go next to the app again.");
    } else if (command == kCmdSmooth) {
        SetSmooth(!options_.smooth);
    } else if (command == kCmdSmoothFluid) {
        options_.smoothFluid = saved_.smoothFluid = !options_.smoothFluid;
        renderer_.SetSmoothFluid(options_.smoothFluid);
        SaveSettings(saved_);
        Log(L"Smooth mode look: %s.", options_.smoothFluid ? L"fluid" : L"clean");
        ShowToast(options_.smoothFluid
                      ? L"Fluid look: what Smooth mode can't follow is blended (can ghost)."
                      : L"Clean look: what Smooth mode can't follow shows the real frame.");
        WakeRenderThread();
    } else if (command == kCmdSmoothPrecise) {
        options_.smoothPrecise = saved_.smoothPrecise = !options_.smoothPrecise;
        renderer_.SetSmoothPrecise(options_.smoothPrecise);
        SaveSettings(saved_);
        Log(L"Smooth mode motion: %s.", options_.smoothPrecise ? L"precise" : L"blocks only");
        ShowToast(options_.smoothPrecise
                      ? L"Precise motion on: follows per-pixel motion where it checks out."
                      : L"Precise motion off: block motion only, as before.");
        WakeRenderThread();
    } else if (command == kCmdSmoothEven) {
        options_.smoothEven = saved_.smoothEven = !options_.smoothEven;
        smoothEven_ = options_.smoothEven;
        SaveSettings(saved_);
        Log(L"Smooth mode timing: %s.", options_.smoothEven ? L"even" : L"steady");
        ShowToast(options_.smoothEven
                      ? L"Even timing on: also smooths games that don't hold a steady 30."
                      : L"Even timing off: Smooth mode waits for a steady 30, as before.");
        WakeRenderThread();
    } else if (command == kCmdRestore) {
        options_.restore = saved_.restore = !options_.restore;
        renderer_.SetRestore(options_.restore);
        SaveSettings(saved_);
        Log(L"Restore: %s.", options_.restore ? L"on" : L"off");
        ShowToast(options_.restore ? L"Restore on: sharper 720p games. The log shows its GPU time."
                                   : L"Restore off.");
        WakeRenderThread();
    } else if (command == kCmdUnstretch) {
        options_.unstretch = saved_.unstretch = !options_.unstretch;
        renderer_.SetUnstretch(options_.unstretch);
        SaveSettings(saved_);
        Log(L"Unstretch: %s.", options_.unstretch ? L"on" : L"off");
        ShowToast(options_.unstretch ? L"Unstretch on: it needs a few seconds of play to measure the game."
                                     : L"Unstretch off.");
        WakeRenderThread();
    } else if (command == kCmdUpscalerOff) {
        SetUpscaler(UpscalerKind::Off);
    } else if (command == kCmdUpscalerFsr1) {
        SetUpscaler(UpscalerKind::Fsr1);
    } else if (command == kCmdUpscalerFsr1Sharp) {
        SetUpscaler(UpscalerKind::Fsr1Sharp);
    } else if (command == kCmdJustInTime) {
        options_.justInTime = saved_.justInTime = !options_.justInTime;
        justInTime_ = options_.justInTime;
        SaveSettings(saved_);
        Log(L"Present just before refresh: %s.", options_.justInTime ? L"on" : L"off");
    } else if (command == kCmdFullRange) {
        SetFullRange(!renderer_.FullRange());
    } else if (command == kCmdShowStats) {
        SetShowStats(!options_.showStats);
    } else if (command == kCmdFullscreen) {
        ToggleFullscreen();
    } else if (command == kCmdStartFullscreen) {
        options_.fullscreen = saved_.fullscreen = !options_.fullscreen;
        SaveSettings(saved_);
    } else if (command == kCmdResetKeys) {
        options_.keys = saved_.keys = DefaultHotkeys();
        SaveSettings(saved_);
        UpdateSystemMenu();
        Log(L"Hotkeys reset to defaults.");
        ShowToast(L"Hotkeys are back to their defaults.");
    } else if (command == kCmdReset) {
        if (MessageBoxW(hwnd_, L"Reset all settings to their defaults?", kAppName,
                        MB_YESNO | MB_ICONQUESTION) != IDYES) {
            return;
        }
        ResetSettings();
        saved_ = Options{};
        options_ = Options{};
        UpdateSystemMenu();
        renderer_.SetVsync(options_.vsync);
        renderer_.SetFullRange(options_.fullRange);
        justInTime_ = options_.justInTime;
        renderer_.SetUpscaler(options_.upscaler);
        smooth_ = options_.smooth;
        smoothEven_ = options_.smoothEven;
        renderer_.SetSmooth(options_.smooth);
        renderer_.SetSmoothFluid(options_.smoothFluid);
        renderer_.SetSmoothPrecise(options_.smoothPrecise);
        renderer_.SetRestore(options_.restore);
        renderer_.SetUnstretch(options_.unstretch);
        Log(L"Settings reset to defaults.");
        RequestRestart();
    }
}

void App::SetSmooth(bool on) {
    options_.smooth = saved_.smooth = on;
    renderer_.SetSmooth(on);
    smooth_ = on;
    SaveSettings(saved_);
    Log(L"Smooth mode: %s.", on ? L"on" : L"off");
    ShowToast(on ? L"Smooth mode on: 30 fps games show at 60, about 17 ms later."
                 : L"Smooth mode off.");
    WakeRenderThread();
}

void App::SetUpscaler(UpscalerKind kind) {
    options_.upscaler = saved_.upscaler = kind;
    renderer_.SetUpscaler(kind);
    SaveSettings(saved_);
    Log(L"Upscaling: %s.", UpscalerIniName(kind));
    if (kind != UpscalerKind::Off) {
        ShowToast(L"FSR 1 on. It works when the window shows the video bigger than it is.");
    }
    WakeRenderThread();  // redraw now, even with the video paused
}

// The keys and the menu share these, so both save the choice.
void App::SetVsync(bool on) {
    renderer_.SetVsync(on);
    options_.vsync = saved_.vsync = on;
    // Changing vsync by hand leaves the preset if it no longer matches.
    for (const GamePreset& p : kPresets) {
        if (options_.preset == p.name && p.vsync != on) options_.preset = saved_.preset = L"";
    }
    SaveSettings(saved_);
    Log(L"Vsync %s.", on ? L"on" : L"off");
    UpdateTitle();
    RefreshPanel();
}

void App::SetFullRange(bool on) {
    renderer_.SetFullRange(on);
    WakeRenderThread();  // redraw with the new colors
    options_.fullRange = saved_.fullRange = on;
    SaveSettings(saved_);
    Log(L"Color range: %s.", on ? L"full" : L"limited");
    UpdateTitle();
    RefreshPanel();
}

void App::SetShowStats(bool on) {
    options_.showStats = saved_.showStats = on;
    SaveSettings(saved_);
    UpdateTitle();
    RefreshPanel();
}

void App::UpdateTitle() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const double seconds =
        static_cast<double>(now.QuadPart - titleStart_) / static_cast<double>(qpcFrequency_.QuadPart);
    if (seconds <= 0.0) return;

    DelayStats stats;
    SmoothStats smooth;
    {
        std::lock_guard<std::mutex> lock(statsMutex_);
        stats = titleStats_;
        titleStats_ = DelayStats{};
        smooth = titleSmooth_;
        titleSmooth_ = SmoothStats{};
    }
    // Smooth mode: the game's own frame rate, and what it is doing about it.
    wchar_t smoothNote[160] = L"";
    if (options_.smooth && options_.showStats) {
        if (smooth.inBetween > 0) {
            _snwprintf_s(smoothNote, _countof(smoothNote), _TRUNCATE,
                         L"  |  smooth: game %.0f fps, +%.0f made/s, real frames +%.1f ms",
                         smooth.newFrames / seconds, smooth.inBetween / seconds,
                         smooth.held ? smooth.holdSum / smooth.held : 0.0);
        } else {
            _snwprintf_s(smoothNote, _countof(smoothNote), _TRUNCATE,
                         options_.smoothEven
                             ? L"  |  smooth: game %.0f fps, waiting for a 20 to 30 fps rhythm"
                             : L"  |  smooth: game %.0f fps, waiting for a steady 30",
                         smooth.newFrames / seconds);
        }
    }
    const uint64_t skippedNow = capture_.FramesReplaced() + framesOverwritten_.load();
    const uint64_t captured = capture_.FramesCaptured() - titleCapturedStart_;
    const uint64_t skipped = skippedNow - titleSkippedStart_;
    const double avgMs = stats.frames ? stats.totalSum / stats.frames : 0.0;

    // With vsync on, part of the delay is waiting for the screen's next refresh.
    wchar_t screenNote[64] = L"";
    if (renderer_.Vsync() && stats.frames) {
        _snwprintf_s(screenNote, _countof(screenNote), _TRUNCATE, L", %.1f of it waiting for the screen",
                     stats.stageSum[kStageScreen] / stats.frames);
    }

    wchar_t title[512];
    if (!options_.showStats) {
        _snwprintf_s(title, _countof(title), _TRUNCATE, L"%s", kAppName);
    } else if (!captureRunning_) {
        _snwprintf_s(title, _countof(title), _TRUNCATE, L"%s  |  no video  |  open the settings with the button or %s", kAppName,
                     KeyText(HotkeyAction::Settings).c_str());
    } else if (!capture_.Connected()) {
        _snwprintf_s(title, _countof(title), _TRUNCATE,
                     L"%s  |  %s disconnected, reconnecting...", kAppName, videoName_.c_str());
    } else {
        const VideoFormat& f = capture_.NativeFormat();
        _snwprintf_s(
            title, _countof(title), _TRUNCATE,
            L"%s  |  %ux%u %s %.0f Hz  |  in %.0f fps, shown %.0f fps, skipped %llu  |  "
            L"in-app delay %.1f ms (max %.1f)%s  |  vsync %s  |  %s range%s%s",
            kAppName, f.width, f.height, SubtypeName(f.subtype).c_str(), f.Fps(),
            captured / seconds, stats.frames / seconds, static_cast<unsigned long long>(skipped),
            avgMs, stats.totalMax, screenNote, renderer_.Vsync() ? L"on" : L"off",
            renderer_.FullRange() ? L"full" : L"limited",
            !audio_.Running() ? L"  |  no audio" : (audio_.Muted() ? L"  |  muted" : L""),
            smoothNote);
    }
    if (recorder_.Recording()) {
        // A red dot and the time while recording, even with the stats off.
        const int secs = static_cast<int>(recorder_.Seconds());
        wchar_t rec[64];
        _snwprintf_s(rec, _countof(rec), _TRUNCATE, L"\x25CF REC %d:%02d%s  |  ", secs / 60,
                     secs % 60, recorder_.Paused() ? L" paused" : L"");
        SetWindowTextW(hwnd_, (std::wstring(rec) + title).c_str());
    } else {
        SetWindowTextW(hwnd_, title);
    }
    if (recorder_.Recording() && ui_.panelOpen && ui_.tab == kTabRecord) RefreshPanel();  // the clock

    // Frames redraw the screen by themselves while video plays.
    videoFlowing_ = captureRunning_ && capture_.Connected() && captured > 0;
    RefreshVideoMessage();
    CheckSetup(captured / seconds);

    titleStart_ = now.QuadPart;
    titleCapturedStart_ = capture_.FramesCaptured();
    titleSkippedStart_ = skippedNow;
}

// A short note when the card is set up in a way that adds delay: a
// compressed or converted format, a low frame rate, or fewer frames
// arriving than the format promises (often a USB 2 port or a hub).
void App::CheckSetup(double inputFps) {
    if (!captureRunning_ || !capture_.Connected() || inputFps <= 0.0) {
        lowFpsSeconds_ = 0;
        return;
    }
    const VideoFormat& f = capture_.NativeFormat();
    if (!formatWarned_) {
        formatWarned_ = true;
        if (f.subtype == MFVideoFormat_MJPG) {
            ShowToast(L"The card is sending MJPEG (compressed video), which adds delay. "
                      L"Pick NV12 or YUY2 in Settings > Video.",
                      8000);
            return;
        }
        if (f.subtype != MFVideoFormat_NV12 && f.subtype != MFVideoFormat_YUY2) {
            ShowToast(L"The card's format is being converted, which adds delay. "
                      L"Pick NV12 or YUY2 in Settings > Video.",
                      8000);
            return;
        }
        if (f.Fps() > 0.0 && f.Fps() < 59.0) {
            wchar_t text[160];
            _snwprintf_s(text, _countof(text), _TRUNCATE,
                         L"The card is set to %.0f fps. Pick a 60 fps format in Settings > Video "
                         L"for smoother, faster video.",
                         f.Fps());
            ShowToast(text, 8000);
            return;
        }
    }
    if (fpsWarned_ || f.Fps() < 59.0) return;
    lowFpsSeconds_ = inputFps < 55.0 ? lowFpsSeconds_ + 1 : 0;
    if (lowFpsSeconds_ >= 5) {
        fpsWarned_ = true;
        wchar_t text[200];
        _snwprintf_s(text, _countof(text), _TRUNCATE,
                     L"Only %.0f fps are arriving from the card. Try a USB 3 port (often blue), "
                     L"without a hub or extension cable.",
                     inputFps);
        ShowToast(text, 8000);
    }
}

// Writes where the delay went to the log, so a spike can be traced to the
// step that caused it.
void App::LogDelay() {
    DelayStats s;
    SmoothStats sm;
    {
        std::lock_guard<std::mutex> lock(statsMutex_);
        s = logStats_;
        logStats_ = DelayStats{};
        sm = logSmooth_;
        logSmooth_ = SmoothStats{};
    }
    if (smooth_.load() && sm.newFrames > 0) {
        const double gpuMs = smoothGpuMs_.load();
        Log(L"Smooth mode, last 10 s: %u new game frames, %u in-between frames shown; real frames "
            L"waited avg %.2f ms, max %.2f ms for their slot; in-between frame GPU time %.2f ms.",
            sm.newFrames, sm.inBetween, sm.held ? sm.holdSum / sm.held : 0.0, sm.holdMax,
            gpuMs);
        const uint32_t news = sm.captures - sm.repeats;
        Log(L"Smooth mode detection, last 10 s: %u captures, %u repeats (avg difference %.2f "
            L"levels), %u new (avg %.2f); following the game's rhythm (%s timing) %.0f%% of the "
            L"time; %u in-between frames made.",
            sm.captures, sm.repeats, sm.repeats ? sm.repeatDiffSum / sm.repeats : 0.0, news,
            news ? sm.newDiffSum / news : 0.0, smoothEven_.load() ? L"even" : L"steady",
            sm.captures ? 100.0 * sm.locked / sm.captures : 0.0, sm.made);
    }
    if (renderer_.RestoreOn()) {
        const int period = renderer_.StretchPeriod();
        Log(L"Restore, last 10 s: GPU time %.2f ms a frame; %s.", restoreGpuMs_.load(),
            period == 3 ? L"720p game stretched by the console (tuned for this)"
                        : period ? L"stretched picture, not from 720p (general restore)"
                                 : L"no stretch found (general restore)");
    }
    if (renderer_.UnstretchOn()) {
        const auto u = renderer_.TakeUnstretchFigures();
        if (renderer_.UnstretchHeight() > 0) {
            Log(L"Unstretch, last 10 s: GPU time %.2f ms a frame; the game drew %d to %d lines and "
                L"changed size %d times; the size in use was right in %d of %d checks.",
                unstretchGpuMs_.load(), u.least, u.most, u.changes, u.right, u.checks);
        } else {
            Log(L"Unstretch, last 10 s: no two stretches found, so the picture is left alone.");
        }
    }
    if (s.frames == 0) return;
    const double n = static_cast<double>(s.frames);
    Log(L"Delay, last 10 s (vsync %s): avg %.2f ms, worst 1%% %.2f ms, max %.2f ms, over 1 ms "
        L"%u of %u frames. Avg/max per step: wake %.2f/%.2f, copy %.2f/%.2f, wait %.2f/%.2f, "
        L"present %.2f/%.2f, screen %.2f/%.2f. Slowest frame: wake %.2f, copy %.2f, wait %.2f, "
        L"present %.2f, screen %.2f.",
        renderer_.Vsync() ? L"on" : L"off", s.totalSum / n, s.Percentile(0.99), s.totalMax,
        s.overOneMs, s.frames, s.stageSum[kStageWake] / n, s.stageMax[kStageWake],
        s.stageSum[kStageCopy] / n, s.stageMax[kStageCopy], s.stageSum[kStageWait] / n,
        s.stageMax[kStageWait], s.stageSum[kStagePresent] / n, s.stageMax[kStagePresent],
        s.stageSum[kStageScreen] / n, s.stageMax[kStageScreen], s.slowest[kStageWake],
        s.slowest[kStageCopy], s.slowest[kStageWait], s.slowest[kStagePresent],
        s.slowest[kStageScreen]);
    if (s.screenUnknown > 0) {
        Log(L"Windows could not say when %u of %u vsync frames reached the screen; their screen "
            L"wait counts as 0.", s.screenUnknown, s.frames);
    }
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
        cursorHidden_ = true;  // shows again when the mouse moves
        ui_.hoverButton = false;
    } else {
        SetWindowLongPtrW(hwnd_, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPlacement(hwnd_, &windowedPlacement_);
        SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER |
                         SWP_FRAMECHANGED);
        fullscreen_ = false;
        cursorHidden_ = false;
        KillTimer(hwnd_, kTimerCursor);
    }
    WakeRenderThread();  // it resizes the swap chain to the new window size
    RefreshPanel();
}

std::wstring App::KeyText(HotkeyAction action) const {
    const Hotkey& key = options_.keys[static_cast<size_t>(action)];
    return key.Empty() ? L"" : HotkeyText(key);
}

// True if the key did something.
bool App::OnKeyDown(UINT vk, LPARAM lp) {
    const Hotkey pressed = HotkeyFromKeyDown(vk);
    if (pressed.alt && vk == VK_F4) return false;  // always closes the window
    if (lp & (1 << 30)) {  // key repeat: swallowed, but only for the app's own keys
        return vk == VK_ESCAPE || FindHotkey(options_.keys, pressed) != HotkeyAction::Count;
    }
    if (capturingKey_ >= 0 && ui_.panelOpen) {
        OnKeyCapture(vk);
        return true;
    }
    if (vk == VK_ESCAPE) {
        if (ui_.panelOpen) ClosePanel();
        else if (fullscreen_) ToggleFullscreen();
        return true;
    }
    const HotkeyAction action = FindHotkey(options_.keys, pressed);
    if (action == HotkeyAction::Count) return false;
    RunHotkey(action);
    return true;
}

void App::RunHotkey(HotkeyAction action) {
    switch (action) {
        case HotkeyAction::Settings: TogglePanel(); break;
        case HotkeyAction::Fullscreen: ToggleFullscreen(); break;
        case HotkeyAction::Mute: ToggleMute(); break;
        case HotkeyAction::Vsync: SetVsync(!renderer_.Vsync()); break;
        case HotkeyAction::ColorRange: SetFullRange(!renderer_.FullRange()); break;
        case HotkeyAction::Stats: SetShowStats(!options_.showStats); break;
        case HotkeyAction::Screenshot: TakeScreenshot(); break;
        case HotkeyAction::Record: ToggleRecording(); break;
        default: break;
    }
}

// ---- Recording ------------------------------------------------------------

void App::ToggleRecording() {
    if (recorder_.Recording()) StopRecording();
    else StartRecording();
}

void App::StartRecording() {
    recorder_.Stop();  // tidies up after a recording that stopped by itself
    if (!videoFlowing_.load()) {
        ShowToast(L"There is no picture to record yet.");
        return;
    }
    std::wstring note;
    const std::wstring folder = SaveFolder(options_.saveFolder, L"Recordings", false, note);
    if (folder.empty()) {
        ShowToast(L"Could not find a folder to save recordings in.");
        return;
    }
    const std::wstring path = TimestampedPath(folder, L".mp4");
    if (!recorder_.Start(path, capture_.NativeFormat().Fps(), renderer_.FullRange(),
                         audio_.Format(), hwnd_, kMsgSaved)) {
        ShowToast(L"Could not start recording.");
        return;
    }
    pausedByMinimize_ = false;
    std::wstring text = L"Recording.";
    const std::wstring key = KeyText(HotkeyAction::Record);
    if (!key.empty()) text += L" Press " + key + L" to stop.";
    if (!note.empty()) text += L" " + note;
    ShowToast(text, note.empty() ? 3000 : 6000);
    UpdateTitle();
    RefreshPanel();
}

void App::StopRecording() {
    if (!recorder_.Recording()) return;
    ShowToast(L"Saving the recording...");
    recorder_.Stop();  // finishes the file; a "saved" message follows
    pausedByMinimize_ = false;
    UpdateTitle();
    RefreshPanel();
}

// Where recordings go, for the settings panel. Long paths are shortened.
std::wstring App::RecordingFolderText() {
    std::wstring folder =
        options_.saveFolder.empty() ? ExeFolder() + L"\\Recordings" : options_.saveFolder;
    constexpr size_t kMax = 46;
    if (folder.size() > kMax) {
        folder = folder.substr(0, 14) + L"..." + folder.substr(folder.size() - (kMax - 17));
    }
    return L"Saving to " + folder;
}

// Lets the user pick the folder for recordings and screenshots with the
// usual Windows folder picker. A folder that can't be written to is refused.
void App::PickSaveFolder() {
    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&dialog)))) {
        ShowToast(L"Could not open the folder picker.");
        return;
    }
    FILEOPENDIALOGOPTIONS flags = 0;
    dialog->GetOptions(&flags);
    dialog->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(L"Choose where to save recordings and screenshots");
    Microsoft::WRL::ComPtr<IShellItem> start;
    const std::wstring current =
        options_.saveFolder.empty() ? ExeFolder() : options_.saveFolder;
    if (SUCCEEDED(SHCreateItemFromParsingName(current.c_str(), nullptr, IID_PPV_ARGS(&start)))) {
        dialog->SetFolder(start.Get());
    }
    if (FAILED(dialog->Show(hwnd_))) return;  // cancelled
    Microsoft::WRL::ComPtr<IShellItem> item;
    PWSTR picked = nullptr;
    if (FAILED(dialog->GetResult(&item)) ||
        FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &picked)) || !picked) {
        ShowToast(L"That folder can't be used. Pick a folder on a drive.");
        return;
    }
    std::wstring folder = picked;
    CoTaskMemFree(picked);
    if (!MakeWritableFolder(folder)) {
        ShowToast(L"Lagless Lumo can't save files in that folder. Pick another one.", 5000);
        return;
    }
    options_.saveFolder = saved_.saveFolder = folder;
    SaveSettings(saved_);
    Log(L"Save folder: %s", folder.c_str());
    ShowToast(L"Recordings and screenshots now go to " + FileNameOf(folder) + L".");
}

// Saves the next frame as a PNG. The render thread only hands the frame
// over; the copy and the file are made on the screenshot thread.
void App::TakeScreenshot() {
    if (!videoFlowing_.load()) {
        ShowToast(L"There is no picture to save yet.");
        return;
    }
    std::wstring note;
    const std::wstring folder = SaveFolder(options_.saveFolder, L"Screenshots", true, note);
    if (folder.empty()) {
        ShowToast(L"Could not find a folder to save screenshots in.");
        return;
    }
    if (!screenshot_.Request(TimestampedPath(folder, L".png"), renderer_.FullRange())) {
        ShowToast(L"Still saving the last screenshot.");
        return;
    }
    saveNote_ = note;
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
            if (wp == SIZE_MINIMIZED) {
                if (recorder_.Recording() && !options_.recordWhenMinimized && !recorder_.Paused()) {
                    recorder_.Pause();  // resumes in the same file when the window comes back
                    pausedByMinimize_ = true;
                }
            } else {
                if (pausedByMinimize_) {
                    recorder_.Resume();
                    pausedByMinimize_ = false;
                }
                WakeRenderThread();
            }
            return 0;

        case WM_TIMER:
            if (wp == kTimerTitle) {
                WatchCapture();
                UpdateTitle();
                if (++titleTicks_ % 10 == 0) LogDelay();
            } else if (wp == kTimerCursor) {
                KillTimer(hwnd, kTimerCursor);
                if (fullscreen_ && !ui_.panelOpen) {
                    cursorHidden_ = true;
                    POINT pt;
                    RECT rc;
                    GetCursorPos(&pt);
                    ScreenToClient(hwnd, &pt);
                    GetClientRect(hwnd, &rc);
                    if (PtInRect(&rc, pt)) SetCursor(nullptr);  // no mouse pointer over the game
                }
            } else if (wp == kTimerToast) {
                KillTimer(hwnd, kTimerToast);
                ui_.toast.clear();
                PushOverlay();
            }
            return 0;

        case kMsgRestart:
            restartPosted_ = false;
            RestartDevices();
            return 0;

        case kMsgSaved: {
            std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lp));
            if (!recorder_.Recording()) {
                recorder_.Stop();  // a recording that stopped by itself is tidied up
                pausedByMinimize_ = false;
                RefreshPanel();
            }
            std::wstring message = text ? *text : std::wstring();
            if (!saveNote_.empty()) {
                message += L" " + saveNote_;
                saveNote_.clear();
            }
            ShowToast(message, wp ? 3000 : 5000);
            return 0;
        }

        case kMsgGpuLost:  // the render thread stopped because the GPU failed
            ShowError(L"The graphics device stopped working.");
            PostQuitMessage(1);
            return 0;

        case WM_ERASEBKGND:
            return 1;  // Direct3D paints the whole window

        case WM_SETCURSOR:
            // In fullscreen the mouse pointer shows only with the controls.
            if (fullscreen_ && LOWORD(lp) == HTCLIENT && cursorHidden_ && !ui_.panelOpen) {
                SetCursor(nullptr);
                return TRUE;
            }
            break;

        case WM_MOUSEMOVE:
            OnMouseMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;

        case WM_MOUSELEAVE:
            OnMouseLeave();
            return 0;

        case WM_MOUSEWHEEL:
            OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wp));
            return 0;

        case WM_LBUTTONDOWN:
            panelJustOpened_ = false;
            lastClickUsed_ = OnClick(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;

        case WM_LBUTTONDBLCLK: {
            // The second click of a quick pair: on the controls it is just
            // another click, on the video it switches fullscreen.
            // A double-click on the settings button just opens the panel:
            // the second click must not land on the panel that just opened.
            const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
            const bool used = lastClickUsed_ || ui_.panelOpen;
            if (panelJustOpened_) {
                panelJustOpened_ = false;
            } else if (!OnClick(x, y) && !used) {
                ToggleFullscreen();
            }
            lastClickUsed_ = false;
            return 0;
        }

        case WM_CONTEXTMENU: {
            // Right-clicking the video does nothing, so it never covers the
            // game by accident. The keyboard's menu key opens the settings.
            const POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (pt.x == -1 && pt.y == -1) {
                TogglePanel();
                return 0;
            }
            POINT client = pt;
            RECT rc = {};
            ScreenToClient(hwnd, &client);
            GetClientRect(hwnd, &rc);
            if (PtInRect(&rc, client)) return 0;
            break;  // the title bar keeps the usual window menu
        }

        case WM_SYSCOMMAND:
            if ((wp & 0xFFF0) == kSysCmdSettings) {
                OpenPanel();
                return 0;
            }
            break;

        case WM_SYSKEYDOWN:
            if (wp == VK_RETURN && (lp & (1 << 29))) {  // Alt+Enter
                if (!(lp & (1 << 30))) ToggleFullscreen();
                return 0;
            }
            if (OnKeyDown(static_cast<UINT>(wp), lp)) return 0;
            break;  // Alt+F4 and the window menu keep working

        case WM_SYSCHAR:
            if (wp == VK_RETURN) return 0;  // no beep after Alt+Enter
            break;

        case WM_KEYDOWN:
            if (OnKeyDown(static_cast<UINT>(wp), lp)) return 0;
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
