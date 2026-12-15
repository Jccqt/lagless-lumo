// Reads frames from a capture device with Media Foundation and always
// keeps only the newest one, so the screen never shows an old frame.
#pragma once

#include <windows.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "device_info.h"
#include "options.h"

namespace lumo {

// One format the device offers, as reported by Media Foundation.
struct VideoFormat {
    GUID subtype = GUID_NULL;
    UINT32 width = 0;
    UINT32 height = 0;
    UINT32 fpsNum = 0;
    UINT32 fpsDen = 1;
    DWORD typeIndex = 0;

    double Fps() const { return fpsDen ? static_cast<double>(fpsNum) / fpsDen : 0.0; }
    std::wstring Describe() const;
};

std::wstring SubtypeName(const GUID& subtype);

// The format frames arrive in after any decoding. Always NV12 or YUY2.
struct FrameFormat {
    GUID subtype = GUID_NULL;
    UINT32 width = 0;
    UINT32 height = 0;
    LONG stride = 0;
    uint32_t generation = 0;  // changes whenever the format changes
};

struct CapturedFrame {
    Microsoft::WRL::ComPtr<IMFSample> sample;
    FrameFormat format;
    LONGLONG arrivalQpc = 0;  // when ReadSample returned it
};

// Lists the formats a device offers (opens the device briefly).
std::vector<VideoFormat> ListVideoFormats(const VideoDevice& device);

class VideoCapture {
public:
    VideoCapture() = default;
    ~VideoCapture();

    VideoCapture(const VideoCapture&) = delete;
    VideoCapture& operator=(const VideoCapture&) = delete;

    // Opens the device and picks a format. Logs and returns false on failure.
    bool Open(const VideoDevice& device, const Options& options);

    // Starts the capture thread. Frames are announced with FrameEvent().
    bool Start();
    void Stop();

    // Auto-reset event, set whenever a new frame is ready.
    HANDLE FrameEvent() const { return frameEvent_; }

    // Takes the newest frame if there is one the caller has not seen.
    bool TakeLatest(CapturedFrame& frame);

    const VideoFormat& NativeFormat() const { return native_; }
    // Every format the open device offers.
    std::vector<VideoFormat> Formats() const;
    bool Connected() const { return connected_.load(); }

    uint64_t FramesCaptured() const { return framesCaptured_.load(); }
    uint64_t FramesReplaced() const { return framesReplaced_.load(); }

private:
    static DWORD WINAPI ThreadProc(void* param);
    void Run();
    bool OpenReader();
    void CloseReader();
    bool ConfigureFormat();
    bool ReadOutputFormat();

    VideoDevice device_;
    Options options_;
    VideoFormat native_;
    mutable std::mutex formatsMutex_;
    std::vector<VideoFormat> formats_;

    std::mutex readerMutex_;  // guards source_ and reader_
    Microsoft::WRL::ComPtr<IMFMediaSource> source_;
    Microsoft::WRL::ComPtr<IMFSourceReader> reader_;

    HANDLE thread_ = nullptr;
    HANDLE frameEvent_ = nullptr;
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};

    std::mutex mutex_;
    CapturedFrame latest_;
    bool hasNew_ = false;
    FrameFormat format_;

    std::atomic<uint64_t> framesCaptured_{0};
    std::atomic<uint64_t> framesReplaced_{0};
};

}  // namespace lumo
