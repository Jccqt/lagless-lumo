// Direct3D 11 renderer: uploads a captured frame, converts YUV to RGB on
// the GPU, and presents it with a flip-model swap chain set up for the
// lowest delay. After Init, only one thread (the render thread) may call
// it, except for the vsync and color range setters, which any thread may use.
#pragma once

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_5.h>
#include <mfobjects.h>
#include <wrl/client.h>

#include <atomic>

#include "video_capture.h"

namespace lumo {

class Renderer {
public:
    bool Init(HWND hwnd);
    void Shutdown();

    // Call after the window size changes.
    void Resize();

    // Signaled when the swap chain can take another frame without blocking.
    HANDLE FrameLatencyWaitable() const { return waitable_; }

    // Copies a captured frame to the GPU (and, for YUY2, converts it to RGB).
    bool UploadFrame(const CapturedFrame& frame);

    // Draws the last uploaded frame (letterboxed) and presents it.
    bool Present();

    void SetVsync(bool on) { vsync_ = on; }
    bool Vsync() const { return vsync_.load(); }
    bool TearingSupported() const { return tearingSupported_; }

    void SetFullRange(bool on) { fullRange_ = on; }
    bool FullRange() const { return fullRange_.load(); }

    bool HasFrame() const { return hasFrame_; }

private:
    // CPU-writable copies of the frame planes. Several are kept so that
    // writing the next frame never waits for the GPU to finish reading the
    // last one.
    static constexpr int kStagingCount = 3;
    struct StagingSlot {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> a;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> b;
    };

    bool CreateShaders();
    bool CreateTargets();
    bool EnsureFrameTextures(const FrameFormat& format);
    bool MapStaging(int& slot, D3D11_MAPPED_SUBRESOURCE& mapped);
    void UpdateConstants();
    void ConvertToRgb();

    HWND hwnd_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGISwapChain2> swapChain_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> backBufferRtv_;
    HANDLE waitable_ = nullptr;
    UINT swapChainFlags_ = 0;
    UINT backWidth_ = 0;
    UINT backHeight_ = 0;

    Microsoft::WRL::ComPtr<ID3D11VertexShader> fullscreenVs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> nv12ScalePs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> yuy2Ps_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> copyPs_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> linearSampler_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;

    // Frame textures, rebuilt when the format changes. The planes live in
    // GPU memory and are filled by a GPU copy from a staging slot.
    FrameFormat format_;
    StagingSlot staging_[kStagingCount];
    int nextStaging_ = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> planeA_;  // NV12: Y (R8)  YUY2: packed (RGBA8)
    Microsoft::WRL::ComPtr<ID3D11Texture2D> planeB_;  // NV12: UV (R8G8)
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> planeASrv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> planeBSrv_;
    // YUY2 only: the frame converted to RGB at its own size.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> rgb_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rgbRtv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> rgbSrv_;
    bool hasFrame_ = false;
    int constantsRange_ = -1;  // color range the constant buffer holds; -1 = not set

    std::atomic<bool> vsync_{false};
    bool tearingSupported_ = false;
    std::atomic<bool> fullRange_{false};
};

}  // namespace lumo
