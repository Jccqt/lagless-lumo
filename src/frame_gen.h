// Smooth mode on the GPU: draws the frame halfway between two real frames,
// from the pictures alone (see shaders/frame_gen.hlsl for how). Owned and
// called by the renderer, on the render thread only.
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <vector>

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

    ID3D11ShaderResourceView* InBetweenSrv() const { return mid_.srv.Get(); }

    // Forgets the previous frame (after a format change or a pause).
    void Forget() { hasPrevious_ = false; }

    // How areas that can't be followed look: clean (they show the newer
    // real frame, so they move at 30 fps but never ghost) or fluid (they
    // stay blended, smoother but they can show a see-through double).
    void SetFluid(bool fluid) { fluid_ = fluid; }

    // Precise motion (shaders/motion.hlsl): also works out per-pixel motion,
    // checked both ways, and follows it where the checks trust it.
    void SetPrecise(bool precise) { precise_ = precise; }

    // GPU time of a recent in-between frame in milliseconds, or a negative
    // number while none is known. Never waits for the GPU.
    double RecentGpuMs();

    bool Failed() const { return failed_; }

    // For the self-test: copies the last checked motion (1/4 size; per pixel
    // the halfway motion x, y in full-size pixels and the trust). Waits for
    // the GPU. False if there is none.
    bool ReadCheckedMotion(std::vector<float>& rgba, UINT& width, UINT& height);

private:
    // A texture with the views the passes need.
    struct Surface {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> uav;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
        UINT width = 0, height = 0;
    };
    struct Level {
        Surface luma[2];  // brightness copies of the previous and newer frame
        Surface field;    // one motion guess per 4x4 pixels
        Surface spare;    // the neighbour passes write here and back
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
        float tau;
        int style;
        int precise;
        int pad;
    };
    struct MotionConstants {
        int levelSize[2];
        int patchCount[2];
        int coarseSize[2];
        int coarsest;
        int finalStep;
    };
    // Precise motion works on brightness copies from 1/4 down to 1/64 size.
    static constexpr int kMotionLevels = 5;

    bool CreateShaders();
    bool MakeSurface(UINT width, UINT height, DXGI_FORMAT format, UINT bind, Surface& s);
    bool EnsureResources(UINT width, UINT height);
    void ReleaseResources();
    void SetConstants(const Constants& c);
    void Dispatch(ID3D11ComputeShader* shader, UINT width, UINT height);
    void UnbindCompute();
    void BuildPyramid(ID3D11ShaderResourceView* rgbSrv, int slot);
    void Search(int prevSlot, int curSlot);
    void Score(int prevSlot, int curSlot);
    void Mark();
    void Motion(int prevSlot, int curSlot);
    void SetMotionConstants(const MotionConstants& c);
    void DispatchMotion(ID3D11ComputeShader* shader, UINT width, UINT height);
    const Surface& MotionLuma(int level, int slot) const;
    void Compose(ID3D11ShaderResourceView* curSrv);
    void UpdateHistory(ID3D11ShaderResourceView* curSrv);

    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    ID3D11VertexShader* fullscreenVs_ = nullptr;
    ID3D11SamplerState* linearSampler_ = nullptr;
    bool shadersReady_ = false;
    bool failed_ = false;

    Microsoft::WRL::ComPtr<ID3D11ComputeShader> lumaQuarterCs_, halveCs_, halfLumaCs_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> searchCs_, propagateCs_, medianCs_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> costCs_, markCs_, spreadMaxCs_, spreadBlurCs_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> confidenceCs_, historyCs_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> patchStartCs_, patchSpreadCs_, patchRefineCs_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> densifyCs_, checkCs_, trustCs_, motionCs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> composePs_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_, motionConstants_;

    UINT width_ = 0, height_ = 0;
    Level levels_[kLevels];
    Surface halfLuma_[2];   // brightness at 1/2 size, previous and newer frame
    Surface median_;        // block guesses after the median filter
    Surface costs_[3];      // 1/2 size: how well each of 9 nearby guesses fits
    Surface marks_[2];      // where no guess fits (1/4 size), and a spare
    Surface confidence_;    // 1x1: share of the picture marked
    Surface history_;       // full size: real frames each pixel stayed still
    // Precise motion.
    Surface deepLuma_[2][2];               // brightness at 1/32 and 1/64 size, per slot
    Surface patches_[kMotionLevels][3];    // per patch: two to swap, and where it started
    Surface motion_[2][kMotionLevels];     // per direction and level: per-pixel motion
    Surface check_, trust_, checked_;      // 1/4 size: checks, trust, final motion and trust
    int motionLevels_ = 0;                 // how many levels this frame size allows
    Surface prevRgb_;
    Surface mid_;
    int prevSlot_ = 0;
    bool hasPrevious_ = false;
    bool fluid_ = false;
    bool precise_ = true;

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
