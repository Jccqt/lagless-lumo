// The application: window, keys, the control bar and settings panel,
// title-bar stats, and the render thread.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "audio_passthrough.h"
#include "options.h"
#include "overlay.h"
#include "renderer.h"
#include "screenshot.h"
#include "video_capture.h"

namespace lumo {

// Where a frame's in-app delay goes, from arriving to being handed to Windows.
// screen: with vsync on, the time from the present to the frame reaching
// the screen. With vsync off the frame shows at once, so it stays 0.
enum DelayStage { kStageWake, kStageCopy, kStageWait, kStagePresent, kStageScreen, kStageCount };

struct DelayStats {
    uint32_t frames = 0;
    double totalSum = 0.0;
    double totalMax = 0.0;
    double stageSum[kStageCount] = {};
    double stageMax[kStageCount] = {};
    double slowest[kStageCount] = {};  // the stages of the slowest frame
    // How many frames took each 0.01 ms of total delay, for the worst-1% figure.
    // The last bin also counts anything slower.
    static constexpr int kBins = 2500;  // up to 25 ms, enough for vsync at 60 Hz
    static constexpr double kBinMs = 0.01;
    uint16_t histogram[kBins] = {};
    uint32_t overOneMs = 0;  // frames whose total delay passed 1 ms
    uint32_t screenUnknown = 0;  // vsync frames whose screen time Windows couldn't tell

    void Add(const double stages[kStageCount], bool screenKnown = true);
    // The delay that this share of frames stayed under, e.g. 0.99.
    double Percentile(double share) const;
};

// What Smooth mode did, for the title bar and the log.
struct SmoothStats {
    uint32_t newFrames = 0;  // real (non-repeat) frames from the card
    uint32_t inBetween = 0;  // in-between frames shown
    uint32_t held = 0;       // real frames that waited for their slot
    double holdSum = 0.0;    // how long they waited, ms
    double holdMax = 0.0;
    // How the repeats were told apart, for the log.
    uint32_t captures = 0;      // frames from the card
    uint32_t repeats = 0;       // of those, repeats
    uint32_t locked = 0;        // captured while following the 30 fps pattern
    uint32_t made = 0;          // in-between frames made (shown or not)
    double repeatDiffSum = 0.0; // average difference of repeats, in levels
    double newDiffSum = 0.0;    // and of new frames
};

class App {
public:
    // options: what this run uses. saved: what the settings file holds,
    // which the settings menu changes and writes back.
    App(const Options& options, const Options& saved);
    ~App();

    // Returns the process exit code.
    int Run();

private:
    bool CreateMainWindow();
    bool StartDevices();
    void StartAudio();
    void StopDevices();
    void RestartDevices();
    void RequestRestart();  // restarts capture soon, from the message loop
    bool StartRenderThread();
    void StopRenderThread();
    void WakeRenderThread();
    static DWORD WINAPI RenderThreadProc(void* param);
    void RenderLoop();

    // Settings panel, settings button and toasts. These run on the window thread.
    void OpenPanel();
    void ClosePanel();
    void TogglePanel();
    void BuildPanelRows();
    void RefreshPanel();  // rebuilds the rows if the panel is open
    void SelectTab(int tab);
    void OnPanelRowClick(size_t row);
    void HandleSettingsCommand(UINT command);
    void AssignHotkey(int action, const Hotkey& key);
    void OnKeyCapture(UINT vk);
    void UpdateSystemMenu();
    void ShowToast(const std::wstring& text, UINT ms = 3000);
    void OnMouseMove(int x, int y);
    void OnMouseLeave();
    bool OnClick(int x, int y);  // true if the click hit the button or the panel
    void OnMouseWheel(int delta);
    void SetVideoMessage(const std::wstring& title, const std::wstring& body);
    void RefreshVideoMessage();
    void WatchCapture();
    void CheckSetup(double inputFps);
    void PushOverlay();
    OverlayLayout CurrentLayout() const;

    void ToggleMute();
    void SaveWindowPlacement();
    void SetVsync(bool on);
    void SetFullRange(bool on);
    void SetShowStats(bool on);
    void SetSmooth(bool on);
    void SetUpscaler(UpscalerKind kind);
    void UpdateTitle();
    void LogDelay();
    void ToggleFullscreen();
    void ShowError(const std::wstring& text);

    bool OnKeyDown(UINT vk, LPARAM lp);
    std::wstring KeyText(HotkeyAction action) const;  // "" if the action has no key
    void RunHotkey(HotkeyAction action);
    void TakeScreenshot();
    void ToggleRecording();
    void StartRecording();
    void StopRecording();
    void PickSaveFolder();
    std::wstring RecordingFolderText();

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    Options options_;
    Options saved_;
    HWND hwnd_ = nullptr;
    bool quitPosted_ = false;
    bool lastRunCrashed_ = false;  // told on screen once the window shows

    Renderer renderer_;
    Recorder recorder_;           // before capture_ and audio_, which hand it frames
    bool pausedByMinimize_ = false;
    VideoCapture capture_;
    AudioPassthrough audio_;
    ScreenshotSaver screenshot_;
    std::wstring saveNote_;       // shown with the next "saved" message
    std::wstring videoName_;
    VideoDevice video_;
    bool captureRunning_ = false;
    bool restarting_ = false;     // RestartDevices is running
    bool restartPosted_ = false;  // a restart message is waiting

    // What the settings panel listed when it was last opened.
    std::vector<VideoDevice> menuVideoDevices_;
    std::vector<VideoFormat> menuFormats_;
    std::vector<AudioDevice> menuAudioDevices_;

    // The window thread's overlay state, and the copy the render thread reads.
    OverlayState ui_;
    std::mutex overlayMutex_;
    OverlayState sharedOverlay_;
    std::atomic<uint32_t> overlayVersion_{0};
    UINT expanded_ = 0;           // which list in the panel is open (0 = none)
    POINT lastMouse_ = {-1, -1};
    bool trackingMouse_ = false;  // asked Windows for WM_MOUSELEAVE
    bool lastClickUsed_ = false;  // the last click hit the button or the panel
    bool panelJustOpened_ = false;  // the last click opened the panel with the button
    bool cursorHidden_ = false;   // fullscreen: the pointer is hidden until the mouse moves
    int capturingKey_ = -1;       // the hotkey row waiting for a new key, or -1
    std::atomic<bool> videoFlowing_{false};  // frames arrive, so each one redraws
    LONGLONG captureStartQpc_ = 0;
    LONGLONG lastReopenQpc_ = 0;  // when WatchCapture last opened the card again
    int reopenCount_ = 0;         // tries since the last frame
    bool formatWarned_ = false;   // the format note was checked for this capture
    bool fpsWarned_ = false;      // the low frame rate note was shown
    int lowFpsSeconds_ = 0;       // seconds in a row with too few frames

    bool fullscreen_ = false;
    WINDOWPLACEMENT windowedPlacement_ = {sizeof(WINDOWPLACEMENT)};

    // The render thread draws every frame, so window messages (mouse moves,
    // title updates, dragging the window, menus) never delay one.
    HANDLE renderThread_ = nullptr;
    HANDLE stopEvent_ = nullptr;  // manual reset: the render thread should exit
    HANDLE wakeEvent_ = nullptr;  // auto reset: resize and redraw
    std::atomic<uint64_t> framesOverwritten_{0};
    std::atomic<bool> justInTime_{false};  // with vsync: present just before the refresh
    std::atomic<bool> smooth_{false};      // Smooth mode: in-between frames for 30 fps games
    std::atomic<bool> smoothEven_{false};  // Smooth mode: even timing (see EvenPacer)
    std::atomic<double> smoothGpuMs_{-1.0};  // GPU time of a recent in-between frame
    std::atomic<double> restoreGpuMs_{-1.0};  // GPU time of a recent Restore pass
    std::atomic<double> unstretchGpuMs_{-1.0};  // the same for Unstretch

    // Delay stats, filled by the render thread.
    LARGE_INTEGER qpcFrequency_ = {};
    std::mutex statsMutex_;
    DelayStats titleStats_;  // reset every second
    DelayStats logStats_;    // reset every 10 seconds
    SmoothStats titleSmooth_;
    SmoothStats logSmooth_;
    uint32_t titlePresented_ = 0;

    LONGLONG titleStart_ = 0;
    uint64_t titleCapturedStart_ = 0;
    uint64_t titleSkippedStart_ = 0;
    int titleTicks_ = 0;
};

}  // namespace lumo
