// In-game menus: the Esc pause menu (the browser wheel) and the save / load screen.
// docs/surfaces/pause-menu.md has the map these are built from.

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "game/mod_settings.h"
#include "input_arbiter.h"
#include "log.h"
#include "settings.h"
#include "speech.h"
#include "vocab.h"

#include <cstdint>
#include <functional>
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
    // LE1 Community Patch's wheel (LE1CP_MainWheel): opens its Mod Settings Menu. Hidden in vanilla.
    {"PC_ModSettings", -1, 0, "modSettingsPress"},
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
    if (mc == "PC_ModSettings")
        return GameUI::ResolveLabel(GameUI::FlashString(panel, "m_srModSettings"));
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
// land on a neighbour because our keys were still in flight. If the cursors still disagree (nothing
// in flight, or the movie ignoring our keys, as it does for a while after opening with no active
// slot), it clicks the spoken slot active through its block's onPress first. The four buttons call the movie's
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
    uint64_t since = 0;
    bool clicked = false; // the slot was already clicked active once
};

// Make slot i the game's active slot the way a single mouse click does (pressFunction:
// setActive(i), SaveLoadMove sound, right pane). Unlike replayed Up/Down this needs no known
// starting point and works while the slider has no active slot at all (activeIndex -1), where
// the movie was seen ignoring injected arrows for seconds. Mouse mode only for the click.
void SaveLoadClick(void* panel, int i)
{
    GameUI::FlashSetBool(panel, "itemSlider.bUseMouseInput", true);
    GameUI::FlashInvoke(panel, BlockPath(i) + ".onPress");
    GameUI::FlashSetBool(panel, "itemSlider.bUseMouseInput", false);
}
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
        } else if (active == gPendingPress.index) {
            if (GameList::St().expectKey.empty() || gPendingPress.clicked) {
                gPendingPress = {};
                GameUI::FlashInvoke(panel, "saveLoadOnPress");
            }
        } else if (!gPendingPress.clicked &&
                   (GameList::St().expectKey.empty() || GetTickCount64() > gPendingPress.since + 400)) {
            // The game's cursor is elsewhere (or nowhere) and our replayed presses aren't bringing
            // it: click the spoken slot active, then press on the next build. Rows are AddRow'd in
            // slot order, so the slot index is the row ordinal.
            LOG_INFO("SaveLoad: game cursor at %d, Enter on %d — clicking it", active, gPendingPress.index);
            gPendingPress.clicked = true;
            SaveLoadClick(panel, gPendingPress.index);
            GameList::State& st = GameList::St();
            st.expectKey.clear();
            st.haveGame = true;
            st.gameOrdinal = gPendingPress.index;
            st.lastGameKey = gPendingPress.key;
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
        vt.OnActivate = [key, i]() {
            const uint64_t now = GetTickCount64();
            gPendingPress = {key, i, now + 2000, now};
        };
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

// ---- select career (BioSFHandler_ReplayCharacterSelect on GUI_SF_ReplayCharacterSelect) ----
//
// docs/surfaces/select-career.md. New career → an existing character: a PCItemSlider of careers
// (itemSlider; AddCharacterEntry stores charName, charLevel, … on each block, LoadBox shows
// "name\nLevel: n"), the right pane (rightPaneChara, same fields as save/load's career view) showing
// the active one. Up/Down = moveActive (SaveLoadMove), replayed through GameList; Enter / Start game
// = loadPress, which loads the ACTIVE career, so it waits for the game's cursor like save/load's
// Enter. Back = exit (LoadGameQuitToMain). Esc reaches the movie (exit).

struct CareerPress {
    bool armed = false;
    int index = -1; // the career to start; -1 = the game's active one once our presses landed
    uint64_t until = 0;
    bool resynced = false;
};
CareerPress gCareerPress;

std::unique_ptr<GraphRender> BuildSelectCareer()
{
    void* panel = gScreen;
    const int total = GameUI::FlashInt(panel, "itemSlider.totalBlocks");
    const int active = GameUI::FlashInt(panel, "itemSlider.activeIndex");

    // The list is filled from the movie's first frame (InitializeReplayCharacterSelect); give it a
    // moment before settling on "no careers".
    static void* sPanel = nullptr;
    static uint64_t sSeen = 0;
    if (panel != sPanel) {
        sPanel = panel;
        sSeen = GetTickCount64();
        gCareerPress = {};
    }
    if (total <= 0 && GetTickCount64() - sSeen < 1000)
        return nullptr;

    if (gCareerPress.armed) {
        const int want = gCareerPress.index;
        if (GetTickCount64() > gCareerPress.until) {
            LOG_WARN("SelectCareer: cursor never reached career %d (at %d) — Enter dropped", want, active);
            gCareerPress = {};
        } else if (GameList::St().expectKey.empty() && active >= 0) {
            if (want < 0 || active == want) {
                gCareerPress = {};
                GameUI::FlashInvoke(panel, "loadPress");
            } else if (!gCareerPress.resynced) {
                LOG_INFO("SelectCareer: game cursor at %d, Enter on %d — moving it", active, want);
                gCareerPress.resynced = true;
                GameList::St().haveGame = true;
                GameList::St().gameOrdinal = active;
                GameList::StepTo(want, "careers/" + std::to_string(want));
            }
        }
    }

    GraphBuilder b(&gState.Expanded);
    GameList::Begin();
    std::string subtitle = FlashText(panel, "subTitleTxt.text");
    b.PushContext(subtitle);
    b.BeginStop("list");
    for (int i = 0; i < total && i < 1000; i++) {
        std::string label = FlashText(panel, FlashElement(panel, "itemSlider.blocks", i) + ".LoadBox.textBox.text");
        for (std::size_t p; (p = label.find_first_of("\r\n")) != std::string::npos;)
            label.replace(p, label[p] == '\r' && p + 1 < label.size() && label[p + 1] == '\n' ? 2 : 1, ", ");
        if (label.empty())
            label = Vocab::UnnamedItem(i);
        const std::string key = "careers/" + std::to_string(i);

        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.OnActivate = [i]() { gCareerPress = {true, i, GetTickCount64() + 2000}; };
        vt.OnTooltip = [panel]() {
            if (!GameList::St().expectKey.empty())
                return; // the right pane still shows the previous career
            std::string text = RightPane(panel, /*profiles*/ true);
            if (!text.empty())
                Speech::Speak(text, /*interrupt*/ true);
        };
        GameList::AddRow(b, key, std::move(vt), i == active, 0);
    }
    if (total <= 0)
        b.AddLabel(ControlId::Structural("careers/empty"), []() -> std::string { return Vocab::NoCareers; });
    b.PopContext();

    b.BeginStop("buttons");
    struct Button {
        const char* mc;
        const char* press;
    };
    for (const Button& btn : {Button{"LoadBtn", "loadPress"}, Button{"ExitBtn", "exit"}}) {
        if (!FlashVisible(panel, btn.mc))
            continue;
        const bool load = std::string(btn.mc) == "LoadBtn";
        if (load && total <= 0)
            continue;
        std::string label = FlashText(panel, std::string(btn.mc) + ".textMC.textBox.text");
        if (label.empty())
            label = load ? GameUI::StringRef(171462) : std::string(Vocab::Back);
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        if (load)
            vt.OnActivate = []() { gCareerPress = {true, -1, GetTickCount64() + 2000}; };
        else
            vt.OnActivate = [panel, press = btn.press]() { GameUI::FlashInvoke(panel, press); };
        b.AddItem(ControlId::Structural(std::string("careers/btn/") + btn.mc), std::move(vt));
    }
    return b.Build();
}

void* ProbeSelectCareer()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler("BioSFHandler_ReplayCharacterSelect");
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

// "Select Career"; the list's context is the subtitle ("Careers available for replay").
std::string SelectCareerName()
{
    return GameUI::StringRef(166172);
}

// ---- journal (BioSFHandler_Journal on GUI_SF_Journal.PC_Journal) ----
//
// docs/surfaces/journal.md. Two tabs (Missions / Assignments, bInMissions), each a PCItemSlider of
// quests (itemSlider; StartQuestList/AddQuest fill blocks with questID, questComplete,
// questUpdated). The movie's key listener: Up/Down = itemSlider.moveActive (or subSlider's while a
// quest is expanded), Left/Right = SwitchToMissions / SwitchToAss, Esc/B = collapse or back to the
// wheel. Up/Down/Left/Right are replayed through GameList; selecting a row runs QuestRollOver /
// TaskRollOver, which asks the native side for the details pane (detailMC). Enter calls the list's
// own press (journalOnPress: expand/collapse the ACTIVE quest, QuestExpand / QuestContract sound),
// deferred until the game's cursor is on the row that was spoken. Expanded, the quest's tasks
// (subSlider) are the list: row 0 is the current task, a check mark (SubIcon) marks done ones.

std::string QuestBlock(void* panel, int i)
{
    return FlashElement(panel, "itemSlider.blocks", i);
}

std::string TaskBlock(void* panel, int i)
{
    return FlashElement(panel, "subSlider.blocks", i);
}

// Space: the details pane — the quest or task text, then the plot items listed under it.
std::string JournalDetails(void* panel)
{
    std::string out = FlashText(panel, "detailMC.Subject.detailText.text");
    for (int n = 1; n <= 4; n++) {
        const std::string item = "detailMC.PlotItem" + std::to_string(n);
        if (!FlashVisible(panel, item))
            continue;
        const std::string name = FlashText(panel, item + ".Item.nameText.text");
        if (name.empty())
            continue;
        const bool obtained = GameUI::FlashInt(panel, item + "._currentframe") == 1;
        out += (out.empty() ? "" : ". ") + name + ", " + (obtained ? Vocab::PlotItemObtained : Vocab::PlotItemMissing);
    }
    return out;
}

std::function<void()> JournalTooltip(void* panel)
{
    return [panel]() {
        if (!GameList::St().expectKey.empty())
            return; // the pane still describes the previous row
        std::string text = JournalDetails(panel);
        if (!text.empty())
            Speech::Speak(text, /*interrupt*/ true);
    };
}

// An expand/collapse waiting for the game's quest cursor to reach its row.
PendingPress gJournalPress;

struct SortRadio {
    const char* mc;
    const char* press;
    int sortType; // the movie's SortType for it (SORT_NEWEST 0, SORT_NAME 1, SORT_OLDEST 2)
    int label;    // TLK (BioSFHandler_Journal.lstSortLabels)
};

constexpr SortRadio kSortRadios[] = {
    {"radioGroup.radio1", "sortByNameOnPress", 1, 134551},
    {"radioGroup.radio2", "sortByNewestOnPress", 0, 134552},
    {"radioGroup.radio3", "sortByOldestOnPress", 2, 134553},
};

std::string ButtonText(void* panel, const std::string& mc)
{
    for (const char* field : {".textMC.textBox.text", ".textBox.text", ".text"}) {
        std::string label = FlashText(panel, mc + field);
        if (!label.empty())
            return label;
    }
    return {};
}

std::unique_ptr<GraphRender> BuildJournal()
{
    void* panel = gScreen;
    const int total = GameUI::FlashInt(panel, "itemSlider.totalBlocks");
    if (total <= 0)
        return nullptr; // StartQuestList not run yet (it always makes at least one block)

    const bool missions = GameUI::FlashBool(panel, "bInMissions");
    const bool zoomed = GameUI::FlashBool(panel, "itemSlider.bZoomed");
    const bool noEntries = GameUI::FlashBool(panel, "bNoRealEntries");
    const int active = GameUI::FlashInt(panel, "itemSlider.activeIndex");
    std::string category = GameUI::StringRef(GameUI::FlashInt(panel, missions ? "srMissions" : "srAssignments"));
    if (category.empty())
        category = Vocab::ScreenJournal;
    const std::string prefix = std::string("journal/") + (missions ? "missions/" : "assignments/");

    static std::string sLastView;
    const std::string view = prefix + std::to_string(total) + (zoomed ? "/zoomed" : "");
    if (view != sLastView) {
        sLastView = view;
        gJournalPress = {};
        LOG_INFO("Journal: %s, %d quests, active %d, zoomed %d, block 0 %s", prefix.c_str(), total, active, zoomed,
            GameUI::FlashAvailable(panel, QuestBlock(panel, 0)) ? "readable" : "NOT readable");
    }

    // A deferred Enter: expand/collapse once the game's cursor is on the quest that was spoken.
    if (!gJournalPress.key.empty()) {
        if (GetTickCount64() > gJournalPress.until) {
            LOG_WARN("Journal: cursor never reached quest %d (at %d) - Enter dropped", gJournalPress.index, active);
            gJournalPress = {};
        } else if (active == gJournalPress.index && GameList::St().expectKey.empty()) {
            gJournalPress = {};
            GameUI::FlashInvoke(panel, "journalOnPress");
        }
    }

    GraphBuilder b(&gState.Expanded);
    GameList::Begin();
    if (!zoomed) {
        b.PushContext(category);
        b.BeginStop("quests");
        for (int i = 0; i < total && i < 1000; i++) {
            const std::string block = QuestBlock(panel, i);
            std::string label = FlashText(panel, block + ".ItemName.ItemText.text");
            if (label.empty())
                label = Vocab::UnnamedItem(i);
            const int questId = GameUI::FlashInt(panel, block + ".questID");
            const std::string key = prefix + (noEntries ? std::string("none") : "q" + std::to_string(questId));

            NodeVtable vt;
            vt.Type = &ButtonType();
            vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
            vt.Announcements.back().Kind = AnnouncementKinds::Label;
            if (!noEntries) {
                if (GameUI::FlashBool(panel, block + ".questComplete"))
                    vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Completed));
                if (GameUI::FlashBool(panel, block + ".questUpdated"))
                    vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::NewContent));
                vt.OnActivate = [key, i]() { gJournalPress = {key, i, GetTickCount64() + 2000}; };
                vt.OnTooltip = JournalTooltip(panel);
            }
            GameList::AddRow(b, key, std::move(vt), i == active, 0);
        }
        b.PopContext();
    } else {
        // The expanded quest's tasks; Backspace (or the game's Esc) folds it back.
        const int zoomIndex = GameUI::FlashInt(panel, "itemSlider.zoomIndex");
        const std::string quest = QuestBlock(panel, zoomIndex);
        std::string questName = FlashText(panel, quest + ".ItemName.ItemText.text");
        const std::string questKey = prefix + "q" + std::to_string(GameUI::FlashInt(panel, quest + ".questID"));
        const int tasks = GameUI::FlashInt(panel, "subSlider.totalBlocks");
        const int taskActive = GameUI::FlashInt(panel, "subSlider.activeIndex");
        b.PushContext(questName.empty() ? category : questName);
        b.BeginStop("tasks");
        for (int j = 0; j < tasks && j < 1000; j++) {
            const std::string block = TaskBlock(panel, j);
            std::string label = FlashText(panel, block + ".ItemName.ItemText.text");
            if (label.empty())
                label = Vocab::UnnamedItem(j);
            NodeVtable vt;
            vt.Type = &ButtonType();
            vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
            vt.Announcements.back().Kind = AnnouncementKinds::Label;
            if (FlashVisible(panel, block + ".SubIcon"))
                vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Completed));
            vt.OnTooltip = JournalTooltip(panel);
            vt.OnSecondary = [panel]() { GameUI::FlashInvoke(panel, "journalOnPress"); };
            GameList::AddRow(b, questKey + "/task" + std::to_string(j), std::move(vt), j == taskActive, 0);
        }
        b.PopContext();
    }

    b.BeginStop("buttons");
    if (FlashVisible(panel, "markReadMC")) {
        const bool enabled = GameUI::FlashInt(panel, "m_nUpdatedMissions") + GameUI::FlashInt(panel, "m_nUpdatedAssignments") > 0;
        std::string label = ButtonText(panel, "markReadMC");
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label.empty() ? std::string("markReadMC") : label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        if (!enabled)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Unavailable));
        else
            vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "MarkAllViewed"); };
        b.AddItem(ControlId::Structural("journal/btn/markread"), std::move(vt));
    }
    if (!zoomed && !noEntries) {
        const int sortType = GameUI::FlashInt(panel, "SortType");
        for (const SortRadio& r : kSortRadios) {
            std::string label = ButtonText(panel, r.mc);
            if (label.empty())
                label = GameUI::StringRef(r.label);
            NodeVtable vt;
            vt.Type = &ButtonType();
            vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
            vt.Announcements.back().Kind = AnnouncementKinds::Label;
            if (r.sortType == sortType)
                vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Selected));
            vt.OnActivate = [panel, press = r.press]() { GameUI::FlashInvoke(panel, press); };
            b.AddItem(ControlId::Structural(std::string("journal/btn/") + r.mc), std::move(vt));
        }
    }
    {
        std::string label = ButtonText(panel, "ExitBtn");
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label.empty() ? std::string(Vocab::Back) : label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "exitOnPress"); };
        b.AddItem(ControlId::Structural("journal/btn/exit"), std::move(vt));
    }
    return b.Build();
}

void* ProbeJournal()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler("BioSFHandler_Journal");
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

std::string JournalName()
{
    std::string name = GameUI::StringRef(126261); // the pause wheel's "Journal" (lstPages[4].srLabel)
    return name.empty() ? Vocab::ScreenJournal : name;
}

// Arrows past the list's edge go to the movie, as on vanilla: Up/Down at an end (it stays put),
// Left/Right switch Missions / Assignments. Never from the buttons — those keys would move the
// quest cursor behind them.
void JournalEdge(GraphDir dir)
{
    if (gState.CurKey.StructuralKey.rfind("journal/btn/", 0) == 0)
        return;
    GameList::OnEdge(dir);
}

// ---- codex (BioSFHandler_DataCodex on GUI_SF_Journal.PC_Codex) ----
//
// docs/surfaces/codex.md. The journal's twin: two tabs (Primary / Secondary, bInPrimary), each a
// PCItemSlider of sections (itemSlider; AddSection gives blocks sectionID, sectionUpdated). An
// expanded section's pages are its subSlider (SetCodexPages: entryID, pageUpdated, ChapterText
// from the main menu's manual). Selecting a row (setActive) shows its text in detailMC, starts the
// entry's voice-over and marks a page read — so arrows must NOT select. Unlike the journal no keys
// are replayed: arrows only HOVER the row, through the block's own mouse handler (onRollOver: the
// slider's hover highlight and hover sound), and Enter clicks it (onPress: setActive, click sound);
// Enter on the already selected section opens it (CodexOnPress: QuestExpand). Every section row
// shows an expand toggle (ItemName.toggleShow); pages have none. An open section's pages slide in
// under it while every other section stays on screen, so the graph is that same tree in one list.
// Backspace (or Enter on the open header) folds it back.
// The text the pane shows is its own Tab stop, one node per paragraph — far too long for Space.
// The game binds Space to Mark All Viewed; Space is the navigator's, the button stays a stop.

constexpr int kSrCodex = 126260;         // the pause wheel's "Codex" (lstPages[5].srLabel)
constexpr int kSrMarkAllViewed = 163677; // the gamepad legend's X: "Mark All Entries Viewed"
constexpr int kSrBack = 103236;

// The slider's mouse handlers return early unless it is in mouse mode (the movie's onMouseMove
// sets that; its key listener clears it). Set the flag itself: useMouseInput(true) would also
// hover whatever block happens to be under the real mouse.
void CodexMouseMode(void* panel, const std::string& slider, bool on)
{
    GameUI::FlashSetBool(panel, slider + ".bUseMouseInput", on);
}

// Focus write-back: hover row i (the previous hover rolls out). Hovering the active row is silent.
// `other` is the other slider (sections / pages): a hover left there rolls out too.
void CodexHover(void* panel, const std::string& slider, int i, const std::string& other)
{
    if (GameUI::FlashAvailable(panel, other + ".hoverIndex")) {
        const int otherHovered = GameUI::FlashInt(panel, other + ".hoverIndex");
        if (otherHovered >= 0) {
            CodexMouseMode(panel, other, true);
            GameUI::FlashInvoke(panel, FlashElement(panel, other + ".blocks", otherHovered) + ".onRollOut");
        }
    }
    CodexMouseMode(panel, slider, true);
    const int hovered = GameUI::FlashInt(panel, slider + ".hoverIndex");
    if (hovered >= 0 && hovered != i)
        GameUI::FlashInvoke(panel, FlashElement(panel, slider + ".blocks", hovered) + ".onRollOut");
    GameUI::FlashInvoke(panel, FlashElement(panel, slider + ".blocks", i) + ".onRollOver");
}

// Enter: click row i — the slider makes it active, which shows it in the details pane.
void CodexClick(void* panel, const std::string& slider, int i)
{
    if (GameUI::FlashInt(panel, slider + ".activeIndex") == i)
        return;
    CodexMouseMode(panel, slider, true);
    GameUI::FlashInvoke(panel, FlashElement(panel, slider + ".blocks", i) + ".onPress");
}

// Expand / collapse the active section. Out of mouse mode first: expandCollapseItem ignores the
// call while the real mouse sits on the row's toggle.
void CodexToggleSection(void* panel)
{
    CodexMouseMode(panel, "itemSlider", false);
    GameUI::FlashInvoke(panel, "CodexOnPress");
}

// Close the open section. CodexOnPress acts on the ACTIVE section, which Enter may have moved to
// another one while this stayed open: click the open one first (as a mouse would). Focus goes
// to its header, since its pages are about to disappear.
void CodexCollapse(void* panel, const std::string& sectionKey)
{
    if (!GameUI::FlashBool(panel, "itemSlider.bZoomed"))
        return;
    CodexClick(panel, "itemSlider", GameUI::FlashInt(panel, "itemSlider.zoomIndex"));
    if (!GameUI::FlashBool(panel, "itemSlider.bZoomed"))
        return; // that click was a double click: it already closed
    CodexToggleSection(panel);
    gState.NextSuggestedMove = ControlId::Structural(sectionKey);
}

NodeVtable CodexRow(const std::string& label)
{
    NodeVtable vt;
    vt.Type = &ButtonType();
    vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
    vt.Announcements.back().Kind = AnnouncementKinds::Label;
    return vt;
}

std::unique_ptr<GraphRender> BuildCodex()
{
    void* panel = gScreen;
    const int total = GameUI::FlashInt(panel, "itemSlider.totalBlocks");
    if (total <= 0)
        return nullptr; // StartCodexList not run yet (it always makes at least one block)

    const bool primary = GameUI::FlashBool(panel, "bInPrimary");
    const bool zoomed = GameUI::FlashBool(panel, "itemSlider.bZoomed");
    const bool noEntries = GameUI::FlashBool(panel, "bNoRealEntries");
    const int active = GameUI::FlashInt(panel, "itemSlider.activeIndex");
    std::string category = GameUI::StringRef(GameUI::FlashInt(panel, primary ? "srPrimary" : "srSecondary"));
    if (category.empty())
        category = Vocab::ScreenCodex;
    const std::string prefix = std::string("codex/") + (primary ? "primary/" : "secondary/");

    static std::string sLastView;
    const std::string view = prefix + std::to_string(total) + (zoomed ? "/zoomed" : "");
    if (view != sLastView) {
        sLastView = view;
        LOG_INFO("Codex: %s, %d sections, active %d, zoomed %d, block 0 %s", prefix.c_str(), total, active, zoomed,
            GameUI::FlashAvailable(panel, QuestBlock(panel, 0)) ? "readable" : "NOT readable");
    }

    GraphBuilder b(&gState.Expanded);
    // One list, as the movie draws it: every section, and under the open one (zoomIndex) its pages
    // (subSlider), which push the sections below it down. Up/Down walk all of it.
    const int zoomIndex = zoomed ? GameUI::FlashInt(panel, "itemSlider.zoomIndex") : -1;
    b.PushContext(category);
    b.BeginStop("sections");
    for (int i = 0; i < total && i < 1000; i++) {
        const std::string block = QuestBlock(panel, i);
        std::string label = FlashText(panel, block + ".ItemName.ItemText.text");
        if (label.empty())
            label = Vocab::UnnamedItem(i);
        const std::string key = prefix + (noEntries ? std::string("none") : "s" + std::to_string(GameUI::FlashInt(panel, block + ".sectionID")));
        const bool open = i == zoomIndex;
        NodeVtable vt = CodexRow(label);
        if (!noEntries) {
            if (GameUI::FlashBool(panel, block + ".sectionUpdated"))
                vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::NewContent));
            if (!GameUI::FlashBool(panel, block + ".bDoNotExpand")) {
                // The row's expand toggle (pages have none).
                vt.Announcements.emplace_back(NodeAnnouncement::Static(open ? Vocab::Expanded : Vocab::Collapsed));
                if (open) {
                    vt.OnActivate = [panel, key]() { CodexCollapse(panel, key); };
                } else {
                    // Two steps, as a sighted player sees them: the first Enter selects the
                    // section (its one-line summary fills the text stop, unless another one is
                    // open), Enter on the selected section opens it (closing the open one).
                    vt.OnActivate = [panel, i]() {
                        if (GameUI::FlashInt(panel, "itemSlider.activeIndex") != i)
                            CodexClick(panel, "itemSlider", i);
                        else
                            CodexToggleSection(panel);
                    };
                }
            }
            gWriteBack[key] = [panel, i]() { CodexHover(panel, "itemSlider", i, "subSlider"); };
        }
        if (zoomed) {
            const std::string openKey = prefix + "s" + std::to_string(GameUI::FlashInt(panel, QuestBlock(panel, zoomIndex) + ".sectionID"));
            vt.OnSecondary = [panel, openKey]() { CodexCollapse(panel, openKey); };
        }
        if (i == active && !zoomed)
            b.SetStart(ControlId::Structural(key));
        b.AddItem(ControlId::Structural(key), std::move(vt));
        if (!open)
            continue;

        // The open section's pages; Backspace (or the game's Esc) folds it back.
        const int pages = GameUI::FlashInt(panel, "subSlider.totalBlocks");
        const int pageActive = GameUI::FlashInt(panel, "subSlider.activeIndex");
        b.PushContext(label);
        for (int j = 0; j < pages && j < 1000; j++) {
            const std::string page = TaskBlock(panel, j);
            std::string pageLabel = FlashText(panel, page + ".ItemName.ItemText.text");
            if (pageLabel.empty())
                pageLabel = Vocab::UnnamedItem(j);
            NodeVtable pv = CodexRow(pageLabel);
            const std::string chapter = FlashText(panel, page + ".ItemName.ChapterText.text"); // the manual only
            if (!chapter.empty())
                pv.Announcements.emplace_back(NodeAnnouncement::Static(chapter));
            if (GameUI::FlashBool(panel, page + ".pageUpdated"))
                pv.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::NewContent));
            pv.OnActivate = [panel, j]() { CodexClick(panel, "subSlider", j); };
            pv.OnSecondary = [panel, key]() { CodexCollapse(panel, key); };
            const std::string pageKey = key + "/p" + std::to_string(GameUI::FlashInt(panel, page + ".entryID"));
            gWriteBack[pageKey] = [panel, j]() { CodexHover(panel, "subSlider", j, "itemSlider"); };
            if (j == pageActive)
                b.SetStart(ControlId::Structural(pageKey));
            b.AddItem(ControlId::Structural(pageKey), std::move(pv));
        }
        b.PopContext();
    }
    b.PopContext();

    // What the details pane shows (the active section's summary or page's entry), one node per
    // paragraph (AddParagraphs). There is no title on screen: the script writes detailMC.Title,
    // which the LE movie does not have.
    if (!noEntries)
        AddParagraphs(b, "codex/text/", "text", FlashText(panel, "detailMC.Subject.Subject.text"));

    b.BeginStop("buttons");
    if (FlashVisible(panel, "markReadMC")) {
        const bool enabled = GameUI::FlashInt(panel, "m_nUpdatedPrimaries") + GameUI::FlashInt(panel, "m_nUpdatedSecondaries") > 0;
        std::string label = ButtonText(panel, "markReadMC");
        if (label.empty())
            label = GameUI::StringRef(kSrMarkAllViewed);
        NodeVtable vt = CodexRow(label.empty() ? std::string("markReadMC") : label);
        if (!enabled)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Unavailable));
        else
            vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "MarkAllReadonPress"); };
        b.AddItem(ControlId::Structural("codex/btn/markread"), std::move(vt));
    }
    {
        std::string label = ButtonText(panel, "ExitBtn");
        if (label.empty())
            label = GameUI::StringRef(kSrBack);
        NodeVtable vt = CodexRow(label.empty() ? std::string(Vocab::Back) : label);
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "exitOnPress"); };
        b.AddItem(ControlId::Structural("codex/btn/exit"), std::move(vt));
    }
    return b.Build();
}

void* ProbeCodex()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler("BioSFHandler_DataCodex");
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

std::string CodexName()
{
    std::string name = GameUI::StringRef(kSrCodex);
    return name.empty() ? Vocab::ScreenCodex : name;
}

// Left/Right off a section row switch Primary / Secondary through the movie's own functions
// (SwapMissionAssignment sound; they do nothing while a section is open). Up/Down at a list's end
// stay silent, as the slider does.
void CodexEdge(GraphDir dir)
{
    const std::string& key = gState.CurKey.StructuralKey;
    if (key.rfind("codex/primary/", 0) != 0 && key.rfind("codex/secondary/", 0) != 0)
        return;
    if (dir == GraphDir::Left)
        GameUI::FlashInvoke(gScreen, "SwitchToPrimary");
    else if (dir == GraphDir::Right)
        GameUI::FlashInvoke(gScreen, "SwitchToSecondary");
}

// ---- loot (BioSFHandler_Loot on GUI_SF_Loot.PC_Loot) ----
//
// docs/surfaces/loot.md. A container's or body's items: a PCItemSlider (itemSlider) whose blocks
// PopulateLootItem fills with the name / manufacturer / type and the omni-gel value
// (nSalvageValue). The movie's key listener moves the slider with Up/Down (replayed through
// GameList); there is no keyboard key for its two buttons, so they call the movie's own presses:
// Take All (takeAllOnPress: CloseLootGui, LootTakeAll sound — hidden while the inventory is too
// full, setItemsLeftToSalvage) and Reduce to omni-gel (salvageOnPress: acts on the ACTIVE item,
// asks Yes/No in a message box, then the handler rebuilds the list). Salvaging from a row waits
// until the game's cursor is on the item that was spoken.

constexpr int kSrRecoveredItems = 160951; // the box's baked title
constexpr int kSrOmniGel = 139614;
constexpr int kSrSalvage = 158740;        // "Reduce to omni-gel" (the salvage button's baked label)
constexpr int kSrValue = 161207;          // "Value:" (srValue)
constexpr int kSrTakeAll = 139615;        // srTakeAll

PendingPress gSalvagePress;

std::string LootBlock(void* panel, int i)
{
    return FlashElement(panel, "itemSlider.blocks", i);
}

std::string TextOr(const std::string& text, int stringRef)
{
    return text.empty() ? GameUI::StringRef(stringRef) : text;
}

std::unique_ptr<GraphRender> BuildLoot()
{
    void* panel = gScreen;
    const int total = GameUI::FlashInt(panel, "itemSlider.totalBlocks");
    if (total <= 0)
        return nullptr; // createList not run yet (an empty container closes without a list)
    const int active = GameUI::FlashInt(panel, "itemSlider.activeIndex");

    static std::string sLastView;
    const std::string view = std::to_string(total);
    if (view != sLastView) {
        sLastView = view;
        gSalvagePress = {};
        LOG_INFO("Loot: %d items, active %d, block 0 %s", total, active,
            GameUI::FlashAvailable(panel, LootBlock(panel, 0)) ? "readable" : "NOT readable");
    }

    // A deferred salvage: press once the game's cursor is on the item that was spoken.
    if (!gSalvagePress.key.empty()) {
        if (GetTickCount64() > gSalvagePress.until) {
            LOG_WARN("Loot: cursor never reached item %d (at %d) - salvage dropped", gSalvagePress.index, active);
            gSalvagePress = {};
        } else if (active == gSalvagePress.index && GameList::St().expectKey.empty()) {
            gSalvagePress = {};
            GameUI::FlashInvoke(panel, "salvageOnPress");
        }
    }

    const std::string valueTitle = GameUI::StringRef(kSrValue);
    const bool takeAllShown = FlashVisible(panel, "takeAllBtn");
    const bool salvageShown = FlashVisible(panel, "salvageBtn");

    GraphBuilder b(&gState.Expanded);
    GameList::Begin();
    b.PushContext(GameUI::StringRef(kSrRecoveredItems));
    b.BeginStop("items");
    for (int i = 0; i < total && i < 1000; i++) {
        const std::string block = LootBlock(panel, i);
        std::string label = FlashText(panel, block + ".ItemName.ItemText.text");
        if (label.empty())
            label = Vocab::UnnamedItem(i);
        const std::string key = "loot/item" + std::to_string(i);

        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        for (const char* field : {".ItemName.ItemType.text", ".ItemName.Manufacturer.text"}) {
            std::string text = FlashText(panel, block + field);
            if (!text.empty())
                vt.Announcements.emplace_back(NodeAnnouncement::Static(text));
        }
        // The movie shows the selected item's omni-gel value under the list.
        const int value = GameUI::FlashInt(panel, block + ".nSalvageValue");
        vt.Announcements.emplace_back(NodeAnnouncement::Static(valueTitle + " " + std::to_string(value)));
        if (salvageShown) // Backspace: reduce this item to omni-gel (the game confirms first)
            vt.OnSecondary = [key, i]() { gSalvagePress = {key, i, GetTickCount64() + 2000}; };
        GameList::AddRow(b, key, std::move(vt), i == active, 0);
    }
    b.PopContext();

    b.BeginStop("buttons");
    if (takeAllShown) {
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(TextOr(ButtonText(panel, "takeAllBtn"), kSrTakeAll)));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "takeAllOnPress"); };
        b.AddItem(ControlId::Structural("loot/btn/takeall"), std::move(vt));
    }
    if (salvageShown) {
        // Acts on the game's selected item — the row focused last — so name it.
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(TextOr(ButtonText(panel, "salvageBtn"), kSrSalvage)));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        if (active >= 0 && active < total) {
            std::string item = FlashText(panel, LootBlock(panel, active) + ".ItemName.ItemText.text");
            if (!item.empty())
                vt.Announcements.emplace_back(NodeAnnouncement::Static(item));
        }
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "salvageOnPress"); };
        b.AddItem(ControlId::Structural("loot/btn/salvage"), std::move(vt));
    }
    {
        const std::string gel = FlashText(panel, "LootBox.qtySalvage.text");
        if (!gel.empty()) {
            const std::string text = GameUI::StringRef(kSrOmniGel) + ": " + gel;
            b.AddLabel(ControlId::Structural("loot/omnigel"), [text]() -> std::string { return text; });
        }
    }
    return b.Build();
}

void* ProbeLoot()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler("BioSFHandler_Loot");
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

// The box's title is the list's context, spoken on landing.
std::string LootName()
{
    return {};
}

// Up/Down past the list's ends go to the movie (as on vanilla); never from the buttons.
void LootEdge(GraphDir dir)
{
    if (gState.CurKey.StructuralKey.rfind("loot/item", 0) != 0)
        return;
    if (dir == GraphDir::Up || dir == GraphDir::Down)
        GameList::OnEdge(dir);
}

// ---- Mod Settings Menu (LE1 Community Patch: ModHandler_ModSettingsMenu on GUI_MOD_ModSettingsMenu.ModMenu) ----
//
// docs/surfaces/mod-settings-menu.md. A stack of submenus, each one PCItemSlider list
// (itemSlider.blocks: left / center / right text, state 0 normal / 1 disabled / 2 green, a plus
// sign for "opens a submenu") and a right pane describing the ACTIVE row. The movie's key listener
// moves the slider on Up/Down (SaveLoadMove sound, ItemSelectedEx updates the pane) — replayed
// through GameList — and closes / pops a submenu on Esc (left to the game). Enter calls
// actionOnPress (the Action button's press: ActionButtonPressedEx on the ACTIVE row: open the
// submenu, or apply the setting and re-render), deferred until the game's cursor is on the row that
// was spoken. A toggle is two rows swapping in place, so rows are keyed by index within the title.

PendingPress gMsmPress;

std::unique_ptr<GraphRender> BuildModSettings()
{
    void* panel = gScreen;
    if (!GameUI::FlashBool(panel, "bInitted"))
        return nullptr; // initMenu not run yet
    const int total = GameUI::FlashInt(panel, "itemSlider.totalBlocks");
    const int active = GameUI::FlashInt(panel, "itemSlider.activeIndex");
    std::string title = FlashText(panel, "TitleTxt.text");
    const std::string prefix = "msm/" + title + "/";

    static std::string sLastView;
    if (prefix + std::to_string(total) != sLastView) {
        sLastView = prefix + std::to_string(total);
        gMsmPress = {};
        LOG_INFO("ModSettings: \"%s\", %d rows, active %d", title.c_str(), total, active);
    }

    if (!gMsmPress.key.empty()) {
        if (GetTickCount64() > gMsmPress.until) {
            LOG_WARN("ModSettings: cursor never reached row %d (at %d) — Enter dropped", gMsmPress.index, active);
            gMsmPress = {};
        } else if (active == gMsmPress.index && GameList::St().expectKey.empty()) {
            gMsmPress = {};
            GameUI::FlashInvoke(panel, "actionOnPress");
        }
    }

    GraphBuilder b(&gState.Expanded);
    GameList::Begin();
    b.PushContext(title.empty() ? Vocab::ScreenModSettings : title);
    b.BeginStop("list");
    for (int i = 0; i < total && i < 500; i++) {
        const std::string block = FlashElement(panel, "itemSlider.blocks", i);
        std::string label = FlashText(panel, block + ".LeftText.LeftTxt.text");
        const std::string center = FlashText(panel, block + ".CenterText.centerText.text");
        if (!center.empty())
            label += (label.empty() ? "" : ", ") + center;
        if (label.empty())
            label = Vocab::UnnamedItem(i);
        const std::string key = prefix + std::to_string(i);

        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.Announcements.emplace_back(NodeAnnouncement(
            [panel, block]() { return FlashText(panel, block + ".RightText.RightText.text"); }, /*live*/ true,
            AnnouncementKinds::Value));
        if (FlashVisible(panel, block + ".Plus"))
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Submenu));
        if (GameUI::FlashInt(panel, block + ".state") == 1)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Unavailable));
        if (const int sid = ModSettings::SettingAtRow(i); sid >= 0) {
            // One of LE1Access's own rows (src/le1/game/mod_settings_impl.inl): Enter steps it round,
            // Left/Right step it down/up; the menu re-renders with the new value.
            const auto id = Settings::Id(sid);
            auto change = [id](int dir, bool wrap) {
                Settings::Step(id, dir, wrap);
                ModSettings::Refresh();
                Speech::Speak(Settings::ValueText(id), /*interrupt*/ true);
            };
            vt.OnActivate = [change]() { change(+1, true); };
            vt.OnAdjust = [change](int sign, bool) { change(sign > 0 ? +1 : -1, false); };
        } else {
            vt.OnActivate = [key, i]() { gMsmPress = {key, i, GetTickCount64() + 2000}; };
        }
        vt.OnTooltip = [panel]() {
            if (!GameList::St().expectKey.empty())
                return; // the right pane still describes the previous row
            std::string text;
            AddField(text, panel, "", FlashText(panel, "rightPane.InputLocation.text"));
            AddField(text, panel, "", FlashText(panel, "rightPane.text"));
            if (!text.empty())
                Speech::Speak(text, /*interrupt*/ true);
        };
        GameList::AddRow(b, key, std::move(vt), i == active, 0);
    }
    if (total <= 0)
        b.AddLabel(ControlId::Structural(prefix + "empty"), []() -> std::string { return Vocab::EmptyList; });
    b.PopContext();
    return b.Build();
}

void* ProbeModSettings()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler("ModHandler_ModSettingsMenu");
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

// The title is the list's context, spoken on landing.
std::string ModSettingsName()
{
    return {};
}

} // namespace

const Recipe kLootRecipe{"loot", ProbeLoot, BuildLoot, LootName, LootEdge};
const Recipe kPauseMenuRecipe{"pause menu", ProbePauseMenu, BuildPauseMenu, PauseMenuName};
const Recipe kJournalRecipe{"journal", ProbeJournal, BuildJournal, JournalName, JournalEdge};
const Recipe kCodexRecipe{"codex", ProbeCodex, BuildCodex, CodexName, CodexEdge};
const Recipe kSaveLoadRecipe{"save/load", ProbeSaveLoad, BuildSaveLoad, SaveLoadName};
const Recipe kSelectCareerRecipe{"select career", ProbeSelectCareer, BuildSelectCareer, SelectCareerName};
const Recipe kModSettingsRecipe{"mod settings", ProbeModSettings, BuildModSettings, ModSettingsName, GameList::OnEdge};

} // namespace Recipes
} // namespace Navigator
