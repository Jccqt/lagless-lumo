#include "unstretch.h"

#include <algorithm>
#include <cstring>
#include <exception>
#include <utility>
#include <vector>

#include "frame_copy.h"
#include "log.h"
#include "shader_compile.h"
#include "upscaler.h"

namespace lumo {
namespace {

using Microsoft::WRL::ComPtr;

// How long to wait after a measurement. Looking for the first find is much
// more work than following it. A search that finds nothing doubles the wait
// for the next one, so other games don't keep the processor busy.
constexpr long long kFollowMs = 100;
constexpr long long kMovingMs = 15;   // right after a change
constexpr long long kRecentMs = 50;   // while the last change was this recent:
constexpr long long kRecentFor = 2000;
constexpr long long kSearchMs = 1000;
constexpr long long kLongestSearchMs = 12000;

long long NowMs() { return static_cast<long long>(GetTickCount64()); }

// Chosen on simulated stretches of real screenshots, see the roadmap.
constexpr float kSharpness = 0.574f;  // 0.8 stops below full strength
constexpr float kLeftoverLow = 3.0f / 255.0f;
constexpr float kLeftoverHigh = 8.0f / 255.0f;
constexpr float kGrain = 0.5f / 255.0f;
// Smooth areas show grain most and gain least: where neighbours differ by
// less than the first, nothing changes. From the second on, all of it does.
constexpr float kSmoothLow = 4.0f / 255.0f;
constexpr float kSmoothHigh = 12.0f / 255.0f;

}  // namespace

std::shared_ptr<const UnstretchPlan> MakeUnstretchPlan(const StretchSizes& s, int width, int height) {
    auto plan = std::make_shared<UnstretchPlan>();
    plan->sizes = s;
    plan->recoverAcross = RecoverTable(s.width, s.midWidth, width);
    plan->recoverDown = RecoverTable(s.height, s.midHeight, height);
    plan->enlargeAcross = EnlargeTable(s.width, s.midWidth, width);
    plan->enlargeDown = EnlargeTable(s.height, s.midHeight, height);
    return plan;
}

void StretchWatcher::Offer(IMFSample* sample, const FrameFormat& format) {
    if (!sample || NowMs() < nextOffer_) return;
    std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock() || busy_ || stop_) return;
    if (!thread_.joinable()) {
        try {
            thread_ = std::thread([this] { Work(); });
        } catch (const std::exception&) {
            Log(L"Unstretch could not start measuring; it stays off.");
            nextOffer_ = NowMs() + 60000;
            return;
        }
    }
    sample_ = sample;
    format_ = format;
    busy_ = true;
    cancel_ = false;
    lock.unlock();
    wake_.notify_one();
}

std::shared_ptr<const UnstretchPlan> StretchWatcher::Plan() {
    std::lock_guard<std::mutex> lock(mutex_);
    return plan_;
}

StretchWatcher::Figures StretchWatcher::TakeFigures() {
    std::lock_guard<std::mutex> lock(mutex_);
    const Figures figures = figures_;
    figures_ = {};
    return figures;
}

void StretchWatcher::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    cancel_ = true;
    restart_ = true;
    plan_.reset();
    nextOffer_ = 0;
}

void StretchWatcher::Stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
        cancel_ = true;
    }
    wake_.notify_one();
    if (thread_.joinable()) {
        // A search in progress must not keep the app from closing.
        SetThreadPriority(thread_.native_handle(), THREAD_PRIORITY_NORMAL);
        thread_.join();
    }
    sample_.Reset();
    stop_ = busy_ = restart_ = false;
    plan_.reset();
    nextOffer_ = 0;
}

void StretchWatcher::Work() {
    LiveStretchFinder finder(&cancel_);
    StretchLines lines;
    long long searchMs = kSearchMs, nextSearch = 0, lastChange = 0;
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return stop_ || busy_; });
        if (stop_) return;
        if (restart_) {
            finder.Reset();
            searchMs = kSearchMs;
            nextSearch = 0;
            restart_ = false;
        }
        ComPtr<IMFSample> sample = std::move(sample_);
        const FrameFormat format = format_;
        lock.unlock();
        const bool copied = CopyStretchLines(sample.Get(), format, lines);
        sample.Reset();  // back to the card's pool right away

        // The app runs above other programs. A long search must not, so it
        // only gets time nothing else wants.
        const StretchSizes before = finder.Current();
        SetThreadPriority(GetCurrentThread(),
                          before.Known() ? THREAD_PRIORITY_LOWEST : THREAD_PRIORITY_IDLE);
        const bool everything = NowMs() >= nextSearch;
        const StretchSizes now = copied ? finder.Update(lines, everything) : before;
        std::shared_ptr<const UnstretchPlan> plan;
        if (now.Known() && now != before) plan = MakeUnstretchPlan(now, lines.width, lines.height);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
        const bool found = plan != nullptr;
        bool lost = false;
        lock.lock();
        busy_ = false;
        if (restart_ || stop_) continue;  // that was for an earlier picture
        if (!finder.FoundNothing()) {
            // Changes come in bursts, while the player moves.
            const bool changed = found && before.Known();
            if (changed) lastChange = NowMs();
            nextOffer_ = NowMs() + (changed ? kMovingMs
                                    : NowMs() - lastChange < kRecentFor ? kRecentMs : kFollowMs);
            searchMs = kSearchMs;
            nextSearch = 0;
        } else {
            if (everything) {
                nextSearch = NowMs() + searchMs;
                searchMs = std::min(searchMs * 2, kLongestSearchMs);
            }
            // A game seen before gets a quick look every time, so it is
            // sharp again soon after a long menu.
            nextOffer_ = finder.HasHint() ? NowMs() + kSearchMs : nextSearch;
        }
        if (before.Known()) {
            ++figures_.checks;
            if (now == before && finder.Fits()) ++figures_.right;
            if (found) ++figures_.changes;
        }
        if (now.Known()) {
            figures_.least = figures_.least ? std::min(figures_.least, now.height) : now.height;
            figures_.most = std::max(figures_.most, now.height);
        }
        if (found) {
            plan_ = std::move(plan);
        } else if (!now.Known() && plan_) {
            plan_.reset();
            lost = true;
        }
        // A game can change its size several times a second. Those go in the
        // figures; only a first find and a loss get a line of their own.
        if (!lost && (!found || before.Known())) continue;
        // The render thread takes the lock too, and writing a file can be slow.
        const int width = lines.width, height = lines.height;
        lock.unlock();
        if (found) {
            Log(L"Unstretch: the game draws at %dx%d, stretched to %dx%d, then to %dx%d.", now.width,
                now.height, now.midWidth, now.midHeight, width, height);
        } else {
            Log(L"Unstretch: the two stretches can't be found any more; the picture is left alone.");
        }
        lock.lock();
    }
}

void Unstretcher::Init(ID3D11Device* device, ID3D11DeviceContext* context,
                       ID3D11VertexShader* fullscreenVs, ID3D11SamplerState* linearSampler) {
    device_ = device;
    context_ = context;
    fullscreenVs_ = fullscreenVs;
    linearSampler_ = linearSampler;
    failed_ = device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0;
    if (failed_) Log(L"Unstretch needs a Direct3D 11 graphics card; it stays off.");
}

void Unstretcher::Shutdown() {
    for (auto& pass : passes_) pass.Reset();
    constants_.Reset();
    across_ = drawn_ = leftover_ = enlarged_ = Surface{};
    recoverAcross_ = recoverDown_ = enlargeAcross_ = enlargeDown_ = Table{};
    for (Timer& t : timers_) t = Timer{};
    loaded_.reset();
    shadersReady_ = false;
    width_ = height_ = 0;
    device_ = nullptr;
    context_ = nullptr;
}

bool Unstretcher::CreateShaders() {
    if (shadersReady_) return true;
    if (failed_ || !device_) return false;
    const char* entries[kPassCount] = {"RecoverAcrossPS", "RecoverDownPS", "LeftoverPS", "EnlargePS",
                                       "ComposePS"};
    bool ok = true;
    for (int i = 0; i < kPassCount && ok; ++i) {
        ComPtr<ID3DBlob> code = CompileEmbedded("unstretch.hlsl", entries[i], "ps_5_0");
        ok = code && SUCCEEDED(device_->CreatePixelShader(code->GetBufferPointer(),
                                                          code->GetBufferSize(), nullptr, &passes_[i]));
    }
    D3D11_BUFFER_DESC cb = {};
    cb.ByteWidth = sizeof(Constants);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    static_assert(sizeof(Constants) % 16 == 0, "constant buffers come in steps of 16 bytes");
    if (!ok || FAILED(device_->CreateBuffer(&cb, nullptr, &constants_))) {
        Log(L"Unstretch could not set up its shaders; it stays off.");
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

// Everything is made once for the video's size, so a new drawn size only has
// to refill the tables.
bool Unstretcher::EnsureTargets(UINT width, UINT height) {
    if (width == width_ && height == height_ && enlarged_.tex) return true;
    width_ = height_ = 0;
    loaded_.reset();
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = width;
    d.Height = height;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R16_FLOAT;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    bool ok = true;
    for (Surface* s : {&across_, &drawn_, &leftover_, &enlarged_}) {
        *s = Surface{};
        ok = ok && SUCCEEDED(device_->CreateTexture2D(&d, nullptr, &s->tex)) &&
             SUCCEEDED(device_->CreateRenderTargetView(s->tex.Get(), nullptr, &s->rtv)) &&
             SUCCEEDED(device_->CreateShaderResourceView(s->tex.Get(), nullptr, &s->srv));
    }
    d.Format = DXGI_FORMAT_R32_FLOAT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const std::pair<Table*, UINT> tables[] = {{&recoverAcross_, width}, {&enlargeAcross_, width},
                                              {&recoverDown_, height}, {&enlargeDown_, height}};
    for (const auto& [table, length] : tables) {
        *table = Table{};
        d.Width = length;
        d.Height = 1 + kRecoverTaps;
        ok = ok && SUCCEEDED(device_->CreateTexture2D(&d, nullptr, &table->tex)) &&
             SUCCEEDED(device_->CreateShaderResourceView(table->tex.Get(), nullptr, &table->srv));
    }
    if (!ok) {
        Log(L"Unstretch could not make its textures for %ux%u; it stays off.", width, height);
        failed_ = true;
        return false;
    }
    width_ = width;
    height_ = height;
    return true;
}

void Unstretcher::FillTable(Table& table, const ResizeTable& data) {
    const size_t out = static_cast<size_t>(data.out), taps = static_cast<size_t>(data.taps);
    std::vector<float> rows(out * (1 + taps));
    for (size_t i = 0; i < out; ++i) {
        rows[i] = static_cast<float>(data.first[i]);
        for (size_t k = 0; k < taps; ++k) rows[(1 + k) * out + i] = data.weights[i * taps + k];
    }
    const D3D11_BOX box = {0, 0, 0, static_cast<UINT>(out), static_cast<UINT>(1 + taps), 1};
    context_->UpdateSubresource(table.tex.Get(), 0, &box, rows.data(),
                                static_cast<UINT>(out * sizeof(float)), 0);
}

bool Unstretcher::Run(ID3D11ShaderResourceView* source, UINT width, UINT height,
                      const std::shared_ptr<const UnstretchPlan>& plan, ID3D11RenderTargetView* target) {
    if (!source || !target || !plan || plan->enlargeAcross.out != static_cast<int>(width) ||
        plan->enlargeDown.out != static_cast<int>(height) || !CreateShaders() ||
        !EnsureTargets(width, height)) {
        return false;
    }
    if (loaded_ != plan) {
        FillTable(recoverAcross_, plan->recoverAcross);
        FillTable(recoverDown_, plan->recoverDown);
        FillTable(enlargeAcross_, plan->enlargeAcross);
        FillTable(enlargeDown_, plan->enlargeDown);
        loaded_ = plan;
    }

    const float drawnWidth = static_cast<float>(plan->sizes.width);
    const float drawnHeight = static_cast<float>(plan->sizes.height);
    const float fullWidth = static_cast<float>(width), fullHeight = static_cast<float>(height);
    Constants c = {};
    // The drawn picture fills only a corner of its texture: con0 is about the
    // picture (its first four values), the rest about the texture.
    unsigned int corner[16];
    FsrEasuConstants(corner, drawnWidth, drawnHeight, fullWidth, fullHeight);
    FsrEasuConstants(c.easu, fullWidth, fullHeight, fullWidth, fullHeight);
    std::copy(corner, corner + 4, c.easu);
    c.size[0] = static_cast<int>(width);
    c.size[1] = static_cast<int>(height);
    c.drawn[0] = plan->sizes.width;
    c.drawn[1] = plan->sizes.height;
    c.sharpness = kSharpness;
    c.leftoverLow = kLeftoverLow;
    c.leftoverHigh = kLeftoverHigh;
    c.grain = kGrain;
    c.smoothLow = kSmoothLow;
    c.smoothHigh = kSmoothHigh;
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context_->Map(constants_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, &c, sizeof(c));
    context_->Unmap(constants_.Get(), 0);

    Timer* timer = nullptr;
    if (Timer& t = timers_[nextTimer_]; !t.inFlight && t.disjoint && t.start && t.end) {
        timer = &t;
        context_->Begin(t.disjoint.Get());
        context_->End(t.start.Get());
    }

    context_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context_->RSSetState(nullptr);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetInputLayout(nullptr);
    context_->VSSetShader(fullscreenVs_, nullptr, 0);
    ID3D11Buffer* cb = constants_.Get();
    context_->PSSetConstantBuffers(0, 1, &cb);
    context_->PSSetSamplers(0, 1, &linearSampler_);

    ID3D11ShaderResourceView* none[5] = {};
    auto draw = [&](Pass pass, ID3D11RenderTargetView* to, float w, float h, ID3D11ShaderResourceView* input,
                    ID3D11ShaderResourceView* leftover, const Table& across, const Table& down) {
        D3D11_VIEWPORT vp = {};
        vp.Width = std::min(w, fullWidth);
        vp.Height = std::min(h, fullHeight);
        vp.MaxDepth = 1.0f;
        context_->RSSetViewports(1, &vp);
        context_->OMSetRenderTargets(1, &to, nullptr);
        ID3D11ShaderResourceView* srvs[5] = {source, input, leftover, across.srv.Get(), down.srv.Get()};
        context_->PSSetShaderResources(0, 5, srvs);
        context_->PSSetShader(passes_[pass].Get(), nullptr, 0);
        context_->Draw(3, 0);
        context_->PSSetShaderResources(0, 5, none);
        context_->OMSetRenderTargets(0, nullptr, nullptr);
    };
    // Two pixels past the edge, for the enlarging filter.
    const float w = drawnWidth + 2.0f, h = drawnHeight + 2.0f;
    draw(kRecoverAcross, across_.rtv.Get(), w, fullHeight, nullptr, nullptr, recoverAcross_, recoverDown_);
    draw(kRecoverDown, drawn_.rtv.Get(), w, h, across_.srv.Get(), nullptr, recoverAcross_, recoverDown_);
    draw(kLeftover, leftover_.rtv.Get(), fullWidth, fullHeight, drawn_.srv.Get(), nullptr, enlargeAcross_,
         enlargeDown_);
    draw(kEnlarge, enlarged_.rtv.Get(), fullWidth, fullHeight, drawn_.srv.Get(), nullptr, enlargeAcross_,
         enlargeDown_);
    draw(kCompose, target, fullWidth, fullHeight, enlarged_.srv.Get(), leftover_.srv.Get(), enlargeAcross_,
         enlargeDown_);

    if (timer) {
        context_->End(timer->end.Get());
        context_->End(timer->disjoint.Get());
        timer->inFlight = true;
        nextTimer_ = (nextTimer_ + 1) % kTimers;
    }
    return true;
}

double Unstretcher::RecentGpuMs() {
    for (Timer& t : timers_) {
        if (!t.inFlight) continue;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint = {};
        UINT64 start = 0, end = 0;
        const UINT flag = D3D11_ASYNC_GETDATA_DONOTFLUSH;
        if (context_->GetData(t.disjoint.Get(), &disjoint, sizeof(disjoint), flag) != S_OK ||
            context_->GetData(t.start.Get(), &start, sizeof(start), flag) != S_OK ||
            context_->GetData(t.end.Get(), &end, sizeof(end), flag) != S_OK) {
            continue;
        }
        t.inFlight = false;
        if (!disjoint.Disjoint && disjoint.Frequency > 0 && end >= start) {
            recentGpuMs_ = static_cast<double>(end - start) * 1000.0 / static_cast<double>(disjoint.Frequency);
        }
    }
    return recentGpuMs_;
}

}  // namespace lumo
