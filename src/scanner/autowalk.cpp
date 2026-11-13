#include "autowalk.h"

#include "geometry.h"
#include "navgrid.h"
#include "scanner.h"
#include "../log.h"
#include "../speech.h"
#include "../vocab.h"

#include <windows.h>

#include <algorithm>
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
constexpr float kRetargetMove = 300.f;     // a moving target this far from the planned goal: re-plan
constexpr float kStallProgress = 40.f;     // must move this far...
constexpr ULONGLONG kStallWindowMs = 1500; // ...within this long, or the walk is stalled
constexpr ULONGLONG kReplanGapMs = 1000;
constexpr int kMaxReplans = 3;
constexpr float kPartialGain = 1000.f;     // a partial node route must end this much closer (10 m)
constexpr int kMaxLegs = 8;                // partial node routes walked one after another
constexpr float kDoorNear = 350.f;         // a closed door this close to a stall is what stopped it
constexpr float kControlNear = 1500.f;     // its control panel is within 15 m of it
constexpr int kTurnPerFrame = 1100;        // view turn cap, Unreal yaw units (~6 degrees)
constexpr float kInputDeadzone = 0.1f;
constexpr int kGridTracesPerTick = 300;
constexpr ULONGLONG kGateWaitMs = 6000;    // inside a streaming volume: how long to wait for its chunks
constexpr ULONGLONG kGateCheckMs = 200;

enum class Phase { Idle, Planning, Walking };

Phase gPhase = Phase::Idle;
Target gTarget;
std::vector<World::Vec> gRoute;
size_t gNext = 0;
bool gPartial = false;
bool gAnnounce = false; // say "Walking to" once the current plan lands (first plan only)
bool gTriedNodes = false;
int gReplans = 0;
int gLegs = 0;
ULONGLONG gProgressAt = 0;
ULONGLONG gPlannedAt = 0;
World::Vec gProgressPos;

// The goal sits in a part of the level that is streamed out (no collision: the grid cannot see
// it). Walk into the streaming volume that shows it (stairwell, corridor), wait for the chunks,
// then plan the rest.
bool gGating = false;
World::StreamGate gGate;
ULONGLONG gGateWaitAt = 0;  // 0 = still walking to the gate
ULONGLONG gGateCheckAt = 0;

const char* DirectionWord(const World::PlayerView& pv, const World::Vec& to)
{
    return Vocab::ScanDirection[Geo::Sector(Geo::YawDelta(pv.cameraYaw, Geo::YawTo(pv.pos, to)))];
}

// The goal's current position. False when the target actor is gone.
bool Goal(World::Vec& out)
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
        int m = Geo::Meters(Geo::Dist3D(pv.pos, goal));
        Speech::Speak(gPartial ? Vocab::WalkingPartWay(gTarget.name, m) : Vocab::WalkingTo(gTarget.name, m), true);
        gAnnounce = false;
    }
}

void GiveUp(const World::PlayerView& pv, const World::Vec& goal, bool routeEnded)
{
    int m = Geo::Meters(Geo::Dist3D(pv.pos, goal));
    std::string say = routeEnded ? Vocab::WalkRouteEnded(gTarget.name, m, DirectionWord(pv, goal))
                                 : (gAnnounce ? Vocab::WalkNoRoute(gTarget.name, m, DirectionWord(pv, goal))
                                              : Vocab::WalkStuck(gTarget.name, m, DirectionWord(pv, goal)));
    LOG_INFO("AutoWalk: giving up: %s", say.c_str());
    Stop(nullptr);
    World::SetViewYaw(Geo::YawTo(pv.pos, goal));
    Speech::Speak(say, true);
}

// A door the player cannot walk through: closed, and right where the walk stalled. Doors that
// open on approach never stall the walk; one that stays shut is locked or works from a control
// panel. Say so, name the nearest usable object to the door (its panel, as a rule) and select it in
// the scanner, so holding Home walks there. True when that was the case and the walk stopped.
bool BlockedByDoor(const World::PlayerView& pv)
{
    std::vector<World::Entity> all = World::Census();
    const World::Entity* door = nullptr;
    float best = kDoorNear;
    for (const World::Entity& e : all) {
        if (e.kind != World::Kind::Door || _stricmp(e.state.c_str(), "Open") == 0 ||
            _stricmp(e.state.c_str(), "Opened") == 0)
            continue;
        float d = Geo::Dist2D(pv.pos, e.pos);
        if (d < best) {
            best = d;
            door = &e;
        }
    }
    if (!door)
        return false;
    const World::Entity* control = nullptr;
    float bestControl = kControlNear;
    for (const World::Entity& e : all) {
        if (e.kind != World::Kind::Interactive)
            continue;
        float d = Geo::Dist3D(door->pos, e.pos);
        if (d < bestControl) {
            bestControl = d;
            control = &e;
        }
    }
    auto label = [](const World::Entity& e) {
        return e.name.empty() ? std::string(Vocab::ScanKindName[static_cast<int>(e.kind)]) : e.name;
    };
    std::string say = Vocab::WalkBlockedByDoor(label(*door));
    if (control) {
        say += ". " + Vocab::WalkDoorControl(label(*control), Geo::Meters(Geo::Dist3D(pv.pos, control->pos)),
                                             DirectionWord(pv, control->pos));
        Scanner::Select(control->actor, control->index);
    }
    LOG_INFO("AutoWalk: blocked by %s (state '%s', %.0f units)%s%s", label(*door).c_str(), door->state.c_str(), best,
             control ? ", control " : "", control ? label(*control).c_str() : "");
    Stop(nullptr);
    Speech::Speak(say, true);
    return true;
}

// The game's AI route. True when it gives a complete route (partial ones go to the grid).
bool TryNodes(const World::Vec& goal)
{
    gTriedNodes = true;
    std::vector<World::Vec> route;
    bool partial = false;
    if (!World::FindRoute(gTarget.actor, gTarget.index, goal, route, partial)) {
        LOG_INFO("AutoWalk: no AI route to %s [%s]", gTarget.name.c_str(), World::RouteDiagnostics().c_str());
        return false;
    }
    LOG_INFO("AutoWalk: AI route to %s, %zu points%s [%s]", gTarget.name.c_str(), route.size(),
             partial ? " (partial)" : "", World::RouteDiagnostics().c_str());
    // A partial route is worth walking when it ends well closer to the goal: from its end the
    // walker plans again (the grid reaches what the nodes do not).
    if (partial) {
        World::PlayerView pv;
        if (!World::Player(pv) || route.empty() ||
            Geo::Dist2D(route.back(), goal) > Geo::Dist2D(pv.pos, goal) - kPartialGain)
            return false;
    }
    gRoute = std::move(route);
    gPartial = partial;
    return true;
}

void BeginGrid(const World::PlayerView& pv, const World::Vec& goal)
{
    NavGrid::Begin(pv.pos, goal, kArriveReach - 40.f);
    gPhase = Phase::Planning;
    LOG_INFO("AutoWalk: grid planning to %s", gTarget.name.c_str());
}

// Plan from scratch. `useNodes` = try the AI route before the grid (first plans); re-plans after a
// stall go straight to the grid, since the AI route is what just failed.
void Plan(const World::PlayerView& pv, const World::Vec& goal, bool useNodes)
{
    gRoute.clear();
    gNext = 0;
    gPartial = false;
    gPlannedAt = GetTickCount64();
    gGating = false;
    World::StreamGate gate;
    if (World::GateToward(pv.pos, goal, gate)) {
        gGating = true;
        gGate = std::move(gate);
        gGateWaitAt = 0;
        std::string chunks;
        for (const std::string& c : gGate.missing)
            chunks += " " + c;
        LOG_INFO("AutoWalk: %s is streamed out (%s ); via the streaming volume at (%.0f, %.0f, %.0f)",
                 gTarget.name.c_str(), chunks.c_str(), gGate.centre.x, gGate.centre.y, gGate.centre.z);
        if (World::InGate(gGate, pv.pos)) {
            gRoute.push_back(pv.pos); // already inside: just wait for the chunks
            BeginWalking(pv, goal);
            return;
        }
        NavGrid::BeginBox(pv.pos, gGate.centre, gGate.extent);
        gPhase = Phase::Planning;
        return;
    }
    if (World::DirectlyReachable(gTarget.actor, gTarget.index, goal)) {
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
    gPhase = Phase::Idle;
    NavGrid::Cancel();
    World::SetViewYaw(Geo::YawTo(pv.pos, goal));
    LOG_INFO("AutoWalk: arrived at %s", gTarget.name.c_str());
    Speech::Speak(Vocab::WalkArrived(gTarget.name), true);
}

// Movement hook, right before PlayerTick reads the axes.
bool Steer(const World::MoveAxes& real, World::MoveAxes& inj)
{
    if (gPhase == Phase::Idle)
        return false;
    if (std::fabs(real.forward) > kInputDeadzone || std::fabs(real.strafe) > kInputDeadzone) {
        Stop(Vocab::WalkCancelled);
        return false;
    }
    if (gPhase != Phase::Walking)
        return false; // planning: stand still
    World::PlayerView pv;
    if (!World::Player(pv))
        return false;
    World::Vec goal;
    if (!Goal(goal)) {
        Stop(Vocab::WalkTargetGone);
        return false;
    }

    if (Geo::Dist2D(pv.pos, goal) < kArriveReach && std::fabs(goal.z - pv.pos.z) < kArriveHeight) {
        Arrive(pv, goal);
        return false;
    }

    ULONGLONG now = GetTickCount64();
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
    if (!gPartial && !gGating)
        gRoute.back() = goal;

    // A point counts as passed once it is close AND the way on to the next one is open from here;
    // otherwise it is a corner to round first (cutting it walks into the wall it routes around).
    while (gNext + 1 < gRoute.size()) {
        float d = Geo::Dist2D(pv.pos, gRoute[gNext]);
        if (d >= kWaypointReach || (d >= kWaypointClose && !NavGrid::ClearBetween(pv.pos, gRoute[gNext + 1])))
            break;
        gNext++;
    }
    const World::Vec& aim = gRoute[gNext];
    bool finalLeg = gNext + 1 == gRoute.size();

    // A partial route ends at the reachable point nearest the goal: plan the next leg from
    // there, or after enough legs stop and say so.
    if (gPartial && finalLeg && Geo::Dist2D(pv.pos, aim) < kWaypointReach) {
        if (gLegs < kMaxLegs) {
            gLegs++;
            LOG_INFO("AutoWalk: partial route done, planning leg %d", gLegs + 1);
            ResetProgress(pv.pos);
            Plan(pv, goal, true);
            return false;
        }
        GiveUp(pv, goal, true);
        return false;
    }

    // Stall: no real movement for a while. Re-plan on the grid a few times, then say where.
    if (Geo::Dist2D(pv.pos, gProgressPos) > kStallProgress) {
        ResetProgress(pv.pos);
    } else if (now - gProgressAt > kStallWindowMs) {
        if (BlockedByDoor(pv))
            return false;
        if (gReplans < kMaxReplans) {
            gReplans++;
            LOG_INFO("AutoWalk: stalled at point %zu of %zu, grid re-plan %d", gNext, gRoute.size(), gReplans);
            ResetProgress(pv.pos);
            Plan(pv, goal, false);
            return false;
        }
        GiveUp(pv, goal, false);
        return false;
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
    NavGrid::Status st = NavGrid::Step(kGridTracesPerTick);
    if (st == NavGrid::Status::Running)
        return;
    World::PlayerView pv;
    World::Vec goal;
    if (!World::Player(pv))
        return;
    if (!Goal(goal)) {
        Stop(Vocab::WalkTargetGone);
        return;
    }
    if (st == NavGrid::Status::Found || st == NavGrid::Status::Partial) {
        gRoute = NavGrid::Path();
        gPartial = st == NavGrid::Status::Partial;
        if (!gPartial && !gGating)
            gRoute.push_back(goal);
        if (gGating && gRoute.empty()) // the box was reached at once: the route is to stay put
            gRoute.push_back(pv.pos);
        // A partial grid route that barely moves us is no route; try the AI route instead.
        if (gPartial && !gGating && !gTriedNodes && TryNodes(goal)) {
            BeginWalking(pv, goal);
            return;
        }
        if (!gRoute.empty()) {
            BeginWalking(pv, goal);
            return;
        }
    }
    if (!gGating && !gTriedNodes && TryNodes(goal)) {
        BeginWalking(pv, goal);
        return;
    }
    GiveUp(pv, goal, false);
}

} // namespace

void Init()
{
    World::SetMoveHook(Steer);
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
    if (Geo::Dist2D(pv.pos, goal) < kArriveReach && std::fabs(goal.z - pv.pos.z) < kArriveHeight) {
        Arrive(pv, goal);
        return;
    }
    gReplans = 0;
    gLegs = 0;
    gTriedNodes = false;
    gAnnounce = true;
    Plan(pv, goal, true);
}

void Stop(const char* say)
{
    bool was = gPhase != Phase::Idle;
    gPhase = Phase::Idle;
    gGating = false;
    gRoute.clear();
    NavGrid::Cancel();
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
    if (!scannerActive || !World::PlayerHasControl()) {
        Stop(Vocab::WalkStoppedNoControl);
        return;
    }
    if (gPhase == Phase::Planning)
        PumpPlanner();
}

} // namespace AutoWalk
