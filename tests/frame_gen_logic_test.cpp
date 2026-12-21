// Tests for Smooth mode's decisions (repeat detection and pacing). Plain C++
// with no Windows parts, so they run on any computer:
//   ctest --test-dir build -C Release
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "../src/frame_gen_logic.h"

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

constexpr double kSlot = 1000.0 / 60.0;

// A 64x64 brightness plane with a bright square at (x, y), plus optional noise.
std::vector<uint8_t> Plane(int squareX, int squareY, int noise = 0, unsigned seed = 1) {
    std::vector<uint8_t> p(64 * 64);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            int v = 40 + x / 2;  // a gentle ramp, like a sky
            if (x >= squareX && x < squareX + 16 && y >= squareY && y < squareY + 16) v = 220;
            if (noise) {
                seed = seed * 1103515245u + 12345u;
                v += static_cast<int>((seed >> 16) % (2 * noise + 1)) - noise;
            }
            p[static_cast<size_t>(y) * 64 + x] = static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v);
        }
    }
    return p;
}

LumaGrid Grid(const std::vector<uint8_t>& plane, uint32_t bytesPerPixel = 1) {
    LumaGrid g;
    const uint32_t width = 64;
    SampleLumaGrid(plane.data(), static_cast<std::ptrdiff_t>(width * bytesPerPixel), width, 64,
                   bytesPerPixel, g);
    return g;
}

void TestGridSize() {
    const auto g = Grid(Plane(0, 0));
    CHECK(g.width == 16 && g.height == 16 && g.values.size() == 256);
}

void TestYuy2SamplesBrightness() {
    // YUY2 rows hold Y U Y V: brightness on even bytes, colour on odd ones.
    std::vector<uint8_t> yuy2(64 * 2 * 64, 0);
    for (size_t i = 0; i < yuy2.size(); ++i) yuy2[i] = (i % 2 == 0) ? 100 : 200;
    const auto g = Grid(yuy2, 2);
    bool allBrightness = !g.values.empty();
    for (uint8_t v : g.values) allBrightness = allBrightness && v == 100;
    CHECK(allBrightness);
}

void TestRepeatDetection() {
    const auto a = Grid(Plane(10, 10));
    CHECK(IsRepeat(CompareLuma(a, Grid(Plane(10, 10)))));         // exact copy
    // A capture card's noise of a level either way is still a repeat.
    CHECK(IsRepeat(CompareLuma(a, Grid(Plane(10, 10, 1, 7)))));
    CHECK(!IsSceneCut(CompareLuma(a, Grid(Plane(10, 10, 1, 7)))));
    // So is one sample that jumped a long way.
    {
        auto spiked = Grid(Plane(10, 10));
        spiked.values[40] = static_cast<uint8_t>(spiked.values[40] + 60);
        CHECK(IsRepeat(CompareLuma(a, spiked)));
    }
    CHECK(!IsRepeat(CompareLuma(a, Grid(Plane(14, 10)))));        // moved 4 pixels
    CHECK(!IsRepeat(CompareLuma(a, Grid(Plane(11, 10)))));        // moved 1 pixel
    CHECK(!IsSceneCut(CompareLuma(a, Grid(Plane(14, 10)))));
}

void TestSceneCut() {
    LumaGrid dark;
    dark.width = dark.height = 16;
    dark.values.assign(256, 10);
    LumaGrid bright = dark;
    bright.values.assign(256, 200);
    CHECK(IsSceneCut(CompareLuma(dark, bright)));
    CHECK(!IsRepeat(CompareLuma(dark, bright)));
}

void TestMismatchedGridsAreNotRepeats() {
    LumaGrid a = Grid(Plane(0, 0));
    LumaGrid b;
    CHECK(!CompareLuma(a, b).valid);
    CHECK(!IsRepeat(CompareLuma(a, b)));
}

// Feeds a pattern of new (1) and repeat (0) captures at 60 Hz and returns
// the actions.
std::vector<SmoothAction> Run(SmoothPacer& pacer, const std::vector<int>& pattern,
                              double start = 0.0) {
    std::vector<SmoothAction> out;
    for (size_t i = 0; i < pattern.size(); ++i) {
        out.push_back(pacer.OnCapture(pattern[i] != 0, false, start + kSlot * i));
    }
    return out;
}

void Test30FpsGetsInBetweenFrames() {
    SmoothPacer pacer;
    std::vector<int> pattern;
    for (int i = 0; i < 40; ++i) pattern.push_back(i % 2 == 0 ? 1 : 0);
    const auto actions = Run(pacer, pattern);
    int inBetween = 0;
    for (size_t i = 0; i < actions.size(); ++i) {
        if (actions[i] == SmoothAction::ShowInBetween) {
            ++inBetween;
            CHECK(pattern[i] == 1);  // only ever on a new frame
        }
    }
    // The first frames only teach the pattern; after that every new frame
    // gets an in-between frame.
    CHECK(inBetween >= 16);
    CHECK(actions[38] == SmoothAction::ShowInBetween);
    CHECK(actions[39] == SmoothAction::ShowCapture);  // the real frame, one capture later
}

void TestRealFrameWaitsExactlyOneCapture() {
    SmoothPacer pacer;
    std::vector<int> pattern;
    for (int i = 0; i < 20; ++i) pattern.push_back(i % 2 == 0 ? 1 : 0);
    Run(pacer, pattern);
    CHECK(pacer.OnCapture(true, false, kSlot * 20) == SmoothAction::ShowInBetween);
    CHECK(pacer.Holding());
    CHECK(std::fabs(pacer.HeldSinceMs() - kSlot * 20) < 1e-9);
    CHECK(pacer.OnCapture(false, false, kSlot * 21) == SmoothAction::ShowCapture);
    CHECK(!pacer.Holding());
}

void Test60FpsIsLeftAlone() {
    SmoothPacer pacer;
    const auto actions = Run(pacer, std::vector<int>(60, 1));
    for (SmoothAction a : actions) CHECK(a == SmoothAction::ShowCapture);
}

void Test20FpsIsLeftAlone() {
    SmoothPacer pacer;
    std::vector<int> pattern;
    for (int i = 0; i < 60; ++i) pattern.push_back(i % 3 == 0 ? 1 : 0);
    for (SmoothAction a : Run(pacer, pattern)) CHECK(a == SmoothAction::ShowCapture);
}

void TestBrokenPatternStopsAtOnce() {
    SmoothPacer pacer;
    std::vector<int> pattern;
    for (int i = 0; i < 20; ++i) pattern.push_back(i % 2 == 0 ? 1 : 0);
    Run(pacer, pattern);
    CHECK(pacer.OnCapture(true, false, kSlot * 20) == SmoothAction::ShowInBetween);
    // Instead of the repeat, a new frame arrives: show it, drop the wait.
    CHECK(pacer.OnCapture(true, false, kSlot * 21) == SmoothAction::ShowCapture);
    CHECK(!pacer.Holding());
    // One break is forgiven: the next new frame after a repeat is smoothed.
    CHECK(pacer.Locked());
    CHECK(pacer.OnCapture(false, false, kSlot * 22) == SmoothAction::ShowCapture);
    CHECK(pacer.OnCapture(true, false, kSlot * 23) == SmoothAction::ShowInBetween);
    CHECK(pacer.OnCapture(false, false, kSlot * 24) == SmoothAction::ShowCapture);
}

void TestTwoBreaksUnlock() {
    SmoothPacer pacer;
    std::vector<int> pattern;
    for (int i = 0; i < 20; ++i) pattern.push_back(i % 2 == 0 ? 1 : 0);
    Run(pacer, pattern);
    CHECK(pacer.Locked());
    // Two repeats in a row, then two new frames in a row: two breaks.
    CHECK(pacer.OnCapture(false, false, kSlot * 20) == SmoothAction::ShowCapture);
    CHECK(pacer.OnCapture(true, false, kSlot * 21) == SmoothAction::ShowCapture);  // gap 50 ms
    CHECK(pacer.OnCapture(true, false, kSlot * 22) == SmoothAction::ShowCapture);
    CHECK(!pacer.Locked());
    // Frames show as they come until the pattern is steady again.
    CHECK(pacer.OnCapture(false, false, kSlot * 23) == SmoothAction::ShowCapture);
    CHECK(pacer.OnCapture(true, false, kSlot * 24) == SmoothAction::ShowCapture);
    // Six steady captures lock it again.
    for (int i = 25; i < 30; ++i) pacer.OnCapture(i % 2 == 0, false, kSlot * i);
    CHECK(pacer.OnCapture(true, false, kSlot * 30) == SmoothAction::ShowInBetween);
}

void TestSceneCutShowsAtOnce() {
    SmoothPacer pacer;
    std::vector<int> pattern;
    for (int i = 0; i < 20; ++i) pattern.push_back(i % 2 == 0 ? 1 : 0);
    Run(pacer, pattern);
    CHECK(pacer.OnCapture(true, true, kSlot * 20) == SmoothAction::ShowCapture);
    CHECK(!pacer.Holding());
}

void TestStallShowsAtOnce() {
    SmoothPacer pacer;
    std::vector<int> pattern;
    for (int i = 0; i < 20; ++i) pattern.push_back(i % 2 == 0 ? 1 : 0);
    Run(pacer, pattern);
    // The next new frame comes 100 ms late: no in-between frame over a gap.
    CHECK(pacer.OnCapture(true, false, kSlot * 18 + 100.0) == SmoothAction::ShowCapture);
}

void TestReleaseAndReset() {
    SmoothPacer pacer;
    std::vector<int> pattern;
    for (int i = 0; i < 20; ++i) pattern.push_back(i % 2 == 0 ? 1 : 0);
    Run(pacer, pattern);
    CHECK(pacer.OnCapture(true, false, kSlot * 20) == SmoothAction::ShowInBetween);
    pacer.Release();
    CHECK(!pacer.Holding());
    pacer.Reset();
    CHECK(!pacer.Steady30());
    CHECK(!pacer.Locked());
}

}  // namespace

int main() {
    TestGridSize();
    TestYuy2SamplesBrightness();
    TestRepeatDetection();
    TestSceneCut();
    TestMismatchedGridsAreNotRepeats();
    Test30FpsGetsInBetweenFrames();
    TestRealFrameWaitsExactlyOneCapture();
    Test60FpsIsLeftAlone();
    Test20FpsIsLeftAlone();
    TestBrokenPatternStopsAtOnce();
    TestTwoBreaksUnlock();
    TestSceneCutShowsAtOnce();
    TestStallShowsAtOnce();
    TestReleaseAndReset();
    if (failures) {
        std::printf("%d check(s) failed.\n", failures);
        return EXIT_FAILURE;
    }
    std::printf("All Smooth mode logic tests passed.\n");
    return EXIT_SUCCESS;
}
