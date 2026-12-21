#include "overlay.h"

#include <algorithm>
#include <cmath>

namespace lumo {
namespace {

float RowHeight(PanelRow::Kind kind) {
    switch (kind) {
        case PanelRow::Kind::Section: return 34.0f;
        case PanelRow::Kind::Option: return 34.0f;
        case PanelRow::Kind::Note: return 26.0f;
        default: return 42.0f;
    }
}

}  // namespace

float OverlayLayout::MaxScroll() const {
    return std::max(0.0f, contentHeight - panelContent.Height());
}

UINT SettingsButtonSize(float scale) {
    return static_cast<UINT>(std::lround(40.0f * scale));
}

OverlayLayout LayoutOverlay(float width, float height, float scale,
                            const std::vector<std::wstring>& tabNames,
                            const std::vector<PanelRow>& rows, float scroll) {
    const size_t tabCount = tabNames.size();
    OverlayLayout l;
    const float s = scale;
    l.scale = s;

    // Settings button: top-right corner, like other video apps. Whole
    // pixels, so its picture is drawn 1:1 and stays sharp.
    const float button = static_cast<float>(SettingsButtonSize(s));
    const float margin = std::round(12.0f * s);
    l.settingsButton.right = std::round(width - margin);
    l.settingsButton.left = l.settingsButton.right - button;
    l.settingsButton.top = margin;
    l.settingsButton.bottom = margin + button;

    // Settings panel: full height on the right.
    const float panelW = std::min(420.0f * s, width);
    l.panel = {width - panelW, 0.0f, width, height};
    const float titleH = 56.0f * s;
    l.panelTitle = {l.panel.left + 24.0f * s, 0.0f, l.panel.right - 56.0f * s, titleH};
    l.panelClose = {l.panel.right - 52.0f * s, 10.0f * s, l.panel.right - 16.0f * s,
                    10.0f * s + 36.0f * s};

    // Tabs: one row under the title, sharing the width by name length.
    const float tabsTop = titleH;
    const float tabsH = 38.0f * s;
    const float tabsLeft = l.panel.left + 14.0f * s;
    const float tabsW = std::max(0.0f, l.panel.right - 14.0f * s - tabsLeft);
    float total = 0.0f;
    for (const std::wstring& name : tabNames) total += static_cast<float>(name.size()) + 3.0f;
    float used = 0.0f;
    for (size_t i = 0; i < tabCount; ++i) {
        const float share = static_cast<float>(tabNames[i].size()) + 3.0f;
        RectF t;
        t.left = tabsLeft + tabsW * used / total;
        used += share;
        t.right = tabsLeft + tabsW * used / total;
        t.top = tabsTop;
        t.bottom = tabsTop + tabsH;
        l.tabs.push_back(t);
    }

    const float contentTop = tabCount ? tabsTop + tabsH + 6.0f * s : titleH;
    l.panelContent = {l.panel.left, contentTop, l.panel.right, height - 8.0f * s};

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
