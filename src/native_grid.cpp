#include "native_grid.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>

namespace lumo {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kLambda = 1e-4;  // keeps the solve steady where two pixels are hard to tell apart
constexpr double kGamma = 2.2;

constexpr int kLines = 48;            // lines measured along each axis
constexpr int kTile = 32;             // pixels per measured piece of a line
// Mean |second difference| a piece needs, in levels: about one clear edge.
// Capture noise alone gives about 1. Smooth areas fit any size, so counting
// them would hide the right one.
constexpr double kTileDetail = 4.0;
constexpr size_t kMinTiles = 24;
constexpr double kDipToReport = 2.0;
constexpr double kDipToTrust = 3.0;
constexpr double kErrorToTrust = 1.6;  // levels; noise of 0.5 levels plus rounding gives about 0.5

double Cubic(double x, double b, double c) {
    x = std::fabs(x);
    if (x < 1.0) {
        return ((12 - 9 * b - 6 * c) * x * x * x + (-18 + 12 * b + 6 * c) * x * x + 6 - 2 * b) / 6;
    }
    if (x < 2.0) {
        return ((-b - 6 * c) * x * x * x + (6 * b + 30 * c) * x * x + (-12 * b - 48 * c) * x +
                8 * b + 24 * c) / 6;
    }
    return 0.0;
}

double Sinc(double x) { return x == 0.0 ? 1.0 : std::sin(kPi * x) / (kPi * x); }

int Reach(StretchFilter filter) {
    switch (filter) {
        case StretchFilter::Bilinear: return 1;
        case StretchFilter::Lanczos3: return 3;
        default: return 2;
    }
}

double Weight(StretchFilter filter, double x) {
    switch (filter) {
        case StretchFilter::Bilinear: return std::max(0.0, 1.0 - std::fabs(x));
        case StretchFilter::CatmullRom: return Cubic(x, 0.0, 0.5);
        case StretchFilter::Mitchell: return Cubic(x, 1.0 / 3.0, 1.0 / 3.0);
        case StretchFilter::Lanczos3: return std::fabs(x) < 3.0 ? Sinc(x) * Sinc(x / 3.0) : 0.0;
    }
    return 0.0;
}

double ToLinear(double v) { return 255.0 * std::pow(std::max(v, 0.0) / 255.0, kGamma); }
double FromLinear(double v) { return 255.0 * std::pow(std::max(v, 0.0) / 255.0, 1.0 / kGamma); }

double Median(std::vector<double>& v) {
    const auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}

// Lines along one axis, and the pieces of them with enough detail to judge.
class AxisProbe {
public:
    AxisProbe(const GrayImage& image, bool down) : length_(down ? image.height : image.width) {
        const int across = down ? image.width : image.height;
        const int count = std::min(kLines, across);
        for (int i = 0; i < count; ++i) {
            const int at = static_cast<int>((i + 0.5) * across / count);
            std::vector<double> line(static_cast<size_t>(length_));
            for (int p = 0; p < length_; ++p) line[p] = down ? image.At(at, p) : image.At(p, at);
            for (int start = kTile; start + 2 * kTile <= length_; start += kTile) {
                double detail = 0.0;
                for (int p = start; p < start + kTile; ++p) {
                    detail += std::fabs(line[p - 1] - 2.0 * line[p] + line[p + 1]);
                }
                if (detail / kTile >= kTileDetail) tiles_.push_back({i, start});
            }
            lines_.push_back(std::move(line));
        }
    }

    int Length() const { return length_; }
    bool TooFlat() const { return tiles_.size() < kMinTiles; }

    // The median error over the pieces, so a HUD drawn at full size can't
    // hide the world's size as long as it covers less than half of them.
    // A model with more unknowns soaks up more of the noise, whatever the
    // picture; dividing by sqrt(1 - low / high) takes that advantage away.
    double Error(int low, StretchFilter filter, bool linearLight) const {
        const LineStretch stretch(low, length_, filter);
        std::vector<double> input(length_), drawn(low), again(length_), errors;
        errors.reserve(tiles_.size());
        size_t tile = 0;
        for (size_t i = 0; i < lines_.size(); ++i) {
            if (tile >= tiles_.size() || tiles_[tile].line != static_cast<int>(i)) continue;
            const std::vector<double>& line = lines_[i];
            for (int p = 0; p < length_; ++p) input[p] = linearLight ? ToLinear(line[p]) : line[p];
            stretch.Recover(input.data(), drawn.data());
            stretch.Enlarge(drawn.data(), again.data());
            for (; tile < tiles_.size() && tiles_[tile].line == static_cast<int>(i); ++tile) {
                double sum = 0.0;
                for (int p = tiles_[tile].start; p < tiles_[tile].start + kTile; ++p) {
                    sum += std::fabs(line[p] - (linearLight ? FromLinear(again[p]) : again[p]));
                }
                errors.push_back(sum / kTile);
            }
        }
        return Median(errors) / std::sqrt(1.0 - static_cast<double>(low) / length_);
    }

    // Sizes that stand out most from their neighbours, best first. One
    // filter is enough here: the right size shows even with the wrong one.
    std::vector<int> Candidates(size_t count) const {
        const int from = length_ / 2, to = length_ * 96 / 100;
        const int window = std::max(12, length_ * 4 / 100);
        std::vector<double> errors;
        for (int low = from; low <= to; ++low) {
            errors.push_back(Error(low, StretchFilter::Bilinear, false));
        }
        const int n = static_cast<int>(errors.size());
        std::vector<double> dips(errors.size()), near;
        for (int i = 0; i < n; ++i) {
            near.clear();
            for (int j = std::max(0, i - window); j <= std::min(n - 1, i + window); ++j) {
                if (std::abs(j - i) > 3) near.push_back(errors[j]);
            }
            dips[i] = Median(near) / std::max(errors[i], 1e-6);
        }
        std::vector<int> best;
        while (best.size() < count) {
            const auto top = std::max_element(dips.begin(), dips.end());
            if (*top <= 0.0) break;
            const int i = static_cast<int>(top - dips.begin());
            best.push_back(from + i);
            for (int j = std::max(0, i - 3); j <= std::min(n - 1, i + 3); ++j) dips[j] = 0.0;
        }
        return best;
    }

    // The candidate that stands out most, trying each filter. The lowest error
    // alone would favour sizes near full size, which fit almost anything.
    int BestSize() const {
        int best = 0;
        double bestDip = 0.0;
        for (int low : Candidates(3)) {
            for (int f = 0; f < kStretchFilterCount; ++f) {
                const StretchFilter filter = static_cast<StretchFilter>(f);
                const double dip = Dip({low, Error(low, filter, false), 0.0}, filter, false);
                if (dip > bestDip) {
                    bestDip = dip;
                    best = low;
                }
            }
        }
        return best;
    }

    // How far the fit stands out from nearby sizes with the same filter.
    double Dip(const GridFit& fit, StretchFilter filter, bool linearLight) const {
        std::vector<double> near;
        for (int step : {5, 9, 14, 20, 27}) {
            for (int low : {fit.low - step, fit.low + step}) {
                if (low < length_ * 98 / 100) near.push_back(Error(low, filter, linearLight));
            }
        }
        return Median(near) / std::max(fit.error, 1e-6);
    }

private:
    struct Tile {
        int line, start;
    };
    int length_;
    std::vector<std::vector<double>> lines_;
    std::vector<Tile> tiles_;  // in line order
};

// Runs one step over every column, then every row.
template <typename Step>
GrayImage Separable(const GrayImage& in, int width, int height, Step step) {
    GrayImage tall(in.width, height), out(width, height);
    std::vector<double> a(static_cast<size_t>(std::max(in.width, in.height)));
    std::vector<double> b(static_cast<size_t>(std::max(width, height)));
    for (int x = 0; x < in.width; ++x) {
        for (int y = 0; y < in.height; ++y) a[y] = in.At(x, y);
        step(true, a.data(), b.data());
        for (int y = 0; y < height; ++y) tall.At(x, y) = static_cast<float>(b[y]);
    }
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < in.width; ++x) a[x] = tall.At(x, y);
        step(false, a.data(), b.data());
        for (int x = 0; x < width; ++x) out.At(x, y) = static_cast<float>(b[x]);
    }
    return out;
}

GrayImage Mapped(GrayImage image, double (*map)(double)) {
    for (float& v : image.values) v = static_cast<float>(map(v));
    return image;
}

}  // namespace

const char* StretchFilterName(StretchFilter filter) {
    switch (filter) {
        case StretchFilter::Bilinear: return "bilinear";
        case StretchFilter::CatmullRom: return "Catmull-Rom";
        case StretchFilter::Mitchell: return "Mitchell";
        case StretchFilter::Lanczos3: return "Lanczos-3";
    }
    return "?";
}

const char* GridVerdictName(GridVerdict verdict) {
    switch (verdict) {
        case GridVerdict::TooFlat: return "too little detail to tell";
        case GridVerdict::NotFound: return "no plain stretch found";
        case GridVerdict::Uncertain: return "size found, model not exact";
        case GridVerdict::Recoverable: return "recoverable";
    }
    return "?";
}

LineStretch::LineStretch(int low, int high, StretchFilter filter)
    : low_(low), high_(high), taps_(2 * Reach(filter)), first_(high),
      weights_(static_cast<size_t>(high) * taps_), factor_(static_cast<size_t>(low) * taps_) {
    const int reach = Reach(filter);
    for (int i = 0; i < high_; ++i) {
        const double centre = (i + 0.5) * low_ / high_ - 0.5;
        const int start = static_cast<int>(std::floor(centre)) - reach + 1;
        first_[i] = std::clamp(start, 0, low_ - taps_);
        double* w = &weights_[static_cast<size_t>(i) * taps_];
        double total = 0.0;
        for (int j = start; j < start + taps_; ++j) {
            const double v = Weight(filter, centre - j);
            w[std::clamp(j, 0, low_ - 1) - first_[i]] += v;  // past the edge: the edge pixel
            total += v;
        }
        for (int k = 0; k < taps_; ++k) w[k] /= total;
    }

    // factor_[r * taps_ + d] starts as U'U + lambda I at row r, column r - d
    // and becomes L there (D at d = 0).
    auto at = [this](int r, int d) -> double& {
        return factor_[static_cast<size_t>(r) * taps_ + d];
    };
    for (int i = 0; i < high_; ++i) {
        const double* w = &weights_[static_cast<size_t>(i) * taps_];
        for (int a = 0; a < taps_; ++a) {
            for (int b = 0; b <= a; ++b) at(first_[i] + a, a - b) += w[a] * w[b];
        }
    }
    for (int r = 0; r < low_; ++r) {
        at(r, 0) += kLambda;
        for (int d = std::min(taps_ - 1, r); d >= 0; --d) {
            const int c = r - d;
            double v = at(r, d);
            for (int k = std::max(0, r - taps_ + 1); k < c; ++k) {
                if (c - k < taps_) v -= at(r, r - k) * at(c, c - k) * at(k, 0);
            }
            at(r, d) = d == 0 ? v : v / at(c, 0);
        }
    }
}

void LineStretch::Enlarge(const double* low, double* high) const {
    for (int i = 0; i < high_; ++i) {
        const double* w = &weights_[static_cast<size_t>(i) * taps_];
        double v = 0.0;
        for (int k = 0; k < taps_; ++k) v += w[k] * low[first_[i] + k];
        high[i] = v;
    }
}

void LineStretch::Recover(const double* high, double* low) const {
    std::fill(low, low + low_, 0.0);
    for (int i = 0; i < high_; ++i) {
        const double* w = &weights_[static_cast<size_t>(i) * taps_];
        for (int k = 0; k < taps_; ++k) low[first_[i] + k] += w[k] * high[i];
    }
    for (int r = 0; r < low_; ++r) {
        for (int d = 1; d < taps_ && d <= r; ++d) {
            low[r] -= factor_[static_cast<size_t>(r) * taps_ + d] * low[r - d];
        }
    }
    for (int r = 0; r < low_; ++r) low[r] /= factor_[static_cast<size_t>(r) * taps_];
    for (int r = low_ - 1; r >= 0; --r) {
        for (int d = 1; d < taps_ && r + d < low_; ++d) {
            low[r] -= factor_[static_cast<size_t>(r + d) * taps_ + d] * low[r + d];
        }
    }
}

GrayImage RecoverImage(const GrayImage& captured, const StretchModel& model) {
    const LineStretch down(model.height, captured.height, model.filter);
    const LineStretch across(model.width, captured.width, model.filter);
    auto step = [&](bool column, const double* in, double* out) {
        (column ? down : across).Recover(in, out);
    };
    if (!model.linearLight) return Separable(captured, model.width, model.height, step);
    return Mapped(Separable(Mapped(captured, ToLinear), model.width, model.height, step), FromLinear);
}

GrayImage EnlargeImage(const GrayImage& drawn, const StretchModel& model, int width, int height) {
    const LineStretch down(drawn.height, height, model.filter);
    const LineStretch across(drawn.width, width, model.filter);
    auto step = [&](bool column, const double* in, double* out) {
        (column ? down : across).Enlarge(in, out);
    };
    if (!model.linearLight) return Separable(drawn, width, height, step);
    return Mapped(Separable(Mapped(drawn, ToLinear), width, height, step), FromLinear);
}

GridReport FindNativeGrid(const GrayImage& captured) {
    GridReport report;
    if (captured.width < 128 || captured.height < 128) return report;
    const AxisProbe across(captured, false), down(captured, true);
    if (across.TooFlat() || down.TooFlat()) return report;

    const int width = across.BestSize(), height = down.BestSize();
    double errors[kStretchFilterCount];
    report.bestError = 1e9;
    for (int f = 0; f < kStretchFilterCount; ++f) {
        const StretchFilter filter = static_cast<StretchFilter>(f);
        errors[f] = 1e9;
        for (bool linearLight : {false, true}) {
            const GridFit x{width, across.Error(width, filter, linearLight), 0.0};
            const GridFit y{height, down.Error(height, filter, linearLight), 0.0};
            const double error = x.error + y.error;
            errors[f] = std::min(errors[f], error);
            if (error >= report.bestError) continue;
            report.bestError = error;
            report.across = x;
            report.down = y;
            report.model = {width, height, filter, linearLight};
        }
    }
    report.nextBestError = 1e9;
    for (int f = 0; f < kStretchFilterCount; ++f) {
        if (static_cast<StretchFilter>(f) != report.model.filter) {
            report.nextBestError = std::min(report.nextBestError, errors[f]);
        }
    }
    const StretchModel& m = report.model;
    report.across.dip = across.Dip(report.across, m.filter, m.linearLight);
    report.down.dip = down.Dip(report.down, m.filter, m.linearLight);

    const double weaker = std::min(report.across.dip, report.down.dip);
    const double stronger = std::max(report.across.dip, report.down.dip);
    const double worse = std::max(report.across.error, report.down.error);
    if (weaker >= kDipToTrust && worse <= kErrorToTrust) report.verdict = GridVerdict::Recoverable;
    else if (stronger >= kDipToReport) report.verdict = GridVerdict::Uncertain;
    else report.verdict = GridVerdict::NotFound;
    return report;
}

}  // namespace lumo
