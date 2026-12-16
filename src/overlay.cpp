#include "overlay.h"

#include <algorithm>

namespace lumo {
namespace {

constexpr double kFadeInMs = 120.0;
constexpr double kFadeOutMs = 220.0;

double MsSince(LONGLONG then, LONGLONG now, LONGLONG frequency) {
    if (frequency <= 0) return 1e9;
    return static_cast<double>(now - then) * 1000.0 / static_cast<double>(frequency);
}

float RowHeight(PanelRow::Kind kind) {
    switch (kind) {
        case PanelRow::Kind::Section: return 34.0f;
        case PanelRow::Kind::Option: return 34.0f;
        case PanelRow::Kind::Note: return 30.0f;
        default: return 42.0f;
    }
}

}  // namespace

float BarOpacity(const OverlayState& state, LONGLONG nowQpc, LONGLONG qpcFrequency) {
    const double ms = MsSince(state.barChangedQpc, nowQpc, qpcFrequency);
    const double t = state.barVisible ? ms / kFadeInMs : 1.0 - ms / kFadeOutMs;
    return static_cast<float>(std::clamp(t, 0.0, 1.0));
}

bool BarFading(const OverlayState& state, LONGLONG nowQpc, LONGLONG qpcFrequency) {
    const double ms = MsSince(state.barChangedQpc, nowQpc, qpcFrequency);
    return ms < (state.barVisible ? kFadeInMs : kFadeOutMs);
}

float OverlayLayout::MaxScroll() const {
    return std::max(0.0f, contentHeight - panelContent.Height());
}

OverlayLayout LayoutOverlay(float width, float height, float scale,
                            const std::vector<PanelRow>& rows, float scroll) {
    OverlayLayout l;
    const float s = scale;
    l.scale = s;

    // Control bar: a rounded strip centered near the bottom.
    const float barW = std::min(560.0f * s, std::max(0.0f, width - 24.0f * s));
    const float barH = 48.0f * s;
    l.bar.left = (width - barW) / 2;
    l.bar.right = l.bar.left + barW;
    l.bar.bottom = height - 16.0f * s;
    l.bar.top = l.bar.bottom - barH;
    const float button = 40.0f * s;
    const float pad = 4.0f * s;
    float x = l.bar.right - pad;
    for (int i = 0; i < kBarButtonCount; ++i) {
        RectF& b = l.barButtons[i];
        b.right = x;
        b.left = x - button;
        b.top = l.bar.top + (barH - button) / 2;
        b.bottom = b.top + button;
        x = b.left - 2.0f * s;
    }
    l.barStatus = {l.bar.left + 18.0f * s, l.bar.top, x - 8.0f * s, l.bar.bottom};

    // Settings panel: full height on the right.
    const float panelW = std::min(380.0f * s, width);
    l.panel = {width - panelW, 0.0f, width, height};
    const float titleH = 60.0f * s;
    l.panelTitle = {l.panel.left + 24.0f * s, 0.0f, l.panel.right - 56.0f * s, titleH};
    l.panelClose = {l.panel.right - 52.0f * s, 12.0f * s, l.panel.right - 16.0f * s,
                    12.0f * s + 36.0f * s};
    l.panelContent = {l.panel.left, titleH, l.panel.right, height - 8.0f * s};

    float y = 0.0f;
    l.rows.reserve(rows.size());
    for (const PanelRow& row : rows) {
        const float h = RowHeight(row.kind) * s;
        RectF r;
        r.left = l.panel.left + 12.0f * s;
        r.right = l.panel.right - 12.0f * s;
        r.top = l.panelContent.top + y - scroll;
        r.bottom = r.top + h;
        l.rows.push_back(r);
        y += h;
    }
    l.contentHeight = y + 16.0f * s;
    return l;
}

float WindowScale(HWND hwnd) {
    // GetDpiForWindow needs Windows 10 1607, so it is looked up at run time.
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    static const auto getDpi = reinterpret_cast<GetDpiForWindowFn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
    UINT dpi = 0;
    if (getDpi && hwnd) dpi = getDpi(hwnd);
    if (!dpi) {
        HDC dc = GetDC(nullptr);
        dpi = dc ? static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSX)) : 96;
        if (dc) ReleaseDC(nullptr, dc);
    }
    return dpi ? static_cast<float>(dpi) / 96.0f : 1.0f;
}

}  // namespace lumo
