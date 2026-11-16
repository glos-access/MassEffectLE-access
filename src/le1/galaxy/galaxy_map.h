#pragma once

// Galaxy map navigation (docs/surfaces/galaxy-map.md): the scanner keys and the arrows step
// through the objects of the current map level (galaxy, cluster, system) in screen reading order,
// by moving the game's own crosshair onto them, so the vanilla hover sound, name tag, relay route
// and buttons follow. The planet panel (level 4) is a navigator screen (recipes/galaxy.cpp).
//
// Keys (map levels, no navigator screen attached):
//   PageDown / PageUp, Down / Up      next / previous object
//   Alt+PageDown / Alt+PageUp         category: All, Marked (ship, quest marker, plot tags), Unknown
//   End                               the object again, with its place on the level
//   Alt+End                           the quest marker on this level
//   Home (tap)                        place in the list and on the level
//   Home (hold half a second), Enter  the movie's own left click on it: zoom in, travel, or Scan
//                                     when undiscovered (the movie's Enter only ever selects)
// Escape stays the game's (zoom out / exit).

namespace GalaxyMap {

/// Register key claims. Call during init.
void Init();

/// Game-tick pump.
void OnTick();

} // namespace GalaxyMap
