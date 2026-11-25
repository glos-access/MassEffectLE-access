// The area map (BioSFHandler_PCAreaMap on GUI_SF_AreaMap.PCMap). docs/surfaces/area-map.md.
//
// The movie is a pannable picture: the map notes the native added (addMapNote), the squad, and at
// most one player-placed Destination pin, which the HUD radar's arrow then points at. A sighted
// player hovers a note to read its name and journal task, right-clicks to set the destination
// there (or on the pin to clear it), left-clicks an objective note to open the journal at it.
//
// Here the notes are one list, nearest first (the Destination pin on top), each with its legend
// word, its journal task and where it is from the player — the scanner's direction and meters,
// from the note's map position mapped back through the handler's level box. Enter sets the
// destination on the note (on the pin: clears it), Backspace on an objective note opens the
// journal: the movie's own setDestination / onButtonY with its cursor and selection pointed at
// the note first, so the vanilla sounds play and the native gets the same "x y" a click sends.

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "game/world.h"
#include "log.h"
#include "scanner/geometry.h"
#include "vocab.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace Navigator {
namespace Recipes {
namespace {

constexpr int kSrMap = 126262;              // the movie's title, "Map"
constexpr int kSrDestination = 164221;      // LOC_DESTINATION
constexpr int kSrSetDestination = 164230;   // LOC_SETDESTINATION
constexpr int kSrClearDestination = 164231; // LOC_CLEARDESTINATION
constexpr int kSrOpenJournal = 164723;      // LOC_OPENJOURNAL
constexpr int kSrReturnToNormandy = 163126; // the returnNormandy button's baked label

// EBioRadarType as the movie draws it (PC_Map.setNoteType).
constexpr int kTypeNeutral = 2, kTypeHostile = 3, kTypeDestination = 6, kTypeTextNote = 15;

// The legend beside the map names these icons ($164219..$164229).
int LegendLabel(int type)
{
    switch (type) {
    case 4: return 164219;  // Vehicle
    case 5: return 164220;  // Store
    case 6: return 164221;  // Destination
    case 7: return 164223;  // Plot
    case 8: return 164224;  // Mineral
    case 9: return 164225;  // Anomaly
    case 10: return 164226; // Point of Interest
    case 11: return 164227; // Debris
    case 12: return 164228; // Surveyed
    case 13: return 164222; // Squad Member
    case 14: return 164229; // Transition
    default: return 0;
    }
}

// The note's clip: addMapNote / setDestination attach "MapNote<i>" for array slot i.
std::string NoteClip(int i)
{
    return "map.mapLoader.playerPositionContainer.MapNote" + std::to_string(i);
}

struct Note {
    int index = 0;
    int type = 0;
    int quest = -1;
    std::string name, task, where;
    float meters = 0;
    bool located = false;
    float x = 0, y = 0; // cursor position in map pixels
};

// Map 0..1 → world X/Y: the inverse of the native's mapping (0x140af6290).
World::Vec ToWorld(const GameUI::AreaMapBox& box, float nx, float ny)
{
    World::Vec w;
    const bool swap = (box.maxX <= box.minX) != (box.maxY <= box.minY);
    if (!swap) {
        w.x = box.minX + nx * (box.maxX - box.minX);
        w.y = box.minY + ny * (box.maxY - box.minY);
    } else {
        w.y = box.minY + nx * (box.maxY - box.minY);
        w.x = box.minX + ny * (box.maxX - box.minX);
    }
    return w;
}

// The movie's own setDestination with its cursor on the note (a new pin) or its selection on the
// pin (clears it): sound, pin, and fscommand SetDestination "x y" exactly as a right click.
void PlaceDestination(void* panel, const Note& n, bool clear)
{
    if (!clear) {
        GameUI::FlashSetFloat(panel, "map.cursorPosition._x", n.x);
        GameUI::FlashSetFloat(panel, "map.cursorPosition._y", n.y);
    }
    GameUI::FlashSetFloat(panel, "map.nSelected", clear ? static_cast<float>(n.index) : -1.f);
    GameUI::FlashInvoke(panel, "map.setDestination");
}

void OpenJournal(void* panel, int index)
{
    GameUI::FlashSetFloat(panel, "map.nSelected", static_cast<float>(index));
    GameUI::FlashInvoke(panel, "map.onButtonY");
}

std::unique_ptr<GraphRender> BuildAreaMap()
{
    void* panel = gScreen;
    const float origW = GameUI::FlashFloat(panel, "map.ORIG_W");
    const float origH = GameUI::FlashFloat(panel, "map.ORIG_H");
    if (origW <= 0 || origH <= 0)
        return nullptr; // the map picture is still loading (initPos not run): no positions yet
    const int count = GameUI::FlashInt(panel, "map.nMapNotes");

    const GameUI::AreaMapBox box = GameUI::AreaMapLevelBox(GameUI::FindPanelByHandler("BioSFHandler_PCAreaMap").handler);
    World::PlayerView pv;
    const bool havePlayer = box.valid && World::Player(pv);

    static int sLogged = -1;
    if (count != sLogged) {
        sLogged = count;
        LOG_INFO("AreaMap: %d notes, map %.0fx%.0f, box (%.0f,%.0f)-(%.0f,%.0f)%s", count, origW, origH, box.minX,
            box.minY, box.maxX, box.maxY, havePlayer ? "" : ", no player position");
    }

    std::vector<Note> notes;
    const auto crane = GameUI::StringRef(World::kFerosCraneName);
    for (int i = 0; i < count && i < 500; i++) {
        const std::string clip = NoteClip(i);
        if (!FlashVisible(panel, clip))
            continue; // neutral / hostile blips, a cleared pin
        Note n;
        n.index = i;
        n.type = GameUI::FlashInt(panel, FlashElement(panel, "map.aMapNotesType", i));
        if (n.type == kTypeNeutral || n.type == kTypeHostile)
            continue;
        n.name = FlashText(panel, FlashElement(panel, "map.aMapNotesName", i));
        if (n.type == kTypeDestination)
            n.name = GameUI::StringRef(kSrDestination);
        if (n.name.empty())
            continue;
        n.task = FlashText(panel, FlashElement(panel, "map.aMapNotesJournalTask", i));
        n.quest = n.type == kTypeDestination ? -1 : GameUI::FlashInt(panel, FlashElement(panel, "map.aMapNotesLinkedQuest", i));
        n.x = GameUI::FlashFloat(panel, clip + "._x");
        n.y = GameUI::FlashFloat(panel, clip + "._y");
        World::Vec w = ToWorld(box, n.x / origW, n.y / origH);
        if (box.valid && n.quest > 0 && n.name == crane && World::FerosPassage(w)) {
            n.name = Vocab::FerosPassage;
            n.type = 14; // transition
            const bool swap = (box.maxX <= box.minX) != (box.maxY <= box.minY);
            const float nx = (w.x - box.minX) / (box.maxX - box.minX);
            const float ny = (w.y - box.minY) / (box.maxY - box.minY);
            n.x = origW * (swap ? ny : nx);
            n.y = origH * (swap ? nx : ny);
        }
        if (havePlayer) {
            World::Vec at = pv.pos;
            const float units = Geo::Dist2D(at, w);
            n.meters = units;
            n.located = true;
            n.where = Vocab::Meters(Geo::Meters(units));
            if (Geo::Meters(units) >= 1)
                n.where += std::string(", ") +
                           Vocab::ScanDirection[Geo::Sector(Geo::YawDelta(pv.cameraYaw, Geo::YawTo(at, w)))];
        }
        notes.push_back(std::move(n));
    }
    std::stable_sort(notes.begin(), notes.end(), [](const Note& a, const Note& b) {
        const bool da = a.type == kTypeDestination, db = b.type == kTypeDestination;
        if (da != db)
            return da;
        return a.meters < b.meters;
    });

    const std::string setLabel = GameUI::StringRef(kSrSetDestination);
    const std::string journalLabel = GameUI::StringRef(kSrOpenJournal) + ", " + Vocab::AreaMapJournalKey;

    GraphBuilder b(&gState.Expanded);
    b.BeginStop("notes");
    for (const Note& n : notes) {
        const bool pin = n.type == kTypeDestination;
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(n.name));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        if (const int legend = LegendLabel(n.type); legend && !pin)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(GameUI::StringRef(legend)));
        if (!n.task.empty())
            vt.Announcements.emplace_back(NodeAnnouncement::Static(n.task));
        if (n.located)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(n.where));
        // What Enter does, as the movie's mouse hint (Title2) shows it on hover.
        vt.Announcements.emplace_back(NodeAnnouncement::Static(pin ? GameUI::StringRef(kSrClearDestination) : setLabel));
        if (n.quest != -1 && !pin)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(journalLabel));

        const int index = n.index;
        vt.OnActivate = [panel, n, pin]() { PlaceDestination(panel, n, pin); };
        vt.StateText = [pin]() -> std::string { return pin ? Vocab::AreaMapDestinationCleared : Vocab::AreaMapDestinationSet; };
        if (n.quest != -1 && !pin)
            vt.OnSecondary = [panel, index]() { OpenJournal(panel, index); };
        const std::string key = pin ? std::string("areamap/destination") : "areamap/note" + std::to_string(index);
        b.AddItem(ControlId::Structural(key), std::move(vt));
    }

    b.BeginStop("buttons");
    if (FlashVisible(panel, "PCButtons.returnNormandy")) {
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(GameUI::StringRef(kSrReturnToNormandy)));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "map.returnOnPress"); };
        b.AddItem(ControlId::Structural("areamap/btn/normandy"), std::move(vt));
    }
    {
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Back));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "map.ExitMap"); };
        b.AddItem(ControlId::Structural("areamap/btn/exit"), std::move(vt));
    }
    return b.Build();
}

void* ProbeAreaMap()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler("BioSFHandler_PCAreaMap");
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

// The map's title (setPlanetName's sMapTitle), e.g. "Eden Prime".
std::string AreaMapName()
{
    std::string title = FlashText(gScreen, "AreaMapName.text");
    return title.empty() ? GameUI::StringRef(kSrMap) : title;
}

} // namespace

const Recipe kAreaMapRecipe{"area map", ProbeAreaMap, BuildAreaMap, AreaMapName};

} // namespace Recipes
} // namespace Navigator
