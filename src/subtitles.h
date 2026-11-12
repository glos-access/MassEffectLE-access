#pragma once

// Subtitle reader (docs/surfaces/conversation.md).
//
// Polls the game's single BioSubtitles object every tick and speaks each new line: conversation
// lines, ambient barks, cinematic subtitles and the loading-screen text all pass through it.
// Lines are queued, never interrupting — the screen reader decides, and a menu announcement in
// flight is not cut off by a bark.

namespace Subtitles {

/// Game-tick pump (game thread): read the current subtitle and speak it when it changed.
void OnTick();

} // namespace Subtitles
