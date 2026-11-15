#include "galaxy_map.h"

#include "../game/galaxy.h"
#include "../game/game_ui.h"
#include "../input_arbiter.h"
#include "../log.h"
#include "../mod_keys.h"
#include "../navigator/navigator.h"
#include "../speech.h"
#include "../vocab.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <vector>

namespace GalaxyMap {

namespace {

enum Category { CatAll, CatMarked, CatUnknown, CatCount };

constexpr int kScanStrRef = 136916;       // the Y button's "Scan"
constexpr float kRowBand = 0.08f;         // objects this close in height read as one screen row
constexpr ULONGLONG kHoldMs = 500;
constexpr int kHoverWaitTicks = 20;       // a crosshair move the camera did not pick up in time

std::atomic<bool> gActive{false};

Category gCat = CatAll;
std::string gCursorTag; // the object the cursor is on (tags are stable within a level)

// Level title: spoken once per level, when the zoom has settled.
int gSpokenLevel = 0;
std::string gSpokenTitle;

// Hover tracking: every change of the hovered object is spoken one tick later (the relay route
// lines appear with it), ours and the mouse's alike.
void* gHovered = nullptr;
int gHoverAge = 0;
bool gHoverSpoken = true;
std::string gPendingTag; // our crosshair move, waiting for the camera to pick it
int gPendingTicks = 0;
// A click on an undiscovered object scans it: the same object then shows its real name, which no
// hover change announces. Watched for a while after the click.
void* gScanActor = nullptr;
int gScanTicks = 0;
bool gPendingInterrupt = true;
std::string gPendingPrefix; // said before the object (the category name)

bool gHomeHeld = false;
bool gHomeFired = false;
ULONGLONG gHomeDownAt = 0;

bool Marked(const Galaxy::Object& o) { return o.ship || o.highlight || !o.plot.empty(); }

bool InCategory(Category c, const Galaxy::Object& o)
{
    switch (c) {
    case CatAll: return true;
    case CatMarked: return Marked(o);
    case CatUnknown: return o.undiscovered;
    default: return false;
    }
}

// Screen reading order: rows top to bottom (objects within a band share a row), then left to right.
std::vector<Galaxy::Object> Collect(Category c)
{
    std::vector<Galaxy::Object> all = Galaxy::Objects(), out;
    for (auto& o : all)
        if (InCategory(c, o))
            out.push_back(std::move(o));
    std::sort(out.begin(), out.end(), [](const Galaxy::Object& a, const Galaxy::Object& b) {
        int ra = static_cast<int>(std::floor(a.y / kRowBand)), rb = static_cast<int>(std::floor(b.y / kRowBand));
        if (ra != rb)
            return ra < rb;
        return a.x < b.x;
    });
    return out;
}

int Third(float v) { return std::clamp(static_cast<int>(v * 3.f), 0, 2); }

std::string Place(const Galaxy::Object& o) { return Vocab::GalaxyPlace(Third(o.y), Third(o.x)); }

// Name, the markers drawn on it, the action the game offers when it is not the plain select, the
// relay route the game draws to it (while hovered), and optionally where it sits.
std::string Describe(const Galaxy::Object& o, bool hovered, bool place)
{
    std::string s = o.name;
    if (!o.plot.empty())
        s += ", " + o.plot;
    if (o.ship)
        s += std::string(", ") + Vocab::GalaxyShip;
    if (o.highlight)
        s += std::string(", ") + Vocab::GalaxyQuestMarker;
    if (o.undiscovered) {
        std::string scan = GameUI::StringRef(kScanStrRef);
        if (!scan.empty())
            s += ", " + scan;
    }
    if (hovered) {
        int hops = Galaxy::RouteHops();
        if (hops > 0)
            s += ", " + Vocab::RelayJumps(hops);
    }
    if (place)
        s += ", " + Place(o);
    return s;
}

const Galaxy::Object* Find(const std::vector<Galaxy::Object>& list, void* actor)
{
    for (const auto& o : list)
        if (o.actor == actor)
            return &o;
    return nullptr;
}

const Galaxy::Object* FindTag(const std::vector<Galaxy::Object>& list, const std::string& tag)
{
    for (const auto& o : list)
        if (o.tag == tag)
            return &o;
    return nullptr;
}

bool Ready(Galaxy::State& s)
{
    return Galaxy::Read(s) && s.level >= Galaxy::GalaxyLevel && s.level <= Galaxy::SystemLevel && !s.zooming &&
           !s.inPlanetPanel;
}

// Put the crosshair on the object; the hover announcement follows when the camera picks it.
void Hover(const Galaxy::Object& o, const Galaxy::State& s, bool interrupt, const std::string& prefix)
{
    gCursorTag = o.tag;
    if (s.hovered == o.actor) {
        // Already under the crosshair: no hover change will come.
        Speech::Speak(prefix + Describe(o, true, false), interrupt);
        return;
    }
    gPendingTag = o.tag;
    gPendingTicks = 0;
    gPendingInterrupt = interrupt;
    gPendingPrefix = prefix;
    if (!Galaxy::MoveCrosshair(o.actor))
        LOG_WARN("GalaxyMap: crosshair move to %s failed", o.tag.c_str());
}

int CursorIndex(const std::vector<Galaxy::Object>& list, const Galaxy::State& s)
{
    for (size_t i = 0; i < list.size(); i++)
        if (list[i].tag == gCursorTag)
            return static_cast<int>(i);
    for (size_t i = 0; i < list.size(); i++)
        if (list[i].actor == s.hovered)
            return static_cast<int>(i);
    return -1;
}

void StepItem(int dir)
{
    Galaxy::State s;
    if (!Ready(s))
        return;
    std::vector<Galaxy::Object> list = Collect(gCat);
    if (list.empty()) {
        Speech::Speak(Vocab::GalaxyNothing, true);
        return;
    }
    int i = CursorIndex(list, s);
    if (i < 0)
        i = dir > 0 ? 0 : static_cast<int>(list.size()) - 1;
    else
        i = std::clamp(i + dir, 0, static_cast<int>(list.size()) - 1);
    Hover(list[i], s, true, "");
}

void StepCategory(int dir)
{
    Galaxy::State s;
    if (!Ready(s))
        return;
    for (int n = 1; n <= CatCount; n++) {
        auto c = static_cast<Category>(((gCat + dir * n) % CatCount + CatCount) % CatCount);
        std::vector<Galaxy::Object> list = Collect(c);
        if (list.empty())
            continue;
        gCat = c;
        Hover(list[0], s, true, Vocab::CategoryCount(Vocab::GalaxyCategory[c], list.size()) + ". ");
        return;
    }
    Speech::Speak(Vocab::GalaxyNothing, true);
}

void AnnounceAgain()
{
    Galaxy::State s;
    if (!Ready(s))
        return;
    std::vector<Galaxy::Object> list = Galaxy::Objects();
    const Galaxy::Object* o = Find(list, s.hovered);
    if (!o)
        o = FindTag(list, gCursorTag);
    if (!o) {
        Speech::Speak(Vocab::GalaxyNothingHovered, true);
        return;
    }
    Speech::Speak(Describe(*o, o->actor == s.hovered, true), true);
}

void JumpToQuestMarker()
{
    Galaxy::State s;
    if (!Ready(s))
        return;
    std::vector<Galaxy::Object> list = Collect(CatAll);
    for (const auto& o : list)
        if (o.highlight) {
            gCat = CatAll;
            Hover(o, s, true, "");
            return;
        }
    Speech::Speak(Vocab::GalaxyNoQuestMarker, true);
}

void SayPosition()
{
    Galaxy::State s;
    if (!Ready(s))
        return;
    std::vector<Galaxy::Object> list = Collect(gCat);
    int i = CursorIndex(list, s);
    if (i < 0) {
        Speech::Speak(Vocab::GalaxyNothingHovered, true);
        return;
    }
    Speech::Speak(list[i].name + ", " + Place(list[i]) + ", " +
                      Vocab::Position(i + 1, static_cast<int>(list.size())),
                  true);
}

void SelectHovered()
{
    Galaxy::State s;
    if (!Ready(s))
        return;
    if (!s.hovered) {
        Speech::Speak(Vocab::GalaxyNothingHovered, true);
        return;
    }
    LOG_INFO("GalaxyMap: select (movie click) at level %d", s.level);
    std::vector<Galaxy::Object> list = Galaxy::Objects();
    const Galaxy::Object* o = Find(list, s.hovered);
    if (o && o->undiscovered) {
        gScanActor = s.hovered;
        gScanTicks = 60;
    }
    Galaxy::Click(s.panel);
}

// The scanned object's reveal: once it is no longer undiscovered, say what it turned out to be.
void WatchScan(const Galaxy::State& s)
{
    if (!gScanActor)
        return;
    if (--gScanTicks <= 0 || s.hovered != gScanActor) {
        gScanActor = nullptr;
        return;
    }
    if (gScanTicks % 5)
        return;
    std::vector<Galaxy::Object> list = Galaxy::Objects();
    const Galaxy::Object* o = Find(list, gScanActor);
    if (!o || o->undiscovered)
        return;
    gScanActor = nullptr;
    LOG_INFO("GalaxyMap: scanned %s -> %s", o->tag.c_str(), o->name.c_str());
    Speech::Speak(Describe(*o, true, false), false);
}

// The map levels own the keys while the map's own panel has focus and no navigator screen (the
// planet panel, a message box) is attached.
bool ComputeActive(const Galaxy::State& s)
{
    if (!s.open || s.level < Galaxy::GalaxyLevel || s.level > Galaxy::SystemLevel || s.inPlanetPanel)
        return false;
    if (Navigator::IsAttached())
        return false;
    GameUI::PanelInfo focus = GameUI::FocusPanel();
    return focus.panel == s.panel;
}

void WatchLevel(const Galaxy::State& s)
{
    if (s.zooming || s.paused || s.inPlanetPanel || s.level < Galaxy::GalaxyLevel || s.level > Galaxy::SystemLevel)
        return;
    if (s.level == gSpokenLevel && s.title == gSpokenTitle)
        return;
    if (s.title.empty())
        return;
    gSpokenLevel = s.level;
    gSpokenTitle = s.title;
    gCat = CatAll;
    gCursorTag.clear();
    gPendingTag.clear();
    size_t n = Galaxy::Objects().size();
    LOG_INFO("GalaxyMap: level %d \"%s\", %zu objects", s.level, s.title.c_str(), n);
    Speech::Speak(s.title + ", " + Vocab::GalaxyObjects(n), true);
    gHoverSpoken = true; // the vanilla crosshair's starting hover is not news
    gHovered = s.hovered;
}

void WatchHover(const Galaxy::State& s)
{
    if (s.zooming || s.inPlanetPanel)
        return;
    if (s.hovered != gHovered) {
        gHovered = s.hovered;
        gHoverAge = 0;
        gHoverSpoken = s.hovered == nullptr;
        return;
    }
    if (!gPendingTag.empty() && ++gPendingTicks > kHoverWaitTicks) {
        // The camera picked something else (or nothing): say the target itself.
        std::vector<Galaxy::Object> list = Galaxy::Objects();
        const Galaxy::Object* o = FindTag(list, gPendingTag);
        LOG_WARN("GalaxyMap: crosshair on %s but the camera hovers %p", gPendingTag.c_str(), s.hovered);
        if (o)
            Speech::Speak(gPendingPrefix + Describe(*o, false, false), gPendingInterrupt);
        gPendingTag.clear();
        gHoverSpoken = true;
        return;
    }
    if (gHoverSpoken || ++gHoverAge < 1)
        return;
    gHoverSpoken = true;
    std::vector<Galaxy::Object> list = Galaxy::Objects();
    const Galaxy::Object* o = Find(list, s.hovered);
    if (!o)
        return;
    std::string prefix;
    bool interrupt = true;
    if (o->tag == gPendingTag) {
        prefix = gPendingPrefix;
        interrupt = gPendingInterrupt;
    }
    gPendingTag.clear();
    gCursorTag = o->tag;
    Speech::Speak(prefix + Describe(*o, true, false), interrupt);
}

} // namespace

void Init()
{
    using namespace InputArbiter;
    auto active = []() { return gActive.load(); };
    auto onPress = [](void (*fn)()) {
        return [fn](const KeyEvent& e) {
            if (e.down)
                fn();
        };
    };
    RegisterClaim({VK_NEXT, ModNone, active, onPress([] { StepItem(1); }), "galaxy map: next object", false, ModKeys::Chord(ModKeys::Action::NextObject)});
    RegisterClaim({VK_PRIOR, ModNone, active, onPress([] { StepItem(-1); }), "galaxy map: previous object", false, ModKeys::Chord(ModKeys::Action::PreviousObject)});
    RegisterClaim({VK_DOWN, ModNone, active, onPress([] { StepItem(1); }), "galaxy map: next object"});
    RegisterClaim({VK_UP, ModNone, active, onPress([] { StepItem(-1); }), "galaxy map: previous object"});
    RegisterClaim({VK_NEXT, ModAlt, active, onPress([] { StepCategory(1); }), "galaxy map: next category", false, ModKeys::Chord(ModKeys::Action::NextCategory)});
    RegisterClaim({VK_PRIOR, ModAlt, active, onPress([] { StepCategory(-1); }), "galaxy map: previous category", false, ModKeys::Chord(ModKeys::Action::PreviousCategory)});
    // Enter = a left click on the hovered object, not the movie's own Enter: that one always sends
    // Select, which the game refuses on an undiscovered object (error sound), while the click turns
    // into Scan whenever the game offers it. Keyboard-only vanilla has no way to scan at all.
    RegisterClaim({VK_RETURN, ModNone, active,
                   [](const KeyEvent& e) {
                       if (e.down && !e.repeat)
                           SelectHovered();
                   },
                   "galaxy map: select / scan (left click)"});
    RegisterClaim({VK_END, ModNone, active, onPress(AnnounceAgain), "galaxy map: announce again", false, ModKeys::Chord(ModKeys::Action::AnnounceAgain)});
    RegisterClaim({VK_END, ModAlt, active, onPress(JumpToQuestMarker), "galaxy map: quest marker", false, ModKeys::Chord(ModKeys::Action::Objective)});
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
                       if (gHomeHeld && !gHomeFired)
                           SayPosition();
                       gHomeHeld = false;
                   },
                   "galaxy map: position (tap) / select (hold)", false, ModKeys::Chord(ModKeys::Action::ObjectAction)});
    LOG_INFO("GalaxyMap: initialized");
}

void OnTick()
{
    Galaxy::State s;
    if (!Galaxy::Read(s)) {
        if (gActive.load()) {
            gActive = false;
            LOG_INFO("GalaxyMap: closed");
        }
        gSpokenLevel = 0;
        gSpokenTitle.clear();
        gHovered = nullptr;
        gPendingTag.clear();
        gHomeHeld = false;
        return;
    }
    bool active = ComputeActive(s);
    if (active != gActive.load()) {
        gActive = active;
        LOG_INFO("GalaxyMap: %s (level %d)", active ? "active" : "inactive", s.level);
        if (!active)
            gHomeHeld = false;
    }
    if (s.level == Galaxy::PlanetPanel || s.inPlanetPanel) {
        gSpokenLevel = Galaxy::PlanetPanel; // zooming back out re-announces the system
        gSpokenTitle.clear();
    }
    if (!active)
        return;
    WatchLevel(s);
    WatchHover(s);
    WatchScan(s);
    if (gHomeHeld && !gHomeFired && GetTickCount64() - gHomeDownAt >= kHoldMs) {
        gHomeFired = true;
        SelectHovered();
    }
}

} // namespace GalaxyMap
