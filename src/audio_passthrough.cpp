#include "audio_passthrough.h"

#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <memory>

#include "log.h"

using Microsoft::WRL::ComPtr;

namespace lumo {
namespace {

constexpr REFERENCE_TIME kCaptureBuffer = 200000;  // 20 ms, in 100 ns units
constexpr REFERENCE_TIME kRenderBuffer = 300000;   // 30 ms
constexpr double kMaxQueuedMs = 40.0;              // drop audio rather than fall behind

struct CoTaskMemDeleter {
    void operator()(void* p) const { CoTaskMemFree(p); }
};

}  // namespace

AudioPassthrough::~AudioPassthrough() { Stop(); }

RecordAudioFormat AudioPassthrough::Format() const {
    std::lock_guard<std::mutex> lock(formatMutex_);
    return format_;
}

bool AudioPassthrough::Start(const AudioDevice& input) {
    if (thread_) return true;
    input_ = input;
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    thread_ = CreateThread(nullptr, 0, &AudioPassthrough::ThreadProc, this, 0, nullptr);
    return thread_ != nullptr;
}

void AudioPassthrough::Stop() {
    if (thread_) {
        SetEvent(stopEvent_);
        WaitForSingleObject(thread_, 3000);
        CloseHandle(thread_);
        thread_ = nullptr;
    }
    if (stopEvent_) {
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }
}

DWORD WINAPI AudioPassthrough::ThreadProc(void* param) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    static_cast<AudioPassthrough*>(param)->Run();
    if (SUCCEEDED(hr)) CoUninitialize();
    return 0;
}

void AudioPassthrough::Run() {
    // Ask Windows to schedule this thread like professional audio software.
    DWORD taskIndex = 0;
    HANDLE task = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);

    while (WaitForSingleObject(stopEvent_, 0) == WAIT_TIMEOUT) {
        if (!RunSession()) break;
        // The device went away or the speakers changed: try again shortly.
        if (WaitForSingleObject(stopEvent_, 1000) != WAIT_TIMEOUT) break;
    }

    if (task) AvRevertMmThreadCharacteristics(task);
}

bool AudioPassthrough::RunSession() {
    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  IID_PPV_ARGS(&enumerator));
    if (FAILED(hr)) {
        Log(L"Audio: could not create the device enumerator: %s", HrToString(hr).c_str());
        return false;
    }

    ComPtr<IMMDevice> inputDevice;
    hr = enumerator->GetDevice(input_.id.c_str(), &inputDevice);
    if (FAILED(hr)) return true;  // unplugged; retry
    ComPtr<IMMDevice> outputDevice;
    hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &outputDevice);
    if (FAILED(hr)) {
        Log(L"Audio: no speakers or headphones found.");
        return true;
    }

    ComPtr<IAudioClient> captureClient;
    ComPtr<IAudioClient> renderClient;
    if (FAILED(inputDevice->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                     reinterpret_cast<void**>(captureClient.GetAddressOf()))) ||
        FAILED(outputDevice->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                      reinterpret_cast<void**>(renderClient.GetAddressOf())))) {
        Log(L"Audio: could not open the devices.");
        return true;
    }

    WAVEFORMATEX* rawFormat = nullptr;
    hr = captureClient->GetMixFormat(&rawFormat);
    if (FAILED(hr)) return true;
    std::unique_ptr<WAVEFORMATEX, CoTaskMemDeleter> format(rawFormat);

    HANDLE captureEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    struct EventCloser {
        HANDLE h;
        ~EventCloser() { CloseHandle(h); }
    } closer{captureEvent};

    hr = captureClient->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                   kCaptureBuffer, 0, format.get(), nullptr);
    if (FAILED(hr)) {
        Log(L"Audio: could not start the input: %s", HrToString(hr).c_str());
        return true;
    }
    captureClient->SetEventHandle(captureEvent);

    // The speakers may use another sample rate or channel count. Windows
    // converts for us, so the card's format is passed straight in.
    hr = renderClient->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                  AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                      AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                  kRenderBuffer, 0, format.get(), nullptr);
    if (FAILED(hr)) {
        Log(L"Audio: could not start the output: %s", HrToString(hr).c_str());
        return true;
    }

    ComPtr<IAudioCaptureClient> capture;
    ComPtr<IAudioRenderClient> render;
    if (FAILED(captureClient->GetService(IID_PPV_ARGS(&capture))) ||
        FAILED(renderClient->GetService(IID_PPV_ARGS(&render)))) {
        return true;
    }

    UINT32 renderBufferFrames = 0;
    renderClient->GetBufferSize(&renderBufferFrames);
    const UINT32 sampleRate = format->nSamplesPerSec;
    const UINT32 frameBytes = format->nBlockAlign;
    const UINT32 maxQueued = std::min<UINT32>(
        renderBufferFrames, static_cast<UINT32>(sampleRate * kMaxQueuedMs / 1000.0));

    Log(L"Audio: playing \"%s\" (%u Hz, %u channels) on the default output.",
        input_.name.c_str(), sampleRate, format->nChannels);

    // For the recorder, which only reads each packet after it has been played.
    RecordAudioFormat recordFormat;
    recordFormat.present = true;
    recordFormat.sampleRate = sampleRate;
    recordFormat.channels = format->nChannels;
    recordFormat.bitsPerSample = format->wBitsPerSample;
    recordFormat.blockAlign = frameBytes;
    recordFormat.isFloat = format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
    if (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE && format->cbSize >= 22) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(format.get());
        // The subformat's first part is the format tag (KSDATAFORMAT_SUBTYPE_IEEE_FLOAT).
        recordFormat.isFloat = ext->SubFormat.Data1 == WAVE_FORMAT_IEEE_FLOAT;
    }
    {
        std::lock_guard<std::mutex> lock(formatMutex_);
        format_ = recordFormat;
    }
    struct FormatClear {
        AudioPassthrough* self;
        ~FormatClear() {
            std::lock_guard<std::mutex> lock(self->formatMutex_);
            self->format_ = RecordAudioFormat{};
        }
    } formatClear{this};

    renderClient->Start();
    captureClient->Start();

    HANDLE waits[2] = {stopEvent_, captureEvent};
    bool keepGoing = true;
    while (true) {
        DWORD r = WaitForMultipleObjects(2, waits, FALSE, 500);
        if (r == WAIT_OBJECT_0) {
            keepGoing = false;
            break;
        }
        if (r == WAIT_TIMEOUT) continue;  // no audio right now (for example, no HDMI signal)

        UINT32 packetFrames = 0;
        hr = capture->GetNextPacketSize(&packetFrames);
        while (SUCCEEDED(hr) && packetFrames > 0) {
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            UINT64 qpcPosition = 0;
            hr = capture->GetBuffer(&data, &frames, &flags, nullptr, &qpcPosition);
            if (FAILED(hr)) break;

            UINT32 padding = 0;
            renderClient->GetCurrentPadding(&padding);
            queuedMs_ = 1000.0 * padding / sampleRate;

            if (!muted_ && frames > 0) {
                if (padding + frames > maxQueued) {
                    // The output is draining slower than the card fills it.
                    // Skip this packet so the delay does not grow.
                    dropped_++;
                } else {
                    const UINT32 toWrite = std::min(frames, renderBufferFrames - padding);
                    BYTE* out = nullptr;
                    if (toWrite > 0 && SUCCEEDED(render->GetBuffer(toWrite, &out))) {
                        if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                            render->ReleaseBuffer(toWrite, AUDCLNT_BUFFERFLAGS_SILENT);
                        } else {
                            std::memcpy(out, data, static_cast<size_t>(toWrite) * frameBytes);
                            render->ReleaseBuffer(toWrite, 0);
                        }
                    }
                }
            }
            if (Recorder* recorder = recorder_.load(std::memory_order_relaxed)) {
                recorder->PushAudio(data, frames, (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0,
                                    qpcPosition, recordFormat);
            }
            capture->ReleaseBuffer(frames);
            hr = capture->GetNextPacketSize(&packetFrames);
        }
        if (FAILED(hr)) {
            Log(L"Audio stopped: %s", HrToString(hr).c_str());
            break;
        }
    }

    captureClient->Stop();
    renderClient->Stop();
    return keepGoing;
}

}  // namespace lumo
