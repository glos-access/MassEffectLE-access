// In-game menus: the Esc pause menu (the browser wheel) and the save / load screen.
// docs/surfaces/pause-menu.md has the map these are built from.

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "input_arbiter.h"
#include "log.h"
#include "vocab.h"

#include <memory>
#include <string>
#include <vector>

#include <windows.h>

namespace Navigator {
namespace Recipes {
namespace {

// ---- pause menu (BioSFHandler_BrowserWheel on GUI_SF_InGameGui.PC_MainWheel) ----
//
// Ten wheel segments (BUTTON00..09, the handler's lstPages 0..7 plus Exit and Main Menu) and two
// PC buttons (Resume = ExitBtn, Photo Mode = PC_Photo), all elements of one PCActionButtonManager.
// The movie's keyboard cursor is the manager's tabbed element; arrows move it spatially around
// the wheel (its Directions table), which a list can't mirror with replayed arrows. So focus is
// written back with buttonManager.tabSelectElement(id) — the call its own arrow handler makes,
// with the hover sound and the arrow animation — and Enter is replayed to the movie, whose
// listener presses the tabbed element exactly as a keyboard player's Enter does (a disabled
// segment ignores it, silently, as in vanilla).

struct WheelItem {
    const char* idVar; // the movie's element-id variable
    const char* mc;    // the button's movie clip
    int segment;       // index into lstButtonStates; -1 = not a wheel segment
};

// Wheel order (lstArrowPositions descends 71°, 35°, 0°, … — one walk around the ring), then the
// two buttons below it.
constexpr WheelItem kWheel[] = {
    {"BUTTON00", "map", 0},
    {"BUTTON01", "save", 1},
    {"BUTTON02", "squad", 2},
    {"BUTTON03", "loadq", 3},
    {"BUTTON04", "journal", 4},
    {"BUTTON05", "codex", 5},
    {"BUTTON06", "inventory", 6},
    {"BUTTON07", "options", 7},
    {"BUTTON08", "exit", 8},
    {"BUTTON09", "menu", 9},
    {"CLOSE", "ExitBtn", -1},
    {"PHOTO", "PC_Photo", -1},
};

constexpr int kStateAlert = 1;
constexpr int kStateDisabled = 2;

std::string WheelLabel(void* panel, const WheelItem& item)
{
    for (const char* field : {".textMC.textBox.text", ".textBox.text"}) {
        std::string label = FlashText(panel, std::string(item.mc) + field);
        if (!label.empty())
            return label;
    }
    const std::string mc = item.mc;
    if (mc == "ExitBtn")
        return GameUI::ResolveLabel(GameUI::FlashString(panel, "m_srResume"));
    if (mc == "PC_Photo")
        return GameUI::ResolveLabel(GameUI::FlashString(panel, "m_srPhotoMode"));
    if (mc == "exit")
        return Vocab::ExitGame;
    if (mc == "menu")
        return Vocab::MainMenu;
    return {};
}

std::unique_ptr<GraphRender> BuildPauseMenu()
{
    void* panel = gScreen;
    if (GameUI::FlashInt(panel, "buttonManager.aElements.length") < 12)
        return nullptr; // movie still constructing
    if (GameUI::FlashBool(panel, "finished"))
        return nullptr; // a press is flying out; the next screen takes over

    const int tabbed = GameUI::FlashInt(panel, "buttonManager.nElementHighlighted");
    const int arrowSegment = GameUI::FlashInt(panel, "m_nSelectedSegment");

    GraphBuilder b(&gState.Expanded);
    b.BeginStop("wheel");
    bool startSet = false;
    for (const WheelItem& item : kWheel) {
        if (item.segment < 0 && !FlashVisible(panel, item.mc))
            continue;
        const int id = GameUI::FlashInt(panel, item.idVar);
        std::string label = WheelLabel(panel, item);
        if (label.empty())
            label = Vocab::UnnamedItem(id);
        const int state = item.segment >= 0
            ? GameUI::FlashInt(panel, FlashElement(panel, "lstButtonStates", item.segment))
            : 0;

        const std::string key = std::string("wheel/") + item.mc;
        ControlId cid = ControlId::Structural(key);
        auto select = [panel, id]() { GameUI::FlashInvokeInts(panel, "buttonManager.tabSelectElement", {id}); };
        gWriteBack[key] = select;

        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        if (state == kStateDisabled)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Unavailable));
        else if (state == kStateAlert)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::NewContent));
        vt.OnActivate = [select]() {
            select();
            InputArbiter::InjectKey(VK_RETURN);
        };

        // Land where the movie's cursor is: its tabbed element, else the segment its arrow
        // points at (the last page opened from the wheel).
        if (!startSet && (tabbed >= 0 ? id == tabbed : item.segment == arrowSegment)) {
            b.SetStart(cid);
            startSet = true;
        }
        b.AddItem(std::move(cid), std::move(vt));
    }

    // The tip line under the wheel — also where the game says why saving is unavailable.
    std::string tip = FlashText(panel, "tip.tipMC.tipText.text");
    if (!tip.empty() && GameUI::FlashInt(panel, "tip._currentframe") != 1) {
        b.BeginStop("tip");
        b.AddLabel(ControlId::Structural("wheel/tip/" + tip), [tip]() { return tip; });
    }
    return b.Build();
}

void* ProbePauseMenu()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler("BioSFHandler_BrowserWheel");
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

std::string PauseMenuName()
{
    return Vocab::ScreenPauseMenu;
}

// ---- save / load (BioSFHandler_SaveGame / _LoadGame on GUI_SF_SaveLoad.PCLoadSave) ----
//
// One movie, three views: save list, load list, and (load only) the career list behind "Switch
// Careers" (bSelectProfile). Every list is a PCItemSlider whose blocks are attached clips
// contenthold0.content<i>; AddEntry / AddCharacterEntry store each slot's data on its block, and
// the right pane shows the active block's. The slider's cursor is itemSlider.activeIndex, moved
// with itemSlider.setActive(i) — what the movie's own Up/Down do (moveActive → setActive), with
// the SaveLoadMove sound and the right-pane refresh — synchronously, so Enter can never act on a
// slot other than the one just spoken. Enter and the four buttons call the movie's own press
// functions (saveLoadOnPress, deleteOnPress, switchOnPress, exitOnPress); confirmations come up
// as message boxes.

std::string BlockPath(int index)
{
    return "contenthold0.content" + std::to_string(index);
}

void SetSliderActive(void* panel, int index)
{
    if (GameUI::FlashInt(panel, "itemSlider.activeIndex") == index)
        return;
    GameUI::FlashInvokeInts(panel, "itemSlider.setActive", {index});
    GameUI::FlashInvoke(panel, "CheckActivityX");
    GameUI::FlashInvoke(panel, "CheckArrows");
    const int now = GameUI::FlashInt(panel, "itemSlider.activeIndex");
    if (now != index)
        LOG_WARN("SaveLoad: setActive(%d) left the cursor at %d", index, now);
}

// "Title: value" for each right-pane field that has a value.
void AddField(std::string& out, void* panel, const std::string& title, const std::string& value)
{
    if (value.empty())
        return;
    if (!out.empty())
        out += ". ";
    std::string t = title.empty() ? std::string() : FlashText(panel, title);
    out += t.empty() ? value : t + ": " + value;
}

// Space: the right pane, which shows the game's active slot (ours, after the synchronous move).
std::string RightPane(void* panel, bool profiles)
{
    std::string out;
    if (profiles) {
        const std::string p = "rightPaneChara.";
        for (const char* f : {"date", "origin", "rep", "class", "level", "time"})
            AddField(out, panel, p + f + "TitleTxt.text", FlashText(panel, p + f + "Txt.text"));
        return out;
    }
    AddField(out, panel, "", FlashText(panel, "rightPane.InputLocation.text"));
    AddField(out, panel, "rightPane.TimeName.text", FlashText(panel, "rightPane.Time.text"));
    std::string last = FlashText(panel, "rightPane.LastDate.text");
    const std::string lastTime = FlashText(panel, "rightPane.LastTime.text");
    if (!lastTime.empty())
        last += (last.empty() ? "" : " ") + lastTime;
    AddField(out, panel, "rightPane.LastTimeName.text", last);
    return out;
}

struct SaveLoadButton {
    const char* mc;
    const char* press;
};

constexpr SaveLoadButton kSaveLoadButtons[] = {
    {"SaveLoadBtn", "saveLoadOnPress"},
    {"DeleteBtn", "deleteOnPress"},
    {"SwitchBtn", "switchOnPress"},
    {"ExitBtn", "exitOnPress"},
};

std::unique_ptr<GraphRender> BuildSaveLoad()
{
    void* panel = gScreen;
    if (!GameUI::FlashBool(panel, "bInitted"))
        return nullptr; // SetLoadSave not run yet

    const bool load = GameUI::FlashBool(panel, "bLoadGame");
    const bool profiles = GameUI::FlashBool(panel, "bSelectProfile");
    const int total = GameUI::FlashInt(panel, "itemSlider.totalBlocks");
    const int active = GameUI::FlashInt(panel, "itemSlider.activeIndex");
    const std::string prefix = std::string(profiles ? "careers/" : load ? "load/" : "save/");

    static std::string sLastView;
    static int sLastActive = -2;
    const std::string view = prefix + std::to_string(total);
    if (view != sLastView) {
        sLastView = view;
        sLastActive = -2;
        LOG_INFO("SaveLoad: %s, %d slots, active %d, block 0 %s", prefix.c_str(), total, active,
            total > 0 && GameUI::FlashAvailable(panel, BlockPath(0)) ? "readable" : "NOT readable");
    }

    GraphBuilder b(&gState.Expanded);
    std::string title = FlashText(panel, "LoadGame.text");
    b.PushContext(title.empty() ? (load ? Vocab::ScreenLoad : Vocab::ScreenSave) : title);
    b.BeginStop("list");
    for (int i = 0; i < total && i < 1000; i++) {
        const std::string block = BlockPath(i);
        std::string label = FlashText(panel, block + ".LoadBox.textBox.text");
        if (label.empty())
            label = Vocab::UnnamedItem(i);
        const std::string key = prefix + std::to_string(i);
        ControlId id = ControlId::Structural(key);
        gWriteBack[key] = [panel, i]() {
            SetSliderActive(panel, i);
            sLastActive = i; // our move, not the game's: don't "follow" it
        };

        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        if (!profiles && !GameUI::FlashBool(panel, block + ".bDefaultNewSaveRecord")) {
            // The location heads the right pane; time played and dates are one Space away.
            std::string area = FlashText(panel, block + ".sAreaName");
            if (!area.empty())
                vt.Announcements.emplace_back(NodeAnnouncement::Static(area));
        }
        vt.OnActivate = [panel, i]() {
            SetSliderActive(panel, i);
            GameUI::FlashInvoke(panel, "saveLoadOnPress");
        };
        vt.OnTooltip = [panel, profiles]() {
            std::string text = RightPane(panel, profiles);
            if (!text.empty())
                Speech::Speak(text, /*interrupt*/ true);
        };
        if (i == active)
            b.SetStart(id);
        b.AddItem(std::move(id), std::move(vt));
    }
    if (total <= 0 && !profiles)
        b.AddLabel(ControlId::Structural(prefix + "empty"), []() -> std::string { return Vocab::EmptyList; });
    // The game moved its cursor by itself (list rebuilt after a delete, a mouse hover): follow.
    if (active >= 0 && active < total && active != sLastActive && sLastActive != -2)
        gState.NextSuggestedMove = ControlId::Structural(prefix + std::to_string(active));
    sLastActive = active;
    b.PopContext();

    b.BeginStop("buttons");
    for (const SaveLoadButton& btn : kSaveLoadButtons) {
        if (!FlashVisible(panel, btn.mc))
            continue;
        std::string label = FlashText(panel, std::string(btn.mc) + ".textMC.textBox.text");
        if (label.empty())
            label = std::string(btn.mc) == "ExitBtn" ? Vocab::Back : btn.mc;
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.OnActivate = [panel, press = btn.press]() { GameUI::FlashInvoke(panel, press); };
        b.AddItem(ControlId::Structural(prefix + "btn/" + btn.mc), std::move(vt));
    }
    return b.Build();
}

void* ProbeSaveLoad()
{
    for (const char* handler : {"BioSFHandler_SaveGame", "BioSFHandler_LoadGame"}) {
        GameUI::PanelInfo info = GameUI::FindPanelByHandler(handler);
        if (info.panel && info.focus && info.visible && !info.inputDisabled)
            return info.panel;
    }
    return nullptr;
}

// The title (Save / Load / career list) is the list's context, spoken on landing.
std::string SaveLoadName()
{
    return {};
}

} // namespace

const Recipe kPauseMenuRecipe{"pause menu", ProbePauseMenu, BuildPauseMenu, PauseMenuName};
const Recipe kSaveLoadRecipe{"save/load", ProbeSaveLoad, BuildSaveLoad, SaveLoadName};

} // namespace Recipes
} // namespace Navigator
