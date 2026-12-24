// LumoAnalyze: checks Lagless Lumo screenshots for a plain enlargement and,
// where it finds one, saves the smaller picture the game drew and a map of
// what doesn't fit (usually a HUD drawn at full size). Works on files only;
// it never touches the capture card or the viewer. See README.md here.
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "../../src/frame_gen_logic.h"
#include "../../src/native_grid.h"

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
using namespace lumo;

namespace {

constexpr UINT kMaxSide = 8192;
constexpr float kMapGain = 8.0f;  // makes small leftovers visible in the map

bool LoadBrightness(IWICImagingFactory* wic, const fs::path& path, GrayImage& out) {
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> bgr;
    UINT w = 0, h = 0;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(wic->CreateFormatConverter(&bgr)) ||
        FAILED(bgr->Initialize(frame.Get(), GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone,
                               nullptr, 0.0, WICBitmapPaletteTypeCustom)) ||
        FAILED(bgr->GetSize(&w, &h)) || w == 0 || h == 0 || w > kMaxSide || h > kMaxSide) {
        return false;
    }
    const UINT stride = (w * 3 + 3) & ~3u;
    std::vector<BYTE> pixels(static_cast<size_t>(stride) * h);
    if (FAILED(bgr->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()), pixels.data()))) {
        return false;
    }
    out = GrayImage(static_cast<int>(w), static_cast<int>(h));
    for (UINT y = 0; y < h; ++y) {
        const BYTE* p = &pixels[static_cast<size_t>(y) * stride];
        for (UINT x = 0; x < w; ++x, p += 3) {
            out.At(static_cast<int>(x), static_cast<int>(y)) =
                0.0722f * p[0] + 0.7152f * p[1] + 0.2126f * p[2];  // BT.709, as in the viewer
        }
    }
    return true;
}

std::vector<BYTE> ToBytes(const GrayImage& image) {
    std::vector<BYTE> bytes(image.values.size());
    std::transform(image.values.begin(), image.values.end(), bytes.begin(), [](float v) {
        return static_cast<BYTE>(std::lround(std::clamp(v, 0.0f, 255.0f)));
    });
    return bytes;
}

bool SaveGray(IWICImagingFactory* wic, const fs::path& path, const GrayImage& image) {
    std::vector<BYTE> bytes = ToBytes(image);
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat8bppGray;
    const UINT w = static_cast<UINT>(image.width), h = static_cast<UINT>(image.height);
    return SUCCEEDED(wic->CreateStream(&stream)) &&
           SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
           SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
           SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
           SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
           SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(w, h)) &&
           SUCCEEDED(frame->SetPixelFormat(&format)) &&
           IsEqualGUID(format, GUID_WICPixelFormat8bppGray) &&
           SUCCEEDED(frame->WritePixels(h, w, static_cast<UINT>(bytes.size()), bytes.data())) &&
           SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

bool IsPng(const fs::path& path) { return _wcsicmp(path.extension().c_str(), L".png") == 0; }

void Usage() {
    std::printf(
        "Checks screenshots for a plain enlargement, such as 720p stretched to 1080p,\n"
        "or for two in a row.\n\n"
        "  LumoAnalyze.exe <png or folder>... [--out <folder>]\n\n"
        "Use PNG screenshots from Lagless Lumo at the capture's full size, taken in\n"
        "NV12 or YUY2. With --out, saves the recovered picture and a map of what\n"
        "doesn't fit for each screenshot where a size was found.\n");
}

int Run(const std::vector<fs::path>& files, const fs::path& outDir) {
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic)))) {
        std::printf("Windows' image library could not start.\n");
        return 1;
    }
    int problems = 0;
    std::map<std::string, int> summary;
    for (const fs::path& file : files) {
        std::printf("%ls\n", file.filename().c_str());
        GrayImage captured;
        if (!LoadBrightness(wic.Get(), file, captured)) {
            std::printf("  could not read this file\n");
            ++problems;
            continue;
        }
        const GridReport r = FindNativeGrid(captured);
        const std::vector<BYTE> bytes = ToBytes(captured);
        const StretchInfo pattern =
            DetectStretch(bytes.data(), captured.width, static_cast<uint32_t>(captured.width),
                          static_cast<uint32_t>(captured.height), 1);
        std::string line = GridVerdictName(r.verdict);
        std::printf("  picture %dx%d: %s\n", captured.width, captured.height, line.c_str());
        const bool found =
            r.verdict == GridVerdict::Recoverable || r.verdict == GridVerdict::Uncertain;
        if (r.verdict != GridVerdict::TooFlat) {
            std::printf("  %s %dx%d, %s%s\n", found ? "drawn at" : "closest guess", r.model.width,
                        r.model.height, StretchFilterName(r.model.filter),
                        r.model.linearLight ? " in linear light" : "");
            if (r.model.Twice()) {
                std::printf("  stretched twice: to %dx%d, then to full size, %s\n", r.model.midWidth,
                            r.model.midHeight, StretchFilterName(r.model.outerFilter));
                std::printf("  the second stretch stands out %.2fx, %.2fx and explains %.0f%% of the detail\n",
                            r.midDipAcross, r.midDipDown, 100.0 * r.midShare);
            }
            std::printf("  leftover error %.2f across, %.2f down (levels); stands out %.1fx, %.1fx\n",
                        r.across.error, r.down.error, r.across.dip, r.down.dip);
            std::printf("  this filter %.2f, next best filter %.2f (both axes added)\n", r.bestError,
                        r.nextBestError);
        }
        std::printf("  viewer's pattern check: %s\n",
                    pattern.period == 0 ? "no repeat found"
                                        : ("repeats every " + std::to_string(pattern.period) +
                                           " pixels").c_str());
        // Noise can hide a real size in one scene, but the same guess in many
        // scenes still means something, so the summary counts guesses too.
        if (r.verdict != GridVerdict::TooFlat) {
            line += (found ? ", " : ", closest guess ") + std::to_string(r.model.width) + "x" +
                    std::to_string(r.model.height);
            if (r.model.Twice()) {
                line += " by way of " + std::to_string(r.model.midWidth) + "x" +
                        std::to_string(r.model.midHeight);
            }
        }
        ++summary[line];

        if (!found || outDir.empty()) continue;
        const GrayImage drawn = RecoverImage(captured, r.model);
        GrayImage map = EnlargeImage(drawn, r.model, captured.width, captured.height);
        for (size_t i = 0; i < map.values.size(); ++i) {
            map.values[i] = std::fabs(captured.values[i] - map.values[i]) * kMapGain;
        }
        const std::wstring stem = file.stem().wstring();
        if (!SaveGray(wic.Get(), outDir / (stem + L"-recovered.png"), drawn) ||
            !SaveGray(wic.Get(), outDir / (stem + L"-leftover.png"), map)) {
            std::printf("  could not save the pictures\n");
            ++problems;
        }
    }
    std::printf("\nSummary of %zu file(s)\n", files.size());
    for (const auto& entry : summary) std::printf("  %d x %s\n", entry.second, entry.first.c_str());
    return problems == 0 ? 0 : 1;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    std::vector<fs::path> files;
    fs::path outDir;
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--help" || arg == L"-h") {
            Usage();
            return 0;
        }
        if (arg == L"--out") {
            if (++i >= argc) {
                std::printf("--out needs a folder.\n");
                return 2;
            }
            outDir = argv[i];
            continue;
        }
        std::error_code error;
        if (fs::is_directory(arg, error)) {
            std::vector<fs::path> inside;
            for (fs::directory_iterator it(arg, error), end; !error && it != end; it.increment(error)) {
                if (IsPng(it->path())) inside.push_back(it->path());
            }
            std::sort(inside.begin(), inside.end());
            files.insert(files.end(), inside.begin(), inside.end());
        } else {
            files.push_back(arg);
        }
    }
    if (files.empty()) {
        Usage();
        return 2;
    }
    if (!outDir.empty()) {
        std::error_code error;
        fs::create_directories(outDir, error);
        if (!fs::is_directory(outDir, error)) {
            std::printf("Could not make the output folder.\n");
            return 2;
        }
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    const int result = Run(files, outDir);
    CoUninitialize();
    return result;
}
