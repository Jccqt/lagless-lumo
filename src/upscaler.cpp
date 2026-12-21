#include "upscaler.h"

#include <cmath>
#include <cstring>

#include "log.h"
#include "shader_compile.h"

using Microsoft::WRL::ComPtr;

namespace lumo {
namespace {

unsigned int AsUint(float f) {
    unsigned int u = 0;
    std::memcpy(&u, &f, sizeof(u));
    return u;
}

}  // namespace

void FsrEasuConstants(unsigned int con[16], float inWidth, float inHeight, float outWidth,
                      float outHeight) {
    // Mirrors FsrEasuCon in third_party/fsr1/ffx_fsr1.h, with the whole
    // source texture as the input viewport.
    const float c[16] = {
        inWidth / outWidth,
        inHeight / outHeight,
        0.5f * inWidth / outWidth - 0.5f,
        0.5f * inHeight / outHeight - 0.5f,
        1.0f / inWidth,
        1.0f / inHeight,
        1.0f / inWidth,
        -1.0f / inHeight,
        -1.0f / inWidth,
        2.0f / inHeight,
        1.0f / inWidth,
        2.0f / inHeight,
        0.0f,
        4.0f / inHeight,
        0.0f,
        0.0f,
    };
    for (int i = 0; i < 16; ++i) con[i] = AsUint(c[i]);
}

void FsrRcasConstants(unsigned int con[4], float sharpness) {
    // Mirrors FsrRcasCon; the packed half-precision value is not used by
    // the 32-bit shader path, so it stays 0.
    con[0] = AsUint(std::exp2(-sharpness));
    con[1] = con[2] = con[3] = 0;
}

void Upscaler::Init(ID3D11Device* device, ID3D11DeviceContext* context,
                    ID3D11VertexShader* fullscreenVs, ID3D11SamplerState* linearSampler,
                    ID3D11PixelShader* copyPs) {
    device_ = device;
    context_ = context;
    fullscreenVs_ = fullscreenVs;
    linearSampler_ = linearSampler;
    copyPs_ = copyPs;
    failed_ = device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0;
    if (failed_) Log(L"FSR 1 needs a Direct3D 11 graphics card; upscaling stays off.");
}

void Upscaler::Shutdown() {
    easuPs_.Reset();
    rcasPs_.Reset();
    constants_.Reset();
    scaled_.Reset();
    scaledRtv_.Reset();
    scaledSrv_.Reset();
    scaledWidth_ = scaledHeight_ = 0;
    shadersReady_ = false;
    device_ = nullptr;
    context_ = nullptr;
}

bool Upscaler::CreateShaders() {
    if (shadersReady_) return true;
    if (failed_ || !device_) return false;
    ComPtr<ID3DBlob> easu = CompileEmbedded("fsr1.hlsl", "EasuPS", "ps_5_0");
    ComPtr<ID3DBlob> rcas = CompileEmbedded("fsr1.hlsl", "RcasPS", "ps_5_0");
    D3D11_BUFFER_DESC cb = {};
    cb.ByteWidth = sizeof(Constants);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (!easu || !rcas ||
        FAILED(device_->CreatePixelShader(easu->GetBufferPointer(), easu->GetBufferSize(), nullptr,
                                          &easuPs_)) ||
        FAILED(device_->CreatePixelShader(rcas->GetBufferPointer(), rcas->GetBufferSize(), nullptr,
                                          &rcasPs_)) ||
        FAILED(device_->CreateBuffer(&cb, nullptr, &constants_))) {
        Log(L"FSR 1 could not set up its shaders; upscaling stays off.");
        failed_ = true;
        return false;
    }
    shadersReady_ = true;
    Log(L"FSR 1 is ready.");
    return true;
}

bool Upscaler::EnsureTarget(UINT width, UINT height) {
    if (scaled_ && width == scaledWidth_ && height == scaledHeight_) return true;
    scaled_.Reset();
    scaledRtv_.Reset();
    scaledSrv_.Reset();
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = width;
    d.Height = height;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device_->CreateTexture2D(&d, nullptr, &scaled_)) ||
        FAILED(device_->CreateRenderTargetView(scaled_.Get(), nullptr, &scaledRtv_)) ||
        FAILED(device_->CreateShaderResourceView(scaled_.Get(), nullptr, &scaledSrv_))) {
        scaled_.Reset();
        return false;
    }
    scaledWidth_ = width;
    scaledHeight_ = height;
    return true;
}

bool Upscaler::Draw(UpscalerKind kind, ID3D11ShaderResourceView* source, UINT srcWidth,
                    UINT srcHeight, ID3D11RenderTargetView* target, int x, int y, UINT width,
                    UINT height) {
    if (kind == UpscalerKind::Off || !source || !target || srcWidth == 0 || srcHeight == 0 ||
        width == 0 || height == 0 || !CreateShaders() || !EnsureTarget(width, height)) {
        return false;
    }

    Constants c = {};
    FsrEasuConstants(&c.con0[0], static_cast<float>(srcWidth), static_cast<float>(srcHeight),
                     static_cast<float>(width), static_cast<float>(height));
    // Sharpness in "stops": 0 is the strongest and each stop halves it.
    // Full strength made HUD text and outlines look crunchy on Switch
    // footage, so both choices stay a little below it.
    FsrRcasConstants(c.rcas, kind == UpscalerKind::Fsr1Sharp ? 0.25f : 0.75f);
    c.outOffset[0] = x;
    c.outOffset[1] = y;
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context_->Map(constants_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        return false;
    }
    std::memcpy(mapped.pData, &c, sizeof(c));
    context_->Unmap(constants_.Get(), 0);

    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetInputLayout(nullptr);
    context_->VSSetShader(fullscreenVs_, nullptr, 0);
    context_->PSSetSamplers(0, 1, &linearSampler_);
    ID3D11Buffer* cb = constants_.Get();
    context_->PSSetConstantBuffers(1, 1, &cb);

    // Pass 1: to the picture's size on screen. EASU only enlarges; for a
    // smaller window plain filtering is as good and cheaper.
    D3D11_VIEWPORT vp = {};
    vp.Width = static_cast<float>(width);
    vp.Height = static_cast<float>(height);
    vp.MaxDepth = 1.0f;
    ID3D11RenderTargetView* rtv = scaledRtv_.Get();
    context_->OMSetRenderTargets(1, &rtv, nullptr);
    context_->RSSetViewports(1, &vp);
    const bool enlarge = width > srcWidth || height > srcHeight;
    context_->PSSetShader(enlarge ? easuPs_.Get() : copyPs_, nullptr, 0);
    context_->PSSetShaderResources(0, 1, &source);
    context_->Draw(3, 0);
    ID3D11ShaderResourceView* none = nullptr;
    context_->PSSetShaderResources(0, 1, &none);

    // Pass 2: sharpen onto the window.
    vp.TopLeftX = static_cast<float>(x);
    vp.TopLeftY = static_cast<float>(y);
    context_->OMSetRenderTargets(1, &target, nullptr);
    context_->RSSetViewports(1, &vp);
    context_->PSSetShader(rcasPs_.Get(), nullptr, 0);
    ID3D11ShaderResourceView* scaled = scaledSrv_.Get();
    context_->PSSetShaderResources(0, 1, &scaled);
    context_->Draw(3, 0);
    context_->PSSetShaderResources(0, 1, &none);
    return true;
}

}  // namespace lumo
