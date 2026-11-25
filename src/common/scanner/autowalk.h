#pragma once

// Auto-walk: follow the level's path-node route to a scanner target by putting the same values on
// the movement axes that held W/A/S/D would (World::SetMoveHook), so the game moves Shepard at
// its own speed, with its own animation and footsteps. No teleporting.
//
// Any real movement key cancels. When unsure (stuck, route ends short) it stops and says why.
// GAME THREAD ONLY.

#include "game/world.h"

#include <string>

namespace AutoWalk {

struct Target {
    void* actor = nullptr;
    int index = -1;
    World::Vec pos;   // last known position (used if the actor goes away)
    std::string name;
    bool vehicle = false;
    bool transition = false;
};

/// Install the movement hook. Call once at init.
void Init();

/// Start walking to target (replaces any walk in progress).
void Start(const Target& target);

/// Stop; `say` is spoken when non-null.
void Stop(const char* say);

bool Walking();

/// Per-frame bookkeeping from the game tick (stops on loss of control).
void OnTick(bool scannerActive);

} // namespace AutoWalk
