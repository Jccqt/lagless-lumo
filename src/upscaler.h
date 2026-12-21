// AMD FSR 1 upscaling and sharpening of the finished picture (see
// shaders/fsr1.hlsl). Owned and called by the renderer, on the render thread.
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include "options.h"

namespace lumo {

class Upscaler {
public:
    void Init(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11VertexShader* fullscreenVs,
              ID3D11SamplerState* linearSampler, ID3D11PixelShader* copyPs);
    void Shutdown();

    // Draws source (RGB, srcWidth x srcHeight) into target at the given
    // place and size. EASU upscales when the picture is bigger than the
    // source; a smaller picture uses plain filtering. RCAS then sharpens.
    // Returns false if it could not (the caller then draws the usual way).
    bool Draw(UpscalerKind kind, ID3D11ShaderResourceView* source, UINT srcWidth, UINT srcHeight,
              ID3D11RenderTargetView* target, int x, int y, UINT width, UINT height);

    bool Failed() const { return failed_; }

private:
    struct Constants {
        unsigned int con0[4];
        unsigned int con1[4];
        unsigned int con2[4];
        unsigned int con3[4];
        unsigned int rcas[4];
        int outOffset[4];
    };

    bool CreateShaders();
    bool EnsureTarget(UINT width, UINT height);

    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    ID3D11VertexShader* fullscreenVs_ = nullptr;
    ID3D11SamplerState* linearSampler_ = nullptr;
    ID3D11PixelShader* copyPs_ = nullptr;
    bool shadersReady_ = false;
    bool failed_ = false;

    Microsoft::WRL::ComPtr<ID3D11PixelShader> easuPs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> rcasPs_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> scaled_;  // the picture at its size on screen
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> scaledRtv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> scaledSrv_;
    UINT scaledWidth_ = 0, scaledHeight_ = 0;
};

// The FSR 1 constants, worked out on the CPU the same way as AMD's
// FsrEasuCon and FsrRcasCon. Public for the self-test.
void FsrEasuConstants(unsigned int con[16], float inWidth, float inHeight, float outWidth,
                      float outHeight);
// sharpness: 0 is the strongest; each 1.0 halves it.
void FsrRcasConstants(unsigned int con[4], float sharpness);

}  // namespace lumo
