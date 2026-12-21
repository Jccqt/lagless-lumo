#include "restorer.h"

#include <cstdio>
#include <cstring>

#include "log.h"
#include "shader_compile.h"

namespace lumo {

using Microsoft::WRL::ComPtr;

void Restorer::Init(ID3D11Device* device, ID3D11DeviceContext* context,
                    ID3D11VertexShader* fullscreenVs) {
    device_ = device;
    context_ = context;
    fullscreenVs_ = fullscreenVs;
    failed_ = device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0;
    if (failed_) Log(L"Restore needs a Direct3D 11 graphics card; it stays off.");
}

void Restorer::Shutdown() {
    for (int i = 0; i < kLayers; ++i) {
        layerPs_[i].Reset();
        layerTex_[i].Reset();
        layerRtv_[i].Reset();
        layerSrv_[i].Reset();
    }
    outputPs_.Reset();
    constants_.Reset();
    for (Timer& t : timers_) t = Timer{};
    shadersReady_ = false;
    width_ = height_ = 0;
    device_ = nullptr;
    context_ = nullptr;
}

bool Restorer::CreateShaders() {
    if (shadersReady_) return true;
    if (failed_ || !device_) return false;
    bool ok = true;
    for (int i = 0; i < kLayers && ok; ++i) {
        char entry[16];
        std::snprintf(entry, sizeof(entry), "Layer%dPS", i);
        ComPtr<ID3DBlob> code = CompileEmbedded("restore.hlsl", entry, "ps_5_0");
        ok = code && SUCCEEDED(device_->CreatePixelShader(code->GetBufferPointer(),
                                                          code->GetBufferSize(), nullptr,
                                                          &layerPs_[i]));
    }
    ComPtr<ID3DBlob> out = CompileEmbedded("restore.hlsl", "OutputPS", "ps_5_0");
    D3D11_BUFFER_DESC cb = {};
    cb.ByteWidth = (sizeof(Constants) + 15) & ~15u;
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ok = ok && out &&
         SUCCEEDED(device_->CreatePixelShader(out->GetBufferPointer(), out->GetBufferSize(),
                                              nullptr, &outputPs_)) &&
         SUCCEEDED(device_->CreateBuffer(&cb, nullptr, &constants_));
    if (!ok) {
        Log(L"Restore could not set up its shaders; it stays off.");
        failed_ = true;
        return false;
    }
    D3D11_QUERY_DESC q = {};
    for (Timer& t : timers_) {
        q.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
        device_->CreateQuery(&q, &t.disjoint);
        q.Query = D3D11_QUERY_TIMESTAMP;
        device_->CreateQuery(&q, &t.start);
        device_->CreateQuery(&q, &t.end);
    }
    shadersReady_ = true;
    return true;
}

bool Restorer::EnsureTargets(UINT width, UINT height) {
    if (width == width_ && height == height_ && layerTex_[0]) return true;
    for (int i = 0; i < kLayers; ++i) {
        layerTex_[i].Reset();
        layerRtv_[i].Reset();
        layerSrv_[i].Reset();
    }
    width_ = height_ = 0;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = width;
    d.Height = height;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    for (int i = 0; i < kLayers; ++i) {
        if (FAILED(device_->CreateTexture2D(&d, nullptr, &layerTex_[i])) ||
            FAILED(device_->CreateRenderTargetView(layerTex_[i].Get(), nullptr, &layerRtv_[i])) ||
            FAILED(device_->CreateShaderResourceView(layerTex_[i].Get(), nullptr, &layerSrv_[i]))) {
            Log(L"Restore could not make its textures for %ux%u.", width, height);
            return false;
        }
    }
    width_ = width;
    height_ = height;
    Log(L"Restore ready for %ux%u.", width, height);
    return true;
}

bool Restorer::Run(ID3D11ShaderResourceView* source, UINT width, UINT height,
                   const StretchInfo& stretch, ID3D11RenderTargetView* target) {
    if (!source || !target || width < 16 || height < 16 || !CreateShaders() ||
        !EnsureTargets(width, height)) {
        return false;
    }
    Timer* timer = nullptr;
    {
        Timer& t = timers_[nextTimer_];
        if (!t.inFlight && t.disjoint && t.start && t.end) {
            timer = &t;
            context_->Begin(t.disjoint.Get());
            context_->End(t.start.Get());
        }
    }

    Constants c = {};
    c.size[0] = static_cast<int>(width);
    c.size[1] = static_cast<int>(height);
    c.phaseKnown = stretch.period == 3 ? 1 : 0;
    c.phaseOffset[0] = stretch.period == 3 ? stretch.offsetX : 0;
    c.phaseOffset[1] = stretch.period == 3 ? stretch.offsetY : 0;
    c.amount = 1.0f;
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context_->Map(constants_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        return false;
    }
    std::memcpy(mapped.pData, &c, sizeof(c));
    context_->Unmap(constants_.Get(), 0);

    D3D11_VIEWPORT vp = {};
    vp.Width = static_cast<float>(width);
    vp.Height = static_cast<float>(height);
    vp.MaxDepth = 1.0f;
    context_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context_->RSSetState(nullptr);
    context_->RSSetViewports(1, &vp);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetInputLayout(nullptr);
    context_->VSSetShader(fullscreenVs_, nullptr, 0);
    ID3D11Buffer* cb = constants_.Get();
    context_->PSSetConstantBuffers(0, 1, &cb);

    // Each layer reads the one before it (t1 + i - 1); layer 0 and the
    // output read the picture (t0); the output reads every layer.
    ID3D11ShaderResourceView* none[7] = {};
    for (int i = 0; i <= kLayers; ++i) {
        const bool output = i == kLayers;
        ID3D11RenderTargetView* rtv = output ? target : layerRtv_[i].Get();
        context_->OMSetRenderTargets(1, &rtv, nullptr);
        ID3D11ShaderResourceView* srvs[7] = {source};
        if (output) {
            for (int l = 0; l < kLayers; ++l) srvs[1 + l] = layerSrv_[l].Get();
        } else if (i > 0) {
            srvs[i] = layerSrv_[i - 1].Get();
        }
        context_->PSSetShaderResources(0, 7, srvs);
        context_->PSSetShader(output ? outputPs_.Get() : layerPs_[i].Get(), nullptr, 0);
        context_->Draw(3, 0);
        context_->PSSetShaderResources(0, 7, none);
        context_->OMSetRenderTargets(0, nullptr, nullptr);
    }

    if (timer) {
        context_->End(timer->end.Get());
        context_->End(timer->disjoint.Get());
        timer->inFlight = true;
        nextTimer_ = (nextTimer_ + 1) % kTimers;
    }
    return true;
}

double Restorer::RecentGpuMs() {
    for (Timer& t : timers_) {
        if (!t.inFlight) continue;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint = {};
        UINT64 start = 0, end = 0;
        if (context_->GetData(t.disjoint.Get(), &disjoint, sizeof(disjoint),
                              D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
            context_->GetData(t.start.Get(), &start, sizeof(start),
                              D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
            context_->GetData(t.end.Get(), &end, sizeof(end), D3D11_ASYNC_GETDATA_DONOTFLUSH) !=
                S_OK) {
            continue;
        }
        t.inFlight = false;
        if (!disjoint.Disjoint && disjoint.Frequency > 0 && end >= start) {
            recentGpuMs_ = static_cast<double>(end - start) * 1000.0 /
                           static_cast<double>(disjoint.Frequency);
        }
    }
    return recentGpuMs_;
}

}  // namespace lumo
