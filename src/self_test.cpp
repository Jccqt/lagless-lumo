#include "self_test.h"

#include <d3d11.h>
#include <mfapi.h>
#include <wincodec.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "compiled_shaders.h"
#include "frame_gen.h"
#include "log.h"
#include "renderer.h"
#include "restorer.h"
#include "screenshot.h"
#include "shader_compile.h"
#include "unstretch.h"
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
                    ID3D11SamplerState* sampler, int dx, int dy, bool full, bool precise = true) {
    Note(L"Smooth mode%s, picture moving %d, %d pixels:", precise ? L"" : L" (block motion only)",
         dx, dy);
    FrameGenerator gen;
    gen.Init(device, context, vs, sampler);
    gen.SetPrecise(precise);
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

    // Precise motion: inside the picture it should find the pan, and trust it.
    std::vector<float> motion;
    UINT mw = 0, mh = 0;
    if (precise && gen.ReadCheckedMotion(motion, mw, mh)) {
        double sx = 0.0, sy = 0.0, st = 0.0, worst = 0.0;
        size_t n = 0;
        const UINT m = margin / 4 + 2;
        for (UINT y = m; y + m < mh; ++y) {
            for (UINT x = m; x + m < mw; ++x) {
                const float* v = &motion[(static_cast<size_t>(y) * mw + x) * 4];
                sx += v[0];
                sy += v[1];
                st += v[2];
                worst = std::max(worst, static_cast<double>(std::hypot(v[0] - dx, v[1] - dy) * v[2]));
                ++n;
            }
        }
        if (n) {
            sx /= n;
            sy /= n;
            st /= n;
        }
        Note(L"Smooth mode: precise motion found %.2f, %.2f pixels on average (true: %d, %d), "
             L"trusted %.0f%%; the worst trusted miss is %.2f pixels.", sx, sy, dx, dy, st * 100.0, worst);
        const bool found = n && std::abs(sx - dx) < 0.5 && std::abs(sy - dy) < 0.5 && st > 0.5;
        if (std::abs(dx) + std::abs(dy) <= 64) {
            Expect(found, L"Smooth mode: precise motion finds the pan and trusts it");
        } else {
            // On this small test picture its coarsest size is only 1/16, too
            // coarse to reach so far: it must then not trust what it found
            // (the block guesses take over, checked above).
            Expect(found || st < 0.5,
                   L"Smooth mode: precise motion finds a long pan, or doesn't trust a wrong one");
        }
    } else if (precise) {
        Expect(false, L"Smooth mode: read the precise motion back");
    }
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

// Moving detail: in a busy moving picture, many pixels have the same
// brightness in both real frames by chance. They must still move with the
// rest, not be copied from the newer frame, which leaves specks.
void TestSpecks(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11VertexShader* vs,
                ID3D11SamplerState* sampler, int dx, int dy) {
    Note(L"Smooth mode, busy picture moving %d, %d pixels:", dx, dy);
    const auto busy = [](int shiftX, int shiftY) {
        std::vector<uint8_t> rgba(static_cast<size_t>(kWidth) * kHeight * 4, 255);
        for (int y = 0; y < static_cast<int>(kHeight); ++y) {
            for (int x = 0; x < static_cast<int>(kWidth); ++x) {
                const int sx = x - shiftX, sy = y - shiftY;
                uint8_t* p = &rgba[(static_cast<size_t>(y) * kWidth + x) * 4];
                for (int c = 0; c < 3; ++c) {
                    p[c] = static_cast<uint8_t>(SceneValue(sx, sy, c) / 2 +
                                                Hash((sx + 4096) / 5, (sy + 4096) / 5, c + 9) * 120.0);
                }
            }
        }
        return rgba;
    };
    const auto a = busy(0, 0), b = busy(dx, dy), expected = busy(dx / 2, dy / 2);
    ComPtr<ID3D11Texture2D> texA, texB;
    ComPtr<ID3D11ShaderResourceView> srvA, srvB;
    if (!MakeRgb(device, a, kWidth, kHeight, texA, srvA) ||
        !MakeRgb(device, b, kWidth, kHeight, texB, srvB)) {
        Expect(false, L"Smooth mode: make test pictures");
        return;
    }
    FrameGenerator gen;
    gen.Init(device, context, vs, sampler);
    gen.OnNewFrame(texA.Get(), srvA.Get(), kWidth, kHeight, false);
    if (!gen.OnNewFrame(texB.Get(), srvB.Get(), kWidth, kHeight, true)) {
        Expect(false, L"Smooth mode: an in-between frame is drawn");
        return;
    }
    ComPtr<ID3D11Resource> mid;
    gen.InBetweenSrv()->GetResource(&mid);
    const auto got = ReadBack(device, context, mid.Get(), kWidth, kHeight);
    gen.Shutdown();
    if (got.empty()) {
        Expect(false, L"Smooth mode: read the in-between frame back");
        return;
    }

    // Pixels that match by chance, though the true halfway picture differs.
    const auto luma = [](const uint8_t* p) { return 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2]; };
    const auto apart = [](const uint8_t* p, const uint8_t* q) {
        return std::max({std::abs(p[0] - q[0]), std::abs(p[1] - q[1]), std::abs(p[2] - q[2])});
    };
    int chance = 0, specks = 0;
    for (UINT y = 40; y + 40 < kHeight; ++y) {
        for (UINT x = 40; x + 40 < kWidth; ++x) {
            const size_t i = (static_cast<size_t>(y) * kWidth + x) * 4;
            if (std::abs(luma(&a[i]) - luma(&b[i])) >= 1.9 || apart(&expected[i], &b[i]) <= 40) continue;
            ++chance;
            if (apart(&got[i], &expected[i]) > 40) ++specks;
        }
    }
    Note(L"Smooth mode: %d pixels match by chance, %d of them are specks.", chance, specks);
    Expect(chance > 500, L"Smooth mode: the busy picture has pixels that match by chance");
    Expect(specks * 10 < chance, L"Smooth mode: pixels that match by chance don't become specks");
}

// A small object moves its own way while the camera pans. Around it, each
// pixel must match either the true halfway picture or the newer real one
// (where Smooth mode wasn't sure and showed the real frame): no ghost, no
// tearing, not dragged along with the background.
double TestSmallObject(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11VertexShader* vs,
                       ID3D11SamplerState* sampler, int moveX, int moveY, int pan, bool fluid,
                       bool precise) {
    Note(L"Smooth mode (%s look%s), a small box moving %d, %d pixels while the picture pans %d:",
         fluid ? L"fluid" : L"clean", precise ? L", precise motion" : L", block motion only", moveX,
         moveY, pan);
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
    gen.SetPrecise(precise);
    ComPtr<ID3D11Texture2D> texA, texB;
    ComPtr<ID3D11ShaderResourceView> srvA, srvB;
    if (!MakeRgb(device, a, kWidth, kHeight, texA, srvA) ||
        !MakeRgb(device, b, kWidth, kHeight, texB, srvB)) {
        Expect(false, L"Smooth mode: make test pictures");
        return 1e9;
    }
    gen.OnNewFrame(texA.Get(), srvA.Get(), kWidth, kHeight, false);
    if (!gen.OnNewFrame(texB.Get(), srvB.Get(), kWidth, kHeight, true)) {
        Expect(false, L"Smooth mode: an in-between frame is drawn");
        return 1e9;
    }
    ComPtr<ID3D11Resource> mid;
    gen.InBetweenSrv()->GetResource(&mid);
    const auto got = ReadBack(device, context, mid.Get(), kWidth, kHeight);
    if (got.empty()) {
        Expect(false, L"Smooth mode: read the in-between frame back");
        return 1e9;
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
    return err;
}

// A character walks over a background that has been still for a while. The
// background just ahead of it was still long enough to count as HUD, but in
// the halfway picture the character must not have arrived there yet. Two
// pieces of HUD check the reason for that rule: still text with a little
// capture noise stays exact, and text that changes all at once shows the old
// or the new text, never a see-through double.
void TestFrontEdge(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11VertexShader* vs,
                   ID3D11SamplerState* sampler, int step, bool fluid) {
    Note(L"Smooth mode (%s look), a character walking %d pixels per frame, still camera:",
         fluid ? L"fluid" : L"clean", step);
    constexpr int kWide = 48, kTall = 96, kTop = 150, kFrames = 10;
    constexpr int kStillX = 420, kNewX = 520, kTextY = 40, kTextW = 72, kTextH = 24;
    const int start = step > 0 ? 120 : 460;
    const auto letters = [](int x, int y, int text) {
        return Hash(x / 4 + 50 + text * 100, y / 6 + 50, 20) > 0.5 ? 245 : 20;
    };
    // The picture with the character at `left`. The noise is at most 3
    // levels, which still counts as unchanged for the HUD history.
    const auto picture = [&](int left, int noise, int newText) {
        auto rgba = Scene(0, 0);
        for (int y = 0; y < static_cast<int>(kHeight); ++y) {
            for (int x = 0; x < static_cast<int>(kWidth); ++x) {
                uint8_t* p = &rgba[(static_cast<size_t>(y) * kWidth + x) * 4];
                if (x >= left && x < left + kWide && y >= kTop && y < kTop + kTall) {
                    const int v = SceneValue((x - left) * 2 + 900, y * 2 + 300, 0);
                    p[0] = static_cast<uint8_t>(110 + v / 2);
                    p[1] = static_cast<uint8_t>(v / 3);
                    p[2] = static_cast<uint8_t>(v / 4);
                }
                // The changing text sits on a flat panel, as in a dialogue box.
                if (x >= kNewX - 24 && x < kNewX + kTextW + 24 && y >= kTextY - 24 && y < kTextY + kTextH + 24) {
                    p[0] = 170;
                    p[1] = p[2] = 235;
                }
                if (y < kTextY || y >= kTextY + kTextH) continue;
                if (x >= kStillX && x < kStillX + kTextW) {
                    const int add = noise ? static_cast<int>(Hash(x + 7, y + 7, 30 + noise) * 3.99) : 0;
                    p[0] = p[1] = p[2] = static_cast<uint8_t>(letters(x - kStillX, y - kTextY, 0) + add);
                } else if (x >= kNewX && x < kNewX + kTextW) {
                    p[0] = p[1] = p[2] = static_cast<uint8_t>(letters(x - kNewX, y - kTextY, newText));
                }
            }
        }
        return rgba;
    };

    FrameGenerator gen;
    gen.Init(device, context, vs, sampler);
    gen.SetFluid(fluid);
    std::vector<uint8_t> older, newer;
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> srv;
    bool drew = false;
    for (int i = 0; i < kFrames; ++i) {
        const bool last = i == kFrames - 1;
        older = newer;
        newer = picture(start + i * step, i + 1, last ? 2 : 1);
        tex.Reset();
        srv.Reset();
        if (!MakeRgb(device, newer, kWidth, kHeight, tex, srv)) {
            Expect(false, L"Smooth mode: make test pictures");
            return;
        }
        drew = gen.OnNewFrame(tex.Get(), srv.Get(), kWidth, kHeight, last);
    }
    std::vector<uint8_t> got;
    if (drew) {
        ComPtr<ID3D11Resource> mid;
        gen.InBetweenSrv()->GetResource(&mid);
        got = ReadBack(device, context, mid.Get(), kWidth, kHeight);
    }
    gen.Shutdown();
    if (got.empty()) {
        Expect(false, L"Smooth mode: an in-between frame is drawn and read back");
        return;
    }

    const int before = start + (kFrames - 2) * step, middle = before + step / 2;
    const auto expected = picture(middle, 0, 2);
    const auto apart = [](const uint8_t* p, const uint8_t* q) {
        return std::max({std::abs(p[0] - q[0]), std::abs(p[1] - q[1]), std::abs(p[2] - q[2])});
    };
    // The strips the character's front and back edges cross between the two
    // real frames, without the corners.
    const int reach = std::abs(step);
    const auto strip = [&](const std::vector<uint8_t>& pic, bool front) {
        const int x0 = front == (step > 0) ? std::min(before, before + step) + kWide
                                           : std::min(before, before + step);
        double sum = 0.0;
        for (int y = kTop + 8; y < kTop + kTall - 8; ++y) {
            for (int x = x0; x < x0 + reach; ++x) {
                const size_t i = (static_cast<size_t>(y) * kWidth + x) * 4;
                sum += apart(&pic[i], &expected[i]);
            }
        }
        return sum / (static_cast<double>(reach) * (kTall - 16));
    };
    const double front = strip(got, true), back = strip(got, false);
    Note(L"Smooth mode: the front edge is %.1f levels from the halfway picture, the back edge %.1f "
         L"(the newer real frame: %.1f and %.1f).", front, back, strip(newer, true),
         strip(newer, false));

    int moved = 0, doubled = 0;
    for (int y = kTextY; y < kTextY + kTextH; ++y) {
        for (int x = 0; x < kTextW; ++x) {
            size_t i = (static_cast<size_t>(y) * kWidth + kStillX + x) * 4;
            moved += apart(&got[i], &newer[i]) > 0;
            i += static_cast<size_t>(kNewX - kStillX) * 4;
            doubled += std::min(apart(&got[i], &older[i]), apart(&got[i], &newer[i])) > 40;
        }
    }
    Note(L"Smooth mode: %d of %d still text pixels differ; %d changed text pixels show a double.",
         moved, kTextW * kTextH, doubled);
    // Copying the newer real frame there, as Smooth mode once did, scores 1.
    // The clean look still shows that frame where no guess fits, so it gains less.
    const double share = front / strip(newer, true);
    Expect(share < (fluid ? 0.5 : 0.95),
           L"Smooth mode: a character's front edge isn't simply the newer real frame's");
    Expect(moved == 0, L"Smooth mode: long-still text with a little noise stays exact");
    // The fluid look blends what it can't follow, so a few letters that match
    // the old text by chance can double for one frame.
    Expect(doubled <= (fluid ? kTextW * kTextH / 10 : 0),
           L"Smooth mode: text that just changed isn't a see-through double");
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

#include "restore_weights.inc"

// Restore's network on the CPU, straight from the trained weights, the way
// tools/restore/train.py defines it (edges repeat the outermost pixel).
// rgba: w x h; phase: the stretch's groups start at (offsetX, offsetY), or
// unknown. Returns RGB in 0..255.
std::vector<double> RestoreOnCpu(const std::vector<uint8_t>& rgba, int w, int h,
                                 const StretchInfo& stretch) {
    const bool known = stretch.period == 3;
    const size_t n = static_cast<size_t>(w) * h;
    std::vector<double> input(n * 9, 0.0);  // RGB, then y phase and x phase one-hot
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            double* in = &input[(static_cast<size_t>(y) * w + x) * 9];
            for (int c = 0; c < 3; ++c) in[c] = rgba[(static_cast<size_t>(y) * w + x) * 4 + c] / 255.0;
            if (known) {
                in[3 + (y + 3 - stretch.offsetY) % 3] = 1.0;
                in[6 + (x + 3 - stretch.offsetX) % 3] = 1.0;
            }
        }
    }
    // Layer 0 reads the input (9 channels); each later layer reads the CReLU
    // (positive part, then negative part) of the one before (8 channels).
    std::vector<std::vector<double>> layers;
    auto conv = [&](const std::vector<double>& src, int inCh, const float* weights,
                    const float* bias, bool crelu) {
        std::vector<double> out(n * 4, 0.0);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                double acc[4] = {bias[0], bias[1], bias[2], bias[3]};
                for (int dy = 0; dy < 3; ++dy) {
                    const int yy = std::clamp(y + dy - 1, 0, h - 1);
                    for (int dx = 0; dx < 3; ++dx) {
                        const int xx = std::clamp(x + dx - 1, 0, w - 1);
                        const size_t at = static_cast<size_t>(yy) * w + xx;
                        for (int i = 0; i < inCh; ++i) {
                            double v;
                            if (!crelu) {
                                v = src[at * 9 + i];
                            } else {
                                const double u = src[at * 4 + (i % 4)];
                                v = i < 4 ? std::max(u, 0.0) : std::max(-u, 0.0);
                            }
                            if (v == 0.0) continue;
                            const float* wr = weights + ((dy * 3 + dx) * inCh + i) * 4;
                            for (int o = 0; o < 4; ++o) acc[o] += v * wr[o];
                        }
                    }
                }
                for (int o = 0; o < 4; ++o) out[(static_cast<size_t>(y) * w + x) * 4 + o] = acc[o];
            }
        }
        return out;
    };
    layers.push_back(conv(input, 9, &kRestore_w0[0][0][0][0], kRestore_b0, false));
    const float* ws[5] = {&kRestore_w1[0][0][0][0], &kRestore_w2[0][0][0][0], &kRestore_w3[0][0][0][0],
                          &kRestore_w4[0][0][0][0], &kRestore_w5[0][0][0][0]};
    const float* bs[5] = {kRestore_b1, kRestore_b2, kRestore_b3, kRestore_b4, kRestore_b5};
    for (int l = 0; l < 5; ++l) layers.push_back(conv(layers.back(), 8, ws[l], bs[l], true));
    std::vector<double> out(n * 3);
    for (size_t i = 0; i < n; ++i) {
        double rgb[3];
        for (int c = 0; c < 3; ++c) {
            rgb[c] = input[i * 9 + c] + kRestore_bo[c];
            for (int k = 0; k < 6; ++k) rgb[c] += input[i * 9 + 3 + k] * kRestore_po[k][c];
        }
        for (size_t l = 0; l < layers.size(); ++l) {
            for (int k = 0; k < 8; ++k) {
                const double u = layers[l][i * 4 + (k % 4)];
                const double v = k < 4 ? std::max(u, 0.0) : std::max(-u, 0.0);
                for (int c = 0; c < 3; ++c) rgb[c] += v * kRestore_wo[l * 8 + k][c];
            }
        }
        for (int c = 0; c < 3; ++c) out[i * 3 + c] = std::clamp(rgb[c], 0.0, 1.0) * 255.0;
    }
    return out;
}

// Restore on a picture drawn at 640x360 and stretched by 1.5 to 960x540, the
// way the Switch stretches 720p to 1080p: the stretch must be found, and the
// GPU must give the same picture as the trained network run on the CPU. (How
// much it helps is measured on real Switch footage, see tools/restore.)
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
    // The GPU must match the network as trained, run on the CPU, edges included.
    const auto reference = RestoreOnCpu(stretched, sw, sh, found);
    double worst = 0.0, total = 0.0, change = 0.0, count = 0.0;
    for (int y = 0; y < sh; ++y) {
        for (int x = 0; x < sw; ++x) {
            const size_t i = static_cast<size_t>(y) * sw + x;
            for (int c = 0; c < 3; ++c) {
                const double d = std::abs(restored[i * 4 + c] - reference[i * 3 + c]);
                worst = std::max(worst, d);
                total += d;
                change += std::abs(static_cast<double>(restored[i * 4 + c]) - stretched[i * 4 + c]);
                count += 1.0;
            }
        }
    }
    Note(L"Restore: the GPU differs from the CPU reference by %.3f levels on average, %.1f at most; "
         L"it changed the picture by %.2f levels on average.",
         total / count, worst, change / count);
    Expect(worst <= 2.0, L"Restore: the GPU matches the trained network");
    Expect(change / count > 0.1 && change / count < 8.0,
           L"Restore: changes the picture, but only a little");
    restorer.Shutdown();
}

// Slanted bars and thin lines, averaged over each pixel.
std::vector<uint8_t> DrawBars(int width, int height) {
    auto scene = [](double u, double v) {
        double value = 105.0 + 45.0 * std::sin(5.0 * u + 3.0 * v);
        const double a = u * 31.0 + v * 9.0, b = u * 13.0 - v * 37.0;
        if (a - std::floor(a) < 0.3) value += 60.0;
        if (b - std::floor(b) < 0.12) value -= 55.0;
        return value;
    };
    std::vector<uint8_t> out(static_cast<size_t>(width) * height * 4, 255);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            double sum = 0.0;
            for (int s = 0; s < 9; ++s) {
                sum += scene((x + (s % 3 + 0.5) / 3.0) / width, (y + (s / 3 + 0.5) / 3.0) / height);
            }
            uint8_t* p = &out[(static_cast<size_t>(y) * width + x) * 4];
            p[0] = p[1] = p[2] = static_cast<uint8_t>(sum / 9.0 + 0.5);
        }
    }
    return out;
}

// That scene as a game would send it: drawn small and stretched twice.
std::vector<uint8_t> StretchedTwice(const StretchSizes& s, int width, int height) {
    return StretchRgba(StretchRgba(DrawBars(s.width, s.height), s.width, s.height, s.midWidth, s.midHeight),
                       s.midWidth, s.midHeight, width, height);
}

// Unstretch on a scene drawn at 1216x684, stretched to 1728x972, then to
// 1920x1080, with a HUD drawn at full size: the picture must get closer to
// the scene drawn at 1080p, and the HUD must stay as it was.
void TestUnstretch(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11VertexShader* vs,
                   ID3D11SamplerState* sampler, bool timing) {
    const int w = 1920, h = 1080;
    const StretchSizes sizes{1216, 684, 1728, 972};
    auto captured = StretchedTwice(sizes, w, h);
    const auto ideal = DrawBars(w, h);
    auto inHud = [](int x, int y) { return x >= 200 && x < 700 && y >= 800 && y < 1000; };
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (!inHud(x, y)) continue;
            uint8_t* p = &captured[(static_cast<size_t>(y) * w + x) * 4];
            p[0] = p[1] = p[2] = (x * 7 + y * 3) % 11 < 4 ? 235 : 30;
        }
    }

    ComPtr<ID3D11Texture2D> inTex, outTex;
    ComPtr<ID3D11ShaderResourceView> inSrv, outSrv;
    ComPtr<ID3D11RenderTargetView> outRtv;
    if (!MakeRgb(device, captured, w, h, inTex, inSrv) || !MakeRgb(device, {}, w, h, outTex, outSrv) ||
        FAILED(device->CreateRenderTargetView(outTex.Get(), nullptr, &outRtv))) {
        Expect(false, L"Unstretch: make test pictures");
        return;
    }
    Unstretcher unstretcher;
    unstretcher.Init(device, context, vs, sampler);
    const auto plan = MakeUnstretchPlan(sizes, w, h);
    const bool ran = unstretcher.Run(inSrv.Get(), w, h, plan, outRtv.Get());
    Expect(ran && !unstretcher.Failed(), L"Unstretch: shaders compile and the picture is sharpened");
    const auto got = ran ? ReadBack(device, context, outTex.Get(), w, h) : std::vector<uint8_t>();
    if (got.empty()) {
        Expect(false, L"Unstretch: read the picture back");
        return;
    }
    double before = 0.0, after = 0.0, hud = 0.0, world = 0.0, hudCount = 0.0;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t i = (static_cast<size_t>(y) * w + x) * 4;
            if (inHud(x, y)) {
                hud += std::abs(static_cast<int>(got[i]) - captured[i]);
                hudCount += 1.0;
                continue;
            }
            const double was = static_cast<double>(captured[i]) - ideal[i];
            const double now = static_cast<double>(got[i]) - ideal[i];
            before += was * was;
            after += now * now;
            world += 1.0;
        }
    }
    const double gain = 10.0 * std::log10(before / std::max(after, 1e-9));
    Note(L"Unstretch: %.2f dB closer to the scene drawn at 1080p; the HUD changed by %.3f levels on "
         L"average.", gain, hud / hudCount);
    Expect(gain > 1.0, L"Unstretch: closer to the scene drawn at 1080p");
    Expect(hud / hudCount < 0.5, L"Unstretch: a HUD drawn at full size stays as it was");
    if (timing) {
        std::vector<double> times;
        for (int i = 0; i < 400; ++i) {
            unstretcher.Run(inSrv.Get(), w, h, plan, outRtv.Get());
            context->Flush();
            Sleep(2);
            const double ms = unstretcher.RecentGpuMs();
            if (ms >= 0.0 && i >= 20) times.push_back(ms);
        }
        std::sort(times.begin(), times.end());
        if (!times.empty()) {
            // Anything else using the card adds to these, except to the fastest.
            Note(L"Unstretch: at 1920x1080 the graphics card takes %.2f ms a frame at best, %.2f ms in "
                 L"the middle, %.2f ms at most.", times.front(), times[times.size() / 2], times.back());
        }
    }
    unstretcher.Shutdown();
}

// Tilted tiles of three sizes, drawn small and stretched twice: enough hard
// edges for the sizes to be measured.
std::vector<uint8_t> TilesStretchedTwice(const StretchSizes& s, int width, int height) {
    std::vector<uint8_t> drawn(static_cast<size_t>(s.width) * s.height * 4, 255);
    const double cells[] = {29.0, 83.0, 190.0};
    for (int y = 0; y < s.height; ++y) {
        for (int x = 0; x < s.width; ++x) {
            const double u = (x + 0.5) / s.width * 16.0 / 9.0, v = (y + 0.5) / s.height;
            double value = 20.5;
            for (int k = 0; k < 3; ++k) {
                const double c = std::cos(0.4 + 0.9 * k), n = std::sin(0.4 + 0.9 * k);
                value += 65.0 * Hash(static_cast<int64_t>(std::floor((u * c + v * n) * cells[k] + 500.0)),
                                     static_cast<int64_t>(std::floor((v * c - u * n) * cells[k] + 500.0)), k);
            }
            uint8_t* p = &drawn[(static_cast<size_t>(y) * s.width + x) * 4];
            p[0] = p[1] = p[2] = static_cast<uint8_t>(value);
        }
    }
    return StretchRgba(StretchRgba(drawn, s.width, s.height, s.midWidth, s.midHeight), s.midWidth,
                       s.midHeight, width, height);
}

// A frame as a capture card delivers it, from a gray picture.
ComPtr<IMFSample> MakeSample(const std::vector<uint8_t>& rgba, FrameFormat& format) {
    format.subtype = MFVideoFormat_NV12;
    format.width = 1920;
    format.height = 1080;
    format.stride = 1920;
    const DWORD pixels = 1920 * 1080, length = pixels * 3 / 2;
    ComPtr<IMFSample> sample;
    ComPtr<IMFMediaBuffer> buffer;
    BYTE* data = nullptr;
    if (FAILED(MFCreateSample(&sample)) || FAILED(MFCreateMemoryBuffer(length, &buffer)) ||
        FAILED(buffer->Lock(&data, nullptr, nullptr))) {
        return nullptr;
    }
    for (DWORD i = 0; i < pixels; ++i) data[i] = rgba[static_cast<size_t>(i) * 4];
    memset(data + pixels, 128, pixels / 2);
    buffer->Unlock();
    if (FAILED(buffer->SetCurrentLength(length)) || FAILED(sample->AddBuffer(buffer.Get()))) return nullptr;
    return sample;
}

// The measuring thread, fed frames the way the picture's thread feeds it.
void TestStretchWatcher() {
    const StretchSizes first{1216, 684, 1728, 972}, second{1280, 720, 1728, 972};
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        Note(L"Unstretch: Media Foundation is missing here, so handing frames over was not tested.");
        return;
    }
    {
        FrameFormat format;
        const auto a = MakeSample(TilesStretchedTwice(first, 1920, 1080), format);
        const auto b = MakeSample(TilesStretchedTwice(second, 1920, 1080), format);
        StretchWatcher watcher;
        double longest = 0.0;
        // Offers a frame every few milliseconds until its size is found.
        auto waitFor = [&](IMFSample* sample, const StretchSizes& sizes) {
            LARGE_INTEGER began, now, frequency;
            QueryPerformanceFrequency(&frequency);
            QueryPerformanceCounter(&began);
            for (double ms = 0.0; ms < 30000.0;) {
                LARGE_INTEGER before;
                QueryPerformanceCounter(&before);
                watcher.Offer(sample, format);
                QueryPerformanceCounter(&now);
                const double perMs = 1000.0 / static_cast<double>(frequency.QuadPart);
                longest = std::max(longest, static_cast<double>(now.QuadPart - before.QuadPart) * perMs);
                ms = static_cast<double>(now.QuadPart - began.QuadPart) * perMs;
                const auto plan = watcher.Plan();
                if (plan && plan->sizes == sizes) return ms;
                Sleep(5);
            }
            return -1.0;
        };
        const double found = a && b ? waitFor(a.Get(), first) : -1.0;
        const double followed = found >= 0.0 ? waitFor(b.Get(), second) : -1.0;
        Note(L"Unstretch: first size found after %.0f ms, a new size after %.0f ms; handing a frame "
             L"over took %.2f ms at most.", found, followed, longest);
        Expect(found >= 0.0, L"Unstretch: the measuring thread finds the size of the frames it gets");
        Expect(followed >= 0.0, L"Unstretch: it follows the game to a new size");
        watcher.Reset();
        Expect(!watcher.Plan(), L"Unstretch: a new video format starts it over");
        watcher.Stop();
    }
    MFShutdown();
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

struct Gpu {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11SamplerState> sampler;
};

// The software GPU, or the PC's own graphics card.
bool StartGpu(bool hardware, Gpu& gpu) {
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    const HRESULT hr = D3D11CreateDevice(
        nullptr, hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1,
        D3D11_SDK_VERSION, &gpu.device, nullptr, &gpu.context);
    if (FAILED(hr)) {
        ConsolePrint(L"Could not start the graphics device: " + HrToString(hr) + L"\n");
        return false;
    }
    ComPtr<ID3DBlob> vsCode = CompileEmbedded("frame_gen.hlsl", "FullscreenVS", "vs_5_0");
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (!vsCode ||
        FAILED(gpu.device->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(),
                                              nullptr, &gpu.vs)) ||
        FAILED(gpu.device->CreateSamplerState(&sd, &gpu.sampler))) {
        ConsolePrint(L"Could not set up the basic shaders. See the log.\n");
        return false;
    }
    return true;
}

bool LoadPicture(const std::wstring& path, std::vector<uint8_t>& rgba, UINT& width, UINT& height) {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom)) ||
        FAILED(converter->GetSize(&width, &height)) || width == 0 || height == 0 || width > 1920 ||
        height > 1080) {
        return false;
    }
    rgba.resize(static_cast<size_t>(width) * height * 4);
    return SUCCEEDED(converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(rgba.size()),
                                           rgba.data()));
}

double MsSince(LONGLONG start) {
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(now.QuadPart - start) * 1000.0 / static_cast<double>(frequency.QuadPart);
}

int EnhancePicture(const std::wstring& in, const std::wstring& out, bool restore) {
    std::vector<uint8_t> rgba;
    UINT width = 0, height = 0;
    if (!LoadPicture(in, rgba, width, height)) {
        Note(L"Could not read a picture of at most 1920x1080 from %s", in.c_str());
        return 1;
    }
    std::vector<uint8_t> luma(static_cast<size_t>(width) * height);
    for (size_t i = 0; i < luma.size(); ++i) {
        luma[i] = static_cast<uint8_t>(0.2126 * rgba[i * 4] + 0.7152 * rgba[i * 4 + 1] +
                                       0.0722 * rgba[i * 4 + 2] + 0.5);
    }
    LARGE_INTEGER start;
    StretchSizes sizes;
    if (!restore) {
        // Three frames: the first find, the check, then following it.
        QueryPerformanceCounter(&start);
        StretchLines lines;
        SampleStretchLines(luma.data(), static_cast<int>(width), static_cast<int>(width),
                           static_cast<int>(height), 1, lines);
        const double sampleMs = MsSince(start.QuadPart);
        LiveStretchFinder finder;
        double ms[3] = {};
        for (double& took : ms) {
            QueryPerformanceCounter(&start);
            finder.Update(lines);
            took = MsSince(start.QuadPart);
        }
        sizes = finder.Current();
        Note(L"Copying lines took %.2f ms; measuring took %.0f, %.0f and %.0f ms on another thread's time.",
             sampleMs, ms[0], ms[1], ms[2]);
        if (!sizes.Known()) {
            Note(L"No two stretches found, so the picture would be left alone.");
            return 3;
        }
        Note(L"Drawn at %dx%d, stretched to %dx%d, then to %ux%u.", sizes.width, sizes.height,
             sizes.midWidth, sizes.midHeight, width, height);

        // As if the game had just changed to this size from a smaller one.
        StretchSizes other = sizes;
        other.height -= 31;
        other.width -= 55;
        finder.StartFrom(other);
        QueryPerformanceCounter(&start);
        const StretchSizes followed = finder.Update(lines);
        Note(L"Following from %dx%d took %.0f ms and gave %dx%d (%s).", other.width, other.height,
             MsSince(start.QuadPart), followed.width, followed.height,
             followed == sizes ? L"the same" : L"DIFFERENT");
    }

    Gpu gpu;
    ComPtr<ID3D11Texture2D> inTex, outTex;
    ComPtr<ID3D11ShaderResourceView> inSrv, outSrv;
    ComPtr<ID3D11RenderTargetView> outRtv;
    if (!StartGpu(true, gpu) || !MakeRgb(gpu.device.Get(), rgba, width, height, inTex, inSrv) ||
        !MakeRgb(gpu.device.Get(), {}, width, height, outTex, outSrv) ||
        FAILED(gpu.device->CreateRenderTargetView(outTex.Get(), nullptr, &outRtv))) {
        return 1;
    }
    Unstretcher unstretcher;
    Restorer restorer;
    bool ran = false;
    if (restore) {
        restorer.Init(gpu.device.Get(), gpu.context.Get(), gpu.vs.Get());
        const StretchInfo stretch = DetectStretch(luma.data(), static_cast<int>(width),
                                                  static_cast<int>(width), static_cast<int>(height), 1);
        ran = restorer.Run(inSrv.Get(), width, height, stretch, outRtv.Get());
    } else {
        unstretcher.Init(gpu.device.Get(), gpu.context.Get(), gpu.vs.Get(), gpu.sampler.Get());
        QueryPerformanceCounter(&start);
        const auto plan = MakeUnstretchPlan(sizes, static_cast<int>(width), static_cast<int>(height));
        Note(L"Working out the tables took %.0f ms, also on the other thread.", MsSince(start.QuadPart));
        ran = unstretcher.Run(inSrv.Get(), width, height, plan, outRtv.Get());
    }
    const auto got = ran ? ReadBack(gpu.device.Get(), gpu.context.Get(), outTex.Get(), width, height)
                         : std::vector<uint8_t>();
    unstretcher.Shutdown();
    restorer.Shutdown();
    if (got.empty()) return 1;
    std::vector<uint8_t> bgr(luma.size() * 3);
    double change = 0.0;
    size_t kept = 0;
    for (size_t i = 0; i < luma.size(); ++i) {
        for (size_t c = 0; c < 3; ++c) bgr[i * 3 + c] = got[i * 4 + 2 - c];
        const int d = std::abs(static_cast<int>(got[i * 4 + 1]) - rgba[i * 4 + 1]);
        change += d;
        kept += d == 0;
    }
    Note(L"Changed the picture by %.2f levels on average; %.0f%% of it is as captured.",
         change / static_cast<double>(luma.size()),
         100.0 * static_cast<double>(kept) / static_cast<double>(luma.size()));
    return WritePng(out, bgr, width, height) ? 0 : 1;
}

}  // namespace

int RunOnPicture(const std::wstring& in, const std::wstring& out, bool restore) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    const int code = EnhancePicture(in, out, restore);
    ConsolePrint(report);
    CoUninitialize();
    return code;
}

int RunSelfTest(bool onGpu) {
    Gpu gpu;
    if (!StartGpu(onGpu, gpu)) return 1;
    const auto& [device, context, vs, sampler] = gpu;

    Expect(CheckRendererShaders(), L"Renderer: the video shaders compile (NV12, YUY2, RGB)");
    TestSmoothMode(device.Get(), context.Get(), vs.Get(), sampler.Get(), 8, 0, true);
    TestSmoothMode(device.Get(), context.Get(), vs.Get(), sampler.Get(), -6, 10, false);
    TestSmoothMode(device.Get(), context.Get(), vs.Get(), sampler.Get(), 40, -16, false);
    TestSmoothMode(device.Get(), context.Get(), vs.Get(), sampler.Get(), 96, 24, false);
    TestSmoothMode(device.Get(), context.Get(), vs.Get(), sampler.Get(), 40, -16, false, false);
    TestSpecks(device.Get(), context.Get(), vs.Get(), sampler.Get(), 8, 0);
    TestSpecks(device.Get(), context.Get(), vs.Get(), sampler.Get(), -12, 6);
    for (bool fluid : {false, true}) {
        TestFrontEdge(device.Get(), context.Get(), vs.Get(), sampler.Get(), 12, fluid);
        TestFrontEdge(device.Get(), context.Get(), vs.Get(), sampler.Get(), -20, fluid);
        for (const auto& m : {std::array<int, 3>{16, 0, 4}, std::array<int, 3>{-12, 10, -6}}) {
            const double blocks = TestSmallObject(device.Get(), context.Get(), vs.Get(),
                                                  sampler.Get(), m[0], m[1], m[2], fluid, false);
            const double precise = TestSmallObject(device.Get(), context.Get(), vs.Get(),
                                                   sampler.Get(), m[0], m[1], m[2], fluid, true);
            Expect(precise <= blocks + 0.5,
                   L"Smooth mode: precise motion is not clearly worse around the box than block "
                   L"motion");
        }
    }
    TestRestore(device.Get(), context.Get(), vs.Get());
    TestUnstretch(device.Get(), context.Get(), vs.Get(), sampler.Get(), onGpu);
    TestStretchWatcher();
    TestFsr1(device.Get(), context.Get(), vs.Get(), sampler.Get());
    if (kCompiledShaderCount > 0) {  // 0 when the build could not compile them
        Expect(ShadersCompiledFromSource() == 0,
               L"Shaders: all come ready-made, so turning a feature on never makes the picture "
               L"wait for them");
    }

    report += failures ? L"Self-test FAILED.\n" : L"Self-test passed.\n";
    ConsolePrint(report);
    return failures ? 1 : 0;
}

}  // namespace lumo
