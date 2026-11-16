#include "mod_keys.h"

#include "input_arbiter.h"
#include "log.h"
#include "settings.h"
#include "vocab.h"

#include <windows.h>

#include <array>
#include <cstdio>
#include <cwctype>
#include <mutex>
#include <string_view>

namespace ModKeys {
namespace {

using InputArbiter::ModAlt;
using InputArbiter::ModCtrl;
using InputArbiter::ModNone;
using InputArbiter::ModShift;
using InputArbiter::PackChord;

struct Def {
    Action action;
    const wchar_t* key; // LE1Access.ini [Keys] — never rename one, a player's binding would reset
    uint16_t def;
};

constexpr Def kDefs[] = {
    {Action::NextObject, L"NextObject", PackChord(VK_NEXT, ModNone)},
    {Action::PreviousObject, L"PreviousObject", PackChord(VK_PRIOR, ModNone)},
    {Action::NextCategory, L"NextCategory", PackChord(VK_NEXT, ModAlt)},
    {Action::PreviousCategory, L"PreviousCategory", PackChord(VK_PRIOR, ModAlt)},
    {Action::AnnounceAgain, L"AnnounceAgain", PackChord(VK_END, ModNone)},
    {Action::Objective, L"Objective", PackChord(VK_END, ModAlt)},
    {Action::ObjectAction, L"ObjectAction", PackChord(VK_HOME, ModNone)},
    {Action::HudStatus, L"HudStatus", PackChord(VK_OEM_2, ModNone)},
    {Action::MakoCircle, L"MakoCircle", PackChord('C', ModNone)},
    {Action::MakoAutoAim, L"MakoAutoAim", PackChord('E', ModNone)},
};
static_assert(std::size(kDefs) == kCount, "one kDefs row per ModKeys::Action");
static_assert(std::size(Vocab::ModKey) == kCount, "one Vocab::ModKey entry per ModKeys::Action");

constexpr const wchar_t* kSection = L"Keys";

std::array<std::atomic<uint16_t>, kCount> gChords{};
std::once_flag gLoaded;

// The file's spelling of a key: stable, English, layout-independent (the spoken name is not).
struct KeyToken {
    uint8_t vk;
    const wchar_t* name;
};
constexpr KeyToken kTokens[] = {
    {VK_PRIOR, L"PageUp"}, {VK_NEXT, L"PageDown"}, {VK_HOME, L"Home"}, {VK_END, L"End"},
    {VK_INSERT, L"Insert"}, {VK_DELETE, L"Delete"}, {VK_UP, L"Up"}, {VK_DOWN, L"Down"},
    {VK_LEFT, L"Left"}, {VK_RIGHT, L"Right"}, {VK_SPACE, L"Space"}, {VK_RETURN, L"Enter"},
    {VK_TAB, L"Tab"}, {VK_BACK, L"Backspace"}, {VK_ESCAPE, L"Escape"}, {VK_PAUSE, L"Pause"},
    {VK_OEM_1, L"Semicolon"}, {VK_OEM_2, L"Slash"}, {VK_OEM_3, L"Grave"}, {VK_OEM_4, L"LeftBracket"},
    {VK_OEM_5, L"Backslash"}, {VK_OEM_6, L"RightBracket"}, {VK_OEM_7, L"Quote"}, {VK_OEM_PLUS, L"Equals"},
    {VK_OEM_MINUS, L"Minus"}, {VK_OEM_COMMA, L"Comma"}, {VK_OEM_PERIOD, L"Period"},
    {VK_MULTIPLY, L"NumMultiply"}, {VK_ADD, L"NumPlus"}, {VK_SUBTRACT, L"NumMinus"},
    {VK_DECIMAL, L"NumDecimal"}, {VK_DIVIDE, L"NumDivide"},
};

std::wstring Token(uint8_t vk)
{
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))
        return std::wstring(1, wchar_t(vk));
    if (vk >= VK_F1 && vk <= VK_F24)
        return L"F" + std::to_wstring(vk - VK_F1 + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
        return L"Num" + std::to_wstring(vk - VK_NUMPAD0);
    for (const KeyToken& t : kTokens)
        if (t.vk == vk)
            return t.name;
    wchar_t buf[8];
    swprintf(buf, 8, L"0x%02X", vk);
    return buf;
}

bool SameText(std::wstring_view a, std::wstring_view b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); i++)
        if (std::towlower(a[i]) != std::towlower(b[i]))
            return false;
    return true;
}

uint8_t ParseKey(std::wstring_view s)
{
    if (s.size() == 1 && std::iswalnum(s[0]))
        return uint8_t(std::towupper(s[0]));
    if (s.size() >= 2 && (s[0] == L'F' || s[0] == L'f') && std::iswdigit(s[1])) {
        const int n = _wtoi(std::wstring(s.substr(1)).c_str());
        if (n >= 1 && n <= 24)
            return uint8_t(VK_F1 + n - 1);
    }
    if (s.size() == 4 && SameText(s.substr(0, 3), L"num") && std::iswdigit(s[3]))
        return uint8_t(VK_NUMPAD0 + (s[3] - L'0'));
    for (const KeyToken& t : kTokens)
        if (SameText(s, t.name))
            return t.vk;
    if (s.size() > 2 && s[0] == L'0' && (s[1] == L'x' || s[1] == L'X'))
        return uint8_t(wcstoul(std::wstring(s).c_str(), nullptr, 16));
    return 0;
}

std::wstring Format(uint16_t chord)
{
    if (!chord)
        return L"None";
    const uint8_t mods = InputArbiter::ChordMods(chord);
    std::wstring out;
    if (mods & ModCtrl)
        out += L"Ctrl+";
    if (mods & ModShift)
        out += L"Shift+";
    if (mods & ModAlt)
        out += L"Alt+";
    return out + Token(InputArbiter::ChordVk(chord));
}

// 0 for "None", an empty or unreadable value; `ok` false only for the unreadable.
uint16_t Parse(std::wstring_view s, bool& ok)
{
    ok = true;
    if (s.empty() || SameText(s, L"None"))
        return 0;
    uint8_t mods = ModNone;
    size_t plus;
    while ((plus = s.find(L'+')) != std::wstring_view::npos && plus + 1 < s.size()) {
        const std::wstring_view part = s.substr(0, plus);
        if (SameText(part, L"Ctrl"))
            mods |= ModCtrl;
        else if (SameText(part, L"Shift"))
            mods |= ModShift;
        else if (SameText(part, L"Alt"))
            mods |= ModAlt;
        else
            break;
        s.remove_prefix(plus + 1);
    }
    const uint8_t vk = ParseKey(s);
    ok = vk != 0;
    return ok ? PackChord(vk, mods) : 0;
}

void Write(const Def& d, uint16_t chord)
{
    WritePrivateProfileStringW(kSection, d.key, Format(chord).c_str(), Settings::IniPath().c_str());
}

std::string Utf8(const std::wstring& w)
{
    if (w.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

// The key's name as the keyboard layout spells it (the player's language), else the file token.
std::string KeyName(uint8_t vk)
{
    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    LONG lparam = LONG(scan) << 16;
    switch (vk) { // the navigation cluster and friends are extended keys: without the bit they
    case VK_PRIOR: // read as their numpad twins ("Num 9")
    case VK_NEXT:
    case VK_END:
    case VK_HOME:
    case VK_LEFT:
    case VK_UP:
    case VK_RIGHT:
    case VK_DOWN:
    case VK_INSERT:
    case VK_DELETE:
    case VK_DIVIDE:
        lparam |= 1 << 24;
        break;
    default:
        break;
    }
    wchar_t buf[64] = {};
    if (scan && GetKeyNameTextW(lparam, buf, 64) > 0)
        return Utf8(buf);
    return Utf8(Token(vk));
}

void LoadNow()
{
    const std::wstring ini = Settings::IniPath();
    std::wstring summary;
    for (const Def& d : kDefs) {
        wchar_t buf[64] = {};
        uint16_t chord = d.def;
        if (!GetPrivateProfileStringW(kSection, d.key, L"", buf, 64, ini.c_str())) {
            Write(d, d.def);
        } else {
            bool ok = false;
            chord = Parse(buf, ok);
            if (!ok) {
                LOG_WARN("ModKeys: unreadable [Keys] %ls=%ls, using the default", d.key, buf);
                chord = d.def;
            }
        }
        gChords[int(d.action)].store(chord);
        summary += (summary.empty() ? L"" : L", ") + std::wstring(d.key) + L"=" + Format(chord);
    }
    LOG_INFO("ModKeys: %ls", summary.c_str());
}

void Load()
{
    std::call_once(gLoaded, LoadNow);
}

} // namespace

const std::atomic<uint16_t>* Chord(Action action)
{
    Load();
    return &gChords[int(action)];
}

uint16_t Get(Action action)
{
    Load();
    return gChords[int(action)].load();
}

void Set(Action action, uint16_t chord, Action& displaced)
{
    Load();
    displaced = Action::Count;
    if (chord)
        for (const Def& d : kDefs)
            if (d.action != action && gChords[int(d.action)].load() == chord) {
                gChords[int(d.action)].store(0);
                Write(d, 0);
                displaced = d.action;
            }
    gChords[int(action)].store(chord);
    Write(kDefs[int(action)], chord);
    LOG_INFO("ModKeys: %ls = %ls", kDefs[int(action)].key, Format(chord).c_str());
}

void ResetAll()
{
    Load();
    for (const Def& d : kDefs) {
        gChords[int(d.action)].store(d.def);
        Write(d, d.def);
    }
    LOG_INFO("ModKeys: defaults restored");
}

const char* Name(Action action)
{
    return Vocab::ModKey[int(action)];
}

std::string ChordText(uint16_t chord)
{
    if (!chord)
        return {};
    const uint8_t mods = InputArbiter::ChordMods(chord);
    std::string out;
    if (mods & ModCtrl)
        out += KeyName(VK_CONTROL) + "+";
    if (mods & ModShift)
        out += KeyName(VK_SHIFT) + "+";
    if (mods & ModAlt)
        out += KeyName(VK_MENU) + "+";
    return out + KeyName(InputArbiter::ChordVk(chord));
}

} // namespace ModKeys
