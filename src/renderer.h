// Direct3D 11 renderer: uploads a captured frame, converts YUV to RGB on
// the GPU, and presents it with a flip-model swap chain set up for the
// lowest delay. After Init, only one thread (the render thread) may call
// it, except for the vsync and color range setters, which any thread may use.
#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dxgi1_5.h>
#include <mfobjects.h>
#include <wrl/client.h>

#include <atomic>
#include <memory>

#include "frame_gen.h"
#include "frame_gen_logic.h"
#include "options.h"
#include "overlay.h"
#include "restorer.h"
#include "unstretch.h"
#include "upscaler.h"
#include "video_capture.h"

namespace lumo {

// Compiles the renderer's own shaders without a GPU device, for --self-test.
bool CheckRendererShaders();

class Renderer {
public:
    bool Init(HWND hwnd);
    void Shutdown();

    // Call after the window size changes.
    void Resize();

    // Signaled when the swap chain can take another frame without blocking.
    HANDLE FrameLatencyWaitable() const { return waitable_; }

    // Copies a captured frame to the GPU (and, for YUY2, converts it to RGB).
    // With grid, also samples its brightness for Smooth mode's repeat check.
    bool UploadFrame(const CapturedFrame& frame, LumaGrid* grid = nullptr);

    // Smooth mode, render thread only. Call after UploadFrame with each new
    // real frame. With makeInBetween, draws the frame halfway between the
    // previous real frame and this one; returns true if it did.
    bool PrepareSmooth(bool makeInBetween);
    // Present shows the in-between frame instead of the uploaded one.
    void ShowInBetween(bool on) { showInBetween_ = on; }
    // Forgets the previous real frame (Smooth mode turned off or paused).
    void ForgetSmooth();
    // GPU time of a recent in-between frame in ms, or negative if unknown.
    double SmoothGpuMs() { return frameGen_.RecentGpuMs(); }

    // Smooth mode and the upscaler need the frame as RGB; any thread may set these.
    void SetSmooth(bool on) { smooth_ = on; }
    // Smooth mode's look where motion can't be followed: fluid (blended) or clean.
    void SetSmoothFluid(bool fluid) { smoothFluid_ = fluid; }
    void SetSmoothPrecise(bool precise) { smoothPrecise_ = precise; }
    // Restore: undoes the console's stretch of a lower-resolution game.
    void SetRestore(bool on) { restore_ = on; }
    bool RestoreOn() const { return restore_.load(); }
    // GPU time of a recent restore in ms, or negative if unknown. Render thread.
    double RestoreGpuMs() { return restorer_.RecentGpuMs(); }
    // The game's stretch as last settled (period 3 = 720p shown at 1080p, 0 =
    // none found). Any thread.
    int StretchPeriod() const { return stretchPeriod_.load(); }
    // Unstretch: undoes both stretches of games that stretch twice.
    void SetUnstretch(bool on) { unstretch_ = on; }
    bool UnstretchOn() const { return unstretch_.load(); }
    // GPU time of a recent run in ms, or negative if unknown. Render thread.
    double UnstretchGpuMs() { return unstretcher_.RecentGpuMs(); }
    // The height the game draws at, or 0 while Unstretch has found none. Any thread.
    int UnstretchHeight() const { return unstretchHeight_.load(); }
    StretchWatcher::Figures TakeUnstretchFigures() { return stretchWatcher_.TakeFigures(); }
    void SetUpscaler(UpscalerKind kind) { upscaler_ = static_cast<int>(kind); }
    UpscalerKind GetUpscaler() const { return static_cast<UpscalerKind>(upscaler_.load()); }

    // Draws the last uploaded frame (letterboxed), then the overlay if one is
    // given, and presents it. The settings button is a small ready-made
    // picture drawn in one step; Direct2D runs only while the panel, a
    // message or a toast shows.
    bool Present(const OverlayState* overlay = nullptr);

    // With vsync on, when the last presented frame reached the screen.
    // Shown: qpc holds the time. NotYet: ask again later. Unknown: Windows
    // can't tell (for example in some windowed setups).
    enum class ShownResult { Shown, NotYet, Unknown };
    UINT LastPresentId() const { return lastPresentId_; }
    ShownResult WhenShown(UINT presentId, LONGLONG& qpc);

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
    // A feature whose shaders could not start falls back to the plain path.
    bool NeedsRgb() const {
        return (smooth_.load() && !frameGen_.Failed()) || UpscalerActive() ||
               (restore_.load() && !restorer_.Failed()) ||
               (unstretchPlan_ && !unstretcher_.Failed());
    }
    // FSR 1 only runs when the window shows the video bigger than it is.
    // At the same size or smaller there is nothing to enlarge, and
    // sharpening alone only makes edges and HUD text look rough.
    bool Enlarging() const;
    bool UpscalerActive() const {
        return upscaler_.load() != 0 && !upscalerPass_.Failed() && Enlarging();
    }
    void ResetPipelineState();

    // Overlay drawing (Direct2D and DirectWrite on the same GPU device).
    struct TextFormats {
        Microsoft::WRL::ComPtr<IDWriteTextFormat> label;     // row labels
        Microsoft::WRL::ComPtr<IDWriteTextFormat> value;     // right-aligned values
        Microsoft::WRL::ComPtr<IDWriteTextFormat> section;   // small headings
        Microsoft::WRL::ComPtr<IDWriteTextFormat> note;      // help text
        Microsoft::WRL::ComPtr<IDWriteTextFormat> title;     // panel title
        Microsoft::WRL::ComPtr<IDWriteTextFormat> toast;     // short notes at the bottom
        Microsoft::WRL::ComPtr<IDWriteTextFormat> tab;       // panel tabs
        Microsoft::WRL::ComPtr<IDWriteTextFormat> key;       // key names in the panel
        Microsoft::WRL::ComPtr<IDWriteTextFormat> icon;      // icon glyphs
        Microsoft::WRL::ComPtr<IDWriteTextFormat> bigIcon;   // message icon
        Microsoft::WRL::ComPtr<IDWriteTextFormat> msgTitle;  // message title
        Microsoft::WRL::ComPtr<IDWriteTextFormat> msgBody;   // message text
    };
    bool EnsureOverlayResources(float scale);
    bool CreateTextFormats(float scale);
    void ReleaseOverlayTarget();
    void ReleaseOverlay();
    void DrawOverlay(const OverlayState& overlay);
    bool EnsureButtonTexture(float scale, bool hover);
    void DrawSettingsButton(const OverlayLayout& layout, bool hover);
    void DrawToast(const OverlayState& o, float scale);
    void DrawPanel(const OverlayLayout& layout, const OverlayState& o);
    void DrawMessage(const OverlayState& o, float scale);
    ID2D1SolidColorBrush* Brush(UINT32 rgb, float alpha);
    void Text(const std::wstring& text, IDWriteTextFormat* format, const RectF& rect, UINT32 rgb,
              float alpha);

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
    Microsoft::WRL::ComPtr<ID3D11PixelShader> nv12ToRgbPs_;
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
    // The frame converted to RGB at its own size: always for YUY2, and for
    // NV12 while Smooth mode or the upscaler needs it.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> rgb_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rgbRtv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> rgbSrv_;
    // Restore and Unstretch write here, then the result is copied back into rgb_.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> restored_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> restoredRtv_;
    bool hasFrame_ = false;
    bool rgbReady_ = false;   // rgb_ holds the uploaded frame
    bool showInBetween_ = false;
    std::atomic<bool> smooth_{false};
    std::atomic<int> upscaler_{0};
    std::atomic<bool> smoothFluid_{false};
    std::atomic<bool> smoothPrecise_{true};
    std::atomic<bool> restore_{false};
    std::atomic<int> stretchPeriod_{0};
    StretchTracker stretchTracker_;  // render thread only
    unsigned uploads_ = 0;           // for measuring the stretch now and then
    Restorer restorer_;
    std::atomic<bool> unstretch_{false};
    std::atomic<int> unstretchHeight_{0};
    bool unstretchWasOn_ = false;  // render thread only
    StretchWatcher stretchWatcher_;
    // The sizes for this frame. Null while off or while none are known, and
    // then the picture takes the same path as with Unstretch off.
    std::shared_ptr<const UnstretchPlan> unstretchPlan_;
    Unstretcher unstretcher_;
    bool upscalerWasActive_ = false;  // for the log, render thread only
    FrameGenerator frameGen_;
    Upscaler upscalerPass_;
    int constantsRange_ = -1;  // color range the constant buffer holds; -1 = not set

    Microsoft::WRL::ComPtr<ID2D1Factory1> d2dFactory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDevice_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> d2dContext_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> d2dTarget_;  // the back buffer, for Direct2D
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis_;
    TextFormats text_;

    // The settings button, drawn once into a small texture and then
    // blended over the video each frame.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> buttonTex_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> buttonSrv_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blendPremultiplied_;
    UINT buttonSize_ = 0;
    bool buttonHover_ = false;
    bool buttonReady_ = false;
    float textScale_ = 0.0f;       // the scale the text formats were made for
    bool overlayFailed_ = false;   // Direct2D could not start; the video still works

    std::atomic<bool> vsync_{false};
    UINT lastPresentId_ = 0;        // set after a vsync present
    UINT lastSyncRefresh_ = 0;      // a previous screen refresh count and its time,
    LONGLONG lastSyncQpc_ = 0;      // to work out the refresh period
    bool tearingSupported_ = false;
    std::atomic<bool> fullRange_{false};
};

}  // namespace lumo
