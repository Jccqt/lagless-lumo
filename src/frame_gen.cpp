#include "frame_gen.h"

#include <algorithm>
#include <cstdint>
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
constexpr float kFitLevels = 32.0f;  // a guess that fits this many levels worse has 1/e the weight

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
        &lumaQuarterCs_, &halveCs_,     &halfLumaCs_,   &searchCs_,  &propagateCs_,
        &medianCs_,      &costCs_,      &markCs_,       &spreadMaxCs_, &spreadBlurCs_,
        &confidenceCs_,  &historyCs_,   &patchStartCs_, &patchSpreadCs_, &patchRefineCs_,
        &densifyCs_,     &checkCs_,     &trustCs_,      &motionCs_};
    for (ComPtr<ID3D11ComputeShader>* cs : shaders) cs->Reset();
    composePs_.Reset();
    constants_.Reset();
    motionConstants_.Reset();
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
        {"CostCS", &costCs_},               {"MarkCS", &markCs_},
        {"SpreadMaxCS", &spreadMaxCs_},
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
    const Entry motionEntries[] = {
        {"PatchStartCS", &patchStartCs_}, {"PatchSpreadCS", &patchSpreadCs_},
        {"PatchRefineCS", &patchRefineCs_}, {"DensifyCS", &densifyCs_},
        {"CheckCS", &checkCs_},           {"TrustCS", &trustCs_},
        {"MotionCS", &motionCs_},
    };
    for (const Entry& e : motionEntries) {
        ComPtr<ID3DBlob> code = CompileEmbedded("motion.hlsl", e.name, "cs_5_0");
        ok = ok && code &&
             SUCCEEDED(device_->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(),
                                                    nullptr, e.cs->ReleaseAndGetAddressOf()));
    }
    ComPtr<ID3DBlob> warp = CompileEmbedded("frame_gen.hlsl", "ComposePS", "ps_5_0");
    D3D11_BUFFER_DESC cb = {};
    cb.ByteWidth = (sizeof(Constants) + 15) & ~15u;
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ok = ok && warp &&
         SUCCEEDED(device_->CreatePixelShader(warp->GetBufferPointer(), warp->GetBufferSize(),
                                              nullptr, &composePs_)) &&
         SUCCEEDED(device_->CreateBuffer(&cb, nullptr, &constants_));
    cb.ByteWidth = (sizeof(MotionConstants) + 15) & ~15u;
    ok = ok && SUCCEEDED(device_->CreateBuffer(&cb, nullptr, &motionConstants_));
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
    for (Surface* s : {&halfLuma_[0], &halfLuma_[1], &median_, &costs_[0], &costs_[1], &costs_[2], &marks_[0],
                       &marks_[1], &confidence_, &history_, &prevRgb_, &mid_, &check_, &trust_,
                       &checked_}) {
        *s = Surface{};
    }
    for (auto& level : deepLuma_) for (Surface& s : level) s = Surface{};
    for (auto& level : patches_) for (Surface& s : level) s = Surface{};
    for (auto& dir : motion_) for (Surface& s : dir) s = Surface{};
    motionLevels_ = 0;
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
         MakeSurface(hw, hh, vec, kReadWrite, costs_[0]) &&
         MakeSurface(hw, hh, vec, kReadWrite, costs_[1]) &&
         MakeSurface(hw, hh, vec, kReadWrite, costs_[2]) &&
         MakeSurface(fine.luma[0].width, fine.luma[0].height, one, kReadWrite, marks_[0]) &&
         MakeSurface(fine.luma[0].width, fine.luma[0].height, one, kReadWrite, marks_[1]) &&
         MakeSurface(1, 1, DXGI_FORMAT_R32_FLOAT, kReadWrite, confidence_) &&
         MakeSurface(width, height, DXGI_FORMAT_R32_FLOAT, kReadWrite, history_) &&
         MakeSurface(width, height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE,
                     prevRgb_) &&
         MakeSurface(width, height, DXGI_FORMAT_R8G8B8A8_UNORM,
                     D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, mid_);

    // Precise motion: 1/4 to 1/16 size share the block search's brightness
    // copies; 1/32 and 1/64 are its own. It goes as coarse as a size whose
    // shorter side still holds two patches.
    const DXGI_FORMAT patchFormat = DXGI_FORMAT_R32G32B32A32_FLOAT;
    const DXGI_FORMAT motionFormat = DXGI_FORMAT_R32G32_FLOAT;
    w = levels_[kLevels - 1].luma[0].width;
    h = levels_[kLevels - 1].luma[0].height;
    for (int i = 0; i < 2 && ok; ++i) {
        w = DivUp(w, 2);
        h = DivUp(h, 2);
        ok = MakeSurface(w, h, one, kReadWrite, deepLuma_[i][0]) &&
             MakeSurface(w, h, one, kReadWrite, deepLuma_[i][1]);
    }
    motionLevels_ = 0;
    for (int l = 0; l < kMotionLevels && ok; ++l) {
        const Surface& luma = MotionLuma(l, 0);
        if (std::min(luma.width, luma.height) < 16) break;
        const UINT px = DivUp(luma.width - 8, 4) + 1, py = DivUp(luma.height - 8, 4) + 1;
        ok = MakeSurface(px, py, patchFormat, kReadWrite, patches_[l][0]) &&
             MakeSurface(px, py, patchFormat, kReadWrite, patches_[l][1]) &&
             MakeSurface(px, py, patchFormat, kReadWrite, patches_[l][2]) &&
             MakeSurface(luma.width, luma.height, motionFormat, kReadWrite, motion_[0][l]) &&
             MakeSurface(luma.width, luma.height, motionFormat, kReadWrite, motion_[1][l]);
        if (ok) motionLevels_ = l + 1;
    }
    const UINT qw = fine.luma[0].width, qh = fine.luma[0].height;
    ok = ok && motionLevels_ > 0 && MakeSurface(qw, qh, patchFormat, kReadWrite, check_) &&
         MakeSurface(qw, qh, DXGI_FORMAT_R32_FLOAT, kReadWrite, trust_) &&
         MakeSurface(qw, qh, patchFormat, kReadWrite, checked_);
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
    ID3D11ShaderResourceView* noSrv[15] = {};
    ID3D11UnorderedAccessView* noUav[8] = {};
    context_->CSSetShaderResources(0, 15, noSrv);
    context_->CSSetUnorderedAccessViews(0, 8, noUav, nullptr);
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

    // 1/32 and 1/64 size, for precise motion (kept up to date even while it
    // is off, so turning it on needs no warm-up).
    for (int i = 0; i < 2; ++i) {
        const Surface& src = i == 0 ? levels_[kLevels - 1].luma[slot] : deepLuma_[0][slot];
        const Surface& dst = deepLuma_[i][slot];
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

// Scores, at half size, how well each of the 9 nearby block guesses fits
// around every pixel.
void FrameGenerator::Score(int prevSlot, int curSlot) {
    Constants c = {};
    Size(c.srcSize, costs_[0].width, costs_[0].height);
    Size(c.gridSize, median_.width, median_.height);
    SetConstants(c);
    ID3D11ShaderResourceView* lumas[2] = {halfLuma_[prevSlot].srv.Get(),
                                          halfLuma_[curSlot].srv.Get()};
    context_->CSSetShaderResources(2, 2, lumas);
    ID3D11ShaderResourceView* field = median_.srv.Get();
    context_->CSSetShaderResources(8, 1, &field);
    ID3D11UnorderedAccessView* uavs[3] = {costs_[0].uav.Get(), costs_[1].uav.Get(),
                                          costs_[2].uav.Get()};
    context_->CSSetUnorderedAccessViews(5, 3, uavs, nullptr);
    Dispatch(costCs_.Get(), costs_[0].width, costs_[0].height);
    UnbindCompute();
}

// Marks where no guess fits, measures how much of the picture that is,
// then grows and softens the marks.
void FrameGenerator::Mark() {
    Constants c = {};
    Size(c.srcSize, costs_[0].width, costs_[0].height);
    Size(c.dstSize, marks_[0].width, marks_[0].height);
    SetConstants(c);
    ID3D11ShaderResourceView* best = costs_[2].srv.Get();
    context_->CSSetShaderResources(14, 1, &best);
    ID3D11UnorderedAccessView* uav = marks_[0].uav.Get();
    context_->CSSetUnorderedAccessViews(2, 1, &uav, nullptr);
    Dispatch(markCs_.Get(), marks_[0].width, marks_[0].height);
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

const FrameGenerator::Surface& FrameGenerator::MotionLuma(int level, int slot) const {
    return level < kLevels ? levels_[level].luma[slot] : deepLuma_[level - kLevels][slot];
}

void FrameGenerator::SetMotionConstants(const MotionConstants& c) {
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (SUCCEEDED(context_->Map(motionConstants_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, &c, sizeof(c));
        context_->Unmap(motionConstants_.Get(), 0);
    }
}

void FrameGenerator::DispatchMotion(ID3D11ComputeShader* shader, UINT width, UINT height) {
    context_->CSSetShader(shader, nullptr, 0);
    ID3D11Buffer* cb = motionConstants_.Get();
    context_->CSSetConstantBuffers(0, 1, &cb);
    context_->CSSetSamplers(0, 1, &linearSampler_);
    context_->Dispatch(DivUp(width, 8), DivUp(height, 8), 1);
}

// Precise motion (see shaders/motion.hlsl): per-pixel motion both ways,
// coarsest size first, then the checks and the trust at 1/4 size.
void FrameGenerator::Motion(int prevSlot, int curSlot) {
    for (int dir = 0; dir < 2; ++dir) {
        const int fromSlot = dir == 0 ? prevSlot : curSlot;
        const int toSlot = dir == 0 ? curSlot : prevSlot;
        for (int l = motionLevels_ - 1; l >= 0; --l) {
            const Surface& from = MotionLuma(l, fromSlot);
            const Surface& to = MotionLuma(l, toSlot);
            const bool coarsest = l == motionLevels_ - 1;
            Surface* const p = patches_[l];
            MotionConstants c = {};
            Size(c.levelSize, from.width, from.height);
            Size(c.patchCount, p[0].width, p[0].height);
            if (!coarsest) Size(c.coarseSize, motion_[dir][l + 1].width, motion_[dir][l + 1].height);
            c.coarsest = coarsest ? 1 : 0;
            SetMotionConstants(c);
            ID3D11ShaderResourceView* lumas[2] = {from.srv.Get(), to.srv.Get()};

            context_->CSSetShaderResources(0, 2, lumas);
            ID3D11ShaderResourceView* coarse = coarsest ? nullptr : motion_[dir][l + 1].srv.Get();
            context_->CSSetShaderResources(4, 1, &coarse);
            ID3D11UnorderedAccessView* starts[2] = {p[0].uav.Get(), p[2].uav.Get()};
            context_->CSSetUnorderedAccessViews(0, 2, starts, nullptr);
            DispatchMotion(patchStartCs_.Get(), p[0].width, p[0].height);
            UnbindCompute();

            // Two rounds of: two neighbour passes, then Gauss-Newton steps.
            int in = 0;
            for (int round = 0; round < 2; ++round) {
                for (int pass = 0; pass < 3; ++pass) {
                    const bool refine = pass == 2;
                    c.finalStep = refine && round == 1 ? 1 : 0;
                    SetMotionConstants(c);
                    context_->CSSetShaderResources(0, 2, lumas);
                    ID3D11ShaderResourceView* srvs[2] = {p[in].srv.Get(), p[2].srv.Get()};
                    context_->CSSetShaderResources(2, 2, srvs);
                    ID3D11UnorderedAccessView* out = p[1 - in].uav.Get();
                    context_->CSSetUnorderedAccessViews(0, 1, &out, nullptr);
                    DispatchMotion(refine ? patchRefineCs_.Get() : patchSpreadCs_.Get(), p[0].width,
                                   p[0].height);
                    UnbindCompute();
                    in = 1 - in;
                }
            }

            context_->CSSetShaderResources(0, 2, lumas);
            ID3D11ShaderResourceView* result = p[in].srv.Get();
            context_->CSSetShaderResources(2, 1, &result);
            ID3D11UnorderedAccessView* out = motion_[dir][l].uav.Get();
            context_->CSSetUnorderedAccessViews(2, 1, &out, nullptr);
            DispatchMotion(densifyCs_.Get(), from.width, from.height);
            UnbindCompute();
        }
    }

    const Surface& older = MotionLuma(0, prevSlot);
    const Surface& newer = MotionLuma(0, curSlot);
    MotionConstants c = {};
    Size(c.levelSize, older.width, older.height);
    SetMotionConstants(c);
    ID3D11ShaderResourceView* lumas[2] = {older.srv.Get(), newer.srv.Get()};
    context_->CSSetShaderResources(0, 2, lumas);
    ID3D11ShaderResourceView* both[2] = {motion_[0][0].srv.Get(), motion_[1][0].srv.Get()};
    context_->CSSetShaderResources(5, 2, both);
    ID3D11UnorderedAccessView* uav = check_.uav.Get();
    context_->CSSetUnorderedAccessViews(3, 1, &uav, nullptr);
    DispatchMotion(checkCs_.Get(), older.width, older.height);
    UnbindCompute();

    ID3D11ShaderResourceView* check = check_.srv.Get();
    context_->CSSetShaderResources(7, 1, &check);
    uav = trust_.uav.Get();
    context_->CSSetUnorderedAccessViews(4, 1, &uav, nullptr);
    DispatchMotion(trustCs_.Get(), older.width, older.height);
    UnbindCompute();

    ID3D11ShaderResourceView* srvs[2] = {check_.srv.Get(), trust_.srv.Get()};
    context_->CSSetShaderResources(7, 2, srvs);
    uav = checked_.uav.Get();
    context_->CSSetUnorderedAccessViews(5, 1, &uav, nullptr);
    DispatchMotion(motionCs_.Get(), older.width, older.height);
    UnbindCompute();
}

// Draws the in-between frame from the previous frame and this one.
void FrameGenerator::Compose(ID3D11ShaderResourceView* curSrv) {
    Constants c = {};
    Size(c.srcSize, width_, height_);
    Size(c.dstSize, marks_[0].width, marks_[0].height);
    Size(c.gridSize, median_.width, median_.height);
    c.tau = kFitLevels;
    c.style = fluid_ ? 1 : 0;
    c.precise = precise_ ? 1 : 0;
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
    context_->PSSetShader(composePs_.Get(), nullptr, 0);
    ID3D11Buffer* cb = constants_.Get();
    context_->PSSetConstantBuffers(0, 1, &cb);
    context_->PSSetSamplers(0, 1, &linearSampler_);
    // t6 prevRgb, t7 curRgb, t8 field, t9 marks, t10 confidence, t11 history,
    // t12..t14 the fit scores, t15 the checked motion.
    ID3D11ShaderResourceView* srvs[10] = {prevRgb_.srv.Get(),   curSrv,
                                          median_.srv.Get(),    marks_[0].srv.Get(),
                                          confidence_.srv.Get(), history_.srv.Get(),
                                          costs_[0].srv.Get(),  costs_[1].srv.Get(),
                                          costs_[2].srv.Get(),  checked_.srv.Get()};
    context_->PSSetShaderResources(6, 10, srvs);
    context_->Draw(3, 0);
    ID3D11ShaderResourceView* none[10] = {};
    context_->PSSetShaderResources(6, 10, none);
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
        Score(prevSlot_, curSlot);
        Mark();
        if (precise_) Motion(prevSlot_, curSlot);
        Compose(rgbSrv);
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

bool FrameGenerator::ReadCheckedMotion(std::vector<float>& rgba, UINT& width, UINT& height) {
    if (!checked_.tex) return false;
    D3D11_TEXTURE2D_DESC d = {};
    checked_.tex->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device_->CreateTexture2D(&d, nullptr, &staging))) return false;
    context_->CopyResource(staging.Get(), checked_.tex.Get());
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
    width = d.Width;
    height = d.Height;
    rgba.resize(static_cast<size_t>(width) * height * 4);
    for (UINT y = 0; y < height; ++y) {
        std::memcpy(&rgba[static_cast<size_t>(y) * width * 4],
                    static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
                    static_cast<size_t>(width) * 4 * sizeof(float));
    }
    context_->Unmap(staging.Get(), 0);
    return true;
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
