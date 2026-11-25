#include "autowalk.h"

#include "scanner/autodrive.h"

#include "geometry.h"
#include "navgrid.h"
#include "log.h"
#include "speech.h"
#include "vocab.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

// Route sources, in order:
//   1. straight line, when the engine's own reachability test (a simulated walk) passes;
//   2. a route over the level's path nodes (the network squadmates walk; World::FindRoute
//      searches it itself, as the engine's FindPathToward cannot anchor the player);
//   3. our raycast grid (navgrid.h), when the AI route fails or ends short, and to recover when
//      a walk stalls between sparse nodes.

namespace AutoWalk {

namespace {

constexpr float kWaypointReach = 110.f;    // 2D distance at which a route point counts as passed...
constexpr float kWaypointClose = 40.f;     // ...if the next is in the clear; this close, always
constexpr float kArriveReach = 160.f;      // 2D distance to the goal that counts as arrived
constexpr float kArriveHeight = 220.f;     // ...if also within this height
constexpr float kArriveAbove = 150.f;      // ...and no more than this above the pawn centre (a walkway overhead)
constexpr int kCoverLoop = 3;              // snapped into cover this often at one spot: a stall (a shut door)
constexpr float kCoverLoopNear = 150.f;
constexpr float kRetargetMove = 300.f;     // a moving target this far from the planned goal: re-plan
constexpr float kStallProgress = 40.f;     // must move this far...
constexpr ULONGLONG kStallWindowMs = 1500; // ...within this long, or the walk is stalled
constexpr ULONGLONG kReplanGapMs = 1000;
constexpr int kMaxReplans = 3;
constexpr float kAvoidPawnsNear = 600.f;   // a stall re-plan routes round characters this near (6 m)
constexpr float kPartialGain = 1000.f;     // a partial node route must end this much closer (10 m)
constexpr int kMaxLegs = 8;                // partial node routes walked one after another...
constexpr float kLegGain = 200.f;          // ...each ending at least this much closer (2 m)
constexpr int kTurnPerFrame = 1100;        // view turn cap, Unreal yaw units (~6 degrees)
constexpr float kInputDeadzone = 0.1f;
constexpr int kGridTracesPerStep = 100;
constexpr auto kPlanBudget = std::chrono::milliseconds(8); // planning time per frame (the player waits)
constexpr ULONGLONG kGateWaitMs = 6000;    // inside a streaming volume: how long to wait for its chunks
constexpr ULONGLONG kGateCheckMs = 200;

constexpr float kPanelReach = 100.f;       // at the elevator panel: this close (2D), so the reticle takes it
constexpr float kLiftSameFloor = 500.f;    // an elevator stop on the player's floor: within this height
constexpr float kLiftGain = 400.f;         // ride only when the far stop is this much nearer the target in height
constexpr float kCarHereHeight = 400.f;    // the car (its panel) is at a stop: within this height...
constexpr float kCarHereDist = 1000.f;     // ...and this distance (2D) of the stop's door
constexpr ULONGLONG kCarWaitMs = 45000;    // how long to wait at the door for a called car
constexpr ULONGLONG kRideSettleMs = 700;   // after the ride: let the doors open before planning on

// Idle / Planning / Walking: the usual. Lift: standing at an elevator (waiting for the car, at the
// panel waiting for the player to use it, or riding).
enum class Phase { Idle, Planning, Walking, Lift };

Phase gPhase = Phase::Idle;
Target gTarget;
std::vector<World::Vec> gRoute;
size_t gNext = 0;
bool gPartial = false;
bool gDropApproach = false; // final leg walks off a checked lip to the lower transition
bool gAnnounce = false; // say "Walking to" once the current plan lands (first plan only)
bool gTriedNodes = false;
int gReplans = 0;
int gLegs = 0;
float gLegBest = 0; // closest the walk has come to the goal at the end of a partial leg
ULONGLONG gProgressAt = 0;
ULONGLONG gPlannedAt = 0;
World::Vec gProgressPos;
bool gInCover = false; // snapped into cover this walk and not out yet (logs entry / exit once)
int gCoverSnaps = 0;   // times snapped into cover near gCoverSnapAt
World::Vec gCoverSnapAt;
bool gAvoiding = false; // the grid routes round the characters near (set after a stall)
std::vector<World::Vec> gBlockedSteps; // local to this journey; a sweep can miss a physical blocker
World::Vec gBoardProbePos;
ULONGLONG gBoardProbeAt = 0;

// The goal sits in a part of the level that is streamed out (no collision: the grid cannot see
// it). Walk into the streaming volume that shows it (stairwell, corridor), wait for the chunks,
// then plan the rest.
// The candidates come best first; one the grid cannot reach (behind a wall) gives way to the next.
bool gGating = false;
World::StreamGate gGate;
std::vector<World::StreamGate> gGates; // candidates after gGate, best first

// Before giving up on a target whose way is not found: walk into a nearby volume that shows chunks
// hidden now (each once), then search once more, wide (the way can lead far round).
constexpr float kDetourGateCost = 2500.f; // a detour volume within this straight-line detour (25 m)
std::vector<void*> gDetoured;             // volumes already walked into for that, this journey
bool gWideTried = false;
bool gSqueezed = false; // the narrow-gap search (NavGrid::Squeeze) ran this walk
bool gWideFirst = false; // the wide search ran before the streaming volumes (the goal's floor is shown)
ULONGLONG gGateWaitAt = 0;  // 0 = still walking to the gate
ULONGLONG gGateCheckAt = 0;

// An elevator on the route (another floor of the level, reached only by riding). The walk takes the
// player into the car and stops at its panel; the player uses it; after the ride the walk goes on.
enum class Lift { None, ToDoor, WaitCar, ToPanel, AtPanel, Riding };
Lift gLift = Lift::None;
World::Elevator gElev;
int gSide = 0;          // the stop the player boards at
ULONGLONG gLiftAt = 0;  // when the current Lift step began

const char* DirectionWord(const World::PlayerView& pv, const World::Vec& to)
{
    return Vocab::ScanDirection[Geo::Sector(Geo::YawDelta(pv.cameraYaw, Geo::YawTo(pv.pos, to)))];
}

// The target's current position. False when the target actor is gone.
bool TargetPos(World::Vec& out)
{
    if (!gTarget.actor) {
        out = gTarget.pos;
        return true;
    }
    if (!World::Locate(gTarget.actor, gTarget.index, out))
        return false;
    gTarget.pos = out;
    return true;
}

// Where the walk heads now: the elevator door or panel on an elevator leg, else the target.
bool Goal(World::Vec& out)
{
    if (gLift == Lift::ToDoor) {
        out = gElev.stop[gSide];
        return true;
    }
    if (gLift == Lift::ToPanel)
        return World::Locate(gElev.panel, gElev.panelIndex, out);
    return TargetPos(out);
}

// The car is at the boarding stop: its panel (it rides along) is by that stop's door.
bool CarHere()
{
    World::Vec p;
    if (!gElev.panel || !World::Locate(gElev.panel, gElev.panelIndex, p))
        return false;
    const World::Vec& door = gElev.stop[gSide];
    return std::fabs(p.z - door.z) < kCarHereHeight && Geo::Dist2D(p, door) < kCarHereDist;
}

// An elevator with a stop on the player's floor whose other stop is much nearer the target in
// height; least walking first. Sets gElev/gSide.
bool ChooseElevator(const World::PlayerView& pv, const World::Vec& target)
{
    float best = 0;
    bool found = false;
    for (const World::Elevator& e : World::Elevators()) {
        if (!e.panel)
            continue;
        for (int s = 0; s < 2; s++) {
            const World::Vec& board = e.stop[s];
            const World::Vec& leave = e.stop[1 - s];
            if (std::fabs(pv.pos.z - board.z) > kLiftSameFloor)
                continue;
            float gain = std::fabs(target.z - pv.pos.z) - std::fabs(target.z - leave.z);
            if (gain < kLiftGain)
                continue;
            float cost = Geo::Dist3D(pv.pos, board) + Geo::Dist3D(leave, target);
            if (!found || cost < best) {
                best = cost;
                gElev = e;
                gSide = s;
                found = true;
            }
        }
    }
    return found;
}

// Board: into the car if it is here, else to its door to call it.
void BeginLift()
{
    gLift = CarHere() ? Lift::ToPanel : Lift::ToDoor;
    gLiftAt = GetTickCount64();
    LOG_INFO("AutoWalk: by elevator from (%.0f, %.0f, %.0f) to (%.0f, %.0f, %.0f), car %s", gElev.stop[gSide].x,
             gElev.stop[gSide].y, gElev.stop[gSide].z, gElev.stop[1 - gSide].x, gElev.stop[1 - gSide].y,
             gElev.stop[1 - gSide].z, gLift == Lift::ToPanel ? "here" : "away");
}

// Close enough to the goal, on its floor: a target on a walkway overhead is not reached from below.
bool Near(const World::Vec& pos, const World::Vec& goal, float reach)
{
    float dz = goal.z - pos.z;
    return Geo::Dist2D(pos, goal) < reach && dz < kArriveAbove && dz > -kArriveHeight;
}

void ResetProgress(const World::Vec& pos)
{
    gProgressPos = pos;
    gProgressAt = GetTickCount64();
}

void BeginWalking(const World::PlayerView& pv, const World::Vec& goal)
{
    gNext = 0;
    gPhase = Phase::Walking;
    gPlannedAt = GetTickCount64();
    ResetProgress(pv.pos);
    std::string pts;
    for (const World::Vec& p : gRoute)
        pts += " (" + std::to_string(static_cast<int>(p.x)) + "," + std::to_string(static_cast<int>(p.y)) + ")";
    LOG_INFO("AutoWalk: walking from (%.0f,%.0f) via%s", pv.pos.x, pv.pos.y, pts.c_str());
    if (gAnnounce) {
        World::Vec target = goal;
        TargetPos(target);
        int m = Geo::Meters(Geo::Dist3D(pv.pos, target));
        Speech::Speak(gLift != Lift::None ? Vocab::WalkingByElevator(gTarget.name, m)
                      : gPartial          ? Vocab::WalkingPartWay(gTarget.name, m)
                                          : Vocab::WalkingTo(gTarget.name, m),
                      true);
        gAnnounce = false;
    }
}

void GiveUp(const World::PlayerView& pv, const World::Vec& legGoal, bool routeEnded)
{
    World::Vec goal = legGoal; // speak about the target itself, not an elevator door on the way
    TargetPos(goal);
    int m = Geo::Meters(Geo::Dist3D(pv.pos, goal));
    std::string say = routeEnded ? Vocab::WalkRouteEnded(gTarget.name, m, DirectionWord(pv, goal))
                                 : (gAnnounce ? Vocab::WalkNoRoute(gTarget.name, m, DirectionWord(pv, goal))
                                              : Vocab::WalkStuck(gTarget.name, m, DirectionWord(pv, goal)));
    LOG_INFO("AutoWalk: giving up: %s", say.c_str());
    Stop(nullptr);
    World::SetViewYaw(Geo::YawTo(pv.pos, goal));
    Speech::Speak(say, true);
}

// Only a door physically blocking the stalled step can explain the stall.
bool BlockedByDoor(const World::PlayerView& pv, const World::Vec& aim)
{
    World::PawnShape shape;
    World::Shape(shape);
    const float distance = Geo::Dist2D(pv.pos, aim);
    if (distance < 1.f)
        return false;
    const float scale = std::min(2.f * shape.radius, distance) / distance;
    World::Vec end{pv.pos.x + scale * (aim.x - pv.pos.x), pv.pos.y + scale * (aim.y - pv.pos.y), pv.pos.z};
    const auto hit = World::Trace(pv.pos, end, {shape.radius, shape.radius, shape.halfHeight * 0.5f}, true);
    if (!hit.blocked || !hit.by || !hit.mover || !hit.soft)
        return false;

    const auto all = World::Census();
    const auto door = std::find_if(all.begin(), all.end(), [&](const World::Entity& e) {
        return e.actor == hit.by && e.kind == World::Kind::Door && _stricmp(e.state.c_str(), "Open") != 0 &&
               _stricmp(e.state.c_str(), "Opened") != 0;
    });
    if (door == all.end())
        return false;
    NavGrid::AvoidDoor(door->actor, door->index);
    const World::Entity* control = nullptr;
    for (const auto& gate : World::ClosedGates()) {
        if (gate.doorActor != door->actor || !gate.opensDoor)
            continue;
        for (const auto& e : all)
            if (e.actor == gate.panel && e.kind == World::Kind::Interactive &&
                (!control || Geo::Dist3D(pv.pos, e.pos) < Geo::Dist3D(pv.pos, control->pos)))
                control = &e;
    }
    if (!control && gReplans < kMaxReplans)
        return false; // a shut door without a known control may have a way around
    auto label = [](const World::Entity& e) {
        return e.name.empty() ? std::string(Vocab::ScanKindName[static_cast<int>(e.kind)]) : e.name;
    };
    std::string say = Vocab::WalkBlockedByDoor(label(*door));
    if (control) {
        say += ". " + Vocab::WalkDoorControl(label(*control), Geo::Meters(Geo::Dist3D(pv.pos, control->pos)),
                                             DirectionWord(pv, control->pos));
    }
    LOG_INFO("AutoWalk: blocked by %s (state '%s', %.0f units)%s%s", label(*door).c_str(), door->state.c_str(), Geo::Dist3D(pv.pos, door->pos),
             control ? ", control " : "", control ? label(*control).c_str() : "");
    Stop(nullptr);
    Speech::Speak(say, true);
    return true;
}

// What earlier walks to the current target learnt, kept across stops and restarts (a closed door
// stops the walk; the player opens it and walks on). The goal's area can stream out on the way (its
// nodes go with it): a later plan then finds only a partial route, which aims at the node nearest
// the goal in a straight line, often a dead end below it that the walk already came from.
//  - `points`: the last complete route found (nodes or grid), rejoined from where the player is.
//  - `deadEnds`: ends of partial routes reached already; one ending there again is not walked.
struct KnownRoute {
    void* actor = nullptr;
    int index = -1;
    std::vector<World::Vec> points; // ends at the goal
    std::vector<World::Vec> deadEnds;
    // Streaming volumes walked into on the way. Not entered again: two volumes showing different
    // areas hide each other's, so walking from one to the other and back never ends.
    std::vector<void*> gates;
    World::Vec gatesAt; // where the walk stood when it took the first of them
};
constexpr float kForgetGatesAway = 3000.f; // a new walk this far from there (30 m) may take them again
KnownRoute gKnown;
constexpr float kKnownRouteNear = 600.f; // rejoin the remembered route only from this close (6 m)
constexpr float kDeadEndNear = 300.f;    // a partial route ending this near (2D) a dead end ends there

KnownRoute& Known()
{
    if (gKnown.actor != gTarget.actor || gKnown.index != gTarget.index)
        gKnown = {gTarget.actor, gTarget.index, {}, {}, {}, {}};
    return gKnown;
}

void RememberRoute(const std::vector<World::Vec>& route)
{
    if (route.size() >= 2)
        Known().points = route;
}

bool AtDeadEnd(const World::Vec& p)
{
    const KnownRoute& k = Known();
    return std::any_of(k.deadEnds.begin(), k.deadEnds.end(), [&](const World::Vec& d) {
        return Geo::Dist2D(d, p) < kDeadEndNear && std::fabs(d.z - p.z) < kArriveHeight;
    });
}

void RememberDeadEnd(const World::Vec& at)
{
    if (!AtDeadEnd(at)) {
        Known().deadEnds.push_back(at);
        LOG_INFO("AutoWalk: dead end toward %s at (%.0f, %.0f, %.0f)", gTarget.name.c_str(), at.x, at.y, at.z);
    }
}

bool RejoinKnownRoute(const World::PlayerView& pv, std::vector<World::Vec>& out)
{
    if (Known().points.size() < 2)
        return false;
    // The last point near enough and in plain sight: the player may stand past the first ones.
    for (size_t k = gKnown.points.size() - 1; k-- > 0;) {
        const World::Vec& p = gKnown.points[k];
        if (Geo::Dist2D(pv.pos, p) < kKnownRouteNear && std::fabs(p.z - pv.pos.z) < kArriveHeight &&
            NavGrid::ClearBetween(pv.pos, p)) {
            out.assign(gKnown.points.begin() + static_cast<std::ptrdiff_t>(k), gKnown.points.end());
            return true;
        }
    }
    return false;
}

// A partial route's end on another floor near the goal: the floor under it (or a walkway over
// it), reached by a stair or ramp that can lead far round. Nassana's office on the Presidium's
// embassy level: the AI route ended 5 m below it, a dead end the walk then came back from.
constexpr float kOtherFloorNear = 1500.f; // within 15 m (2D) of the goal
bool OtherFloorByGoal(const World::Vec& end, const World::Vec& goal)
{
    return Geo::Dist2D(end, goal) < kOtherFloorNear && std::fabs(goal.z - end.z) > kArriveHeight;
}

// The goal stands on a floor that is shown: its area is in, so a way there that the search did
// not find is far round rather than in a hidden chunk.
bool GoalFloorShown(const World::Vec& goal)
{
    World::TraceHit h = World::Trace(goal, {goal.x, goal.y, goal.z - kArriveHeight - 100.f}, {}, false);
    return h.blocked;
}

// The game's AI route. True when it gives a route worth walking: complete, or (unless
// `completeOnly`) partial but ending well closer (from its end the walker plans again).
bool TryNodes(const World::Vec& goal, bool completeOnly = false)
{
    gTriedNodes = true;
    std::vector<World::Vec> route;
    bool partial = false;
    World::PlayerView pv;
    if (!World::Player(pv))
        return false;
    if (!World::FindRoute(gTarget.actor, gTarget.index, goal, route, partial)) {
        LOG_INFO("AutoWalk: no AI route to %s [%s]", gTarget.name.c_str(), World::RouteDiagnostics().c_str());
        route.clear();
        partial = true;
    } else {
        LOG_INFO("AutoWalk: AI route to %s, %zu points%s [%s]", gTarget.name.c_str(), route.size(),
                 partial ? " (partial)" : "", World::RouteDiagnostics().c_str());
    }
    if (!partial)
        RememberRoute(route);
    if (route.empty() || (partial && completeOnly))
        return false;
    if (partial && AtDeadEnd(route.back())) {
        LOG_INFO("AutoWalk: that route ends at a dead end walked to before");
        return false;
    }
    if (partial && OtherFloorByGoal(route.back(), goal)) {
        LOG_INFO("AutoWalk: that route ends on another floor by the goal, at (%.0f, %.0f, %.0f)", route.back().x,
                 route.back().y, route.back().z);
        return false;
    }
    if (partial && Geo::Dist2D(route.back(), goal) > Geo::Dist2D(pv.pos, goal) - kPartialGain)
        return false;
    gRoute = std::move(route);
    gPartial = partial;
    return true;
}

// Head for gate gGates.front() (taken off the list): wait if already inside, else plan into its box.
void BeginGate(const World::PlayerView& pv, const World::Vec& goal)
{
    gGating = true;
    gGate = std::move(gGates.front());
    gGates.erase(gGates.begin());
    gGateWaitAt = 0;
    gDetoured.push_back(gGate.actor);
    if (Known().gates.empty())
        Known().gatesAt = pv.pos;
    Known().gates.push_back(gGate.actor);
    std::string chunks;
    for (const std::string& c : gGate.missing)
        chunks += " " + c;
    LOG_INFO("AutoWalk: to %s via the streaming volume at (%.0f, %.0f, %.0f) to show%s; %zu more to try",
             gTarget.name.c_str(), gGate.centre.x, gGate.centre.y, gGate.centre.z, chunks.c_str(), gGates.size());
    if (World::InGate(gGate, pv.pos)) {
        gRoute.clear();
        gRoute.push_back(pv.pos); // already inside: just wait for the chunks
        BeginWalking(pv, goal);
        return;
    }
    NavGrid::BeginBox(pv.pos, gGate.centre, gGate.extent);
    gPhase = Phase::Planning;
}

// The way found so far does not reach the goal. Show hidden chunks nearby (a ramp without collision
// until its chunk is shown), else search wide once. False when both are spent: give up.
bool TryDetour(const World::PlayerView& pv, const World::Vec& goal)
{
    if (gLift != Lift::None)
        return false;
    // The goal's floor is shown: the way up is more likely far round than in a hidden chunk, and
    // a streaming volume can lead off to another area. Search wide first, the volumes after.
    if (!gWideTried && GoalFloorShown(goal)) {
        gWideFirst = true;
        gWideTried = true;
        gGating = false;
        gRoute.clear();
        LOG_INFO("AutoWalk: no way to %s yet; its floor is shown, wide grid search first", gTarget.name.c_str());
        Speech::Speak(Vocab::WalkSearchingFurther, true);
        NavGrid::Begin(pv.pos, goal, kArriveReach - 40.f, NavGrid::kWideExpansions);
        gPhase = Phase::Planning;
        return true;
    }
    gWideFirst = false; // it came first and fell short: the volumes now
    for (World::StreamGate& g : World::DetourGates(pv.pos, goal, kDetourGateCost)) {
        const std::vector<void*>& used = Known().gates;
        if (std::find(gDetoured.begin(), gDetoured.end(), g.actor) != gDetoured.end() ||
            std::find(used.begin(), used.end(), g.actor) != used.end())
            continue;
        gDetoured.push_back(g.actor);
        LOG_INFO("AutoWalk: no way to %s yet; showing hidden chunks first", gTarget.name.c_str());
        gRoute.clear();
        gPartial = false;
        gGates.clear();
        gGates.push_back(std::move(g));
        BeginGate(pv, goal);
        return true;
    }
    if (gWideTried) {
        // Last: as narrow as Shepard gets, through a gap the usual width leaves out.
        if (gSqueezed)
            return false;
        gSqueezed = true;
        NavGrid::Squeeze(true);
        gGating = false;
        gRoute.clear();
        LOG_INFO("AutoWalk: no way to %s yet; wide grid search through narrow gaps", gTarget.name.c_str());
        NavGrid::Begin(pv.pos, goal, kArriveReach - 40.f, NavGrid::kWideExpansions);
        gPhase = Phase::Planning;
        return true;
    }
    gWideTried = true;
    gGating = false;
    gRoute.clear();
    LOG_INFO("AutoWalk: no way to %s yet; wide grid search", gTarget.name.c_str());
    Speech::Speak(Vocab::WalkSearchingFurther, true);
    NavGrid::Begin(pv.pos, goal, kArriveReach - 40.f, NavGrid::kWideExpansions);
    gPhase = Phase::Planning;
    return true;
}

void BeginGrid(const World::PlayerView& pv, const World::Vec& goal)
{
    // Once the way turned out to lead far round, re-plans (a stall, the next leg) search as wide:
    // the usual search ends at the dead end nearest the goal and walks back to it.
    NavGrid::Begin(pv.pos, goal, kArriveReach - 40.f,
                   gWideTried ? NavGrid::kWideExpansions : NavGrid::kUsualExpansions);
    gPhase = Phase::Planning;
    LOG_INFO("AutoWalk: grid planning to %s%s", gTarget.name.c_str(), gWideTried ? " (wide)" : "");
}

// Plan from scratch. `useNodes` = try the AI route before the grid (first plans); re-plans after a
// stall go straight to the grid, since the AI route is what just failed.
void Plan(const World::PlayerView& pv, const World::Vec& goal, bool useNodes)
{
    gDropApproach = false;
    gRoute.clear();
    gNext = 0;
    gPartial = false;
    gPlannedAt = GetTickCount64();
    gGating = false;
    // A complete route found before (this walk or an earlier one to the same target) that passes
    // near: walk on along it rather than search again (a fresh search can only see what is shown).
    // Not after a stall (`useNodes` false): that route is what just stalled.
    if (useNodes && RejoinKnownRoute(pv, gRoute)) {
        LOG_INFO("AutoWalk: on along the route found before to %s, %zu points", gTarget.name.c_str(), gRoute.size());
        gGates.clear();
        BeginWalking(pv, goal);
        return;
    }
    gGates = World::GatesToward(pv.pos, goal);
    const std::vector<void*>& used = Known().gates;
    std::erase_if(gGates, [&](const World::StreamGate& g) {
        return std::find(used.begin(), used.end(), g.actor) != used.end();
    });
    if (!gGates.empty()) {
        // The goal's area is hidden, but its path nodes may be loaded: a complete node route walks
        // there the way a player would, the areas showing as the walk nears them.
        if (useNodes && TryNodes(goal, true)) {
            gGates.clear();
            BeginWalking(pv, goal);
            return;
        }
        BeginGate(pv, goal);
        return;
    }
    if (gBlockedSteps.empty() && World::DirectlyReachable(gTarget.actor, gTarget.index, goal)) {
        LOG_INFO("AutoWalk: direct path to %s", gTarget.name.c_str());
        gRoute.push_back(goal);
        BeginWalking(pv, goal);
        return;
    }
    if (useNodes && TryNodes(goal)) {
        BeginWalking(pv, goal);
        return;
    }
    BeginGrid(pv, goal);
}

void Arrive(const World::PlayerView& pv, const World::Vec& goal)
{
    if (gLift == Lift::ToDoor || gLift == Lift::ToPanel) {
        NavGrid::Cancel();
        gRoute.clear();
        gPhase = Phase::Lift;
        gLiftAt = GetTickCount64();
        World::SetViewYaw(Geo::YawTo(pv.pos, goal));
        if (gLift == Lift::ToDoor) {
            gLift = Lift::WaitCar; // the stop's proximity trigger has called the car
            LOG_INFO("AutoWalk: at the elevator door, waiting for the car");
            Speech::Speak(Vocab::WalkElevatorWait, true);
        } else {
            gLift = Lift::AtPanel;
            LOG_INFO("AutoWalk: at the elevator panel ('%s')", gElev.label[gSide].c_str());
            Speech::Speak(Vocab::WalkElevatorPanel(gElev.label[gSide]), true);
        }
        return;
    }
    gPhase = Phase::Idle;
    NavGrid::Cancel();
    if (!gTarget.vehicle)
        World::SetViewYaw(Geo::YawTo(pv.pos, goal));
    LOG_INFO("AutoWalk: arrived at %s (%.0f, %.0f)", gTarget.name.c_str(), pv.pos.x, pv.pos.y);
    Speech::Speak(Vocab::WalkArrived(gTarget.name), true);
}

// Movement hook, right before PlayerTick reads the axes.
bool Steer(const World::MoveAxes& real, World::MoveAxes& inj)
{
    if (gPhase == Phase::Idle)
        return false;
    bool moving = std::fabs(real.forward) > kInputDeadzone || std::fabs(real.strafe) > kInputDeadzone;
    if (moving && !(gPhase == Phase::Lift && gLift == Lift::Riding)) {
        Stop(Vocab::WalkCancelled);
        return false;
    }
    // Even while the grid is searching, a vehicle in reach can already be boarded.
    if (gPhase != Phase::Walking && !(gPhase == Phase::Planning && gTarget.vehicle && gLift == Lift::None))
        return false; // planning, or at an elevator: stand still
    World::PlayerView pv;
    if (!World::Player(pv))
        return false;
    World::Vec goal;
    if (!Goal(goal)) {
        Stop(Vocab::WalkTargetGone);
        return false;
    }

    // Arrived: close enough, or (a plain target) the use key acts on it now: the reticle is on it and
    // it is in use range, as SFXGameModeDefault.Used/TryEnterVehicle require. A big target like the
    // Mako has its centre out of reach behind its own hull.
    float reach = gLift == Lift::ToPanel ? kPanelReach : kArriveReach;
    bool usable = false;
    if (gLift == Lift::None && gTarget.actor) {
        World::Selection sel;
        usable = World::CurrentSelection(sel) && sel.actor == gTarget.actor && !sel.combat && sel.inUseRange;
    }
    const bool boarding = gLift == Lift::None && gTarget.vehicle;
    const bool reached = gDropApproach
        ? Near(pv.pos, gRoute.back(), reach) && std::fabs(pv.pos.z - gRoute.back().z) < 40.f
        : Near(pv.pos, goal, reach);
    if (usable || (!boarding && reached)) {
        Arrive(pv, goal);
        return false;
    }

    ULONGLONG now = GetTickCount64();
    if (boarding) {
        // The road may pass a boarding spot before it turns toward the hull. Give
        // the reticle time to select the vehicle there, including when it is above us.
        if (gBoardProbeAt && now - gBoardProbeAt < 450) {
            ResetProgress(pv.pos);
            return false;
        }
        if ((!gBoardProbeAt || Geo::Dist3D(pv.pos, gBoardProbePos) >= 150.f) &&
            World::WithinUseRange(gTarget.actor)) {
            const World::TraceHit hit = World::Trace(pv.pos, goal, {}, true);
            if ((!hit.blocked || hit.by == gTarget.actor) && World::FaceCamera(goal, 0.2f)) {
                gBoardProbeAt = now;
                gBoardProbePos = pv.pos;
                LOG_INFO("AutoWalk: facing the vehicle in use range at (%.0f, %.0f, %.0f)", pv.pos.x, pv.pos.y, pv.pos.z);
                ResetProgress(pv.pos);
                return false;
            }
        }
    }
    if (gPhase != Phase::Walking)
        return false;
    if (gGating) {
        if (now - gGateCheckAt >= kGateCheckMs) {
            gGateCheckAt = now;
            if (World::ChunksVisible(gGate.missing)) {
                LOG_INFO("AutoWalk: streamed in, planning on to %s", gTarget.name.c_str());
                ResetProgress(pv.pos);
                Plan(pv, goal, true);
                return false;
            }
        }
        // Inside the volume (or at the end of the route into it): stand and wait.
        bool routeDone = gNext + 1 >= gRoute.size() && Geo::Dist2D(pv.pos, gRoute.back()) < kWaypointClose;
        if (World::InGate(gGate, pv.pos, -kWaypointClose) || routeDone) {
            if (!gGateWaitAt)
                gGateWaitAt = now;
            ResetProgress(pv.pos);
            if (now - gGateWaitAt > kGateWaitMs) {
                LOG_INFO("AutoWalk: the streaming volume did not stream the chunks in");
                if (!TryDetour(pv, goal))
                    GiveUp(pv, goal, false);
            }
            return false;
        }
    }
    if (!gGating && !gPartial && Geo::Dist2D(gRoute.back(), goal) > kRetargetMove && now - gPlannedAt > kReplanGapMs) {
        LOG_INFO("AutoWalk: target moved, re-planning");
        Plan(pv, goal, true);
        return false;
    }
    if (!gPartial && !gGating && !gDropApproach)
        gRoute.back() = goal;

    // A point counts as passed once it is close AND the way on to the next one is open from here;
    // otherwise it is a corner to round first (cutting it walks into the wall it routes around).
    while (gNext + 1 < gRoute.size()) {
        float d = Geo::Dist2D(pv.pos, gRoute[gNext]);
        if (d >= kWaypointReach)
            break;
        if (d >= kWaypointClose && (gDropApproach ? !NavGrid::WalkableBetween(pv.pos, gRoute[gNext + 1])
                                                  : !NavGrid::ClearBetween(pv.pos, gRoute[gNext + 1])))
            break;
        gNext++;
    }
    const World::Vec& aim = gRoute[gNext];
    bool finalLeg = gNext + 1 == gRoute.size();

    // A partial route ends at the reachable point nearest the goal: plan the next leg from
    // there, or after enough legs stop and say so.
    if (gPartial && finalLeg && Geo::Dist2D(pv.pos, aim) < kWaypointReach) {
        // The nearest this route could get: a later partial route ending here again is no way on.
        RememberDeadEnd(aim);
        // A leg that brought us no closer would only be planned again the same way.
        float left = Geo::Dist3D(pv.pos, goal);
        bool gained = left < gLegBest - kLegGain;
        gLegBest = std::min(gLegBest, left);
        if (gained && gLegs < kMaxLegs) {
            gLegs++;
            LOG_INFO("AutoWalk: partial route done, planning leg %d", gLegs + 1);
            ResetProgress(pv.pos);
            Plan(pv, goal, true);
            return false;
        }
        if (!TryDetour(pv, goal))
            GiveUp(pv, goal, true);
        return false;
    }

    // Stall: no real movement for a while. Re-plan on the grid a few times, then say where.
    if (Geo::Dist2D(pv.pos, gProgressPos) > kStallProgress) {
        ResetProgress(pv.pos);
    } else if (now - gProgressAt > kStallWindowMs) {
        if (BlockedByDoor(pv, aim))
            return false;
        if (gReplans < kMaxReplans) {
            gReplans++;
            // A character standing in the way (traces let characters through) is the usual cause:
            // route round everyone standing near, for the rest of this walk.
            std::vector<World::Vec> pawns = World::PawnsNear(pv.pos, kAvoidPawnsNear);
            LOG_INFO("AutoWalk: stalled at point %zu of %zu, grid re-plan %d, round %zu characters near", gNext,
                     gRoute.size(), gReplans, pawns.size());
            // Keep the failed heading out of both the grid search and its smoothed
            // route. A step sideways can clear a corner that repeated sweeps allow.
            float distance = Geo::Dist2D(pv.pos, aim);
            if (distance > 1.f) {
                const float scale = std::min(60.f, distance) / distance;
                gBlockedSteps.push_back({pv.pos.x + (aim.x - pv.pos.x) * scale,
                                         pv.pos.y + (aim.y - pv.pos.y) * scale, pv.pos.z});
                Known().points.clear();
            }
            gAvoiding = !pawns.empty();
            pawns.insert(pawns.end(), gBlockedSteps.begin(), gBlockedSteps.end());
            NavGrid::Avoid(std::move(pawns));
            ResetProgress(pv.pos);
            Plan(pv, goal, false);
            return false;
        }
        GiveUp(pv, goal, false);
        return false;
    }

    // Brushing a low wall snaps Shepard into cover, which holds the walk against the wall. Leave it
    // as the exit-cover key does, and push away from the wall (in cover, holding the stick away from
    // it is the game's own way out). Checked after the stall test: no progress reset, so one that
    // cannot get out still ends as a stall (re-plan, then "stuck") instead of standing there.
    World::Vec away;
    if (World::LeaveCoverIfIn(away)) {
        if (!gInCover) {
            LOG_INFO("AutoWalk: snapped into cover at (%.0f, %.0f), leaving it", pv.pos.x, pv.pos.y);
            // Snapping back into the same cover again and again (pressing on a door that stays
            // shut) moves the pawn to and fro too far for the stall test: count it as a stall.
            if (gCoverSnaps > 0 && Geo::Dist2D(pv.pos, gCoverSnapAt) > kCoverLoopNear)
                gCoverSnaps = 0;
            if (gCoverSnaps++ == 0)
                gCoverSnapAt = pv.pos;
            if (gCoverSnaps >= kCoverLoop) {
                LOG_INFO("AutoWalk: back in that cover %d times: stalled", gCoverSnaps);
                gCoverSnaps = 0;
                gProgressAt = 0;
            }
        }
        gInCover = true;
        World::Vec off{pv.pos.x + away.x * 100.f, pv.pos.y + away.y * 100.f, pv.pos.z};
        float rel = Geo::YawToRadians(Geo::YawDelta(pv.cameraYaw, Geo::YawTo(pv.pos, off)));
        inj.forward = std::cos(rel);
        inj.strafe = std::sin(rel);
        return true;
    }
    if (gInCover) {
        LOG_INFO("AutoWalk: out of cover at (%.0f, %.0f)", pv.pos.x, pv.pos.y);
        gInCover = false;
    }

    int want = Geo::YawTo(pv.pos, aim);
    int turn = std::clamp(Geo::YawDelta(pv.yaw, want), -kTurnPerFrame, kTurnPerFrame);
    if (turn)
        World::SetViewYaw(pv.yaw + turn);

    float rel = Geo::YawToRadians(Geo::YawDelta(pv.cameraYaw, want));
    inj.forward = std::cos(rel);
    inj.strafe = std::sin(rel);
    return true;
}

void PumpPlanner()
{
    // The player stands still while this runs: spend a few milliseconds of each frame on it rather
    // than a fixed trace count (a cheap trace count made a long search take seconds).
    auto until = std::chrono::steady_clock::now() + kPlanBudget;
    NavGrid::Status st;
    do
        st = NavGrid::Step(kGridTracesPerStep);
    while (st == NavGrid::Status::Running && std::chrono::steady_clock::now() < until);
    if (st == NavGrid::Status::Running)
        return;
    World::PlayerView pv;
    World::Vec goal;
    // Hemmed in by the characters routed round (a crowd, a squadmate at each side): no first step
    // at all. Route through them again; they usually step aside.
    if (st == NavGrid::Status::Failed && gAvoiding && !gGating && World::Player(pv) && Goal(goal)) {
        LOG_INFO("AutoWalk: no way round the characters near; planning through them");
        gAvoiding = false;
        NavGrid::Avoid(gBlockedSteps);
        BeginGrid(pv, goal);
        return;
    }
    if (!World::Player(pv))
        return;
    if (!Goal(goal)) {
        Stop(Vocab::WalkTargetGone);
        return;
    }
    // This gate is out of reach (the search ran out inside walls before its box): try the next.
    if (gGating && st != NavGrid::Status::Found) {
        LOG_INFO("AutoWalk: the streaming volume at (%.0f, %.0f, %.0f) is out of reach", gGate.centre.x,
                 gGate.centre.y, gGate.centre.z);
        if (!gGates.empty()) {
            BeginGate(pv, goal);
            return;
        }
        // No volume within the grid's reach (a shut door on the way): the game's own route, partial
        // since the goal's chunk is hidden, still leads toward it, usually through that volume (Peak
        // 15: from the reactor lift round to the roof lift). Walk it; its end plans the next leg.
        // Plan tried it only for a complete route.
        gGating = false;
        if (TryNodes(goal)) {
            BeginWalking(pv, goal);
            return;
        }
        gGating = true;
        if (TryDetour(pv, goal))
            return;
    }
    if (!gGating && gLift == Lift::None && gTarget.transition &&
        (st == NavGrid::Status::Partial || st == NavGrid::Status::Failed)) {
        const auto& approach = NavGrid::Path();
        const World::Vec lip = approach.empty() ? pv.pos : approach.back();
        World::Vec landing;
        if (NavGrid::DropToTransition(lip, goal, landing)) {
            gRoute = approach;
            gRoute.push_back(landing);
            gPartial = false;
            gDropApproach = true;
            LOG_INFO("AutoWalk: transition drop from (%.0f, %.0f, %.0f) to (%.0f, %.0f, %.0f)",
                     lip.x, lip.y, lip.z, landing.x, landing.y, landing.z);
            BeginWalking(pv, goal);
            return;
        }
    }
    if (st == NavGrid::Status::Found || st == NavGrid::Status::Partial) {
        gRoute = NavGrid::Path();
        gPartial = st == NavGrid::Status::Partial;
        if (!gPartial && !gGating) {
            gRoute.push_back(goal);
            RememberRoute(gRoute);
        }
        if (gGating && gRoute.empty()) // the box was reached at once: the route is to stay put
            gRoute.push_back(pv.pos);
        // A partial grid route that barely moves us is no route; try the AI route instead.
        if (gPartial && !gGating && !gTriedNodes && TryNodes(goal)) {
            BeginWalking(pv, goal);
            return;
        }
        // A partial grid route that ends hardly nearer (a dead end by the goal, a balcony below it)
        // is not worth walking: search wide first (the way up can lead far round).
        if (gPartial && !gGating && (!gWideTried || gWideFirst) && !gRoute.empty() &&
            (Geo::Dist2D(gRoute.back(), goal) > Geo::Dist2D(pv.pos, goal) - kPartialGain || AtDeadEnd(gRoute.back()) ||
             OtherFloorByGoal(gRoute.back(), goal)) &&
            TryDetour(pv, goal))
            return;
        if (!gRoute.empty()) {
            BeginWalking(pv, goal);
            return;
        }
    }
    if (!gGating && !gTriedNodes && TryNodes(goal)) {
        BeginWalking(pv, goal);
        return;
    }
    if (!TryDetour(pv, goal))
        GiveUp(pv, goal, false);
}

// A fresh plan to the target (walk start, and after an elevator ride): by elevator when the target
// is on another floor one serves, else on foot.
void PlanJourney(const World::PlayerView& pv, const World::Vec& target)
{
    gBlockedSteps.clear();
    gBoardProbeAt = 0;
    gReplans = 0;
    gLegs = 0;
    gInCover = false;
    gCoverSnaps = 0;
    gTriedNodes = false;
    gDetoured.clear();
    gWideTried = false;
    gWideFirst = false;
    gSqueezed = false;
    NavGrid::Squeeze(false);
    NavGrid::ClearAvoidedDoors();
    NavGrid::Avoid({});
    gAvoiding = false;
    gLift = Lift::None;
    if (ChooseElevator(pv, target))
        BeginLift();
    World::Vec goal = target;
    Goal(goal);
    gLegBest = Geo::Dist3D(pv.pos, goal);
    Plan(pv, goal, true);
}

// Standing at an elevator: wait for the car, for the player to use the panel, for the ride to end.
void PumpLift()
{
    ULONGLONG now = GetTickCount64();
    World::PlayerView pv;
    switch (gLift) {
    case Lift::WaitCar:
        if (CarHere()) {
            if (!World::Player(pv))
                return;
            LOG_INFO("AutoWalk: the elevator car is here");
            gLift = Lift::ToPanel;
            World::Vec goal;
            if (!Goal(goal)) {
                Stop(Vocab::WalkTargetGone);
                return;
            }
            gReplans = 0;
            gLegBest = Geo::Dist3D(pv.pos, goal);
            Plan(pv, goal, true);
        } else if (now - gLiftAt > kCarWaitMs) {
            Stop(Vocab::WalkElevatorNoCar);
        }
        return;
    case Lift::AtPanel:
        if (World::InElevator()) {
            LOG_INFO("AutoWalk: riding the elevator");
            gLift = Lift::Riding;
            gLiftAt = now;
        }
        return;
    case Lift::Riding:
        if (World::InElevator()) {
            gLiftAt = now;
            return;
        }
        if (now - gLiftAt < kRideSettleMs || !World::PlayerHasControl() || !World::Player(pv))
            return;
        LOG_INFO("AutoWalk: ride over, on to %s", gTarget.name.c_str());
        {
            World::Vec target;
            if (!TargetPos(target)) {
                Stop(Vocab::WalkTargetGone);
                return;
            }
            gAnnounce = true;
            PlanJourney(pv, target);
        }
        return;
    default:
        return;
    }
}

} // namespace

void Init()
{
    // One movement hook for both: auto-drive in the Mako, auto-walk on foot.
    World::SetMoveHook([](const World::MoveAxes& real, World::MoveAxes& inj) {
        return AutoDrive::Steer(real, inj) || Steer(real, inj);
    });
}

void Start(const Target& target)
{
    Stop(nullptr);
    if (!World::PlayerHasControl()) {
        Speech::Speak(Vocab::WalkCannotNow, true);
        return;
    }
    World::PlayerView pv;
    if (!World::Player(pv))
        return;
    gTarget = target;
    World::Vec goal;
    if (!Goal(goal)) {
        Speech::Speak(Vocab::WalkTargetGone, true);
        return;
    }
    if (!gTarget.vehicle && Near(pv.pos, goal, kArriveReach)) {
        Arrive(pv, goal);
        return;
    }
    gAnnounce = true;
    if (!Known().gates.empty() && Geo::Dist2D(pv.pos, Known().gatesAt) > kForgetGatesAway)
        Known().gates.clear(); // a walk from elsewhere: those volumes may lead on from here
    PlanJourney(pv, goal);
}

void Stop(const char* say)
{
    bool was = gPhase != Phase::Idle;
    gPhase = Phase::Idle;
    gGating = false;
    gGates.clear();
    gLift = Lift::None;
    gRoute.clear();
    NavGrid::Cancel();
    NavGrid::ClearAvoidedDoors();
    NavGrid::Avoid({});
    gAvoiding = false;
    if (was)
        LOG_INFO("AutoWalk: stopped%s%s", say ? ": " : "", say ? say : "");
    if (was && say)
        Speech::Speak(say, true);
}

bool Walking() { return gPhase != Phase::Idle; }

void OnTick(bool scannerActive)
{
    if (gPhase == Phase::Idle)
        return;
    // The ride takes control away (elevator camera, banter): that is the walk going to plan.
    bool riding = gPhase == Phase::Lift &&
                  (gLift == Lift::Riding || (gLift == Lift::AtPanel && World::InElevator()));
    if (!riding && (!scannerActive || !World::PlayerHasControl())) {
        Stop(Vocab::WalkStoppedNoControl);
        return;
    }
    if (gPhase == Phase::Planning)
        PumpPlanner();
    else if (gPhase == Phase::Lift)
        PumpLift();
}

} // namespace AutoWalk
