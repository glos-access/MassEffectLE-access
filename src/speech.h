#pragma once

#include <string>

// Screen-reader output through Prism. Picks the best available backend (NVDA, JAWS, ... SAPI) and
// re-binds automatically when a reader starts or exits mid-game. All functions are thread-safe.

namespace Speech {

bool Init();
void Shutdown();

// UTF-8 text. interrupt = true cuts off whatever is currently being spoken.
void Speak(const std::string& text, bool interrupt = false);
void Silence();

/// Dev harness: called with every text handed to Speak (before muting), on the caller's thread.
using SpeakObserver = void (*)(const std::string& text);
void SetObserver(SpeakObserver observer);

/// While muted, Speak logs and reports to the observer but says nothing — cutscene capture must
/// not record the mod's own voice.
void SetMuted(bool muted);
bool Muted();

} // namespace Speech
