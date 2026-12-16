// The application: window, keys, title-bar stats, and the render thread.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "audio_passthrough.h"
#include "options.h"
#include "renderer.h"
#include "video_capture.h"

namespace lumo {

// Where a frame's in-app delay goes, from arriving to being handed to Windows.
enum DelayStage { kStageWake, kStageCopy, kStageWait, kStagePresent, kStageCount };

struct DelayStats {
    uint32_t frames = 0;
    double totalSum = 0.0;
    double totalMax = 0.0;
    double stageSum[kStageCount] = {};
    double stageMax[kStageCount] = {};
    double slowest[kStageCount] = {};  // the stages of the slowest frame
    // How many frames took each 0.01 ms of total delay, for the worst-1% figure.
    // The last bin also counts anything slower.
    static constexpr int kBins = 500;
    static constexpr double kBinMs = 0.01;
    uint16_t histogram[kBins] = {};
    uint32_t overOneMs = 0;  // frames whose total delay passed 1 ms

    void Add(const double stages[kStageCount]);
    // The delay that this share of frames stayed under, e.g. 0.99.
    double Percentile(double share) const;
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
    bool StartRenderThread();
    void StopRenderThread();
    void WakeRenderThread();
    static DWORD WINAPI RenderThreadProc(void* param);
    void RenderLoop();

    void ShowSettingsMenu(POINT screenPoint);
    void HandleMenuCommand(UINT command);
    void SetVsync(bool on);
    void SetFullRange(bool on);
    void SetShowStats(bool on);
    void UpdateTitle();
    void LogDelay();
    void ToggleFullscreen();
    void ShowError(const std::wstring& text);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    Options options_;
    Options saved_;
    HWND hwnd_ = nullptr;
    bool quitPosted_ = false;

    Renderer renderer_;
    VideoCapture capture_;
    AudioPassthrough audio_;
    std::wstring videoName_;
    VideoDevice video_;
    bool captureRunning_ = false;

    // What the settings menu listed when it was last opened.
    std::vector<VideoDevice> menuVideoDevices_;
    std::vector<VideoFormat> menuFormats_;
    std::vector<AudioDevice> menuAudioDevices_;

    bool fullscreen_ = false;
    WINDOWPLACEMENT windowedPlacement_ = {sizeof(WINDOWPLACEMENT)};

    // The render thread draws every frame, so window messages (mouse moves,
    // title updates, dragging the window, menus) never delay one.
    HANDLE renderThread_ = nullptr;
    HANDLE stopEvent_ = nullptr;  // manual reset: the render thread should exit
    HANDLE wakeEvent_ = nullptr;  // auto reset: resize and redraw
    std::atomic<uint64_t> framesOverwritten_{0};

    // Delay stats, filled by the render thread.
    LARGE_INTEGER qpcFrequency_ = {};
    std::mutex statsMutex_;
    DelayStats titleStats_;  // reset every second
    DelayStats logStats_;    // reset every 10 seconds
    uint32_t titlePresented_ = 0;

    LONGLONG titleStart_ = 0;
    uint64_t titleCapturedStart_ = 0;
    uint64_t titleSkippedStart_ = 0;
    int titleTicks_ = 0;
};

}  // namespace lumo
