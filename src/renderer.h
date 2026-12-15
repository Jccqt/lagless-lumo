// Direct3D 11 renderer: uploads a captured frame, converts YUV to RGB on
// the GPU, and presents it with a flip-model swap chain set up for the
// lowest delay.
#pragma once

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_5.h>
#include <mfobjects.h>
#include <wrl/client.h>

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

    // Copies a captured frame to the GPU and converts it to RGB.
    bool UploadFrame(const CapturedFrame& frame);

    // Draws the last uploaded frame (letterboxed) and presents it.
    bool Present();

    void SetVsync(bool on) { vsync_ = on; }
    bool Vsync() const { return vsync_; }
    bool TearingSupported() const { return tearingSupported_; }

    void SetFullRange(bool on) { fullRange_ = on; }
    bool FullRange() const { return fullRange_; }

    bool HasFrame() const { return rgbSrv_ != nullptr; }

private:
    bool CreateShaders();
    bool CreateTargets();
    bool EnsureFrameTextures(const FrameFormat& format);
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
    Microsoft::WRL::ComPtr<ID3D11PixelShader> nv12Ps_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> yuy2Ps_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> copyPs_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> linearSampler_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;

    // Frame textures, rebuilt when the format changes.
    FrameFormat format_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> planeA_;  // NV12: Y (R8)  YUY2: packed (RGBA8)
    Microsoft::WRL::ComPtr<ID3D11Texture2D> planeB_;  // NV12: UV (R8G8)
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> planeASrv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> planeBSrv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> rgb_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rgbRtv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> rgbSrv_;

    bool vsync_ = false;
    bool tearingSupported_ = false;
    bool fullRange_ = false;
};

}  // namespace lumo
