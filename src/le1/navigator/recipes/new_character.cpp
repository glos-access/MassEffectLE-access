// New career / character creation (BioSFHandler_PCNewCharacter on gui_sf_mainmenu.CharacterCreation)
// — docs/surfaces/new-character.md has the map.
//
// One movie, many pages: `_root.guiMode` says which, `guiSelection[guiMode]` is the cursor on it.
// The movie has no callable move entry point — its Key listener reads Key.getCode() and does the
// move, description, class pick and 3D-model swap inline — so the graph owns the keys and replays
// each move / adjust / Enter to the movie as the same key (GameList): vanilla CharacterCreateMove,
// guierror at the ends, forward/back sounds. Typed characters (the name field) are never claimed
// and reach the movie directly. We read the highlighted row with its description.

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "log.h"
#include "vocab.h"

#include <cstdio>
#include <memory>
#include <string>

namespace Navigator {
namespace Recipes {
namespace {

enum Mode {
    kDatabase = 0,
    kIconic = 1,
    kSex = 2,
    kName = 3,
    kCorrupt = 4,
    kOrigin = 5,
    kNotoriety = 6,
    kClass = 7,
    kTalent = 10,
    kFaceCustom = 11,
    kFaceTitle = 12,
    kFaceDetail = 13,
    kSummary = 14,
};

constexpr const char* kStoryPath = "infoBoxMC.storyBoxMC.subStoryBoxMC.textBoxSlider.textBox.text";

const char* ListMc(int mode)
{
    switch (mode) {
    case kIconic: return "iconMC";
    case kSex: return "sexMC";
    case kOrigin: return "originMC";
    case kNotoriety: return "notorietyMC";
    case kClass: return "classMC";
    case kTalent: return "talentMC";
    case kFaceCustom: return "customFaceMC";
    case kFaceTitle: return "faceTitleMC";
    default: return nullptr;
    }
}

const ControlType& SliderRoleType()
{
    static const ControlType type{"cc-slider",
        {AnnouncementKinds::Label, AnnouncementKinds::Role, AnnouncementKinds::Value},
        []() {
            return std::vector<NodeAnnouncement>{NodeAnnouncement(
                []() -> std::string { return Vocab::RoleSlider; }, false, AnnouncementKinds::Role)};
        }};
    return type;
}

const ControlType& EditType()
{
    static const ControlType type{"edit",
        {AnnouncementKinds::Label, AnnouncementKinds::Role, AnnouncementKinds::Value},
        []() {
            return std::vector<NodeAnnouncement>{NodeAnnouncement(
                []() -> std::string { return Vocab::RoleEdit; }, false, AnnouncementKinds::Role)};
        }};
    return type;
}

// A list row: its label, and — on the game's current row — the movie's description of it.
void AddListRow(GraphBuilder& b, void* panel, const std::string& key, const std::string& label, bool current)
{
    NodeVtable vt;
    vt.Type = &ButtonType();
    vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
    vt.Announcements.back().Kind = AnnouncementKinds::Label;
    if (current)
        vt.Announcements.emplace_back(NodeAnnouncement(
            [panel]() { return FlashText(panel, kStoryPath); }, false, "description"));
    vt.OnTooltip = GameList::DescriptionTooltip(panel, kStoryPath); // Space: hear it again
    GameList::AddRow(b, key, std::move(vt), current, GameList::kActivate);
}

int BuildList(GraphBuilder& b, void* panel, const std::string& prefix, const char* mc, int selected)
{
    int added = 0;
    for (int i = 0; i < 16; i++) {
        char row[48];
        std::snprintf(row, sizeof(row), "%s.Text%02d", mc, i + 1);
        if (!GameUI::FlashAvailable(panel, row))
            break;
        if (!FlashVisible(panel, row))
            continue;
        std::string label = FlashText(panel, std::string(row) + ".textBoxMC.textBox.text");
        if (label.empty())
            continue;
        const std::string key = prefix + std::to_string(i);
        AddListRow(b, panel, key, label, i == selected);
        added++;
    }
    return added;
}

int BuildFaceDetail(GraphBuilder& b, void* panel, const std::string& prefix, int selected)
{
    const std::string category =
        FlashElement(panel, "categoryList", GameUI::FlashInt(panel, "nSelectedFaceTitle"));
    int added = 0;
    for (int i = 0; i < 10; i++) {
        const std::string row = "faceDetailMC.Property" + std::to_string(i + 1);
        if (!FlashVisible(panel, row))
            continue;
        std::string label = FlashText(panel, row + ".TextHilight.Text.text");
        if (label.empty())
            continue;
        const std::string slider = FlashElement(panel, category + ".lstCategories", i);

        NodeVtable vt;
        vt.Type = &SliderRoleType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.Announcements.emplace_back(NodeAnnouncement(
            [panel, slider]() {
                const int value = GameUI::FlashInt(panel, slider + ".nCurValue");
                const int lo = GameUI::FlashInt(panel, slider + ".nMinValue");
                const int hi = GameUI::FlashInt(panel, slider + ".nMaxValue");
                return Vocab::SliderValue(value, lo, hi);
            },
            /*live*/ true, AnnouncementKinds::Value));
        const std::string key = prefix + std::to_string(i);
        // Enter does nothing on a slider in vanilla, so it isn't claimed here.
        GameList::AddRow(b, key, std::move(vt), i == selected, GameList::kAdjust);
        added++;
    }
    return added;
}

int BuildName(GraphBuilder& b, void* panel, const std::string& prefix)
{
    NodeVtable vt;
    vt.Type = &EditType();
    vt.Announcements.emplace_back(NodeAnnouncement::Static(FlashText(panel, "infoTextTop.text")));
    vt.Announcements.back().Kind = AnnouncementKinds::Label;
    // Live: typed characters land in the field, and the whole name is spoken back as it changes.
    vt.Announcements.emplace_back(NodeAnnouncement(
        [panel]() { return GameUI::FlashString(panel, "nameMC.NameBlock.PlayerName.text"); }, true,
        AnnouncementKinds::Value));
    // No flags: Enter (accept the name) and Escape stay unclaimed and reach the field directly;
    // the arrows hit the graph's edge, which hands them to the field (GameList::OnEdge).
    GameList::AddRow(b, prefix + "name", std::move(vt), /*current*/ true, 0);
    return 1;
}

// Read-only, so every line is a node; the page landing speaks the first and arrows review the rest.
int BuildSummary(GraphBuilder& b, void* panel, const std::string& prefix)
{
    int added = 0;
    for (int i = 1; i <= 5; i++) {
        char row[32];
        std::snprintf(row, sizeof(row), "summaryMC.Text%02d", i);
        if (!FlashVisible(panel, row))
            continue;
        std::string title = FlashText(panel, std::string(row) + ".textBoxMC.textBoxTitle.text");
        std::string value = FlashText(panel, std::string(row) + ".textBoxMC.textBox.text");
        std::string line = title.empty() ? value : (value.empty() ? title : title + ": " + value);
        if (!line.empty()) {
            b.AddLabel(ControlId::Structural(prefix + std::to_string(i) + "/" + line), [line]() { return line; });
            added++;
        }
    }
    std::string bottom = FlashText(panel, kStoryPath);
    if (!bottom.empty()) {
        b.AddLabel(ControlId::Structural(prefix + "bottom/" + bottom), [bottom]() { return bottom; });
        added++;
    }
    return added;
}

std::unique_ptr<GraphRender> BuildNewCharacter()
{
    void* panel = gScreen;
    const int mode = GameUI::FlashInt(panel, "guiMode");
    const std::string prefix = "nc/" + std::to_string(mode) + "/";
    const int selected = GameUI::FlashInt(panel, FlashElement(panel, "guiSelection", mode));
    const std::string title = FlashText(panel, "infoTextTop.text");

    static int sLoggedMode = -1;
    if (mode != sLoggedMode) {
        sLoggedMode = mode;
        LOG_INFO("NewCharacter: mode %d, selection %d, title \"%s\"", mode, selected, title.c_str());
    }

    GraphBuilder b(&gState.Expanded);
    GameList::Begin();
    b.PushContext(title.empty() ? Vocab::ScreenNewCharacter : title);
    int added = 0;
    switch (mode) {
    case kName:
        added = BuildName(b, panel, prefix);
        break;
    case kFaceDetail:
        b.PushContext(FlashText(panel, "faceDetailMC.detailsTitleMC.textBox.text"));
        added = BuildFaceDetail(b, panel, prefix, selected);
        b.PopContext();
        break;
    case kSummary:
        added = BuildSummary(b, panel, prefix);
        break;
    default:
        if (const char* mc = ListMc(mode))
            added = BuildList(b, panel, prefix, mc, selected);
        break;
    }
    // Cutscene pages (database intro, corrupt) and a list not yet populated still need one node, or
    // the empty render would detach us and re-attach (re-speaking the screen) every poll.
    if (added == 0)
        b.AddLabel(ControlId::Structural(prefix + "wait"), []() -> std::string { return Vocab::PleaseWait; });
    b.PopContext();
    return b.Build();
}

void* ProbeNewCharacter()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler("BioSFHandler_PCNewCharacter");
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

std::string NewCharacterName()
{
    return Vocab::ScreenNewCharacter;
}

} // namespace

const Recipe kNewCharacterRecipe{"new character", ProbeNewCharacter, BuildNewCharacter, NewCharacterName,
    GameList::OnEdge};

} // namespace Recipes
} // namespace Navigator
