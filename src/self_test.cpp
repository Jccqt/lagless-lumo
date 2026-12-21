#include "self_test.h"

#include <d3d11.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "frame_gen.h"
#include "log.h"
#include "renderer.h"
#include "restorer.h"
#include "shader_compile.h"
#include "upscaler.h"

using Microsoft::WRL::ComPtr;

namespace lumo {
namespace {

constexpr UINT kWidth = 640;
constexpr UINT kHeight = 360;

int failures = 0;
std::wstring report;

void Note(const wchar_t* fmt, ...) {
    wchar_t line[512];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(line, _countof(line), _TRUNCATE, fmt, args);
    va_end(args);
    report += line;
    report += L"\n";
    Log(L"Self-test: %s", line);
}

void Expect(bool ok, const wchar_t* what) {
    Note(L"%s %s", ok ? L"pass" : L"FAIL", what);
    if (!ok) ++failures;
}

// A made-up scene like a game's: soft "terrain" from three sizes of smooth
// noise, plus solid boxes with hard edges. Shifting x and y moves it. A
// small "HUD" box never moves.
double Hash(int64_t ix, int64_t iy, int c) {
    uint32_t h = static_cast<uint32_t>(ix * 374761393 + iy * 668265263 + c * 2147483647LL);
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<double>((h ^ (h >> 16)) & 0xFFFF) / 65535.0;
}

double Noise(int64_t x, int64_t y, double cell, int c) {
    const double fx = static_cast<double>(x) / cell, fy = static_cast<double>(y) / cell;
    const double flx = std::floor(fx), fly = std::floor(fy);
    const int64_t ix = static_cast<int64_t>(flx), iy = static_cast<int64_t>(fly);
    double tx = fx - flx, ty = fy - fly;
    tx = tx * tx * (3.0 - 2.0 * tx);
    ty = ty * ty * (3.0 - 2.0 * ty);
    const double top = Hash(ix, iy, c) * (1.0 - tx) + Hash(ix + 1, iy, c) * tx;
    const double bottom = Hash(ix, iy + 1, c) * (1.0 - tx) + Hash(ix + 1, iy + 1, c) * tx;
    return top * (1.0 - ty) + bottom * ty;
}

uint8_t SceneValue(int x, int y, int channel) {
    const int64_t X = static_cast<int64_t>(x) + 4096;  // stay positive when shifted
    const int64_t Y = static_cast<int64_t>(y) + 4096;
    double v = (0.45 * Noise(X, Y, 64.0, channel) + 0.3 * Noise(X, Y, 19.0, channel + 3) +
                0.15 * Noise(X, Y, 7.0, channel + 6)) * 220.0 + 15.0;
    if (((X / 53) * 7 + (Y / 41) * 3) % 11 == 0) v = 230.0 - channel * 40.0;
    if (v < 0.0) v = 0.0;
    if (v > 255.0) v = 255.0;
    return static_cast<uint8_t>(v);
}

std::vector<uint8_t> Scene(int shiftX, int shiftY = 0) {
    std::vector<uint8_t> rgba(static_cast<size_t>(kWidth) * kHeight * 4);
    for (UINT y = 0; y < kHeight; ++y) {
        for (UINT x = 0; x < kWidth; ++x) {
            uint8_t* p = &rgba[(static_cast<size_t>(y) * kWidth + x) * 4];
            const bool hud = x >= 24 && x < 120 && y >= 24 && y < 48;
            for (int c = 0; c < 3; ++c) {
                p[c] = hud ? 250
                           : SceneValue(static_cast<int>(x) - shiftX, static_cast<int>(y) - shiftY, c);
            }
            p[3] = 255;
        }
    }
    return rgba;
}

// A small red box, like a character, drawn over the scene.
void AddBox(std::vector<uint8_t>& rgba, int x0, int y0) {
    for (int y = y0; y < y0 + 24; ++y) {
        for (int x = x0; x < x0 + 24; ++x) {
            uint8_t* p = &rgba[(static_cast<size_t>(y) * kWidth + x) * 4];
            p[0] = 230;
            p[1] = 30;
            p[2] = 30;
        }
    }
}

bool MakeRgb(ID3D11Device* device, const std::vector<uint8_t>& rgba, UINT width, UINT height,
             ComPtr<ID3D11Texture2D>& tex, ComPtr<ID3D11ShaderResourceView>& srv) {
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = width;
    d.Height = height;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    D3D11_SUBRESOURCE_DATA init = {};
    init.pSysMem = rgba.data();
    init.SysMemPitch = width * 4;
    return SUCCEEDED(device->CreateTexture2D(&d, rgba.empty() ? nullptr : &init, &tex)) &&
           SUCCEEDED(device->CreateShaderResourceView(tex.Get(), nullptr, &srv));
}

std::vector<uint8_t> ReadBack(ID3D11Device* device, ID3D11DeviceContext* context,
                              ID3D11Resource* resource, UINT width, UINT height) {
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = width;
    d.Height = height;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    std::vector<uint8_t> out;
    if (FAILED(device->CreateTexture2D(&d, nullptr, &staging))) return out;
    context->CopyResource(staging.Get(), resource);
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return out;
    out.resize(static_cast<size_t>(width) * height * 4);
    for (UINT y = 0; y < height; ++y) {
        memcpy(&out[static_cast<size_t>(y) * width * 4],
               static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
               static_cast<size_t>(width) * 4);
    }
    context->Unmap(staging.Get(), 0);
    return out;
}

// Mean difference in 8-bit levels over the inside of the picture (a margin
// is left out, where the moving scene enters and leaves).
double MeanDiff(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, UINT width,
                UINT height, UINT margin) {
    double sum = 0.0;
    size_t n = 0;
    for (UINT y = margin; y + margin < height; ++y) {
        for (UINT x = margin; x + margin < width; ++x) {
            const size_t i = (static_cast<size_t>(y) * width + x) * 4;
            for (int c = 0; c < 3; ++c) sum += std::abs(static_cast<int>(a[i + c]) - b[i + c]);
            n += 3;
        }
    }
    return n ? sum / static_cast<double>(n) : 1e9;
}

// The scene moves (dx, dy) pixels between two real frames; the in-between
// frame should show it moved halfway.
void TestSmoothMode(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11VertexShader* vs,
                    ID3D11SamplerState* sampler, int dx, int dy, bool full) {
    Note(L"Smooth mode, picture moving %d, %d pixels:", dx, dy);
    FrameGenerator gen;
    gen.Init(device, context, vs, sampler);
    const auto a = Scene(0, 0);
    const auto b = Scene(dx, dy);
    const auto expected = Scene(dx / 2, dy / 2);
    ComPtr<ID3D11Texture2D> texA, texB;
    ComPtr<ID3D11ShaderResourceView> srvA, srvB;
    if (!MakeRgb(device, a, kWidth, kHeight, texA, srvA) ||
        !MakeRgb(device, b, kWidth, kHeight, texB, srvB)) {
        Expect(false, L"Smooth mode: make test pictures");
        return;
    }

    gen.OnNewFrame(texA.Get(), srvA.Get(), kWidth, kHeight, false);
    const bool drew = gen.OnNewFrame(texB.Get(), srvB.Get(), kWidth, kHeight, true);
    Expect(drew && !gen.Failed(), L"Smooth mode: shaders compile and an in-between frame is drawn");
    if (!drew) return;

    ComPtr<ID3D11Resource> mid;
    gen.InBetweenSrv()->GetResource(&mid);
    const auto got = ReadBack(device, context, mid.Get(), kWidth, kHeight);
    if (got.empty()) {
        Expect(false, L"Smooth mode: read the in-between frame back");
        return;
    }

    std::vector<uint8_t> blend(a.size());
    for (size_t i = 0; i < a.size(); ++i) blend[i] = static_cast<uint8_t>((a[i] + b[i] + 1) / 2);

    const UINT margin = static_cast<UINT>(32 + std::abs(dx) / 2 + std::abs(dy) / 2);
    const double err = MeanDiff(got, expected, kWidth, kHeight, margin);
    const double blendErr = MeanDiff(blend, expected, kWidth, kHeight, margin);
    Note(L"Smooth mode: in-between frame differs from the true halfway picture by %.2f levels "
         L"(a plain 50/50 mix differs by %.2f).", err, blendErr);
    Expect(err < 3.0, L"Smooth mode: in-between frame is close to the true halfway picture");
    Expect(err < blendErr * 0.35, L"Smooth mode: much closer than a plain mix");

    // The still "HUD" box must come through exactly.
    bool hudExact = true;
    for (UINT y = 26; y < 46; ++y) {
        for (UINT x = 26; x < 118; ++x) {
            const size_t i = (static_cast<size_t>(y) * kWidth + x) * 4;
            hudExact = hudExact && got[i] == 250 && got[i + 1] == 250 && got[i + 2] == 250;
        }
    }
    Expect(hudExact, L"Smooth mode: a still HUD stays exactly as it was");
    if (!full) {
        gen.Shutdown();
        return;
    }

    // Two identical frames: the in-between frame is the same picture.
    gen.OnNewFrame(texB.Get(), srvB.Get(), kWidth, kHeight, false);
    gen.OnNewFrame(texB.Get(), srvB.Get(), kWidth, kHeight, true);
    gen.InBetweenSrv()->GetResource(&mid);
    const auto same = ReadBack(device, context, mid.Get(), kWidth, kHeight);
    Expect(!same.empty() && MeanDiff(same, b, kWidth, kHeight, 0) < 0.01,
           L"Smooth mode: no motion gives back the same picture");

    // Let the GPU timer finish, then report it (software GPU: slow on purpose).
    context->Flush();
    double gpuMs = -1.0;
    for (int i = 0; i < 200 && gpuMs < 0.0; ++i) {
        Sleep(5);
        gpuMs = gen.RecentGpuMs();
    }
    Note(L"Smooth mode: one in-between frame took %.2f ms on the software GPU (a real GPU is "
         L"far faster).", gpuMs);
    gen.Shutdown();
}

// A small object moves its own way while the camera pans. Around it, each
// pixel must match either the true halfway picture or the newer real one
// (where Smooth mode wasn't sure and showed the real frame): no ghost, no
// tearing, not dragged along with the background.
void TestSmallObject(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11VertexShader* vs,
                     ID3D11SamplerState* sampler, int moveX, int moveY, int pan, bool fluid) {
    Note(L"Smooth mode (%s look), a small box moving %d, %d pixels while the picture pans %d:",
         fluid ? L"fluid" : L"clean", moveX, moveY, pan);
    const int x0 = 300, y0 = 160;
    auto a = Scene(0, 0);
    auto b = Scene(pan, 0);
    auto expected = Scene(pan / 2, 0);
    AddBox(a, x0, y0);
    AddBox(b, x0 + moveX, y0 + moveY);
    AddBox(expected, x0 + moveX / 2, y0 + moveY / 2);
    FrameGenerator gen;
    gen.Init(device, context, vs, sampler);
    gen.SetFluid(fluid);
    ComPtr<ID3D11Texture2D> texA, texB;
    ComPtr<ID3D11ShaderResourceView> srvA, srvB;
    if (!MakeRgb(device, a, kWidth, kHeight, texA, srvA) ||
        !MakeRgb(device, b, kWidth, kHeight, texB, srvB)) {
        Expect(false, L"Smooth mode: make test pictures");
        return;
    }
    gen.OnNewFrame(texA.Get(), srvA.Get(), kWidth, kHeight, false);
    if (!gen.OnNewFrame(texB.Get(), srvB.Get(), kWidth, kHeight, true)) {
        Expect(false, L"Smooth mode: an in-between frame is drawn");
        return;
    }
    ComPtr<ID3D11Resource> mid;
    gen.InBetweenSrv()->GetResource(&mid);
    const auto got = ReadBack(device, context, mid.Get(), kWidth, kHeight);
    if (got.empty()) {
        Expect(false, L"Smooth mode: read the in-between frame back");
        return;
    }
    std::vector<uint8_t> blend(a.size());
    for (size_t i = 0; i < a.size(); ++i) blend[i] = static_cast<uint8_t>((a[i] + b[i] + 1) / 2);
    // Per pixel, the closer of the halfway picture and the newer picture.
    auto errorNearBox = [&](const std::vector<uint8_t>& pic) {
        double sum = 0.0;
        size_t n = 0;
        for (int y = y0 - 24; y < y0 + 48 + std::abs(moveY); ++y) {
            for (int x = x0 - 24; x < x0 + 48 + std::abs(moveX); ++x) {
                const size_t i = (static_cast<size_t>(y) * kWidth + x) * 4;
                int toHalfway = 0, toNewer = 0;
                for (int c = 0; c < 3; ++c) {
                    toHalfway += std::abs(static_cast<int>(pic[i + c]) - expected[i + c]);
                    toNewer += std::abs(static_cast<int>(pic[i + c]) - b[i + c]);
                }
                sum += std::min(toHalfway, toNewer) / 3.0;
                ++n;
            }
        }
        return sum / static_cast<double>(n);
    };
    const double err = errorNearBox(got);
    const double blendErr = errorNearBox(blend);
    Note(L"Smooth mode: around the box, the in-between frame is %.2f levels from the halfway or "
         L"the newer picture (a plain mix: %.2f).", err, blendErr);
    Expect(err < 3.0 && err < blendErr * 0.35, L"Smooth mode: the small box doesn't ghost or tear");
    gen.Shutdown();
}

// Bilinear stretch of an RGBA picture, pixel centres lined up the usual way
// (like the Switch's scaler).
std::vector<uint8_t> StretchRgba(const std::vector<uint8_t>& src, int sw, int sh, int dw, int dh) {
    std::vector<uint8_t> out(static_cast<size_t>(dw) * dh * 4);
    for (int y = 0; y < dh; ++y) {
        const double fy = (y + 0.5) * sh / dh - 0.5;
        const int y0 = static_cast<int>(std::floor(fy));
        const double ty = fy - y0;
        const int ya = std::clamp(y0, 0, sh - 1), yb = std::clamp(y0 + 1, 0, sh - 1);
        for (int x = 0; x < dw; ++x) {
            const double fx = (x + 0.5) * sw / dw - 0.5;
            const int x0 = static_cast<int>(std::floor(fx));
            const double tx = fx - x0;
            const int xa = std::clamp(x0, 0, sw - 1), xb = std::clamp(x0 + 1, 0, sw - 1);
            for (int c = 0; c < 4; ++c) {
                auto at = [&](int xx, int yy) {
                    return static_cast<double>(src[(static_cast<size_t>(yy) * sw + xx) * 4 + c]);
                };
                const double v = (at(xa, ya) * (1 - tx) + at(xb, ya) * tx) * (1 - ty) +
                                 (at(xa, yb) * (1 - tx) + at(xb, yb) * tx) * ty;
                out[(static_cast<size_t>(y) * dw + x) * 4 + c] = static_cast<uint8_t>(v + 0.5);
            }
        }
    }
    return out;
}

// Shrinks a 3w/2 x 3h/2 RGBA picture to w x h by averaging (each output pixel
// covers 1.5 x 1.5 input pixels).
std::vector<double> ShrinkTwoThirds(const std::vector<uint8_t>& src, int w, int h) {
    const int sw = w * 3 / 2;
    std::vector<double> out(static_cast<size_t>(w) * h * 3, 0.0);
    // Weights of input pixels for output pixel i along one axis.
    auto weights = [](int i, int& first, double wts[3]) {
        const double lo = i * 1.5, hi = lo + 1.5;
        first = static_cast<int>(std::floor(lo));
        for (int k = 0; k < 3; ++k) {
            const double a = std::max(lo, static_cast<double>(first + k));
            const double b = std::min(hi, static_cast<double>(first + k + 1));
            wts[k] = std::max(0.0, b - a) / 1.5;
        }
    };
    for (int y = 0; y < h; ++y) {
        int fy;
        double wy[3];
        weights(y, fy, wy);
        for (int x = 0; x < w; ++x) {
            int fx;
            double wx[3];
            weights(x, fx, wx);
            for (int j = 0; j < 3; ++j) {
                for (int i = 0; i < 3; ++i) {
                    const int yy = std::min(fy + j, h * 3 / 2 - 1), xx = std::min(fx + i, sw - 1);
                    for (int c = 0; c < 3; ++c) {
                        out[(static_cast<size_t>(y) * w + x) * 3 + c] +=
                            wy[j] * wx[i] * src[(static_cast<size_t>(yy) * sw + xx) * 4 + c];
                    }
                }
            }
        }
    }
    return out;
}

// Restore on a picture drawn at 640x360 and stretched by 1.5 to 960x540, the
// way the Switch stretches 720p to 1080p. Shrunk back to 640x360, the
// restored picture must be much closer to what was drawn than the stretched
// one is: it undid the blur.
void TestRestore(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11VertexShader* vs) {
    Note(L"Restore, a picture stretched by 1.5:");
    const int w = 640, h = 360, sw = 960, sh = 540;
    std::vector<uint8_t> drawn(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t* p = &drawn[(static_cast<size_t>(y) * w + x) * 4];
            for (int c = 0; c < 3; ++c) p[c] = SceneValue(x, y, c);
            p[3] = 255;
        }
    }
    const auto stretched = StretchRgba(drawn, w, h, sw, sh);

    // The detector finds the stretch and where its groups start.
    std::vector<uint8_t> luma(static_cast<size_t>(sw) * sh);
    for (size_t i = 0; i < luma.size(); ++i) {
        luma[i] = static_cast<uint8_t>((stretched[i * 4] * 54 + stretched[i * 4 + 1] * 183 +
                                        stretched[i * 4 + 2] * 19) / 256);
    }
    const StretchInfo found = DetectStretch(luma.data(), sw, sw, sh, 1);
    Note(L"Restore: stretch found every %d pixels, groups offset %d, %d.", found.period,
         found.offsetX, found.offsetY);
    Expect(found.period == 3 && found.offsetX == 0 && found.offsetY == 0,
           L"Restore: the 720p-style stretch is found");

    ComPtr<ID3D11Texture2D> inTex, outTex;
    ComPtr<ID3D11ShaderResourceView> inSrv, outSrv;
    ComPtr<ID3D11RenderTargetView> outRtv;
    if (!MakeRgb(device, stretched, sw, sh, inTex, inSrv) ||
        !MakeRgb(device, std::vector<uint8_t>(), sw, sh, outTex, outSrv) ||
        FAILED(device->CreateRenderTargetView(outTex.Get(), nullptr, &outRtv))) {
        Expect(false, L"Restore: make test pictures");
        return;
    }
    Restorer restorer;
    restorer.Init(device, context, vs);
    const bool ran = restorer.Run(inSrv.Get(), sw, sh, found, outRtv.Get());
    Expect(ran && !restorer.Failed(), L"Restore: shaders compile and the picture is restored");
    if (!ran) return;
    const auto restored = ReadBack(device, context, outTex.Get(), sw, sh);
    if (restored.empty()) {
        Expect(false, L"Restore: read the restored picture back");
        return;
    }
    auto distance = [&](const std::vector<uint8_t>& big) {
        const auto back = ShrinkTwoThirds(big, w, h);
        double sum = 0.0;
        size_t n = 0;
        for (int y = 8; y < h - 8; ++y) {
            for (int x = 8; x < w - 8; ++x) {
                for (int c = 0; c < 3; ++c) {
                    sum += std::abs(back[(static_cast<size_t>(y) * w + x) * 3 + c] -
                                    drawn[(static_cast<size_t>(y) * w + x) * 4 + c]);
                    ++n;
                }
            }
        }
        return sum / static_cast<double>(n);
    };
    const double before = distance(stretched), after = distance(restored);
    Note(L"Restore: shrunk back, the stretched picture is %.2f levels from what was drawn; the "
         L"restored one %.2f.", before, after);
    Expect(after < before * 0.75, L"Restore: undoes most of the stretch's blur");
    restorer.Shutdown();
}

void TestFsr1(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11VertexShader* vs,
              ID3D11SamplerState* sampler) {
    ComPtr<ID3DBlob> copyCode = CompileEmbedded("frame_gen.hlsl", "CopyPS", "ps_5_0");
    ComPtr<ID3D11PixelShader> copyPs;
    if (!copyCode || FAILED(device->CreatePixelShader(copyCode->GetBufferPointer(),
                                                      copyCode->GetBufferSize(), nullptr, &copyPs))) {
        Expect(false, L"FSR 1: compile the copy shader");
        return;
    }
    Upscaler up;
    up.Init(device, context, vs, sampler, copyPs.Get());

    const auto src = Scene(0);
    ComPtr<ID3D11Texture2D> srcTex;
    ComPtr<ID3D11ShaderResourceView> srcSrv;
    const UINT outW = kWidth * 2, outH = kHeight * 2;
    ComPtr<ID3D11Texture2D> outTex;
    ComPtr<ID3D11ShaderResourceView> outSrv;
    ComPtr<ID3D11RenderTargetView> outRtv;
    if (!MakeRgb(device, src, kWidth, kHeight, srcTex, srcSrv) ||
        !MakeRgb(device, {}, outW, outH, outTex, outSrv) ||
        FAILED(device->CreateRenderTargetView(outTex.Get(), nullptr, &outRtv))) {
        Expect(false, L"FSR 1: make test pictures");
        return;
    }

    for (UpscalerKind kind : {UpscalerKind::Fsr1, UpscalerKind::Fsr1Sharp}) {
        const bool drew = up.Draw(kind, srcSrv.Get(), kWidth, kHeight, outRtv.Get(), 0, 0, outW, outH);
        Expect(drew && !up.Failed(), kind == UpscalerKind::Fsr1
                                         ? L"FSR 1: shaders compile and the picture is upscaled 2x"
                                         : L"FSR 1 extra sharp: the picture is upscaled 2x");
        if (!drew) return;
        const auto got = ReadBack(device, context, outTex.Get(), outW, outH);
        // Compare with the source sampled at the matching spots.
        double sum = 0.0;
        size_t n = 0;
        for (UINT y = 8; y + 8 < outH; y += 2) {
            for (UINT x = 8; x + 8 < outW; x += 2) {
                const size_t o = (static_cast<size_t>(y) * outW + x) * 4;
                const size_t s = (static_cast<size_t>(y / 2) * kWidth + x / 2) * 4;
                for (int c = 0; c < 3; ++c) sum += std::abs(static_cast<int>(got[o + c]) - src[s + c]);
                n += 3;
            }
        }
        const double err = n ? sum / static_cast<double>(n) : 1e9;
        Note(L"FSR 1: upscaled picture differs from the source by %.2f levels on average.", err);
        Expect(!got.empty() && err < 8.0, L"FSR 1: the upscaled picture matches the source");
    }
    up.Shutdown();
}

}  // namespace

int RunSelfTest() {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1,
                                   D3D11_SDK_VERSION, &device, nullptr, &context);
    if (FAILED(hr)) {
        ConsolePrint(L"Self-test: could not start the software GPU: " + HrToString(hr) + L"\n");
        return 1;
    }

    ComPtr<ID3DBlob> vsCode = CompileEmbedded("frame_gen.hlsl", "FullscreenVS", "vs_5_0");
    ComPtr<ID3D11VertexShader> vs;
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;
    if (!vsCode ||
        FAILED(device->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(),
                                          nullptr, &vs)) ||
        FAILED(device->CreateSamplerState(&sd, &sampler))) {
        ConsolePrint(L"Self-test: could not set up the basic shaders. See the log.\n");
        return 1;
    }

    Expect(CheckRendererShaders(), L"Renderer: the video shaders compile (NV12, YUY2, RGB)");
    TestSmoothMode(device.Get(), context.Get(), vs.Get(), sampler.Get(), 8, 0, true);
    TestSmoothMode(device.Get(), context.Get(), vs.Get(), sampler.Get(), -6, 10, false);
    TestSmoothMode(device.Get(), context.Get(), vs.Get(), sampler.Get(), 40, -16, false);
    TestSmoothMode(device.Get(), context.Get(), vs.Get(), sampler.Get(), 96, 24, false);
    for (bool fluid : {false, true}) {
        TestSmallObject(device.Get(), context.Get(), vs.Get(), sampler.Get(), 16, 0, 4, fluid);
        TestSmallObject(device.Get(), context.Get(), vs.Get(), sampler.Get(), -12, 10, -6, fluid);
    }
    TestRestore(device.Get(), context.Get(), vs.Get());
    TestFsr1(device.Get(), context.Get(), vs.Get(), sampler.Get());

    report += failures ? L"Self-test FAILED.\n" : L"Self-test passed.\n";
    ConsolePrint(report);
    return failures ? 1 : 0;
}

}  // namespace lumo
