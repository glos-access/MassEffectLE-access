#pragma once

// The Mako's route planner. Mako worlds are open terrain with no navigation data, and a canyon
// winds: steering at the target from what the next few metres look like runs the Mako into rock.
// So before driving, an A* search over 4 m cells finds a way, discovered on demand with engine
// raycasts (World::Trace): each cell's ground is probed (height, slope), each step across sweeps a
// hull-sized box (rock, walls, buildings) and checks the grade (cliffs, drops), and cells in lava or
// kill volumes (World::Hazards) are never entered.
//
// The search runs in slices (Step) so a long plan spreads over frames. GAME THREAD ONLY.

#include "game/world.h"

#include <vector>

namespace DriveGrid {

enum class Status { Idle, Running, Found, Partial, Failed };

/// Begin a search from the hull's origin to within `reach` (2D) of goal. Hazard boxes that contain
/// `from` are ignored (the Mako must be able to drive out of a loose bound it already sits in).
/// `blocked`: points to keep at least 6 m clear of (where the Mako got stuck).
/// `climb`: slopes up to about 60 degrees are drivable, at a cost that grows with the grade (the
/// gentlest way out of a basin the normal search found walled in; steep legs need the jump jets).
void Begin(const World::Vec& from, const World::Vec& goal, float reach, std::vector<World::Hazard> hazards,
           std::vector<World::Vec> blocked, bool climb = false, float goalHalfHeight = -1.f);

/// The grade (rise over run) above which a leg of a route counts as a climb.
float MaxGrade();

/// Spend up to `traceBudget` raycasts on the search. Found/Partial/Failed are final.
Status Step(int traceBudget);

/// The route as ground points (smoothed), valid after Found or Partial (Partial: it ends at the
/// reachable cell nearest the goal).
const std::vector<World::Vec>& Path();

/// The route leg ending at this point runs within 8 m of a drop-off (a road along a cliff): the
/// driver keeps it slow, since a spin there goes over the edge.
bool AlongDrop(const World::Vec& legEnd);

/// Where searches met doors that open by themselves as the Mako comes near (kept across searches):
/// the driver slows before one on its route so it has time to open.
const std::vector<World::Vec>& DoorSpots();

/// Cells the last search expanded (a search that dies within a few: the start had no ground).
int Expansions();

/// After Partial/Failed: the search ran out of drivable cells (the goal is walled off), rather than
/// out of its expansion budget.
bool Exhausted();

/// After an exhausted search, find a reached hull position on the way up/down where a
/// streaming volume will take over and replace Path() with the route to that cell.
bool RampGate(const World::Vec& goal, const std::vector<void*>& used, World::StreamGate& out);

/// After a finished search: how far (2D) its route's end, the reached cell nearest the goal, is from it.
float EndDistance();

/// Did the last finished search reach a cell within `margin` of this box (2D)? A closed gate on the
/// edge of the reachable area.
bool Touches(const World::Vec& centre, const World::Vec& extent, float margin);

void Cancel();

} // namespace DriveGrid
