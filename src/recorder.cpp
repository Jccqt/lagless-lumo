#include "recorder.h"

#include <mfapi.h>
#include <mferror.h>
#include <mftransform.h>
#include <codecapi.h>

#include <algorithm>
#include <cstring>

#include "frame_copy.h"
#include "log.h"
#include "paths.h"

namespace lumo {

using Microsoft::WRL::ComPtr;

namespace {

constexpr LONGLONG kSecond = 10000000;          // 100 ns units
constexpr size_t kMaxVideoQueued = 2;           // frames waiting for the encoder
constexpr size_t kMaxAudioQueued = 400;         // sound packets (a few seconds)
constexpr LONGLONG kAudioSlack = kSecond / 25;  // 40 ms

bool SameFormat(const RecordAudioFormat& a, const RecordAudioFormat& b) {
    return a.present && b.present && a.sampleRate == b.sampleRate && a.channels == b.channels &&
           a.bitsPerSample == b.bitsPerSample && a.isFloat == b.isFloat &&
           a.blockAlign == b.blockAlign;
}

// One input sample as a 16-bit value.
int16_t ReadSample(const BYTE* p, const RecordAudioFormat& f) {
    if (f.isFloat && f.bitsPerSample == 32) {
        float v;
        std::memcpy(&v, p, sizeof(v));
        v = std::clamp(v, -1.0f, 1.0f);
        return static_cast<int16_t>(v * 32767.0f);
    }
    switch (f.bitsPerSample) {
        case 16: {
            int16_t v;
            std::memcpy(&v, p, sizeof(v));
            return v;
        }
        case 24: return static_cast<int16_t>(p[1] | (p[2] << 8));
        case 32: return static_cast<int16_t>(p[2] | (p[3] << 8));
        case 8: return static_cast<int16_t>((p[0] - 128) << 8);
        default: return 0;
    }
}

// What the encoder Windows picked is called, and whether it is on the graphics card.
void LogEncoder(IMFSinkWriter* writer, DWORD stream) {
    ComPtr<IMFSinkWriterEx> ex;
    if (FAILED(writer->QueryInterface(IID_PPV_ARGS(&ex)))) return;
    for (DWORD i = 0; i < 8; ++i) {
        GUID category = GUID_NULL;
        ComPtr<IMFTransform> transform;
        if (FAILED(ex->GetTransformForStream(stream, i, &category, &transform))) break;
        if (category != MFT_CATEGORY_VIDEO_ENCODER) continue;
        ComPtr<IMFAttributes> attributes;
        wchar_t name[256] = L"(unnamed)";
        bool hardware = false;
        if (SUCCEEDED(transform->GetAttributes(&attributes)) && attributes) {
            attributes->GetString(MFT_FRIENDLY_NAME_Attribute, name, 256, nullptr);
            UINT32 length = 0;
            hardware = SUCCEEDED(attributes->GetStringLength(MFT_ENUM_HARDWARE_URL_Attribute, &length));
        }
        Log(L"Recording: video encoder \"%s\" (%s).", name,
            hardware ? L"graphics card" : L"processor");
        return;
    }
}

}  // namespace

LONGLONG Recorder::Now100ns() const {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const LONGLONG f = frequency_.QuadPart;
    return now.QuadPart / f * kSecond + now.QuadPart % f * kSecond / f;
}

bool Recorder::Start(const std::wstring& path, double fps, bool fullRange,
                     const RecordAudioFormat& audio, HWND window, UINT message) {
    if (thread_.joinable()) return false;
    QueryPerformanceFrequency(&frequency_);
    path_ = path;
    fps_ = fps > 1.0 && fps < 1000.0 ? fps : 60.0;
    fullRange_ = fullRange;
    audio_ = audio;
    window_ = window;
    message_ = message;
    quit_ = false;
    video_.clear();
    audio_queue_.clear();
    writer_.Reset();
    failed_ = false;
    failure_.clear();
    lastVideoTime_ = -1;
    audioFramesWritten_ = 0;
    videoDropped_ = 0;
    pausedTotal100_ = 0;
    paused_ = false;
    start100_ = Now100ns();
    recording_ = true;
    thread_ = std::thread([this] { Run(); });
    Log(L"Recording to %s (%.2f fps, sound: %s).", path.c_str(), fps_,
        audio.present ? L"yes" : L"no");
    return true;
}

void Recorder::Stop() {
    recording_ = false;
    if (!thread_.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    wake_.notify_one();
    thread_.join();
    paused_ = false;
    std::lock_guard<std::mutex> lock(mutex_);
    video_.clear();
    audio_queue_.clear();
}

void Recorder::Pause() {
    if (!recording_ || paused_) return;
    pauseStart100_ = Now100ns();
    paused_ = true;
    Log(L"Recording paused.");
}

void Recorder::Resume() {
    if (!paused_) return;
    pausedTotal100_ += Now100ns() - pauseStart100_;
    paused_ = false;
    Log(L"Recording resumed.");
}

double Recorder::Seconds() const {
    if (!recording_) return 0.0;
    const LONGLONG now = Now100ns();
    LONGLONG t = now - start100_ - pausedTotal100_.load();
    if (paused_) t -= now - pauseStart100_;
    return static_cast<double>(std::max<LONGLONG>(0, t)) / kSecond;
}

void Recorder::PushVideo(IMFSample* sample, const FrameFormat& format, LONGLONG arrivalQpc) {
    if (!sample || !recording_.load(std::memory_order_relaxed) || paused_.load()) return;
    const LONGLONG f = frequency_.QuadPart;
    const LONGLONG time =
        arrivalQpc / f * kSecond + arrivalQpc % f * kSecond / f - start100_ - pausedTotal100_.load();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (video_.size() >= kMaxVideoQueued) {
            videoDropped_++;  // the encoder is behind; the live picture never waits for it
            return;
        }
        video_.push_back(VideoItem{sample, format, time});
    }
    wake_.notify_one();
}

void Recorder::PushAudio(const BYTE* data, UINT32 frames, bool silent, UINT64 qpcPosition100ns,
                         const RecordAudioFormat& format) {
    if (frames == 0 || !recording_.load(std::memory_order_relaxed) || paused_.load()) return;
    if (!SameFormat(format, audio_)) return;
    const LONGLONG position =
        qpcPosition100ns ? static_cast<LONGLONG>(qpcPosition100ns) : Now100ns();
    AudioItem item;
    item.frames = frames;
    item.time = position - start100_ - pausedTotal100_.load();
    if (!silent && data) item.data.assign(data, data + static_cast<size_t>(frames) * format.blockAlign);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (audio_queue_.size() >= kMaxAudioQueued) return;
        audio_queue_.push_back(std::move(item));
    }
    wake_.notify_one();
}

void Recorder::Report(bool ok, const std::wstring& text) {
    auto* message = new std::wstring(text);
    if (!PostMessageW(window_, message_, ok ? 1 : 0, reinterpret_cast<LPARAM>(message))) {
        delete message;
    }
}

bool Recorder::OpenWriter(UINT32 width, UINT32 height, bool hardware, bool withAudio) {
    ComPtr<IMFAttributes> attributes;
    if (FAILED(MFCreateAttributes(&attributes, 2))) return false;
    attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, hardware ? TRUE : FALSE);
    attributes->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);

    ComPtr<IMFSinkWriter> writer;
    HRESULT hr = MFCreateSinkWriterFromURL(path_.c_str(), nullptr, attributes.Get(), &writer);
    if (FAILED(hr)) {
        Log(L"Recording: could not create the file (0x%08lX).", static_cast<unsigned long>(hr));
        return false;
    }

    // Picture: H.264, about 20 Mbit/s for 1080p at 60 fps, scaled by size and rate.
    const UINT32 fpsNum = static_cast<UINT32>(fps_ * 1000.0 + 0.5);
    const UINT32 fpsDen = 1000;
    const double pixelsPerSecond = static_cast<double>(width) * height * fps_;
    const UINT32 bitrate = static_cast<UINT32>(
        std::clamp(20e6 * pixelsPerSecond / (1920.0 * 1080.0 * 60.0), 4e6, 50e6));

    ComPtr<IMFMediaType> out, in;
    DWORD videoStream = 0;
    hr = MFCreateMediaType(&out);
    if (SUCCEEDED(hr)) {
        out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        out->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
        out->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
        MFSetAttributeSize(out.Get(), MF_MT_FRAME_SIZE, width, height);
        MFSetAttributeRatio(out.Get(), MF_MT_FRAME_RATE, fpsNum, fpsDen);
        MFSetAttributeRatio(out.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = writer->AddStream(out.Get(), &videoStream);
    }
    if (SUCCEEDED(hr)) hr = MFCreateMediaType(&in);
    if (SUCCEEDED(hr)) {
        in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        in->SetUINT32(MF_MT_DEFAULT_STRIDE, width);
        in->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE,
                      fullRange_ ? MFNominalRange_0_255 : MFNominalRange_16_235);
        MFSetAttributeSize(in.Get(), MF_MT_FRAME_SIZE, width, height);
        MFSetAttributeRatio(in.Get(), MF_MT_FRAME_RATE, fpsNum, fpsDen);
        MFSetAttributeRatio(in.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = writer->SetInputMediaType(videoStream, in.Get(), nullptr);
    }
    if (FAILED(hr)) {
        Log(L"Recording: the video encoder did not accept the format (0x%08lX).",
            static_cast<unsigned long>(hr));
        return false;
    }

    // Sound: AAC at 192 kbit/s. The encoder takes 44.1 or 48 kHz, mono or stereo.
    DWORD audioStream = 0;
    bool hasAudio = false;
    if (withAudio) {
        const UINT32 channels = audio_.channels == 1 ? 1 : 2;
        ComPtr<IMFMediaType> aout, ain;
        hr = MFCreateMediaType(&aout);
        if (SUCCEEDED(hr)) {
            aout->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            aout->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
            aout->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            aout->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, audio_.sampleRate);
            aout->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
            aout->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);
            hr = writer->AddStream(aout.Get(), &audioStream);
        }
        if (SUCCEEDED(hr)) hr = MFCreateMediaType(&ain);
        if (SUCCEEDED(hr)) {
            ain->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            ain->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            ain->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            ain->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, audio_.sampleRate);
            ain->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
            ain->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, channels * 2);
            ain->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, audio_.sampleRate * channels * 2);
            hr = writer->SetInputMediaType(audioStream, ain.Get(), nullptr);
        }
        if (FAILED(hr)) {
            Log(L"Recording: the sound encoder did not accept the format (0x%08lX).",
                static_cast<unsigned long>(hr));
            return false;
        }
        hasAudio = true;
        outChannels_ = channels;
    }

    hr = writer->BeginWriting();
    if (FAILED(hr)) {
        Log(L"Recording: could not start writing (0x%08lX).", static_cast<unsigned long>(hr));
        return false;
    }
    writer_ = writer;
    videoStream_ = videoStream;
    audioStream_ = audioStream;
    hasAudio_ = hasAudio;
    width_ = width;
    height_ = height;
    Log(L"Recording: %ux%u H.264 at %u kbit/s%s.", width, height, bitrate / 1000,
        hasAudio ? L", AAC sound" : L", no sound");
    LogEncoder(writer.Get(), videoStream);
    return true;
}

void Recorder::CloseWriter(bool finish) {
    if (!writer_) return;
    if (finish) {
        const HRESULT hr = writer_->Finalize();
        if (FAILED(hr)) {
            Log(L"Recording: could not finish the file (0x%08lX).", static_cast<unsigned long>(hr));
            if (!failed_) {
                failed_ = true;
                failure_ = L"Could not finish the recording file.";
            }
        }
    }
    writer_.Reset();
}

bool Recorder::WriteVideo(const std::vector<uint8_t>& nv12, LONGLONG time) {
    if (time <= lastVideoTime_) time = lastVideoTime_ + 1;
    ComPtr<IMFMediaBuffer> buffer;
    ComPtr<IMFSample> sample;
    const DWORD size = static_cast<DWORD>(nv12.size());
    if (FAILED(MFCreateMemoryBuffer(size, &buffer))) return false;
    BYTE* dst = nullptr;
    if (FAILED(buffer->Lock(&dst, nullptr, nullptr))) return false;
    std::memcpy(dst, nv12.data(), size);
    buffer->Unlock();
    buffer->SetCurrentLength(size);
    if (FAILED(MFCreateSample(&sample)) || FAILED(sample->AddBuffer(buffer.Get()))) return false;
    sample->SetSampleTime(time);
    sample->SetSampleDuration(static_cast<LONGLONG>(kSecond / fps_));
    const HRESULT hr = writer_->WriteSample(videoStream_, sample.Get());
    if (FAILED(hr)) {
        Log(L"Recording: could not write a frame (0x%08lX).", static_cast<unsigned long>(hr));
        return false;
    }
    lastVideoTime_ = time;
    return true;
}

bool Recorder::WritePcm(const int16_t* samples, UINT32 frames) {
    if (!hasAudio_ || frames == 0) return true;
    const DWORD size = frames * outChannels_ * 2;
    ComPtr<IMFMediaBuffer> buffer;
    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateMemoryBuffer(size, &buffer))) return false;
    BYTE* dst = nullptr;
    if (FAILED(buffer->Lock(&dst, nullptr, nullptr))) return false;
    if (samples) std::memcpy(dst, samples, size);
    else std::memset(dst, 0, size);
    buffer->Unlock();
    buffer->SetCurrentLength(size);
    if (FAILED(MFCreateSample(&sample)) || FAILED(sample->AddBuffer(buffer.Get()))) return false;
    const UINT64 rate = audio_.sampleRate;
    sample->SetSampleTime(static_cast<LONGLONG>(audioFramesWritten_ * kSecond / rate));
    sample->SetSampleDuration(static_cast<LONGLONG>(static_cast<UINT64>(frames) * kSecond / rate));
    const HRESULT hr = writer_->WriteSample(audioStream_, sample.Get());
    if (FAILED(hr)) {
        // Keep the picture going; the rest of the file has no sound.
        Log(L"Recording: could not write sound (0x%08lX); recording goes on without it.",
            static_cast<unsigned long>(hr));
        hasAudio_ = false;
        return false;
    }
    audioFramesWritten_ += frames;
    return true;
}

void Recorder::WriteSilence(LONGLONG duration) {
    if (!hasAudio_ || duration <= 0) return;
    UINT64 frames = static_cast<UINT64>(duration) * audio_.sampleRate / kSecond;
    const UINT32 chunk = std::max<UINT32>(1, audio_.sampleRate / 10);
    while (frames > 0 && hasAudio_) {
        const UINT32 n = static_cast<UINT32>(std::min<UINT64>(frames, chunk));
        WritePcm(nullptr, n);
        frames -= n;
    }
}

void Recorder::WriteAudio(const AudioItem& item) {
    if (!hasAudio_) return;
    const LONGLONG expected =
        static_cast<LONGLONG>(audioFramesWritten_ * kSecond / audio_.sampleRate);
    if (item.time - expected > kAudioSlack) {
        WriteSilence(item.time - expected);  // a gap: the card sent no sound for a while
    } else if (expected - item.time > kAudioSlack) {
        return;  // already covered (by silence written while no sound came)
    }
    const UINT32 inChannels = audio_.channels;
    const UINT32 bytesPerSample = audio_.bitsPerSample / 8;
    pcm_.assign(static_cast<size_t>(item.frames) * outChannels_, 0);
    if (!item.data.empty()) {
        for (UINT32 i = 0; i < item.frames; ++i) {
            const BYTE* frame = item.data.data() + static_cast<size_t>(i) * audio_.blockAlign;
            for (UINT32 c = 0; c < outChannels_; ++c) {
                const UINT32 from = std::min(c, inChannels - 1);
                pcm_[static_cast<size_t>(i) * outChannels_ + c] =
                    ReadSample(frame + from * bytesPerSample, audio_);
            }
        }
    }
    WritePcm(pcm_.data(), item.frames);
}

void Recorder::Run() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool audioUsable = audio_.present && audio_.channels > 0 &&
                             (audio_.sampleRate == 44100 || audio_.sampleRate == 48000) &&
                             (audio_.bitsPerSample == 8 || audio_.bitsPerSample == 16 ||
                              audio_.bitsPerSample == 24 || audio_.bitsPerSample == 32);
    if (audio_.present && !audioUsable) {
        Log(L"Recording: the sound format (%u Hz, %u bits) can't be recorded; recording without sound.",
            audio_.sampleRate, audio_.bitsPerSample);
    }

    std::vector<uint8_t> nv12;
    std::deque<VideoItem> videos;
    std::deque<AudioItem> sounds;
    bool quit = false;
    while (!quit && !failed_) {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return quit_ || !video_.empty() || !audio_queue_.empty(); });
            quit = quit_;
            videos.swap(video_);
            sounds.swap(audio_queue_);
        }
        for (VideoItem& item : videos) {
            UINT32 width = 0, height = 0;
            const bool copied = CopyFrameToNv12(item.sample.Get(), item.format, nv12, width, height);
            item.sample.Reset();  // back to the card's pool right away
            if (!copied) continue;
            if (writer_ && (width != width_ || height != height_)) {
                failed_ = true;
                failure_ = L"Recording stopped because the picture size changed. The file is saved.";
                break;
            }
            if (!writer_) {
                // The graphics card's encoder first, then the processor's.
                bool ok = false;
                for (int attempt = 0; attempt < 4 && !ok; ++attempt) {
                    const bool hardware = attempt < 2;
                    const bool withAudio = audioUsable && attempt % 2 == 0;
                    if (attempt % 2 == 1) {
                        if (!audioUsable) continue;  // same as the try before
                        Log(L"Recording: trying without sound.");
                    }
                    if (!OpenWriter(width, height, hardware, withAudio)) {
                        DeleteFileW(path_.c_str());
                        continue;
                    }
                    if (hasAudio_) WriteSilence(std::max<LONGLONG>(0, item.time));
                    ok = WriteVideo(nv12, item.time);
                    if (!ok) {
                        writer_.Reset();
                        DeleteFileW(path_.c_str());
                    }
                }
                if (!ok) {
                    failed_ = true;
                    failure_ = L"Could not start recording. Details are in the log file.";
                    break;
                }
                continue;
            }
            if (!WriteVideo(nv12, item.time)) {
                failed_ = true;
                failure_ = L"Recording stopped because a frame could not be written. The file is saved.";
                break;
            }
            // No sound coming in (no HDMI sound): keep the sound track in step.
            if (hasAudio_) {
                const LONGLONG audioTime =
                    static_cast<LONGLONG>(audioFramesWritten_ * kSecond / audio_.sampleRate);
                if (item.time - audioTime > kSecond / 2) WriteSilence(item.time - kSecond / 10 - audioTime);
            }
        }
        videos.clear();
        if (writer_) {
            for (const AudioItem& item : sounds) WriteAudio(item);
        }
        sounds.clear();
    }
    recording_ = false;

    const bool started = writer_ != nullptr;
    CloseWriter(true);
    if (videoDropped_ > 0) {
        Log(L"Recording: %llu frames were left out because the encoder was busy.",
            static_cast<unsigned long long>(videoDropped_.load()));
    }
    if (!started && !failed_) {
        Report(false, L"Nothing was recorded, because no picture came in.");
    } else if (failed_) {
        Log(L"Recording: %s", failure_.c_str());
        Report(false, failure_);
    } else {
        Log(L"Recording saved: %s", path_.c_str());
        Report(true, L"Recording saved: " + FileNameOf(path_));
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

}  // namespace lumo
