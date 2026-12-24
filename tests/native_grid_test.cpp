// Tests for the stretch analyzer's math on made-up pictures with a known
// answer. The enlargement here is written separately from the one being
// tested, so a mistake in one can't hide in the other.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "../src/native_grid.h"

using namespace lumo;

namespace {

int failures = 0;

void Check(bool ok, const char* what, int line) {
    if (!ok) {
        std::printf("FAIL line %d: %s\n", line, what);
        ++failures;
    }
}
#define CHECK(x) Check((x), #x, __LINE__)

constexpr int kWidth = 960, kHeight = 1080;

// A made-up scene: tilted boxes, thin lines, ripples and a soft backdrop.
class Scene {
public:
    Scene() {
        std::mt19937 rng(20261222);
        auto random = [&] { return static_cast<double>(rng()) / 4294967296.0; };
        for (int i = 0; i < 150; ++i) {
            const bool line = i >= 80;
            const double angle = random() * 3.14159;
            shapes_.push_back({random(), random(), line ? 0.05 + 0.2 * random() : 0.01 + 0.06 * random(),
                               line ? 0.0008 + 0.002 * random() : 0.01 + 0.06 * random(),
                               std::cos(angle), std::sin(angle), 25.0 + 205.0 * random()});
        }
    }
    double At(double x, double y) const {
        double v = 110 + 40 * std::sin(5 * x + 3 * y);
        if (x > 0.5) v += 14 * std::sin(6.28318 * (90 * x + 50 * y));
        if (y > 0.6) v += 12 * std::sin(6.28318 * (120 * y - 40 * x));
        for (const Shape& s : shapes_) {
            const double u = (x - s.x) * s.c + (y - s.y) * s.s, w = (y - s.y) * s.c - (x - s.x) * s.s;
            if (std::fabs(u) < s.halfLength && std::fabs(w) < s.halfWidth) v = s.level;
        }
        return v;
    }

private:
    struct Shape {
        double x, y, halfLength, halfWidth, c, s, level;
    };
    std::vector<Shape> shapes_;
};

GrayImage Draw(int width, int height, int samples = 1) {
    static const Scene scene;
    GrayImage out(width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            double sum = 0.0;
            for (int j = 0; j < samples; ++j) {
                for (int i = 0; i < samples; ++i) {
                    sum += scene.At((x + (i + 0.5) / samples) / width, (y + (j + 0.5) / samples) / height);
                }
            }
            out.At(x, y) = static_cast<float>(sum / (samples * samples));
        }
    }
    return out;
}

double Kernel(StretchFilter f, double x) {
    x = std::fabs(x);
    if (f == StretchFilter::Bilinear) return x < 1 ? 1 - x : 0;
    if (f == StretchFilter::Lanczos3) {
        if (x < 1e-9) return 1;
        const double p = 3.14159265358979 * x;
        return x < 3 ? 3 * std::sin(p) * std::sin(p / 3) / (p * p) : 0;
    }
    if (f == StretchFilter::CatmullRom) {
        return x < 1 ? 1.5 * x * x * x - 2.5 * x * x + 1 : x < 2 ? -0.5 * x * x * x + 2.5 * x * x - 4 * x + 2 : 0;
    }
    return x < 1 ? (7 * x * x * x - 12 * x * x + 16.0 / 3) / 6
                 : x < 2 ? (-7.0 / 3 * x * x * x + 12 * x * x - 20 * x + 32.0 / 3) / 6 : 0;
}

// What the console does: enlarge, one axis after the other.
GrayImage Console(const GrayImage& in, StretchFilter f, bool linear = false, int width = kWidth,
                  int height = kHeight) {
    auto to = [&](double v) { return linear ? std::pow(v / 255, 2.2) : v; };
    auto from = [&](double v) { return linear ? 255 * std::pow(std::max(v, 0.0), 1 / 2.2) : v; };
    std::vector<double> mid(static_cast<size_t>(width) * in.height);
    for (int x = 0; x < width; ++x) {
        const double c = (x + 0.5) * in.width / width - 0.5;
        for (int y = 0; y < in.height; ++y) {
            double sum = 0, total = 0;
            for (int j = static_cast<int>(c) - 4; j <= static_cast<int>(c) + 5; ++j) {
                const double w = Kernel(f, c - j);
                sum += w * to(in.At(std::clamp(j, 0, in.width - 1), y));
                total += w;
            }
            mid[static_cast<size_t>(y) * width + x] = sum / total;
        }
    }
    GrayImage out(width, height);
    for (int y = 0; y < height; ++y) {
        const double c = (y + 0.5) * in.height / height - 0.5;
        for (int x = 0; x < width; ++x) {
            double sum = 0, total = 0;
            for (int j = static_cast<int>(c) - 4; j <= static_cast<int>(c) + 5; ++j) {
                const double w = Kernel(f, c - j);
                sum += w * mid[static_cast<size_t>(std::clamp(j, 0, in.height - 1)) * width + x];
                total += w;
            }
            out.At(x, y) = static_cast<float>(from(sum / total));
        }
    }
    return out;
}

// What the card adds: a little noise, then rounding to whole levels.
GrayImage Capture(GrayImage image, double noise = 0.5) {
    std::mt19937 rng(7);
    for (float& v : image.values) {
        const double a = (rng() + 1.0) / 4294967297.0, b = rng() / 4294967296.0;
        const double n = std::sqrt(-2 * std::log(a)) * std::cos(6.28318530718 * b);
        v = static_cast<float>(std::clamp(std::round(v + noise * n), 0.0, 255.0));
    }
    return image;
}

double Psnr(const GrayImage& a, const GrayImage& b) {
    double sum = 0.0;
    for (size_t i = 0; i < a.values.size(); ++i) {
        const double d = a.values[i] - b.values[i];
        sum += d * d;
    }
    return 10 * std::log10(255.0 * 255.0 / std::max(sum / a.values.size(), 1e-12));
}

void Print(const char* name, const GridReport& r) {
    std::printf("%-26s %-27s %4dx%-4d %-11s %-6s error %.2f/%.2f dip %.1f/%.1f next %.2f\n", name,
                GridVerdictName(r.verdict), r.model.width, r.model.height,
                StretchFilterName(r.model.filter), r.model.linearLight ? "linear" : "", r.across.error,
                r.down.error, r.across.dip, r.down.dip, r.nextBestError);
}

void TestFindsAndRecovers(bool bilinear) {
    struct Case {
        const char* name;
        int height;
        StretchFilter filter;
        bool linear;
    };
    const Case cases[] = {
        {"720 bilinear", 720, StretchFilter::Bilinear, false},
        {"774 bilinear", 774, StretchFilter::Bilinear, false},
        {"810 bilinear", 810, StretchFilter::Bilinear, false},
        {"900 bilinear", 900, StretchFilter::Bilinear, false},
        {"720 Catmull-Rom", 720, StretchFilter::CatmullRom, false},
        {"900 Catmull-Rom", 900, StretchFilter::CatmullRom, false},
        {"720 Mitchell", 720, StretchFilter::Mitchell, false},
        {"720 Lanczos-3", 720, StretchFilter::Lanczos3, false},
        {"720 bilinear linear light", 720, StretchFilter::Bilinear, true},
    };
    for (const Case& c : cases) {
        if ((c.filter == StretchFilter::Bilinear && !c.linear) != bilinear) continue;
        const GrayImage drawn = Draw(c.height * kWidth / kHeight, c.height);
        const GrayImage captured = Capture(Console(drawn, c.filter, c.linear));
        const GridReport r = FindNativeGrid(captured);
        Print(c.name, r);
        CHECK(r.verdict == GridVerdict::Recoverable);
        CHECK(r.model.width == drawn.width && r.model.height == drawn.height);
        CHECK(r.model.filter == c.filter && r.model.linearLight == c.linear);
        if (r.model.width != drawn.width || r.model.height != drawn.height) continue;
        const double psnr = Psnr(RecoverImage(captured, r.model), drawn);
        std::printf("%-26s recovered at %.1f dB\n", "", psnr);
        CHECK(psnr >= 45.0);
    }
}

// What Final Fantasy Resonance does: the world to 90%, rounded to whole
// levels, then to full size, with a sharp HUD on top.
GrayImage ConsoleTwice(const GrayImage& drawn, int midWidth, int midHeight, bool hud) {
    GrayImage mid = Console(drawn, StretchFilter::Bilinear, false, midWidth, midHeight);
    for (float& v : mid.values) v = std::round(v);
    GrayImage out = Console(mid, StretchFilter::Bilinear);
    for (int y = 860; hud && y < 1040; ++y) {
        for (int x = 60; x < 700; ++x) out.At(x, y) = (x * 7 + y * 3) % 11 < 4 ? 235.0f : 30.0f;
    }
    return out;
}

void TestTwoStretches(int height, int midHeight, bool hud) {
    const int midWidth = midHeight * kWidth / kHeight;
    const GrayImage drawn = Draw(height * kWidth / kHeight, height);
    const GrayImage captured = Capture(ConsoleTwice(drawn, midWidth, midHeight, hud));
    const GridReport r = FindNativeGrid(captured);
    const std::string name = std::to_string(height) + " to " + std::to_string(midHeight) +
                             (hud ? " with a HUD" : "");
    Print(name.c_str(), r);
    std::printf("%-26s by way of %dx%d, dip %.2f/%.2f, share %.2f\n", "", r.model.midWidth,
                r.model.midHeight, r.midDipAcross, r.midDipDown, r.midShare);
    CHECK(r.verdict == GridVerdict::Recoverable);
    CHECK(r.model.width == drawn.width && r.model.height == drawn.height);
    CHECK(r.model.midWidth == midWidth && r.model.midHeight == midHeight);
    CHECK(r.model.filter == StretchFilter::Bilinear && r.model.outerFilter == StretchFilter::Bilinear);
    if (hud || r.model.width != drawn.width || r.model.height != drawn.height) return;
    // Undoing both stretches has to beat undoing only the second one.
    const double both = Psnr(RecoverImage(captured, r.model), drawn);
    StretchModel one = r.model;
    one.midWidth = one.midHeight = 0;
    const double single = Psnr(RecoverImage(captured, one), drawn);
    std::printf("%-26s both undone %.1f dB, treated as one stretch %.1f dB\n", "", both, single);
    CHECK(both >= 35.0);
    CHECK(both > single + 3.0);
}

void TestNativeIsNotStretched() {
    for (int samples : {1, 3}) {
        const GridReport r = FindNativeGrid(Capture(Draw(kWidth, kHeight, samples)));
        Print(samples == 1 ? "native, jagged" : "native, smooth", r);
        CHECK(r.verdict == GridVerdict::NotFound);
    }
}

void TestFlatPicture() {
    GrayImage dark(kWidth, kHeight);
    std::fill(dark.values.begin(), dark.values.end(), 16.0f);
    CHECK(FindNativeGrid(dark).verdict == GridVerdict::TooFlat);
}

void TestNoiseAndWrongFilter() {
    const GrayImage drawn = Draw(640, 720);
    const GrayImage clean = Console(drawn, StretchFilter::Bilinear);
    const GridReport noisy = FindNativeGrid(Capture(clean, 1.5));
    Print("720 bilinear, more noise", noisy);
    CHECK(noisy.model.width == 640 && noisy.model.height == 720);

    const GrayImage captured = Capture(clean);
    const double right = Psnr(RecoverImage(captured, {640, 720, StretchFilter::Bilinear, false}), drawn);
    const double wrong = Psnr(RecoverImage(captured, {640, 720, StretchFilter::CatmullRom, false}), drawn);
    std::printf("right filter %.1f dB, wrong filter %.1f dB\n", right, wrong);
    CHECK(right > wrong + 6.0);
}

// A HUD drawn at full size over an enlarged world must not hide the
// world's size, and must stand out in the leftover error.
void TestHud() {
    GrayImage picture = Console(Draw(640, 720), StretchFilter::Bilinear);
    auto inHud = [](int x, int y) { return y >= 900 && y < 1040 && x >= 60 && x < 700; };
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            if (inHud(x, y)) picture.At(x, y) = (x * 7 + y * 3) % 11 < 4 ? 235.0f : 30.0f;
        }
    }
    const GrayImage captured = Capture(picture);
    const GridReport r = FindNativeGrid(captured);
    Print("720 bilinear with a HUD", r);
    CHECK(r.verdict == GridVerdict::Recoverable);
    CHECK(r.model.width == 640 && r.model.height == 720);
    if (r.model.width == 0) return;

    const GrayImage again = EnlargeImage(RecoverImage(captured, r.model), r.model, kWidth, kHeight);
    double hud = 0, world = 0;
    int hudCount = 0, worldCount = 0;
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            const double e = std::fabs(captured.At(x, y) - again.At(x, y));
            if (inHud(x, y)) hud += e, ++hudCount;
            else if (y < 860) world += e, ++worldCount;
        }
    }
    std::printf("leftover error: HUD %.2f, world %.2f levels\n", hud / hudCount, world / worldCount);
    CHECK(hud / hudCount > 10.0 * (world / worldCount));
}

StretchLines Lines(const GrayImage& captured) {
    std::vector<uint8_t> bytes(captured.values.size());
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<uint8_t>(captured.values[i]);
    StretchLines lines;
    SampleStretchLines(bytes.data(), kWidth, kWidth, kHeight, 1, lines);
    return lines;
}

// What Unstretch sees while a game changes its size during play.
void TestLive() {
    auto game = [](int height) {
        return Lines(Capture(ConsoleTwice(Draw(height * kWidth / kHeight, height), 864, 972, true)));
    };
    const StretchLines at684 = game(684), at720 = game(720);
    StretchLines dark = at684;
    std::fill(dark.rows.begin(), dark.rows.end(), static_cast<uint8_t>(16));
    std::fill(dark.columns.begin(), dark.columns.end(), static_cast<uint8_t>(16));
    const StretchLines native = Lines(Capture(Draw(kWidth, kHeight, 3)));

    LiveStretchFinder finder;
    CHECK(!finder.Update(at684).Known());  // once could be chance
    CHECK((finder.Update(at684) == StretchSizes{608, 684, 864, 972}));
    CHECK((finder.Update(at684) == StretchSizes{608, 684, 864, 972}));
    CHECK((finder.Update(at720) == StretchSizes{640, 720, 864, 972}));  // follows at once
    CHECK((finder.Update(dark) == StretchSizes{640, 720, 864, 972}));   // a dark moment
    CHECK((finder.Update(at684) == StretchSizes{608, 684, 864, 972}));

    // A change too big for the first look, which only tries sizes nearby.
    CHECK((finder.Update(game(560)) == StretchSizes{497, 560, 864, 972}));
    CHECK((finder.Update(at684) == StretchSizes{608, 684, 864, 972}));

    // The width alone changed, as the finder sees it: it must not stay.
    finder.StartFrom({576, 684, 864, 972});
    CHECK((finder.Update(at684) == StretchSizes{608, 684, 864, 972}));
    // Quick looks alone bring a known game back after a menu.
    LiveStretchFinder back;
    back.StartFrom({608, 684, 864, 972});
    for (int i = 0; i < 40 && back.Current().Known(); ++i) back.Update(native);
    CHECK(!back.Current().Known());
    CHECK(back.HasHint());
    CHECK(!back.Update(native, false).Known());
    CHECK(back.FoundNothing());
    CHECK((back.Update(at684, false) == StretchSizes{608, 684, 864, 972}));

    LiveStretchFinder other;
    for (int i = 0; i < 3; ++i) CHECK(!other.Update(native).Known());
    CHECK(other.FoundNothing());
}

// The tables the graphics card uses must do the same as the full solve.
void TestTables() {
    for (const auto& t : {RecoverTable(684, 972, 1080), EnlargeTable(684, 972, 1080)}) {
        CHECK(t.first.size() == static_cast<size_t>(t.out));
        for (int i = 0; i < t.out; ++i) {
            CHECK(t.first[i] >= 0);
            double sum = 0.0;
            for (int k = 0; k < t.taps; ++k) {
                const float w = t.weights[static_cast<size_t>(i) * t.taps + k];
                sum += w;
                if (w != 0.0f) CHECK(t.first[i] + k < t.in);
            }
            CHECK(std::fabs(sum - 1.0) < 1e-4);
        }
    }
    const ResizeTable up = EnlargeTable(684, 972, 1080), back = RecoverTable(684, 972, 1080);
    std::vector<double> drawn(684), high(1080);
    for (int i = 0; i < 684; ++i) drawn[i] = 110 + 70 * std::sin(i * 0.9) + ((i / 9) % 2 ? 30 : 0);
    auto apply = [](const ResizeTable& t, const std::vector<double>& in) {
        std::vector<double> out(static_cast<size_t>(t.out));
        for (int i = 0; i < t.out; ++i) {
            for (int k = 0; k < t.taps; ++k) {
                const float w = t.weights[static_cast<size_t>(i) * t.taps + k];
                if (w != 0.0f) out[i] += w * in[t.first[i] + k];
            }
        }
        return out;
    };
    const std::vector<double> again = apply(back, apply(up, drawn));
    double total = 0.0;
    for (int i = 0; i < 684; ++i) total += std::fabs(again[i] - drawn[i]);
    std::printf("tables: a stretched line comes back within %.2f levels on average\n", total / 684);
    CHECK(total / 684 < 4.0);
}

}  // namespace

// Runs every group, or only the one named, so ctest can run them side by side.
int main(int argc, char** argv) {
    const std::string only = argc > 1 ? argv[1] : "";
    int ran = 0;
    auto group = [&](const char* name) { return (only.empty() || only == name) && ++ran > 0; };
    if (group("bilinear")) TestFindsAndRecovers(true);
    if (group("filters")) TestFindsAndRecovers(false);
    if (group("native")) {
        TestNativeIsNotStretched();
        TestFlatPicture();
    }
    // The sizes measured in Final Fantasy Resonance, one group each.
    if (group("twice-584")) TestTwoStretches(584, 972, false);
    if (group("twice-684")) TestTwoStretches(684, 972, false);
    if (group("twice-778")) TestTwoStretches(778, 972, false);
    // Both stretches take away 180 lines, so their patterns line up.
    if (group("twice-720")) TestTwoStretches(720, 900, false);
    if (group("twice-hud")) TestTwoStretches(684, 972, true);
    if (group("live")) {
        TestTables();
        TestLive();
    }
    if (group("overlay")) {
        TestNoiseAndWrongFilter();
        TestHud();
    }
    if (ran == 0) {
        std::printf("Unknown test group: %s\n", only.c_str());
        return 2;
    }
    if (failures == 0) std::printf("All native grid tests passed.\n");
    return failures == 0 ? 0 : 1;
}
