#include "navgrid.h"

#include "geometry.h"
#include "log.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <queue>
#include <unordered_map>

namespace NavGrid {

namespace {

constexpr float kCell = 50.f;          // grid spacing, Unreal units (0.5 m)
constexpr float kZBucket = 60.f;       // floors closer than this in height are the same cell
constexpr float kGoalHeight = 250.f;   // goal counts as reached within this height below the pawn centre...
constexpr float kGoalAbove = 150.f;    // ...or this much above it (more is a walkway overhead: Noveria's kit)
constexpr int kSmoothSpan = 16;        // furthest raw point a straightened leg may skip to
constexpr float kWideWeight = 2.f;     // wide searches: weighted A*
float gWeight = 1.f;

struct Node {
    World::Vec p; // floor point
    float g = 0;
    int parent = -1;
    bool closed = false;
};

Status gStatus = Status::Idle;
World::Vec gGoal;
float gReach = 0;
World::PawnShape gShape;
std::vector<Node> gNodes;
std::unordered_map<long long, int> gIndex;
std::unordered_map<long long, World::Vec> gProbe; // a cell's floor point (z NAN = no floor)
using QE = std::pair<float, int>;
std::priority_queue<QE, std::vector<QE>, std::greater<QE>> gOpen;
int gExpansions = 0;
int gMaxExpansions = kUsualExpansions;
int gBest = 0;
float gBestH = 0;
int gTraces = 0;
std::vector<World::Vec> gPath;
// Squeeze: plan as the narrowest Shepard's collision cylinder is seen to get (20 against 30
// standing; it changes with stance), through gaps the usual width leaves out (Peak 15's quarantine
// lab: 40 units between a cargo crate and the pit rail). A last resort: a gap too tight after all
// ends as a stall.
constexpr float kSqueezeRadius = 20.f;
bool gSqueeze = false;
std::unordered_map<void*, int> gAvoidDoors;

long long Key(int x, int y, int zb)
{
    return (static_cast<long long>(x & 0xFFFFF) << 40) | (static_cast<long long>(y & 0xFFFFF) << 20) |
           static_cast<long long>(zb & 0xFFFFF);
}

int Bucket(float z) { return static_cast<int>(std::floor(z / kZBucket)); }

// Box goal (a streaming volume): reached once the pawn centre is this far inside it.
constexpr float kBoxInset = 40.f;
bool gBoxGoal = false;
World::Vec gBoxExtent;

// The goal point nearest to `p`: the point goal itself, or `p` clamped into the box.
World::Vec Nearest(const World::Vec& p)
{
    if (!gBoxGoal)
        return gGoal;
    auto clamp = [](float v, float c, float e) { return std::clamp(v, c - e, c + e); };
    float ix = std::max(0.f, gBoxExtent.x - kBoxInset), iy = std::max(0.f, gBoxExtent.y - kBoxInset);
    return {clamp(p.x, gGoal.x, ix), clamp(p.y, gGoal.y, iy), clamp(p.z, gGoal.z, gBoxExtent.z)};
}

float Heuristic(const World::Vec& floor)
{
    World::Vec centre{floor.x, floor.y, floor.z + gShape.halfHeight};
    World::Vec g = Nearest(centre);
    return Geo::Dist2D(floor, g) + 0.5f * std::fabs(centre.z - g.z);
}

bool Reached(const World::Vec& floor)
{
    World::Vec centre{floor.x, floor.y, floor.z + gShape.halfHeight};
    World::Vec g = Nearest(centre);
    if (gBoxGoal)
        return Geo::Dist2D(centre, g) < 1.f && std::fabs(centre.z - g.z) < 1.f;
    float dz = g.z - centre.z;
    return Geo::Dist2D(floor, g) <= gReach && dz < kGoalAbove && dz > -kGoalHeight;
}

// The floor under (x, y) within a step up or a short step down of `fromFloor`. False for a hole,
// a drop, or a slope too steep to walk.
bool ProbeFloor(float x, float y, float fromFloor, float& outZ, bool* mover = nullptr)
{
    gTraces++;
    World::Vec s{x, y, fromFloor + gShape.maxStep + 20.f};
    World::Vec e{x, y, fromFloor - gShape.maxStep - 40.f};
    World::TraceHit h = World::Trace(s, e, {0, 0, 0}, false);
    // A shut door: the probe starts inside its box and reports its top face from within (normal
    // down), so every shut doorway read as a hole and no route went through one (Rift Station's
    // way to the quarantine lift). A doorway has floor at the threshold; the walk opens the door,
    // or stops at it and says so (BlockedByDoor).
    if (h.blocked && h.soft && h.mover) {
        outZ = fromFloor;
        if (mover)
            *mover = true;
        return true;
    }
    if (!h.blocked || h.normal.z < gShape.walkableZ)
        return false;
    outZ = h.loc.z;
    if (mover)
        *mover = h.mover;
    return true;
}

// Floor found above the floor it is reached from can be the top of something thin: Rift Station's
// rail round its pit stands a step above the ramp beside it, and the walk went for its top. Floor a
// pawn stands on spreads round the point: at least three of four points kSupportOff out are floor
// within kSupportDz of it (a floor's edge, a stair or a ramp passes; a rail's top does not).
constexpr float kSupportRise = 8.f;
constexpr float kSupportOff = 18.f;
constexpr float kSupportDz = 24.f;
bool Supported(float x, float y, float z, float fromFloor)
{
    if (z - fromFloor <= kSupportRise)
        return true;
    static const float kDir[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    int ok = 0;
    for (int i = 0; i < 4; i++) {
        float fz;
        if (ProbeFloor(x + kDir[i][0] * kSupportOff, y + kDir[i][1] * kSupportOff, z, fz) &&
            std::fabs(fz - z) <= kSupportDz)
            ok++;
        if (ok + (3 - i) < 3)
            return false; // cannot reach three any more
    }
    return ok >= 3;
}

// The cell's floor point: under its centre, or when that is a hole, under a point off the centre (a
// cell whose centre falls in the slot between a lift car and its landing still has floor at the
// slot's edges). NoGap decides whether the way to it is open.
constexpr float kOffCentre = kCell * 0.35f;
bool ProbeCached(int cx, int cy, float wx, float wy, float fromFloor, World::Vec& out)
{
    long long key = Key(cx, cy, Bucket(fromFloor));
    auto it = gProbe.find(key);
    if (it != gProbe.end()) {
        if (std::isnan(it->second.z))
            return false;
        out = it->second;
        return true;
    }
    static const float kOff[5][2] = {{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (auto& o : kOff) {
        float x = wx + o[0] * kOffCentre, y = wy + o[1] * kOffCentre, z;
        if (ProbeFloor(x, y, fromFloor, z) && Supported(x, y, z, fromFloor)) {
            out = {x, y, z};
            gProbe.emplace(key, out);
            return true;
        }
    }
    gProbe.emplace(key, World::Vec{wx, wy, NAN});
    return false;
}

// Characters to route round (Avoid): pawn centres. A way passing closer than kAvoidClear (the two
// cylinders' radii and a margin) to one, at about its height, is blocked.
std::vector<World::Vec> gAvoid;
constexpr float kAvoidClear = 85.f;
constexpr float kAvoidHeight = 200.f;

float SegmentDist2D(const World::Vec& a, const World::Vec& b, const World::Vec& p)
{
    float vx = b.x - a.x, vy = b.y - a.y;
    float len2 = vx * vx + vy * vy;
    float t = len2 > 0 ? std::clamp(((p.x - a.x) * vx + (p.y - a.y) * vy) / len2, 0.f, 1.f) : 0.f;
    float dx = a.x + vx * t - p.x, dy = a.y + vy * t - p.y;
    return std::sqrt(dx * dx + dy * dy);
}

// a, b: floor points.
bool NearAvoided(const World::Vec& a, const World::Vec& b)
{
    for (const World::Vec& o : gAvoid) {
        float feet = o.z - gShape.halfHeight; // roughly the character's floor
        if (std::fabs(feet - a.z) > kAvoidHeight && std::fabs(feet - b.z) > kAvoidHeight)
            continue;
        // Already touching it (the start): only moving away is allowed, never closer on the way.
        float da = Geo::Dist2D(a, o);
        if (SegmentDist2D(a, b, o) < std::min(kAvoidClear, da - 1.f))
            return true;
    }
    return false;
}

// A pawn-sized box (its bottom lifted by one step, so stairs pass) slides from floor a to floor b
// without hitting anything solid. Doors and characters count as passable (they move), except those
// set to be routed round (Avoid).
bool Clear(const World::Vec& a, const World::Vec& b)
{
    if (!gAvoid.empty() && NearAvoided(a, b))
        return false;
    gTraces++;
    float lift = gShape.maxStep + 2.f;
    float ez = std::max(10.f, gShape.halfHeight - lift * 0.5f - 2.f);
    World::Vec ext{gShape.radius * 0.85f, gShape.radius * 0.85f, ez};
    World::Vec s{a.x, a.y, a.z + lift + ez};
    World::Vec e{b.x, b.y, b.z + lift + ez};
    World::TraceHit h = World::Trace(s, e, ext, true);
    if (!h.blocked || !h.soft)
        return !h.blocked;
    const auto door = gAvoidDoors.find(h.by);
    World::Vec pos;
    return door == gAvoidDoors.end() || !World::Locate(h.by, door->second, pos);
}

// Floor all the way from floor a to floor b, probed closer than a cell: the player cannot step off a
// ledge, so a slot narrower than a cell (the CIC's trench round the galaxy map's platform) stops
// the pawn at its edge, while the cells either side of it both have floor.
// A lift is the exception: the slot between its car (or the car door's sill) and the landing, about
// as wide as that trench, is stepped over (Peak 15's reactor lift: 22 and 32 units; its quarantine
// lift: 52). A slot no wider
// than kLiftSlot with a moving part's floor at one edge passes.
constexpr float kGapProbe = 25.f;
constexpr float kSlotStep = 4.f;

// The most the floor may rise between two probes kGapProbe apart: one step. A walkable ramp climbs
// at most about kGapProbe there, a stair one riser; a cell's floor probe reaches higher (a 45-degree
// ramp climbs a whole cell), so a rail or a counter top a little above the step height read as floor.
float MaxRise() { return gShape.maxStep + 8.f; }
// The pawn's cylinder (60 across) spans a slot narrower than itself and the walk carries it over;
// Peak 15's quarantine lift leaves 52 between its car door's sill and the landing.
constexpr float kLiftSlot = 56.f;

// From floor at distance `from` along a->b (z there `z`, riding `beforeMover`), in fine steps to the
// slot and across it: the floor after it. False when that floor is more than kLiftSlot past the
// slot's start. `beforeMover` ends as the slot's near edge.
bool SlotAcross(const World::Vec& a, const World::Vec& b, float len, float from, float z, bool& beforeMover,
                float& slotEnd, float& endZ, bool& endMover)
{
    float d = from, slotStart = -1.f;
    while (d < len) {
        d = std::min(d + kSlotStep, len);
        float t = d / len, fz;
        bool mover = false;
        if (!ProbeFloor(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, z, fz, &mover)) {
            if (slotStart < 0)
                slotStart = d;
            else if (d - slotStart > kLiftSlot)
                return false;
            continue;
        }
        if (slotStart < 0) { // floor still: the slot is further on
            z = fz;
            beforeMover = mover;
            continue;
        }
        slotEnd = d;
        endZ = fz;
        endMover = mover;
        return true;
    }
    return false;
}

bool NoGap(const World::Vec& a, const World::Vec& b)
{
    float len = Geo::Dist2D(a, b);
    int steps = static_cast<int>(std::ceil(len / kGapProbe));
    float z = a.z;
    float lastD = 0.f;      // where the last floor was probed
    bool lastMover = false; // and whether it rides (a car, a door)
    bool knowA = steps <= 1;
    for (int k = 1; k < steps; k++) {
        float d = len * k / steps;
        if (d <= lastD)
            continue; // already crossed by a slot measurement
        float fz;
        bool mover = false;
        if (ProbeFloor(a.x + (b.x - a.x) * (d / len), a.y + (b.y - a.y) * (d / len), z, fz, &mover)) {
            if (fz - z > MaxRise())
                return false; // a ledge, not a step (the rail round Rift Station's pit)
            z = fz;
            lastD = d;
            lastMover = mover;
            continue;
        }
        if (lastD == 0.f && !knowA) { // the slot comes right after a: does a's floor ride?
            float az;
            ProbeFloor(a.x, a.y, z, az, &lastMover);
            knowA = true;
        }
        float end, endZ;
        bool endMover = false;
        if (!SlotAcross(a, b, len, lastD, z, lastMover, end, endZ, endMover) || !(lastMover || endMover))
            return false;
        z = endZ;
        lastD = end;
        lastMover = endMover;
    }
    return b.z - z <= MaxRise() && z - b.z <= gShape.maxStep + 40.f;
}

// Clear AND floor all the way: no hole between the two points.
bool Walkable(const World::Vec& a, const World::Vec& b)
{
    return Clear(a, b) && NoGap(a, b);
}

void Finish(bool reached)
{
    std::vector<World::Vec> raw;
    for (int i = gBest; i >= 0; i = gNodes[i].parent)
        raw.push_back(gNodes[i].p);
    std::reverse(raw.begin(), raw.end());

    gPath.clear();
    if (raw.size() > 1) {
        // Straighten: from each point, jump to the furthest of a few candidates still walkable.
        std::vector<World::Vec> out{raw[0]};
        size_t i = 0;
        while (i + 1 < raw.size()) {
            size_t next = i + 1;
            for (size_t span = kSmoothSpan; span > 1; span /= 2) {
                size_t j = std::min(raw.size() - 1, i + span);
                if (j > i + 1 && Walkable(raw[i], raw[j])) {
                    next = j;
                    break;
                }
            }
            out.push_back(raw[next]);
            i = next;
        }
        for (size_t k = 1; k < out.size(); k++) // the first point is where the pawn stands
            gPath.push_back({out[k].x, out[k].y, out[k].z + gShape.halfHeight});
    }

    if (reached)
        gStatus = Status::Found;
    else
        gStatus = gPath.empty() ? Status::Failed : Status::Partial;
    const World::Vec& end = gNodes[gBest].p;
    LOG_INFO("NavGrid: %s after %d expansions, %zu raw cells, %zu legs, ending at (%.0f, %.0f, %.0f)",
             reached ? "found" : (gPath.empty() ? "failed" : "partial"), gExpansions, raw.size(), gPath.size(), end.x,
             end.y, end.z);
    gOpen = {};
    gIndex.clear();
    gProbe.clear();
}

} // namespace

void BeginBox(const World::Vec& from, const World::Vec& centre, const World::Vec& extent)
{
    Begin(from, centre, 0.f);
    gBoxGoal = true;
    gBoxExtent = extent;
    gBestH = Heuristic(gNodes[0].p);
    gOpen = {};
    gOpen.push({gBestH, 0});
}

void Begin(const World::Vec& from, const World::Vec& goal, float reach, int maxExpansions)
{
    Cancel();
    gMaxExpansions = maxExpansions;
    // A wide search crosses open, rocky ground (a hillside of boulders): plain A* spends its cells
    // filling every hollow near the start. Weighted toward the goal it gets far, a little less short.
    gWeight = maxExpansions >= kWideExpansions ? kWideWeight : 1.f;
    World::Shape(gShape);
    if (gSqueeze && gShape.radius > kSqueezeRadius)
        gShape.radius = kSqueezeRadius;
    gGoal = goal;
    gReach = reach;
    gBoxGoal = false;
    Node start;
    start.p = {from.x, from.y, from.z - gShape.halfHeight};
    // The real floor under the pawn: its centre minus the cylinder's half height is only a guess.
    World::LogNextTraces(4);
    World::TraceHit floor = World::Trace(from, {from.x, from.y, from.z - gShape.halfHeight * 2.f - 100.f}, {0, 0, 0}, false);
    LOG_INFO("NavGrid: begin at (%.0f, %.0f, %.0f) r=%.0f hh=%.0f step=%.0f walkZ=%.2f; floor %s at z=%.0f normalZ=%.2f",
             from.x, from.y, from.z, gShape.radius, gShape.halfHeight, gShape.maxStep, gShape.walkableZ,
             floor.blocked ? "hit" : "MISSED", floor.loc.z, floor.normal.z);
    if (floor.blocked)
        start.p.z = floor.loc.z;
    gNodes.push_back(start);
    gIndex[Key(static_cast<int>(std::floor(from.x / kCell)), static_cast<int>(std::floor(from.y / kCell)),
               Bucket(start.p.z))] = 0;
    gBest = 0;
    gBestH = Heuristic(start.p);
    gOpen.push({gBestH, 0});
    gStatus = Status::Running;
}

Status Step(int traceBudget)
{
    if (gStatus != Status::Running)
        return gStatus;
    static const int kDirs[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
    gTraces = 0;
    while (gTraces < traceBudget) {
        if (gOpen.empty() || gExpansions >= gMaxExpansions) {
            Finish(false);
            return gStatus;
        }
        int i = gOpen.top().second;
        gOpen.pop();
        if (gNodes[i].closed)
            continue;
        gNodes[i].closed = true;
        gExpansions++;
        World::Vec p = gNodes[i].p;
        float h = Heuristic(p);
        if (h < gBestH) {
            gBestH = h;
            gBest = i;
        }
        if (Reached(p)) {
            gBest = i;
            Finish(true);
            return gStatus;
        }
        int cx = static_cast<int>(std::floor(p.x / kCell));
        int cy = static_cast<int>(std::floor(p.y / kCell));
        for (auto& d : kDirs) {
            int nx = cx + d[0], ny = cy + d[1];
            float wx = (nx + 0.5f) * kCell, wy = (ny + 0.5f) * kCell;
            bool first = gExpansions == 1; // log the start cell's neighbours: why a search dies at once
            // False when the way to np is blocked or has a gap; true when np was queued, or needs not be.
            auto consider = [&](const World::Vec& np, const char* what) {
                float fz = np.z;
                long long key = Key(nx, ny, Bucket(fz));
                auto it = gIndex.find(key);
                if (it != gIndex.end() && gNodes[it->second].closed)
                    return true;
                float g = gNodes[i].g + Geo::Dist2D(p, np) + std::fabs(fz - p.z);
                if (it != gIndex.end() && g >= gNodes[it->second].g)
                    return true;
                if (!Clear(p, np)) {
                    if (first)
                        LOG_INFO("NavGrid:  (%d,%d) %s z=%.0f but blocked", d[0], d[1], what, fz);
                    return false;
                }
                if (!NoGap(p, np)) {
                    if (first)
                        LOG_INFO("NavGrid:  (%d,%d) %s z=%.0f but a gap on the way", d[0], d[1], what, fz);
                    return false;
                }
                if (first)
                    LOG_INFO("NavGrid:  (%d,%d) open, %s z=%.0f", d[0], d[1], what, fz);
                int idx;
                if (it == gIndex.end()) {
                    idx = static_cast<int>(gNodes.size());
                    gNodes.push_back({np, g, i, false});
                    gIndex.emplace(key, idx);
                } else {
                    idx = it->second;
                    gNodes[idx].g = g;
                    gNodes[idx].parent = i;
                }
                gOpen.push({g + gWeight * Heuristic(np), idx});
                return true;
            };
            World::Vec np;
            if (ProbeCached(nx, ny, wx, wy, p.z, np)) {
                if (consider(np, "floor"))
                    continue;
            } else if (first) {
                LOG_INFO("NavGrid:  (%d,%d) no floor near z=%.0f", d[0], d[1], p.z);
            }
            // From a node off its cell's centre (the start, or a point found this way), the point
            // straight on from it is the cell's second candidate. A slot narrower than a cell and off
            // the grid's lines has its cells' floor points on its walls (Feros, BIOA_WAR20: Shepard in
            // a cleft in the rubble 15 off the cell centres, every first step blocked); the straight-on
            // points follow it. A node at its cell's centre has none: that point is the cell's own.
            float sx = p.x + d[0] * kCell, sy = p.y + d[1] * kCell, sz;
            if (std::fabs(sx - wx) > 5.f || std::fabs(sy - wy) > 5.f) {
                if (ProbeFloor(sx, sy, p.z, sz) && Supported(sx, sy, sz, p.z))
                    consider({sx, sy, sz}, "straight on");
            }
        }
    }
    return gStatus;
}

const std::vector<World::Vec>& Path() { return gPath; }

void AvoidDoor(void* actor, int index) { gAvoidDoors[actor] = index; }
void ClearAvoidedDoors() { gAvoidDoors.clear(); }

void Avoid(std::vector<World::Vec> pawns) { gAvoid = std::move(pawns); }

void Squeeze(bool on) { gSqueeze = on; }

bool WalkableBetween(const World::Vec& from, const World::Vec& to)
{
    const float hh = gShape.halfHeight;
    return Walkable({from.x, from.y, from.z - hh}, {to.x, to.y, to.z - hh});
}

bool DropToTransition(const World::Vec& lip, const World::Vec& marker, World::Vec& landing)
{
    // Only bridge the final few metres to the lower transition. Probe the whole
    // runout: a platform across a chasm must never look like a step down.
    constexpr float maxDrop = 320.f;
    const float length = Geo::Dist2D(lip, marker);
    if (length < 1.f || length > 400.f || lip.z <= marker.z)
        return false;
    World::PawnShape shape;
    if (!World::Shape(shape))
        return false;
    const float top = lip.z - shape.halfHeight;
    const int samples = static_cast<int>(std::ceil(length / kGapProbe));
    float floor = top;
    for (int i = 1; i <= samples; ++i) {
        const float t = static_cast<float>(i) / samples;
        const float x = lip.x + (marker.x - lip.x) * t, y = lip.y + (marker.y - lip.y) * t;
        const auto hit = World::Trace({x, y, top + shape.maxStep}, {x, y, top - maxDrop}, {}, false);
        if (!hit.blocked || hit.normal.z < shape.walkableZ || hit.loc.z > floor + shape.maxStep)
            return false;
        floor = hit.loc.z;
    }
    if (top - floor <= shape.maxStep || std::fabs(marker.z - floor) > shape.halfHeight)
        return false;
    for (const World::Vec offset : {World::Vec{shape.radius, 0, 0}, {-shape.radius, 0, 0},
                                    {0, shape.radius, 0}, {0, -shape.radius, 0}}) {
        float z;
        if (!ProbeFloor(marker.x + offset.x, marker.y + offset.y, floor, z) || std::fabs(z - floor) > shape.maxStep)
            return false;
    }
    landing = {marker.x, marker.y, floor + shape.halfHeight};
    // As in the walking sweep, lift the bottom by one step for sloping ground.
    const float lift = shape.maxStep * 0.5f;
    World::Vec ext{shape.radius, shape.radius, shape.halfHeight - lift};
    World::Vec start{lip.x, lip.y, lip.z + lift + 2.f};
    World::Vec over{marker.x, marker.y, start.z};
    World::Vec end{landing.x, landing.y, landing.z + lift + 2.f};
    return !World::Trace(start, over, ext, true).blocked && !World::Trace(over, end, ext, true).blocked;
}

bool ClearBetween(const World::Vec& fromCentre, const World::Vec& toCentre)
{
    World::Shape(gShape);
    World::Vec a{fromCentre.x, fromCentre.y, fromCentre.z - gShape.halfHeight};
    World::Vec b{toCentre.x, toCentre.y, toCentre.z - gShape.halfHeight};
    return Clear(a, b);
}

void Cancel()
{
    gStatus = Status::Idle;
    gNodes.clear();
    gIndex.clear();
    gProbe.clear();
    gOpen = {};
    gExpansions = 0;
    gPath.clear();
}

} // namespace NavGrid
