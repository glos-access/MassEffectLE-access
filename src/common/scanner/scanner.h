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

#include <string>

namespace Scanner {

/// Register key claims and the auto-walk hook. Call during init.
void Init();

/// Game-tick pump.
void OnTick();

/// Put the cursor on this object (in the Interactive category), as if the player had paged to it,
/// so Home faces it or walks there. Auto-walk uses it to point at a door's control panel.
void Select(void* actor, int index);

/// Switch to the Enemies category, nearest first, without a word (the squad command screen takes
/// its target from here). Already on Enemies: the list is refreshed and the cursor stays.
void ShowEnemies();

/// The object under the cursor (whatever category is showing). False when the list is empty.
bool Selected(void*& actor, int& index, std::string& label, bool& enemy);

} // namespace Scanner
