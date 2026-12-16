// Records the capture card's picture and sound to an MP4 file.
//
// The render thread and the audio thread only hand over what they already
// have (a frame they are done with, a sound packet) and never wait. The
// recorder's own thread copies, encodes and writes. It uses the graphics
// card's video encoder when Windows offers one, and the processor if not.
#pragma once

#include <windows.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "video_capture.h"

namespace lumo {

// The sound format the recorder was told about when recording started.
struct RecordAudioFormat {
    bool present = false;
    UINT32 sampleRate = 0;
    UINT32 channels = 0;
    UINT32 bitsPerSample = 0;
    UINT32 blockAlign = 0;
    bool isFloat = false;
};

class Recorder {
public:
    Recorder() = default;
    ~Recorder() { Stop(); }
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    // Window thread. Starts recording to path. When the file is saved, or
    // recording fails, posts message to window with wParam 1 (saved) or 0
    // (failed) and lParam a new std::wstring* that the receiver deletes.
    bool Start(const std::wstring& path, double fps, bool fullRange, const RecordAudioFormat& audio,
               HWND window, UINT message);
    // Finishes the file and waits until it is saved.
    void Stop();
    void Pause();
    void Resume();

    bool Recording() const { return recording_.load(std::memory_order_relaxed); }
    bool Paused() const { return paused_.load(); }
    double Seconds() const;  // recorded time, without pauses
    const std::wstring& Path() const { return path_; }

    // Render thread: hand over a frame it has finished with. Never waits.
    void PushVideo(IMFSample* sample, const FrameFormat& format, LONGLONG arrivalQpc);
    // Audio thread: hand over a sound packet. Never waits on the encoder.
    // Packets in another format than the one recording started with are left out.
    void PushAudio(const BYTE* data, UINT32 frames, bool silent, UINT64 qpcPosition100ns,
                   const RecordAudioFormat& format);

private:
    struct VideoItem {
        Microsoft::WRL::ComPtr<IMFSample> sample;
        FrameFormat format;
        LONGLONG time = 0;  // 100 ns since the start, pauses left out
    };
    struct AudioItem {
        std::vector<BYTE> data;  // empty = silence
        UINT32 frames = 0;
        LONGLONG time = 0;
    };

    void Run();
    bool OpenWriter(UINT32 width, UINT32 height, bool hardware, bool withAudio);
    void CloseWriter(bool finish);
    bool WriteVideo(const std::vector<uint8_t>& nv12, LONGLONG time);
    void WriteAudio(const AudioItem& item);
    void WriteSilence(LONGLONG duration);
    bool WritePcm(const int16_t* samples, UINT32 frames);
    void Report(bool ok, const std::wstring& text);
    LONGLONG Now100ns() const;

    // Set by Start, read by the thread.
    std::wstring path_;
    double fps_ = 60.0;
    bool fullRange_ = false;
    RecordAudioFormat audio_;
    HWND window_ = nullptr;
    UINT message_ = 0;
    LARGE_INTEGER frequency_ = {};

    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool quit_ = false;
    std::deque<VideoItem> video_;
    std::deque<AudioItem> audio_queue_;
    std::atomic<bool> recording_{false};
    std::atomic<bool> paused_{false};
    LONGLONG start100_ = 0;       // when recording started
    LONGLONG pauseStart100_ = 0;  // when the current pause started
    std::atomic<LONGLONG> pausedTotal100_{0};
    std::atomic<uint64_t> videoDropped_{0};

    // Used only on the recorder thread.
    Microsoft::WRL::ComPtr<IMFSinkWriter> writer_;
    DWORD videoStream_ = 0;
    DWORD audioStream_ = 0;
    bool hasAudio_ = false;
    UINT32 width_ = 0;
    UINT32 height_ = 0;
    LONGLONG lastVideoTime_ = -1;
    UINT64 audioFramesWritten_ = 0;
    UINT32 outChannels_ = 2;
    std::vector<int16_t> pcm_;
    bool failed_ = false;
    std::wstring failure_;
};

}  // namespace lumo
