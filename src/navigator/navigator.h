#pragma once

// The navigator (graph spec §7): probes for the topmost ready screen, attaches one recipe at a
// time, wires the claimed keys to kernel operations, and owns all speech for graph screens.
// Adapted from the XCOM 2 mod's menu_navigator.cpp.

#include <string>

namespace Navigator {

/// Register key claims and the announcer's host hooks. Call during init, before the game tick
/// starts pumping (claims are registered into the arbiter).
void Init();

/// Game-tick pump: attach/detach and the frame differ. Throttled internally.
void OnTick();

/// A recipe is attached and owns the navigation keys.
bool IsAttached();

/// The attached recipe's log name, or null.
const char* AttachedRecipeName();

/// The attached screen keeps the world in view and lets the object scanner run (Recipe::allowScanner).
bool AttachedAllowsScanner();

/// The focused node's structural key, or empty. Reads the already-built graph (safe in a claim's
/// predicate, never rebuilds).
std::string FocusedKey();

} // namespace Navigator
