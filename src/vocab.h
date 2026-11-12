#pragma once

// Every word the mod says that the game does not supply. English only for now; the game's own
// labels (TLK) carry the localized content, and these are the glue around them.

#include <string>

namespace Vocab {

inline constexpr const char* Loaded = "Mass Effect accessibility loaded.";

// Role words (also the ControlType registry keys' spoken form).
inline constexpr const char* RoleButton = "button";
inline constexpr const char* RoleDropdown = "combo box";
inline constexpr const char* RoleCheckBox = "check box";
inline constexpr const char* RoleSlider = "slider";
inline constexpr const char* RoleEdit = "edit";

// Screen names.
inline constexpr const char* ScreenMainMenu = "Main menu";
inline constexpr const char* ContextExtras = "Extras";
inline constexpr const char* ScreenOptions = "Options";
inline constexpr const char* ScreenNewCharacter = "New career";
inline constexpr const char* Back = "Back";
inline constexpr const char* PleaseWait = "Please wait";
inline constexpr const char* NotYetReadable = "This page is not readable yet.";

inline std::string Position(int index, int count)
{
    return std::to_string(index) + " of " + std::to_string(count); // the kernel passes it 1-based
}

// A slider's value; the range is the game's own and the bar itself shows no number.
inline std::string SliderValue(int value, int /*min*/, int /*max*/)
{
    return std::to_string(value);
}

inline std::string UnnamedItem(int index)
{
    return "Item " + std::to_string(index + 1);
}

} // namespace Vocab
