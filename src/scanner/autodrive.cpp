#include "autodrive.h"

#include "drivegrid.h"
#include "geometry.h"
#include "scanner.h"
#include "../log.h"
#include "../speech.h"
#include "../vocab.h"

#include <windows.h>

#include <algorithm>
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
constexpr float kGateMargin = 1200.f;      // a closed gate this near the reached area walls it in
constexpr float kSlowNear = 4000.f;        // ease off the throttle this near the goal
constexpr int kPlanTraces = 1500;          // raycasts per frame the planner may spend
constexpr float kPointReach = 700.f;       // a route point this near is passed (7 m)
constexpr float kOffRoute = 1500.f;        // further than this off the route leg: plan again
constexpr int kSteerFull = 5461;           // heading error that gets full steering (30 degrees)
// Speed (units/s; 1000 = 36 km/h): flat out on straights (the player's Shift boost on top is
// theirs to use), slower only for corners, sharp turns, the lava's edge and the goal.
constexpr float kCruise = 4000.f;          // no limit of our own: full throttle
constexpr float kBendSpeed = 900.f;        // facing 60 degrees or more off the route
constexpr float kCornerSpeed = 1100.f;     // a corner of 60 degrees or more coming within kCornerNear
constexpr float kHairpinSpeed = 700.f;     // ...of 110 degrees or more
constexpr float kCornerNear = 3000.f;
constexpr float kLavaSpeed = 1100.f;       // the hull less than kLavaHigh over a lava box's top
constexpr float kLavaHigh = 500.f;
constexpr float kOffLegSpeed = 1000.f;     // further than kOffLeg off the route leg
constexpr float kOffLeg = 800.f;
constexpr float kGoalSpeed = 800.f;        // within kSlowNear of the goal
constexpr float kSpeedGain = 300.f;        // throttle = (wanted - speed) / this; below zero brakes
constexpr float kLookTime = 0.7f;          // steer at the route point this many seconds ahead...
constexpr float kLookMax = 2200.f;         // ...but no further than this
constexpr int kTurnErr = 110;              // facing further off than this (degrees) when slow: back and turn
constexpr int kTurnDoneErr = 50;
constexpr float kTurnSpeed = 400.f;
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
constexpr int kMaxReplans = 4;             // partial routes in a row without getting closer: give up
constexpr float kStallGain = 2000.f;       // getting this much closer (20 m) forgives stalls and replans
constexpr float kBrakeSpeed = 150.f;       // arrived: brake until slower than this
constexpr ULONGLONG kBrakeMs = 1500;
constexpr float kInputDeadzone = 0.1f;
constexpr ULONGLONG kTelemetryMs = 1000;   // driving state to the log this often
constexpr ULONGLONG kFlippedMs = 1500;     // upside down this long counts as flipped
constexpr float kHazardMargin = 350.f;
constexpr ULONGLONG kPauseMs = 15000;      // control lost (autosave, a short scene): wait this long to resume
constexpr ULONGLONG kOffRouteGraceMs = 2000; // no off-route replanning this soon after a plan
constexpr int kQuickFailRetries = 3;       // a search dead at once (mid-jump: no ground): retry this often
constexpr ULONGLONG kRetryMs = 600;
constexpr float kHazardSteps[] = {300.f, 700.f, 1100.f, 1500.f, 1900.f}; // points checked along a heading

enum class Phase { Idle, Plan, Drive, Turn, Reverse, Brake };

Phase gPhase = Phase::Idle;
Target gTarget;
std::vector<World::Vec> gRoute;
size_t gNext = 0;            // the route point steered at
ULONGLONG gPhaseUntil = 0;
ULONGLONG gJetsUntil = 0;   // recovery: jump jets on until then
float gRevSteer = 0;         // recovery: steering while backing up
ULONGLONG gTurnStart = 0;
ULONGLONG gProgressAt = 0;
World::Vec gProgressPos;
int gStalls = 0;
int gReplans = 0;
float gBest = 0;             // nearest the drive has come to the target
ULONGLONG gTelemetryAt = 0;
ULONGLONG gFlippedSince = 0; // when the hull turned upside down (0: it is not)
std::vector<World::Vec> gStuckSpots;
std::vector<World::Hazard> gHazards;
ULONGLONG gPausedAt = 0;     // control lost at (0: not paused)
ULONGLONG gPlannedAt = 0;
ULONGLONG gRetryAt = 0;      // a quick-failed search runs again at (0: none pending)
int gQuickFails = 0;
bool gClimbPlan = false;     // the running/last search is a climb search
bool gClimbRoute = false;    // the route being driven came from one
bool gPlanning = false;      // a search is running (in Phase::Plan, or behind the driving)
bool gRoutePartial = false;  // the route being driven ends short of the goal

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

void ResetProgress(const World::Vec& pos)
{
    gProgressPos = pos;
    gProgressAt = GetTickCount64();
}

// Start a search. `hold`: stop and wait for it (no route worth following: the start, after backing
// out of a stuck spot). Otherwise the Mako keeps driving the route it has while the search runs
// over the next frames, and the new route replaces it when found: no stop to think.
void Plan(const World::Vec& from, bool climb = false, bool hold = true)
{
    gClimbPlan = climb;
    gPlanning = true;
    World::Vec goal;
    if (!TargetPos(goal))
        goal = gTarget.pos;
    gHazards = World::Hazards();
    LOG_INFO("AutoDrive: %zu deadly volume(s)", gHazards.size());
    for (const World::Hazard& h : gHazards)
        LOG_INFO("AutoDrive:   %s%s at (%.0f, %.0f, %.0f) half (%.0f, %.0f, %.0f)", h.why.c_str(), h.shaped ? " [brush]" : "", h.centre.x, h.centre.y,
                 h.centre.z, h.extent.x, h.extent.y, h.extent.z);
    DriveGrid::Begin(from, goal, kArriveReach * 0.8f, gHazards, gStuckSpots, climb);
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
    const std::string name = gTarget.name;
    const float d = Geo::Dist2D(pv.pos, goal);
    const char* dir = DirectionWord(pv, goal);
    Stop(nullptr);
    std::string say;
    if (HazardAhead(pv.pos, Geo::YawTo(pv.pos, goal)))
        say = Vocab::DriveHazardStop(name, Geo::Meters(d), dir);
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
        LOG_INFO("AutoDrive: closed gate %s%s", g.why.c_str(), edge ? ", on the edge of the reached area" : "");
        if (edge && (!pick || Geo::Dist2D(g.door, goal) < Geo::Dist2D(pick->door, goal)))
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
    if (d < kArriveReach) {
        Speech::Speak(Vocab::WalkArrived(gTarget.name), true);
        return;
    }
    gStalls = 0;
    gReplans = 0;
    gBest = d;
    gFlippedSince = 0;
    gStuckSpots.clear();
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

void Stop(const char* say)
{
    const bool was = gPhase != Phase::Idle;
    gPhase = Phase::Idle;
    gPlanning = false;
    DriveGrid::Cancel();
    if (was)
        LOG_INFO("AutoDrive: stopped%s%s", say ? ": " : "", say ? say : "");
    if (was && say)
        Speech::Speak(say, true);
}

bool Driving() { return gPhase != Phase::Idle; }

bool Steer(const World::MoveAxes& real, World::MoveAxes& inj)
{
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
    if (!pv.tilted) {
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
    if (d < kArriveReach) {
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

    if (gRetryAt && now >= gRetryAt)
        Plan(pv.pos, false, gPhase == Phase::Plan);
    if (gPhase == Phase::Plan) {
        // No route to follow: hold still while one is worked out (OnTick runs the search).
        Put(pv, 0, pv.speed > kBrakeSpeed ? (pv.forwardVel >= 0 ? -1.f : 1.f) : 0.f, inj);
        return true;
    }

    if (gPhase == Phase::Reverse) {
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
        }
    }
    if (gNext + 1 == gRoute.size() && Geo::Dist2D(pv.pos, aim) < kPointReach) {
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
    {
        const World::Vec& from = gNext > 0 ? gRoute[gNext - 1] : aim;
        const float lx = aim.x - from.x, ly = aim.y - from.y, len2 = lx * lx + ly * ly;
        float t = len2 > 1.f ? ((pv.pos.x - from.x) * lx + (pv.pos.y - from.y) * ly) / len2 : 1.f;
        t = std::clamp(t, 0.f, 1.f);
        const World::Vec onLeg{from.x + lx * t, from.y + ly * t, 0};
        offLeg = gNext > 0 ? Geo::Dist2D(pv.pos, onLeg) : 0.f;
        if (gNext > 0 && !gPlanning && Geo::Dist2D(pv.pos, onLeg) > kOffRoute && now - gPlannedAt > kOffRouteGraceMs) {
            LOG_INFO("AutoDrive: %.0f m off the route, planning again while driving",
                     Geo::Dist2D(pv.pos, onLeg) / 100.f);
            Plan(pv.pos, false, false);
        }
    }

    const int want = Geo::YawTo(pv.pos, aim) & 0xFFFF;
    const int err = Geo::YawDelta(pv.bodyYaw, want);
    const int absErr = std::abs(err);

    // Facing well away and slow: a reversing turn swings the nose round in less room.
    if (gPhase == Phase::Drive && absErr > Deg(kTurnErr) && pv.speed < kTurnSpeed) {
        LOG_INFO("AutoDrive: facing %d deg off, turning on the spot", err * 360 / 65536);
        gPhase = Phase::Turn;
        gTurnStart = now;
    }
    float steer, throttle;
    if (gPhase == Phase::Turn) {
        if (absErr < Deg(kTurnDoneErr)) {
            gPhase = Phase::Drive;
        } else {
            // Legs back and forth: backing with the wheels turned away, then forward turned toward,
            // both swing the nose toward the route.
            const bool back = ((now - gTurnStart) / kTurnLegMs) % 2 == 0;
            const float toward = err > 0 ? 1.f : -1.f;
            Put(pv, back ? -toward : toward, back ? -0.7f : 0.6f, inj);
            return true;
        }
    }
    steer = std::clamp(float(err) / kSteerFull, -1.f, 1.f);
    // Wanted speed: cruise, less the further the nose is off, before a sharp corner, over lava,
    // off the route and near the goal. Throttle follows it; above it the reverse input brakes.
    float wanted = kCruise;
    if (absErr > Deg(25))
        wanted = std::min(wanted, 2000.f - (2000.f - kBendSpeed) * std::min(1.f, float(absErr - Deg(25)) / Deg(35)));
    // The sharpest corner within reach ahead.
    {
        float along = Geo::Dist2D(pv.pos, aim);
        for (size_t k = gNext; k + 1 < gRoute.size() && along < kCornerNear; k++) {
            const World::Vec& prev = k > 0 ? gRoute[k - 1] : pv.pos;
            const int turn = std::abs(Geo::YawDelta(Geo::YawTo(prev, gRoute[k]), Geo::YawTo(gRoute[k], gRoute[k + 1])));
            if (turn > Deg(110))
                wanted = std::min(wanted, kHairpinSpeed);
            else if (turn > Deg(60))
                wanted = std::min(wanted, kCornerSpeed);
            along += Geo::Dist2D(gRoute[k], gRoute[k + 1]);
        }
    }
    for (const World::Hazard& h : gHazards)
        if (!h.shaped && std::fabs(pv.pos.x - h.centre.x) <= h.extent.x &&
            std::fabs(pv.pos.y - h.centre.y) <= h.extent.y && pv.pos.z - (h.centre.z + h.extent.z) < kLavaHigh)
            wanted = std::min(wanted, kLavaSpeed);
    if (offLeg > kOffLeg)
        wanted = std::min(wanted, kOffLegSpeed);
    if (d < kSlowNear)
        wanted = std::min(wanted, kGoalSpeed);
    throttle = std::clamp((wanted - pv.speed) / kSpeedGain, -1.f, 1.f);
    if (throttle > 0)
        throttle = std::max(throttle, 0.5f); // enough to climb
    // A climb route's steep uphill leg, nose roughly onto it: full throttle with the jump jets, as a
    // sighted driver takes a slope the wheels alone do not (never over lava).
    // Any uphill leg steeper than kBoostGrade, nose onto it: the boosters too (LeftShift), as the
    // wheels alone crawl up it.
    bool climbing = false, boosting = false;
    if (absErr < Deg(45)) {
        const World::Vec& from = gNext > 0 ? gRoute[gNext - 1] : pv.pos;
        const float run = Geo::Dist2D(from, aim);
        const float grade = run > 1.f ? (aim.z - from.z) / run : 0.f;
        boosting = grade > kBoostGrade;
        climbing = gClimbRoute && grade > DriveGrid::MaxGrade() && !LavaBelow(pv.pos);
        if (boosting)
            throttle = 1.f;
    }
    static int sWas = 0;
    const int nowState = climbing ? 2 : boosting ? 1 : 0;
    if (nowState != sWas)
        LOG_INFO("AutoDrive: %s", nowState == 2   ? "steep leg: full throttle, boosters and jump jets"
                                  : nowState == 1 ? "uphill leg: full throttle with boosters"
                                                  : "uphill leg done");
    sWas = nowState;
    Put(pv, steer, throttle, inj);
    inj.jets = climbing;
    inj.boost = boosting;

    if (now - gTelemetryAt >= kTelemetryMs) {
        gTelemetryAt = now;
        LOG_INFO("AutoDrive: at (%.0f, %.0f, %.0f) %.0f m to go, point %zu/%zu %.0f m off, speed %.0f, hull %d want "
                 "%d, off leg %.0f m; steer %.2f thr %.2f -> vehicle thr %.2f steer %.2f",
                 pv.pos.x, pv.pos.y, pv.pos.z, d / 100.f, gNext + 1, gRoute.size(), Geo::Dist2D(pv.pos, aim) / 100.f,
                 pv.speed, (pv.bodyYaw & 0xFFFF) * 360 / 65536, want * 360 / 65536, offLeg / 100.f, steer, throttle, pv.throttleIn,
                 pv.steeringIn);
    }
    return true;
}

void OnTick(bool scannerActive)
{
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
    const DriveGrid::Status st = DriveGrid::Step(kPlanTraces);
    if (st != DriveGrid::Status::Running)
        gPlanning = false; // Plan() below may start the next one
    // Walled in by slopes the normal search refuses (and no closed gate to blame): look for the
    // gentlest way up instead, as a sighted driver charges the slope with the jump jets.
    auto climbInstead = [&]() {
        if (gClimbPlan || !DriveGrid::Exhausted())
            return false;
        World::PlayerView pv;
        World::Vec goal;
        if (!World::Player(pv) || !TargetPos(goal))
            return false;
        if (StopForGate(pv, goal))
            return true; // a closed gate is the wall: the drive stopped at it
        LOG_INFO("AutoDrive: walled in by steep ground, looking for a way to climb out");
        Plan(pv.pos, true, gPhase == Phase::Plan);
        return true;
    };
    switch (st) {
    case DriveGrid::Status::Found:
    case DriveGrid::Status::Partial: {
        if (st == DriveGrid::Status::Partial) {
            if (climbInstead())
                break;
            World::PlayerView pv;
            World::Vec goal;
            if (World::Player(pv) && TargetPos(goal) && StopForGate(pv, goal))
                break;
        }
        gClimbRoute = gClimbPlan;
        gRoutePartial = st == DriveGrid::Status::Partial;
        gRoute = DriveGrid::Path();
        gNext = 0; // a route planned behind the driving starts where the Mako was: Steer skips ahead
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
        if (DriveGrid::Expansions() < 5 && ++gQuickFails <= kQuickFailRetries) {
            LOG_INFO("AutoDrive: the search died at the start (airborne?), trying again");
            gRetryAt = now + kRetryMs;
            break;
        }
        if (climbInstead())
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
