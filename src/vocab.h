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

// Conversation wheel. Slot order matches the Flash movie's Con0..Con5.
inline constexpr const char* ScreenReplies = "Replies";
inline constexpr const char* WheelPlace[6] = {
    "right", "lower right", "lower left", "left", "upper left", "upper right",
};
inline constexpr const char* ReplyCharm = "charm";
inline constexpr const char* ReplyIntimidate = "intimidate";
inline constexpr const char* ReplyUnavailable = "unavailable";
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

// ---- pause menu (browser wheel) and save/load ----
inline constexpr const char* ScreenPauseMenu = "Pause menu";
inline constexpr const char* ScreenSave = "Save";
inline constexpr const char* ScreenLoad = "Load";
inline constexpr const char* Unavailable = "unavailable";
inline constexpr const char* NewContent = "new";
// Fallback labels for wheel buttons whose text is baked into the movie.
inline constexpr const char* ExitGame = "Exit game";
inline constexpr const char* MainMenu = "Main menu";
inline constexpr const char* EmptyList = "No saved games";

} // namespace Vocab
