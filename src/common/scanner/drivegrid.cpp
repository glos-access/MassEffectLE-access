#include "drivegrid.h"

#include "geometry.h"
#include "log.h"

#include <windows.h>

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdint>
#include <cmath>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace DriveGrid {

namespace {

constexpr float kCell = 400.f;         // grid spacing (4 m)
constexpr float kHalf = kCell / 2.f;   // ground probes also sit between cells (2 m resolution)
constexpr float kZBucket = 400.f;      // ground closer than this in height is the same cell
constexpr float kProbeUp = 500.f;      // ground probes start this far above the last ground (its band)...
constexpr float kLowProbeUp = 200.f;  // ...or this far, when that start is inside solid
constexpr float kProbeBand = 100.f;   // ... rounded up to this (the probe cache key)
constexpr float kProbeDown = 1600.f;   // ...and reach this far below it
constexpr float kGroundZ = 0.55f;      // ground normal at least this upright (about 57 degrees)
constexpr float kMaxGrade = 0.75f;     // rise over run between probes 2 m apart (about 37 degrees)
constexpr float kSweepLift = 210.f;    // the hull sweep runs this high over the ground...
constexpr World::Vec kSweepExtent{150.f, 150.f, 60.f}; // ...with this half size (rocks lower pass)
constexpr float kSweepWallZ = 0.6f;    // a sweep hit flatter than this is a slope, not a wall
constexpr float kHazardMargin = 400.f; // keep this far off a lava / kill box (sideways)
constexpr float kHazardAbove = 250.f;  // ...and ground this little over its top counts as in it
constexpr float kHazardShy = 800.f;    // over a lava box, ground lower than this above it costs more:
constexpr float kHazardShyCost = 4.f;  // ...up to this many times the distance (keeps to the high middle)
constexpr float kBlockedRadius = 600.f;
constexpr float kEdgeDrop = 1.0f;       // ground falling away steeper than 45 degrees is a drop-off...
constexpr float kEdgeCostNear = 6.f;   // ... costing this much extra 4 m from it
constexpr float kEdgeCostFar = 2.f;    // ... and this 8 m from it
constexpr float kEscapeLavaCost = 60.f; // starting in lava: each metre of it costs this many
constexpr float kWeight = 1.6f;        // weighted A*: a little longer routes for far fewer expansions
constexpr int kMaxExpansions = 60000;
constexpr float kShapeProbeZ = 150.f;  // shaped hazards are tested this far over the ground (the hull)
// Straightening: the raw route zigzags cell to cell (45 and 90 degree jogs every 4 m), which the
// driver would take as corners and slow for. A leg may skip ahead to any later raw point it can drive
// to straight, as long as it keeps within kSmoothSlack of the raw points it skips (the corridor the
// search judged: drop-off and lava costs included).
constexpr int kSmoothSpan = 50;        // furthest raw point a straightened leg may skip to (200 m)
constexpr float kSmoothSlack = 350.f;
constexpr int kSmoothTraces = 4000;    // budget for straightening one route (probes are mostly cached)
// Climb search (Begin(climb)): for a Mako walled in by slopes the normal search refuses (an
// uncharted world's crash site at the bottom of a 30 m basin, BIOA_UNC71 2026-11-14), steep ground
// is drivable but costly, so the route takes the gentlest way up (with the jump jets).
constexpr float kClimbProbeUp = 1000.f; // a 4 m step may rise this much
constexpr float kClimbGroundZ = 0.35f;  // about 70 degrees
constexpr float kClimbMaxGrade = 1.8f;  // about 61 degrees
constexpr float kClimbCost = 20.f;      // per unit of distance, per unit of grade over kMaxGrade
constexpr World::Vec kClimbSweepExtent{50.f, 50.f, 50.f};

float gProbeUp = kProbeUp, gGroundZ = kGroundZ, gMaxGrade = kMaxGrade;
bool gClimb = false;

struct Node {
    World::Vec p; // ground point
    float g = 0;
    int parent = -1;
    bool closed = false;
    bool edge = false; // within 8 m of a drop-off (EdgeCost)
};

std::vector<World::Vec> gDropEnds; // the finished route's legs that run along a drop-off (their ends)

Status gStatus = Status::Idle;
World::Vec gGoal;
float gReach = 0;
float gGoalHalfHeight = -1.f; // streaming trigger height tolerance, negative for ordinary destinations
float gHullHeight = 0.f;
std::vector<World::Hazard> gHazards;
std::vector<World::Vec> gBlocked;
std::vector<Node> gNodes;
std::unordered_map<long long, int> gIndex;
std::unordered_map<long long, float> gProbe; // ground probe results (NAN = none)
std::unordered_map<long long, bool> gShapeCache; // shaped hazard tests per 2 m lattice point
std::unordered_map<void*, bool> gAutoDoors;      // blockers checked for being a door that opens itself
std::priority_queue<std::pair<float, int>, std::vector<std::pair<float, int>>, std::greater<>> gOpen;
std::vector<World::Vec> gPath;
int gBest = 0;
float gBestH = 0;
int gExpansions = 0;
int gTraces = 0;
int gWhyNoGround = 0, gWhySteep = 0, gWhyWall = 0, gWhyHazard = 0;

long long Key(int x, int y, int zb)
{
    return (static_cast<long long>(x & 0xFFFFF) << 40) | (static_cast<long long>(y & 0xFFFFF) << 20) | (zb & 0xFFFFF);
}

// Diagnostics: what the search learnt about each cell, drawn to drivegrid.ppm beside the log.
enum Mark : uint8_t { kUnknown, kReached, kSteep, kWall, kLava, kNoGround };
std::unordered_map<long long, uint8_t> gMarks;
std::unordered_set<long long> gReachedCells; // the last finished search's drivable cells (Touches)
float gEndDist = 0;                           // the finished search's best cell to the goal
bool gExhausted = false;                      // ... and it ran out of cells, not of time
Mark gLastWhy = kUnknown;
World::Vec gStartPos;

void MarkCell(float x, float y, Mark m)
{
    const long long k = Key(static_cast<int>(std::floor(x / kCell)), static_cast<int>(std::floor(y / kCell)), 0);
    uint8_t& v = gMarks[k];
    if (v != kReached)
        v = m;
}

int Bucket(float z) { return static_cast<int>(std::floor(z / kZBucket)); }

float HeightMiss(const World::Vec& p)
{
    return gGoalHalfHeight < 0.f ? 0.f : std::max(0.f, std::fabs(p.z + gHullHeight - gGoal.z) - gGoalHalfHeight);
}

float Heuristic(const World::Vec& p)
{
    float horizontal = Geo::Dist2D(p, gGoal);
    return horizontal + HeightMiss(p);
}

bool gEscape = false; // the Mako starts in lava: lava cells only cost more, so it can drive out

// A closed door the game opens as the Mako comes up to it (Noveria's garage airlock): not a wall.
bool IsAutoDoor(void* actor)
{
    if (!actor)
        return false;
    auto it = gAutoDoors.find(actor);
    if (it == gAutoDoors.end()) {
        it = gAutoDoors.emplace(actor, World::AutoDoor(actor)).first;
        if (it->second)
            LOG_INFO("DriveGrid: a door (in %s) opens by itself: driving through it", World::ActorPackage(actor).c_str());
    }
    return it->second;
}

// Where traces met doors that open by themselves, kept across searches (doors stay put): the driver
// slows for them, as a door opening at boost speed is a wall (Feros' skyway, BIOA_WAR40, 2026-11-20).
std::vector<World::Vec> gDoorSpots;
constexpr float kDoorSpotApart = 300.f;
constexpr size_t kMaxDoorSpots = 64;

// IsAutoDoor for a trace's blocker, noting where the trace met it.
bool PassDoor(const World::TraceHit& h)
{
    if (!h.blocked || !IsAutoDoor(h.by))
        return false;
    for (const World::Vec& q : gDoorSpots)
        if (Geo::Dist2D(q, h.loc) < kDoorSpotApart)
            return true;
    if (gDoorSpots.size() >= kMaxDoorSpots)
        gDoorSpots.erase(gDoorSpots.begin());
    gDoorSpots.push_back(h.loc);
    return true;
}

// Extra cost per unit of distance for ground over a lava box: the lower above the lava, the more.
// Lava boxes are loose bounds round whole lakes; the road through them is the higher ground.
float HazardShy(const World::Vec& ground)
{
    float worst = 0;
    for (const World::Hazard& h : gHazards)
        if (!h.shaped &&
            std::fabs(ground.x - h.centre.x) <= h.extent.x + kHazardMargin &&
            std::fabs(ground.y - h.centre.y) <= h.extent.y + kHazardMargin) {
            const float above = ground.z - (h.centre.z + h.extent.z);
            if (gEscape && above <= kHazardAbove && above > -1000.f)
                return kEscapeLavaCost; // in it: the shortest way out, whatever the goal
            if (above < kHazardShy && above > -1000.f)
                worst = std::max(worst, kHazardShyCost * (1.f - std::max(0.f, above) / kHazardShy));
        }
    return worst * (gEscape ? 5.f : 1.f);
}

bool InHazard(const World::Vec& ground)
{
    // Lava trigger boxes are thin slabs at the lava's surface: ground well over the top is safe.
    // Tall kill brushes are tested exactly, where the hull would be.
    if (!gEscape)
        for (size_t i = 0; i < gHazards.size(); i++) {
            const World::Hazard& h = gHazards[i];
            if (h.shaped) {
                if (std::fabs(ground.x - h.centre.x) > h.extent.x || std::fabs(ground.y - h.centre.y) > h.extent.y)
                    continue;
                const int ix = static_cast<int>(std::lround(ground.x / kHalf)),
                          iy = static_cast<int>(std::lround(ground.y / kHalf));
                const long long key = Key(ix, iy, static_cast<int>(std::floor(ground.z / kHalf))) ^
                                      (static_cast<long long>(i & 0xF) << 60);
                auto it = gShapeCache.find(key);
                if (it == gShapeCache.end())
                    it = gShapeCache.emplace(key, World::InHazardShape(h, {ground.x, ground.y, ground.z + kShapeProbeZ}))
                             .first;
                if (it->second)
                    return true;
                continue;
            }
            if (std::fabs(ground.x - h.centre.x) <= h.extent.x + kHazardMargin &&
                std::fabs(ground.y - h.centre.y) <= h.extent.y + kHazardMargin &&
                ground.z <= h.centre.z + h.extent.z + kHazardAbove && ground.z >= h.centre.z - h.extent.z - 1000.f)
                return true;
        }
    for (const World::Vec& b : gBlocked)
        if (Geo::Dist2D(ground, b) < kBlockedRadius)
            return true;
    return false;
}

// Ground height at (x, y) near refZ, on the 2 m probe lattice (cached). False: no ground fit to
// drive on (a pit, a wall face, the edge of the world).
bool Ground(float x, float y, float refZ, float& z)
{
    const int ix = static_cast<int>(std::lround(x / kHalf)), iy = static_cast<int>(std::lround(y / kHalf));
    const int band = static_cast<int>(std::floor(refZ / kProbeBand));
    const long long key = Key(ix, iy, band);
    if (auto it = gProbe.find(key); it != gProbe.end()) {
        z = it->second;
        return !std::isnan(z);
    }
    gTraces++;
    const float px = ix * kHalf, py = iy * kHalf;
    // From just over the highest step the Mako could climb from refZ (the probes are at most a cell
    // apart): anything higher is no road from here, and starting low passes under roofs, arches
    // and tunnel ceilings (Therum's gatehouse and tunnel) instead of landing on them.
    const float top = (band + 1) * kProbeBand + gProbeUp;
    World::TraceHit h = World::Trace({px, py, top}, {px, py, refZ - kProbeDown}, {}, false);
    // Started inside solid (the wall over a doorway lower than the probe's start: Noveria's garage
    // airlock): it reports a hit where it began. Probe again from just over a climbable step.
    if (h.blocked && h.loc.z > top - 5.f)
        h = World::Trace({px, py, refZ + kLowProbeUp}, {px, py, refZ - kProbeDown}, {}, false);
    // A closed door that opens by itself is no ground: probe on from inside it to the floor under it.
    for (int i = 0; i < 4 && PassDoor(h); i++)
        h = World::Trace({px, py, h.loc.z - 5.f}, {px, py, refZ - kProbeDown}, {}, false);
    // Climbing probes start high: under a roof (a garage, a tunnel: Feros' skyway, BIOA_WAR40
    // 2026-11-18) they land on top of it, and every step out reads as a cliff. Ground over the
    // normal probe start counts only if a probe from there starts inside it (a real slope): one
    // that starts in open air and finds a floor under it was under a roof.
    if (gClimb && (!h.blocked || h.loc.z > (band + 1) * kProbeBand + kProbeUp || h.normal.z < gGroundZ)) {
        const float lowTop = (band + 1) * kProbeBand + kProbeUp;
        World::TraceHit low = World::Trace({px, py, lowTop}, {px, py, refZ - kProbeDown}, {}, false);
        for (int i = 0; i < 4 && PassDoor(low); i++)
            low = World::Trace({px, py, low.loc.z - 5.f}, {px, py, refZ - kProbeDown}, {}, false);
        if (low.blocked && low.loc.z < lowTop - 5.f && low.normal.z >= gGroundZ)
            h = low;
    }
    float r = NAN;
    if (h.blocked && h.normal.z >= gGroundZ)
        r = h.loc.z;
    gProbe.emplace(key, r);
    z = r;
    return !std::isnan(r);
}

// Extra cost per unit of distance for ground near a drop-off: a ledge, a pit, a cliff edge. The Mako
// swings metres wide on bends and slides on slopes; a route along an edge goes over it. Looks 4 m
// and 8 m out in the four axis directions (probes mostly cached already: they are cell centres).
float EdgeCost(const World::Vec& g)
{
    static const int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    float worst = 0;
    for (int ring = 1; ring <= 2; ring++)
        for (auto& d : kDirs) {
            const float r = kCell * ring;
            float z;
            const bool have = Ground(g.x + d[0] * r, g.y + d[1] * r, g.z, z);
            if (!have || g.z - z > kEdgeDrop * r)
                worst = std::max(worst, ring == 1 ? kEdgeCostNear : kEdgeCostFar);
        }
    return worst;
}

// The hull can go straight from ground point a to ground point b: the ground between has no step
// steeper than kMaxGrade, and a hull-sized box swept over it hits no wall.
bool Drivable(const World::Vec& a, const World::Vec& b)
{
    const float d = Geo::Dist2D(a, b);
    const int steps = std::max(1, static_cast<int>(std::ceil(d / kHalf)));
    float prevZ = a.z;
    for (int s = 1; s <= steps; s++) {
        const float t = float(s) / steps;
        const World::Vec p{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, 0};
        float z;
        if (s == steps) {
            z = b.z;
        } else if (!Ground(p.x, p.y, prevZ, z)) {
            gLastWhy = kNoGround;
            gWhyNoGround++;
            return false;
        }
        if (std::fabs(z - prevZ) > gMaxGrade * (d / steps)) {
            gLastWhy = kSteep;
            gWhySteep++;
            return false;
        }
        if (InHazard({p.x, p.y, z})) {
            gLastWhy = kLava;
            gWhyHazard++;
            return false;
        }
        prevZ = z;
    }
    gTraces++;
    // Climbing: a hull-wide box would start inside the slope beside it; a slim one still finds rock
    // and structures (the ground probes judge the slope itself).
    World::TraceHit h = World::Trace({a.x, a.y, a.z + kSweepLift}, {b.x, b.y, b.z + kSweepLift},
                                     gClimb ? kClimbSweepExtent : kSweepExtent, false);
    if (h.blocked && h.normal.z < (gClimb ? kClimbGroundZ : kSweepWallZ) && !PassDoor(h)) {
        gLastWhy = kWall;
        gWhyWall++;
        return false;
    }
    return true;
}

int CellX(long long k) { return static_cast<int>((k >> 40 & 0xFFFFF) << 12) >> 12; }
int CellY(long long k) { return static_cast<int>((k >> 20 & 0xFFFFF) << 12) >> 12; }

void WriteMap(const std::vector<World::Vec>& route)
{
    if (gMarks.empty())
        return;
    int minX = INT_MAX, maxX = INT_MIN, minY = INT_MAX, maxY = INT_MIN;
    for (auto& [k, v] : gMarks) {
        minX = std::min(minX, CellX(k)), maxX = std::max(maxX, CellX(k));
        minY = std::min(minY, CellY(k)), maxY = std::max(maxY, CellY(k));
    }
    minX -= 2, minY -= 2, maxX += 2, maxY += 2;
    constexpr int kPx = 3;
    // +X (yaw 0) up, +Y (yaw 90, clockwise) right: the map as seen from above.
    const int w = (maxY - minY + 1) * kPx, h = (maxX - minX + 1) * kPx;
    std::vector<uint8_t> img(size_t(w) * h * 3, 0);
    auto put = [&](int cx, int cy, uint8_t r, uint8_t g, uint8_t b) {
        if (cx < minX || cx > maxX || cy < minY || cy > maxY)
            return;
        const int row0 = (maxX - cx) * kPx, col0 = (cy - minY) * kPx;
        for (int dr = 0; dr < kPx; dr++)
            for (int dc = 0; dc < kPx; dc++) {
                uint8_t* px = &img[(size_t(row0 + dr) * w + col0 + dc) * 3];
                px[0] = r, px[1] = g, px[2] = b;
            }
    };
    static const uint8_t kColours[6][3] = {{0, 0, 0},     {40, 140, 40}, {220, 200, 0},
                                           {200, 30, 30}, {255, 110, 0}, {40, 60, 200}};
    for (auto& [k, v] : gMarks)
        put(CellX(k), CellY(k), kColours[v][0], kColours[v][1], kColours[v][2]);
    auto cell = [](float f) { return static_cast<int>(std::floor(f / kCell)); };
    for (const World::Vec& p : route)
        put(cell(p.x), cell(p.y), 255, 255, 255);
    // The line toward the goal (dim where unexplored), then the start.
    const float sx = gStartPos.x, sy = gStartPos.y, dx = gGoal.x - sx, dy = gGoal.y - sy;
    for (float t = 0.01f; t <= 1.f; t += 0.002f) {
        const int cx = cell(sx + dx * t), cy = cell(sy + dy * t);
        if (!gMarks.count(Key(cx, cy, 0)))
            put(cx, cy, 0, 90, 90);
    }
    put(cell(gGoal.x), cell(gGoal.y), 0, 255, 255);
    put(cell(sx), cell(sy), 255, 0, 255);

    wchar_t path[MAX_PATH];
    HMODULE mod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&WriteMap), &mod);
    DWORD n = GetModuleFileNameW(mod, path, MAX_PATH);
    while (n > 0 && path[n - 1] != L'\\')
        n--;
    path[n] = 0;
    static int sMapNo = 0;
    const int no = sMapNo++ % 10;
    wchar_t name[32];
    swprintf_s(name, L"drivegrid-%d.ppm", no);
    wcscat_s(path, name);
    if (FILE* f = _wfopen(path, L"wb")) {
        std::fprintf(f, "P6\n%d %d\n255\n", w, h);
        std::fwrite(img.data(), 1, img.size(), f);
        std::fclose(f);
    }
    LOG_INFO("DriveGrid: map drivegrid-%d.ppm %dx%d cells (4 m; up = +X, right = +Y), cell x %d..%d, y %d..%d", no,
             maxY - minY + 1, maxX - minX + 1, minX, maxX, minY, maxY);
}

size_t BuildPath()
{
    std::vector<World::Vec> raw;
    std::vector<bool> edge; // near a drop-off
    for (int i = gBest; i >= 0; i = gNodes[i].parent) {
        raw.push_back(gNodes[i].p);
        edge.push_back(gNodes[i].edge);
    }
    std::reverse(raw.begin(), raw.end());
    std::reverse(edge.begin(), edge.end());
    gDropEnds.clear();

    gPath.clear();
    if (raw.size() > 1) {
        std::vector<World::Vec> out{raw[0]};
        const int budgetEnd = gTraces + kSmoothTraces;
        // Do all raw points between i and j lie within the slack of the straight leg i..j?
        auto inCorridor = [&](size_t i, size_t j) {
            const float lx = raw[j].x - raw[i].x, ly = raw[j].y - raw[i].y, len2 = lx * lx + ly * ly;
            if (len2 < 1.f)
                return true;
            for (size_t k = i + 1; k < j; k++) {
                const float t = std::clamp(((raw[k].x - raw[i].x) * lx + (raw[k].y - raw[i].y) * ly) / len2, 0.f, 1.f);
                const float dx = raw[i].x + lx * t - raw[k].x, dy = raw[i].y + ly * t - raw[k].y;
                if (dx * dx + dy * dy > kSmoothSlack * kSmoothSlack)
                    return false;
            }
            return true;
        };
        size_t i = 0;
        while (i + 1 < raw.size()) {
            size_t next = i + 1;
            for (size_t j = std::min(raw.size() - 1, i + kSmoothSpan); j > i + 1 && gTraces < budgetEnd; j--) {
                if (inCorridor(i, j) && Drivable(raw[i], raw[j])) {
                    next = j;
                    break;
                }
            }
            out.push_back(raw[next]);
            for (size_t k = i; k <= next; k++)
                if (edge[k]) {
                    gDropEnds.push_back(raw[next]);
                    break;
                }
            i = next;
        }
        gPath.assign(out.begin() + 1, out.end()); // the first point is where the Mako stands
    }
    return raw.size();
}

void Finish(bool reached)
{
    const size_t cells = BuildPath();
    if (reached)
        gStatus = Status::Found;
    else
        gStatus = gPath.empty() ? Status::Failed : Status::Partial;
    const World::Vec& end = gNodes[gBest].p;
    gEndDist = Heuristic(end);
    LOG_INFO("DriveGrid: %s after %d expansions (%d traces), %zu cells, %zu legs, ending %.0f m from the goal at "
             "(%.0f, %.0f, %.0f); rejected steps: no ground %d, steep %d, wall %d, lava %d",
             reached ? "found" : (gPath.empty() ? "failed" : "partial"), gExpansions, gTraces, cells,
             gPath.size(), Heuristic(end) / 100.f, end.x, end.y, end.z, gWhyNoGround, gWhySteep, gWhyWall, gWhyHazard);
    WriteMap(gPath);
    gReachedCells.clear();
    for (const auto& [k, m] : gMarks)
        if (m == kReached)
            gReachedCells.insert(k);
    gReachedCells.insert(Key(static_cast<int>(std::floor(gStartPos.x / kCell)),
                             static_cast<int>(std::floor(gStartPos.y / kCell)), 0));
    gMarks.clear();
    gOpen = {};
    gIndex.clear();
    gProbe.clear();
    if (!gExhausted)
        gNodes.clear();
}

} // namespace

void Begin(const World::Vec& from, const World::Vec& goal, float reach, std::vector<World::Hazard> hazards,
           std::vector<World::Vec> blocked, bool climb, float goalHalfHeight)
{
    Cancel();
    gClimb = climb;
    gProbeUp = climb ? kClimbProbeUp : kProbeUp;
    gGroundZ = climb ? kClimbGroundZ : kGroundZ;
    gMaxGrade = climb ? kClimbMaxGrade : kMaxGrade;
    gGoal = goal;
    gReach = reach;
    gGoalHalfHeight = goalHalfHeight;
    gBlocked.clear();
    for (World::Vec& b : blocked) // never wall in the start
        if (Geo::Dist2D(b, from) > kBlockedRadius + 300.f)
            gBlocked.push_back(b);
    gHazards = std::move(hazards);
    gEscape = false;
    gExhausted = false;
    gShapeCache.clear();
    gAutoDoors.clear();
    gExpansions = gTraces = 0;
    gWhyNoGround = gWhySteep = gWhyWall = gWhyHazard = 0;
    gMarks.clear();
    gStartPos = from;

    // The ground under the hull, snapped to the lattice the search walks.
    World::TraceHit floor = World::Trace(from, {from.x, from.y, from.z - 1000.f}, {}, false);
    const float groundZ = floor.blocked ? floor.loc.z : from.z - 100.f;
    gHullHeight = std::clamp(from.z - groundZ, 0.f, 300.f);
    gEscape = InHazard({from.x, from.y, groundZ});
    if (gEscape)
        LOG_INFO("DriveGrid: starting in lava: the way out is open, lava only costs more");
    Node start;
    start.p = {from.x, from.y, groundZ};
    gNodes.push_back(start);
    const int cx = static_cast<int>(std::floor(from.x / kCell)), cy = static_cast<int>(std::floor(from.y / kCell));
    gIndex[Key(cx, cy, Bucket(groundZ))] = 0;
    gBest = 0;
    gBestH = Heuristic(start.p);
    gOpen.push({kWeight * gBestH, 0});
    gStatus = Status::Running;
    LOG_INFO("DriveGrid: begin%s at (%.0f, %.0f), ground %.0f below the hull, %.0f m to the goal, %zu hazard box(es)",
             climb ? " (climb: steep slopes allowed)" : "", from.x, from.y, from.z - groundZ, gBestH / 100.f,
             gHazards.size());
}

Status Step(int traceBudget)
{
    if (gStatus != Status::Running)
        return gStatus;
    static const int kDirs[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
    const int budgetEnd = gTraces + traceBudget;
    while (gTraces < budgetEnd) {
        if (gOpen.empty() || gExpansions >= kMaxExpansions) {
            gExhausted = gOpen.empty();
            Finish(false);
            return gStatus;
        }
        const int i = gOpen.top().second;
        gOpen.pop();
        if (gNodes[i].closed)
            continue;
        gNodes[i].closed = true;
        gExpansions++;
        const World::Vec p = gNodes[i].p;
        const float h = Heuristic(p);
        if (h < gBestH) {
            gBestH = h;
            gBest = i;
        }
        if (h <= gReach && HeightMiss(p) == 0.f) {
            gBest = i;
            Finish(true);
            return gStatus;
        }
        const int cx = static_cast<int>(std::floor(p.x / kCell)), cy = static_cast<int>(std::floor(p.y / kCell));
        for (auto& d : kDirs) {
            const int nx = cx + d[0], ny = cy + d[1];
            const float wx = (nx + 0.5f) * kCell, wy = (ny + 0.5f) * kCell;
            float fz;
            if (!Ground(wx, wy, p.z, fz)) {
                MarkCell(wx, wy, kNoGround);
                continue;
            }
            const long long key = Key(nx, ny, Bucket(fz));
            auto it = gIndex.find(key);
            if (it != gIndex.end() && gNodes[it->second].closed)
                continue;
            const World::Vec np{wx, wy, fz};
            const float step = Geo::Dist2D(p, np);
            const float grade = std::fabs(fz - p.z) / std::max(step, 1.f);
            const float climb = gClimb && grade > kMaxGrade ? kClimbCost * (grade - kMaxGrade) : 0.f;
            const float edge = EdgeCost(np);
            const float g =
                gNodes[i].g + step * (1.f + HazardShy(np) + edge + climb) + 2.f * std::fabs(fz - p.z);
            if (it != gIndex.end() && g >= gNodes[it->second].g)
                continue;
            if (!Drivable(p, np)) {
                MarkCell(wx, wy, gLastWhy);
                continue;
            }
            MarkCell(wx, wy, kReached);
            int idx;
            if (it == gIndex.end()) {
                idx = static_cast<int>(gNodes.size());
                Node n;
                n.p = np;
                n.g = g;
                n.parent = i;
                n.edge = edge > 0;
                gNodes.push_back(n);
                gIndex.emplace(key, idx);
            } else {
                idx = it->second;
                gNodes[idx].g = g;
                gNodes[idx].parent = i;
            }
            gOpen.push({g + kWeight * Heuristic(np), idx});
        }
    }
    return gStatus;
}

const std::vector<World::Vec>& Path() { return gPath; }

bool AlongDrop(const World::Vec& legEnd)
{
    for (const World::Vec& q : gDropEnds)
        if (Geo::Dist2D(legEnd, q) < 1.f)
            return true;
    return false;
}

const std::vector<World::Vec>& DoorSpots() { return gDoorSpots; }

float MaxGrade() { return kMaxGrade; }

int Expansions() { return gExpansions; }

float EndDistance() { return gEndDist; }

bool Exhausted() { return gStatus == Status::Partial || gStatus == Status::Failed ? gExhausted : false; }

bool RampGate(const World::Vec& goal, const std::vector<void*>& used, World::StreamGate& out)
{
    if (!Exhausted())
        return false;
    const auto gates = World::StreamGates();
    const float initialHeight = std::fabs(goal.z - gStartPos.z);
    float best = INFINITY;
    int bestNode = -1;
    for (const World::StreamGate& gate : gates) {
        if (gate.missing.empty() || std::find(used.begin(), used.end(), gate.actor) != used.end())
            continue;
        for (size_t i = 1; i < gNodes.size(); ++i) {
            const Node& node = gNodes[i];
            World::Vec p = node.p;
            p.z += gHullHeight;
            const float height = std::fabs(goal.z - p.z);
            if (!node.closed || height + kHalf >= initialHeight || !World::InGate(gate, p, -kHalf / 2.f))
                continue;
            const float score = Geo::Dist2D(p, goal) + height * 3.f + node.g * 0.25f;
            if (score >= best || !World::GateAppliesAt(gate, gates, gStartPos, p))
                continue;
            best = score;
            bestNode = static_cast<int>(i);
            out = gate;
            out.centre = p;
            out.extent = {kHalf, kHalf, kHalf};
        }
    }
    if (bestNode < 0)
        return false;
    gBest = bestNode;
    BuildPath();
    gNodes.clear();
    gStatus = Status::Found;
    gEndDist = 0;
    return true;
}

bool Touches(const World::Vec& centre, const World::Vec& extent, float margin)
{
    const int x0 = static_cast<int>(std::floor((centre.x - extent.x - margin) / kCell));
    const int x1 = static_cast<int>(std::floor((centre.x + extent.x + margin) / kCell));
    const int y0 = static_cast<int>(std::floor((centre.y - extent.y - margin) / kCell));
    const int y1 = static_cast<int>(std::floor((centre.y + extent.y + margin) / kCell));
    if ((x1 - x0) * static_cast<long long>(y1 - y0) > 40000)
        return false; // not a gate
    for (int x = x0; x <= x1; x++)
        for (int y = y0; y <= y1; y++)
            if (gReachedCells.count(Key(x, y, 0)))
                return true;
    return false;
}

void Cancel()
{
    gStatus = Status::Idle;
    gOpen = {};
    gIndex.clear();
    gProbe.clear();
    gNodes.clear();
}

} // namespace DriveGrid
