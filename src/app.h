// The application: window, main loop, keys, and the title-bar stats.
#pragma once

#include <windows.h>

#include <memory>
#include <string>

#include "audio_passthrough.h"
#include "options.h"
#include "renderer.h"
#include "video_capture.h"

namespace lumo {

class App {
public:
    explicit App(const Options& options);
    ~App();

    // Returns the process exit code.
    int Run();

private:
    bool CreateMainWindow();
    bool StartDevices();
    void MainLoop();
    void OnNewFrame();
    void UpdateTitle(bool force);
    void ToggleFullscreen();
    void ShowError(const std::wstring& text);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    Options options_;
    HWND hwnd_ = nullptr;
    bool quit_ = false;

    Renderer renderer_;
    VideoCapture capture_;
    AudioPassthrough audio_;
    std::wstring videoName_;

    bool fullscreen_ = false;
    WINDOWPLACEMENT windowedPlacement_ = {sizeof(WINDOWPLACEMENT)};
    bool showStats_ = true;
    bool needsRedraw_ = false;

    // Stats for the title bar, reset every second.
    LARGE_INTEGER qpcFrequency_ = {};
    LONGLONG statsStart_ = 0;
    uint64_t statsCapturedStart_ = 0;
    uint64_t statsReplacedStart_ = 0;
    uint32_t statsPresented_ = 0;
    double statsLatencySum_ = 0.0;
    double statsLatencyMax_ = 0.0;
};

}  // namespace lumo
