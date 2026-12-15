// The application: window, keys, title-bar stats, and the render thread.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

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

    void Add(const double stages[kStageCount]);
};

class App {
public:
    explicit App(const Options& options);
    ~App();

    // Returns the process exit code.
    int Run();

private:
    bool CreateMainWindow();
    bool StartDevices();
    void StopDevices();
    bool StartRenderThread();
    void StopRenderThread();
    void WakeRenderThread();
    static DWORD WINAPI RenderThreadProc(void* param);
    void RenderLoop();

    void UpdateTitle();
    void LogDelay();
    void ToggleFullscreen();
    void ShowError(const std::wstring& text);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    Options options_;
    HWND hwnd_ = nullptr;
    bool quitPosted_ = false;

    Renderer renderer_;
    VideoCapture capture_;
    AudioPassthrough audio_;
    std::wstring videoName_;
    bool captureRunning_ = false;

    bool fullscreen_ = false;
    WINDOWPLACEMENT windowedPlacement_ = {sizeof(WINDOWPLACEMENT)};
    bool showStats_ = true;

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
