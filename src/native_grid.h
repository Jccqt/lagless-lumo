// Finds the size a game drew its picture at before the console enlarged it,
// and solves for that smaller picture. Used by the offline analyzer in
// tools/analyze; the live viewer doesn't use it. Plain C++ with no Windows
// parts, so it can be tested anywhere.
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
    LineStretch(int low, int high, StretchFilter filter);
    // Two stretches in a row, inner first. inner must end at outer's low size.
    LineStretch(const LineStretch& inner, const LineStretch& outer);
    int Low() const { return low_; }
    void Enlarge(const double* low, double* high) const;
    // The line that, enlarged again, comes closest to high.
    void Recover(const double* high, double* low) const;

private:
    void Factor();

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

}  // namespace lumo
