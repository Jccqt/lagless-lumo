// What is drawn on top of the video: the settings button in the top-right
// corner (windowed mode only), the settings panel with its tabs, short
// notes at the bottom (toasts), and the message shown when there is no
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
        Danger,   // a button that undoes settings, shown in red
        Key,      // a hotkey; click, then press the new key
        Note,     // a line of help text
    };
    Kind kind = Kind::Note;
    std::wstring label;
    std::wstring value;  // Choice: current choice. Toggle and Action: its key. Key: the key.
    bool on = false;     // Toggle: on. Option: the current choice. Choice: list open. Key: waiting for a key.
    bool enabled = true;
    UINT command = 0;    // 0 = not clickable
};

struct OverlayState {
    bool fullscreen = false;   // the settings button shows only in windowed mode
    bool hoverButton = false;

    // Settings panel
    bool panelOpen = false;
    std::vector<std::wstring> tabs;
    int tab = 0;
    int hoverTab = -1;
    std::vector<PanelRow> rows;  // the open tab's rows
    int hoverRow = -1;
    bool hoverClose = false;
    float scroll = 0.0f;  // pixels the rows are scrolled up by

    // Shown in the middle of the window when there is no video.
    std::wstring messageTitle;
    std::wstring messageBody;

    // A short note near the bottom, like "Screenshot saved". Empty = none.
    std::wstring toast;

    // True if Direct2D has anything to draw this frame. The settings
    // button alone is drawn without it, so it costs next to nothing.
    bool NeedsDrawing() const { return panelOpen || !messageTitle.empty() || !toast.empty(); }
    bool ShowsButton() const { return !fullscreen && !panelOpen; }
};

struct OverlayLayout {
    float scale = 1.0f;  // 1.0 at 96 DPI
    RectF settingsButton;
    RectF panel;
    RectF panelTitle;
    RectF panelClose;
    std::vector<RectF> tabs;
    RectF panelContent;       // the area the rows scroll in
    std::vector<RectF> rows;  // one per PanelRow, scroll applied
    float contentHeight = 0;  // all rows, unscrolled
    float MaxScroll() const;
};

// Tabs share the row in proportion to their names' lengths, so a longer name
// still fits when there are many tabs.
OverlayLayout LayoutOverlay(float width, float height, float scale,
                            const std::vector<std::wstring>& tabs,
                            const std::vector<PanelRow>& rows, float scroll);

// The settings button's size in pixels at this scale (it is square).
UINT SettingsButtonSize(float scale);

// The window's scale for text and controls (1.0 at 100%).
float WindowScale(HWND hwnd);

}  // namespace lumo
