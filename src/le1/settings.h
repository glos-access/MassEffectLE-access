#pragma once

// LE1Access.ini beside the core DLL: the player's options, one [Section] per feature.
//
// Every option is one Settings::Id with one row in the table in settings.cpp (INI section/key,
// kind, default, range, step) and one Vocab::Setting entry (label, description) — the single list
// both the INI and any settings screen are built from. Values live in memory (atomics: the audio
// threads read them too); Load() reads the file once and writes every missing key with its
// default, so each option shows up in the file for the player to find and edit. Set() clamps,
// writes the file and tells the listeners, so a change applies at once.

#include <windows.h>

#include <filesystem>
#include <functional>
#include <string>

namespace Settings {

enum class Id : int {
    AutoAim,
    CommandToggle,
    SoundsVolume,
    AdEnabled,
    AdDucking,
    AdDuckLevel,
    AdVolume,
    SkillTimer,
    SkillBlockSpeed,
    SkillMovingBlocks,
    CureFillSpeed,
    Count
};
inline constexpr int kCount = int(Id::Count);

enum class Kind { Bool, Percent };

struct Def {
    Id id;
    const wchar_t* section;
    const wchar_t* key;
    Kind kind;
    int def, lo, hi, step;
};

const Def& Describe(Id id);

/// Read every option from the file (writing missing keys). Idempotent; Get() calls it lazily.
void Load();

int Get(Id id);
inline bool On(Id id) { return Get(id) != 0; }
inline float Fraction(Id id) { return Get(id) / 100.0f; } // a Percent option as 0..hi/100

/// Clamp to the option's range, store, write the file and notify the listeners (game thread).
void Set(Id id, int value);
/// One step up (+1) or down (-1); a bool flips. `wrap`: past the end comes round to the start.
void Step(Id id, int dir, bool wrap);

/// The value as shown to the player: "On" / "Off", "50%".
std::string ValueText(Id id);

/// Called after every Set, on the thread that called it. For subsystems that cache a value
/// somewhere the game or a library holds it (an engine volume). Lives as long as the core module.
void OnChange(std::function<void(Id)> listener);

/// The folder of this DLL (Binaries/Win64/ASI).
inline std::filesystem::path ModuleDir()
{
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&ModuleDir), &self);
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(self, path, MAX_PATH);
    return std::filesystem::path(path).parent_path();
}

inline std::wstring IniPath()
{
    return (ModuleDir() / L"LE1Access.ini").wstring();
}

} // namespace Settings
