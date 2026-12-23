#include "frame_gen_logic.h"

#include <algorithm>
#include <cstdlib>

namespace lumo {

void SampleLumaGrid(const uint8_t* plane, std::ptrdiff_t pitch, uint32_t width, uint32_t height,
                    uint32_t bytesPerPixel, LumaGrid& out) {
    out.width = width / kLumaGridStep;
    out.height = height / kLumaGridStep;
    out.values.resize(static_cast<size_t>(out.width) * out.height);
    if (!plane || out.values.empty()) {
        out.values.clear();
        out.width = out.height = 0;
        return;
    }
    const std::ptrdiff_t step = static_cast<std::ptrdiff_t>(kLumaGridStep) * bytesPerPixel;
    // Sample the middle of each 4x4 block rather than its corner.
    const std::ptrdiff_t first = static_cast<std::ptrdiff_t>(kLumaGridStep / 2) * bytesPerPixel;
    uint8_t* dst = out.values.data();
    for (uint32_t gy = 0; gy < out.height; ++gy) {
        const uint8_t* row =
            plane + static_cast<std::ptrdiff_t>(gy * kLumaGridStep + kLumaGridStep / 2) * pitch;
        const uint8_t* p = row + first;
        for (uint32_t gx = 0; gx < out.width; ++gx) {
            *dst++ = *p;
            p += step;
        }
    }
}

LumaDiff CompareLuma(const LumaGrid& a, const LumaGrid& b) {
    LumaDiff d;
    if (a.values.empty() || a.width != b.width || a.height != b.height ||
        a.values.size() != b.values.size()) {
        return d;
    }
    uint64_t sum = 0;
    size_t changed = 0;
    int maxDiff = 0;
    const size_t n = a.values.size();
    for (size_t i = 0; i < n; ++i) {
        const int diff = std::abs(static_cast<int>(a.values[i]) - static_cast<int>(b.values[i]));
        sum += static_cast<uint64_t>(diff);
        if (diff > 6) ++changed;
        if (diff > maxDiff) maxDiff = diff;
    }
    d.valid = true;
    d.mean = static_cast<double>(sum) / static_cast<double>(n);
    d.changedFraction = static_cast<double>(changed) / static_cast<double>(n);
    d.maxDiff = maxDiff;
    return d;
}

StretchInfo DetectStretch(const uint8_t* plane, std::ptrdiff_t pitch, uint32_t width,
                          uint32_t height, uint32_t bytesPerPixel) {
    StretchInfo info;
    if (!plane || width < 64 || height < 64) return info;
    // Sum of |second difference| by position in each group of P, along rows
    // (x) and along columns (y), for P = 2..6. Positions are counted for the
    // middle pixel of each difference.
    double sumX[7][6] = {}, sumY[7][6] = {};
    double countX[7][6] = {}, countY[7][6] = {};
    auto at = [&](uint32_t x, uint32_t y) -> int {
        return plane[static_cast<std::ptrdiff_t>(y) * pitch + static_cast<std::ptrdiff_t>(x) * bytesPerPixel];
    };
    for (uint32_t y = 8; y + 8 < height; y += 16) {
        for (uint32_t x = 1; x + 1 < width; ++x) {
            const int d = std::abs(at(x - 1, y) - 2 * at(x, y) + at(x + 1, y));
            for (int p = 2; p <= 6; ++p) {
                sumX[p][x % p] += d;
                countX[p][x % p] += 1;
            }
        }
    }
    for (uint32_t x = 8; x + 8 < width; x += 16) {
        for (uint32_t y = 1; y + 1 < height; ++y) {
            const int d = std::abs(at(x, y - 1) - 2 * at(x, y) + at(x, y + 1));
            for (int p = 2; p <= 6; ++p) {
                sumY[p][y % p] += d;
                countY[p][y % p] += 1;
            }
        }
    }
    double strength[7] = {};
    int blurriestX[7] = {}, blurriestY[7] = {};
    for (int p = 2; p <= 6; ++p) {
        double unevenness = 0.0;
        for (int axis = 0; axis < 2; ++axis) {
            const double* sum = axis == 0 ? sumX[p] : sumY[p];
            const double* count = axis == 0 ? countX[p] : countY[p];
            double lo = 1e30, hi = 0.0, total = 0.0;
            int blurriest = 0;
            for (int k = 0; k < p; ++k) {
                const double m = count[k] > 0 ? sum[k] / count[k] : 0.0;
                total += m;
                hi = std::max(hi, m);
                if (m < lo) {
                    lo = m;
                    blurriest = k;
                }
            }
            const double mean = total / p;
            if (mean < 0.5) return info;  // too flat to tell (a black screen)
            unevenness += (hi - lo) / mean;
            (axis == 0 ? blurriestX : blurriestY)[p] = blurriest;
        }
        strength[p] = unevenness * 0.5;
    }
    // Periods that stand out from every period they share nothing with. A
    // pattern every 3 pixels also shows at 6, so pick the smallest period
    // that all the others are multiples of.
    bool stands[7] = {};
    for (int p = 2; p <= 6; ++p) {
        double others = 0.0;
        for (int q = 2; q <= 6; ++q) {
            if (q % p != 0 && p % q != 0) others = std::max(others, strength[q]);
        }
        stands[p] = strength[p] >= 0.15 && strength[p] >= 2.0 * others;
    }
    int best = 0;
    for (int p = 2; p <= 6 && best == 0; ++p) {
        if (!stands[p]) continue;
        bool coversAll = true;
        for (int q = 2; q <= 6; ++q) coversAll = coversAll && (!stands[q] || q % p == 0);
        if (coversAll) best = p;
    }
    if (best == 0) return info;
    info.period = best;
    info.strength = strength[best];
    // A centred scaler stretching by 1.5 blurs position 1 of each group the
    // most (x mod 3 == 1); the offset says how far this one is from that.
    info.offsetX = (blurriestX[best] - 1 + best) % best;
    info.offsetY = (blurriestY[best] - 1 + best) % best;
    return info;
}

bool StretchTracker::Add(const StretchInfo& info) {
    recent_[next_] = info;
    next_ = (next_ + 1) % kWindow;
    if (count_ < kWindow) ++count_;
    // The answer most recent frames agree on (period and offsets).
    StretchInfo winner;
    int winnerVotes = 0;
    for (int i = 0; i < count_; ++i) {
        int votes = 0;
        for (int j = 0; j < count_; ++j) {
            votes += recent_[j].period == recent_[i].period && recent_[j].offsetX == recent_[i].offsetX &&
                     recent_[j].offsetY == recent_[i].offsetY;
        }
        if (votes > winnerVotes) {
            winnerVotes = votes;
            winner = recent_[i];
        }
    }
    if (count_ < kWindow || winnerVotes * 4 < count_ * 3) return false;  // no clear majority yet
    const bool changed = winner.period != current_.period || winner.offsetX != current_.offsetX ||
                         winner.offsetY != current_.offsetY;
    current_ = winner;
    return changed;
}

bool IsRepeat(const LumaDiff& d) {
    // No limit on the single largest difference: a card's noise can flip one
    // sample by many levels now and then.
    return d.valid && d.mean <= 1.0 && d.changedFraction <= 0.005;
}

bool IsSceneCut(const LumaDiff& d) {
    return d.valid && (d.mean >= 40.0 || d.changedFraction >= 0.9);
}

bool SmoothPacer::Steady30() const {
    if (count_ < kPatternLength) return false;
    // Oldest to newest: new, repeat, new, repeat, new, repeat. Bit 0 is the
    // newest, so the pattern reads 0b101010.
    const uint32_t mask = (1u << kPatternLength) - 1;
    return (history_ & mask) == 0x2Au;
}

SmoothAction SmoothPacer::OnCapture(bool isNew, bool sceneCut, double arrivalMs) {
    const bool wasHolding = holding_;
    holding_ = false;

    // A break: two new frames or two repeats in a row.
    const bool previousNew = (history_ & 1u) != 0;
    const bool isBreak = count_ > 0 && isNew == previousNew;
    breaks_ = (breaks_ << 1) | (isBreak ? 1u : 0u);
    int recentBreaks = 0;
    for (int i = 0; i < kBreakWindow; ++i) recentBreaks += (breaks_ >> i) & 1u;
    if (Steady30()) locked_ = true;
    if (recentBreaks >= kBreaksToUnlock) locked_ = false;

    SmoothAction action = SmoothAction::ShowCapture;
    if (isNew && !wasHolding && !sceneCut && locked_ && count_ > 0 && !previousNew &&
        lastNewMs_ >= 0.0) {
        // Two 60 Hz captures since the last new frame: about 33 ms. Far off
        // that means a stall or a hiccup; then just show the frame.
        const double gap = arrivalMs - lastNewMs_;
        if (gap >= 25.0 && gap <= 45.0) {
            action = SmoothAction::ShowInBetween;
            holding_ = true;
            heldSinceMs_ = arrivalMs;
        }
    }
    // If a new frame arrives while a real one is still waiting, the pattern
    // broke: the newest frame shows and the waiting one is dropped, so the
    // delay never builds up.

    history_ = (history_ << 1) | (isNew ? 1u : 0u);
    if (count_ < 32) ++count_;
    if (isNew) lastNewMs_ = arrivalMs;
    return action;
}

void SmoothPacer::Reset() {
    history_ = 0;
    count_ = 0;
    breaks_ = 0;
    locked_ = false;
    holding_ = false;
    heldSinceMs_ = 0.0;
    lastNewMs_ = -1.0;
}

bool EvenPacer::IsNew(const LumaDiff& diff) {
    double peak = 0.0;
    for (double change : recentChange_) peak = std::max(peak, change);
    const bool small = diff.valid && diff.changedFraction < 0.2 * peak;
    const bool isNew = !IsRepeat(diff) && !small;
    recentChange_[nextRecent_] = isNew && diff.valid ? diff.changedFraction : 0.0;
    nextRecent_ = (nextRecent_ + 1) % kRecent;

    double meanPeak = 0.0;
    for (double mean : recentMean_) meanPeak = std::max(meanPeak, mean);
    // Turns in recorded gameplay stayed within 0.7 to 1.3 times the pictures
    // before them. If a cut slips through, the shader still shows the newer
    // real frame wherever it can't match the two.
    cut_ = isNew && IsSceneCut(diff) && diff.mean > 1.6 * meanPeak;
    if (isNew && diff.valid) {
        recentMean_[nextMean_] = diff.mean;
        nextMean_ = (nextMean_ + 1) % kRecentNew;
    }
    return isNew;
}

SmoothAction EvenPacer::OnCapture(bool isNew, bool sceneCut, double arrivalMs) {
    holding_ = false;
    if (lastCaptureMs_ >= 0.0) {
        const double gap = std::min(arrivalMs - lastCaptureMs_, 50.0);
        captureGapMs_ = captureGapMs_ > 0.0 ? captureGapMs_ + (gap - captureGapMs_) / 8.0 : gap;
    }
    lastCaptureMs_ = arrivalMs;
    history_ = (history_ << 1) | (isNew ? 1u : 0u);
    // A picture that arrives while a real one still waits takes its place
    // (holding_ is already off), so the delay never builds up.
    if (!isNew) return SmoothAction::ShowCapture;

    const double gap = lastNewMs_ >= 0.0 ? arrivalMs - lastNewMs_ : 1e9;
    lastNewMs_ = arrivalMs;
    // 2 captures at 60 Hz are 33 ms and 3 are 50 ms, with room for jitter.
    const bool goodGap = gap >= 25.0 && gap <= 58.0;
    const bool paused = gap > 200.0;  // a still screen or a stall: learn again
    if (goodGap) goodGaps_ = std::min(goodGaps_ + 1, kGapsToLock);
    else if (gap < 25.0 || paused) goodGaps_ = 0;

    int fast = 0;
    for (int i = 0; i < kFastWindow; ++i) fast += ((history_ >> i) & 3u) == 3u ? 1 : 0;
    if (paused || fast >= kFastToUnlock) locked_ = false;
    else if (goodGaps_ >= kGapsToLock && fast == 0) locked_ = true;

    // The real frame waits for the next capture, so this only works when the
    // card sends about 60 a second.
    const bool sixtyHz = captureGapMs_ >= 12.0 && captureGapMs_ <= 22.0;
    if (!locked_ || !goodGap || sceneCut || !sixtyHz) return SmoothAction::ShowCapture;
    holding_ = true;
    heldSinceMs_ = arrivalMs;
    return SmoothAction::ShowInBetween;
}

}  // namespace lumo
