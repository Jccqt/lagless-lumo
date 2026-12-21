// Restore: a small neural network, made for Switch captures, that undoes the
// blur of the console stretching a 720p game to 1080p (see
// shaders/restore.hlsl and tools/restore). It runs at the video's own size,
// before Smooth mode and before the picture is scaled to the window. Owned
// and called by the renderer, on the render thread only.
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include "frame_gen_logic.h"

namespace lumo {

class Restorer {
public:
    void Init(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11VertexShader* fullscreenVs);
    void Shutdown();

    // Restores source (RGB, width x height) into target, a render target of
    // the same size. stretch says where the console's 3-pixel stretch
    // groups start, if one was found. Returns false if it could not (the
    // picture is then left alone).
    bool Run(ID3D11ShaderResourceView* source, UINT width, UINT height,
             const StretchInfo& stretch, ID3D11RenderTargetView* target);

    // GPU time of a recent run in milliseconds, or negative while unknown.
    double RecentGpuMs();

    bool Failed() const { return failed_; }

private:
    static constexpr int kLayers = 6;
    struct Constants {
        int size[2];
        int phaseOffset[2];
        int phaseKnown;
        float amount;
        int pad[2];
    };

    bool CreateShaders();
    bool EnsureTargets(UINT width, UINT height);

    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    ID3D11VertexShader* fullscreenVs_ = nullptr;
    bool shadersReady_ = false;
    bool failed_ = false;

    Microsoft::WRL::ComPtr<ID3D11PixelShader> layerPs_[kLayers];
    Microsoft::WRL::ComPtr<ID3D11PixelShader> outputPs_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> layerTex_[kLayers];
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> layerRtv_[kLayers];
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> layerSrv_[kLayers];
    UINT width_ = 0, height_ = 0;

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
