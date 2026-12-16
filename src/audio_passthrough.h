// Plays the capture card's audio input on the default speakers or
// headphones with WASAPI, keeping only a few milliseconds queued.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

#include "device_info.h"
#include "recorder.h"

namespace lumo {

class AudioPassthrough {
public:
    AudioPassthrough() = default;
    ~AudioPassthrough();

    AudioPassthrough(const AudioPassthrough&) = delete;
    AudioPassthrough& operator=(const AudioPassthrough&) = delete;

    bool Start(const AudioDevice& input);
    void Stop();

    void SetMuted(bool muted) { muted_ = muted; }
    bool Muted() const { return muted_.load(); }
    bool Running() const { return thread_ != nullptr; }

    // Average output delay we keep queued, in milliseconds (for stats).
    double QueuedMs() const { return queuedMs_.load(); }
    uint64_t PacketsDropped() const { return dropped_.load(); }

    // The recorder gets a copy of each sound packet after it has been played.
    void SetRecorder(Recorder* recorder) { recorder_ = recorder; }
    // The input's sound format, or present = false when no sound is running.
    RecordAudioFormat Format() const;

private:
    static DWORD WINAPI ThreadProc(void* param);
    void Run();
    bool RunSession();  // returns false if it should not be retried

    AudioDevice input_;
    HANDLE thread_ = nullptr;
    HANDLE stopEvent_ = nullptr;
    std::atomic<bool> muted_{false};
    std::atomic<double> queuedMs_{0.0};
    std::atomic<uint64_t> dropped_{0};
    std::atomic<Recorder*> recorder_{nullptr};
    mutable std::mutex formatMutex_;
    RecordAudioFormat format_;
};

}  // namespace lumo
