#pragma once

// Squad command mode, the part a recipe calls (implemented in command_impl.inl, the SDK TU).

#include <functional>
#include <string>

namespace SquadCommand {

/// Run `action` (the movie's queue-a-power call) with the game's view pointed at the enemy selected
/// in the object scanner. The game picks a power's target when it is queued, by tracing along the
/// player's view (BioPlayerController.SquadOrderUsePower, 0x140c78290: GetPlayerViewPoint, then a
/// trace to the power's range); the mod answers that GetPlayerViewPoint with a rotation onto the
/// enemy, so the game's own trace, line-of-sight rules and order data do the rest.
/// Returns the target's name, or empty when the scanner holds no enemy (the view is left alone).
std::string WithScannerTarget(const std::function<void()>& action);

} // namespace SquadCommand
