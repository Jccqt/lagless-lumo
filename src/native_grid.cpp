#include "native_grid.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>

namespace lumo {
namespace {

constexpr double kPi = 3.14159265358979323846;
// Keeps the solve steady where two pixels are hard to tell apart.
constexpr double kLambda = LineStretch::kExactLambda;
constexpr double kLiveLambda = 1e-2;  // for the live picture: less grain, almost as sharp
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

// Two stretches. Each of the four sizes (width and height, inner and outer)
// has to stand out from both smaller and larger ones. Checked on 28 Switch 1
// screenshots from two games: the ten with two stretches score 1.45 to 1.76,
// with a weakest dip of 1.31 or more. Of the rest, those that reach the score
// have a weakest dip of 1.21 or less, or explain too little of the picture.
constexpr size_t kOuterTries = 4;
constexpr size_t kInnerTries = 2;
constexpr double kPieceExplained = 1.2;  // levels a piece may miss by and still count
constexpr size_t kMinExplained = 20;     // pieces
// The last stretch also has to show by itself. A sharp picture drawn at full
// size can seem to have two stretches when both take away the same number of
// pixels, because their patterns then line up. Such a size stands out 1.14
// times at most on its own (12 made-up scenes); the ten real ones reach 1.31.
constexpr double kOuterAloneDip = 1.2;
constexpr double kPairWeakestDip = 1.25;
constexpr double kPairScore = 1.4;
constexpr double kPairShare = 0.25;
constexpr double kPairScoreToTrust = 2.0;
constexpr double kPairErrorToTrust = 0.7;
// The drawn size is at most this share of the size in between. Real ones
// reach 0.80. Closer ones gain little, and a live find at 0.94 looked wrong.
constexpr double kInnerClosest = 0.90;
constexpr int kSteps[] = {5, 9, 14, 20, 27};  // how far away the compared sizes are

// Live: a size already in use needs less proof to stay than a new one needs
// to be found. After this many frames in a row that fit nothing, let go.
constexpr double kKeepDip = 1.2;
constexpr int kMissesToForget = 30;
// A width may miss its best by a pixel from frame to frame, so it only counts
// as changed when a neighbour is clearly better or it hardly stands out.
constexpr double kWidthSlack = 0.95;
constexpr double kKeepWidthDip = 1.1;
// A new size: how many lines the first scan uses, how many sizes it hands
// on, and how often a scan that finds nothing is followed by a full one.
constexpr size_t kQuickLines = 12;
constexpr size_t kQuickTries = 4;
constexpr int kNearLines = 80;  // most changes are smaller than this, so look here first
constexpr int kMissesPerFullScan = 4;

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

double Median(std::vector<double> v) {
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
            AddLine(std::move(line));
        }
    }

    // Lines already picked out of a picture, one after the other.
    AxisProbe(const std::vector<uint8_t>& lines, int count, int length) : length_(length) {
        for (int i = 0; i < count; ++i) {
            const auto start = lines.begin() + static_cast<std::ptrdiff_t>(i) * length;
            AddLine(std::vector<double>(start, start + length));
        }
    }

    // Only the lines that hold the most of these pieces, and only those pieces.
    AxisProbe Busiest(const std::vector<size_t>& pieces, size_t count) const {
        std::vector<std::vector<int>> starts(lines_.size());
        for (size_t piece : pieces) starts[tiles_[piece].line].push_back(tiles_[piece].start);
        std::vector<size_t> order(lines_.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(),
                         [&](size_t a, size_t b) { return starts[a].size() > starts[b].size(); });
        AxisProbe busy(length_);
        for (size_t i = 0; i < std::min(count, order.size()); ++i) {
            for (int start : starts[order[i]]) busy.tiles_.push_back({static_cast<int>(i), start});
            busy.lines_.push_back(lines_[order[i]]);
        }
        return busy;
    }

    int Length() const { return length_; }
    bool TooFlat() const { return tiles_.size() < kMinTiles; }

    size_t Pieces() const { return tiles_.size(); }

    // What the stretch can't explain in each piece, adjusted as in Error.
    std::vector<double> PieceErrors(const LineStretch& stretch, bool linearLight) const {
        const int low = stretch.Low();
        std::vector<double> input(length_), drawn(low), again(length_), errors;
        errors.reserve(tiles_.size());
        const double adjust = 1.0 / std::sqrt(1.0 - static_cast<double>(low) / length_);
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
                errors.push_back(sum / kTile * adjust);
            }
        }
        return errors;
    }

    // The median error over the pieces, so a HUD drawn at full size can't
    // hide the world's size as long as it covers less than half of them.
    // A model with more unknowns soaks up more of the noise, whatever the
    // picture; dividing by sqrt(1 - low / high) takes that advantage away.
    double Error(int low, StretchFilter filter, bool linearLight) const {
        return Median(PieceErrors(LineStretch(low, length_, filter), linearLight));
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
    explicit AxisProbe(int length) : length_(length) {}
    void AddLine(std::vector<double> line) {
        for (int start = kTile; start + 2 * kTile <= length_; start += kTile) {
            double detail = 0.0;
            for (int p = start; p < start + kTile; ++p) {
                detail += std::fabs(line[p - 1] - 2.0 * line[p] + line[p + 1]);
            }
            if (detail / kTile >= kTileDetail) tiles_.push_back({static_cast<int>(lines_.size()), start});
        }
        lines_.push_back(std::move(line));
    }

    int length_;
    std::vector<std::vector<double>> lines_;
    std::vector<Tile> tiles_;  // in line order
};

// Looks for two stretches in a row. Bilinear is used for the search; the
// filters are compared once the sizes are known.
class PairSearch {
public:
    struct Pair {
        int midWidth = 0, midHeight = 0, width = 0, height = 0;
        double innerAcross = 0, innerDown = 0, outerAcross = 0, outerDown = 0;  // dips
        double share = 0;
        std::vector<size_t> piecesAcross, piecesDown;  // the ones the outer stretch explains

        double Score() const {
            return std::pow(innerAcross * innerDown * outerAcross * outerDown, 0.25);
        }
        double WeakestDip() const {
            return std::min({innerAcross, innerDown, outerAcross, outerDown});
        }
        bool Found() const {
            return width > 0 && WeakestDip() >= kPairWeakestDip && Score() >= kPairScore &&
                   share >= kPairShare;
        }
    };

    PairSearch(const AxisProbe& across, const AxisProbe& down,
               const std::atomic<bool>* cancel = nullptr)
        : across_(across), down_(down), cancel_(cancel) {}

    // A wrong size in between can fit part of a picture nearly as well as the
    // right one, because the patterns of the two stretches repeat. The right
    // one explains more of the picture, so that decides.
    Pair Best() const {
        const int high = down_.Length();
        std::vector<double> errors;
        const int from = high / 2;
        for (int size = from; size <= high * 985 / 1000; ++size) {
            if (Cancelled()) return {};
            errors.push_back(down_.Error(size, StretchFilter::Bilinear, false));
        }
        const std::vector<double> dips = Dips(errors);
        Pair best;
        for (int mid : Tops(dips, from, kOuterTries)) {
            if (mid < high * 6 / 10 || mid > high * 96 / 100) continue;
            if (dips[mid - from] < kOuterAloneDip) continue;
            Pair pair = BestFor(mid);
            if (pair.Score() * pair.share > best.Score() * best.share) best = std::move(pair);
        }
        return best;
    }

    // The same with the size in between already known, which is much quicker.
    Pair BestFor(int mid) const {
        const double shape = static_cast<double>(across_.Length()) / down_.Length();
        const int midWidth = static_cast<int>(std::lround(mid * shape));
        const std::vector<size_t> piecesDown = Explained(down_, mid);
        const std::vector<size_t> piecesAcross = Explained(across_, midWidth);
        Pair best;
        if (piecesDown.size() < kMinExplained || piecesAcross.size() < kMinExplained) return best;
        for (Pair& pair : Inner(mid, midWidth, shape, piecesAcross, piecesDown)) {
            if (pair.Score() * pair.share <= best.Score() * best.share) continue;
            pair.piecesAcross = piecesAcross;
            pair.piecesDown = piecesDown;
            best = std::move(pair);
        }
        return best;
    }

    // Quicker still, for following a game that changes its size: the sizes
    // are first tried on a few busy lines, and the best confirmed on all.
    // last: the drawn height so far, or 0. Sizes near it are tried first.
    Pair Follow(int mid, int last) const {
        const double shape = static_cast<double>(across_.Length()) / down_.Length();
        const int midWidth = static_cast<int>(std::lround(mid * shape));
        const std::vector<size_t> piecesDown = Explained(down_, mid);
        const std::vector<size_t> piecesAcross = Explained(across_, midWidth);
        if (piecesDown.size() < kMinExplained || piecesAcross.size() < kMinExplained) return {};
        const AxisProbe quick = down_.Busiest(piecesDown, kQuickLines);
        std::vector<size_t> all(quick.Pieces());
        for (size_t i = 0; i < all.size(); ++i) all[i] = i;
        const int least = mid / 2, most = mid * 975 / 1000;
        std::vector<double> known(static_cast<size_t>(most - least + 1), -1.0);
        std::vector<int> tried;
        for (const bool nearby : {true, false}) {
            if (nearby && last <= 0) continue;
            const int from = nearby ? std::clamp(last - kNearLines, least, most) : least;
            const int to = nearby ? std::clamp(last + kNearLines, least, most) : most;
            std::vector<double> errors;
            for (int low = from; low <= to; ++low) {
                if (Cancelled()) return {};
                double& e = known[static_cast<size_t>(low - least)];
                if (e < 0.0) e = Error(quick, mid, low, all);
                errors.push_back(e);
            }
            for (int near : Tops(Dips(errors), from, kQuickTries)) {
                if (std::find(tried.begin(), tried.end(), near) != tried.end()) continue;
                tried.push_back(near);
                // On every line, the best size can be the one beside it.
                int height = 0;
                double error = 1e9;
                for (int low = near - 1; low <= near + 1; ++low) {
                    const double e = Error(down_, mid, low, piecesDown);
                    if (e >= error) continue;
                    error = e;
                    height = low;
                }
                if (Cancelled() || height > mid * kInnerClosest) continue;
                const double dip = InnerDip(down_, mid, height, error, 1.0, piecesDown);
                if (dip < kPairWeakestDip) continue;
                Pair pair = Measure(mid, midWidth, height, error, dip, shape, piecesAcross, piecesDown);
                if (!pair.Found()) continue;
                pair.piecesAcross = piecesAcross;
                pair.piecesDown = piecesDown;
                return pair;
            }
        }
        return {};
    }

    // Whether sizes found in an earlier frame still fit. Quicker again.
    bool StillFits(const StretchSizes& s) const {
        const std::vector<size_t> piecesDown = Explained(down_, s.midHeight);
        if (piecesDown.size() < kMinExplained) return false;
        const double error = Error(down_, s.midHeight, s.height, piecesDown);
        for (int next : {s.height - 1, s.height + 1}) {
            if (Error(down_, s.midHeight, next, piecesDown) < error) return false;
        }
        if (InnerDip(down_, s.midHeight, s.height, error, 1.0, piecesDown) < kKeepDip) return false;

        // A game can change its width alone.
        const std::vector<size_t> piecesAcross = Explained(across_, s.midWidth);
        if (piecesAcross.size() < kMinExplained) return false;
        const double wide = Error(across_, s.midWidth, s.width, piecesAcross);
        for (int next : {s.width - 1, s.width + 1}) {
            if (Error(across_, s.midWidth, next, piecesAcross) < wide * kWidthSlack) return false;
        }
        const double shape = static_cast<double>(across_.Length()) / down_.Length();
        return InnerDip(across_, s.midWidth, s.width, wide, shape, piecesAcross) >= kKeepWidthDip;
    }

    static double Error(const AxisProbe& axis, int mid, int low, const std::vector<size_t>& pieces,
                        StretchFilter inner, StretchFilter outer) {
        // At full size there is no second stretch.
        const bool once = mid == axis.Length();
        const LineStretch first(low, mid, inner, once);
        const std::vector<double> all = axis.PieceErrors(
            once ? first : LineStretch(first, LineStretch(mid, axis.Length(), outer, false)), false);
        std::vector<double> kept;
        kept.reserve(pieces.size());
        for (size_t piece : pieces) kept.push_back(all[piece]);
        return Median(std::move(kept));
    }

private:
    static double Error(const AxisProbe& axis, int mid, int low, const std::vector<size_t>& pieces) {
        return Error(axis, mid, low, pieces, StretchFilter::Bilinear, StretchFilter::Bilinear);
    }

    // How many times lower the error is than at the smaller sizes and at the
    // larger ones, whichever is less. Errors fall steadily toward full size,
    // so comparing with both sides keeps that slope from looking like a find.
    static double BothSides(double error, const std::vector<double>& smaller,
                            const std::vector<double>& larger) {
        if (smaller.size() < 3 || larger.size() < 3) return 0.0;
        return std::min(Median(smaller), Median(larger)) / std::max(error, 1e-6);
    }

    std::vector<double> Dips(const std::vector<double>& errors) const {
        const int n = static_cast<int>(errors.size()), window = down_.Length() / 25;
        std::vector<double> dips(errors.size()), smaller, larger;
        for (int i = 0; i < n; ++i) {
            smaller.clear();
            larger.clear();
            for (int k = 4; k <= window; ++k) {
                if (i - k >= 0) smaller.push_back(errors[i - k]);
                if (i + k < n) larger.push_back(errors[i + k]);
            }
            dips[i] = BothSides(errors[i], smaller, larger);
        }
        return dips;
    }

    // The sizes that stand out most, best first. dips[0] belongs to size from.
    static std::vector<int> Tops(std::vector<double> dips, int from, size_t count) {
        std::vector<int> tops;
        while (tops.size() < count) {
            const auto top = std::max_element(dips.begin(), dips.end());
            if (top == dips.end() || *top <= 0.0) break;
            const int i = static_cast<int>(top - dips.begin());
            tops.push_back(from + i);
            const int last = static_cast<int>(dips.size()) - 1;
            for (int j = std::max(0, i - 3); j <= std::min(last, i + 3); ++j) dips[j] = 0.0;
        }
        return tops;
    }

    static std::vector<size_t> Explained(const AxisProbe& axis, int mid) {
        const std::vector<double> errors =
            axis.PieceErrors(LineStretch(mid, axis.Length(), StretchFilter::Bilinear), false);
        std::vector<size_t> pieces;
        for (size_t i = 0; i < errors.size(); ++i) {
            if (errors[i] < kPieceExplained) pieces.push_back(i);
        }
        return pieces;
    }

    // The best drawn sizes for one size in between.
    std::vector<Pair> Inner(int mid, int midWidth, double shape, const std::vector<size_t>& piecesAcross,
                            const std::vector<size_t>& piecesDown) const {
        const int from = mid / 2;
        std::vector<double> errors;
        for (int low = from; low <= mid * 975 / 1000; ++low) {
            if (Cancelled()) return {};
            errors.push_back(Error(down_, mid, low, piecesDown));
        }
        const std::vector<double> dips = Dips(errors);
        std::vector<Pair> pairs;
        for (int height : Tops(dips, from, kInnerTries)) {
            if (height > mid * kInnerClosest) continue;
            pairs.push_back(Measure(mid, midWidth, height, errors[height - from], dips[height - from],
                                    shape, piecesAcross, piecesDown));
        }
        return pairs;
    }

    // Finds the width that goes with a height, and how far each size stands out.
    Pair Measure(int mid, int midWidth, int height, double errorDown, double innerDown, double shape,
                 const std::vector<size_t>& piecesAcross, const std::vector<size_t>& piecesDown) const {
        // Games round the width in their own way, so try the ones around it.
        Pair pair;
        double error = 1e9;
        const int near = static_cast<int>(height * shape);
        for (int width = near - 2; width <= near + 2; ++width) {
            const double e = Error(across_, midWidth, width, piecesAcross);
            if (e >= error) continue;
            error = e;
            pair.width = width;
        }
        pair.height = height;
        pair.midWidth = midWidth;
        pair.midHeight = mid;
        pair.innerDown = innerDown;
        pair.innerAcross = InnerDip(across_, midWidth, pair.width, error, shape, piecesAcross);
        pair.outerDown = OuterDip(down_, mid, height, errorDown, 1.0, piecesDown);
        pair.outerAcross = OuterDip(across_, midWidth, pair.width, error, shape, piecesAcross);
        pair.share = std::sqrt(static_cast<double>(piecesAcross.size()) / across_.Pieces() *
                               piecesDown.size() / down_.Pieces());
        return pair;
    }

    // Steps grow with the axis, so they cover the same share of it.
    static int Step(int step, double scale) { return static_cast<int>(std::lround(step * scale)); }

    static double InnerDip(const AxisProbe& axis, int mid, int low, double error, double scale,
                           const std::vector<size_t>& pieces) {
        std::vector<double> smaller, larger;
        for (int s : kSteps) {
            const int step = Step(s, scale);
            smaller.push_back(Error(axis, mid, low - step, pieces));
            if (low + step < mid * 98 / 100) larger.push_back(Error(axis, mid, low + step, pieces));
        }
        return BothSides(error, smaller, larger);
    }

    static double OuterDip(const AxisProbe& axis, int mid, int low, double error, double scale,
                           const std::vector<size_t>& pieces) {
        std::vector<double> smaller, larger;
        for (int s : kSteps) {
            const int step = Step(s, scale);
            if (mid - step > low * 102 / 100) smaller.push_back(Error(axis, mid - step, low, pieces));
            larger.push_back(Error(axis, std::min(axis.Length(), mid + step), low, pieces));
        }
        return BothSides(error, smaller, larger);
    }

    bool Cancelled() const { return cancel_ && cancel_->load(std::memory_order_relaxed); }

    const AxisProbe& across_;
    const AxisProbe& down_;
    const std::atomic<bool>* cancel_;
};

// The stretch along one axis, whether the model has one or two.
LineStretch AxisStretch(int low, int mid, int high, const StretchModel& model) {
    if (!model.Twice()) return LineStretch(low, high, model.filter);
    return LineStretch(LineStretch(low, mid, model.filter), LineStretch(mid, high, model.outerFilter));
}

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

LineStretch::LineStretch(int low, int high, StretchFilter filter, bool solvable)
    : low_(low), high_(high), taps_(2 * Reach(filter)), first_(high),
      weights_(static_cast<size_t>(high) * taps_),
      factor_(solvable ? static_cast<size_t>(low) * taps_ : 0) {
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
    if (solvable) Factor(kLambda);
}

LineStretch::LineStretch(const LineStretch& inner, const LineStretch& outer, double lambda)
    : low_(inner.low_), high_(outer.high_), taps_(1), first_(outer.high_) {
    // The drawn pixels a captured pixel reads, by way of the size in between.
    for (int i = 0; i < high_; ++i) {
        const int from = outer.first_[i], to = from + outer.taps_ - 1;
        taps_ = std::max(taps_, inner.first_[to] + inner.taps_ - inner.first_[from]);
    }
    weights_.resize(static_cast<size_t>(high_) * taps_);
    factor_.resize(static_cast<size_t>(low_) * taps_);
    for (int i = 0; i < high_; ++i) {
        first_[i] = std::min(inner.first_[outer.first_[i]], low_ - taps_);
        double* w = &weights_[static_cast<size_t>(i) * taps_];
        for (int k = 0; k < outer.taps_; ++k) {
            const int mid = outer.first_[i] + k;
            const double a = outer.weights_[static_cast<size_t>(i) * outer.taps_ + k];
            for (int j = 0; j < inner.taps_; ++j) {
                w[inner.first_[mid] + j - first_[i]] +=
                    a * inner.weights_[static_cast<size_t>(mid) * inner.taps_ + j];
            }
        }
    }
    Factor(lambda);
}

void LineStretch::Factor(double lambda) {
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
        at(r, 0) += lambda;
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
    const LineStretch down = AxisStretch(model.height, model.midHeight, captured.height, model);
    const LineStretch across = AxisStretch(model.width, model.midWidth, captured.width, model);
    auto step = [&](bool column, const double* in, double* out) {
        (column ? down : across).Recover(in, out);
    };
    if (!model.linearLight) return Separable(captured, model.width, model.height, step);
    return Mapped(Separable(Mapped(captured, ToLinear), model.width, model.height, step), FromLinear);
}

GrayImage EnlargeImage(const GrayImage& drawn, const StretchModel& model, int width, int height) {
    const LineStretch down = AxisStretch(drawn.height, model.midHeight, height, model);
    const LineStretch across = AxisStretch(drawn.width, model.midWidth, width, model);
    auto step = [&](bool column, const double* in, double* out) {
        (column ? down : across).Enlarge(in, out);
    };
    if (!model.linearLight) return Separable(drawn, width, height, step);
    return Mapped(Separable(Mapped(drawn, ToLinear), width, height, step), FromLinear);
}

namespace {

GridReport FindOneStretch(const AxisProbe& across, const AxisProbe& down) {
    GridReport report;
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

GridReport DescribePair(const AxisProbe& across, const AxisProbe& down, const PairSearch::Pair& pair) {
    GridReport report;
    report.model.width = pair.width;
    report.model.height = pair.height;
    report.model.midWidth = pair.midWidth;
    report.model.midHeight = pair.midHeight;
    report.midDipAcross = pair.outerAcross;
    report.midDipDown = pair.outerDown;
    report.midShare = pair.share;
    report.bestError = report.nextBestError = 1e9;
    for (int f = 0; f < kStretchFilterCount * kStretchFilterCount; ++f) {
        const StretchFilter inner = static_cast<StretchFilter>(f % kStretchFilterCount);
        const StretchFilter outer = static_cast<StretchFilter>(f / kStretchFilterCount);
        const double x =
            PairSearch::Error(across, pair.midWidth, pair.width, pair.piecesAcross, inner, outer);
        const double y =
            PairSearch::Error(down, pair.midHeight, pair.height, pair.piecesDown, inner, outer);
        if (x + y >= report.bestError) {
            report.nextBestError = std::min(report.nextBestError, x + y);
            continue;
        }
        report.nextBestError = report.bestError;
        report.bestError = x + y;
        report.across = {pair.width, x, pair.innerAcross};
        report.down = {pair.height, y, pair.innerDown};
        report.model.filter = inner;
        report.model.outerFilter = outer;
    }
    const bool exact = pair.Score() >= kPairScoreToTrust &&
                       std::max(report.across.error, report.down.error) <= kPairErrorToTrust;
    report.verdict = exact ? GridVerdict::Recoverable : GridVerdict::Uncertain;
    return report;
}

}  // namespace

GridReport FindNativeGrid(const GrayImage& captured) {
    if (captured.width < 128 || captured.height < 128) return {};
    const AxisProbe across(captured, false), down(captured, true);
    if (across.TooFlat() || down.TooFlat()) return {};
    const GridReport one = FindOneStretch(across, down);
    if (one.verdict == GridVerdict::Recoverable) return one;
    const PairSearch::Pair pair = PairSearch(across, down).Best();
    return pair.Found() ? DescribePair(across, down, pair) : one;
}

void SampleStretchLines(const uint8_t* plane, std::ptrdiff_t pitch, int width, int height, int step,
                        StretchLines& out) {
    out.width = width;
    out.height = height;
    out.rowCount = std::min(kLines, height);
    out.columnCount = std::min(kLines, width);
    out.rows.resize(static_cast<size_t>(out.rowCount) * width);
    out.columns.resize(static_cast<size_t>(out.columnCount) * height);
    for (int i = 0; i < out.rowCount; ++i) {
        const int y = static_cast<int>((i + 0.5) * height / out.rowCount);
        const uint8_t* from = plane + static_cast<std::ptrdiff_t>(y) * pitch;
        uint8_t* to = &out.rows[static_cast<size_t>(i) * width];
        for (int x = 0; x < width; ++x) to[x] = from[static_cast<std::ptrdiff_t>(x) * step];
    }
    int at[kLines];
    for (int i = 0; i < out.columnCount; ++i) {
        at[i] = static_cast<int>((i + 0.5) * width / out.columnCount) * step;
    }
    // Row by row, the order the picture lies in memory.
    for (int y = 0; y < height; ++y) {
        const uint8_t* from = plane + static_cast<std::ptrdiff_t>(y) * pitch;
        for (int i = 0; i < out.columnCount; ++i) {
            out.columns[static_cast<size_t>(i) * height + y] = from[at[i]];
        }
    }
}

const StretchSizes& LiveStretchFinder::Update(const StretchLines& lines, bool everything) {
    foundNothing_ = false;
    if (lines.width < 128 || lines.height < 128) return current_;
    const AxisProbe across(lines.rows, lines.rowCount, lines.width);
    const AxisProbe down(lines.columns, lines.columnCount, lines.height);
    // A dark or empty moment says nothing either way: keep what is known.
    if (across.TooFlat() || down.TooFlat()) return current_;
    const PairSearch search(across, down, cancel_);
    auto sizes = [](const PairSearch::Pair& p) {
        return StretchSizes{p.width, p.height, p.midWidth, p.midHeight};
    };
    if (current_.Known()) {
        if (search.StillFits(current_)) {
            misses_ = 0;
            return current_;
        }
        PairSearch::Pair pair = search.Follow(current_.midHeight, current_.height);
        if (!pair.Found() && misses_ % kMissesPerFullScan == kMissesPerFullScan - 1) {
            pair = search.BestFor(current_.midHeight);
        }
        if (pair.Found()) {
            current_ = sizes(pair);
            misses_ = 0;
        } else if (++misses_ >= kMissesToForget) {
            current_ = {};
        }
        return current_;
    }
    // A size in between counts once it holds in a second frame. It is kept
    // after letting go, so coming back from a menu is quick.
    if (midHint_ > 0) {
        PairSearch::Pair pair = search.Follow(midHint_, 0);
        if (!pair.Found() && everything) pair = search.BestFor(midHint_);
        if (pair.Found()) {
            current_ = sizes(pair);
            misses_ = 0;
            return current_;
        }
    }
    foundNothing_ = true;
    if (!everything) return current_;
    const PairSearch::Pair pair = search.Best();
    if (pair.Found()) {
        midHint_ = pair.midHeight;
        foundNothing_ = false;
    }
    return current_;
}

void LiveStretchFinder::Reset() {
    current_ = {};
    midHint_ = 0;
    misses_ = 0;
}

void LiveStretchFinder::StartFrom(const StretchSizes& sizes) {
    current_ = sizes;
    midHint_ = sizes.midHeight;
    misses_ = 0;
}

ResizeTable RecoverTable(int drawn, int mid, int full) {
    const LineStretch stretch(LineStretch(drawn, mid, StretchFilter::Bilinear),
                              LineStretch(mid, full, StretchFilter::Bilinear), kLiveLambda);
    ResizeTable t;
    t.in = full;
    t.out = drawn;
    t.taps = kRecoverTaps;
    t.first.resize(static_cast<size_t>(drawn));
    t.weights.assign(static_cast<size_t>(drawn) * kRecoverTaps, 0.0f);
    for (int i = 0; i < drawn; ++i) {
        const int centre = static_cast<int>((i + 0.5) * full / drawn);
        t.first[i] = std::clamp(centre - kRecoverTaps / 2, 0, full - kRecoverTaps);
    }
    // Solving for a line with a single bright pixel gives that pixel's weight
    // in every drawn one. Weights further out are tiny and left off, so one
    // solve can hold many bright pixels, as long as they are far apart.
    constexpr int kApart = 64;
    static_assert(kApart >= 4 * kRecoverTaps, "one bright pixel would show in another's weights");
    std::vector<double> one(static_cast<size_t>(full), 0.0), column(static_cast<size_t>(drawn));
    std::vector<double> total(static_cast<size_t>(drawn), 0.0);
    std::vector<double> weights(t.weights.size(), 0.0);
    for (int start = 0; start < std::min(kApart, full); ++start) {
        for (int p = start; p < full; p += kApart) one[p] = 1.0;
        stretch.Recover(one.data(), column.data());
        for (int p = start; p < full; p += kApart) one[p] = 0.0;
        for (int i = 0; i < drawn; ++i) {
            // The one bright pixel in reach of this drawn pixel, if any.
            const int k = ((start - t.first[i]) % kApart + kApart) % kApart;
            if (k >= kRecoverTaps) continue;
            weights[static_cast<size_t>(i) * kRecoverTaps + k] = column[i];
            total[i] += column[i];
        }
    }
    for (size_t i = 0; i < weights.size(); ++i) {
        t.weights[i] = static_cast<float>(weights[i] / total[i / kRecoverTaps]);
    }
    return t;
}

ResizeTable EnlargeTable(int drawn, int mid, int full) {
    const LineStretch stretch(LineStretch(drawn, mid, StretchFilter::Bilinear),
                              LineStretch(mid, full, StretchFilter::Bilinear));
    ResizeTable t;
    t.in = drawn;
    t.out = full;
    t.taps = kEnlargeTaps;
    t.first.resize(static_cast<size_t>(full));
    t.weights.assign(static_cast<size_t>(full) * kEnlargeTaps, 0.0f);
    for (int i = 0; i < full; ++i) {
        t.first[i] = stretch.First(i);
        for (int k = 0; k < std::min(stretch.Taps(), kEnlargeTaps); ++k) {
            t.weights[static_cast<size_t>(i) * kEnlargeTaps + k] = static_cast<float>(stretch.TapWeight(i, k));
        }
    }
    return t;
}

}  // namespace lumo
