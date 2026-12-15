#include "app.h"

#include <mfapi.h>

#include <algorithm>
#include <cstdio>

#include "log.h"

namespace lumo {
namespace {

constexpr wchar_t kWindowClass[] = L"LaglessLumoWindow";
constexpr wchar_t kAppName[] = L"Lagless Lumo";

double QpcToMs(LONGLONG ticks, LONGLONG frequency) {
    return 1000.0 * static_cast<double>(ticks) / static_cast<double>(frequency);
}

}  // namespace

App::App(const Options& options) : options_(options) {
    QueryPerformanceFrequency(&qpcFrequency_);
}

App::~App() {
    audio_.Stop();
    capture_.Stop();
    renderer_.Shutdown();
    if (hwnd_) DestroyWindow(hwnd_);
}

void App::ShowError(const std::wstring& text) {
    Log(L"%s", text.c_str());
    std::wstring body = text + L"\n\nDetails are in the log file:\n" + LogFilePath();
    MessageBoxW(hwnd_, body.c_str(), kAppName, MB_OK | MB_ICONERROR);
}

int App::Run() {
    if (!CreateMainWindow()) {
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
    renderer_.Resize();

    MainLoop();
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

void App::MainLoop() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    statsStart_ = now.QuadPart;

    // Wait for the swap chain to have room, then for the next captured
    // frame, then draw it at once. A frame never waits behind another.
    bool swapChainReady = false;
    while (!quit_) {
        HANDLE handle = swapChainReady ? capture_.FrameEvent() : renderer_.FrameLatencyWaitable();
        DWORD r = MsgWaitForMultipleObjectsEx(1, &handle, 250, QS_ALLINPUT, MWMO_INPUTAVAILABLE);

        if (r == WAIT_OBJECT_0) {
            if (!swapChainReady) {
                swapChainReady = true;
            } else {
                OnNewFrame();
                swapChainReady = false;
            }
        } else if (r == WAIT_OBJECT_0 + 1) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) quit_ = true;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }

        // Redraw after a resize even when no new frame is coming.
        if (needsRedraw_ && swapChainReady && !quit_) {
            needsRedraw_ = false;
            renderer_.Present();
            swapChainReady = false;
        }
        UpdateTitle(false);
    }
}

void App::OnNewFrame() {
    CapturedFrame frame;
    if (!capture_.TakeLatest(frame)) {
        renderer_.Present();
        return;
    }
    renderer_.UploadFrame(frame);
    if (!renderer_.Present()) {
        ShowError(L"The graphics device stopped working.");
        quit_ = true;
        return;
    }

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const double ms = QpcToMs(now.QuadPart - frame.arrivalQpc, qpcFrequency_.QuadPart);
    statsPresented_++;
    statsLatencySum_ += ms;
    statsLatencyMax_ = std::max(statsLatencyMax_, ms);
}

void App::UpdateTitle(bool force) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const double elapsedMs = QpcToMs(now.QuadPart - statsStart_, qpcFrequency_.QuadPart);
    if (!force && elapsedMs < 1000.0) return;

    const double seconds = elapsedMs / 1000.0;
    const uint64_t captured = capture_.FramesCaptured() - statsCapturedStart_;
    const uint64_t replaced = capture_.FramesReplaced() - statsReplacedStart_;
    const double avgMs = statsPresented_ ? statsLatencySum_ / statsPresented_ : 0.0;

    wchar_t title[512];
    if (!showStats_) {
        _snwprintf_s(title, _countof(title), _TRUNCATE, L"%s", kAppName);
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
            captured / seconds, statsPresented_ / seconds,
            static_cast<unsigned long long>(replaced), avgMs, statsLatencyMax_,
            renderer_.Vsync() ? L"on" : L"off", renderer_.FullRange() ? L"full" : L"limited",
            !audio_.Running() ? L"  |  no audio" : (audio_.Muted() ? L"  |  muted" : L""));
    }
    SetWindowTextW(hwnd_, title);

    statsStart_ = now.QuadPart;
    statsCapturedStart_ = capture_.FramesCaptured();
    statsReplacedStart_ = capture_.FramesReplaced();
    statsPresented_ = 0;
    statsLatencySum_ = 0.0;
    statsLatencyMax_ = 0.0;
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
    renderer_.Resize();
    needsRedraw_ = true;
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
            if (wp != SIZE_MINIMIZED) {
                renderer_.Resize();
                needsRedraw_ = true;
            }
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
                    UpdateTitle(true);
                    return 0;
                case 'V':
                    renderer_.SetVsync(!renderer_.Vsync());
                    Log(L"Vsync %s.", renderer_.Vsync() ? L"on" : L"off");
                    UpdateTitle(true);
                    return 0;
                case 'R':
                    renderer_.SetFullRange(!renderer_.FullRange());
                    Log(L"Color range: %s.", renderer_.FullRange() ? L"full" : L"limited");
                    UpdateTitle(true);
                    return 0;
                case 'I':
                    showStats_ = !showStats_;
                    UpdateTitle(true);
                    return 0;
                default:
                    break;
            }
            break;

        case WM_CLOSE:
            quit_ = true;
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
