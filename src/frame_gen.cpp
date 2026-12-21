#include "frame_gen.h"

#include <cstring>
#include <initializer_list>

#include "log.h"
#include "shader_compile.h"

using Microsoft::WRL::ComPtr;

namespace lumo {
namespace {

constexpr int kTopRadius = 8;      // coarsest level: +-8 px there is +-128 px at full size
constexpr int kRefineRadius = 2;   // finer levels look +-2 px around their start
constexpr float kPenalty = 0.25f;  // levels of difference per pixel of straying

constexpr UINT kReadWrite = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;

UINT DivUp(UINT a, UINT b) { return (a + b - 1) / b; }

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
    ComPtr<ID3D11ComputeShader>* shaders[] = {
        &lumaQuarterCs_, &halveCs_,  &halfLumaCs_,  &searchCs_,     &propagateCs_,
        &medianCs_,      &denseCs_,  &refineCs_,    &errorCs_,      &spreadMaxCs_,
        &spreadBlurCs_,  &confidenceCs_, &historyCs_};
    for (ComPtr<ID3D11ComputeShader>* cs : shaders) cs->Reset();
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

    struct Entry {
        const char* name;
        ComPtr<ID3D11ComputeShader>* cs;
    };
    const Entry entries[] = {
        {"LumaQuarterCS", &lumaQuarterCs_}, {"HalveCS", &halveCs_},
        {"HalfLumaCS", &halfLumaCs_},       {"SearchCS", &searchCs_},
        {"PropagateCS", &propagateCs_},     {"MedianCS", &medianCs_},
        {"DenseCS", &denseCs_},             {"RefineCS", &refineCs_},
        {"ErrorCS", &errorCs_},             {"SpreadMaxCS", &spreadMaxCs_},
        {"SpreadBlurCS", &spreadBlurCs_},   {"ConfidenceCS", &confidenceCs_},
        {"HistoryCS", &historyCs_},
    };
    bool ok = true;
    for (const Entry& e : entries) {
        ComPtr<ID3DBlob> code = CompileEmbedded("frame_gen.hlsl", e.name, "cs_5_0");
        ok = ok && code &&
             SUCCEEDED(device_->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(),
                                                    nullptr, e.cs->ReleaseAndGetAddressOf()));
    }
    ComPtr<ID3DBlob> warp = CompileEmbedded("frame_gen.hlsl", "WarpPS", "ps_5_0");
    D3D11_BUFFER_DESC cb = {};
    cb.ByteWidth = (sizeof(Constants) + 15) & ~15u;
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ok = ok && warp &&
         SUCCEEDED(device_->CreatePixelShader(warp->GetBufferPointer(), warp->GetBufferSize(),
                                              nullptr, &warpPs_)) &&
         SUCCEEDED(device_->CreateBuffer(&cb, nullptr, &constants_));
    if (!ok) {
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

bool FrameGenerator::MakeSurface(UINT width, UINT height, DXGI_FORMAT format, UINT bind,
                                 Surface& s) {
    s = Surface{};
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = width;
    d.Height = height;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = format;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = bind;
    if (FAILED(device_->CreateTexture2D(&d, nullptr, &s.tex))) return false;
    if ((bind & D3D11_BIND_SHADER_RESOURCE) &&
        FAILED(device_->CreateShaderResourceView(s.tex.Get(), nullptr, &s.srv))) {
        return false;
    }
    if ((bind & D3D11_BIND_UNORDERED_ACCESS) &&
        FAILED(device_->CreateUnorderedAccessView(s.tex.Get(), nullptr, &s.uav))) {
        return false;
    }
    if ((bind & D3D11_BIND_RENDER_TARGET) &&
        FAILED(device_->CreateRenderTargetView(s.tex.Get(), nullptr, &s.rtv))) {
        return false;
    }
    s.width = width;
    s.height = height;
    return true;
}

void FrameGenerator::ReleaseResources() {
    for (Level& l : levels_) l = Level{};
    for (Surface* s : {&halfLuma_[0], &halfLuma_[1], &median_, &dense_, &fine_, &marks_[0],
                       &marks_[1], &confidence_, &history_, &prevRgb_, &mid_}) {
        *s = Surface{};
    }
    width_ = height_ = 0;
    hasPrevious_ = false;
}

bool FrameGenerator::EnsureResources(UINT width, UINT height) {
    if (width == width_ && height == height_ && mid_.tex) return true;
    ReleaseResources();
    if (width < 64 || height < 64) return false;

    const DXGI_FORMAT vec = DXGI_FORMAT_R16G16B16A16_FLOAT;
    const DXGI_FORMAT one = DXGI_FORMAT_R16_FLOAT;
    bool ok = true;
    UINT w = DivUp(width, 4), h = DivUp(height, 4);
    for (int i = 0; i < kLevels && ok; ++i) {
        Level& l = levels_[i];
        ok = MakeSurface(w, h, one, kReadWrite, l.luma[0]) &&
             MakeSurface(w, h, one, kReadWrite, l.luma[1]) &&
             MakeSurface(DivUp(w, 4), DivUp(h, 4), vec, kReadWrite, l.field) &&
             MakeSurface(DivUp(w, 4), DivUp(h, 4), vec, kReadWrite, l.spare);
        w = DivUp(w, 2);
        h = DivUp(h, 2);
    }
    const Level& fine = levels_[0];
    const UINT hw = DivUp(width, 2), hh = DivUp(height, 2);
    ok = ok && MakeSurface(hw, hh, one, kReadWrite, halfLuma_[0]) &&
         MakeSurface(hw, hh, one, kReadWrite, halfLuma_[1]) &&
         MakeSurface(fine.field.width, fine.field.height, vec, kReadWrite, median_) &&
         MakeSurface(fine.luma[0].width, fine.luma[0].height, vec, kReadWrite, dense_) &&
         MakeSurface(hw, hh, vec, kReadWrite, fine_) &&
         MakeSurface(fine.luma[0].width, fine.luma[0].height, one, kReadWrite, marks_[0]) &&
         MakeSurface(fine.luma[0].width, fine.luma[0].height, one, kReadWrite, marks_[1]) &&
         MakeSurface(1, 1, DXGI_FORMAT_R32_FLOAT, kReadWrite, confidence_) &&
         MakeSurface(width, height, DXGI_FORMAT_R32_FLOAT, kReadWrite, history_) &&
         MakeSurface(width, height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE,
                     prevRgb_) &&
         MakeSurface(width, height, DXGI_FORMAT_R8G8B8A8_UNORM,
                     D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, mid_);
    if (!ok) {
        Log(L"Smooth mode could not make its textures for %ux%u.", width, height);
        ReleaseResources();
        return false;
    }
    const float zero[4] = {0, 0, 0, 0};
    context_->ClearUnorderedAccessViewFloat(history_.uav.Get(), zero);
    width_ = width;
    height_ = height;
    Log(L"Smooth mode ready for %ux%u.", width, height);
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
    ID3D11ShaderResourceView* noSrv[12] = {};
    ID3D11UnorderedAccessView* noUav[5] = {};
    context_->CSSetShaderResources(0, 12, noSrv);
    context_->CSSetUnorderedAccessViews(0, 5, noUav, nullptr);
    context_->CSSetShader(nullptr, nullptr, 0);
}

namespace {
void Size(int out[2], UINT w, UINT h) {
    out[0] = static_cast<int>(w);
    out[1] = static_cast<int>(h);
}
}  // namespace

// Brightness copies at 1/2, 1/4, 1/8 and 1/16 size, into the given slot.
void FrameGenerator::BuildPyramid(ID3D11ShaderResourceView* rgbSrv, int slot) {
    Constants c = {};
    Size(c.srcSize, width_, height_);
    Size(c.dstSize, halfLuma_[slot].width, halfLuma_[slot].height);
    SetConstants(c);
    context_->CSSetShaderResources(0, 1, &rgbSrv);
    ID3D11UnorderedAccessView* uav = halfLuma_[slot].uav.Get();
    context_->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    Dispatch(halfLumaCs_.Get(), halfLuma_[slot].width, halfLuma_[slot].height);
    UnbindCompute();

    const Surface& q = levels_[0].luma[slot];
    Size(c.dstSize, q.width, q.height);
    SetConstants(c);
    context_->CSSetShaderResources(0, 1, &rgbSrv);
    uav = q.uav.Get();
    context_->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    Dispatch(lumaQuarterCs_.Get(), q.width, q.height);
    UnbindCompute();

    for (int i = 1; i < kLevels; ++i) {
        const Surface& src = levels_[i - 1].luma[slot];
        const Surface& dst = levels_[i].luma[slot];
        Size(c.srcSize, src.width, src.height);
        Size(c.dstSize, dst.width, dst.height);
        SetConstants(c);
        ID3D11ShaderResourceView* srv = src.srv.Get();
        context_->CSSetShaderResources(1, 1, &srv);
        uav = dst.uav.Get();
        context_->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        Dispatch(halveCs_.Get(), dst.width, dst.height);
        UnbindCompute();
    }
}

// Block motion guesses, coarsest level first, each followed by two
// neighbour passes; then the median of the finest level.
void FrameGenerator::Search(int prevSlot, int curSlot) {
    for (int i = kLevels - 1; i >= 0; --i) {
        const Level& l = levels_[i];
        const bool top = i == kLevels - 1;
        const Level& parent = top ? l : levels_[i + 1];
        Constants c = {};
        Size(c.srcSize, l.luma[0].width, l.luma[0].height);
        Size(c.gridSize, l.field.width, l.field.height);
        Size(c.parentSize, parent.field.width, parent.field.height);
        c.radius = top ? kTopRadius : kRefineRadius;
        c.topLevel = top ? 1 : 0;
        c.penalty = kPenalty;
        c.halfStep = i == 0 ? 1.0f : 0.0f;
        SetConstants(c);
        ID3D11ShaderResourceView* srvs[3] = {l.luma[prevSlot].srv.Get(), l.luma[curSlot].srv.Get(),
                                             top ? nullptr : parent.field.srv.Get()};
        context_->CSSetShaderResources(2, 3, srvs);
        ID3D11UnorderedAccessView* uav = l.field.uav.Get();
        context_->CSSetUnorderedAccessViews(1, 1, &uav, nullptr);
        Dispatch(searchCs_.Get(), l.field.width, l.field.height);
        UnbindCompute();

        for (int pass = 0; pass < 2; ++pass) {
            ID3D11ShaderResourceView* lumas[2] = {l.luma[prevSlot].srv.Get(),
                                                  l.luma[curSlot].srv.Get()};
            context_->CSSetShaderResources(2, 2, lumas);
            ID3D11ShaderResourceView* in = pass == 0 ? l.field.srv.Get() : l.spare.srv.Get();
            context_->CSSetShaderResources(5, 1, &in);
            uav = pass == 0 ? l.spare.uav.Get() : l.field.uav.Get();
            context_->CSSetUnorderedAccessViews(1, 1, &uav, nullptr);
            Dispatch(propagateCs_.Get(), l.field.width, l.field.height);
            UnbindCompute();
        }
    }

    const Level& fine = levels_[0];
    Constants c = {};
    Size(c.gridSize, fine.field.width, fine.field.height);
    SetConstants(c);
    ID3D11ShaderResourceView* srv = fine.field.srv.Get();
    context_->CSSetShaderResources(5, 1, &srv);
    ID3D11UnorderedAccessView* uav = median_.uav.Get();
    context_->CSSetUnorderedAccessViews(1, 1, &uav, nullptr);
    Dispatch(medianCs_.Get(), fine.field.width, fine.field.height);
    UnbindCompute();
}

// One guess per pixel: at 1/4 size from the block guesses, then refined at
// 1/2 size.
void FrameGenerator::Dense(int prevSlot, int curSlot) {
    const Level& fine = levels_[0];
    Constants c = {};
    Size(c.srcSize, fine.luma[0].width, fine.luma[0].height);
    Size(c.gridSize, fine.field.width, fine.field.height);
    SetConstants(c);
    ID3D11ShaderResourceView* srvs[4] = {fine.luma[prevSlot].srv.Get(), fine.luma[curSlot].srv.Get(),
                                         median_.srv.Get(), fine.field.srv.Get()};
    context_->CSSetShaderResources(2, 4, srvs);
    ID3D11UnorderedAccessView* uav = dense_.uav.Get();
    context_->CSSetUnorderedAccessViews(1, 1, &uav, nullptr);
    Dispatch(denseCs_.Get(), dense_.width, dense_.height);
    UnbindCompute();

    Size(c.srcSize, fine_.width, fine_.height);
    Size(c.gridSize, dense_.width, dense_.height);
    SetConstants(c);
    ID3D11ShaderResourceView* halves[2] = {halfLuma_[prevSlot].srv.Get(),
                                           halfLuma_[curSlot].srv.Get()};
    context_->CSSetShaderResources(2, 2, halves);
    ID3D11ShaderResourceView* in = dense_.srv.Get();
    context_->CSSetShaderResources(5, 1, &in);
    uav = fine_.uav.Get();
    context_->CSSetUnorderedAccessViews(1, 1, &uav, nullptr);
    Dispatch(refineCs_.Get(), fine_.width, fine_.height);
    UnbindCompute();
}

// Marks where the guess misses, grows and softens the marks, and measures
// how much of the picture they cover.
void FrameGenerator::Mark(ID3D11ShaderResourceView* curSrv) {
    Constants c = {};
    Size(c.srcSize, width_, height_);
    Size(c.dstSize, marks_[0].width, marks_[0].height);
    Size(c.gridSize, fine_.width, fine_.height);
    SetConstants(c);
    ID3D11ShaderResourceView* rgbs[3] = {prevRgb_.srv.Get(), curSrv, fine_.srv.Get()};
    context_->CSSetShaderResources(6, 3, rgbs);
    ID3D11UnorderedAccessView* uav = marks_[0].uav.Get();
    context_->CSSetUnorderedAccessViews(2, 1, &uav, nullptr);
    Dispatch(errorCs_.Get(), marks_[0].width, marks_[0].height);
    UnbindCompute();

    // The share marked, measured before the marks grow.
    ID3D11ShaderResourceView* in = marks_[0].srv.Get();
    context_->CSSetShaderResources(9, 1, &in);
    uav = confidence_.uav.Get();
    context_->CSSetUnorderedAccessViews(4, 1, &uav, nullptr);
    context_->CSSetShader(confidenceCs_.Get(), nullptr, 0);
    ID3D11Buffer* cb = constants_.Get();
    context_->CSSetConstantBuffers(0, 1, &cb);
    context_->Dispatch(1, 1, 1);
    UnbindCompute();

    // marks_[0] -> grow -> marks_[1] -> soften -> marks_[0]
    for (int pass = 0; pass < 2; ++pass) {
        in = marks_[pass].srv.Get();
        context_->CSSetShaderResources(9, 1, &in);
        uav = marks_[1 - pass].uav.Get();
        context_->CSSetUnorderedAccessViews(2, 1, &uav, nullptr);
        Dispatch(pass == 0 ? spreadMaxCs_.Get() : spreadBlurCs_.Get(), marks_[0].width,
                 marks_[0].height);
        UnbindCompute();
    }
}

// Draws the in-between frame from the previous frame and this one.
void FrameGenerator::Warp(ID3D11ShaderResourceView* curSrv) {
    Constants c = {};
    Size(c.srcSize, width_, height_);
    Size(c.dstSize, marks_[0].width, marks_[0].height);
    Size(c.gridSize, fine_.width, fine_.height);
    SetConstants(c);

    D3D11_VIEWPORT vp = {};
    vp.Width = static_cast<float>(width_);
    vp.Height = static_cast<float>(height_);
    vp.MaxDepth = 1.0f;
    ID3D11RenderTargetView* rtv = mid_.rtv.Get();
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
    ID3D11ShaderResourceView* srvs[6] = {prevRgb_.srv.Get(),    curSrv,
                                         fine_.srv.Get(),       marks_[0].srv.Get(),
                                         confidence_.srv.Get(), history_.srv.Get()};
    context_->PSSetShaderResources(6, 6, srvs);
    context_->Draw(3, 0);
    ID3D11ShaderResourceView* none[6] = {};
    context_->PSSetShaderResources(6, 6, none);
    context_->OMSetRenderTargets(0, nullptr, nullptr);
}

// Counts how long each pixel has stayed still, comparing the previous real
// frame with this one.
void FrameGenerator::UpdateHistory(ID3D11ShaderResourceView* curSrv) {
    Constants c = {};
    Size(c.srcSize, width_, height_);
    SetConstants(c);
    ID3D11ShaderResourceView* rgbs[2] = {prevRgb_.srv.Get(), curSrv};
    context_->CSSetShaderResources(6, 2, rgbs);
    ID3D11UnorderedAccessView* uav = history_.uav.Get();
    context_->CSSetUnorderedAccessViews(3, 1, &uav, nullptr);
    Dispatch(historyCs_.Get(), width_, height_);
    UnbindCompute();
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
        Dense(prevSlot_, curSlot);
        Mark(rgbSrv);
        Warp(rgbSrv);
    }
    if (timer) {
        context_->End(timer->end.Get());
        context_->End(timer->disjoint.Get());
        timer->inFlight = true;
        nextTimer_ = (nextTimer_ + 1) % kTimers;
    }
    // After the drawing, which reads the history as it was.
    if (hasPrevious_) UpdateHistory(rgbSrv);
    // This frame becomes the previous one for next time. The copy runs
    // after the work above, in order, on the GPU.
    context_->CopyResource(prevRgb_.tex.Get(), rgb);
    prevSlot_ = curSlot;
    hasPrevious_ = true;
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
