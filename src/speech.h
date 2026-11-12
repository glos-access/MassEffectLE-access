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

} // namespace Speech
