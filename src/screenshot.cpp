#include "screenshot.h"

#include <wincodec.h>

#include <vector>

#include "frame_copy.h"
#include "log.h"
#include "paths.h"

namespace lumo {

using Microsoft::WRL::ComPtr;

namespace {

bool WritePng(const std::wstring& path, const std::vector<uint8_t>& bgr, UINT width, UINT height) {
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory)))) {
        return false;
    }
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat24bppBGR;
    const UINT stride = width * 3;
    bool ok = SUCCEEDED(factory->CreateStream(&stream)) &&
              SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
              SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
              SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
              SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
              SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(width, height)) &&
              SUCCEEDED(frame->SetPixelFormat(&pixelFormat)) &&
              IsEqualGUID(pixelFormat, GUID_WICPixelFormat24bppBGR) &&
              SUCCEEDED(frame->WritePixels(height, stride, static_cast<UINT>(bgr.size()),
                                           const_cast<BYTE*>(bgr.data()))) &&
              SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
    frame.Reset();
    encoder.Reset();
    stream.Reset();  // closes the file
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

}  // namespace

void ScreenshotSaver::Start(HWND window, UINT message) {
    if (thread_.joinable()) return;
    window_ = window;
    message_ = message;
    quit_ = false;
    thread_ = std::thread([this] { Run(); });
}

void ScreenshotSaver::Stop() {
    if (!thread_.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    wake_.notify_one();
    thread_.join();
    wanted_ = false;
    sample_.Reset();
}

bool ScreenshotSaver::Request(const std::wstring& path, bool fullRange) {
    if (!thread_.joinable()) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (busy_.exchange(true) && !wanted_.load()) return false;  // still writing the last one
    // (If the last request never got a frame, it is simply replaced.)
    path_ = path;
    fullRange_ = fullRange;
    wanted_ = true;
    return true;
}

void ScreenshotSaver::Offer(IMFSample* sample, const FrameFormat& format) {
    if (!sample || !wanted_.exchange(false)) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sample_ = sample;  // holds it only until the worker has copied it
        format_ = format;
    }
    wake_.notify_one();
}

void ScreenshotSaver::Report(bool ok, const std::wstring& text) {
    auto* message = new std::wstring(text);
    if (!PostMessageW(window_, message_, ok ? 1 : 0, reinterpret_cast<LPARAM>(message))) {
        delete message;
    }
}

void ScreenshotSaver::Run() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::vector<uint8_t> nv12, bgr;
    for (;;) {
        ComPtr<IMFSample> sample;
        FrameFormat format;
        std::wstring path;
        bool fullRange = false;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return quit_ || sample_; });
            if (quit_) break;
            sample = std::move(sample_);
            format = format_;
            path = path_;
            fullRange = fullRange_;
        }
        UINT32 width = 0, height = 0;
        const bool copied = CopyFrameToNv12(sample.Get(), format, nv12, width, height);
        sample.Reset();  // back to the card's pool right away
        bool ok = false;
        if (copied) {
            Nv12ToBgr(nv12.data(), width, height, fullRange, bgr);
            ok = WritePng(path, bgr, width, height);
        }
        if (ok) {
            Log(L"Screenshot saved: %s", path.c_str());
            Report(true, L"Screenshot saved: " + FileNameOf(path));
        } else {
            Log(L"Could not save the screenshot to %s.", path.c_str());
            Report(false, L"Could not save the screenshot.");
        }
        busy_ = false;
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

}  // namespace lumo
