#include "autodrive.h"

#include "scanner/drivegrid.h"
#include "scanner/geometry.h"
#include "scanner/scanner.h"
#include "input_arbiter.h"
#include "input_arbiter.h"
#include "log.h"
#include "mod_keys.h"
#include "sfx.h"
#include "sfx.h"
#include "speech.h"
#include "vocab.h"

#include <windows.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string>
#include <vector>

// Input: the movement axes reach the vehicle as PlayerInput.RawJoyUp/RawJoyRight (copied from
// aBaseY/aStrafe), then BioPlayerController.PlayerDriving.PlayerMove: with the camera-relative
// steering option the (right, up) input vector is turned by -camera yaw and +hull yaw first
// (ProcessDrive gets the result), otherwise it goes in as throttle and steering directly. The
// driver works in the hull's frame (steer, throttle) and undoes that turn, so the camera stays free.
//
// Route: DriveGrid plans one over the terrain first (a few frames), then the driver steers at the
// next route point. A partial route (the search ran out) is driven to its end and planned again.

namespace AutoDrive {

namespace {

constexpr float kArriveReach = 1500.f;     // 2D distance that counts as arrived (15 m)
constexpr float kMarkerHeight = 450.f;     // allow a marker above the road, but not on the next deck
constexpr float kGateMargin = 1200.f;      // a closed gate this near the reached area walls it in
constexpr float kGateMinWidth = 450.f;     // ...if at least this wide (the hull is about 3 m)
constexpr int kPlanTraces = 1500;          // raycasts per frame the planner may spend
constexpr float kPointReach = 700.f;       // a route point this near is passed (7 m)
constexpr float kGateEndReach = 150.f;     // ...but the end of a route into a streaming volume (1.5 m)
constexpr float kGateMinReach = 300.f;     // a search toward a streaming volume ends this near its centre
constexpr float kStreamHull = 150.f;       // the Mako's hull is in the volume when its centre is this near
constexpr float kOffRoute = 1500.f;        // further than this off the route leg: plan again
constexpr int kSteerFull = 5461;           // heading error that gets full steering (30 degrees)
// Speed (units/s; 1000 = 36 km/h): flat out with the boosters on straights, as a sighted driver
// goes; slower only for corners, sharp turns, the lava's edge and the goal, braking for each as late
// as the Mako can still slow down in time (kDecel).
constexpr float kCruise = 4000.f;          // no limit of our own: full throttle
constexpr float kBendSpeed = 900.f;        // facing 60 degrees or more off the route
// Along a drop-off (Noveria's highway on its cliffs): no boost and this at most. A Mako at full
// speed that hits a bump on a bend spins, and went over the edge (2026-11-15).
constexpr float kDropSpeed = 1700.f;
constexpr float kDoorSpeed = 600.f;    // through a door that opens by itself (it opens as the Mako nears)
constexpr float kDoorNear = 500.f;     // a door spot this near a route leg is on the route
constexpr float kDoorHeight = 800.f;   // ...and within this height of it
constexpr float kDecel = 1200.f;           // braking we count on (units/s^2) when slowing for what comes
constexpr float kCornerAhead = 8000.f;     // corners this far along the route are braked for
constexpr float kArriveSpeed = 700.f;      // speed at arriving reach of the goal
constexpr float kBoostClearSpeed = 2200.f; // boost on a straight only when nothing ahead asks for less than this
constexpr ULONGLONG kBoostMinOnMs = 1000;  // boosters held at least this long once on...
constexpr ULONGLONG kBoostMinOffMs = 600;  // ...and released at least this long once off
constexpr float kLavaSpeed = 1100.f;       // the hull less than kLavaHigh over a lava box's top
constexpr float kLavaHigh = 500.f;
constexpr float kOffLegSpeed = 1400.f;     // further than kOffLeg off the route leg
constexpr float kOffLeg = 1000.f;
constexpr float kSpeedGain = 300.f;        // throttle = (wanted - speed) / this; below zero brakes
constexpr float kLookTime = 0.7f;          // steer at the route point this many seconds ahead...
constexpr float kLookMax = 2200.f;         // ...but no further than this
constexpr float kCarrotMin = 1200.f;       // the steering target slides along the route at least this far ahead
constexpr float kYawDamp = 0.3f;           // steer on the heading this many seconds ahead at the hull's turn rate
constexpr int kTurnErr = 110;              // facing further off than this (degrees) when slow: back and turn
constexpr int kTurnDoneErr = 50;
constexpr float kTurnSpeed = 400.f;
constexpr int kEdgeTurnErr = 60;           // facing further off than this toward an edge: stop and turn
constexpr ULONGLONG kTurnLegMs = 1500;     // a turn goes back and forth (a K-turn) in legs this long
constexpr ULONGLONG kTurnMs = 9000;        // ...for at most this long, then it counts as stuck
constexpr float kStallProgress = 400.f;    // must move this far (4 m)...
constexpr ULONGLONG kStallWindowMs = 3000; // ...within this long, or the Mako is stuck
constexpr ULONGLONG kReverseMs = 1500;     // stuck: back up this long, then plan round that spot
constexpr float kStuckAhead = 500.f;       // the spot to route round: this far ahead of the hull
constexpr int kMaxStalls = 6;              // stuck this often without getting closer: give up
constexpr float kJetsLavaClear = 2500.f;  // no jump jets this near over a lava box (25 m)
constexpr ULONGLONG kJetsMs = 800;         // beached: jump jets this long while backing off
constexpr float kBoostGrade = 0.35f;       // an uphill leg steeper than this (about 20 degrees): boosters on
constexpr float kPrePlan = 4000.f;         // a partial route's next stretch is planned this far before its end
constexpr float kPrePlanLift = 150.f;      // ...from just over its end point (the search traces down from there)
constexpr float kClimbNearMiss = 6000.f;   // a search ending this near the goal (60 m) tries a climb...
constexpr float kClimbSkipGain = 5000.f;   // a walled-off search that got this much nearer (50 m) is driven, not climbed
constexpr float kNearestStop = 6000.f;     // ...and giving up this near says it is as close as the Mako gets
constexpr int kMaxReplans = 4;             // partial routes in a row without getting closer: give up
constexpr float kStallGain = 2000.f;       // getting this much closer (20 m) forgives stalls and replans
constexpr float kBrakeSpeed = 150.f;       // arrived: brake until slower than this
constexpr ULONGLONG kBrakeMs = 1500;
constexpr float kInputDeadzone = 0.1f;
constexpr ULONGLONG kGateWaitMs = 6000;     // in a streaming volume: wait this long for its chunks to show
constexpr ULONGLONG kTelemetryMs = 1000;   // driving state to the log this often
constexpr ULONGLONG kFlippedMs = 1500;     // upside down this long counts as flipped
constexpr float kHazardMargin = 350.f;
constexpr ULONGLONG kPauseMs = 15000;      // control lost (autosave, a short scene): wait this long to resume
constexpr ULONGLONG kOffRouteGraceMs = 2000; // no off-route replanning this soon after a plan
constexpr int kQuickFailRetries = 3;       // a search dead at once (mid-jump: no ground): retry this often
constexpr ULONGLONG kRetryMs = 600;
constexpr float kHazardSteps[] = {300.f, 700.f, 1100.f, 1500.f, 1900.f}; // points checked along a heading
constexpr float kEdgeSteps[] = {250.f, 500.f, 800.f}; // turning or backing: ground looked for this far that way...
constexpr float kEdgeHazardMargin = 200.f;  // ...and deadly volumes this near those points
constexpr float kEdgeHazardAbove = 250.f;   // (the hull rides this far above a volume at ground level)
constexpr float kEdgeDrop = 1000.f;            // ...within this far below the hull, or it is an edge

// Circling (ToggleCircle).
constexpr float kCircleRadius = 4500.f;    // orbit this far from the target (45 m)...
constexpr float kCircleMin = 2000.f;       // ...and nearer than this, head straight out
constexpr float kCircleCorrMax = 50.f;     // degrees of the heading spent pulling back onto the radius
constexpr ULONGLONG kCircleLostMs = 2500;  // no target this long: stop
constexpr ULONGLONG kDodgeMs = 1300;       // a spit warned: swerve out with boost this long
constexpr float kDodgeOut = 55.f;          // ...this many degrees outward of the orbit
constexpr ULONGLONG kCircleProbeMs = 250;  // rock / lava ahead checked this often
constexpr float kCircleProbe = 1600.f;     // ...this far ahead
constexpr ULONGLONG kCircleFlipMs = 2500;  // the orbit turns round at most this often
constexpr ULONGLONG kCircleStallMs = 2000; // moved less than kStallProgress in this long: stuck
constexpr ULONGLONG kCircleBackMs = 1000;  // stuck: back away this long, then orbit the other way

enum class Phase { Idle, Plan, Drive, Turn, Reverse, Brake };

// The speed to take a corner of this many degrees at: none below 35, 1300 at 60, 700 at 110 and up.
float CornerSpeed(float deg)
{
    if (deg < 35.f)
        return kCruise;
    if (deg < 60.f)
        return 2200.f - (2200.f - 1300.f) * (deg - 35.f) / 25.f;
    return std::max(700.f, 1300.f - (1300.f - 700.f) * (deg - 60.f) / 50.f);
}

// The most speed now from which braking at kDecel still gets down to `v` within `dist`.
float BrakeFor(float v, float dist) { return std::sqrt(v * v + 2.f * kDecel * std::max(0.f, dist)); }

Phase gPhase = Phase::Idle;
Target gTarget;
std::vector<World::Vec> gRoute;
size_t gNext = 0;            // the route point steered at
ULONGLONG gPhaseUntil = 0;
ULONGLONG gJetsUntil = 0;   // recovery: jump jets on until then
float gRevSteer = 0;         // recovery: steering while backing up
bool gTurnHeld = false;       // turning on the spot: both ways unsafe, holding still
bool gEdgeBraking = false;    // braking: facing off the route toward an edge
ULONGLONG gTurnStart = 0;
ULONGLONG gProgressAt = 0;
World::Vec gProgressPos;
int gStalls = 0;
int gReplans = 0;
float gBest = 0;             // nearest the drive has come to the target
ULONGLONG gTelemetryAt = 0;
bool gBoosting = false;      // the boosters are held
ULONGLONG gBoostChangedAt = 0; // ...since (or released since)
ULONGLONG gBoostSeenAt = 0;  // the boost decision last ran (driving)
int gLastBodyYaw = 0;        // the hull's heading last tick, for its turn rate...
ULONGLONG gLastYawAt = 0;    // ...and when (0: none yet)
float gYawRate = 0;          // smoothed, yaw units per second (+ = turning right)
ULONGLONG gFlippedSince = 0; // when the hull turned upside down (0: it is not)
std::vector<World::Vec> gStuckSpots;
std::vector<World::Hazard> gHazards;
ULONGLONG gPausedAt = 0;     // control lost at (0: not paused)
ULONGLONG gPlannedAt = 0;
ULONGLONG gRetryAt = 0;      // a quick-failed search runs again at (0: none pending)
int gQuickFails = 0;
bool gClimbPlan = false;     // the running/last search is a climb search
bool gClimbRoute = false;    // the route being driven came from one
std::vector<World::Vec> gClimbFallback; // the normal search's partial route a climb search replaced
bool gPlanning = false;      // a search is running (in Phase::Plan, or behind the driving)
bool gRoutePartial = false;  // the route being driven ends short of the goal
World::Vec gPlanFrom;        // where the running search starts
bool gCircle = false;        // circling the auto-aim target
World::Vec gCircleCentre;    // where the target was last seen
ULONGLONG gCircleSeenAt = 0;
int gCircleDir = 1;          // +1: the orbit runs clockwise seen from above (yaw grows), -1 the other way
ULONGLONG gDodgeUntil = 0;
ULONGLONG gCircleProbeAt = 0;
ULONGLONG gCircleFlipAt = 0;
ULONGLONG gCircleBackUntil = 0;
ULONGLONG gCircleTelemetryAt = 0;
bool gPlanFromEnd = false;   // ...the end of the route being driven (it continues it)
// The target's area is streamed out (no ground to plan over): drive into the streaming volume that
// shows it first, as auto-walk does (Noveria: the road past the garage airlock shows from inside it).
bool gGating = false;
World::StreamGate gGate;
ULONGLONG gGateInAt = 0;          // the Mako got inside the volume at (0: not yet)
std::vector<void*> gUsedGates;    // volumes driven into on this drive

int Deg(int degrees) { return degrees * 65536 / 360; }

World::Vec Ahead(const World::Vec& p, int yaw, float d)
{
    const float r = Geo::YawToRadians(yaw);
    return {p.x + std::cos(r) * d, p.y + std::sin(r) * d, p.z};
}

bool Inside(const World::Hazard& h, const World::Vec& p, float margin)
{
    return std::fabs(p.x - h.centre.x) <= h.extent.x + margin && std::fabs(p.y - h.centre.y) <= h.extent.y + margin &&
           std::fabs(p.z - h.centre.z) <= h.extent.z + margin + 300.f;
}

// Lava between the Mako and a point just ahead on this heading (boxes holding the Mako skipped).
bool HazardAhead(const World::Vec& pos, int yaw)
{
    for (const World::Hazard& h : gHazards) {
        if (h.shaped || Inside(h, pos, 0))
            continue;
        for (float d : kHazardSteps)
            if (Inside(h, Ahead(pos, yaw, d), kHazardMargin))
                return true;
    }
    return false;
}

// A lava box under the Mako's position, less than kJetsLavaClear below it.
bool LavaBelow(const World::Vec& pos)
{
    for (const World::Hazard& h : gHazards)
        if (!h.shaped && std::fabs(pos.x - h.centre.x) <= h.extent.x + kHazardMargin &&
            std::fabs(pos.y - h.centre.y) <= h.extent.y + kHazardMargin &&
            pos.z - (h.centre.z + h.extent.z) < kJetsLavaClear)
            return true;
    return false;
}

// Would moving this way (forward, or backing) for a few metres take the Mako into a deadly volume or
// off an edge? Turning on the spot and backing out of a stall go by the hull, not the route: on
// Feros' skyway a K-turn backed off the side into the kill trigger (BIOA_WAR40, 2026-11-20).
bool UnsafeWay(const World::PlayerView& pv, bool back)
{
    const int yaw = (pv.bodyYaw + (back ? 32768 : 0)) & 0xFFFF;
    for (float d : kEdgeSteps) {
        const World::Vec p = Ahead(pv.pos, yaw, d);
        // At the hull's height only: HazardAhead's height slack takes in the kill box under the
        // skyway's deck too, which would make every way unsafe up there.
        for (const World::Hazard& h : gHazards)
            if (!h.shaped && !Inside(h, pv.pos, 0) && std::fabs(p.x - h.centre.x) <= h.extent.x + kEdgeHazardMargin &&
                std::fabs(p.y - h.centre.y) <= h.extent.y + kEdgeHazardMargin &&
                p.z >= h.centre.z - h.extent.z - kEdgeHazardMargin && p.z <= h.centre.z + h.extent.z + kEdgeHazardAbove)
                return true;
        if (!World::Trace({p.x, p.y, pv.pos.z + 100.f}, {p.x, p.y, pv.pos.z - kEdgeDrop}, {}, false).blocked)
            return true;
    }
    return false;
}

const char* DirectionWord(const World::PlayerView& pv, const World::Vec& to)
{
    return Vocab::ScanDirection[Geo::Sector(Geo::YawDelta(pv.cameraYaw, Geo::YawTo(pv.pos, to)))];
}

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

// Where the current leg heads: the streaming volume while gating, else the target.
bool LegGoal(World::Vec& out)
{
    if (gGating) {
        out = gGate.centre;
        return true;
    }
    return TargetPos(out);
}

void ResetProgress(const World::Vec& pos)
{
    gProgressPos = pos;
    gProgressAt = GetTickCount64();
}

// Start a search. `hold`: stop and wait for it (no route worth following: the start, after backing
// out of a stuck spot). Otherwise the Mako keeps driving the route it has while the search runs
// over the next frames, and the new route replaces it when found: no stop to think.
// 2D distance from p to the segment a..b.
float SegDist(const World::Vec& p, const World::Vec& a, const World::Vec& b)
{
    const float lx = b.x - a.x, ly = b.y - a.y, len2 = lx * lx + ly * ly;
    const float t = len2 > 1.f ? std::clamp(((p.x - a.x) * lx + (p.y - a.y) * ly) / len2, 0.f, 1.f) : 0.f;
    return Geo::Dist2D(p, {a.x + lx * t, a.y + ly * t, 0});
}

// A route searched behind the driving starts where the Mako was when the search began, metres
// back by now: join it at the leg nearest the Mako (among its first stretch, as far as the Mako can
// have come), never by driving back to its start.
size_t JoinAt(const World::Vec& pos)
{
    const float reach = Geo::Dist2D(gPlanFrom, pos) * 1.5f + 3000.f;
    size_t best = 0;
    float bestD = FLT_MAX, along = 0;
    for (size_t k = 0; k < gRoute.size() && along <= reach; k++) {
        const World::Vec& a = k > 0 ? gRoute[k - 1] : gPlanFrom;
        const float dd = SegDist(pos, a, gRoute[k]);
        if (dd < bestD)
            bestD = dd, best = k;
        along += Geo::Dist2D(a, gRoute[k]);
    }
    return best;
}

void Plan(const World::Vec& from, bool climb = false, bool hold = true)
{
    gClimbPlan = climb;
    if (!climb)
        gClimbFallback.clear();
    gPlanning = true;
    gPlanFrom = from;
    gPlanFromEnd = false;
    World::Vec goal;
    if (!TargetPos(goal))
        goal = gTarget.pos;
    if (!gGating) {
        // The target's area streamed out: its ground is not there to plan over yet.
        std::vector<World::StreamGate> gates = World::GatesToward(from, goal);
        std::erase_if(gates, [](const World::StreamGate& g) {
            return std::find(gUsedGates.begin(), gUsedGates.end(), g.actor) != gUsedGates.end();
        });
        if (!gates.empty()) {
            gGating = true;
            gGate = std::move(gates.front());
            gGateInAt = 0;
            std::string chunks;
            for (const std::string& c : gGate.missing)
                chunks += " " + c;
            LOG_INFO("AutoDrive: %s is streamed out; first into the streaming volume at (%.0f, %.0f, %.0f) half "
                     "(%.0f, %.0f) to show%s",
                     gTarget.name.c_str(), gGate.centre.x, gGate.centre.y, gGate.centre.z, gGate.extent.x,
                     gGate.extent.y, chunks.c_str());
        }
    }
    float reach = kArriveReach * 0.8f;
    if (gGating) {
        goal = gGate.centre;
        // A route ends at a 4 m cell's centre: a reach under half a cell's diagonal cannot be met in
        // a small volume (a 2 m box on Feros, BIOA_WAR40): the found route drives on to its centre.
        reach = std::max(kGateMinReach, std::min(gGate.extent.x, gGate.extent.y) - 150.f);
    }
    gHazards = World::Hazards();
    LOG_INFO("AutoDrive: %zu deadly volume(s)", gHazards.size());
    for (const World::Hazard& h : gHazards)
        LOG_INFO("AutoDrive:   %s%s at (%.0f, %.0f, %.0f) half (%.0f, %.0f, %.0f)", h.why.c_str(), h.shaped ? " [brush]" : "", h.centre.x, h.centre.y,
                 h.centre.z, h.extent.x, h.extent.y, h.extent.z);
    DriveGrid::Begin(from, goal, reach, gHazards, gStuckSpots, climb,
                     gGating ? gGate.extent.z + kStreamHull : (gTarget.matchFloor ? kMarkerHeight : -1.f));
    if (hold || gNext >= gRoute.size())
        gPhase = Phase::Plan;
    else if (gPhase == Phase::Plan || gPhase == Phase::Reverse)
        gPhase = Phase::Drive;
    gRetryAt = 0;
}

// Hull-frame wish (steer: + = right, throttle: + = forward) onto the movement axes.
void Put(const World::PlayerView& pv, float steer, float throttle, World::MoveAxes& inj)
{
    float x = steer, y = throttle;
    if (pv.cameraSteering) {
        // The game turns the input by (hull yaw - view yaw); turn it back first.
        const float a = Geo::YawToRadians(Geo::YawDelta(pv.bodyYaw, pv.yaw));
        const float c = std::cos(a), s = std::sin(a);
        x = steer * c - throttle * s;
        y = steer * s + throttle * c;
    }
    inj.forward = std::clamp(y, -1.f, 1.f);
    inj.strafe = std::clamp(x, -1.f, 1.f);
}

bool StopForGate(const World::PlayerView& pv, const World::Vec& goal);

void StopWithWhere(const World::PlayerView& pv, const World::Vec& goal, bool noRoute)
{
    if (noRoute && StopForGate(pv, goal))
        return;
    if (noRoute && gGating) {
        LOG_INFO("AutoDrive: no drivable approach to the streaming volume at (%.0f, %.0f, %.0f); trying another approach",
                 gGate.centre.x, gGate.centre.y, gGate.centre.z);
        gUsedGates.push_back(gGate.actor);
        gGating = false;
        gRoute.clear();
        gNext = 0;
        gReplans = 0;
        ResetProgress(pv.pos);
        Plan(pv.pos);
        return;
    }
    const std::string name = gTarget.name;
    const float d = Geo::Dist2D(pv.pos, goal);
    const char* dir = DirectionWord(pv, goal);
    Stop(nullptr);
    std::string say;
    if (noRoute && d < kNearestStop)
        say = Vocab::DriveAsCloseAsCan(name, Geo::Meters(d), dir);
    else if (noRoute)
        say = Vocab::DriveNoRoute(name, Geo::Meters(d), dir);
    else
        say = Vocab::DriveStuck(name, Geo::Meters(d), dir);
    LOG_INFO("AutoDrive: giving up %.0f m from %s: %s", d / 100.f, name.c_str(), say.c_str());
    Speech::Speak(say, true);
}

// After a search that ran out of drivable ground: a gate a panel would open, on the edge of what the
// Mako can reach, is the likely wall. Stop, point the scanner at its panel and say where it is.
bool StopForGate(const World::PlayerView& pv, const World::Vec& goal)
{
    if (!DriveGrid::Exhausted())
        return false;
    const World::ClosedGate* pick = nullptr;
    std::vector<World::ClosedGate> gates = World::ClosedGates();
    for (const World::ClosedGate& g : gates) {
        const bool edge = DriveGrid::Touches(g.door, g.doorExtent, kGateMargin);
        // Only a gate the Mako fits through, on the way: a person-sized door, or one leading away
        // from the target (the garage's door back into Port Hanshan), is not what walls it in.
        const bool wide = std::max(g.doorExtent.x, g.doorExtent.y) * 2.f >= kGateMinWidth;
        const bool toward = Geo::Dist2D(g.door, goal) < Geo::Dist2D(pv.pos, goal);
        LOG_INFO("AutoDrive: closed gate %s%s%s%s", g.why.c_str(), edge ? ", on the edge of the reached area" : "",
                 wide ? "" : ", too narrow for the Mako", toward ? "" : ", away from the target");
        if (edge && wide && toward && (!pick || Geo::Dist2D(g.door, goal) < Geo::Dist2D(pick->door, goal)))
            pick = &g;
    }
    if (!pick)
        return false;
    Stop(nullptr);
    Scanner::Select(pick->panel, pick->panelIndex);
    void* actor = nullptr;
    int index = -1;
    std::string label;
    bool enemy = false;
    if (!Scanner::Selected(actor, index, label, enemy) || actor != pick->panel)
        label = Vocab::ScanKindName[static_cast<int>(World::Kind::Interactive)];
    const std::string say = Vocab::DriveGateClosed(label, Geo::Meters(Geo::Dist3D(pv.pos, pick->panelPos)),
                                                   DirectionWord(pv, pick->panelPos));
    LOG_INFO("AutoDrive: %s", say.c_str());
    Speech::Speak(say, true);
    return true;
}

void Brake(ULONGLONG now)
{
    gPhase = Phase::Brake;
    gPhaseUntil = now + kBrakeMs;
}

int DegF(float degrees) { return static_cast<int>(degrees * 65536.f / 360.f); }

void UpdateYawRate(const World::PlayerView& pv, ULONGLONG now)
{
    if (gLastYawAt && now > gLastYawAt) {
        const float rate = Geo::YawDelta(gLastBodyYaw, pv.bodyYaw) * 1000.f / float(now - gLastYawAt);
        gYawRate += (rate - gYawRate) * 0.3f;
    }
    gLastBodyYaw = pv.bodyYaw;
    gLastYawAt = now;
}

void StopCircle(const char* say)
{
    if (!gCircle)
        return;
    gCircle = false;
    LOG_INFO("AutoDrive: circling stopped%s%s", say ? ": " : "", say ? say : "");
    if (say)
        Speech::Speak(say, true);
}

// Rock or lava on this heading just ahead?
bool CircleBlocked(const World::PlayerView& pv, int heading)
{
    if (HazardAhead(pv.pos, heading))
        return true;
    const World::Vec to = Ahead(pv.pos, heading, kCircleProbe);
    const World::TraceHit h = World::Trace({pv.pos.x, pv.pos.y, pv.pos.z + 100.f}, {to.x, to.y, pv.pos.z + 100.f},
                                           {150.f, 150.f, 60.f}, false);
    return h.blocked && h.normal.z < 0.6f;
}

// One frame of circling: the orbit's tangent, pulled back onto its radius, kept so the target stays
// inside the turret's cone; a swerve outward with boost after a spit warning; the other way round
// when rock or lava lies ahead or the Mako stalls.
bool SteerCircle(const World::PlayerView& pv, ULONGLONG now, World::MoveAxes& inj)
{
    World::Vec t;
    bool inCone = true;
    if (World::VehicleTarget(t, inCone)) {
        gCircleCentre = t;
        gCircleSeenAt = now;
    } else if (now - gCircleSeenAt > kCircleLostMs) {
        StopCircle(Vocab::CircleTargetGone);
        return false;
    }
    UpdateYawRate(pv, now);

    if (now < gCircleBackUntil) {
        Put(pv, gCircleDir > 0 ? -1.f : 1.f, -1.f, inj);
        return true;
    }
    if (Geo::Dist2D(pv.pos, gProgressPos) > kStallProgress)
        ResetProgress(pv.pos);
    if (now - gProgressAt > kCircleStallMs) {
        LOG_INFO("AutoDrive: circling stalled, backing off and turning round");
        gCircleDir = -gCircleDir;
        gCircleFlipAt = now;
        gCircleBackUntil = now + kCircleBackMs;
        ResetProgress(pv.pos);
        Put(pv, 0, -1.f, inj);
        return true;
    }

    const float dist = Geo::Dist2D(pv.pos, gCircleCentre);
    const int out = Geo::YawTo(gCircleCentre, pv.pos); // from the target out to the Mako
    // Degrees of the heading past the tangent toward the target: + pulls in, - pushes out.
    float corr = std::clamp((dist - kCircleRadius) / kCircleRadius * 90.f, -kCircleCorrMax, kCircleCorrMax);
    // A turret that cannot turn to the side keeps the target only with the nose more toward it.
    const float cone = World::TurretYawHalfAngle();
    if (cone < 100.f)
        corr = std::max(corr, 100.f - cone);
    if (dist < kCircleMin)
        corr = -60.f; // too near (its melee, its spit at point blank): out
    const bool dodging = now < gDodgeUntil;
    if (dodging)
        corr = -kDodgeOut;
    int heading = out + gCircleDir * DegF(90.f + corr);
    if (now - gCircleProbeAt >= kCircleProbeMs) {
        gCircleProbeAt = now;
        if (now - gCircleFlipAt >= kCircleFlipMs && CircleBlocked(pv, heading)) {
            const int other = out - gCircleDir * DegF(90.f + corr);
            if (!CircleBlocked(pv, other)) {
                gCircleDir = -gCircleDir;
                gCircleFlipAt = now;
                heading = other;
                LOG_INFO("AutoDrive: circling: blocked ahead, turning round");
            }
        }
    }
    const int err = Geo::YawDelta(pv.bodyYaw, heading & 0xFFFF);
    const int absErr = std::abs(err);
    const float steer = std::clamp((float(err) - kYawDamp * gYawRate) / kSteerFull, -1.f, 1.f);
    float throttle = 1.f;
    if (absErr > Deg(70) && pv.speed > 1300.f)
        throttle = -0.3f; // a hard turn at speed: ease off so it bites instead of sliding
    // Boost: on a dodge always; otherwise on the tangent while slow, with the usual minimum times.
    if (now - gBoostSeenAt > 250)
        gBoosting = false, gBoostChangedAt = 0;
    gBoostSeenAt = now;
    const bool want = dodging || (absErr < Deg(20) && pv.speed < 2400.f);
    if (gBoosting) {
        if (!want && now - gBoostChangedAt >= kBoostMinOnMs)
            gBoosting = false, gBoostChangedAt = now;
    } else if (want && (dodging || now - gBoostChangedAt >= kBoostMinOffMs)) {
        gBoosting = true, gBoostChangedAt = now;
    }
    if (gBoosting)
        throttle = 1.f;
    Put(pv, steer, throttle, inj);
    inj.boost = gBoosting;

    if (now - gCircleTelemetryAt >= kTelemetryMs) {
        gCircleTelemetryAt = now;
        LOG_INFO("AutoDrive: circling %s at %.0f m from the target (want %.0f), speed %.0f, hull %d want %d, %s%s%s",
                 gCircleDir > 0 ? "clockwise" : "anticlockwise", dist / 100.f, kCircleRadius / 100.f, pv.speed,
                 (pv.bodyYaw & 0xFFFF) * 360 / 65536, (heading & 0xFFFF) * 360 / 65536,
                 inCone ? "in cone" : "OUT of cone", dodging ? ", dodging" : "", gBoosting ? ", boost" : "");
    }
    return true;
}

} // namespace

void Start(const Target& target)
{
    Stop(nullptr);
    World::PlayerView pv;
    if (!World::PlayerHasControl() || !World::Player(pv) || !pv.vehicle) {
        Speech::Speak(Vocab::DriveCannotNow, true);
        return;
    }
    gTarget = target;
    World::Vec goal;
    if (!TargetPos(goal)) {
        Speech::Speak(Vocab::WalkTargetGone, true);
        return;
    }
    const float d = Geo::Dist2D(pv.pos, goal);
    if (d < kArriveReach && (!gTarget.matchFloor || std::fabs(goal.z - pv.pos.z) <= kMarkerHeight)) {
        Speech::Speak(Vocab::WalkArrived(gTarget.name), true);
        return;
    }
    gStalls = 0;
    gReplans = 0;
    gBest = d;
    gLastYawAt = 0;
    gYawRate = 0;
    gFlippedSince = 0;
    gStuckSpots.clear();
    gUsedGates.clear();
    gGating = false;
    gRoute.clear();
    gPausedAt = 0;
    gQuickFails = 0;
    gClimbRoute = false;
    gRoutePartial = false;
    gNext = 0;
    LOG_INFO("AutoDrive: to %s, %.0f m, %s steering", gTarget.name.c_str(), d / 100.f,
             pv.cameraSteering ? "camera-relative" : "hull-relative");
    Speech::Speak(Vocab::DrivingTo(gTarget.name, Geo::Meters(d)), true);
    Plan(pv.pos);
}

void Init()
{
    InputArbiter::RegisterClaim({'C', InputArbiter::ModNone,
                                 []() { return World::InVehicle() && World::PlayerHasControl(); },
                                 [](const InputArbiter::KeyEvent& e) {
                                     if (e.down && !e.repeat)
                                         ToggleCircle();
                                 },
                                 "auto-drive: Mako circling toggle", false, ModKeys::Chord(ModKeys::Action::MakoCircle)});
}

bool Circling() { return gCircle; }

void ToggleCircle()
{
    if (gCircle) {
        StopCircle(Vocab::CircleOff);
        return;
    }
    World::PlayerView pv;
    World::Vec t;
    bool inCone = true;
    if (!World::PlayerHasControl() || !World::Player(pv) || !pv.vehicle) {
        Speech::Speak(Vocab::DriveCannotNow, true);
        return;
    }
    if (!World::VehicleTarget(t, inCone)) {
        Speech::Speak(Vocab::CircleNoTarget, true);
        return;
    }
    Stop(nullptr); // a drive in progress
    const ULONGLONG now = GetTickCount64();
    gCircle = true;
    gCircleCentre = t;
    gCircleSeenAt = now;
    gHazards = World::Hazards();
    // The way round that needs the least turning from the hull's heading.
    const int out = Geo::YawTo(t, pv.pos);
    const int cw = std::abs(Geo::YawDelta(pv.bodyYaw, (out + DegF(90.f)) & 0xFFFF));
    const int ccw = std::abs(Geo::YawDelta(pv.bodyYaw, (out - DegF(90.f)) & 0xFFFF));
    gCircleDir = cw <= ccw ? 1 : -1;
    gDodgeUntil = gCircleBackUntil = gCircleFlipAt = 0;
    gLastYawAt = 0;
    gYawRate = 0;
    ResetProgress(pv.pos);
    LOG_INFO("AutoDrive: circling the target %.0f m away, %s; turret yaw half angle %.0f; %zu deadly volume(s)",
             Geo::Dist2D(pv.pos, t) / 100.f, gCircleDir > 0 ? "clockwise" : "anticlockwise",
             World::TurretYawHalfAngle(), gHazards.size());
    Speech::Speak(Vocab::CircleOn, true);
}

void Stop(const char* say)
{
    const bool was = gPhase != Phase::Idle;
    gPhase = Phase::Idle;
    gPlanning = false;
    gGating = false;
    DriveGrid::Cancel();
    if (was)
        LOG_INFO("AutoDrive: stopped%s%s", say ? ": " : "", say ? say : "");
    if (was && say)
        Speech::Speak(say, true);
}

bool Driving() { return gPhase != Phase::Idle; }

bool Steer(const World::MoveAxes& real, World::MoveAxes& inj)
{
    if (gCircle) {
        if (std::fabs(real.forward) > kInputDeadzone || std::fabs(real.strafe) > kInputDeadzone) {
            StopCircle(Vocab::CircleOff);
            return false;
        }
        World::PlayerView pv;
        if (!World::Player(pv) || !pv.vehicle)
            return false;
        return SteerCircle(pv, GetTickCount64(), inj);
    }
    if (gPhase == Phase::Idle || gPausedAt)
        return false;
    if (std::fabs(real.forward) > kInputDeadzone || std::fabs(real.strafe) > kInputDeadzone) {
        Stop(gPhase == Phase::Brake ? nullptr : Vocab::DriveCancelled); // braking after arrival: nothing to cancel
        return false;
    }
    World::PlayerView pv;
    if (!World::Player(pv) || !pv.vehicle)
        return false;
    const ULONGLONG now = GetTickCount64();

    if (gPhase == Phase::Brake) {
        if (pv.speed < kBrakeSpeed || now > gPhaseUntil) {
            gPhase = Phase::Idle;
            return false;
        }
        Put(pv, 0, pv.forwardVel >= 0 ? -1.f : 1.f, inj);
        return true;
    }
    // Upside down for a while (not just mid-jump or a bounce): the game's upright action is needed.
    // The inverted flag also comes on while rolling along a bank. Require the roof
    // to face within 30 degrees of straight down and the hull to have settled.
    const float upZ = std::cos(pv.pitch * Geo::kPi / 180.f) * std::cos(pv.roll * Geo::kPi / 180.f);
    if (!pv.tilted || upZ > -0.866f || pv.speed > 50.f || std::fabs(pv.verticalSpeed) > 50.f) {
        gFlippedSince = 0;
    } else if (!gFlippedSince) {
        gFlippedSince = now;
    } else if (now - gFlippedSince >= kFlippedMs) {
        LOG_INFO("AutoDrive: inverted (pitch %d, roll %d, on ground %d, speed %.0f)", pv.pitch, pv.roll,
                 int(pv.onGround), pv.speed);
        Stop(Vocab::DriveFlipped);
        return false;
    }
    World::Vec goal;
    if (!TargetPos(goal)) {
        Stop(Vocab::WalkTargetGone);
        return false;
    }
    const float d = Geo::Dist2D(pv.pos, goal);
    if (d < kArriveReach && (!gTarget.matchFloor || std::fabs(goal.z - pv.pos.z) <= kMarkerHeight)) {
        LOG_INFO("AutoDrive: arrived at %s", gTarget.name.c_str());
        Speech::Speak(Vocab::WalkArrived(gTarget.name), true);
        Brake(now);
        Put(pv, 0, -1, inj);
        return true;
    }
    if (d < gBest - kStallGain) {
        gBest = d;
        gStalls = 0;
        gReplans = 0;
    }

    // Its chunks can show before the Mako is in the narrowed box (the game applied the volume at its
    // edge: Feros, BIOA_WAR40, 2026-11-19): that is as good as being inside.
    const bool gateShown = gGating && World::ChunksVisible(gGate.missing);
    if (gGating && (World::InGate(gGate, pv.pos, kStreamHull) || gateShown)) {
        // Inside the streaming volume: once its chunks show (or after a wait), plan on to the target.
        if (!gGateInAt) {
            gGateInAt = now;
            LOG_INFO("AutoDrive: inside the streaming volume, waiting for its chunks");
        }
        if (gateShown || now - gGateInAt > kGateWaitMs) {
            LOG_INFO("AutoDrive: %s, planning on to %s", gateShown ? "streamed in" : "the chunks did not show",
                     gTarget.name.c_str());
            gUsedGates.push_back(gGate.actor);
            gGating = false;
            DriveGrid::Cancel();
            gPlanning = false;
            gRoutePartial = false;
            ResetProgress(pv.pos);
            Plan(pv.pos, false, false);
            return true;
        }
        // Drive on along the route into the volume; at its end, hold still and wait.
        ResetProgress(pv.pos); // waiting is no stall
        if (gNext + 1 >= gRoute.size() && (gRoute.empty() || Geo::Dist2D(pv.pos, gRoute.back()) < kPointReach)) {
            Put(pv, 0, pv.speed > kBrakeSpeed ? (pv.forwardVel >= 0 ? -1.f : 1.f) : 0.f, inj);
            return true;
        }
    }
    if (gRetryAt && now >= gRetryAt)
        Plan(pv.pos, false, gPhase == Phase::Plan);
    if (gPhase == Phase::Plan) {
        // No route to follow: hold still while one is worked out (OnTick runs the search).
        Put(pv, 0, pv.speed > kBrakeSpeed ? (pv.forwardVel >= 0 ? -1.f : 1.f) : 0.f, inj);
        return true;
    }

    if (gPhase == Phase::Reverse) {
        if (now < gPhaseUntil && UnsafeWay(pv, true)) {
            LOG_INFO("AutoDrive: deadly ground or an edge behind, backing up no further");
            gPhaseUntil = now;
        }
        if (now < gPhaseUntil) {
            Put(pv, gRevSteer, -1, inj);
            inj.jets = now < gJetsUntil;
            return true;
        }
        Plan(pv.pos);
        return true;
    }

    // Progress check: standing still is a stall. A K-turn barely moves: it has its own time limit.
    if (Geo::Dist2D(pv.pos, gProgressPos) > kStallProgress || gPhase == Phase::Turn) {
        ResetProgress(pv.pos);
    }
    if (gPhase == Phase::Turn && now - gTurnStart > kTurnMs) {
        LOG_INFO("AutoDrive: the turn is taking too long");
        gPhase = Phase::Drive;
        gProgressAt = 0; // a stall right now
    }
    if (now - gProgressAt > kStallWindowMs) {
        if (++gStalls > kMaxStalls) {
            StopWithWhere(pv, goal, false);
            return false;
        }
        // Escalate: back up straight, then turning one way and the other; beached on rocks (wheels
        // off the ground) or still stuck after that, the jump jets lift it off while it backs away.
        const World::Vec spot = Ahead(pv.pos, pv.bodyYaw, kStuckAhead);
        const bool beached = std::abs(pv.pitch) > 25 || std::abs(pv.roll) > 25;
        // Never over lava: on a slope above it the jets only push the Mako down into it.
        const bool lavaBelow = LavaBelow(pv.pos);
        const bool jets = (beached || gStalls >= 2) && !lavaBelow;
        gRevSteer = gStalls == 1 ? 0.f : (gStalls % 2 ? 1.f : -1.f);
        gJetsUntil = jets ? now + kJetsMs : 0;
        LOG_INFO("AutoDrive: stuck (%d), %s, backing up steering %.0f%s; routing round (%.0f, %.0f)", gStalls,
                 beached ? "tilted (beached?)" : "level", gRevSteer, jets ? " with jump jets" : "",
                 spot.x, spot.y);
        gStuckSpots.push_back(spot);
        gPhase = Phase::Reverse;
        gPhaseUntil = now + kReverseMs + (jets ? kJetsMs : 0);
        Put(pv, gRevSteer, -1, inj);
        inj.jets = jets;
        return true;
    }

    // Follow the route: pass points as they come near (or a later one is nearer already).
    const float look = std::clamp(pv.speed * kLookTime, kPointReach, kLookMax);
    while (gNext + 1 < gRoute.size() &&
           (Geo::Dist2D(pv.pos, gRoute[gNext]) < look ||
            Geo::Dist2D(pv.pos, gRoute[gNext + 1]) < Geo::Dist2D(pv.pos, gRoute[gNext])))
        gNext++;
    if (gNext >= gRoute.size()) {
        if (gPlanning)
            gPhase = Phase::Plan; // wait for the search already running
        else
            Plan(pv.pos);
        return true;
    }
    const World::Vec& aim = gRoute[gNext];
    // A partial route (a full one ends within arriving reach of the goal): plan on from its end
    // while still driving toward it, so the next stretch is ready on arrival.
    if (gRoutePartial && !gPlanning) {
        float left = Geo::Dist2D(pv.pos, aim);
        for (size_t k = gNext; k + 1 < gRoute.size(); k++)
            left += Geo::Dist2D(gRoute[k], gRoute[k + 1]);
        if (left < kPrePlan || gNext + 1 == gRoute.size()) {
            if (++gReplans > kMaxReplans) {
                StopWithWhere(pv, goal, true);
                return false;
            }
            const World::Vec& end = gRoute.back();
            LOG_INFO("AutoDrive: %.0f m to the end of a partial route, planning on from it (%d)", left / 100.f,
                     gReplans);
            gRoutePartial = false; // one plan per route
            Plan({end.x, end.y, end.z + kPrePlanLift}, false, false);
            gPlanFromEnd = true;
        }
    }
    // Heading into a streaming volume, the route ends at the spot in it where the game applies it,
    // whose box can be narrower than a route point's reach: drive right up to it.
    const float endReach = gGating && !gRoutePartial ? kGateEndReach : kPointReach;
    if (gNext + 1 == gRoute.size() && Geo::Dist2D(pv.pos, aim) < endReach) {
        // At the end of the route before the next one is ready: wait for it.
        if (gPlanning) {
            gPhase = Phase::Plan;
            Put(pv, 0, pv.speed > kBrakeSpeed ? (pv.forwardVel >= 0 ? -1.f : 1.f) : 0.f, inj);
            return true;
        }
        if (++gReplans > kMaxReplans) {
            StopWithWhere(pv, goal, true);
            return false;
        }
        LOG_INFO("AutoDrive: end of a partial route, planning on (%d)", gReplans);
        Plan(pv.pos);
        return true;
    }
    float offLeg = 0;
    if (gNext > 0) {
        // Off the leg being driven, or the one just left: past a route point the Mako cuts across
        // to the next leg and is not off the route meanwhile.
        offLeg = SegDist(pv.pos, gRoute[gNext - 1], aim);
        if (gNext >= 2)
            offLeg = std::min(offLeg, SegDist(pv.pos, gRoute[gNext - 2], gRoute[gNext - 1]));
        if (!gPlanning && offLeg > kOffRoute && now - gPlannedAt > kOffRouteGraceMs) {
            LOG_INFO("AutoDrive: %.0f m off the route, planning again while driving", offLeg / 100.f);
            Plan(pv.pos, false, false);
        }
    }

    // Steer at a point sliding along the route ahead of where the Mako is on it (pure pursuit), not
    // at the next route point: the target heading turns smoothly instead of jumping as each point
    // is passed, and drifting off the line steers back onto it.
    World::Vec carrot = aim;
    {
        const World::Vec& from = gNext > 0 ? gRoute[gNext - 1] : pv.pos;
        const float lx = aim.x - from.x, ly = aim.y - from.y, len = std::sqrt(lx * lx + ly * ly);
        float t = len > 1.f ? ((pv.pos.x - from.x) * lx + (pv.pos.y - from.y) * ly) / (len * len) : 1.f;
        t = std::clamp(t, 0.f, 1.f);
        World::Vec at{from.x + lx * t, from.y + ly * t, from.z + (aim.z - from.z) * t};
        float left = std::max(look, kCarrotMin);
        size_t k = gNext;
        carrot = gRoute.back();
        while (k < gRoute.size()) {
            const float seg = Geo::Dist2D(at, gRoute[k]);
            if (seg >= left) {
                const float u = left / std::max(seg, 1.f);
                carrot = {at.x + (gRoute[k].x - at.x) * u, at.y + (gRoute[k].y - at.y) * u,
                          at.z + (gRoute[k].z - at.z) * u};
                break;
            }
            left -= seg;
            at = gRoute[k++];
        }
    }
    const int want = Geo::YawTo(pv.pos, carrot) & 0xFFFF;
    const int err = Geo::YawDelta(pv.bodyYaw, want);
    const int absErr = std::abs(err);
    // The hull's turn rate (smoothed): the steering counters the turn already under way, so the
    // nose settles onto the heading instead of swinging past it.
    if (gLastYawAt && now > gLastYawAt) {
        const float rate = Geo::YawDelta(gLastBodyYaw, pv.bodyYaw) * 1000.f / float(now - gLastYawAt);
        gYawRate += (rate - gYawRate) * 0.3f;
    }
    gLastBodyYaw = pv.bodyYaw;
    gLastYawAt = now;

    // Facing well off the route and heading for an edge or a deadly volume (spun round on the
    // skyway, the steering's wide arc went off its side): brake, then turn on the spot, which
    // checks each way it moves.
    if (gPhase == Phase::Drive && absErr > Deg(kEdgeTurnErr) && UnsafeWay(pv, pv.forwardVel < 0)) {
        if (pv.speed > kTurnSpeed) {
            if (!gEdgeBraking)
                LOG_INFO("AutoDrive: facing %d deg off toward an edge or deadly ground, braking", err * 360 / 65536);
            gEdgeBraking = true;
            Put(pv, 0, pv.forwardVel >= 0 ? -1.f : 1.f, inj);
            return true;
        }
        LOG_INFO("AutoDrive: facing %d deg off toward an edge or deadly ground, turning on the spot", err * 360 / 65536);
        gPhase = Phase::Turn;
        gTurnStart = now;
        gTurnHeld = false;
    }
    gEdgeBraking = false;
    // Facing well away and slow: a reversing turn swings the nose round in less room.
    if (gPhase == Phase::Drive && absErr > Deg(kTurnErr) && pv.speed < kTurnSpeed) {
        LOG_INFO("AutoDrive: facing %d deg off, turning on the spot", err * 360 / 65536);
        gPhase = Phase::Turn;
        gTurnStart = now;
        gTurnHeld = false;
    }
    float steer, throttle;
    if (gPhase == Phase::Turn) {
        if (absErr < Deg(kTurnDoneErr)) {
            gPhase = Phase::Drive;
        } else {
            // Legs back and forth: backing with the wheels turned away, then forward turned toward,
            // both swing the nose toward the route.
            bool back = ((now - gTurnStart) / kTurnLegMs) % 2 == 0;
            if (UnsafeWay(pv, back)) {
                if (UnsafeWay(pv, !back)) {
                    // Hemmed in both ways: hold still; the stall check backs off or gives up.
                    if (!gTurnHeld)
                        LOG_INFO("AutoDrive: turning: deadly ground or an edge both ways, holding still");
                    gTurnHeld = true;
                    Put(pv, 0, pv.speed > kBrakeSpeed ? (pv.forwardVel >= 0 ? -1.f : 1.f) : 0.f, inj);
                    return true;
                }
                back = !back;
            }
            gTurnHeld = false;
            const float toward = err > 0 ? 1.f : -1.f;
            Put(pv, back ? -toward : toward, back ? -0.7f : 0.6f, inj);
            return true;
        }
    }
    steer = std::clamp((float(err) - kYawDamp * gYawRate) / kSteerFull, -1.f, 1.f);
    // Wanted speed: cruise, less the further the nose is off, before a sharp corner, over lava,
    // off the route and near the goal. Throttle follows it; above it the reverse input brakes.
    float wanted = kCruise;
    if (absErr > Deg(25))
        wanted = std::min(wanted, 2000.f - (2000.f - kBendSpeed) * std::min(1.f, float(absErr - Deg(25)) / Deg(35)));
    // Corners ahead, each braked for so the Mako is down to its speed where the steering starts
    // turning for it (the look-ahead passes a route point that far before reaching it). The corner
    // just passed still holds while within that reach: the Mako is in it.
    float ahead = kCruise; // what the route ahead asks for (not the nose being off): the boost test
    {
        if (gNext >= 2 && Geo::Dist2D(pv.pos, gRoute[gNext - 1]) < look) {
            const int turn = std::abs(Geo::YawDelta(Geo::YawTo(gRoute[gNext - 2], gRoute[gNext - 1]),
                                                    Geo::YawTo(gRoute[gNext - 1], gRoute[gNext])));
            ahead = std::min(ahead, CornerSpeed(turn * 360.f / 65536.f));
        }
        float along = Geo::Dist2D(pv.pos, aim);
        if (DriveGrid::AlongDrop(aim))
            ahead = std::min(ahead, kDropSpeed);
        for (size_t k = gNext; k + 1 < gRoute.size() && along < kCornerAhead; k++) {
            if (DriveGrid::AlongDrop(gRoute[k + 1]))
                ahead = std::min(ahead, BrakeFor(kDropSpeed, along));
            const World::Vec& prev = k > 0 ? gRoute[k - 1] : pv.pos;
            const int turn = std::abs(Geo::YawDelta(Geo::YawTo(prev, gRoute[k]), Geo::YawTo(gRoute[k], gRoute[k + 1])));
            ahead = std::min(ahead, BrakeFor(CornerSpeed(turn * 360.f / 65536.f), along - look));
            along += Geo::Dist2D(gRoute[k], gRoute[k + 1]);
        }
        // Doors that open as the Mako comes near: at speed one is still shut when it gets there.
        float legStart = 0;
        World::Vec a = pv.pos;
        for (size_t k = gNext; k < gRoute.size() && legStart < kCornerAhead; k++) {
            const World::Vec& b = gRoute[k];
            const float len = Geo::Dist2D(a, b);
            for (const World::Vec& q : DriveGrid::DoorSpots()) {
                if (std::fabs(q.z - b.z) > kDoorHeight || SegDist(q, a, b) > kDoorNear)
                    continue;
                const float t = len > 1.f ? std::clamp(((q.x - a.x) * (b.x - a.x) + (q.y - a.y) * (b.y - a.y)) / (len * len), 0.f, 1.f) : 0.f;
                ahead = std::min(ahead, BrakeFor(kDoorSpeed, legStart + t * len - kDoorNear));
            }
            legStart += len;
            a = b;
        }
    }
    ahead = std::min(ahead, BrakeFor(kArriveSpeed, d - kArriveReach));
    bool overLava = false;
    for (const World::Hazard& h : gHazards)
        if (!h.shaped && std::fabs(pv.pos.x - h.centre.x) <= h.extent.x &&
            std::fabs(pv.pos.y - h.centre.y) <= h.extent.y && pv.pos.z - (h.centre.z + h.extent.z) < kLavaHigh)
            overLava = true;
    if (overLava)
        ahead = std::min(ahead, kLavaSpeed);
    if (offLeg > kOffLeg)
        ahead = std::min(ahead, kOffLegSpeed);
    wanted = std::min(wanted, ahead);
    throttle = std::clamp((wanted - pv.speed) / kSpeedGain, -1.f, 1.f);
    if (throttle > 0)
        throttle = std::max(throttle, 0.5f); // enough to climb
    // A climb route's steep uphill leg, nose roughly onto it: full throttle with the jump jets, as a
    // sighted driver takes a slope the wheels alone do not (never over lava).
    // Any uphill leg steeper than kBoostGrade, nose onto it: the boosters too (LeftShift), as the
    // wheels alone crawl up it.
    // Boost: a held key, as a sighted driver holds Shift, so it is a state with hysteresis, not
    // a per-frame verdict (speed hovers round the wanted speed, the nose round the heading: a fresh
    // test each frame taps the key on and off). On for a clear straight or a steep uphill leg; off
    // only for a real reason (a bend or a slower stretch coming, the nose well off), and each state
    // held a minimum time.
    bool climbing = false;
    float grade = 0;
    {
        const World::Vec& from = gNext > 0 ? gRoute[gNext - 1] : pv.pos;
        const float run = Geo::Dist2D(from, aim);
        grade = run > 1.f ? (aim.z - from.z) / run : 0.f;
    }
    if (now - gBoostSeenAt > 250)
        gBoosting = false, gBoostChangedAt = 0; // not driving a moment ago (turning, backing up)
    gBoostSeenAt = now;
    const bool uphill = absErr < Deg(45) && grade > kBoostGrade && pv.speed < ahead;
    const bool straight = !gClimbRoute && absErr < Deg(15) && ahead >= kBoostClearSpeed && pv.speed < ahead;
    const bool stopReason = absErr > Deg(30) || (ahead < kBoostClearSpeed * 0.8f && pv.speed > ahead - 100.f);
    if (gBoosting) {
        if (!uphill && stopReason && now - gBoostChangedAt >= kBoostMinOnMs) {
            gBoosting = false;
            gBoostChangedAt = now;
        }
    } else if ((uphill || straight) && now - gBoostChangedAt >= kBoostMinOffMs) {
        gBoosting = true;
        gBoostChangedAt = now;
    }
    const bool boosting = gBoosting;
    if (boosting)
        throttle = 1.f;
    climbing = absErr < Deg(45) && gClimbRoute && grade > DriveGrid::MaxGrade() && !LavaBelow(pv.pos);
    static int sWas = 0;
    const int nowState = climbing ? 2 : boosting ? 1 : 0;
    if (nowState != sWas)
        LOG_INFO("AutoDrive: %s", nowState == 2   ? "steep leg: full throttle, boosters and jump jets"
                                  : nowState == 1 ? "boosters on"
                                                  : "boosters off");
    sWas = nowState;
    Put(pv, steer, throttle, inj);
    inj.jets = climbing;
    inj.boost = boosting;

    if (now - gTelemetryAt >= kTelemetryMs) {
        gTelemetryAt = now;
        LOG_INFO("AutoDrive: at (%.0f, %.0f, %.0f) %.0f m to go, point %zu/%zu %.0f m off, speed %.0f, hull %d want "
                 "%d (turning %.0f deg/s), off leg %.0f m, wanted %.0f%s; steer %.2f thr %.2f -> vehicle thr %.2f steer %.2f",
                 pv.pos.x, pv.pos.y, pv.pos.z, d / 100.f, gNext + 1, gRoute.size(), Geo::Dist2D(pv.pos, aim) / 100.f,
                 pv.speed, (pv.bodyYaw & 0xFFFF) * 360 / 65536, want * 360 / 65536, gYawRate * 360.f / 65536.f, offLeg / 100.f, wanted, boosting ? " boost" : "", steer, throttle, pv.throttleIn,
                 pv.steeringIn);
    }
    return true;
}

void OnTick(bool scannerActive)
{
    // A Thresher Maw's acid spit: warn (a sighted driver sees it rear up), and swerve when circling.
    if (World::TakeSpitWarning() && World::InVehicle()) {
        LOG_INFO("AutoDrive: acid spit%s", gCircle ? ", dodging" : "");
        Sfx::Tone tone;
        tone.wave = Sfx::Wave::Square;
        tone.hz = 990.f;
        tone.gain = 0.25f;
        tone.pulseHz = 12.f;
        Sfx::Beep(tone, 450);
        if (gCircle)
            gDodgeUntil = GetTickCount64() + kDodgeMs;
    }
    if (gCircle && (!World::InVehicle() || !World::PlayerHasControl()))
        StopCircle(nullptr);
    if (gPhase == Phase::Idle)
        return;
    if (!World::InVehicle() || gPhase == Phase::Brake) {
        if (!scannerActive || !World::PlayerHasControl() || !World::InVehicle())
            Stop(gPhase == Phase::Brake ? nullptr : Vocab::DriveStopped);
        return;
    }
    // Control lost for a moment (an autosave's message, a short scene): pause, then carry on from
    // wherever the Mako is with a fresh route.
    const ULONGLONG now = GetTickCount64();
    if (!scannerActive || !World::PlayerHasControl()) {
        if (!gPausedAt) {
            gPausedAt = now;
            gFlippedSince = 0;
            LOG_INFO("AutoDrive: paused (no control)");
        } else if (now - gPausedAt > kPauseMs) {
            Stop(Vocab::DriveStopped);
        }
        return;
    }
    if (gPausedAt) {
        gPausedAt = 0;
        LOG_INFO("AutoDrive: control back, resuming");
        World::PlayerView pv;
        if (World::Player(pv))
            Plan(pv.pos, false, false);
        return;
    }
    if (!gPlanning || gRetryAt)
        return;
    DriveGrid::Status st = DriveGrid::Step(kPlanTraces);
    if (st != DriveGrid::Status::Running)
        gPlanning = false; // Plan() below may start the next one
    // At the Feros weigh station the first ramp turns away from ExoGeni and
    // streams in the next deck. The base marker itself has no drivable approach
    // until then. Use a cell reached by this search inside an applicable trigger.
    if (gTarget.matchFloor && !gPlanFromEnd && !gClimbPlan && DriveGrid::Exhausted()) {
        World::Vec goal;
        World::StreamGate ramp;
        if (TargetPos(goal) && std::fabs(goal.z - gPlanFrom.z) > kMarkerHeight &&
            DriveGrid::RampGate(goal, gUsedGates, ramp)) {
            LOG_INFO("AutoDrive: taking the ramp via (%.0f, %.0f, %.0f) to stream in %s",
                     ramp.centre.x, ramp.centre.y, ramp.centre.z, ramp.missing.front().c_str());
            gGate = std::move(ramp);
            gGating = true;
            gGateInAt = 0;
            st = DriveGrid::Status::Found;
        }
    }
    // Walled in by slopes the normal search refuses (and no closed gate to blame): look for the
    // gentlest way up instead, as a sighted driver charges the slope with the jump jets.
    // Also when the search ran out of time rather than ground but stopped close by: a target on a
    // hilltop ringed by steep slopes, in open country the search floods before giving up (a uranium
    // deposit 21 m up a 50 degree rise, BIOA_UNC90, 2026-11-15).
    // A partial route that gets that near is driven first: the search from its end decides.
    auto climbInstead = [&](bool nearMiss) {
        if (gClimbPlan || !(DriveGrid::Exhausted() || (nearMiss && DriveGrid::EndDistance() < kClimbNearMiss)))
            return false;
        World::PlayerView pv;
        World::Vec goal;
        if (!World::Player(pv) || !LegGoal(goal))
            return false;
        // Ran out of ground far on toward the target: not walled in here, the road ahead is just not
        // streamed in yet (Noveria's highway shows a stretch at a time). Drive it; its end plans on.
        if (DriveGrid::Exhausted() && DriveGrid::EndDistance() < Geo::Dist2D(gPlanFrom, goal) - kClimbSkipGain) {
            LOG_INFO("AutoDrive: the search ran out of ground %.0f m on toward the target: driving that far",
                     (Geo::Dist2D(gPlanFrom, goal) - DriveGrid::EndDistance()) / 100.f);
            return false;
        }
        // Heading for an area not streamed in yet, the partial route reaches the edge of what is
        // loaded (Feros' skyway garage: a door that opens by itself, the road beyond it streamed
        // out, BIOA_WAR40 2026-11-18). Drive there; the next stretch shows on the way.
        if (gGating && DriveGrid::Exhausted() && !DriveGrid::Path().empty()) {
            LOG_INFO("AutoDrive: the search ran out of ground %.0f m on toward a streamed-out area: driving that far",
                     (Geo::Dist2D(gPlanFrom, goal) - DriveGrid::EndDistance()) / 100.f);
            return false;
        }
        if (StopForGate(pv, goal))
            return true; // a closed gate is the wall: the drive stopped at it
        LOG_INFO("AutoDrive: %s, looking for a way to climb", DriveGrid::Exhausted()
                                                                ? "walled in by steep ground"
                                                                : "the search stopped short of the goal");
        std::vector<World::Vec> fallback = DriveGrid::Path();
        const bool fromEnd = gPlanFromEnd;
        Plan(pv.pos, true, gPhase == Phase::Plan);
        gClimbFallback = std::move(fallback);
        if (!gClimbFallback.empty() && fromEnd)
            gClimbFallback.clear(); // planned from a route's end, not from here: no use from pv.pos
        return true;
    };
    // A climb search found nothing (or died at the start): drive the normal search's partial route
    // it replaced instead; the search from its end decides again.
    const bool climbFellBack = st == DriveGrid::Status::Failed && gClimbPlan && !gClimbFallback.empty();
    if (climbFellBack)
        LOG_INFO("AutoDrive: no climb either; driving the partial route found before (%zu legs)",
                 gClimbFallback.size());
    switch (climbFellBack ? DriveGrid::Status::Partial : st) {
    case DriveGrid::Status::Found:
    case DriveGrid::Status::Partial: {
        if (st == DriveGrid::Status::Partial) {
            if (climbInstead(false))
                break;
            World::PlayerView pv;
            World::Vec goal;
            if (World::Player(pv) && TargetPos(goal) && StopForGate(pv, goal))
                break;
        }
        std::vector<World::Vec> path = climbFellBack ? std::move(gClimbFallback) : DriveGrid::Path();
        gClimbFallback.clear();
        gClimbRoute = gClimbPlan && !climbFellBack;
        gRoutePartial = st != DriveGrid::Status::Found;
        World::PlayerView now_pv;
        const bool havePv = World::Player(now_pv);
        if (gPlanFromEnd && gPhase != Phase::Plan && gNext < gRoute.size()) {
            // It continues the route being driven: keep what is left of that, then the new stretch.
            std::vector<World::Vec> joined(gRoute.begin() + gNext, gRoute.end());
            joined.insert(joined.end(), path.begin(), path.end());
            gRoute = std::move(joined);
            gNext = 0;
        } else {
            gRoute = std::move(path);
            // A found route ends within the search's reach of the goal, which can be just outside
            // arriving reach of it: drive on to the goal itself (arriving stops short of it).
            World::Vec goalPos;
            if (st == DriveGrid::Status::Found && !gRoute.empty() && LegGoal(goalPos))
                gRoute.push_back({goalPos.x, goalPos.y, gRoute.back().z});
            gNext = havePv && gPhase != Phase::Plan ? JoinAt(now_pv.pos) : 0;
            if (gNext > 0)
                LOG_INFO("AutoDrive: the new route joined at point %zu (the Mako drove on while it was planned)",
                         gNext + 1);
        }
        gPlannedAt = now;
        gQuickFails = 0;
        if (gPhase == Phase::Plan)
            gPhase = Phase::Drive;
        World::PlayerView pv;
        if (World::Player(pv))
            ResetProgress(pv.pos);
        for (size_t i = 0; i < gRoute.size(); i++)
            LOG_INFO("AutoDrive:   route %zu: (%.0f, %.0f, %.0f)", i + 1, gRoute[i].x, gRoute[i].y, gRoute[i].z);
        break;
    }
    case DriveGrid::Status::Failed: {
        if (gPlanFromEnd && gPhase != Phase::Plan && gNext < gRoute.size()) {
            // A continuation failed ahead of us. Finish the current stretch so the
            // game can stream in the road before retrying from the actual hull.
            LOG_INFO("AutoDrive: no continuation yet; driving to the end of the current route");
            break;
        }
        if (DriveGrid::Expansions() < 5 && ++gQuickFails <= kQuickFailRetries) {
            LOG_INFO("AutoDrive: the search died at the start (airborne?), trying again");
            gRetryAt = now + kRetryMs;
            break;
        }
        if (climbInstead(true))
            break;
        if (gPhase != Phase::Plan && gNext < gRoute.size()) {
            // A search behind the driving found nothing: keep the route; its end plans again.
            LOG_INFO("AutoDrive: the search while driving failed; keeping the current route");
            break;
        }
        World::PlayerView pv;
        World::Vec goal;
        if (World::Player(pv) && TargetPos(goal))
            StopWithWhere(pv, goal, true);
        else
            Stop(Vocab::DriveStopped);
        break;
    }
    default:
        break;
    }
}

} // namespace AutoDrive
