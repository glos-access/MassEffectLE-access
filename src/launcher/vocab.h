#pragma once

// Words the launcher mod says that the launcher itself does not supply. English only for now; the
// launcher's own strings (Content/Game.<lang>, read live from the movies) carry everything else.

namespace LauncherVocab {

inline constexpr const char* Loaded = "Mass Effect launcher accessibility loaded.";

// The game cards show logos, not text.
inline constexpr const char* GameNames[3] = {"Mass Effect", "Mass Effect 2", "Mass Effect 3"};

inline constexpr const char* LastSave = "Last save:";
inline constexpr const char* Starting = "Starting";

inline constexpr const char* CardsHelp =
    "Left and right choose a game, up and down choose an action, Enter activates. "
    "O opens options, C shows credits, Escape exits, R repeats.";
inline constexpr const char* OptionsHelp =
    "Up and down choose a setting, left and right change it, Enter or Escape closes.";
inline constexpr const char* LegalHelp = "Up and down scroll.";
inline constexpr const char* CreditsHelp = "Escape returns to the launcher.";

inline constexpr const char* Enter = "Enter:";
inline constexpr const char* Escape = "Escape:";

} // namespace LauncherVocab
