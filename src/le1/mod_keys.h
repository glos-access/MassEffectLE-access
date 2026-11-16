#pragma once

// The mod's own gameplay keys, rebindable from the game's Options → Controls page (the
// "LE1Access" group, src/le1/navigator/recipes/options.cpp). Stored in LE1Access.ini [Keys] as
// readable chords ("Alt+PageDown"); defaults written on first read, like settings.h.
//
// Only keys the mod adds to the world are here. The graph navigator's menu keys (arrows,
// Home/End, Tab, Enter, Space, Backspace) are the same on every screen by design and stay fixed;
// so do the keys that stand in for a vanilla one (the galaxy map's Up/Down and Enter).
//
// A claim follows its action through InputArbiter::Claim::chord = Chord(action).

#include <atomic>
#include <cstdint>
#include <string>

namespace ModKeys {

enum class Action : int {
    NextObject,
    PreviousObject,
    NextCategory,
    PreviousCategory,
    AnnounceAgain,
    Objective,
    ObjectAction, // tap / hold
    HudStatus,
    MakoCircle,
    MakoAutoAim,
    Count
};
inline constexpr int kCount = int(Action::Count);

/// The live chord (InputArbiter::PackChord; 0 = not bound) — what claims point at.
const std::atomic<uint16_t>* Chord(Action action);

uint16_t Get(Action action);

/// Bind (0 = unbind) and save. Another action already on that chord is unbound and returned in
/// `displaced` (Action::Count when none) — one key, one action.
void Set(Action action, uint16_t chord, Action& displaced);

/// Every action back to its default, saved.
void ResetAll();

/// The action's spoken name.
const char* Name(Action action);

/// "Alt+Page Down" in the player's keyboard language; empty for 0.
std::string ChordText(uint16_t chord);

} // namespace ModKeys
