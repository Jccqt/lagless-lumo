// Smooth mode on the GPU: draws the frame halfway between two real frames,
// from the pictures alone (see shaders/frame_gen.hlsl for how). Owned and
// called by the renderer, on the render thread only.
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

namespace lumo {

class FrameGenerator {
public:
    // Needs feature level 11 (compute shaders). The shaders compile on the
    // first OnNewFrame, so the app starts as fast as before.
    void Init(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11VertexShader* fullscreenVs,
              ID3D11SamplerState* linearSampler);
    void Shutdown();

    // Call with every new real frame, as RGB at the frame's own size. With
    // makeInBetween, first draws the frame halfway between the previous
    // real frame and this one; InBetweenSrv() then holds it. Returns true
    // when an in-between frame was drawn.
    bool OnNewFrame(ID3D11Texture2D* rgb, ID3D11ShaderResourceView* rgbSrv, UINT width,
                    UINT height, bool makeInBetween);

    ID3D11ShaderResourceView* InBetweenSrv() const { return midSrv_.Get(); }

    // Forgets the previous frame (after a format change or a pause).
    void Forget() { hasPrevious_ = false; }

    // GPU time of a recent in-between frame in milliseconds, or a negative
    // number while none is known. Never waits for the GPU.
    double RecentGpuMs();

    bool Failed() const { return failed_; }

private:
    struct Level {
        UINT width = 0, height = 0;          // brightness copy size
        UINT gridWidth = 0, gridHeight = 0;  // one motion vector per 4x4 pixels
        Microsoft::WRL::ComPtr<ID3D11Texture2D> luma[2];
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> lumaSrv[2];
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> lumaUav[2];
        Microsoft::WRL::ComPtr<ID3D11Texture2D> field;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> fieldSrv;
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> fieldUav;
        // A second field for the neighbour passes, which read one and write the other.
        Microsoft::WRL::ComPtr<ID3D11Texture2D> spare;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> spareSrv;
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> spareUav;
    };
    static constexpr int kLevels = 3;  // 1/4, 1/8 and 1/16 of the frame size

    struct Constants {
        int srcSize[2];
        int dstSize[2];
        int gridSize[2];
        int parentSize[2];
        int radius;
        int topLevel;
        float penalty;
        float halfStep;
    };

    bool CreateShaders();
    bool EnsureResources(UINT width, UINT height);
    void ReleaseResources();
    void SetConstants(const Constants& c);
    void Dispatch(ID3D11ComputeShader* shader, UINT width, UINT height);
    void UnbindCompute();
    void BuildPyramid(ID3D11ShaderResourceView* rgbSrv, int slot);
    void Search(int prevSlot, int curSlot);
    void Warp(ID3D11ShaderResourceView* curSrv);

    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    ID3D11VertexShader* fullscreenVs_ = nullptr;
    ID3D11SamplerState* linearSampler_ = nullptr;
    bool shadersReady_ = false;
    bool failed_ = false;

    Microsoft::WRL::ComPtr<ID3D11ComputeShader> lumaQuarterCs_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> halveCs_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> searchCs_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> propagateCs_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> medianCs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> warpPs_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;

    UINT width_ = 0, height_ = 0;
    Level levels_[kLevels];
    Microsoft::WRL::ComPtr<ID3D11Texture2D> smoothField_;  // after the median filter
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> smoothFieldSrv_;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> smoothFieldUav_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> prevRgb_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> prevRgbSrv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> mid_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> midRtv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> midSrv_;
    int prevSlot_ = 0;
    bool hasPrevious_ = false;

    // GPU timing: a few sets of queries in a ring, read back later.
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
