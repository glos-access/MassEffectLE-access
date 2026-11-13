// In-game menus: the Esc pause menu (the browser wheel) and the save / load screen.
// docs/surfaces/pause-menu.md has the map these are built from.

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "input_arbiter.h"
#include "log.h"
#include "vocab.h"

#include <cstdint>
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
// PC buttons (Resume = ExitBtn, Photo Mode = PC_Photo). The wheel's selection is its ARROW:
// m_nSelectedSegment, set by setArrowPosition(degrees), which the handler's Update calls every
// frame from its stick vector vInput. Focus aims that vector at the segment
// (GameUI::BrowserWheelAim) — the same path a gamepad stick takes: the arrow turns, the vanilla
// BrowserSegmentChange sound plays. Enter is the game's own Enter, which opens the segment under
// the arrow (BrowserSelectMenu sound; guierror on a disabled one). No arrow keys are replayed:
// the movie's own arrow keys walk the ring spatially (Left/Right jump sides).
// Resume and Photo Mode are not on the ring: Enter calls their own closePress / photoPress.

struct WheelItem {
    const char* mc;    // the button's movie clip
    int segment;       // m_nSelectedSegment / lstButtonStates index; -1 = not on the ring
    int degrees;       // the centre of the segment's setArrowPosition range
    const char* press; // the button's own press function (off-ring buttons)
};

// Ring order, from Map onward (setArrowPosition's ranges: 198-234 Map, 234-270 Save, …).
constexpr WheelItem kWheel[] = {
    {"map", 0, 216, nullptr},
    {"save", 1, 252, nullptr},
    {"loadq", 3, 288, nullptr},
    {"exit", 8, 323, nullptr},
    {"options", 7, 0, nullptr},
    {"menu", 9, 36, nullptr},
    {"inventory", 6, 72, nullptr},
    {"codex", 5, 108, nullptr},
    {"journal", 4, 144, nullptr},
    {"squad", 2, 180, nullptr},
    {"ExitBtn", -1, 0, "closePress"},
    {"PC_Photo", -1, 0, "photoPress"},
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
    void* handler = GameUI::FindPanelByHandler("BioSFHandler_BrowserWheel").handler;
    if (!handler || GameUI::FlashInt(panel, "buttonManager.aElements.length") < 12)
        return nullptr; // movie still constructing
    if (GameUI::FlashBool(panel, "finished"))
        return nullptr; // a press is flying out; the next screen takes over

    const int arrowSegment = GameUI::FlashInt(panel, "m_nSelectedSegment");

    GraphBuilder b(&gState.Expanded);
    b.BeginStop("wheel");
    for (const WheelItem& item : kWheel) {
        if (item.segment < 0 && !FlashVisible(panel, item.mc))
            continue;
        std::string label = WheelLabel(panel, item);
        if (label.empty())
            label = item.mc;
        const int state = item.segment >= 0
            ? GameUI::FlashInt(panel, FlashElement(panel, "lstButtonStates", item.segment))
            : 0;

        const std::string key = std::string("wheel/") + item.mc;
        ControlId cid = ControlId::Structural(key);

        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        if (state == kStateDisabled)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Unavailable));
        else if (state == kStateAlert)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::NewContent));
        if (item.press) {
            vt.OnActivate = [panel, press = item.press]() { GameUI::FlashInvoke(panel, press); };
        } else {
            const int degrees = item.degrees;
            gWriteBack[key] = [handler, degrees]() { GameUI::BrowserWheelAim(handler, degrees); };
            // Enter opens the segment under the arrow; only when the arrow is on ours, so a press
            // racing the aim (it lands on the next Update) can't open the previous segment.
            vt.OnActivate = [panel, handler, degrees, segment = item.segment]() {
                GameUI::BrowserWheelAim(handler, degrees);
                if (GameUI::FlashInt(panel, "m_nSelectedSegment") == segment)
                    InputArbiter::InjectKey(VK_RETURN);
            };
        }

        // Land where the arrow points (the last page opened from the wheel).
        if (item.segment >= 0 && item.segment == arrowSegment)
            b.SetStart(cid);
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
// the right pane shows the active block's. The slider's cursor is itemSlider.activeIndex; the
// movie's Up/Down (moveActive) move it with the SaveLoadMove sound — replayed through GameList.
// Enter calls the movie's saveLoadOnPress, which acts on the ACTIVE slot, so it waits (checked
// every build) until the game's cursor is on the slot that was spoken: a save or load must never
// land on a neighbour because our keys were still in flight. The four buttons call the movie's
// own press functions; confirmations come up as message boxes.

std::string BlockPath(int index)
{
    return "contenthold0.content" + std::to_string(index);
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

// Space: the right pane, which shows the game's active slot.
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

// An Enter waiting for the game's cursor to reach its slot.
struct PendingPress {
    std::string key;
    int index = -1;
    uint64_t until = 0;
};
PendingPress gPendingPress;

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
    const std::string view = prefix + std::to_string(total);
    if (view != sLastView) {
        sLastView = view;
        gPendingPress = {};
        LOG_INFO("SaveLoad: %s, %d slots, active %d, block 0 %s", prefix.c_str(), total, active,
            total > 0 && GameUI::FlashAvailable(panel, BlockPath(0)) ? "readable" : "NOT readable");
    }

    // The slider can open with NO active slot (activeIndex -1: the save list holding only "new
    // save"); vanilla selects one on the first Up/Down (moveActive: Up → slot 0). Do that once, so
    // the game's cursor is somewhere known and Enter has a slot to act on.
    static uint64_t sNudgeUntil = 0;
    if (active < 0 && total > 0 && GetTickCount64() > sNudgeUntil) {
        sNudgeUntil = GetTickCount64() + 500;
        InputArbiter::InjectKey(VK_UP);
    }

    // A deferred Enter: press once the game's cursor is on the slot that was spoken.
    if (!gPendingPress.key.empty()) {
        if (GetTickCount64() > gPendingPress.until) {
            LOG_WARN("SaveLoad: cursor never reached slot %d (at %d) — Enter dropped", gPendingPress.index, active);
            gPendingPress = {};
        } else if (active == gPendingPress.index && GameList::St().expectKey.empty()) {
            gPendingPress = {};
            GameUI::FlashInvoke(panel, "saveLoadOnPress");
        }
    }

    GraphBuilder b(&gState.Expanded);
    GameList::Begin();
    std::string title = FlashText(panel, "LoadGame.text");
    b.PushContext(title.empty() ? (load ? Vocab::ScreenLoad : Vocab::ScreenSave) : title);
    b.BeginStop("list");
    for (int i = 0; i < total && i < 1000; i++) {
        const std::string block = BlockPath(i);
        std::string label = FlashText(panel, block + ".LoadBox.textBox.text");
        if (label.empty())
            label = Vocab::UnnamedItem(i);
        const std::string key = prefix + std::to_string(i);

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
        vt.OnActivate = [key, i]() { gPendingPress = {key, i, GetTickCount64() + 2000}; };
        vt.OnTooltip = [panel, profiles]() {
            if (!GameList::St().expectKey.empty())
                return; // the right pane still shows the previous slot
            std::string text = RightPane(panel, profiles);
            if (!text.empty())
                Speech::Speak(text, /*interrupt*/ true);
        };
        GameList::AddRow(b, key, std::move(vt), i == active, 0);
    }
    if (total <= 0 && !profiles)
        b.AddLabel(ControlId::Structural(prefix + "empty"), []() -> std::string { return Vocab::EmptyList; });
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
