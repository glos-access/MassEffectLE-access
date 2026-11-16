// Options (BioSFHandler_PCOptions on GUI_SF_Options.PCOptions) — docs/surfaces/options.md.
//
// The movie's own Key listener drives everything: MoveSelector for Up/Down, and each row's widget
// (PCDropdown / PCCheckBox / PCScrollBar) gets Left/Right/Enter through ProcessInput, with the
// vanilla sounds, dropdown panels and slider animation. The graph owns the keys and the speech;
// each move, adjust and Enter is replayed to the movie as the same key (GameList), and the build
// follows the movie's cursor, nSelectedEntry[panel], when it moves on its own.

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "input_arbiter.h"
#include "log.h"
#include "mod_keys.h"
#include "vocab.h"

#include <cstdio>
#include <memory>
#include <string>

namespace Navigator {
namespace Recipes {
namespace {

constexpr int kPanelMain = 0;
constexpr int kPanelControls = 5;

// One settings sub-panel: its row container and the widget object behind each row, in
// MasterItemsList order (the movie's own arrays, frame_1/DoAction.as).
struct OptionsPanel {
    int id;
    const char* container;
    const char* items[9]; // null-terminated / null = a plain row (no widget)
    int count;            // MasterItemsList[id].length — the Default/Apply/Back indices follow it
};

constexpr OptionsPanel kPanels[] = {
    {1, "graphicOptions",
        {"DDResolution", "DDWinMode", "DDMultiMonitor", "CheckShadowDetail", "CheckShaderBlur",
            "CheckWaitVSync", "DDUncappedFramerate", "CheckShaderFilm", "CheckAntiAliasing"},
        10},
    // LE1 Community Patch (GUI_SF_Options_Persistent): "Mod controlled game settings" — the FOV
    // slider; Option02-04 stay hidden and ModItems holds only the slider.
    {7, "modOptions", {"SliderMods01"}, 1},
    {2,"calibrationOptions", {"SliderBrightness", "CheckHDREnable", "SliderHDRContrast", "SliderHDRBrightness"}, 4},
    {3, "soundOptions", {"SliderVolumeVoice", "SliderVolumeFX", "SliderVolumeMusic"}, 3},
    {4, "inputOptions",
        {"CheckInvertYAxis", "SliderMouseSense", "MakoSteering", "DDThumbSense", "DDStickConfig", "DDShootConfig"}, 6},
    {6, "gameplayOptions",
        {"DDCombatDiff", "DDAutoLevelUp", "DDLevelScaling", "DDSquadPowerUse", "CheckCaptions", "CheckAutoSave",
            "CheckTutTutorials", nullptr, nullptr},
        9},
};
// Graphics has a 10th widget the fixed array above can't hold.
const char* WidgetFor(const OptionsPanel& p, int row)
{
    if (p.id == 1 && row == 9)
        return "CheckAmbientOcclusion";
    return row < 9 ? p.items[row] : nullptr;
}

const OptionsPanel* PanelById(int id)
{
    for (const OptionsPanel& p : kPanels)
        if (p.id == id)
            return &p;
    return nullptr;
}

std::string RowPath(const OptionsPanel& p, int row)
{
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s.Option%02d", p.container, row + 1);
    return buf;
}

// ---- control types (the role words) ----

const ControlType& MakeType(const char* key, const char* role)
{
    // Leaked on purpose: types outlive every render (spec §3.3), and there are three.
    auto* type = new ControlType{key,
        {AnnouncementKinds::Label, AnnouncementKinds::Role, AnnouncementKinds::Value, "description"},
        [role]() {
            return std::vector<NodeAnnouncement>{
                NodeAnnouncement([role]() { return std::string(role); }, false, AnnouncementKinds::Role)};
        }};
    return *type;
}

const ControlType& DropdownType()
{
    static const ControlType& t = MakeType("dropdown", Vocab::RoleDropdown);
    return t;
}
const ControlType& CheckBoxType()
{
    static const ControlType& t = MakeType("checkbox", Vocab::RoleCheckBox);
    return t;
}
const ControlType& SliderType()
{
    static const ControlType& t = MakeType("slider", Vocab::RoleSlider);
    return t;
}

constexpr const char* kStoryPath = "infoBoxMC.storyBoxMC.subStoryBoxMC.textBoxSlider.textBox.text";

struct RowNode {
    std::string label;
    std::string clickHandler; // a mouse-only button: Enter calls this (e.g. "BackBtn.onPress")
    const ControlType* type = nullptr;
    std::string valuePath; // read live, so a Left/Right change speaks
    bool current = false;  // the game's cursor is on it — it carries the description
};

void AddRow(GraphBuilder& b, void* panel, const std::string& key, const RowNode& row)
{
    NodeVtable vt;
    vt.Type = row.type ? row.type : &ButtonType();
    vt.Announcements.emplace_back(NodeAnnouncement::Static(row.label));
    vt.Announcements.back().Kind = AnnouncementKinds::Label;
    if (!row.valuePath.empty())
        vt.Announcements.emplace_back(NodeAnnouncement(
            [panel, path = row.valuePath]() { return FlashText(panel, path); }, /*live*/ true,
            AnnouncementKinds::Value));
    if (row.current) {
        // The movie's story box describes its selected row (DoHighlight → SetStoryBox).
        vt.Announcements.emplace_back(NodeAnnouncement(
            [panel]() { return FlashText(panel, kStoryPath); }, false, "description"));
    }
    // Every row takes Enter (submenu, open dropdown, toggle, button press); widgets take Left/Right.
    vt.OnTooltip = GameList::DescriptionTooltip(panel, kStoryPath); // Space: hear it again
    unsigned flags = GameList::kActivate | (row.valuePath.empty() ? 0u : GameList::kAdjust);
    if (!row.clickHandler.empty()) {
        // What a mouse click runs: the button's own sound, apply/close logic and animation.
        vt.OnActivate = [panel, handler = row.clickHandler]() { GameUI::FlashInvoke(panel, handler); };
        flags = GameList::kDetached;
        vt.OnTooltip = nullptr; // the story box describes the game's row, not this button
    }
    GameList::AddRow(b, key, std::move(vt), row.current, flags);
}

// The three buttons under every list: indices count, count+1, count+2 of nSelectedEntry. The
// keyboard cursor reaches them only on some pages (hidden rows in between bounce it back — the
// gameplay page never gets there), so they are pressed through their click handlers instead.
void AddButtons(GraphBuilder& b, void* panel, const std::string& prefix, int count, int selected)
{
    struct Btn {
        const char* mc;
        int offset;
    };
    // Apply and Accept share an index; the movie shows one of them (Accept in character creation).
    const Btn btns[] = {{"defaultBTN", 0}, {"applyBTN", 1}, {"acceptBTN", 1}, {"BackBtn", 2}};
    for (const Btn& btn : btns) {
        if (!FlashVisible(panel, btn.mc))
            continue;
        std::string label = FlashText(panel, std::string(btn.mc) + ".textMC.textBox.text");
        if (label.empty())
            label = std::string(btn.mc) == "BackBtn" ? Vocab::Back : Vocab::UnnamedItem(count + btn.offset);
        RowNode row;
        row.label = label;
        row.current = (selected == count + btn.offset);
        row.clickHandler = std::string(btn.mc) + ".onPress";
        AddRow(b, panel, prefix + "btn/" + std::to_string(btn.offset), row);
    }
}

// An open dropdown owns the cursor and every key: its options are the whole list until it closes.
void BuildOpenDropdown(GraphBuilder& b, void* panel, const std::string& prefix, const std::string& dd,
    const std::string& rowLabel)
{
    const int count = GameUI::FlashInt(panel, dd + ".a_OptionsList.length");
    const int highlighted = GameUI::FlashInt(panel, dd + ".num_HighlightedOption");
    b.PushContext(rowLabel, Vocab::RoleDropdown);
    for (int i = 0; i < count && i < 64; i++) {
        std::string label = FlashText(panel, FlashElement(panel, dd + ".a_mc_Options", i) + ".optionText.textBox.text");
        if (label.empty())
            label = FlashText(panel, FlashElement(panel, dd + ".a_OptionsList", i));
        if (label.empty())
            label = Vocab::UnnamedItem(i);
        RowNode row;
        row.label = label;
        row.current = (i == highlighted);
        AddRow(b, panel, prefix + "dd/" + std::to_string(i), row);
    }
    b.PopContext();
}

// ---- the key bindings page (5) ----
//
// A PCItemSlider of DataBlocks, MasterItemsList[5] (AddControlHeader / AddControl, AS:1173-1320):
// header blocks (bIsHeader) and action blocks with two key buttons, primaryCustom and
// secondaryCustom, each showing its key in `.input.text`. Up/Down move the movie's cursor
// (KeyboardHighlightControl), so rows are GameList rows. The blocks have no IsEnabled, so the
// movie's key listener never hands them Left/Right/Enter: in vanilla a key is rebound only by
// CLICKING its button. We do the same — Enter calls the slot's onPress (DoClickBinding: its sound,
// its "selected" animation, fscommand SetBinding → CaptureNewBinding). The game then takes the
// next key released (native 0x140a8b820): Escape cancels, a key bound elsewhere raises the
// ConfirmKeybindOverwrite message box, a fixed key says CannotBindConstantKey in the story box
// and keeps waiting; either end calls ReleaseControlsClickWall. While mc_ClickWall shows, every
// key goes to the game (Recipe::KeysToGame).

constexpr const char* kClickWall = "mc_ClickWall";

int gSlot = 0; // which key of the focused action Enter rebinds: 0 primary, 1 secondary (ours)

// A rebind we started: what to say when the game is done with it.
struct Capture {
    bool pending = false;
    std::string block; // its DataBlock path
    int slot = 0;
    std::string keyBefore;   // the slot's key before the click (DoClickBinding blanks it)
    std::string storyBefore; // the story box then; the game writes its verdict there
};
Capture gCapture;

std::string SlotPath(const std::string& block, int slot)
{
    return block + (slot == 0 ? ".primaryCustom" : ".secondaryCustom");
}

std::string SlotKey(void* panel, const std::string& block, int slot)
{
    return FlashText(panel, SlotPath(block, slot) + ".input.text");
}

bool Capturing(void* panel)
{
    return FlashVisible(panel, kClickWall);
}

// "key 1: W" — or, while the game waits on this very slot, what to do.
std::string SlotText(void* panel, const std::string& block, int slot)
{
    if (gCapture.pending && gCapture.block == block && gCapture.slot == slot && Capturing(panel))
        return Vocab::KeySlot(slot, Vocab::KeyWaiting);
    std::string key = SlotKey(panel, block, slot);
    return Vocab::KeySlot(slot, key.empty() ? std::string(Vocab::KeyNotBound) : key);
}

const ControlType& BindingType()
{
    static const ControlType& t = MakeType("binding", "");
    return t;
}

// The game's verdict on a rebind is its story-box line (KeyHasBeenBound / KeyHasBeenUnbound /
// CannotBindConstantKey). Speak it when it appears; at the end of a capture, also when it is the
// same line as last time but the key did change (a second bind in a row). A cancel changes
// neither and says nothing — the slot's key, back on screen, is spoken by its live part.
void WatchCapture(void* panel)
{
    if (!gCapture.pending)
        return;
    const std::string story = FlashText(panel, kStoryPath);
    const bool capturing = Capturing(panel);
    const bool changed = story != gCapture.storyBefore;
    if (capturing) {
        if (changed && !story.empty())
            Speech::Speak(story); // "cannot bind" — still waiting
        gCapture.storyBefore = story;
        return;
    }
    if (!story.empty() && (changed || SlotKey(panel, gCapture.block, gCapture.slot) != gCapture.keyBefore))
        Speech::Speak(story);
    gCapture.pending = false;
}

// ---- the mod's own keys (mod_keys.h): a group of our rows after the game's ----
//
// The game's capture can't take them (it binds game aliases), so they use the arbiter's: Enter
// arms InputArbiter::BeginCapture, the next key-down with its modifiers is the answer — Escape
// cancels, Backspace clears, anything else binds (a key another mod action had is taken from it).

struct ModCapture {
    bool active = false;
    ModKeys::Action action = ModKeys::Action::Count;
};
ModCapture gModCapture;

std::string ModKeyText(ModKeys::Action action)
{
    if (gModCapture.active && gModCapture.action == action)
        return Vocab::ModKeyWaiting;
    const std::string text = ModKeys::ChordText(ModKeys::Get(action));
    return text.empty() ? std::string(Vocab::KeyNotBound) : text;
}

void CancelModCapture()
{
    if (gModCapture.active)
        InputArbiter::CancelCapture();
    gModCapture = {};
}

// From every build of the page: the answer, once the player has given it.
void WatchModCapture()
{
    uint16_t chord = 0;
    if (!gModCapture.active || !InputArbiter::TakeCapture(chord))
        return;
    const ModKeys::Action action = gModCapture.action;
    gModCapture = {};
    const uint8_t vk = InputArbiter::ChordVk(chord);
    const bool plain = InputArbiter::ChordMods(chord) == InputArbiter::ModNone;
    if (plain && vk == VK_ESCAPE)
        return; // the row's live part says the old key again
    ModKeys::Action displaced = ModKeys::Action::Count;
    ModKeys::Set(action, plain && vk == VK_BACK ? 0 : chord, displaced);
    if (displaced != ModKeys::Action::Count)
        Speech::Speak(Vocab::ModKeyDisplaced(ModKeys::Name(displaced)));
}

void BuildModKeys(GraphBuilder& b, const std::string& prefix)
{
    WatchModCapture();
    b.SetRegion("modkeys");
    b.PushContext(Vocab::ModKeysGroup);
    for (int i = 0; i < ModKeys::kCount; i++) {
        const auto action = static_cast<ModKeys::Action>(i);
        NodeVtable vt;
        vt.Type = &BindingType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(ModKeys::Name(action)));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.Announcements.emplace_back(
            NodeAnnouncement([action]() { return ModKeyText(action); }, /*live*/ true, AnnouncementKinds::Value));
        vt.OnActivate = [action]() {
            if (gModCapture.active)
                return;
            gModCapture = {true, action};
            InputArbiter::BeginCapture();
        };
        GameList::AddRow(b, prefix + "mod/" + std::to_string(i), std::move(vt), false, GameList::kOffList);
    }
    NodeVtable reset;
    reset.Type = &ButtonType();
    reset.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::ModKeysReset));
    reset.Announcements.back().Kind = AnnouncementKinds::Label;
    reset.OnActivate = []() {
        CancelModCapture();
        ModKeys::ResetAll();
        Speech::Speak(Vocab::ModKeysResetDone, /*interrupt*/ true);
    };
    GameList::AddRow(b, prefix + "mod/reset", std::move(reset), false, GameList::kOffList);
    b.PopContext();
}

// Rows for every block, in the movie's order; returns the block count (the buttons' base index).
// The page is one list (one stop: arrows walk it in the game's order); each heading opens a group
// — a region named by the heading, which is not a row of its own. Ctrl+Up/Down jump between groups.
int BuildControls(GraphBuilder& b, void* panel, const std::string& prefix, int selected)
{
    const std::string blocks = FlashElement(panel, "MasterItemsList", kPanelControls);
    const int count = GameUI::FlashInt(panel, blocks + ".length");
    WatchCapture(panel);
    bool inGroup = false;
    b.BeginStop("controls");
    b.SetRegion("group/start"); // rows before the first heading, if any
    for (int i = 0; i < count && i < 256; i++) {
        const std::string block = FlashElement(panel, blocks, i);
        std::string label = FlashText(panel, block + ".ItemName.ItemText.text");
        if (label.empty())
            label = Vocab::UnnamedItem(i);
        if (GameUI::FlashBool(panel, block + ".bIsHeader")) {
            if (inGroup)
                b.PopContext();
            b.SetRegion("group/" + std::to_string(i));
            b.PushContext(label, Vocab::RoleHeading);
            inGroup = true;
            GameList::SkipRow(i == selected);
            continue;
        }
        const std::string key = prefix + std::to_string(i);
        NodeVtable vt;
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.Type = &BindingType();
        // The slot Enter acts on, live: Left/Right and the game's new key are spoken as they change.
        vt.Announcements.emplace_back(NodeAnnouncement(
            [panel, block]() { return SlotText(panel, block, gSlot); }, /*live*/ true, AnnouncementKinds::Value));
        vt.Announcements.emplace_back(NodeAnnouncement(
            [panel, block]() { return SlotText(panel, block, 1 - gSlot); }, false, "other"));
        vt.OnAdjust = [panel, block](int sign, bool) {
            const int slot = sign > 0 ? 1 : 0;
            if (slot == gSlot) // already there: say it again rather than nothing
                Speech::Speak(SlotText(panel, block, slot), /*interrupt*/ true);
            gSlot = slot; // otherwise the live part speaks the change
        };
        vt.OnActivate = [panel, block]() {
            if (Capturing(panel))
                return;
            gCapture = {true, block, gSlot, SlotKey(panel, block, gSlot), FlashText(panel, kStoryPath)};
            GameUI::FlashInvoke(panel, SlotPath(block, gSlot) + ".onPress");
        };
        GameList::AddRow(b, key, std::move(vt), i == selected, GameList::kActivate);
    }
    if (inGroup)
        b.PopContext();
    BuildModKeys(b, prefix);
    return count;
}

bool OptionsKeysToGame()
{
    void* panel = gScreen;
    return panel && GameUI::FlashInt(panel, "nCurrentPanelID") == kPanelControls && Capturing(panel);
}

// The controls page's first row sits under a heading the graph does not show: an Up handed to the
// game there would move its cursor onto that heading (with a move sound) — keep the edge silent.
// Elsewhere the game answers as vanilla.
void OptionsOnEdge(GraphDir dir)
{
    if (gScreen && GameUI::FlashInt(gScreen, "nCurrentPanelID") == kPanelControls)
        return;
    GameList::OnEdge(dir);
}

std::unique_ptr<GraphRender> BuildOptions()
{
    void* panel = gScreen;
    const int panelId = GameUI::FlashInt(panel, "nCurrentPanelID");
    const int selected = GameUI::FlashInt(panel, FlashElement(panel, "nSelectedEntry", panelId));
    const std::string prefix = "opt/" + std::to_string(panelId) + "/";

    static int sLoggedPanel = -1;
    if (panelId != sLoggedPanel) {
        sLoggedPanel = panelId;
        LOG_INFO("Options: panel %d, selected %d, title \"%s\"", panelId, selected,
            GameUI::FlashString(panel, "title.titleInfo.infoTextTop.text").c_str());
    }

    GraphBuilder b(&gState.Expanded);
    GameList::Begin();

    if (panelId == kPanelMain) {
        // MenuOptionStrings: 7 in vanilla, 8 with LE1 Community Patch (Mods page before Quit).
        int mainCount = GameUI::FlashInt(panel, "MenuOptionStrings.length");
        if (mainCount <= 0 || mainCount > 16)
            mainCount = 7;
        for (int i = 0; i < mainCount; i++) {
            const std::string mc = "mainList.textMC" + std::to_string(i);
            if (!FlashVisible(panel, mc))
                continue;
            RowNode row;
            row.label = FlashText(panel, mc + ".textBox.Text.text");
            if (row.label.empty())
                continue;
            row.current = (i == selected);
            AddRow(b, panel, prefix + std::to_string(i), row);
        }
        AddButtons(b, panel, prefix, mainCount, selected);
        return b.Build();
    }

    std::string title = FlashText(panel, "title.titleInfo.infoTextTop.text");
    b.PushContext(title.empty() ? Vocab::ScreenOptions : title);

    if (panelId != kPanelControls) {
        gCapture = {};
        CancelModCapture();
    }
    if (panelId == kPanelControls) {
        const int count = BuildControls(b, panel, prefix, selected);
        b.PopContext();
        b.SetRegion("buttons");
        AddButtons(b, panel, prefix, count, selected);
        return b.Build();
    }

    const OptionsPanel* p = PanelById(panelId);
    if (!p) {
        b.PopContext();
        return nullptr; // between panels (ActivateSubMenu mid-flight)
    }

    if (const char* w = (selected >= 0 && selected < p->count) ? WidgetFor(*p, selected) : nullptr) {
        const std::string dd = w;
        if (dd.rfind("DD", 0) == 0 && GameUI::FlashBool(panel, dd + ".bActive")) {
            BuildOpenDropdown(b, panel, prefix, dd, FlashText(panel, RowPath(*p, selected) + ".textBox.Text.text"));
            b.PopContext();
            return b.Build();
        }
    }

    for (int i = 0; i < p->count; i++) {
        const std::string rowMc = RowPath(*p, i);
        if (!FlashVisible(panel, rowMc))
            continue;
        RowNode row;
        row.label = FlashText(panel, rowMc + ".textBox.Text.text");
        if (row.label.empty())
            continue;
        const char* widget = WidgetFor(*p, i);
        const std::string w = widget ? widget : "";
        if (w.rfind("DD", 0) == 0) {
            row.type = &DropdownType();
            row.valuePath = rowMc + ".dropDown.optionSelectedText.textBox.text";
        } else if (w.rfind("Slider", 0) == 0) {
            row.type = &SliderType();
            row.valuePath = rowMc + ".Slider.TextHilight.value.text";
        } else if (!w.empty()) {
            row.type = &CheckBoxType();
            row.valuePath = rowMc + ".optionMC.optionText.text";
        }
        row.current = (i == selected);
        AddRow(b, panel, prefix + std::to_string(i), row);
    }
    b.PopContext();
    AddButtons(b, panel, prefix, p->count, selected);
    return b.Build();
}

void* ProbeOptions()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler("BioSFHandler_PCOptions");
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

std::string OptionsName()
{
    return Vocab::ScreenOptions;
}

} // namespace

const Recipe kOptionsRecipe{"options", ProbeOptions, BuildOptions, OptionsName, OptionsOnEdge, false, true, false,
    /*KeysToGame*/ OptionsKeysToGame};

} // namespace Recipes
} // namespace Navigator
