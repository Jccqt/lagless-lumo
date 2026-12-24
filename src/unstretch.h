// Unstretch: undoes the two stretches of games like Final Fantasy Resonance,
// which draw at a changing size, enlarge that to a size in between, then to
// full size (see shaders/unstretch.hlsl). StretchWatcher measures the sizes
// on its own thread; Unstretcher applies them on the graphics card. The
// picture never waits for a measurement.
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

#include "native_grid.h"
#include "video_capture.h"

namespace lumo {

// The sizes and everything worked out from them.
struct UnstretchPlan {
    StretchSizes sizes;
    ResizeTable recoverAcross, recoverDown, enlargeAcross, enlargeDown;
};
std::shared_ptr<const UnstretchPlan> MakeUnstretchPlan(const StretchSizes& sizes, int width, int height);

// Called from the render thread, except where noted.
class StretchWatcher {
public:
    ~StretchWatcher() { Stop(); }

    // Offers a frame. Hands it to the measuring thread when that is done with
    // the last one and the next is due; otherwise does nothing. That thread
    // copies the few lines it needs, so nothing is copied here.
    void Offer(IMFSample* sample, const FrameFormat& format);
    // The newest plan, or null while no two stretches are known.
    std::shared_ptr<const UnstretchPlan> Plan();

    // What happened since the last call, for the log.
    struct Figures {
        int checks = 0;   // frames compared with the sizes in use
        int right = 0;    // how many of them those sizes fitted
        int changes = 0;  // times a new drawn size was found
        int least = 0, most = 0;  // drawn heights, or 0
    };
    Figures TakeFigures();
    // Forgets everything, for a new video format or when turned off.
    void Reset();
    void Stop();

private:
    void Work();

    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::atomic<bool> cancel_{false};  // a running measurement returns early
    bool stop_ = false;                // the rest is guarded by mutex_
    bool busy_ = false;
    bool restart_ = false;
    Microsoft::WRL::ComPtr<IMFSample> sample_;  // held only until its lines are copied
    FrameFormat format_;
    std::shared_ptr<const UnstretchPlan> plan_;
    Figures figures_;
    std::atomic<long long> nextOffer_{0};  // milliseconds
};

class Unstretcher {
public:
    void Init(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11VertexShader* fullscreenVs,
              ID3D11SamplerState* linearSampler);
    void Shutdown();

    // Draws source (RGB, width x height) sharpened into target, a render
    // target of the same size. Returns false if it could not (the picture is
    // then left alone).
    bool Run(ID3D11ShaderResourceView* source, UINT width, UINT height,
             const std::shared_ptr<const UnstretchPlan>& plan, ID3D11RenderTargetView* target);

    // GPU time of a recent run in milliseconds, or negative while unknown.
    double RecentGpuMs();

    bool Failed() const { return failed_; }

private:
    struct Constants {
        unsigned int easu[16];
        int size[2];
        int drawn[2];
        float sharpness;
        float leftoverLow;
        float leftoverHigh;
        float grain;
        float smoothLow;
        float smoothHigh;
        float pad[2];
    };
    struct Surface {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    };
    struct Table {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    };
    enum Pass { kRecoverAcross, kRecoverDown, kLeftover, kEnlarge, kCompose, kPassCount };

    bool CreateShaders();
    bool EnsureTargets(UINT width, UINT height);
    void FillTable(Table& table, const ResizeTable& data);

    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    ID3D11VertexShader* fullscreenVs_ = nullptr;
    ID3D11SamplerState* linearSampler_ = nullptr;
    bool shadersReady_ = false;
    bool failed_ = false;

    Microsoft::WRL::ComPtr<ID3D11PixelShader> passes_[kPassCount];
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Surface across_, drawn_, leftover_, enlarged_;
    Table recoverAcross_, recoverDown_, enlargeAcross_, enlargeDown_;
    UINT width_ = 0, height_ = 0;
    std::shared_ptr<const UnstretchPlan> loaded_;  // the plan the tables hold

    static constexpr int kTimers = 4;
    struct Timer {
        Microsoft::WRL::ComPtr<ID3D11Query> disjoint, start, end;
        bool inFlight = false;
    };
    Timer timers_[kTimers];
    int nextTimer_ = 0;
    double recentGpuMs_ = -1.0;
};

}  // namespace lumo
