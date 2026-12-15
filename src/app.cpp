#include "app.h"

#include <avrt.h>
#include <mfapi.h>

#include <algorithm>
#include <cstdio>

#include "log.h"

namespace lumo {
namespace {

constexpr wchar_t kWindowClass[] = L"LaglessLumoWindow";
constexpr wchar_t kAppName[] = L"Lagless Lumo";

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
}

App::App(const Options& options) : options_(options) {
    QueryPerformanceFrequency(&qpcFrequency_);
    showStats_ = true;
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

    if (!StartDevices()) return 1;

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

    const int videoIndex =
        ChooseVideoDevice(videoDevices, options_.deviceIndex, options_.deviceName);
    if (videoIndex < 0) {
        ShowError(L"The video device you asked for was not found. Run LaglessLumo.exe --list "
                  L"to see the devices.");
        return false;
    }
    const VideoDevice& video = videoDevices[static_cast<size_t>(videoIndex)];
    videoName_ = video.name;
    Log(L"Using video device %d: %s", video.index, video.name.c_str());

    if (!capture_.Open(video, options_)) {
        ShowError(L"Could not open \"" + video.name +
                  L"\".\n\nAnother app (OBS, Discord, the Camera app, a browser) may be using it. "
                  L"Close it and try again.");
        return false;
    }
    if (!capture_.Start()) {
        ShowError(L"Could not start capturing.");
        return false;
    }
    captureRunning_ = true;

    if (options_.audio) {
        const auto audioDevices = EnumerateAudioCaptureDevices();
        for (const auto& a : audioDevices) Log(L"Audio input: %s", a.name.c_str());
        const int audioIndex = ChooseAudioDevice(audioDevices, &video, options_.audioDeviceName);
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
    return true;
}

void App::StopDevices() {
    audio_.Stop();
    capture_.Stop();
    captureRunning_ = false;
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
    }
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
    if (!showStats_) {
        _snwprintf_s(title, _countof(title), _TRUNCATE, L"%s", kAppName);
    } else if (!captureRunning_) {
        _snwprintf_s(title, _countof(title), _TRUNCATE, L"%s  |  no video device", kAppName);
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
    Log(L"Delay, last 10 s: avg %.2f ms, max %.2f ms over %u frames. Avg/max per step: "
        L"wake %.2f/%.2f, copy %.2f/%.2f, wait %.2f/%.2f, present %.2f/%.2f. Slowest frame: "
        L"wake %.2f, copy %.2f, wait %.2f, present %.2f.",
        s.totalSum / n, s.totalMax, s.frames, s.stageSum[kStageWake] / n,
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
                    renderer_.SetVsync(!renderer_.Vsync());
                    Log(L"Vsync %s.", renderer_.Vsync() ? L"on" : L"off");
                    UpdateTitle();
                    return 0;
                case 'R':
                    renderer_.SetFullRange(!renderer_.FullRange());
                    WakeRenderThread();  // redraw with the new colors
                    Log(L"Color range: %s.", renderer_.FullRange() ? L"full" : L"limited");
                    UpdateTitle();
                    return 0;
                case 'I':
                    showStats_ = !showStats_;
                    UpdateTitle();
                    return 0;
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
