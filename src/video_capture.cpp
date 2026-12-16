#include "video_capture.h"

#include <avrt.h>
#include <mfapi.h>
#include <mferror.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "log.h"

using Microsoft::WRL::ComPtr;

namespace lumo {
namespace {

constexpr DWORD kVideoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

bool IsUncompressedSupported(const GUID& subtype) {
    return subtype == MFVideoFormat_NV12 || subtype == MFVideoFormat_YUY2;
}

GUID SubtypeFor(PixelFormat format) {
    switch (format) {
        case PixelFormat::NV12: return MFVideoFormat_NV12;
        case PixelFormat::YUY2: return MFVideoFormat_YUY2;
        case PixelFormat::MJPG: return MFVideoFormat_MJPG;
        case PixelFormat::RGB24: return MFVideoFormat_RGB24;
        default: return GUID_NULL;
    }
}

// Lower is better. Uncompressed formats need no decoding, so they add no
// decode delay and no compression artifacts.
int SubtypeCost(const GUID& subtype) {
    if (subtype == MFVideoFormat_NV12) return 0;
    if (subtype == MFVideoFormat_YUY2) return 1;
    if (subtype == MFVideoFormat_MJPG) return 3;
    return 5;  // needs a format converter
}

bool ReadFormat(IMFMediaType* type, VideoFormat& format) {
    if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &format.subtype))) return false;
    if (FAILED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &format.width, &format.height))) {
        return false;
    }
    if (FAILED(MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &format.fpsNum, &format.fpsDen)) ||
        format.fpsDen == 0) {
        format.fpsNum = 0;
        format.fpsDen = 1;
    }
    return true;
}

HRESULT CreateSource(const VideoDevice& device, IMFMediaSource** source) {
    ComPtr<IMFAttributes> attributes;
    HRESULT hr = MFCreateAttributes(&attributes, 2);
    if (FAILED(hr)) return hr;
    attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    attributes->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
                          device.symbolicLink.c_str());
    return MFCreateDeviceSource(attributes.Get(), source);
}

HRESULT CreateReader(IMFMediaSource* source, IMFSourceReader** reader) {
    ComPtr<IMFAttributes> attributes;
    HRESULT hr = MFCreateAttributes(&attributes, 3);
    if (FAILED(hr)) return hr;
    // Ask every component in the chain to keep as little buffered as it can.
    attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
    // Lets the reader add an MJPEG decoder or a color converter when the
    // chosen format is not NV12 or YUY2.
    attributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
    attributes->SetUINT32(MF_SOURCE_READER_DISCONNECT_MEDIASOURCE_ON_SHUTDOWN, TRUE);
    return MFCreateSourceReaderFromMediaSource(source, attributes.Get(), reader);
}

std::vector<VideoFormat> NativeFormats(IMFSourceReader* reader) {
    std::vector<VideoFormat> formats;
    for (DWORD i = 0;; ++i) {
        ComPtr<IMFMediaType> type;
        HRESULT hr = reader->GetNativeMediaType(kVideoStream, i, &type);
        if (hr == MF_E_NO_MORE_TYPES || FAILED(hr)) break;
        VideoFormat format;
        format.typeIndex = i;
        if (ReadFormat(type.Get(), format)) formats.push_back(format);
    }
    return formats;
}

}  // namespace

std::wstring SubtypeName(const GUID& subtype) {
    if (subtype == MFVideoFormat_NV12) return L"NV12";
    if (subtype == MFVideoFormat_YUY2) return L"YUY2";
    if (subtype == MFVideoFormat_MJPG) return L"MJPG";
    if (subtype == MFVideoFormat_RGB24) return L"RGB24";
    if (subtype == MFVideoFormat_RGB32) return L"RGB32";
    if (subtype == MFVideoFormat_I420) return L"I420";
    if (subtype == MFVideoFormat_H264) return L"H264";
    if (subtype == MFVideoFormat_P010) return L"P010";
    // Most video subtypes are a FOURCC in the first 4 bytes.
    wchar_t fourcc[5] = {};
    for (int i = 0; i < 4; ++i) {
        char c = static_cast<char>((subtype.Data1 >> (8 * i)) & 0xFF);
        fourcc[i] = (c >= 32 && c < 127) ? static_cast<wchar_t>(c) : L'?';
    }
    return fourcc;
}

std::wstring VideoFormat::Describe() const {
    wchar_t text[128];
    _snwprintf_s(text, _countof(text), _TRUNCATE, L"%ux%u %s @ %.2f fps", width, height,
                 SubtypeName(subtype).c_str(), Fps());
    return text;
}

std::vector<VideoFormat> ListVideoFormats(const VideoDevice& device) {
    std::vector<VideoFormat> formats;
    ComPtr<IMFMediaSource> source;
    if (FAILED(CreateSource(device, &source))) return formats;
    ComPtr<IMFSourceReader> reader;
    if (SUCCEEDED(CreateReader(source.Get(), &reader))) {
        formats = NativeFormats(reader.Get());
    }
    source->Shutdown();
    return formats;
}

VideoCapture::~VideoCapture() {
    Stop();
    if (frameEvent_) CloseHandle(frameEvent_);
}

bool VideoCapture::Open(const VideoDevice& device, const Options& options) {
    device_ = device;
    options_ = options;
    if (!frameEvent_) frameEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    lastFrameQpc_ = 0;
    if (!OpenReader()) return false;
    connected_ = true;
    return true;
}

bool VideoCapture::OpenReader(uint32_t run) {
    ComPtr<IMFMediaSource> source;
    HRESULT hr = CreateSource(device_, &source);
    if (FAILED(hr)) {
        Log(L"Could not open video device \"%s\": %s", device_.name.c_str(),
            HrToString(hr).c_str());
        return false;
    }
    ComPtr<IMFSourceReader> reader;
    hr = CreateReader(source.Get(), &reader);
    if (FAILED(hr)) {
        Log(L"Could not create the frame reader: %s", HrToString(hr).c_str());
        source->Shutdown();
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(readerMutex_);
        if (run != 0 && run_.load() != run) {  // stopped meanwhile: not this run's device
            source->Shutdown();
            return false;
        }
        source_ = source;
        reader_ = reader;
    }
    if (!ConfigureFormat()) {
        CloseReader();
        return false;
    }
    return true;
}

void VideoCapture::CloseReader() {
    std::lock_guard<std::mutex> lock(readerMutex_);
    reader_.Reset();
    if (source_) {
        source_->Shutdown();
        source_.Reset();
    }
}

bool VideoCapture::ConfigureFormat() {
    ComPtr<IMFSourceReader> reader;
    {
        std::lock_guard<std::mutex> lock(readerMutex_);
        reader = reader_;
    }
    if (!reader) return false;

    // Only the video stream is needed. The card's audio is played separately
    // through WASAPI, which has much lower delay.
    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    reader->SetStreamSelection(kVideoStream, TRUE);

    std::vector<VideoFormat> formats = NativeFormats(reader.Get());
    {
        std::lock_guard<std::mutex> lock(formatsMutex_);
        formats_ = formats;
    }
    if (formats.empty()) {
        Log(L"The device reports no video formats.");
        return false;
    }

    GUID wanted = SubtypeFor(options_.format);
    if (wanted != GUID_NULL &&
        std::none_of(formats.begin(), formats.end(),
                     [&](const VideoFormat& f) { return f.subtype == wanted; })) {
        Log(L"The device has no %s format, so the best other format is used.",
            PixelFormatName(options_.format));
        wanted = GUID_NULL;
    }
    const VideoFormat* best = nullptr;
    double bestCost = 1e300;
    for (const auto& f : formats) {
        if (wanted != GUID_NULL && f.subtype != wanted) continue;
        const bool exactSize = f.width == static_cast<UINT32>(options_.width) &&
                               f.height == static_cast<UINT32>(options_.height);
        const double sizeCost =
            exactSize ? 0.0
                      : 1e6 + std::fabs(static_cast<double>(f.width) * f.height -
                                        static_cast<double>(options_.width) * options_.height);
        const double fpsCost = std::fabs(f.Fps() - options_.fps) * 1000.0;
        const double cost = sizeCost + fpsCost + SubtypeCost(f.subtype);
        if (cost < bestCost) {
            bestCost = cost;
            best = &f;
        }
    }
    if (!best) {
        Log(L"The device has no %s format.", PixelFormatName(options_.format));
        return false;
    }
    native_ = *best;
    Log(L"Capture format: %s", native_.Describe().c_str());
    if (native_.width != static_cast<UINT32>(options_.width) ||
        native_.height != static_cast<UINT32>(options_.height) ||
        std::fabs(native_.Fps() - options_.fps) > 0.5) {
        Log(L"Note: %dx%d @ %d fps was asked for, but the device does not offer it%s.",
            options_.width, options_.height, options_.fps,
            wanted == GUID_NULL ? L"" : L" in that pixel format");
    }

    ComPtr<IMFMediaType> nativeType;
    HRESULT hr = reader->GetNativeMediaType(kVideoStream, native_.typeIndex, &nativeType);
    if (FAILED(hr)) return false;

    // Tell the device which format to send.
    ComPtr<IMFSourceReaderEx> readerEx;
    if (SUCCEEDED(reader.As(&readerEx))) {
        DWORD flags = 0;
        hr = readerEx->SetNativeMediaType(kVideoStream, nativeType.Get(), &flags);
        if (FAILED(hr)) {
            Log(L"Could not select the capture format: %s", HrToString(hr).c_str());
            return false;
        }
    }

    if (IsUncompressedSupported(native_.subtype)) {
        // Frames go straight to the GPU with no decoding or conversion.
        hr = reader->SetCurrentMediaType(kVideoStream, nullptr, nativeType.Get());
    } else {
        // Compressed (MJPEG) or another layout: let Media Foundation decode
        // or convert to NV12, or YUY2 as a second choice.
        hr = E_FAIL;
        for (const GUID& out : {MFVideoFormat_NV12, MFVideoFormat_YUY2}) {
            ComPtr<IMFMediaType> outType;
            if (FAILED(MFCreateMediaType(&outType))) break;
            outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            outType->SetGUID(MF_MT_SUBTYPE, out);
            MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, native_.width, native_.height);
            if (native_.fpsNum) {
                MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, native_.fpsNum,
                                    native_.fpsDen);
            }
            hr = reader->SetCurrentMediaType(kVideoStream, nullptr, outType.Get());
            if (SUCCEEDED(hr)) {
                Log(L"Decoding %s to %s.", SubtypeName(native_.subtype).c_str(),
                    SubtypeName(out).c_str());
                break;
            }
        }
    }
    if (FAILED(hr)) {
        Log(L"Could not set the output format: %s", HrToString(hr).c_str());
        return false;
    }
    return ReadOutputFormat();
}

bool VideoCapture::ReadOutputFormat() {
    ComPtr<IMFSourceReader> reader;
    {
        std::lock_guard<std::mutex> lock(readerMutex_);
        reader = reader_;
    }
    if (!reader) return false;

    ComPtr<IMFMediaType> type;
    HRESULT hr = reader->GetCurrentMediaType(kVideoStream, &type);
    if (FAILED(hr)) return false;

    FrameFormat format;
    if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &format.subtype)) ||
        FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &format.width, &format.height))) {
        return false;
    }
    if (!IsUncompressedSupported(format.subtype)) {
        Log(L"Unexpected output format %s.", SubtypeName(format.subtype).c_str());
        return false;
    }
    UINT32 stride = 0;
    if (SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride))) {
        format.stride = static_cast<LONG>(static_cast<INT32>(stride));
    } else {
        format.stride = static_cast<LONG>(format.subtype == MFVideoFormat_YUY2 ? format.width * 2
                                                                                : format.width);
    }

    std::lock_guard<std::mutex> lock(mutex_);
    format.generation = format_.generation + 1;
    format_ = format;
    Log(L"Frames arrive as %ux%u %s (stride %ld).", format.width, format.height,
        SubtypeName(format.subtype).c_str(), static_cast<long>(format.stride));
    return true;
}

bool VideoCapture::Start() {
    if (thread_) return true;
    // Each run has its own number. A thread from an earlier run that is
    // still winding down sees that its number is old and leaves the reader
    // and the frames alone.
    const uint32_t run = run_.fetch_add(1) + 1;
    running_ = true;
    ResetEvent(frameEvent_);
    auto* start = new ThreadStart{this, run};
    thread_ = CreateThread(nullptr, 0, &VideoCapture::ThreadProc, start, 0, nullptr);
    if (!thread_) {
        delete start;
        running_ = false;
        return false;
    }
    return true;
}

void VideoCapture::Stop() {
    if (thread_) {
        running_ = false;
        run_.fetch_add(1);  // the running thread's number is now old
        {
            // Unblocks a ReadSample call that is waiting for a frame.
            std::lock_guard<std::mutex> lock(readerMutex_);
            if (source_) source_->Shutdown();
        }
        if (WaitForSingleObject(thread_, 5000) == WAIT_TIMEOUT) {
            // It holds its own reference to the reader and exits as soon as
            // the device lets go, without touching the next run's state.
            Log(L"The capture thread did not stop in time; it will exit by itself.");
        }
        CloseHandle(thread_);
        thread_ = nullptr;
    }
    CloseReader();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        latest_ = CapturedFrame{};
        hasNew_ = false;
    }
    // The frame event stays open for the next run: an old thread may still
    // set it, and it must never point at a closed handle.
}

void VideoCapture::Reopen() {
    // Shutting the source down makes the waiting ReadSample fail, and the
    // capture thread then opens the device again, as after an unplug.
    std::lock_guard<std::mutex> lock(readerMutex_);
    if (source_) source_->Shutdown();
}

DWORD WINAPI VideoCapture::ThreadProc(void* param) {
    const ThreadStart start = *static_cast<ThreadStart*>(param);
    delete static_cast<ThreadStart*>(param);
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // Capture is time-critical: let the Windows multimedia scheduler run
    // this thread ahead of normal work, or at least raise its priority.
    DWORD taskIndex = 0;
    HANDLE task = AvSetMmThreadCharacteristicsW(L"Capture", &taskIndex);
    if (task) AvSetMmThreadPriority(task, AVRT_PRIORITY_HIGH);
    else SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    start.self->Run(start.run);
    if (task) AvRevertMmThreadCharacteristics(task);
    if (SUCCEEDED(hr)) CoUninitialize();
    return 0;
}

void VideoCapture::Run(uint32_t run) {
    auto current = [&] { return running_.load() && run_.load() == run; };
    while (current()) {
        ComPtr<IMFSourceReader> reader;
        {
            std::lock_guard<std::mutex> lock(readerMutex_);
            reader = reader_;
        }

        if (!reader) {
            // The device was unplugged or failed. Try again every second.
            Sleep(1000);
            if (!current()) break;
            if (OpenReader(run)) {
                Log(L"Video device reconnected.");
                connected_ = true;
            }
            continue;
        }

        DWORD streamIndex = 0;
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        HRESULT hr =
            reader->ReadSample(kVideoStream, 0, &streamIndex, &flags, &timestamp, &sample);
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        if (!current()) break;

        if (FAILED(hr) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) {
            Log(L"Video device stopped sending frames: %s",
                FAILED(hr) ? HrToString(hr).c_str() : L"end of stream");
            if (!current()) break;
            connected_ = false;
            CloseReader();
            continue;
        }
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            if (!current()) break;
            ReadOutputFormat();
        }
        if (!sample) continue;  // a gap in the stream

        framesCaptured_++;
        // A frame the screen never showed is handed back to Media Foundation
        // only after the lock is released and the render thread is woken, so
        // the render thread never waits on that.
        ComPtr<IMFSample> replaced;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (run_.load() != run) break;  // stopped while reading
            if (hasNew_) framesReplaced_++;  // the screen never showed the previous one
            replaced = std::move(latest_.sample);
            latest_.sample = std::move(sample);
            latest_.format = format_;
            latest_.arrivalQpc = now.QuadPart;
            hasNew_ = true;
        }
        lastFrameQpc_ = now.QuadPart;
        SetEvent(frameEvent_);
        replaced.Reset();
    }
}

std::vector<VideoFormat> VideoCapture::Formats() const {
    std::lock_guard<std::mutex> lock(formatsMutex_);
    return formats_;
}

bool VideoCapture::TakeLatest(CapturedFrame& frame) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!hasNew_) return false;
    frame = std::move(latest_);
    latest_ = CapturedFrame{};
    hasNew_ = false;
    return true;
}

}  // namespace lumo
