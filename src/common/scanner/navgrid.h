#pragma once

// The walk planner's own map. LE1 levels carry no navigation mesh, only sparse hand-placed path
// nodes, so short and medium routes are found here: an A* search over 0.5 m cells, discovered on
// demand with engine raycasts (World::Trace). Each step down probes the floor (height, slope); each
// step across sweeps a pawn-sized box (walls, ledges taller than a step). Holes and drops are
// impassable: the walker never takes Shepard anywhere a sighted player would not walk.
//
// The search runs in slices (Step) so a long plan spreads over frames instead of stalling one.
// GAME THREAD ONLY.

#include "game/world.h"

#include <vector>

namespace NavGrid {

enum class Status { Idle, Running, Found, Partial, Failed };

/// Cells a search may expand: the usual (a room or a few connected ones), and a wide one for a long
/// detour (round a balcony to the ramp up to it), taken only once the usual one has failed.
inline constexpr int kUsualExpansions = 6000;
inline constexpr int kWideExpansions = 100000;

/// Begin a search from the pawn (its centre, as World::Player reports) to within `reach` (2D) of goal.
void Begin(const World::Vec& from, const World::Vec& goal, float reach, int maxExpansions = kUsualExpansions);

/// The same, to anywhere inside a box (a streaming volume: half size `extent`), a little in from
/// its sides so the pawn surely touches it.
void BeginBox(const World::Vec& from, const World::Vec& centre, const World::Vec& extent);

/// Characters (pawn centres) to route round from now on, until set again (empty = none). Traces
/// let characters pass, as they usually move aside; one standing still in a narrow way does not.
void Avoid(std::vector<World::Vec> pawns);

/// Doors that physically stalled this walk count as solid on subsequent sweeps.
void AvoidDoor(void* actor, int index);
void ClearAvoidedDoors();

/// From the next Begin on, until set again: plan as the narrowest body Shepard's collision cylinder
/// takes, through gaps the usual width leaves out. A last resort once nothing else found a way.
void Squeeze(bool on);

/// Spend up to `traceBudget` raycasts on the search. Found/Partial/Failed are final.
Status Step(int traceBudget);

/// The smoothed route (pawn-centre heights), valid after Found or Partial. Partial = it ends at
/// the reachable cell nearest the goal.
const std::vector<World::Vec>& Path();

/// A pawn-sized box slides from one pawn centre to another without hitting anything solid (doors
/// and characters pass: they move). The same sweep the search uses between cells.
bool ClearBetween(const World::Vec& fromCentre, const World::Vec& toCentre);

/// Check the floor as well as body clearance before cutting a corner on a ledge approach.
bool WalkableBetween(const World::Vec& fromCentre, const World::Vec& toCentre);

/// From a reachable lip, validate a short, downward-only step to an authored transition.
/// Returns the supported pawn-centre landing at the marker.
bool DropToTransition(const World::Vec& lip, const World::Vec& marker, World::Vec& landing);

void Cancel();

} // namespace NavGrid
