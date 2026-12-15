#include "renderer.h"

#include <d3dcompiler.h>
#include <mfapi.h>

#include <algorithm>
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

    return CreateShaders() && CreateTargets();
}

void Renderer::Shutdown() {
    if (context_) context_->ClearState();
    if (waitable_) {
        CloseHandle(waitable_);
        waitable_ = nullptr;
    }
    rgbSrv_.Reset();
    rgbRtv_.Reset();
    rgb_.Reset();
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
    if (!vs || !nv12 || !yuy2 || !copy) return false;

    if (FAILED(device_->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr,
                                           &fullscreenVs_)) ||
        FAILED(device_->CreatePixelShader(nv12->GetBufferPointer(), nv12->GetBufferSize(),
                                          nullptr, &nv12ScalePs_)) ||
        FAILED(device_->CreatePixelShader(yuy2->GetBufferPointer(), yuy2->GetBufferSize(),
                                          nullptr, &yuy2Ps_)) ||
        FAILED(device_->CreatePixelShader(copy->GetBufferPointer(), copy->GetBufferSize(),
                                          nullptr, &copyPs_))) {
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
    for (auto& slot : staging_) slot = StagingSlot{};
    nextStaging_ = 0;
    hasFrame_ = false;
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

    if (format.subtype == MFVideoFormat_YUY2) {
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

bool Renderer::UploadFrame(const CapturedFrame& frame) {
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
    if (f.subtype == MFVideoFormat_YUY2) ConvertToRgb();
    hasFrame_ = true;
    return true;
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

// YUY2 only: converts the packed frame to RGB at its own size.
void Renderer::ConvertToRgb() {
    UpdateConstants();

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
    context_->PSSetShader(yuy2Ps_.Get(), nullptr, 0);
    ID3D11ShaderResourceView* srv = planeASrv_.Get();
    context_->PSSetShaderResources(0, 1, &srv);
    context_->Draw(3, 0);

    ID3D11ShaderResourceView* none = nullptr;
    context_->PSSetShaderResources(0, 1, &none);
}

bool Renderer::Present() {
    if (!swapChain_ || !backBufferRtv_) return false;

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

        context_->RSSetViewports(1, &vp);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->IASetInputLayout(nullptr);
        context_->VSSetShader(fullscreenVs_.Get(), nullptr, 0);
        ID3D11SamplerState* sampler = linearSampler_.Get();
        context_->PSSetSamplers(0, 1, &sampler);
        ID3D11ShaderResourceView* srvs[2] = {nullptr, nullptr};
        if (format_.subtype == MFVideoFormat_NV12) {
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
    } else {
        context_->ClearRenderTargetView(rtv, black);
    }

    const bool vsync = vsync_.load();
    const UINT interval = vsync ? 1 : 0;
    const UINT flags = (!vsync && tearingSupported_) ? DXGI_PRESENT_ALLOW_TEARING : 0;
    HRESULT hr = swapChain_->Present(interval, flags);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        Log(L"The GPU device was lost: %s", HrToString(device_->GetDeviceRemovedReason()).c_str());
        return false;
    }
    return true;
}

}  // namespace lumo
