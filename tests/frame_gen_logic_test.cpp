// Tests for Smooth mode's decisions (repeat detection and pacing). Plain C++
// with no Windows parts, so they run on any computer:
//   ctest --test-dir build -C Release
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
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

// ---- Even timing -------------------------------------------------------------

// The rhythm of a 17-second Digimon Story Time Stranger recording (Switch 1,
// December 2026), one character per 60 Hz capture. Only the timing is kept:
// N a new picture, u only a small part changed, . a repeat.
const char kRecordedRhythm[] =
    "NN.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.NuN.N.N.N.N.N.N.N.N.N"
    ".N.N.N.N.N.N.N.N.N.N.N.N.uuuuuuN.N.N.N.NuN.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N..N."
    "N.N..N.NuNuuNuN.N.N.uN.N.N.N.N..N.N.N.N.N.N..N.N.N.N.N.N..N.N.N.N.N.N.N.N..NN.N."
    "N.N.N..N.N..N.N.N..N.N.N..N.N.N..N.N.N..N.N.N..N.N.N.N..N.N.N..N.N..N.N.N.N.N.N."
    "N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N..N.N.N.N.N.N.N.N.N.N.N.NN.N.N.N.N..N.N"
    ".N.N.N.N..N.NuNuNuNuuNuNuN.N.N.N.N.N..N.N.N.N.N.N.N.N.N.N.N..N.N.N.N.N.N..N.N.N."
    "N.N.N.N..N.N.N.N.N..N..N.N..N..N.N..N..N.N..N..N.N..N..N.N..N..N.N..N.N..N..N.N."
    ".N.N..N..N.N..N..N.N.N.N.N.N.N.N.N.N..N.N.N.N.N.NuNuNuNuNNNuuuuuuN.N..N..NN.uuuu"
    "uuN.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.N.NN..N.N.NN.N.N.N...............N......N.N."
    "N.N..N.N.N.N.NuuNuN.NuN.N..N.N.N.N..N.N.N.N..N.N.N.N..N.N.N.N..N.N.N..N.N.N..N.N"
    ".N.N..N.N.N..N.N.N..N.N.N.N..N.N.N.N.N.NuN..N.N.N.N.N..N.N.N..N.N..N..N..N..N..N"
    "..N.N..N..N..N..N..NuuN.N..N.uN..N..N.N..N..N..N..N..N.N..N..N..N..N.N.uN..N.NuN"
    "NuNuNuNuNuuNuNuN.N.N.N.N.N..N.N.N.N.N.N.N.N.N.N.N.N";

LumaDiff DiffFor(char c) {
    LumaDiff d;
    d.valid = true;
    if (c == 'N') {
        d.mean = 10.0;
        d.changedFraction = 0.5;
    } else if (c == 'u') {
        d.mean = 0.5;
        d.changedFraction = 0.05;
    }
    return d;
}

struct Result {
    int pictures = 0;   // the game's new pictures
    int inBetween = 0;  // in-between frames made
    int useful = 0;     // of those, the real frame got its slot right after
    int skipped = 0;    // of those, another picture came first and took it
};

bool AskIsNew(SmoothPacer&, const LumaDiff& d) { return !IsRepeat(d); }
bool AskIsNew(EvenPacer& pacer, const LumaDiff& d) { return pacer.IsNew(d); }

// Plays a rhythm the way the render loop does. slotMs: time between captures.
// jitterMs: how far each arrival may be off, either way.
template <typename Pacer>
Result Play(Pacer& pacer, const std::string& rhythm, double slotMs = kSlot, double jitterMs = 0.0) {
    Result r;
    unsigned seed = 5;
    for (size_t i = 0; i < rhythm.size(); ++i) {
        seed = seed * 1103515245u + 12345u;
        const double jitter = jitterMs * (static_cast<double>((seed >> 16) & 1023u) / 511.5 - 1.0);
        const LumaDiff diff = DiffFor(rhythm[i]);
        const bool wasHolding = pacer.Holding();
        const bool isNew = AskIsNew(pacer, diff);
        const SmoothAction action = pacer.OnCapture(isNew, false, slotMs * i + jitter);
        if (rhythm[i] == 'N') ++r.pictures;
        if (wasHolding) ++(isNew ? r.skipped : r.useful);
        if (action == SmoothAction::ShowInBetween) {
            ++r.inBetween;
            CHECK(isNew && pacer.Holding());
        } else {
            CHECK(!pacer.Holding());  // a real frame never waits a second capture
        }
    }
    return r;
}

std::string Repeat(const std::string& part, size_t length) {
    std::string s;
    while (s.size() < length) s += part;
    s.resize(length);
    return s;
}

void TestEvenTimingOnRecordedRhythm() {
    SmoothPacer steady;
    EvenPacer even, jittery;
    const Result before = Play(steady, kRecordedRhythm);
    const Result after = Play(even, kRecordedRhythm);
    const Result shaky = Play(jittery, kRecordedRhythm, kSlot, 4.0);
    std::printf("Recorded rhythm, %d pictures. Steady timing: %d useful in-between frames, %d "
                "skipped real frames. Even timing: %d and %d. Even timing with 4 ms of jitter: %d "
                "and %d.\n",
                after.pictures, before.useful, before.skipped, after.useful, after.skipped,
                shaky.useful, shaky.skipped);
    CHECK(after.pictures > 400);
    CHECK(after.useful * 100 >= after.pictures * 85);
    CHECK(after.useful * 10 >= before.useful * 15);
    CHECK(after.skipped <= 10);
    CHECK(shaky.useful * 100 >= shaky.pictures * 85);
}

void TestEvenTimingCovers20To30() {
    for (const char* part : {"N.", "N..", "N.N..", "N..N..N."}) {
        EvenPacer pacer;
        const Result r = Play(pacer, Repeat(part, 600));
        CHECK(r.useful >= r.pictures - 4);  // the first few teach it the pace
        CHECK(r.skipped == 0);
    }
}

void TestEvenTimingLeavesFasterGamesAlone() {
    for (const char* part : {"N", "NN.", "NNN.", "NNNN.", "NNNNNNNNN.", "N..N"}) {
        EvenPacer pacer;
        CHECK(Play(pacer, Repeat(part, 600)).inBetween == 0);
    }
    // 60 fps dropping 15% of its frames at random can look like 30 for a
    // moment. Over many runs, fewer than 1 real frame in 500 gives way.
    int skipped = 0, pictures = 0;
    for (unsigned run = 1; run <= 20; ++run) {
        std::string drops;
        unsigned seed = run * 7919u;
        for (int i = 0; i < 3000; ++i) {
            seed = seed * 1103515245u + 12345u;
            drops += (seed >> 16) % 100 < 15 ? '.' : 'N';
        }
        EvenPacer pacer;
        const Result r = Play(pacer, drops);
        skipped += r.skipped;
        pictures += r.pictures;
    }
    std::printf("60 fps with 15%% random drops: %d of %d real frames gave way.\n", skipped, pictures);
    CHECK(skipped * 500 < pictures);
}

void TestEvenTimingLeavesSlowerGamesAlone() {
    EvenPacer pacer;
    CHECK(Play(pacer, Repeat("N...", 600)).inBetween == 0);  // 15 fps: too far apart to guess
}

void TestEvenTimingNeedsASixtyHzCard() {
    EvenPacer at120, at30, slowAt30;
    CHECK(Play(at120, Repeat("N...", 600), kSlot / 2).inBetween == 0);
    CHECK(Play(at30, Repeat("N", 300), kSlot * 2).inBetween == 0);
    CHECK(Play(slowAt30, Repeat("N.", 300), kSlot * 2).inBetween == 0);
}

void TestEvenTimingSwitchesWithTheGame() {
    // 30 fps, then 60, then 30 again. At most two real frames give way at
    // the change, and 60 fps is never held.
    EvenPacer pacer;
    const Result r = Play(pacer, Repeat("N.", 120) + Repeat("N", 120) + Repeat("N.", 120));
    CHECK(r.skipped <= 2);
    CHECK(r.useful >= 110 && r.inBetween <= 120);
}

void TestEvenTimingIgnoresAnAnimatedIcon() {
    // A 30 fps world with an icon that moves in every capture.
    EvenPacer even;
    SmoothPacer steady;
    const std::string rhythm = Repeat("Nu", 600);
    CHECK(Play(even, rhythm).useful >= 290);
    CHECK(Play(steady, rhythm).inBetween == 0);
    // Only the icon moves, 60 times a second: soon it counts as the picture.
    EvenPacer pacer;
    Play(pacer, "N");
    int isNew = 0;
    for (int i = 0; i < 20; ++i) isNew += pacer.IsNew(DiffFor('u')) ? 0 : 1;
    CHECK(isNew <= 7);
}

void TestEvenTimingShowsCutsAndStallsAtOnce() {
    EvenPacer pacer;
    Play(pacer, Repeat("N.", 20));
    CHECK(pacer.Locked());
    CHECK(pacer.OnCapture(true, true, kSlot * 20) == SmoothAction::ShowCapture);
    CHECK(!pacer.Holding());
    pacer.OnCapture(false, false, kSlot * 21);
    CHECK(pacer.OnCapture(true, false, kSlot * 22) == SmoothAction::ShowInBetween);
    CHECK(pacer.Holding() && std::fabs(pacer.HeldSinceMs() - kSlot * 22) < 1e-9);
    // Another new picture before the slot: it shows, and nothing waits.
    CHECK(pacer.OnCapture(true, false, kSlot * 23) == SmoothAction::ShowCapture);
    CHECK(!pacer.Holding());
    // Nothing new for half a second: shown at once, then it learns again.
    CHECK(pacer.OnCapture(true, false, kSlot * 53) == SmoothAction::ShowCapture);
    CHECK(!pacer.Locked());
}

void TestEvenTimingTellsTurnsFromCuts() {
    const auto change = [](double mean, double fraction) {
        LumaDiff d;
        d.valid = true;
        d.mean = mean;
        d.changedFraction = fraction;
        return d;
    };
    EvenPacer pacer;
    // Calm play, then a cut: it stands out.
    for (int i = 0; i < 5; ++i) CHECK(pacer.IsNew(change(12.0, 0.4)) && !pacer.IsCut());
    CHECK(pacer.IsNew(change(60.0, 0.95)) && pacer.IsCut());
    // Calm play, then a turn that speeds up past the cut limit and stays there.
    pacer.Reset();
    for (double mean : {12.0, 20.0, 31.0, 41.0, 47.0, 54.0, 46.0, 42.0, 40.0}) {
        CHECK(pacer.IsNew(change(mean, 0.75)) && !pacer.IsCut());
    }
    // The first picture of all, and a repeat, are not cuts.
    pacer.Reset();
    CHECK(pacer.IsNew(LumaDiff{}) && !pacer.IsCut());
    CHECK(!pacer.IsNew(change(0.0, 0.0)) && !pacer.IsCut());
}

void TestEvenTimingReleaseAndReset() {
    EvenPacer pacer;
    Play(pacer, Repeat("N.", 20));
    CHECK(pacer.OnCapture(true, false, kSlot * 20) == SmoothAction::ShowInBetween);
    pacer.Release();
    CHECK(!pacer.Holding() && pacer.Locked());
    pacer.Reset();
    CHECK(!pacer.Locked());
}

}  // namespace

// A picture with detail at every scale: smooth blobs (13-pixel cells, so no
// pattern repeats every 2 to 6 pixels) plus fine noise, w x h.
std::vector<uint8_t> Detailed(uint32_t w, uint32_t h) {
    std::vector<uint8_t> p(static_cast<size_t>(w) * h);
    unsigned seed = 7;
    const uint32_t cw = w / 13 + 2, ch = h / 13 + 2;
    std::vector<double> coarse(static_cast<size_t>(cw) * ch);
    for (double& c : coarse) {
        seed = seed * 1103515245u + 12345u;
        c = static_cast<double>((seed >> 16) % 160);
    }
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            seed = seed * 1103515245u + 12345u;
            const int fine = static_cast<int>((seed >> 16) % 61) - 30;
            const uint32_t cx = x / 13, cy = y / 13;
            const double tx = (x % 13) / 13.0, ty = (y % 13) / 13.0;
            const double c = (coarse[cy * cw + cx] * (1 - tx) + coarse[cy * cw + cx + 1] * tx) * (1 - ty) +
                             (coarse[(cy + 1) * cw + cx] * (1 - tx) + coarse[(cy + 1) * cw + cx + 1] * tx) * ty;
            const int v = 40 + static_cast<int>(c) + fine;
            p[static_cast<size_t>(y) * w + x] = static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v);
        }
    }
    return p;
}

// Stretches src (sw x sh) to dw x dh with bilinear filtering, pixel centres
// lined up the usual way; shift moves the output by whole pixels.
std::vector<uint8_t> Stretch(const std::vector<uint8_t>& src, int sw, int sh, int dw, int dh,
                             int shift = 0) {
    std::vector<uint8_t> out(static_cast<size_t>(dw) * dh);
    for (int y = 0; y < dh; ++y) {
        for (int x = 0; x < dw; ++x) {
            const double fx = (x + shift + 0.5) * sw / dw - 0.5, fy = (y + shift + 0.5) * sh / dh - 0.5;
            const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
            const double tx = fx - x0, ty = fy - y0;
            auto at = [&](int xx, int yy) {
                xx = xx < 0 ? 0 : xx >= sw ? sw - 1 : xx;
                yy = yy < 0 ? 0 : yy >= sh ? sh - 1 : yy;
                return static_cast<double>(src[static_cast<size_t>(yy) * sw + xx]);
            };
            const double v = (at(x0, y0) * (1 - tx) + at(x0 + 1, y0) * tx) * (1 - ty) +
                             (at(x0, y0 + 1) * (1 - tx) + at(x0 + 1, y0 + 1) * tx) * ty;
            out[static_cast<size_t>(y) * dw + x] = static_cast<uint8_t>(v + 0.5);
        }
    }
    return out;
}

void TestStretchDetection() {
    const auto native = Detailed(1920, 1080);
    CHECK(DetectStretch(native.data(), 1920, 1920, 1080, 1).period == 0);

    const auto from720 = Stretch(Detailed(1280, 720), 1280, 720, 1920, 1080);
    const StretchInfo s = DetectStretch(from720.data(), 1920, 1920, 1080, 1);
    CHECK(s.period == 3 && s.offsetX == 0 && s.offsetY == 0);

    // The same stretch one pixel further along: the groups start elsewhere.
    const auto shifted = Stretch(Detailed(1280, 720), 1280, 720, 1920, 1080, 1);
    const StretchInfo t = DetectStretch(shifted.data(), 1920, 1920, 1080, 1);
    CHECK(t.period == 3 && t.offsetX == 2 && t.offsetY == 2);

    const auto from810 = Stretch(Detailed(1440, 810), 1440, 810, 1920, 1080);
    CHECK(DetectStretch(from810.data(), 1920, 1920, 1080, 1).period == 4);

    // A black screen says nothing.
    const std::vector<uint8_t> black(1920 * 1080, 16);
    CHECK(DetectStretch(black.data(), 1920, 1920, 1080, 1).period == 0);
}

void TestStretchTrackerNeedsAMajority() {
    StretchTracker tracker;
    StretchInfo s720;
    s720.period = 3;
    StretchInfo none;
    bool changed = false;
    for (int i = 0; i < StretchTracker::kWindow - 1; ++i) changed = tracker.Add(s720) || changed;
    CHECK(!changed && tracker.Current().period == 0);  // not enough frames yet
    CHECK(tracker.Add(s720) && tracker.Current().period == 3);
    // A couple of odd frames (a dark scene) don't change it.
    CHECK(!tracker.Add(none) && !tracker.Add(none) && tracker.Current().period == 3);
    for (int i = 0; i < StretchTracker::kWindow; ++i) tracker.Add(none);
    CHECK(tracker.Current().period == 0);
}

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
    TestEvenTimingOnRecordedRhythm();
    TestEvenTimingCovers20To30();
    TestEvenTimingLeavesFasterGamesAlone();
    TestEvenTimingLeavesSlowerGamesAlone();
    TestEvenTimingNeedsASixtyHzCard();
    TestEvenTimingSwitchesWithTheGame();
    TestEvenTimingIgnoresAnAnimatedIcon();
    TestEvenTimingShowsCutsAndStallsAtOnce();
    TestEvenTimingTellsTurnsFromCuts();
    TestEvenTimingReleaseAndReset();
    TestStretchDetection();
    TestStretchTrackerNeedsAMajority();
    if (failures) {
        std::printf("%d check(s) failed.\n", failures);
        return EXIT_FAILURE;
    }
    std::printf("All Smooth mode logic tests passed.\n");
    return EXIT_SUCCESS;
}
