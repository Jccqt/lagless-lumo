#include "hotkeys.h"

#include <windows.h>

#include <cwctype>

namespace lumo {
namespace {

struct KeyName {
    unsigned vk;
    const wchar_t* name;
};

// Names for keys that are not a letter or digit.
const KeyName kNames[] = {
    {VK_TAB, L"Tab"},           {VK_SPACE, L"Space"},        {VK_RETURN, L"Enter"},
    {VK_BACK, L"Backspace"},    {VK_INSERT, L"Insert"},      {VK_DELETE, L"Delete"},
    {VK_HOME, L"Home"},         {VK_END, L"End"},            {VK_PRIOR, L"PageUp"},
    {VK_NEXT, L"PageDown"},     {VK_UP, L"Up"},              {VK_DOWN, L"Down"},
    {VK_LEFT, L"Left"},         {VK_RIGHT, L"Right"},        {VK_PAUSE, L"Pause"},
    {VK_OEM_1, L";"},           {VK_OEM_PLUS, L"="},         {VK_OEM_COMMA, L","},
    {VK_OEM_MINUS, L"-"},       {VK_OEM_PERIOD, L"."},       {VK_OEM_2, L"/"},
    {VK_OEM_3, L"`"},           {VK_OEM_4, L"["},            {VK_OEM_5, L"\\"},
    {VK_OEM_6, L"]"},           {VK_OEM_7, L"'"},            {VK_MULTIPLY, L"Num*"},
    {VK_ADD, L"Num+"},          {VK_SUBTRACT, L"Num-"},      {VK_DECIMAL, L"Num."},
    {VK_DIVIDE, L"Num/"},       {VK_APPS, L"Menu"},
};

std::wstring Upper(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towupper(c));
    return s;
}

}  // namespace

HotkeySet DefaultHotkeys() {
    HotkeySet keys{};
    keys[static_cast<int>(HotkeyAction::Settings)] = {VK_TAB};
    keys[static_cast<int>(HotkeyAction::Fullscreen)] = {'F'};
    keys[static_cast<int>(HotkeyAction::Mute)] = {'M'};
    keys[static_cast<int>(HotkeyAction::Vsync)] = {'V'};
    keys[static_cast<int>(HotkeyAction::ColorRange)] = {'R'};
    keys[static_cast<int>(HotkeyAction::Stats)] = {'I'};
    keys[static_cast<int>(HotkeyAction::Screenshot)] = {'P'};
    keys[static_cast<int>(HotkeyAction::Record)] = {'R', true, false, false};  // Ctrl+R
    return keys;
}

const wchar_t* HotkeyLabel(HotkeyAction action) {
    switch (action) {
        case HotkeyAction::Settings: return L"Open settings";
        case HotkeyAction::Fullscreen: return L"Fullscreen";
        case HotkeyAction::Mute: return L"Mute";
        case HotkeyAction::Vsync: return L"Vsync";
        case HotkeyAction::ColorRange: return L"Full color range";
        case HotkeyAction::Stats: return L"Stats in the title bar";
        case HotkeyAction::Screenshot: return L"Take a screenshot";
        case HotkeyAction::Record: return L"Start or stop recording";
        default: return L"";
    }
}

const wchar_t* HotkeyIniName(HotkeyAction action) {
    switch (action) {
        case HotkeyAction::Settings: return L"KeySettings";
        case HotkeyAction::Fullscreen: return L"KeyFullscreen";
        case HotkeyAction::Mute: return L"KeyMute";
        case HotkeyAction::Vsync: return L"KeyVsync";
        case HotkeyAction::ColorRange: return L"KeyColorRange";
        case HotkeyAction::Stats: return L"KeyStats";
        case HotkeyAction::Screenshot: return L"KeyScreenshot";
        case HotkeyAction::Record: return L"KeyRecord";
        default: return L"";
    }
}

std::wstring HotkeyText(const Hotkey& key) {
    if (key.Empty()) return L"None";
    std::wstring text;
    if (key.ctrl) text += L"Ctrl+";
    if (key.shift) text += L"Shift+";
    if (key.alt) text += L"Alt+";
    if ((key.vk >= 'A' && key.vk <= 'Z') || (key.vk >= '0' && key.vk <= '9')) {
        text += static_cast<wchar_t>(key.vk);
    } else if (key.vk >= VK_F1 && key.vk <= VK_F24) {
        text += L"F" + std::to_wstring(key.vk - VK_F1 + 1);
    } else if (key.vk >= VK_NUMPAD0 && key.vk <= VK_NUMPAD9) {
        text += L"Num" + std::to_wstring(key.vk - VK_NUMPAD0);
    } else {
        const wchar_t* name = nullptr;
        for (const KeyName& k : kNames) {
            if (k.vk == key.vk) name = k.name;
        }
        if (name) {
            text += name;
        } else {
            wchar_t code[16];
            _snwprintf_s(code, _countof(code), _TRUNCATE, L"Key%u", key.vk);
            text += code;
        }
    }
    return text;
}

bool ParseHotkey(const std::wstring& text, Hotkey& key) {
    Hotkey k;
    std::wstring rest = text;
    while (!rest.empty() && rest.front() == L' ') rest.erase(rest.begin());
    while (!rest.empty() && rest.back() == L' ') rest.pop_back();
    if (rest.empty() || Upper(rest) == L"NONE") {
        key = Hotkey{};
        return true;
    }
    // Modifiers come first, each followed by "+". The key itself may be "+".
    for (;;) {
        const std::wstring u = Upper(rest);
        if (u.rfind(L"CTRL+", 0) == 0 && rest.size() > 5) {
            k.ctrl = true;
            rest = rest.substr(5);
        } else if (u.rfind(L"SHIFT+", 0) == 0 && rest.size() > 6) {
            k.shift = true;
            rest = rest.substr(6);
        } else if (u.rfind(L"ALT+", 0) == 0 && rest.size() > 4) {
            k.alt = true;
            rest = rest.substr(4);
        } else {
            break;
        }
    }
    const std::wstring u = Upper(rest);
    if (u.size() == 1 && ((u[0] >= L'A' && u[0] <= L'Z') || (u[0] >= L'0' && u[0] <= L'9'))) {
        k.vk = u[0];
    } else if (u.size() >= 2 && u[0] == L'F' && std::iswdigit(u[1])) {
        const int n = _wtoi(u.c_str() + 1);
        if (n < 1 || n > 24) return false;
        k.vk = VK_F1 + static_cast<unsigned>(n - 1);
    } else if (u.size() == 4 && u.rfind(L"NUM", 0) == 0 && std::iswdigit(u[3])) {
        k.vk = VK_NUMPAD0 + static_cast<unsigned>(u[3] - L'0');
    } else if (u.rfind(L"KEY", 0) == 0 && u.size() > 3 && std::iswdigit(u[3])) {
        k.vk = static_cast<unsigned>(_wtoi(u.c_str() + 3));
        if (k.vk == 0 || k.vk > 254) return false;
    } else {
        for (const KeyName& n : kNames) {
            if (Upper(n.name) == u) k.vk = n.vk;
        }
        if (k.vk == 0) return false;
    }
    if (IsReservedHotkey(k)) return false;
    key = k;
    return true;
}

Hotkey HotkeyFromKeyDown(unsigned vk) {
    Hotkey k;
    k.vk = vk;
    k.ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    k.shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    k.alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    return k;
}

bool IsReservedHotkey(const Hotkey& k) {
    switch (k.vk) {
        case 0:
        case VK_ESCAPE:
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
        case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
        case VK_MENU: case VK_LMENU: case VK_RMENU:
        case VK_LWIN: case VK_RWIN:
        case VK_CAPITAL: case VK_NUMLOCK: case VK_SCROLL:
        case VK_SNAPSHOT:  // Windows keeps Print Screen for itself
            return true;
        default:
            break;
    }
    if (k.alt && (k.vk == VK_RETURN || k.vk == VK_F4 || k.vk == VK_SPACE || k.vk == VK_TAB)) {
        return true;
    }
    return false;
}

HotkeyAction FindHotkey(const HotkeySet& keys, const Hotkey& pressed) {
    if (pressed.Empty()) return HotkeyAction::Count;
    for (int i = 0; i < kHotkeyCount; ++i) {
        if (keys[static_cast<size_t>(i)] == pressed) return static_cast<HotkeyAction>(i);
    }
    return HotkeyAction::Count;
}

}  // namespace lumo
