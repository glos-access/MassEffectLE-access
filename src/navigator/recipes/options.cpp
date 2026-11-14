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
#include "log.h"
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

    if (panelId == kPanelControls) {
        // Key bindings live in a PCItemSlider of DataBlocks — not mapped yet (docs/surfaces/options.md).
        b.AddLabel(ControlId::Structural(prefix + "todo"), []() -> std::string { return Vocab::NotYetReadable; });
        b.PopContext();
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

const Recipe kOptionsRecipe{"options", ProbeOptions, BuildOptions, OptionsName, GameList::OnEdge};

} // namespace Recipes
} // namespace Navigator
