#pragma once

// Object scanner (modelled on the Cyberpunk and Fallout mods): lists what is in the loaded level
// by category, nearest first, with distance and a direction relative to the camera.
//
// Keys (gameplay only: a pawn under player control and no navigator screen attached):
//   PageDown / PageUp          next / previous object
//   Alt+PageDown / Alt+PageUp  next / previous category (empty ones skipped)
//   Home (tap)                 turn the view to the object and announce it
//   Home (hold half a second)  auto-walk to the object; hold again, or any movement key, cancels
//   End                        announce the object again with fresh distance
//   Alt+End                    jump to the current objective's map marker (journal task) and announce it

namespace Scanner {

/// Register key claims and the auto-walk hook. Call during init.
void Init();

/// Game-tick pump.
void OnTick();

} // namespace Scanner
