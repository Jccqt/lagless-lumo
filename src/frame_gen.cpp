#include "frame_gen.h"

#include <cstring>

#include "log.h"
#include "shader_compile.h"

using Microsoft::WRL::ComPtr;

namespace lumo {
namespace {

constexpr int kTopRadius = 8;      // coarsest level: +-8 px there is +-128 px at full size
constexpr int kRefineRadius = 2;   // finer levels look +-2 px around their start
constexpr float kPenalty = 0.25f;  // levels of difference per pixel of straying

UINT DivUp(UINT a, UINT b) { return (a + b - 1) / b; }

bool MakeTexture(ID3D11Device* device, UINT width, UINT height, DXGI_FORMAT format, UINT bind,
                 ComPtr<ID3D11Texture2D>& tex) {
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = width;
    d.Height = height;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = format;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = bind;
    return SUCCEEDED(device->CreateTexture2D(&d, nullptr, &tex));
}

}  // namespace

void FrameGenerator::Init(ID3D11Device* device, ID3D11DeviceContext* context,
                          ID3D11VertexShader* fullscreenVs, ID3D11SamplerState* linearSampler) {
    device_ = device;
    context_ = context;
    fullscreenVs_ = fullscreenVs;
    linearSampler_ = linearSampler;
    failed_ = device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0;
    if (failed_) Log(L"Smooth mode needs a Direct3D 11 graphics card; it stays off.");
}

void FrameGenerator::Shutdown() {
    ReleaseResources();
    lumaQuarterCs_.Reset();
    halveCs_.Reset();
    searchCs_.Reset();
    propagateCs_.Reset();
    medianCs_.Reset();
    warpPs_.Reset();
    constants_.Reset();
    for (Timer& t : timers_) t = Timer{};
    shadersReady_ = false;
    device_ = nullptr;
    context_ = nullptr;
}

bool FrameGenerator::CreateShaders() {
    if (shadersReady_) return true;
    if (failed_ || !device_) return false;
    ComPtr<ID3DBlob> luma = CompileEmbedded("frame_gen.hlsl", "LumaQuarterCS", "cs_5_0");
    ComPtr<ID3DBlob> halve = CompileEmbedded("frame_gen.hlsl", "HalveCS", "cs_5_0");
    ComPtr<ID3DBlob> search = CompileEmbedded("frame_gen.hlsl", "SearchCS", "cs_5_0");
    ComPtr<ID3DBlob> propagate = CompileEmbedded("frame_gen.hlsl", "PropagateCS", "cs_5_0");
    ComPtr<ID3DBlob> median = CompileEmbedded("frame_gen.hlsl", "MedianCS", "cs_5_0");
    ComPtr<ID3DBlob> warp = CompileEmbedded("frame_gen.hlsl", "WarpPS", "ps_5_0");
    D3D11_BUFFER_DESC cb = {};
    cb.ByteWidth = (sizeof(Constants) + 15) & ~15u;
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (!luma || !halve || !search || !propagate || !median || !warp ||
        FAILED(device_->CreateComputeShader(luma->GetBufferPointer(), luma->GetBufferSize(),
                                            nullptr, &lumaQuarterCs_)) ||
        FAILED(device_->CreateComputeShader(halve->GetBufferPointer(), halve->GetBufferSize(),
                                            nullptr, &halveCs_)) ||
        FAILED(device_->CreateComputeShader(search->GetBufferPointer(), search->GetBufferSize(),
                                            nullptr, &searchCs_)) ||
        FAILED(device_->CreateComputeShader(propagate->GetBufferPointer(),
                                            propagate->GetBufferSize(), nullptr, &propagateCs_)) ||
        FAILED(device_->CreateComputeShader(median->GetBufferPointer(), median->GetBufferSize(),
                                            nullptr, &medianCs_)) ||
        FAILED(device_->CreatePixelShader(warp->GetBufferPointer(), warp->GetBufferSize(), nullptr,
                                          &warpPs_)) ||
        FAILED(device_->CreateBuffer(&cb, nullptr, &constants_))) {
        Log(L"Smooth mode could not set up its shaders; it stays off.");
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

void FrameGenerator::ReleaseResources() {
    for (Level& l : levels_) l = Level{};
    smoothField_.Reset();
    smoothFieldSrv_.Reset();
    smoothFieldUav_.Reset();
    prevRgb_.Reset();
    prevRgbSrv_.Reset();
    mid_.Reset();
    midRtv_.Reset();
    midSrv_.Reset();
    width_ = height_ = 0;
    hasPrevious_ = false;
}

bool FrameGenerator::EnsureResources(UINT width, UINT height) {
    if (width == width_ && height == height_ && mid_) return true;
    ReleaseResources();
    if (width < 64 || height < 64) return false;

    const UINT readWrite = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    UINT w = DivUp(width, 4), h = DivUp(height, 4);
    for (int i = 0; i < kLevels; ++i) {
        Level& l = levels_[i];
        l.width = w;
        l.height = h;
        l.gridWidth = DivUp(w, 4);
        l.gridHeight = DivUp(h, 4);
        for (int s = 0; s < 2; ++s) {
            if (!MakeTexture(device_, w, h, DXGI_FORMAT_R16_FLOAT, readWrite, l.luma[s]) ||
                FAILED(device_->CreateShaderResourceView(l.luma[s].Get(), nullptr, &l.lumaSrv[s])) ||
                FAILED(device_->CreateUnorderedAccessView(l.luma[s].Get(), nullptr, &l.lumaUav[s]))) {
                ReleaseResources();
                return false;
            }
        }
        if (!MakeTexture(device_, l.gridWidth, l.gridHeight, DXGI_FORMAT_R16G16B16A16_FLOAT,
                         readWrite, l.field) ||
            FAILED(device_->CreateShaderResourceView(l.field.Get(), nullptr, &l.fieldSrv)) ||
            FAILED(device_->CreateUnorderedAccessView(l.field.Get(), nullptr, &l.fieldUav)) ||
            !MakeTexture(device_, l.gridWidth, l.gridHeight, DXGI_FORMAT_R16G16B16A16_FLOAT,
                         readWrite, l.spare) ||
            FAILED(device_->CreateShaderResourceView(l.spare.Get(), nullptr, &l.spareSrv)) ||
            FAILED(device_->CreateUnorderedAccessView(l.spare.Get(), nullptr, &l.spareUav))) {
            ReleaseResources();
            return false;
        }
        w = DivUp(w, 2);
        h = DivUp(h, 2);
    }
    const Level& fine = levels_[0];
    if (!MakeTexture(device_, fine.gridWidth, fine.gridHeight, DXGI_FORMAT_R16G16B16A16_FLOAT,
                     readWrite, smoothField_) ||
        FAILED(device_->CreateShaderResourceView(smoothField_.Get(), nullptr, &smoothFieldSrv_)) ||
        FAILED(device_->CreateUnorderedAccessView(smoothField_.Get(), nullptr, &smoothFieldUav_)) ||
        !MakeTexture(device_, width, height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE,
                     prevRgb_) ||
        FAILED(device_->CreateShaderResourceView(prevRgb_.Get(), nullptr, &prevRgbSrv_)) ||
        !MakeTexture(device_, width, height, DXGI_FORMAT_R8G8B8A8_UNORM,
                     D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, mid_) ||
        FAILED(device_->CreateRenderTargetView(mid_.Get(), nullptr, &midRtv_)) ||
        FAILED(device_->CreateShaderResourceView(mid_.Get(), nullptr, &midSrv_))) {
        ReleaseResources();
        return false;
    }
    width_ = width;
    height_ = height;
    Log(L"Smooth mode ready for %ux%u (motion grid %ux%u).", width, height, fine.gridWidth,
        fine.gridHeight);
    return true;
}

void FrameGenerator::SetConstants(const Constants& c) {
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (SUCCEEDED(context_->Map(constants_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, &c, sizeof(c));
        context_->Unmap(constants_.Get(), 0);
    }
}

void FrameGenerator::Dispatch(ID3D11ComputeShader* shader, UINT width, UINT height) {
    context_->CSSetShader(shader, nullptr, 0);
    ID3D11Buffer* cb = constants_.Get();
    context_->CSSetConstantBuffers(0, 1, &cb);
    context_->CSSetSamplers(0, 1, &linearSampler_);
    context_->Dispatch(DivUp(width, 8), DivUp(height, 8), 1);
}

void FrameGenerator::UnbindCompute() {
    ID3D11ShaderResourceView* noSrv[9] = {};
    ID3D11UnorderedAccessView* noUav[2] = {};
    context_->CSSetShaderResources(0, 9, noSrv);
    context_->CSSetUnorderedAccessViews(0, 2, noUav, nullptr);
    context_->CSSetShader(nullptr, nullptr, 0);
}

// Brightness copies at 1/4, 1/8 and 1/16 size, into the given slot.
void FrameGenerator::BuildPyramid(ID3D11ShaderResourceView* rgbSrv, int slot) {
    Constants c = {};
    c.srcSize[0] = static_cast<int>(width_);
    c.srcSize[1] = static_cast<int>(height_);
    c.dstSize[0] = static_cast<int>(levels_[0].width);
    c.dstSize[1] = static_cast<int>(levels_[0].height);
    SetConstants(c);
    context_->CSSetShaderResources(0, 1, &rgbSrv);
    ID3D11UnorderedAccessView* uav = levels_[0].lumaUav[slot].Get();
    context_->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    Dispatch(lumaQuarterCs_.Get(), levels_[0].width, levels_[0].height);
    UnbindCompute();

    for (int i = 1; i < kLevels; ++i) {
        const Level& src = levels_[i - 1];
        const Level& dst = levels_[i];
        c.srcSize[0] = static_cast<int>(src.width);
        c.srcSize[1] = static_cast<int>(src.height);
        c.dstSize[0] = static_cast<int>(dst.width);
        c.dstSize[1] = static_cast<int>(dst.height);
        SetConstants(c);
        ID3D11ShaderResourceView* srv = src.lumaSrv[slot].Get();
        context_->CSSetShaderResources(1, 1, &srv);
        uav = dst.lumaUav[slot].Get();
        context_->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        Dispatch(halveCs_.Get(), dst.width, dst.height);
        UnbindCompute();
    }
}

// Motion guesses, coarsest level first, then the median filter.
void FrameGenerator::Search(int prevSlot, int curSlot) {
    for (int i = kLevels - 1; i >= 0; --i) {
        const Level& l = levels_[i];
        const bool top = i == kLevels - 1;
        const Level& parent = top ? l : levels_[i + 1];
        Constants c = {};
        c.srcSize[0] = static_cast<int>(l.width);
        c.srcSize[1] = static_cast<int>(l.height);
        c.gridSize[0] = static_cast<int>(l.gridWidth);
        c.gridSize[1] = static_cast<int>(l.gridHeight);
        c.parentSize[0] = static_cast<int>(parent.gridWidth);
        c.parentSize[1] = static_cast<int>(parent.gridHeight);
        c.radius = top ? kTopRadius : kRefineRadius;
        c.topLevel = top ? 1 : 0;
        c.penalty = kPenalty;
        c.halfStep = i == 0 ? 1.0f : 0.0f;
        SetConstants(c);
        ID3D11ShaderResourceView* srvs[3] = {l.lumaSrv[prevSlot].Get(), l.lumaSrv[curSlot].Get(),
                                             top ? nullptr : parent.fieldSrv.Get()};
        context_->CSSetShaderResources(2, 3, srvs);
        ID3D11UnorderedAccessView* uav = l.fieldUav.Get();
        context_->CSSetUnorderedAccessViews(1, 1, &uav, nullptr);
        Dispatch(searchCs_.Get(), l.gridWidth, l.gridHeight);
        UnbindCompute();

        // Two neighbour passes: field -> spare -> field.
        for (int pass = 0; pass < 2; ++pass) {
            ID3D11ShaderResourceView* lumas[2] = {l.lumaSrv[prevSlot].Get(), l.lumaSrv[curSlot].Get()};
            context_->CSSetShaderResources(2, 2, lumas);
            ID3D11ShaderResourceView* in = pass == 0 ? l.fieldSrv.Get() : l.spareSrv.Get();
            context_->CSSetShaderResources(5, 1, &in);
            uav = pass == 0 ? l.spareUav.Get() : l.fieldUav.Get();
            context_->CSSetUnorderedAccessViews(1, 1, &uav, nullptr);
            Dispatch(propagateCs_.Get(), l.gridWidth, l.gridHeight);
            UnbindCompute();
        }
    }

    const Level& fine = levels_[0];
    Constants c = {};
    c.gridSize[0] = static_cast<int>(fine.gridWidth);
    c.gridSize[1] = static_cast<int>(fine.gridHeight);
    SetConstants(c);
    ID3D11ShaderResourceView* srv = fine.fieldSrv.Get();
    context_->CSSetShaderResources(5, 1, &srv);
    ID3D11UnorderedAccessView* uav = smoothFieldUav_.Get();
    context_->CSSetUnorderedAccessViews(1, 1, &uav, nullptr);
    Dispatch(medianCs_.Get(), fine.gridWidth, fine.gridHeight);
    UnbindCompute();
}

// Draws the in-between frame from the previous frame and this one.
void FrameGenerator::Warp(ID3D11ShaderResourceView* curSrv) {
    Constants c = {};
    c.srcSize[0] = static_cast<int>(width_);
    c.srcSize[1] = static_cast<int>(height_);
    c.gridSize[0] = static_cast<int>(levels_[0].gridWidth);
    c.gridSize[1] = static_cast<int>(levels_[0].gridHeight);
    SetConstants(c);

    D3D11_VIEWPORT vp = {};
    vp.Width = static_cast<float>(width_);
    vp.Height = static_cast<float>(height_);
    vp.MaxDepth = 1.0f;
    ID3D11RenderTargetView* rtv = midRtv_.Get();
    context_->OMSetRenderTargets(1, &rtv, nullptr);
    context_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context_->RSSetState(nullptr);
    context_->RSSetViewports(1, &vp);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetInputLayout(nullptr);
    context_->VSSetShader(fullscreenVs_, nullptr, 0);
    context_->GSSetShader(nullptr, nullptr, 0);
    context_->PSSetShader(warpPs_.Get(), nullptr, 0);
    ID3D11Buffer* cb = constants_.Get();
    context_->PSSetConstantBuffers(0, 1, &cb);
    context_->PSSetSamplers(0, 1, &linearSampler_);
    ID3D11ShaderResourceView* srvs[3] = {prevRgbSrv_.Get(), curSrv, smoothFieldSrv_.Get()};
    context_->PSSetShaderResources(6, 3, srvs);
    context_->Draw(3, 0);
    ID3D11ShaderResourceView* none[3] = {};
    context_->PSSetShaderResources(6, 3, none);
    context_->OMSetRenderTargets(0, nullptr, nullptr);
}

bool FrameGenerator::OnNewFrame(ID3D11Texture2D* rgb, ID3D11ShaderResourceView* rgbSrv,
                                UINT width, UINT height, bool makeInBetween) {
    if (!rgb || !rgbSrv || !CreateShaders() || !EnsureResources(width, height)) return false;

    Timer* timer = nullptr;
    const bool draw = makeInBetween && hasPrevious_;
    if (draw) {
        Timer& t = timers_[nextTimer_];
        if (!t.inFlight && t.disjoint && t.start && t.end) {
            timer = &t;
            context_->Begin(t.disjoint.Get());
            context_->End(t.start.Get());
        }
    }

    const int curSlot = hasPrevious_ ? 1 - prevSlot_ : 0;
    BuildPyramid(rgbSrv, curSlot);
    if (draw) {
        Search(prevSlot_, curSlot);
        Warp(rgbSrv);
    }
    // This frame becomes the previous one for next time. The copy runs
    // after the drawing above, in order, on the GPU.
    context_->CopyResource(prevRgb_.Get(), rgb);
    prevSlot_ = curSlot;
    hasPrevious_ = true;

    if (timer) {
        context_->End(timer->end.Get());
        context_->End(timer->disjoint.Get());
        timer->inFlight = true;
        nextTimer_ = (nextTimer_ + 1) % kTimers;
    }
    return draw;
}

double FrameGenerator::RecentGpuMs() {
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
            continue;  // not ready yet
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
