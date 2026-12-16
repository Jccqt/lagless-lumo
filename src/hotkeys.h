// Keyboard shortcuts. Each action has one key, which can be changed in the
// settings (Hotkeys tab) and is saved in lagless-lumo.ini. No default uses
// an F key, because not every keyboard has them.
#pragma once

#include <array>
#include <string>

namespace lumo {

enum class HotkeyAction {
    Settings,
    Fullscreen,
    Mute,
    Vsync,
    ColorRange,
    Stats,
    Screenshot,
    Record,
    Count
};
constexpr int kHotkeyCount = static_cast<int>(HotkeyAction::Count);

struct Hotkey {
    unsigned vk = 0;  // virtual-key code; 0 = no key
    bool ctrl = false;
    bool shift = false;
    bool alt = false;

    bool Empty() const { return vk == 0; }
    bool operator==(const Hotkey& o) const {
        return vk == o.vk && ctrl == o.ctrl && shift == o.shift && alt == o.alt;
    }
    bool operator!=(const Hotkey& o) const { return !(*this == o); }
};

using HotkeySet = std::array<Hotkey, kHotkeyCount>;

HotkeySet DefaultHotkeys();

// What the action does, for the settings panel: "Open settings".
const wchar_t* HotkeyLabel(HotkeyAction action);
// Its name in the settings file: "KeySettings".
const wchar_t* HotkeyIniName(HotkeyAction action);

// "Ctrl+R", "Tab", "None".
std::wstring HotkeyText(const Hotkey& key);
// Reads the text HotkeyText writes. "None" or "" give an empty key.
bool ParseHotkey(const std::wstring& text, Hotkey& key);

// The key just pressed, with the modifier keys held right now.
Hotkey HotkeyFromKeyDown(unsigned vk);
// Keys that can not be used: modifiers on their own, Esc, Windows keys,
// and the window's own shortcuts (Alt+Enter, Alt+F4, Alt+Space).
bool IsReservedHotkey(const Hotkey& key);

// The action this key runs, or Count if none.
HotkeyAction FindHotkey(const HotkeySet& keys, const Hotkey& pressed);

}  // namespace lumo
