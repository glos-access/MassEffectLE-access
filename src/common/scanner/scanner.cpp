#include "scanner.h"

#include "scanner/autodrive.h"
#include "autowalk.h"
#include "geometry.h"
#include "game/game_ui.h"
#include "game/world.h"
#include "input_arbiter.h"
#include "log.h"
#include "mod_keys.h"
#include "navigator/navigator.h"
#include "speech.h"
#include "vocab.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace Scanner {

namespace {

using World::Kind;

enum Category { CatAll, CatInteractive, CatPeople, CatSquad, CatEnemies, CatDoors, CatLoot, CatMapNotes, CatVehicles, CatObstacles, CatCount };

bool InCategory(Category c, Kind k)
{
    switch (c) {
    case CatAll: return true;
    case CatInteractive: return k == Kind::Interactive;
    case CatPeople: return k == Kind::Person;
    case CatSquad: return k == Kind::Squad;
    case CatEnemies: return k == Kind::Enemy;
    case CatDoors: return k == Kind::Door;
    case CatLoot: return k == Kind::Container || k == Kind::Body;
    case CatMapNotes: return k == Kind::MapNote;
    case CatVehicles: return k == Kind::Vehicle;
    case CatObstacles: return k == Kind::Obstacle;
    default: return false;
    }
}

struct Item {
    void* actor = nullptr;
    int index = -1;
    Kind kind = Kind::Person;
    bool transition = false;
    bool otherAreaMap = false;
    std::string label; // name, numbered when several share it
    std::string state;
    std::string tip; // the reticle's line for it: action or scripted label (elevator destination)
    std::string objective; // active journal task this marker points to
    World::Vec pos;
};

constexpr ULONGLONG kCensusMaxAgeMs = 1000;
constexpr ULONGLONG kHoldMs = 300; // Home held this long: auto-walk (shorter is a tap: face)
constexpr float kDirectionMinUnits = 200.f; // closer than 2 m: no direction word
constexpr float kElevationMinUnits = 250.f; // height difference worth saying

std::atomic<bool> gActive{false};
std::vector<World::Entity> gCensus;
ULONGLONG gCensusAt = 0;

Category gCat = CatAll;
std::vector<Item> gList;
size_t gCursor = 0;

bool gHomeHeld = false;
bool gHomeFired = false;
ULONGLONG gHomeDownAt = 0;

ULONGLONG gFocusCheckAt = 0;
bool gFocusOk = true;
std::string gFocusClass;

void Census()
{
    ULONGLONG now = GetTickCount64();
    if (now - gCensusAt < kCensusMaxAgeMs && !gCensus.empty())
        return;
    gCensus = World::Census();
    gCensusAt = now;
}

// "LockedOpen" / "locked_open" -> "locked open".
std::string SplitWords(const std::string& s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '_' || c == ' ') {
            if (!out.empty() && out.back() != ' ')
                out += ' ';
            continue;
        }
        bool upper = isupper(static_cast<unsigned char>(c));
        bool afterLower = i > 0 && (islower(static_cast<unsigned char>(s[i - 1])) || isdigit(static_cast<unsigned char>(s[i - 1])));
        if (upper && afterLower && !out.empty() && out.back() != ' ')
            out += ' ';
        out += static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

std::string StateWord(const World::Entity& e)
{
    if (e.kind == Kind::Body)
        return Vocab::ScanDead;
    std::string word;
    for (const auto& pair : Vocab::ScanStateWords)
        if (_stricmp(pair[0], e.state.c_str()) == 0)
            word = pair[1];
    if (word.empty())
        word = SplitWords(e.state);
    return word;
}

// The category's items: labels numbered per scan where names repeat ("Door 1", "Door 2", in
// actor order so the numbers do not shuffle as the player moves), nearest first.
std::vector<Item> Collect(Category c, const World::Vec& from)
{
    // A map marker on someone or something the census lists too ("Avina" over the Avina kiosk,
    // "Rex" over Wrex) is the same place twice: outside the marker category only the actor is
    // listed, carrying the marker's objective. The marker alone stays when the actor is not loaded.
    constexpr float kMarkerReach = 3000.f; // markers sit up to a few metres off their actor
    auto markedActor = [](const World::Entity& note) -> const World::Entity* {
        const World::Entity* best = nullptr;
        float bestD = kMarkerReach;
        for (const World::Entity& e : gCensus) {
            if (e.kind == Kind::MapNote || e.name.empty() || _stricmp(e.name.c_str(), note.name.c_str()) != 0)
                continue;
            const float d = Geo::Dist3D(e.pos, note.pos);
            if (d < bestD) {
                bestD = d;
                best = &e;
            }
        }
        return best;
    };
    std::map<const World::Entity*, std::string> objectiveOf;
    std::set<const World::Entity*> onActor;
    if (c != CatMapNotes)
        for (const World::Entity& e : gCensus)
            if (e.kind == Kind::MapNote)
                if (const World::Entity* actor = markedActor(e)) {
                    onActor.insert(&e);
                    if (!e.objective.empty())
                        objectiveOf[actor] = e.objective;
                }
    std::vector<const World::Entity*> picked;
    for (const World::Entity& e : gCensus)
        if (InCategory(c, e.kind) && !onActor.count(&e))
            picked.push_back(&e);
    std::sort(picked.begin(), picked.end(), [](auto* a, auto* b) { return a->index < b->index; });

    std::map<std::string, int> total, seen;
    auto baseName = [](const World::Entity& e) {
        return e.name.empty() ? std::string(Vocab::ScanKindName[static_cast<int>(e.kind)]) : e.name;
    };
    for (auto* e : picked)
        total[baseName(*e)]++;

    std::vector<Item> items;
    for (auto* e : picked) {
        Item it;
        it.actor = e->actor;
        it.index = e->index;
        it.kind = e->kind;
        it.transition = e->transition;
        it.otherAreaMap = e->otherAreaMap;
        it.label = baseName(*e);
        if (total[it.label] > 1)
            it.label += " " + std::to_string(++seen[it.label]);
        it.state = StateWord(*e);
        it.tip = e->otherAreaMap ? Vocab::ScanOtherMap : e->tip;
        it.objective = e->objective;
        if (auto o = objectiveOf.find(e); it.objective.empty() && o != objectiveOf.end())
            it.objective = o->second;
        it.pos = e->pos;
        items.push_back(std::move(it));
    }
    std::stable_sort(items.begin(), items.end(), [&](const Item& a, const Item& b) {
        return Geo::Dist3D(from, a.pos) < Geo::Dist3D(from, b.pos);
    });
    // The current objective's marker leads its category, wherever it is, then the player's
    // destination pin (the one marker without an actor).
    if (c == CatMapNotes) {
        std::stable_partition(items.begin(), items.end(), [](const Item& it) { return !it.actor; });
        std::stable_partition(items.begin(), items.end(), [](const Item& it) { return !it.objective.empty(); });
    }
    return items;
}

// Rebuild the current list. While the player sits on an entry, the order stays put: surviving
// entries keep their places, newcomers go to the end, and a vanished selection resumes at the
// entry that followed it.
void Refresh(bool keepOrder)
{
    World::PlayerView pv;
    if (!World::Player(pv))
        return;
    Census();
    std::vector<Item> fresh = Collect(gCat, pv.pos);
    if (!keepOrder || gList.empty()) {
        gList = std::move(fresh);
        gCursor = 0;
        return;
    }
    auto same = [](const Item& a, const Item& b) { return a.actor == b.actor && a.index == b.index; };
    std::vector<Item> merged;
    size_t cursor = SIZE_MAX;
    for (size_t i = 0; i < gList.size(); i++) {
        auto it = std::find_if(fresh.begin(), fresh.end(), [&](const Item& f) { return same(f, gList[i]); });
        if (it == fresh.end())
            continue;
        if (i >= gCursor && cursor == SIZE_MAX)
            cursor = merged.size();
        merged.push_back(*it);
    }
    for (const Item& f : fresh)
        if (std::none_of(merged.begin(), merged.end(), [&](const Item& m) { return same(m, f); }))
            merged.push_back(f);
    gList = std::move(merged);
    gCursor = cursor == SIZE_MAX ? (gList.empty() ? 0 : gList.size() - 1) : cursor;
}

std::string Describe(const Item& it, const World::PlayerView& pv, bool position)
{
    std::string s = it.label;
    if (!it.objective.empty())
        s += ", " + Vocab::ObjectiveNote(it.objective);
    if (!it.tip.empty())
        s += ", " + it.tip;
    if (!it.state.empty())
        s += ", " + it.state;
    World::Vec pos = it.pos;
    if (it.actor && !World::Locate(it.actor, it.index, pos)) // no actor: a point (the destination pin)
        return s + ", " + Vocab::ScanGone;
    s += ", " + Vocab::Meters(Geo::Meters(Geo::Dist3D(pv.pos, pos)));
    if (Geo::Dist2D(pv.pos, pos) >= kDirectionMinUnits)
        s += std::string(", ") + Vocab::ScanDirection[Geo::Sector(Geo::YawDelta(pv.cameraYaw, Geo::YawTo(pv.pos, pos)))];
    float dz = pos.z - pv.pos.z;
    if (std::fabs(dz) >= kElevationMinUnits)
        s += ", " + (dz > 0 ? Vocab::Above(Geo::Meters(dz)) : Vocab::Below(Geo::Meters(-dz)));
    if (position)
        s += ", " + Vocab::Position(static_cast<int>(gCursor) + 1, static_cast<int>(gList.size()));
    return s;
}

void AnnounceCurrent(bool position = true)
{
    World::PlayerView pv;
    if (!World::Player(pv))
        return;
    if (gList.empty()) {
        Speech::Speak(Vocab::ScanNothing, true);
        return;
    }
    Speech::Speak(Describe(gList[gCursor], pv, position), true);
}

void StepItem(int dir)
{
    Refresh(true);
    if (gList.empty()) {
        Speech::Speak(Vocab::ScanNothing, true);
        return;
    }
    if (dir > 0 && gCursor + 1 < gList.size())
        gCursor++;
    else if (dir < 0 && gCursor > 0)
        gCursor--;
    AnnounceCurrent();
}

void StepCategory(int dir)
{
    World::PlayerView pv;
    if (!World::Player(pv))
        return;
    Census();
    for (int n = 1; n <= CatCount; n++) {
        auto c = static_cast<Category>(((gCat + dir * n) % CatCount + CatCount) % CatCount);
        std::vector<Item> items = Collect(c, pv.pos);
        if (items.empty())
            continue;
        gCat = c;
        gList = std::move(items);
        gCursor = 0;
        Speech::Speak(Vocab::CategoryCount(Vocab::ScanCategory[c], gList.size()) + ". " + Describe(gList[0], pv, false),
                      true);
        return;
    }
    gList.clear();
    Speech::Speak(Vocab::ScanNothing, true);
}

// Jump to the current objective's marker: the map-marker category, cursor on it, so Home faces
// it (tap) or walks there (hold) like any scanned object.
void JumpToObjective()
{
    World::PlayerView pv;
    if (!World::Player(pv))
        return;
    Census();
    std::vector<Item> items = Collect(CatMapNotes, pv.pos);
    if (items.empty() || items[0].objective.empty()) {
        LOG_INFO("Scanner: no objective marker among %zu map notes", items.size());
        Speech::Speak(Vocab::ScanNoObjective, true);
        return;
    }
    gCat = CatMapNotes;
    gList = std::move(items);
    gCursor = 0;
    LOG_INFO("Scanner: objective %s -> %s", gList[0].objective.c_str(), gList[0].label.c_str());
    AnnounceCurrent(false);
}

const Item* Selected()
{
    if (gList.empty()) {
        Refresh(false);
        if (gList.empty())
            return nullptr;
    }
    return &gList[gCursor];
}

void FaceSelected()
{
    const Item* it = Selected();
    World::PlayerView pv;
    if (!it || !World::Player(pv)) {
        Speech::Speak(Vocab::ScanNoSelection, true);
        return;
    }
    World::Vec pos = it->pos;
    bool turned = false;
    if (!it->actor || World::Locate(it->actor, it->index, pos)) {
        turned = World::FaceCamera(pos, 0.25f);
        if (!turned) {
            World::SetViewYaw(Geo::YawTo(pv.pos, pos));
            turned = true;
        }
    }
    LOG_INFO("Scanner: face %s, camera yaw %d -> target yaw %d (%s)", it->label.c_str(), pv.cameraYaw,
             Geo::YawTo(pv.pos, pos), turned ? "turning" : "not turned");
    // Describe against the facing the turn ends on.
    if (turned)
        pv.cameraYaw = Geo::YawTo(pv.pos, pos);
    Speech::Speak(Describe(*it, pv, false), true);
}

void ToggleWalk()
{
    if (AutoWalk::Walking()) {
        AutoWalk::Stop(Vocab::WalkCancelled);
        return;
    }
    if (AutoDrive::Driving()) {
        AutoDrive::Stop(Vocab::DriveCancelled);
        return;
    }
    const Item* it = Selected();
    if (!it) {
        Speech::Speak(Vocab::ScanNoSelection, true);
        return;
    }
    if (World::InVehicle()) {
        AutoDrive::Target t;
        t.matchFloor = it->transition || it->otherAreaMap;
        t.actor = it->actor;
        t.index = it->index;
        t.pos = it->pos;
        t.name = it->label;
        AutoDrive::Start(t);
        return;
    }
    AutoWalk::Target t;
    t.vehicle = it->kind == Kind::Vehicle;
    t.transition = it->transition;
    t.actor = it->actor;
    t.index = it->index;
    t.pos = it->pos;
    t.name = it->label;
    AutoWalk::Start(t);
}

// The scanner keys belong to the game world, never to a menu: only while the player controls a
// pawn, no navigator screen is attached, and no full-screen panel holds input focus.
bool FocusAllowsScanner()
{
    ULONGLONG now = GetTickCount64();
    if (now - gFocusCheckAt < 100)
        return gFocusOk;
    gFocusCheckAt = now;
    GameUI::PanelInfo focus = GameUI::FocusPanel();
    if (focus.handlerClass != gFocusClass) {
        gFocusClass = focus.handlerClass;
        LOG_INFO("Scanner: focus panel now '%s'", gFocusClass.c_str());
    }
    gFocusOk = !focus.panel || gFocusClass.find("HUD") != std::string::npos ||
               gFocusClass.find("Reticule") != std::string::npos;
    return gFocusOk;
}

// The selection reticle: say the object it lands on and the HUD's line under it ("Open",
// "Decryption: Skill Too Low"), once it has rested there a moment and is within use range: the
// moment the use key would act on it. Walking into range of a selected object announces it then.
// Combat target locks are left out (the reticle then tracks enemies continuously).
constexpr ULONGLONG kSelectionPollMs = 100;
constexpr ULONGLONG kSelectionSettleMs = 250;
ULONGLONG gSelPolledAt = 0;
ULONGLONG gSelSince = 0;
void* gSelActor = nullptr;
std::string gSelLine;
void* gSaidActor = nullptr;
std::string gSaidLine;

void WatchSelection()
{
    ULONGLONG now = GetTickCount64();
    if (now - gSelPolledAt < kSelectionPollMs)
        return;
    gSelPolledAt = now;
    World::Selection s;
    void* actor = nullptr;
    std::string line;
    if (World::CurrentSelection(s) && !s.combat && s.inUseRange) {
        actor = s.actor;
        line = s.name;
        if (!s.tip.empty())
            line += (line.empty() ? "" : ", ") + s.tip;
    }
    if (actor != gSelActor || line != gSelLine) {
        gSelActor = actor;
        gSelLine = line;
        gSelSince = now;
        return;
    }
    if (now - gSelSince < kSelectionSettleMs || (actor == gSaidActor && line == gSaidLine))
        return;
    gSaidActor = actor;
    gSaidLine = line;
    if (!line.empty()) {
        LOG_INFO("Scanner: reticle on %s", line.c_str());
        Speech::Speak(line, false);
    }
}

// ---- what a use changed ----
// Using something (a gate panel) often changes something else, sometimes far off (the gate). A
// sighted player sees the gate move; here each door or object whose state changes within a while
// after the game's use action (World::TakeUseAction) is said ("Door 3, open").
constexpr ULONGLONG kUseWatchMs = 20000;
constexpr ULONGLONG kUseWatchStepMs = 500;
ULONGLONG gUseWatchUntil = 0;
ULONGLONG gUseWatchAt = 0;
std::map<int, std::string> gUseStates; // GObjects slot -> placeable state

void SnapshotStates(const std::vector<World::Entity>& census)
{
    gUseStates.clear();
    for (const World::Entity& e : census)
        if (!e.state.empty())
            gUseStates[e.index] = e.state;
}

void WatchUse()
{
    const ULONGLONG now = GetTickCount64();
    if (World::TakeUseAction()) {
        if (now >= gUseWatchUntil) // a fresh watch: remember how things stood before the use took effect
            SnapshotStates(World::Census());
        gUseWatchUntil = now + kUseWatchMs;
        gUseWatchAt = now;
        return;
    }
    if (now >= gUseWatchUntil || now - gUseWatchAt < kUseWatchStepMs)
        return;
    gUseWatchAt = now;
    World::PlayerView pv;
    if (!World::Player(pv))
        return;
    std::vector<World::Entity> census = World::Census();
    std::vector<int> changed;
    for (const World::Entity& e : census) {
        if (e.state.empty())
            continue;
        auto it = gUseStates.find(e.index);
        if (it != gUseStates.end() && it->second != e.state)
            changed.push_back(e.index);
    }
    SnapshotStates(census);
    if (changed.empty())
        return;
    // Labels as the scanner numbers them ("Door 3").
    gCensus = std::move(census);
    gCensusAt = now;
    for (const Item& it : Collect(CatAll, pv.pos))
        if (std::find(changed.begin(), changed.end(), it.index) != changed.end()) {
            const std::string line = Vocab::UseChanged(it.label, it.state,
                                                       Geo::Meters(Geo::Dist3D(pv.pos, it.pos)));
            LOG_INFO("Scanner: after a use, %s", line.c_str());
            Speech::Speak(line, false);
        }
}

} // namespace

void Init()
{
    using namespace InputArbiter;
    auto active = []() { return gActive.load(); };
    auto onPress = [](void (*fn)()) {
        return [fn](const KeyEvent& e) {
            if (e.down && !e.repeat)
                fn();
        };
    };
    RegisterClaim({VK_NEXT, ModNone, active, onPress([] { StepItem(1); }), "scanner: next object", false, ModKeys::Chord(ModKeys::Action::NextObject)});
    RegisterClaim({VK_PRIOR, ModNone, active, onPress([] { StepItem(-1); }), "scanner: previous object", false, ModKeys::Chord(ModKeys::Action::PreviousObject)});
    RegisterClaim({VK_NEXT, ModAlt, active, onPress([] { StepCategory(1); }), "scanner: next category", false, ModKeys::Chord(ModKeys::Action::NextCategory)});
    RegisterClaim({VK_PRIOR, ModAlt, active, onPress([] { StepCategory(-1); }), "scanner: previous category", false, ModKeys::Chord(ModKeys::Action::PreviousCategory)});
    RegisterClaim({VK_END, ModNone, active, onPress([] {
                       Refresh(true);
                       AnnounceCurrent();
                   }),
                   "scanner: announce again", false, ModKeys::Chord(ModKeys::Action::AnnounceAgain)});
    RegisterClaim({VK_END, ModAlt, active, onPress(JumpToObjective), "scanner: current objective", false, ModKeys::Chord(ModKeys::Action::Objective)});
    RegisterClaim({VK_HOME, ModNone, active,
                   [](const KeyEvent& e) {
                       if (e.repeat)
                           return;
                       if (e.down) {
                           gHomeHeld = true;
                           gHomeFired = false;
                           gHomeDownAt = GetTickCount64();
                           return;
                       }
                       // Release: a tap unless the hold already fired.
                       if (gHomeHeld && !gHomeFired)
                           FaceSelected();
                       gHomeHeld = false;
                   },
                   "scanner: face object (tap) / auto-walk (hold)", false, ModKeys::Chord(ModKeys::Action::ObjectAction)});
    AutoWalk::Init();
    AutoDrive::Init();
    LOG_INFO("Scanner: initialized");
}

void Select(void* actor, int index)
{
    World::PlayerView pv;
    if (!World::Player(pv))
        return;
    gCensusAt = 0; // fresh
    Census();
    gCat = CatInteractive;
    gList = Collect(gCat, pv.pos);
    gCursor = 0;
    for (size_t i = 0; i < gList.size(); i++)
        if (gList[i].actor == actor && gList[i].index == index)
            gCursor = i;
}

void ShowEnemies()
{
    const bool already = gCat == CatEnemies;
    gCat = CatEnemies;
    Refresh(already);
}

bool Selected(void*& actor, int& index, std::string& label, bool& enemy)
{
    if (gCursor >= gList.size())
        return false;
    const Item& it = gList[gCursor];
    actor = it.actor;
    index = it.index;
    label = it.label;
    enemy = it.kind == Kind::Enemy;
    return true;
}

void OnTick()
{
    // A screen that keeps the world in view (the squad command mode) lets the scanner stay: there
    // the scanner picks the power target.
    bool active = World::PlayerHasControl() && (!Navigator::IsAttached() || Navigator::AttachedAllowsScanner()) &&
                  FocusAllowsScanner();
    if (active != gActive.load()) {
        gActive = active;
        LOG_INFO("Scanner: %s", active ? "active" : "inactive");
        if (!active)
            gHomeHeld = false;
    }
    AutoWalk::OnTick(active);
    AutoDrive::OnTick(active);
    if (active)
        WatchSelection();
    if (World::PlayerHasControl())
        WatchUse();
    // The crouch toggle (Left Ctrl by default, the key that also silences a screen reader).
    if (bool crouched; World::TakeCrouchChange(crouched))
        Speech::Speak(crouched ? Vocab::Crouched : Vocab::Standing, true);
    if (gHomeHeld && !gHomeFired && GetTickCount64() - gHomeDownAt >= kHoldMs) {
        gHomeFired = true;
        ToggleWalk();
    }
}

} // namespace Scanner
