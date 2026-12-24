// Finds the size a game drew its picture at before the console enlarged it,
// and solves for that smaller picture. Used by the offline analyzer in
// tools/analyze and, on a background thread, by Unstretch (unstretch.h).
// Plain C++ with no Windows parts, so it can be tested anywhere.
//
// An enlargement with a fixed filter is a set of linear equations y = U x:
// y is the captured line, x the line the game drew, U the filter's weights.
// There are more captured pixels than drawn ones, so least squares gives x
// back: (U'U + lambda I) x = U'y. U'U is banded, so solving a line takes a
// few operations per pixel.
//
// Some games stretch twice: the world to one size, then that to the full
// picture. Two fixed filters in a row are still one set of linear equations,
// y = U2 U1 x, so the same solve undoes both at once.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace lumo {

enum class StretchFilter { Bilinear, CatmullRom, Mitchell, Lanczos3 };
constexpr int kStretchFilterCount = 4;
const char* StretchFilterName(StretchFilter filter);

// Brightness in 8-bit levels (0 to 255), kept as floats.
struct GrayImage {
    int width = 0, height = 0;
    std::vector<float> values;

    GrayImage() = default;
    GrayImage(int w, int h) : width(w), height(h), values(static_cast<size_t>(w) * h) {}
    float& At(int x, int y) { return values[static_cast<size_t>(y) * width + x]; }
    float At(int x, int y) const { return values[static_cast<size_t>(y) * width + x]; }
};

// One line enlarged from low to high pixels. Pixel edges line up at both
// ends, as they do when a GPU draws a texture over the whole screen.
class LineStretch {
public:
    // solvable: false skips the work only Recover needs, for a stretch that is
    // just a step of another one.
    LineStretch(int low, int high, StretchFilter filter, bool solvable = true);
    // Two stretches in a row, inner first. inner must end at outer's low size.
    // A larger lambda gives a slightly softer result with less grain.
    LineStretch(const LineStretch& inner, const LineStretch& outer, double lambda = kExactLambda);
    static constexpr double kExactLambda = 1e-4;
    int Low() const { return low_; }
    void Enlarge(const double* low, double* high) const;
    // The line that, enlarged again, comes closest to high.
    void Recover(const double* high, double* low) const;
    int Taps() const { return taps_; }
    int First(int high) const { return first_[high]; }
    double TapWeight(int high, int tap) const {
        return weights_[static_cast<size_t>(high) * taps_ + tap];
    }

private:
    void Factor(double lambda);

    int low_, high_, taps_;
    std::vector<int> first_;       // per captured pixel: the first drawn pixel it reads
    std::vector<double> weights_;  // per captured pixel: taps_ weights
    std::vector<double> factor_;   // U'U + lambda I as L D L', taps_ values per row
};

struct StretchModel {
    int width = 0, height = 0;  // the size the game drew at
    StretchFilter filter = StretchFilter::Bilinear;
    bool linearLight = false;   // enlarged in linear light instead of on the stored values
    // The size in between, for a game that stretches twice. 0 means one stretch.
    int midWidth = 0, midHeight = 0;
    StretchFilter outerFilter = StretchFilter::Bilinear;  // from the size in between to full size

    bool Twice() const { return midWidth > 0 && midHeight > 0; }
};

GrayImage RecoverImage(const GrayImage& captured, const StretchModel& model);
GrayImage EnlargeImage(const GrayImage& drawn, const StretchModel& model, int width, int height);

enum class GridVerdict {
    TooFlat,      // not enough detail to tell (a dark or empty scene)
    NotFound,     // no smaller size stands out: native, or not a plain stretch
    Uncertain,    // a size stands out, but the model doesn't explain the picture well
    Recoverable,  // one size and filter explain the picture down to capture noise
};
const char* GridVerdictName(GridVerdict verdict);

struct GridFit {
    int low = 0;         // the size found, or 0
    double error = 0.0;  // what the model can't explain, in levels, adjusted for its size
    double dip = 0.0;    // how many times lower that is than at nearby sizes
};

struct GridReport {
    GridVerdict verdict = GridVerdict::TooFlat;
    GridFit across, down;       // the width and height are found separately
    // Only when the model has two stretches: how far the size in between
    // stands out, and the share of the detail that stretch explains. The rest
    // is usually a HUD drawn at full size.
    double midDipAcross = 0.0, midDipDown = 0.0, midShare = 0.0;
    StretchModel model;         // valid for Uncertain and Recoverable
    double nextBestError = 0.0;  // the best other filter, both axes added
    double bestError = 0.0;      // the chosen filter, both axes added
};

// Tries every size from half to 96% of the picture's, on lines spread over it.
// If one stretch doesn't explain the picture, looks for two in a row.
GridReport FindNativeGrid(const GrayImage& captured);

// --- For the live picture ---

// The sizes of a picture stretched twice: drawn, then in between.
struct StretchSizes {
    int width = 0, height = 0;
    int midWidth = 0, midHeight = 0;
    bool Known() const { return height > 0; }
    bool operator==(const StretchSizes& o) const {
        return width == o.width && height == o.height && midWidth == o.midWidth &&
               midHeight == o.midHeight;
    }
    bool operator!=(const StretchSizes& o) const { return !(*this == o); }
};

// A few lines of one frame's brightness: enough to find the sizes, and small
// enough to copy without holding up the picture.
struct StretchLines {
    int width = 0, height = 0;
    int rowCount = 0, columnCount = 0;
    std::vector<uint8_t> rows, columns;
};
// step: bytes from one brightness value to the next (NV12 1, YUY2 2).
void SampleStretchLines(const uint8_t* plane, std::ptrdiff_t pitch, int width, int height, int step,
                        StretchLines& out);

// Follows the sizes from frame to frame. The first find takes a second or two
// of work and has to repeat before it counts. After that the size in between
// is known, so a new drawn size is found on a few busy lines first and then
// confirmed on all of them, which is much quicker.
class LiveStretchFinder {
public:
    // cancel, if given, makes a running Update return early.
    explicit LiveStretchFinder(const std::atomic<bool>* cancel = nullptr) : cancel_(cancel) {}
    // everything: also run the long search when the quick checks find nothing.
    const StretchSizes& Update(const StretchLines& lines, bool everything = true);
    const StretchSizes& Current() const { return current_; }
    // Whether the last Update looked for a first size and found none.
    bool FoundNothing() const { return foundNothing_; }
    // Whether the sizes in use fit the last frame that had enough detail.
    bool Fits() const { return current_.Known() && misses_ == 0; }
    // Whether a size in between is known, so that looking again is quick.
    bool HasHint() const { return midHint_ > 0; }
    // Carries on from sizes known already. For tests and tools.
    void StartFrom(const StretchSizes& sizes);
    void Reset();

private:
    const std::atomic<bool>* cancel_;
    StretchSizes current_;
    int midHint_ = 0;  // the last size in between seen, tried first
    int misses_ = 0;
    bool foundNothing_ = false;
};

// One axis of a resize as a table: each output pixel is a weighted sum of
// taps input pixels in a row, starting at first.
struct ResizeTable {
    int in = 0, out = 0, taps = 0;
    std::vector<int> first;
    std::vector<float> weights;
};
constexpr int kRecoverTaps = 13;
constexpr int kEnlargeTaps = 4;
// The drawn picture from the captured one, and the captured one back from it.
ResizeTable RecoverTable(int drawn, int mid, int full);
ResizeTable EnlargeTable(int drawn, int mid, int full);

}  // namespace lumo
