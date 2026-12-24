// Saves screenshots as PNG files on a low-priority thread of its own. The
// render thread only hands over the frame it already has, so taking a
// screenshot adds no delay to the live picture.
#pragma once

#include <windows.h>
#include <mfidl.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "video_capture.h"

namespace lumo {

// Writes 24-bit BGR pixels as a PNG file. Needs COM on this thread.
bool WritePng(const std::wstring& path, const std::vector<uint8_t>& bgr, UINT width, UINT height);

class ScreenshotSaver {
public:
    ScreenshotSaver() = default;
    ~ScreenshotSaver() { Stop(); }
    ScreenshotSaver(const ScreenshotSaver&) = delete;
    ScreenshotSaver& operator=(const ScreenshotSaver&) = delete;

    // When a file is saved or fails, posts message to window with wParam 1
    // (saved) or 0 (failed) and lParam a new std::wstring* the receiver deletes.
    void Start(HWND window, UINT message);
    void Stop();

    // Window thread: save the next frame to path. False if one is still saving.
    bool Request(const std::wstring& path, bool fullRange);

    // Render thread: cheap check, then hand over the frame just taken.
    bool Wanted() const { return wanted_.load(std::memory_order_relaxed); }
    void Offer(IMFSample* sample, const FrameFormat& format);

private:
    void Run();
    void Report(bool ok, const std::wstring& text);

    HWND window_ = nullptr;
    UINT message_ = 0;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool quit_ = false;
    std::atomic<bool> wanted_{false};
    std::atomic<bool> busy_{false};
    std::wstring path_;
    bool fullRange_ = false;
    Microsoft::WRL::ComPtr<IMFSample> sample_;
    FrameFormat format_;
};

}  // namespace lumo
