#include "renderer.h"

#include <d3dcompiler.h>
#include <mfapi.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "log.h"

using Microsoft::WRL::ComPtr;

namespace lumo {
namespace {

// NV12, the usual format: one pass reads the Y and UV planes with bilinear
// filtering at the window's size, converts to RGB and writes the result
// straight to the screen. YUY2 packs two pixels per texel, which cannot be
// filtered directly, so it is first converted to an RGB texture at the
// frame's own size (exact pixels) and then scaled.
const char kShaderSource[] = R"(
cbuffer Constants : register(b0) {
    float yOffset;
    float yScale;
    float cScale;
    float pad;
};

Texture2D<float4> planeA : register(t0);
Texture2D<float4> planeB : register(t1);
SamplerState linearSampler : register(s0);

struct VsOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

// One triangle that covers the whole target.
VsOut FullscreenVS(uint id : SV_VertexID) {
    VsOut o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}

// BT.709, the color standard for HD video.
float4 YuvToRgb(float y, float u, float v) {
    y = (y - yOffset) * yScale;
    u = (u - 0.5) * cScale;
    v = (v - 0.5) * cScale;
    float3 rgb = float3(y + 1.5748 * v,
                        y - 0.1873 * u - 0.4681 * v,
                        y + 1.8556 * u);
    return float4(saturate(rgb), 1);
}

float4 Nv12ScalePS(VsOut i) : SV_Target {
    float y = planeA.Sample(linearSampler, i.uv).r;
    float2 c = planeB.Sample(linearSampler, i.uv).rg;
    return YuvToRgb(y, c.r, c.g);
}

// YUY2 packs two pixels into one RGBA texel: Y0 U Y1 V.
float4 Yuy2PS(VsOut i) : SV_Target {
    int2 p = int2(i.pos.xy);
    float4 t = planeA.Load(int3(p.x >> 1, p.y, 0));
    float y = (p.x & 1) ? t.b : t.r;
    return YuvToRgb(y, t.g, t.a);
}

// NV12 to RGB at the frame's own size (exact pixels), for Smooth mode and
// the upscaler, which work on RGB.
float4 Nv12ToRgbPS(VsOut i) : SV_Target {
    float y = planeA.Load(int3(int2(i.pos.xy), 0)).r;
    float2 c = planeB.Sample(linearSampler, i.uv).rg;
    return YuvToRgb(y, c.r, c.g);
}

float4 CopyPS(VsOut i) : SV_Target {
    return planeA.Sample(linearSampler, i.uv);
}
)";

struct Constants {
    float yOffset;
    float yScale;
    float cScale;
    float pad;
};

ComPtr<ID3DBlob> Compile(const char* entry, const char* target) {
    ComPtr<ID3DBlob> code;
    ComPtr<ID3DBlob> errors;
    HRESULT hr = D3DCompile(kShaderSource, sizeof(kShaderSource) - 1, "lumo_shaders", nullptr,
                            nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code,
                            &errors);
    if (FAILED(hr)) {
        if (errors) {
            Log(L"Shader %S failed to compile: %S", entry,
                static_cast<const char*>(errors->GetBufferPointer()));
        } else {
            Log(L"Shader %S failed to compile: %s", entry, HrToString(hr).c_str());
        }
        return nullptr;
    }
    return code;
}

}  // namespace

bool CheckRendererShaders() {
    return Compile("FullscreenVS", "vs_4_0") && Compile("Nv12ScalePS", "ps_4_0") &&
           Compile("Yuy2PS", "ps_4_0") && Compile("CopyPS", "ps_4_0") &&
           Compile("Nv12ToRgbPS", "ps_4_0");
}

namespace {

void CopyRows(BYTE* dst, UINT dstPitch, const BYTE* src, LONG srcPitch, UINT rowBytes,
              UINT rows) {
    if (srcPitch > 0 && static_cast<UINT>(srcPitch) == dstPitch && dstPitch == rowBytes) {
        std::memcpy(dst, src, static_cast<size_t>(rowBytes) * rows);  // one block, no gaps
        return;
    }
    for (UINT y = 0; y < rows; ++y) {
        std::memcpy(dst + static_cast<size_t>(y) * dstPitch,
                    src + static_cast<ptrdiff_t>(y) * srcPitch, rowBytes);
    }
}

}  // namespace

bool Renderer::Init(HWND hwnd) {
    hwnd_ = hwnd;

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#ifdef LUMO_D3D_DEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                        D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
                                   ARRAYSIZE(levels), D3D11_SDK_VERSION, &device_, nullptr,
                                   &context_);
    if (FAILED(hr)) {
        // Feature level 11.1 is unknown to some older runtimes.
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels + 1,
                               ARRAYSIZE(levels) - 1, D3D11_SDK_VERSION, &device_, nullptr,
                               &context_);
    }
    if (FAILED(hr)) {
        Log(L"Could not create a Direct3D 11 device: %s", HrToString(hr).c_str());
        return false;
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    device_.As(&dxgiDevice);
    // Ask the GPU scheduler to run our work ahead of other apps'. Windows
    // only allows this for some accounts, so a refusal is fine.
    if (FAILED(dxgiDevice->SetGPUThreadPriority(7))) dxgiDevice->SetGPUThreadPriority(0);
    INT gpuPriority = 0;
    dxgiDevice->GetGPUThreadPriority(&gpuPriority);
    Log(L"GPU thread priority: %d", gpuPriority);
    ComPtr<IDXGIAdapter> adapter;
    dxgiDevice->GetAdapter(&adapter);
    DXGI_ADAPTER_DESC adapterDesc = {};
    adapter->GetDesc(&adapterDesc);
    Log(L"GPU: %s", adapterDesc.Description);

    ComPtr<IDXGIFactory2> factory;
    hr = adapter->GetParent(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        Log(L"Could not get the DXGI factory: %s", HrToString(hr).c_str());
        return false;
    }

    // Tearing lets a frame show the moment it is ready, without waiting for
    // the monitor's next refresh. Needs Windows 10 and a recent driver.
    ComPtr<IDXGIFactory5> factory5;
    if (SUCCEEDED(factory.As(&factory5))) {
        BOOL allow = FALSE;
        if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow,
                                                    sizeof(allow)))) {
            tearingSupported_ = allow == TRUE;
        }
    }

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    swapChainFlags_ = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    if (tearingSupported_) swapChainFlags_ |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
    desc.Flags = swapChainFlags_;

    ComPtr<IDXGISwapChain1> swapChain1;
    hr = factory->CreateSwapChainForHwnd(device_.Get(), hwnd, &desc, nullptr, nullptr,
                                         &swapChain1);
    if (FAILED(hr)) {
        Log(L"Could not create the swap chain: %s", HrToString(hr).c_str());
        return false;
    }
    hr = swapChain1.As(&swapChain_);
    if (FAILED(hr)) {
        Log(L"The swap chain lacks IDXGISwapChain2 (Windows 8.1 or later is needed).");
        return false;
    }
    // We handle fullscreen ourselves as a borderless window, which keeps
    // flip-model presentation fast and avoids mode switches.
    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

    // Queue at most one frame ahead, so nothing waits in a backlog.
    swapChain_->SetMaximumFrameLatency(1);
    waitable_ = swapChain_->GetFrameLatencyWaitableObject();

    Log(L"Tearing (present without waiting for refresh): %s",
        tearingSupported_ ? L"supported" : L"not supported");

    if (!CreateShaders() || !CreateTargets()) return false;
    frameGen_.Init(device_.Get(), context_.Get(), fullscreenVs_.Get(), linearSampler_.Get());
    restorer_.Init(device_.Get(), context_.Get(), fullscreenVs_.Get());
    unstretcher_.Init(device_.Get(), context_.Get(), fullscreenVs_.Get(), linearSampler_.Get());
    upscalerPass_.Init(device_.Get(), context_.Get(), fullscreenVs_.Get(), linearSampler_.Get(),
                       copyPs_.Get());
    return true;
}

void Renderer::Shutdown() {
    ReleaseOverlay();
    frameGen_.Shutdown();
    restorer_.Shutdown();
    stretchWatcher_.Stop();
    unstretcher_.Shutdown();
    upscalerPass_.Shutdown();
    nv12ToRgbPs_.Reset();
    buttonSrv_.Reset();
    buttonTex_.Reset();
    blendPremultiplied_.Reset();
    if (context_) context_->ClearState();
    if (waitable_) {
        CloseHandle(waitable_);
        waitable_ = nullptr;
    }
    rgbSrv_.Reset();
    rgbRtv_.Reset();
    rgb_.Reset();
    restoredRtv_.Reset();
    restored_.Reset();
    planeASrv_.Reset();
    planeBSrv_.Reset();
    planeA_.Reset();
    planeB_.Reset();
    for (auto& slot : staging_) slot = StagingSlot{};
    hasFrame_ = false;
    backBufferRtv_.Reset();
    swapChain_.Reset();
    context_.Reset();
    device_.Reset();
}

bool Renderer::CreateShaders() {
    ComPtr<ID3DBlob> vs = Compile("FullscreenVS", "vs_4_0");
    ComPtr<ID3DBlob> nv12 = Compile("Nv12ScalePS", "ps_4_0");
    ComPtr<ID3DBlob> yuy2 = Compile("Yuy2PS", "ps_4_0");
    ComPtr<ID3DBlob> copy = Compile("CopyPS", "ps_4_0");
    ComPtr<ID3DBlob> nv12ToRgb = Compile("Nv12ToRgbPS", "ps_4_0");
    if (!vs || !nv12 || !yuy2 || !copy || !nv12ToRgb) return false;

    if (FAILED(device_->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr,
                                           &fullscreenVs_)) ||
        FAILED(device_->CreatePixelShader(nv12->GetBufferPointer(), nv12->GetBufferSize(),
                                          nullptr, &nv12ScalePs_)) ||
        FAILED(device_->CreatePixelShader(yuy2->GetBufferPointer(), yuy2->GetBufferSize(),
                                          nullptr, &yuy2Ps_)) ||
        FAILED(device_->CreatePixelShader(copy->GetBufferPointer(), copy->GetBufferSize(),
                                          nullptr, &copyPs_)) ||
        FAILED(device_->CreatePixelShader(nv12ToRgb->GetBufferPointer(),
                                          nv12ToRgb->GetBufferSize(), nullptr, &nv12ToRgbPs_))) {
        Log(L"Could not create shaders.");
        return false;
    }

    D3D11_SAMPLER_DESC sampler = {};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(device_->CreateSamplerState(&sampler, &linearSampler_))) return false;

    D3D11_BUFFER_DESC cb = {};
    cb.ByteWidth = sizeof(Constants);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(device_->CreateBuffer(&cb, nullptr, &constants_));
}

bool Renderer::CreateTargets() {
    ComPtr<ID3D11Texture2D> backBuffer;
    HRESULT hr = swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    if (FAILED(hr)) return false;
    hr = device_->CreateRenderTargetView(backBuffer.Get(), nullptr, &backBufferRtv_);
    if (FAILED(hr)) return false;
    D3D11_TEXTURE2D_DESC desc = {};
    backBuffer->GetDesc(&desc);
    backWidth_ = desc.Width;
    backHeight_ = desc.Height;
    return true;
}

void Renderer::Resize() {
    if (!swapChain_) return;
    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    UINT width = static_cast<UINT>(std::max<LONG>(rc.right - rc.left, 1));
    UINT height = static_cast<UINT>(std::max<LONG>(rc.bottom - rc.top, 1));
    if (width == backWidth_ && height == backHeight_) return;

    ReleaseOverlayTarget();  // Direct2D must let go of the old buffers first
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    backBufferRtv_.Reset();
    HRESULT hr = swapChain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, swapChainFlags_);
    if (FAILED(hr)) {
        Log(L"Could not resize the swap chain: %s", HrToString(hr).c_str());
    }
    CreateTargets();
}

bool Renderer::EnsureFrameTextures(const FrameFormat& format) {
    if (planeA_ && format.generation == format_.generation && format.width == format_.width &&
        format.height == format_.height && format.subtype == format_.subtype) {
        return true;
    }
    planeA_.Reset();
    planeB_.Reset();
    planeASrv_.Reset();
    planeBSrv_.Reset();
    rgb_.Reset();
    rgbRtv_.Reset();
    rgbSrv_.Reset();
    restoredRtv_.Reset();
    restored_.Reset();
    stretchTracker_.Reset();
    stretchPeriod_ = 0;
    stretchWatcher_.Reset();
    for (auto& slot : staging_) slot = StagingSlot{};
    nextStaging_ = 0;
    hasFrame_ = false;
    rgbReady_ = false;
    showInBetween_ = false;
    frameGen_.Forget();
    format_ = format;

    // A GPU-memory plane the shaders read, plus one staging copy per slot.
    auto makePlane = [&](UINT w, UINT h, DXGI_FORMAT fmt, ComPtr<ID3D11Texture2D>& tex,
                         ComPtr<ID3D11ShaderResourceView>& srv,
                         ComPtr<ID3D11Texture2D> StagingSlot::*member) {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = w;
        d.Height = h;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = fmt;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device_->CreateTexture2D(&d, nullptr, &tex)) ||
            FAILED(device_->CreateShaderResourceView(tex.Get(), nullptr, &srv))) {
            return false;
        }
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        for (auto& slot : staging_) {
            if (FAILED(device_->CreateTexture2D(&d, nullptr, &(slot.*member)))) return false;
        }
        return true;
    };

    bool ok = false;
    if (format.subtype == MFVideoFormat_NV12) {
        ok = makePlane(format.width, format.height, DXGI_FORMAT_R8_UNORM, planeA_, planeASrv_,
                       &StagingSlot::a) &&
             makePlane(format.width / 2, format.height / 2, DXGI_FORMAT_R8G8_UNORM, planeB_,
                       planeBSrv_, &StagingSlot::b);
    } else if (format.subtype == MFVideoFormat_YUY2) {
        ok = makePlane(format.width / 2, format.height, DXGI_FORMAT_R8G8B8A8_UNORM, planeA_,
                       planeASrv_, &StagingSlot::a);
    }
    if (!ok) {
        Log(L"Could not create textures for %ux%u %s.", format.width, format.height,
            SubtypeName(format.subtype).c_str());
        planeA_.Reset();
        return false;
    }

    {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = format.width;
        d.Height = format.height;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device_->CreateTexture2D(&d, nullptr, &rgb_)) ||
            FAILED(device_->CreateRenderTargetView(rgb_.Get(), nullptr, &rgbRtv_)) ||
            FAILED(device_->CreateShaderResourceView(rgb_.Get(), nullptr, &rgbSrv_))) {
            Log(L"Could not create the RGB texture.");
            planeA_.Reset();
            rgbSrv_.Reset();
            return false;
        }
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device_->CreateTexture2D(&d, nullptr, &restored_)) ||
            FAILED(device_->CreateRenderTargetView(restored_.Get(), nullptr, &restoredRtv_))) {
            restored_.Reset();  // Restore just stays off
            restoredRtv_.Reset();
        }
    }
    return true;
}

// Maps the first free staging slot for writing. A slot the GPU is still
// copying from is skipped rather than waited on.
bool Renderer::MapStaging(int& slot, D3D11_MAPPED_SUBRESOURCE& mapped) {
    for (int tries = 0; tries < kStagingCount; ++tries) {
        const int s = (nextStaging_ + tries) % kStagingCount;
        HRESULT hr = context_->Map(staging_[s].a.Get(), 0, D3D11_MAP_WRITE,
                                   D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (SUCCEEDED(hr)) {
            slot = s;
            nextStaging_ = (s + 1) % kStagingCount;
            return true;
        }
        if (hr != DXGI_ERROR_WAS_STILL_DRAWING) return false;
    }
    // Every slot is busy (the GPU is far behind): wait for the oldest.
    slot = nextStaging_;
    nextStaging_ = (slot + 1) % kStagingCount;
    return SUCCEEDED(context_->Map(staging_[slot].a.Get(), 0, D3D11_MAP_WRITE, 0, &mapped));
}

bool Renderer::UploadFrame(const CapturedFrame& frame, LumaGrid* grid) {
    if (!frame.sample || !EnsureFrameTextures(frame.format)) return false;
    const FrameFormat& f = frame.format;

    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(frame.sample->GetBufferByIndex(0, &buffer))) return false;

    BYTE* data = nullptr;
    LONG pitch = 0;
    ComPtr<IMF2DBuffer> buffer2d;
    bool locked2d = false;
    if (SUCCEEDED(buffer.As(&buffer2d)) && SUCCEEDED(buffer2d->Lock2D(&data, &pitch))) {
        locked2d = true;
    } else {
        DWORD maxLength = 0;
        DWORD length = 0;
        if (FAILED(buffer->Lock(&data, &maxLength, &length))) return false;
        pitch = f.stride;
        // A negative stride means the image is stored bottom-up.
        if (pitch < 0) data += static_cast<ptrdiff_t>(-pitch) * (f.height - 1);
        DWORD needed = static_cast<DWORD>(std::abs(pitch)) * f.height;
        if (f.subtype == MFVideoFormat_NV12) needed = needed * 3 / 2;  // Y plus UV planes
        if (length < needed) {
            buffer->Unlock();
            return false;  // short or damaged frame
        }
    }

    // Smooth mode's repeat check reads the brightness while the frame is
    // still in memory here: a few thousand bytes, far under a millisecond.
    if (grid) {
        SampleLumaGrid(data, pitch, f.width, f.height, f.subtype == MFVideoFormat_YUY2 ? 2 : 1,
                       *grid);
    }
    // Restore wants to know if the console stretched a smaller picture.
    // About twice a second is plenty; it takes well under a millisecond.
    if (restore_.load() && (uploads_++ % 30) == 0) {
        const StretchInfo s = DetectStretch(data, pitch, f.width, f.height,
                                            f.subtype == MFVideoFormat_YUY2 ? 2 : 1);
        if (stretchTracker_.Add(s)) {
            const StretchInfo& now = stretchTracker_.Current();
            stretchPeriod_ = now.period;
            if (now.period == 3) {
                Log(L"Restore: the game draws at 720p and the console stretches it to %u lines.",
                    f.height);
            } else if (now.period != 0) {
                Log(L"Restore: the picture is stretched (repeats every %d pixels), not from 720p.",
                    now.period);
            } else {
                Log(L"Restore: no stretch found; the picture looks native.");
            }
        }
    }

    // Unstretch measures the sizes on another thread, from a few lines
    // copied here now and then.
    const bool unstretch = unstretch_.load() && !unstretcher_.Failed();
    if (unstretch) {
        stretchWatcher_.Offer(data, pitch, static_cast<int>(f.width), static_cast<int>(f.height),
                              f.subtype == MFVideoFormat_YUY2 ? 2 : 1);
    } else if (unstretchWasOn_) {
        stretchWatcher_.Reset();
        unstretchHeight_ = 0;
    }
    unstretchWasOn_ = unstretch;

    bool ok = false;
    int slot = 0;
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (MapStaging(slot, mapped)) {
        ok = true;
        ID3D11Texture2D* a = staging_[slot].a.Get();
        if (f.subtype == MFVideoFormat_NV12) {
            CopyRows(static_cast<BYTE*>(mapped.pData), mapped.RowPitch, data, pitch, f.width,
                     f.height);
            context_->Unmap(a, 0);

            // The UV plane follows the Y plane. Some drivers pad the Y plane to
            // a multiple of 16 rows (1080 -> 1088); the buffer's length shows that.
            UINT yRows = f.height;
            DWORD length = 0;
            const UINT paddedRows = (f.height + 15) & ~15u;
            if (pitch > 0 && paddedRows != f.height &&
                SUCCEEDED(buffer->GetCurrentLength(&length)) &&
                length >= static_cast<DWORD>(pitch) * paddedRows * 3 / 2) {
                yRows = paddedRows;
            }
            const BYTE* uv = data + static_cast<ptrdiff_t>(pitch) * yRows;
            ID3D11Texture2D* b = staging_[slot].b.Get();
            // Slot b is used in step with slot a, so it is free too.
            if (SUCCEEDED(context_->Map(b, 0, D3D11_MAP_WRITE, 0, &mapped))) {
                CopyRows(static_cast<BYTE*>(mapped.pData), mapped.RowPitch, uv, pitch,
                         (f.width / 2) * 2, f.height / 2);
                context_->Unmap(b, 0);
                context_->CopyResource(planeA_.Get(), a);
                context_->CopyResource(planeB_.Get(), b);
            } else {
                ok = false;
            }
        } else {
            CopyRows(static_cast<BYTE*>(mapped.pData), mapped.RowPitch, data, pitch,
                     (f.width / 2) * 4, f.height);
            context_->Unmap(a, 0);
            context_->CopyResource(planeA_.Get(), a);
        }
    }

    if (locked2d) buffer2d->Unlock2D();
    else buffer->Unlock();

    if (!ok) return false;
    rgbReady_ = false;
    if (f.subtype == MFVideoFormat_YUY2 || NeedsRgb()) ConvertToRgb();
    hasFrame_ = true;
    return true;
}

bool Renderer::Enlarging() const {
    if (!format_.width || !format_.height || !backWidth_ || !backHeight_) return false;
    const double scale = std::min(static_cast<double>(backWidth_) / format_.width,
                                  static_cast<double>(backHeight_) / format_.height);
    // At least a few pixels bigger: a window a pixel off the video's size
    // is not worth enlarging.
    return scale * format_.width >= format_.width + 8.0;
}

bool Renderer::PrepareSmooth(bool makeInBetween) {
    if (!hasFrame_ || frameGen_.Failed()) return false;
    if (!rgbReady_) ConvertToRgb();
    if (!rgbReady_) return false;
    frameGen_.SetFluid(smoothFluid_.load());
    frameGen_.SetPrecise(smoothPrecise_.load());
    return frameGen_.OnNewFrame(rgb_.Get(), rgbSrv_.Get(), format_.width, format_.height,
                                makeInBetween);
}

void Renderer::ForgetSmooth() {
    frameGen_.Forget();
    showInBetween_ = false;
}

// Writes the color range constants, only when the range has changed.
void Renderer::UpdateConstants() {
    const bool full = fullRange_.load();
    if (constantsRange_ == (full ? 1 : 0)) return;
    Constants c = {};
    if (full) {
        c.yOffset = 0.0f;
        c.yScale = 1.0f;
        c.cScale = 1.0f;
    } else {
        // Limited ("TV") range: Y is 16-235 and U/V are 16-240.
        c.yOffset = 16.0f / 255.0f;
        c.yScale = 255.0f / 219.0f;
        c.cScale = 255.0f / 224.0f;
    }
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (SUCCEEDED(context_->Map(constants_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, &c, sizeof(c));
        context_->Unmap(constants_.Get(), 0);
        constantsRange_ = full ? 1 : 0;
    }
}

// Converts the uploaded frame to RGB at its own size.
void Renderer::ConvertToRgb() {
    if (!rgbRtv_) return;
    UpdateConstants();
    ResetPipelineState();

    D3D11_VIEWPORT vp = {};
    vp.Width = static_cast<float>(format_.width);
    vp.Height = static_cast<float>(format_.height);
    vp.MaxDepth = 1.0f;

    ID3D11RenderTargetView* rtv = rgbRtv_.Get();
    context_->OMSetRenderTargets(1, &rtv, nullptr);
    context_->RSSetViewports(1, &vp);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetInputLayout(nullptr);
    context_->VSSetShader(fullscreenVs_.Get(), nullptr, 0);
    ID3D11Buffer* cb = constants_.Get();
    context_->PSSetConstantBuffers(0, 1, &cb);
    const bool nv12 = format_.subtype == MFVideoFormat_NV12;
    context_->PSSetShader(nv12 ? nv12ToRgbPs_.Get() : yuy2Ps_.Get(), nullptr, 0);
    ID3D11SamplerState* sampler = linearSampler_.Get();
    context_->PSSetSamplers(0, 1, &sampler);
    ID3D11ShaderResourceView* srvs[2] = {planeASrv_.Get(), nv12 ? planeBSrv_.Get() : nullptr};
    context_->PSSetShaderResources(0, 2, srvs);
    context_->Draw(3, 0);

    ID3D11ShaderResourceView* none[2] = {nullptr, nullptr};
    context_->PSSetShaderResources(0, 2, none);
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    rgbReady_ = true;

    // A picture Unstretch has sharpened doesn't need Restore on top.
    if (unstretch_.load() && restoredRtv_ && !unstretcher_.Failed()) {
        const auto plan = stretchWatcher_.Plan();
        unstretchHeight_ = plan ? plan->sizes.height : 0;
        if (plan && unstretcher_.Run(rgbSrv_.Get(), format_.width, format_.height, plan,
                                     restoredRtv_.Get())) {
            context_->CopyResource(rgb_.Get(), restored_.Get());
            return;
        }
    }
    if (restore_.load() && restoredRtv_ && !restorer_.Failed() &&
        restorer_.Run(rgbSrv_.Get(), format_.width, format_.height, stretchTracker_.Current(),
                      restoredRtv_.Get())) {
        context_->CopyResource(rgb_.Get(), restored_.Get());
    }
}

// Direct2D shares the GPU device, so the states this renderer relies on
// are set back to their defaults before drawing.
void Renderer::ResetPipelineState() {
    context_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context_->OMSetDepthStencilState(nullptr, 0);
    context_->RSSetState(nullptr);
    context_->GSSetShader(nullptr, nullptr, 0);
}

bool Renderer::Present(const OverlayState* overlay) {
    if (!swapChain_ || !backBufferRtv_) return false;
    ResetPipelineState();

    const float black[4] = {0, 0, 0, 1};
    ID3D11RenderTargetView* rtv = backBufferRtv_.Get();
    context_->OMSetRenderTargets(1, &rtv, nullptr);

    if (hasFrame_ && format_.width && format_.height) {
        // Fit the frame inside the window and keep its shape.
        const float winW = static_cast<float>(backWidth_);
        const float winH = static_cast<float>(backHeight_);
        const float scale = std::min(winW / format_.width, winH / format_.height);
        const float w = format_.width * scale;
        const float h = format_.height * scale;

        D3D11_VIEWPORT vp = {};
        vp.TopLeftX = static_cast<float>(static_cast<int>((winW - w) / 2));
        vp.TopLeftY = static_cast<float>(static_cast<int>((winH - h) / 2));
        vp.Width = w;
        vp.Height = h;
        vp.MaxDepth = 1.0f;

        // Only clear when there are black bars to paint.
        if (vp.TopLeftX > 0.0f || vp.TopLeftY > 0.0f || vp.Width < winW || vp.Height < winH) {
            context_->ClearRenderTargetView(rtv, black);
        }

        // Smooth mode's in-between frame, or the frame as RGB when it was
        // converted; otherwise NV12 is drawn straight from its planes.
        ID3D11ShaderResourceView* rgbSource = nullptr;
        if (showInBetween_ && frameGen_.InBetweenSrv()) rgbSource = frameGen_.InBetweenSrv();
        else if (rgbReady_) rgbSource = rgbSrv_.Get();

        const UpscalerKind up = GetUpscaler();
        bool drawn = false;
        const bool upscale = up != UpscalerKind::Off && UpscalerActive();
        if (upscale != upscalerWasActive_) {
            upscalerWasActive_ = upscale;
            if (up != UpscalerKind::Off) {
                Log(upscale ? L"FSR 1 is enlarging the picture to %ux%u."
                            : L"FSR 1 is waiting: the window (%ux%u) isn't bigger than the video.",
                    static_cast<UINT>(std::lround(w)), static_cast<UINT>(std::lround(h)));
            }
        }
        if (rgbSource && upscale) {
            const int x = static_cast<int>(vp.TopLeftX);
            const int y = static_cast<int>(vp.TopLeftY);
            const UINT outW = static_cast<UINT>(std::lround(vp.Width));
            const UINT outH = static_cast<UINT>(std::lround(vp.Height));
            drawn = upscalerPass_.Draw(up, rgbSource, format_.width, format_.height, rtv, x, y,
                                       outW, outH);
            context_->OMSetRenderTargets(1, &rtv, nullptr);
        }
        if (!drawn) {
            context_->RSSetViewports(1, &vp);
            context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context_->IASetInputLayout(nullptr);
            context_->VSSetShader(fullscreenVs_.Get(), nullptr, 0);
            ID3D11SamplerState* sampler = linearSampler_.Get();
            context_->PSSetSamplers(0, 1, &sampler);
            ID3D11ShaderResourceView* srvs[2] = {nullptr, nullptr};
            if (rgbSource) {
                context_->PSSetShader(copyPs_.Get(), nullptr, 0);
                srvs[0] = rgbSource;
            } else if (format_.subtype == MFVideoFormat_NV12) {
                UpdateConstants();
                ID3D11Buffer* cb = constants_.Get();
                context_->PSSetConstantBuffers(0, 1, &cb);
                context_->PSSetShader(nv12ScalePs_.Get(), nullptr, 0);
                srvs[0] = planeASrv_.Get();
                srvs[1] = planeBSrv_.Get();
            } else {
                context_->PSSetShader(copyPs_.Get(), nullptr, 0);
                srvs[0] = rgbSrv_.Get();
            }
            context_->PSSetShaderResources(0, 2, srvs);
            context_->Draw(3, 0);
            ID3D11ShaderResourceView* none[2] = {nullptr, nullptr};
            context_->PSSetShaderResources(0, 2, none);
        }
    } else {
        context_->ClearRenderTargetView(rtv, black);
    }

    if (overlay && (overlay->ShowsButton() || overlay->NeedsDrawing())) {
        const float scale = WindowScale(hwnd_);
        if (overlay->ShowsButton()) {
            const OverlayLayout layout =
                LayoutOverlay(static_cast<float>(backWidth_), static_cast<float>(backHeight_),
                              scale, {}, {}, 0.0f);
            if (EnsureButtonTexture(scale, overlay->hoverButton)) {
                DrawSettingsButton(layout, overlay->hoverButton);
            }
        }
        if (overlay->NeedsDrawing()) DrawOverlay(*overlay);
    }

    const bool vsync = vsync_.load();
    const UINT interval = vsync ? 1 : 0;
    const UINT flags = (!vsync && tearingSupported_) ? DXGI_PRESENT_ALLOW_TEARING : 0;
    HRESULT hr = swapChain_->Present(interval, flags);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        Log(L"The GPU device was lost: %s", HrToString(device_->GetDeviceRemovedReason()).c_str());
        return false;
    }
    // Only vsync needs this: it lets the stats show how long the frame
    // waited for the screen. With vsync off the frame shows at once.
    if (vsync && FAILED(swapChain_->GetLastPresentCount(&lastPresentId_))) lastPresentId_ = 0;
    return true;
}

Renderer::ShownResult Renderer::WhenShown(UINT presentId, LONGLONG& qpc) {
    if (!swapChain_ || presentId == 0) return ShownResult::Unknown;
    DXGI_FRAME_STATISTICS s = {};
    const HRESULT hr = swapChain_->GetFrameStatistics(&s);
    if (hr == DXGI_ERROR_FRAME_STATISTICS_DISJOINT) return ShownResult::NotYet;
    if (FAILED(hr) || s.SyncQPCTime.QuadPart == 0) return ShownResult::Unknown;

    // A sample of the screen's refresh timeline, for the period below.
    const UINT prevRefresh = lastSyncRefresh_;
    const LONGLONG prevQpc = lastSyncQpc_;
    if (s.SyncRefreshCount != lastSyncRefresh_) {
        lastSyncRefresh_ = s.SyncRefreshCount;
        lastSyncQpc_ = s.SyncQPCTime.QuadPart;
    }

    if (s.PresentCount < presentId) return ShownResult::NotYet;
    if (s.PresentCount > presentId) return ShownResult::Unknown;  // a newer frame already showed

    // The frame showed at refresh PresentRefreshCount. SyncQPCTime is the
    // time of refresh SyncRefreshCount, usually the same one.
    const UINT behind = s.SyncRefreshCount - s.PresentRefreshCount;
    if (behind == 0) {
        qpc = s.SyncQPCTime.QuadPart;
        return ShownResult::Shown;
    }
    const UINT refreshes = s.SyncRefreshCount - prevRefresh;
    if (prevQpc == 0 || refreshes == 0 || refreshes > 1000 || behind > 8) {
        return ShownResult::Unknown;
    }
    const LONGLONG period = (s.SyncQPCTime.QuadPart - prevQpc) / refreshes;
    qpc = s.SyncQPCTime.QuadPart - period * behind;
    return ShownResult::Shown;
}

// ---- Overlay ---------------------------------------------------------------

namespace {

// Colors, as 0xRRGGBB.
constexpr UINT32 kSurface = 0x141418;  // panels and the bar
constexpr UINT32 kText = 0xF4F4F6;
constexpr UINT32 kTextDim = 0xA3A3AE;
constexpr UINT32 kAccent = 0xFFB547;   // warm amber, the app's highlight
constexpr UINT32 kTrackOff = 0x4A4A55;
constexpr UINT32 kDanger = 0xFF7A7A;

// Icons from the Segoe MDL2 Assets font, which Windows 10 and 11 include.
constexpr wchar_t kIconSettings[] = L"";
constexpr wchar_t kIconClose[] = L"";
constexpr wchar_t kIconCheck[] = L"";
constexpr wchar_t kIconChevronRight[] = L"";
constexpr wchar_t kIconChevronDown[] = L"";
constexpr wchar_t kIconMonitor[] = L"";

D2D1_RECT_F ToD2D(const RectF& r) { return D2D1::RectF(r.left, r.top, r.right, r.bottom); }

}  // namespace

void Renderer::ReleaseOverlayTarget() {
    if (d2dContext_) d2dContext_->SetTarget(nullptr);
    d2dTarget_.Reset();
}

void Renderer::ReleaseOverlay() {
    ReleaseOverlayTarget();
    text_ = TextFormats{};
    textScale_ = 0.0f;
    ellipsis_.Reset();
    brush_.Reset();
    d2dContext_.Reset();
    d2dDevice_.Reset();
    d2dFactory_.Reset();
    dwrite_.Reset();
}

bool Renderer::EnsureOverlayResources(float scale) {
    if (overlayFailed_) return false;
    if (!d2dContext_) {
        HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                                       nullptr, reinterpret_cast<void**>(d2dFactory_.GetAddressOf()));
        ComPtr<IDXGIDevice> dxgiDevice;
        if (SUCCEEDED(hr)) hr = device_.As(&dxgiDevice);
        if (SUCCEEDED(hr)) hr = d2dFactory_->CreateDevice(dxgiDevice.Get(), &d2dDevice_);
        if (SUCCEEDED(hr)) {
            hr = d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dContext_);
        }
        if (SUCCEEDED(hr)) {
            hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                     reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()));
        }
        if (SUCCEEDED(hr)) {
            hr = d2dContext_->CreateSolidColorBrush(D2D1::ColorF(kText), &brush_);
        }
        if (FAILED(hr)) {
            Log(L"The on-screen controls could not start (%s). Keys still work.",
                HrToString(hr).c_str());
            overlayFailed_ = true;
            ReleaseOverlay();
            return false;
        }
        d2dContext_->SetDpi(96.0f, 96.0f);  // draw in pixels; the layout handles scaling
        d2dContext_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }
    if (!d2dTarget_) {
        ComPtr<IDXGISurface> surface;
        HRESULT hr = swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface));
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
        if (SUCCEEDED(hr)) {
            hr = d2dContext_->CreateBitmapFromDxgiSurface(surface.Get(), &props, &d2dTarget_);
        }
        if (FAILED(hr)) return false;
        d2dContext_->SetTarget(d2dTarget_.Get());
    }
    if (scale != textScale_ && !CreateTextFormats(scale)) return false;
    return true;
}

bool Renderer::CreateTextFormats(float scale) {
    text_ = TextFormats{};
    textScale_ = 0.0f;
    if (!ellipsis_) {
        // Any format works for making the "..." sign.
        ComPtr<IDWriteTextFormat> base;
        if (FAILED(dwrite_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                             14.0f, L"", &base)) ||
            FAILED(dwrite_->CreateEllipsisTrimmingSign(base.Get(), &ellipsis_))) {
            return false;
        }
    }
    auto make = [&](ComPtr<IDWriteTextFormat>& out, const wchar_t* family, float size,
                    DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align, bool wrap) {
        if (FAILED(dwrite_->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                             DWRITE_FONT_STRETCH_NORMAL, size * scale, L"",
                                             &out))) {
            return false;
        }
        out->SetTextAlignment(align);
        out->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR
                                        : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        out->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!wrap) {
            DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            out->SetTrimming(&trimming, ellipsis_.Get());
        }
        return true;
    };
    const wchar_t* ui = L"Segoe UI";
    const wchar_t* icons = L"Segoe MDL2 Assets";
    const bool ok =
        make(text_.label, ui, 14.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, false) &&
        make(text_.value, ui, 13.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, false) &&
        make(text_.section, ui, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false) &&
        make(text_.note, ui, 12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, false) &&
        make(text_.title, ui, 20.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false) &&
        make(text_.toast, ui, 14.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, false) &&
        make(text_.tab, ui, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false) &&
        make(text_.key, ui, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false) &&
        make(text_.icon, icons, 16.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, false) &&
        make(text_.bigIcon, icons, 32.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, false) &&
        make(text_.msgTitle, ui, 20.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false) &&
        make(text_.msgBody, ui, 14.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, true);
    if (!ok) {
        text_ = TextFormats{};
        return false;
    }
    textScale_ = scale;
    return true;
}

ID2D1SolidColorBrush* Renderer::Brush(UINT32 rgb, float alpha) {
    brush_->SetColor(D2D1::ColorF(rgb, alpha));
    return brush_.Get();
}

void Renderer::Text(const std::wstring& text, IDWriteTextFormat* format, const RectF& rect,
                    UINT32 rgb, float alpha) {
    if (text.empty() || rect.Width() <= 0 || rect.Height() <= 0) return;
    d2dContext_->DrawText(text.c_str(), static_cast<UINT32>(text.size()), format, ToD2D(rect),
                          Brush(rgb, alpha), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void Renderer::DrawOverlay(const OverlayState& overlay) {
    const float scale = WindowScale(hwnd_);
    if (!EnsureOverlayResources(scale)) return;
    const OverlayLayout layout =
        LayoutOverlay(static_cast<float>(backWidth_), static_cast<float>(backHeight_), scale,
                      overlay.tabs, overlay.rows, overlay.scroll);

    d2dContext_->BeginDraw();
    d2dContext_->SetTransform(D2D1::Matrix3x2F::Identity());
    if (!overlay.messageTitle.empty()) DrawMessage(overlay, scale);
    if (overlay.panelOpen) DrawPanel(layout, overlay);
    if (!overlay.toast.empty()) DrawToast(overlay, scale);
    const HRESULT hr = d2dContext_->EndDraw();
    if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
        ReleaseOverlay();  // made again on the next draw
    } else if (FAILED(hr)) {
        ReleaseOverlayTarget();
    }
}

// Draws the settings button into its own small texture, only when its size
// or hover look changes. Every frame then just blends that texture over the
// video, which is far cheaper than drawing it with Direct2D each time.
bool Renderer::EnsureButtonTexture(float scale, bool hover) {
    const UINT size = SettingsButtonSize(scale);
    if (buttonReady_ && buttonTex_ && size == buttonSize_ && hover == buttonHover_) return true;
    if (size == 0 || !EnsureOverlayResources(scale)) return false;
    buttonReady_ = false;

    if (!buttonTex_ || size != buttonSize_) {
        buttonTex_.Reset();
        buttonSrv_.Reset();
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = size;
        d.Height = size;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device_->CreateTexture2D(&d, nullptr, &buttonTex_)) ||
            FAILED(device_->CreateShaderResourceView(buttonTex_.Get(), nullptr, &buttonSrv_))) {
            buttonTex_.Reset();
            buttonSrv_.Reset();
            return false;
        }
        buttonSize_ = size;
    }
    if (!blendPremultiplied_) {
        D3D11_BLEND_DESC b = {};
        b.RenderTarget[0].BlendEnable = TRUE;
        b.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        b.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        b.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        b.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        b.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        b.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        b.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device_->CreateBlendState(&b, &blendPremultiplied_))) return false;
    }

    ComPtr<IDXGISurface> surface;
    ComPtr<ID2D1Bitmap1> target;
    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    if (FAILED(buttonTex_.As(&surface)) ||
        FAILED(d2dContext_->CreateBitmapFromDxgiSurface(surface.Get(), &props, &target))) {
        return false;
    }
    const float s = scale;
    const float half = static_cast<float>(size) / 2.0f;
    d2dContext_->SetTarget(target.Get());
    d2dContext_->BeginDraw();
    d2dContext_->SetTransform(D2D1::Matrix3x2F::Identity());
    d2dContext_->Clear(D2D1::ColorF(0, 0, 0, 0));
    const D2D1_ELLIPSE circle =
        D2D1::Ellipse(D2D1::Point2F(half, half), half - 1.0f * s, half - 1.0f * s);
    d2dContext_->FillEllipse(circle, Brush(kSurface, hover ? 0.92f : 0.62f));
    d2dContext_->DrawEllipse(circle, Brush(0xFFFFFF, hover ? 0.22f : 0.12f), 1.0f * s);
    Text(kIconSettings, text_.icon.Get(),
         {0.0f, 0.0f, static_cast<float>(size), static_cast<float>(size)}, kText,
         hover ? 1.0f : 0.85f);
    const HRESULT hr = d2dContext_->EndDraw();
    d2dContext_->SetTarget(d2dTarget_.Get());
    if (FAILED(hr)) return false;
    buttonHover_ = hover;
    buttonReady_ = true;
    return true;
}

void Renderer::DrawSettingsButton(const OverlayLayout& l, bool /*hover*/) {
    if (!buttonSrv_ || !blendPremultiplied_) return;
    D3D11_VIEWPORT vp = {};
    vp.TopLeftX = l.settingsButton.left;
    vp.TopLeftY = l.settingsButton.top;
    vp.Width = static_cast<float>(buttonSize_);
    vp.Height = static_cast<float>(buttonSize_);
    vp.MaxDepth = 1.0f;
    if (vp.TopLeftX < 0.0f || vp.TopLeftX + vp.Width > static_cast<float>(backWidth_) ||
        vp.TopLeftY + vp.Height > static_cast<float>(backHeight_)) {
        return;  // the window is too small for it
    }
    ID3D11RenderTargetView* rtv = backBufferRtv_.Get();
    context_->OMSetRenderTargets(1, &rtv, nullptr);
    context_->OMSetBlendState(blendPremultiplied_.Get(), nullptr, 0xFFFFFFFF);
    context_->RSSetViewports(1, &vp);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetInputLayout(nullptr);
    context_->VSSetShader(fullscreenVs_.Get(), nullptr, 0);
    ID3D11SamplerState* sampler = linearSampler_.Get();
    context_->PSSetSamplers(0, 1, &sampler);
    context_->PSSetShader(copyPs_.Get(), nullptr, 0);
    ID3D11ShaderResourceView* srv = buttonSrv_.Get();
    context_->PSSetShaderResources(0, 1, &srv);
    context_->Draw(3, 0);
    ID3D11ShaderResourceView* none = nullptr;
    context_->PSSetShaderResources(0, 1, &none);
    context_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
}

void Renderer::DrawToast(const OverlayState& o, float scale) {
    const float s = scale;
    const float winW = static_cast<float>(backWidth_);
    const float winH = static_cast<float>(backHeight_);
    const float maxW = std::min(640.0f * s, winW - 32.0f * s);
    if (maxW <= 0.0f) return;
    float textW = maxW - 40.0f * s;
    ComPtr<IDWriteTextLayout> layout;
    if (SUCCEEDED(dwrite_->CreateTextLayout(o.toast.c_str(), static_cast<UINT32>(o.toast.size()),
                                            text_.toast.Get(), textW, 40.0f * s, &layout))) {
        DWRITE_TEXT_METRICS m = {};
        if (SUCCEEDED(layout->GetMetrics(&m))) textW = std::min(textW, m.widthIncludingTrailingWhitespace + 2.0f * s);
    }
    const float h = 40.0f * s;
    const float w = textW + 40.0f * s;
    RectF pill;
    pill.left = std::round((winW - w) / 2);
    pill.right = pill.left + w;
    pill.bottom = winH - 28.0f * s;
    pill.top = pill.bottom - h;
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(ToD2D(pill), h / 2, h / 2);
    d2dContext_->FillRoundedRectangle(rr, Brush(kSurface, 0.92f));
    d2dContext_->DrawRoundedRectangle(rr, Brush(0xFFFFFF, 0.10f), 1.0f * s);
    Text(o.toast, text_.toast.Get(), {pill.left + 20.0f * s, pill.top, pill.right - 20.0f * s, pill.bottom},
         kText, 1.0f);
}

void Renderer::DrawPanel(const OverlayLayout& l, const OverlayState& o) {
    const float s = l.scale;
    d2dContext_->FillRectangle(ToD2D(l.panel), Brush(kSurface, 0.95f));
    d2dContext_->DrawLine(D2D1::Point2F(l.panel.left + 0.5f, 0.0f),
                          D2D1::Point2F(l.panel.left + 0.5f, l.panel.bottom),
                          Brush(0xFFFFFF, 0.08f), 1.0f);

    Text(L"Settings", text_.title.Get(), l.panelTitle, kText, 1.0f);
    if (o.hoverClose) {
        const float r = l.panelClose.Width() / 2;
        d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(l.panelClose.left + r,
                                                             l.panelClose.top + r), r, r),
                                 Brush(0xFFFFFF, 0.10f));
    }
    Text(kIconClose, text_.icon.Get(), l.panelClose, kText, 0.9f);

    // Tabs: the open one is bright with an amber line under it.
    for (size_t i = 0; i < o.tabs.size() && i < l.tabs.size(); ++i) {
        const RectF& t = l.tabs[i];
        const bool open = static_cast<int>(i) == o.tab;
        if (!open && static_cast<int>(i) == o.hoverTab) {
            d2dContext_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(t.left + 2.0f * s, t.top + 4.0f * s,
                                              t.right - 2.0f * s, t.bottom - 4.0f * s),
                                  8.0f * s, 8.0f * s),
                Brush(0xFFFFFF, 0.07f));
        }
        Text(o.tabs[i], text_.tab.Get(), t, open ? kText : kTextDim, 1.0f);
        if (open) {
            d2dContext_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(t.left + 10.0f * s, t.bottom - 3.0f * s,
                                              t.right - 10.0f * s, t.bottom - 1.0f * s),
                                  1.0f * s, 1.0f * s),
                Brush(kAccent, 1.0f));
        }
    }
    if (!l.tabs.empty()) {
        const float y = l.tabs.front().bottom + 0.5f;
        d2dContext_->DrawLine(D2D1::Point2F(l.panel.left + 14.0f * s, y),
                              D2D1::Point2F(l.panel.right - 14.0f * s, y), Brush(0xFFFFFF, 0.08f),
                              1.0f);
    }

    d2dContext_->PushAxisAlignedClip(ToD2D(l.panelContent), D2D1_ANTIALIAS_MODE_ALIASED);
    for (size_t i = 0; i < o.rows.size() && i < l.rows.size(); ++i) {
        const PanelRow& row = o.rows[i];
        const RectF& r = l.rows[i];
        if (r.bottom < l.panelContent.top || r.top > l.panelContent.bottom) continue;
        const float dim = row.enabled ? 1.0f : 0.4f;
        const bool hover = static_cast<int>(i) == o.hoverRow && row.enabled && row.command != 0;
        if (hover) {
            d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(r), 8.0f * s, 8.0f * s),
                                              Brush(0xFFFFFF, 0.07f));
        }
        RectF inner = {r.left + 12.0f * s, r.top, r.right - 12.0f * s, r.bottom};

        switch (row.kind) {
            case PanelRow::Kind::Section: {
                RectF t = inner;
                t.top += 10.0f * s;
                Text(row.label, text_.section.Get(), t, kTextDim, 1.0f);
                break;
            }
            case PanelRow::Kind::Choice: {
                RectF chevron = {inner.right - 20.0f * s, r.top, inner.right, r.bottom};
                Text(row.on ? kIconChevronDown : kIconChevronRight, text_.icon.Get(), chevron,
                     kTextDim, dim);
                const float split = inner.left + inner.Width() * 0.38f;
                Text(row.label, text_.label.Get(), {inner.left, r.top, split, r.bottom}, kText,
                     dim);
                Text(row.value, text_.value.Get(),
                     {split + 8.0f * s, r.top, chevron.left - 8.0f * s, r.bottom}, kTextDim, dim);
                break;
            }
            case PanelRow::Kind::Option: {
                RectF check = {inner.left + 6.0f * s, r.top, inner.left + 26.0f * s, r.bottom};
                if (row.on) Text(kIconCheck, text_.icon.Get(), check, kAccent, dim);
                Text(row.label, text_.label.Get(),
                     {check.right + 10.0f * s, r.top, inner.right, r.bottom},
                     row.on ? kAccent : kText, dim);
                break;
            }
            case PanelRow::Kind::Toggle: {
                const float w = 40.0f * s, h = 22.0f * s;
                const RectF track = {inner.right - w, r.top + (r.Height() - h) / 2, inner.right,
                                     r.top + (r.Height() + h) / 2};
                d2dContext_->FillRoundedRectangle(
                    D2D1::RoundedRect(ToD2D(track), h / 2, h / 2),
                    Brush(row.on ? kAccent : kTrackOff, dim));
                const float knob = h / 2 - 3.0f * s;
                const float cx = row.on ? track.right - h / 2 : track.left + h / 2;
                d2dContext_->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(cx, track.top + h / 2), knob, knob),
                    Brush(row.on ? kSurface : kText, dim));
                Text(row.value, text_.value.Get(),
                     {track.left - 60.0f * s, r.top, track.left - 12.0f * s, r.bottom}, kTextDim,
                     dim);
                Text(row.label, text_.label.Get(),
                     {inner.left, r.top, track.left - 64.0f * s, r.bottom}, kText, dim);
                break;
            }
            case PanelRow::Kind::Action:
                Text(row.value, text_.value.Get(), inner, kTextDim, dim);
                Text(row.label, text_.label.Get(), {inner.left, r.top, inner.right - 70.0f * s, r.bottom},
                     kAccent, dim);
                break;
            case PanelRow::Kind::Danger:
                Text(row.label, text_.label.Get(), inner, kDanger, dim);
                break;
            case PanelRow::Kind::Key: {
                // The key in a small rounded box; amber while waiting for a new key.
                const float w = (row.on ? 120.0f : 86.0f) * s, h = 26.0f * s;
                const RectF chip = {inner.right - w, r.top + (r.Height() - h) / 2, inner.right,
                                    r.top + (r.Height() + h) / 2};
                const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(ToD2D(chip), 6.0f * s, 6.0f * s);
                d2dContext_->FillRoundedRectangle(rr, Brush(row.on ? kAccent : 0xFFFFFF,
                                                            row.on ? 1.0f : 0.08f));
                Text(row.on ? std::wstring(L"Press a key...") : row.value, text_.key.Get(), chip,
                     row.on ? kSurface : kText, dim);
                Text(row.label, text_.label.Get(), {inner.left, r.top, chip.left - 10.0f * s, r.bottom},
                     kText, dim);
                break;
            }
            case PanelRow::Kind::Note:
                Text(row.label, text_.note.Get(), inner, kTextDim, 1.0f);
                break;
        }
    }
    d2dContext_->PopAxisAlignedClip();

    // A thin scroll bar when the rows do not all fit.
    const float maxScroll = l.MaxScroll();
    if (maxScroll > 0.0f) {
        const float trackH = l.panelContent.Height();
        const float thumbH = std::max(24.0f * s, trackH * trackH / l.contentHeight);
        const float top = l.panelContent.top + (trackH - thumbH) * (o.scroll / maxScroll);
        const RectF thumb = {l.panel.right - 6.0f * s, top, l.panel.right - 3.0f * s,
                             top + thumbH};
        d2dContext_->FillRoundedRectangle(
            D2D1::RoundedRect(ToD2D(thumb), 1.5f * s, 1.5f * s), Brush(0xFFFFFF, 0.25f));
    }
}

void Renderer::DrawMessage(const OverlayState& o, float scale) {
    const float s = scale;
    const float winW = static_cast<float>(backWidth_);
    const float winH = static_cast<float>(backHeight_);
    const float cardW = std::min(520.0f * s, winW - 48.0f * s);
    if (cardW <= 0.0f) return;
    const float textW = cardW - 56.0f * s;

    float bodyH = 0.0f;
    if (!o.messageBody.empty()) {
        ComPtr<IDWriteTextLayout> layout;
        if (SUCCEEDED(dwrite_->CreateTextLayout(o.messageBody.c_str(),
                                                static_cast<UINT32>(o.messageBody.size()),
                                                text_.msgBody.Get(), textW, 1000.0f * s,
                                                &layout))) {
            DWRITE_TEXT_METRICS m = {};
            if (SUCCEEDED(layout->GetMetrics(&m))) bodyH = m.height;
        }
    }
    const float iconH = 44.0f * s, titleH = 32.0f * s;
    const float cardH = 28.0f * s + iconH + titleH + (bodyH > 0 ? 8.0f * s + bodyH : 0) + 28.0f * s;
    RectF card;
    card.left = (winW - cardW) / 2;
    card.right = card.left + cardW;
    card.top = std::max(0.0f, (winH - cardH) / 2);
    card.bottom = card.top + cardH;
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(ToD2D(card), 16.0f * s, 16.0f * s);
    d2dContext_->FillRoundedRectangle(rr, Brush(kSurface, 0.92f));
    d2dContext_->DrawRoundedRectangle(rr, Brush(0xFFFFFF, 0.08f), 1.0f * s);

    float y = card.top + 28.0f * s;
    Text(kIconMonitor, text_.bigIcon.Get(), {card.left, y, card.right, y + iconH}, kAccent, 1.0f);
    y += iconH;
    Text(o.messageTitle, text_.msgTitle.Get(),
         {card.left + 28.0f * s, y, card.right - 28.0f * s, y + titleH}, kText, 1.0f);
    y += titleH + 8.0f * s;
    if (bodyH > 0) {
        Text(o.messageBody, text_.msgBody.Get(),
             {card.left + 28.0f * s, y, card.right - 28.0f * s, y + bodyH + 2.0f * s}, kTextDim,
             1.0f);
    }
}

}  // namespace lumo
