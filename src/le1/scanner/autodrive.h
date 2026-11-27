#pragma once

// Auto-drive: take the Mako to a scanner target by putting on the movement axes what held W/A/S/D
// would (World::SetMoveHook), so the game drives it with its own physics, engine sound and speed.
// The camera is never touched: auto-aim (E) can hold it on an enemy while the Mako drives.
//
// Mako worlds are open terrain with no navigation data, so a route is planned over the terrain
// first (DriveGrid: slopes the Mako can climb, no rock, no drops, no lava) and then followed.
// Stuck: back up, plan round the spot, a few times; then stop and say where the target is.
// A target whose area is streamed out (no ground yet) is reached through the streaming volume that
// shows it, driven into first; closed doors the game opens on approach count as open.
//
// Any real movement key cancels. GAME THREAD ONLY.

#include "game/world.h"

#include <string>

namespace AutoDrive {

struct Target {
    void* actor = nullptr;
    int index = -1;
    World::Vec pos;   // last known position (used if the actor goes away)
    std::string name;
    bool matchFloor = false; // transition or marker on another area map
};

/// Start driving to target (replaces any drive in progress). Only while in a vehicle.
void Start(const Target& target);

/// Stop; `say` is spoken when non-null.
void Stop(const char* say);

bool Driving();

/// The movement hook's share: true when it set the axes this frame.
bool Steer(const World::MoveAxes& real, World::MoveAxes& injected);

/// Per-frame bookkeeping from the game tick (stops on loss of control or leaving the vehicle).
void OnTick(bool scannerActive);

/// Key claims (C: circling). Called once from Scanner::Init.
void Init();

// ---- circling: the Mako drives round auto-aim's target at speed, as a sighted driver fights a
// Thresher Maw or a turret (a moving Mako is hard to hit; standing still to shoot loses). The turret
// keeps the target while the hull turns. A Maw's acid spit (a tone) makes it swerve out with boost.
// C toggles it; any movement key, leaving the Mako or losing the target stops it.

void ToggleCircle();
bool Circling();

} // namespace AutoDrive
