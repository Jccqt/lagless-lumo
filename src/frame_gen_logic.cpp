#include "frame_gen_logic.h"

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

}  // namespace lumo
