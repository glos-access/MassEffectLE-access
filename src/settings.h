#pragma once

// LE1Access.ini beside the core DLL: the player's options, one [Section] per feature.
// A key missing from the file is written with its default on first read, so every option the mod
// has shows up in the file for the player to find and edit.

#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <string>

namespace Settings {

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

/// [section] key as an integer clamped to lo..hi; written with `def` when absent.
inline int Int(const wchar_t* section, const wchar_t* key, int def, int lo, int hi)
{
    const std::wstring ini = IniPath();
    wchar_t probe[16] = {};
    if (!GetPrivateProfileStringW(section, key, L"", probe, 16, ini.c_str()))
        WritePrivateProfileStringW(section, key, std::to_wstring(def).c_str(), ini.c_str());
    return std::clamp(int(GetPrivateProfileIntW(section, key, def, ini.c_str())), lo, hi);
}

inline bool Bool(const wchar_t* section, const wchar_t* key, bool def)
{
    return Int(section, key, def ? 1 : 0, 0, 1) != 0;
}

} // namespace Settings
