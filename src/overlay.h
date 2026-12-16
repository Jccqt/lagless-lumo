// What is drawn on top of the video: the control bar that fades in when the
// mouse moves, the settings panel, and the message shown when there is no
// video. The window thread owns this state and hands copies to the render
// thread. The layout is shared, so clicks land where things are drawn.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace lumo {

struct RectF {
    float left = 0, top = 0, right = 0, bottom = 0;
    bool Contains(float x, float y) const { return x >= left && x < right && y >= top && y < bottom; }
    float Width() const { return right - left; }
    float Height() const { return bottom - top; }
};

// One line of the settings panel.
struct PanelRow {
    enum class Kind {
        Section,  // a small heading, like "VIDEO"
        Choice,   // a setting with a list of options; click to open the list
        Option,   // one item of an open list
        Toggle,   // on or off
        Action,   // a button, like "Reset all settings"
        Note,     // a line of help text
    };
    Kind kind = Kind::Note;
    std::wstring label;
    std::wstring value;  // Choice: current choice. Toggle: its key, like "V".
    bool on = false;     // Toggle: switched on. Option: the current choice. Choice: list open.
    bool enabled = true;
    UINT command = 0;    // 0 = not clickable
};

// Buttons on the control bar, from right to left.
enum BarButton { kBarSettings, kBarFullscreen, kBarMute, kBarButtonCount };

struct OverlayState {
    // Control bar
    bool barVisible = false;
    LONGLONG barChangedQpc = 0;  // when it last appeared or started to hide
    int hoverButton = -1;
    bool muted = false;
    bool soundAvailable = false;
    bool fullscreen = false;
    std::wstring status;  // format and delay, like "1080p60 NV12 · 0.5 ms"

    // Settings panel
    bool panelOpen = false;
    std::vector<PanelRow> rows;
    int hoverRow = -1;
    bool hoverClose = false;
    float scroll = 0.0f;  // pixels the rows are scrolled up by

    // Shown in the middle of the window when there is no video.
    std::wstring messageTitle;
    std::wstring messageBody;
};

// How visible the control bar is (0 to 1) at time nowQpc, for its fade.
float BarOpacity(const OverlayState& state, LONGLONG nowQpc, LONGLONG qpcFrequency);
// True while the bar is fading in or out.
bool BarFading(const OverlayState& state, LONGLONG nowQpc, LONGLONG qpcFrequency);

struct OverlayLayout {
    float scale = 1.0f;  // 1.0 at 96 DPI
    RectF bar;
    RectF barStatus;
    RectF barButtons[kBarButtonCount];
    RectF panel;
    RectF panelTitle;
    RectF panelClose;
    RectF panelContent;      // the area the rows scroll in
    std::vector<RectF> rows;  // one per PanelRow, scroll applied
    float contentHeight = 0;  // all rows, unscrolled
    float MaxScroll() const;
};

OverlayLayout LayoutOverlay(float width, float height, float scale,
                            const std::vector<PanelRow>& rows, float scroll);

// The window's scale for text and controls (1.0 at 100%).
float WindowScale(HWND hwnd);

}  // namespace lumo
