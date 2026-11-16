// Inventory (the pause wheel's Equipment page): GUI_SF_Inventory.PCInventory, driven by
// BioSFHandler_PCInventory and, in its Upgrades mode, BioSFHandler_XMods on the same panel.
// docs/surfaces/inventory.md has the map.
//
// Layout (Equipment mode, guiMode 0): stop 1 = the item list of the current slot (itemSlider, a
// PCItemSlider): name, type, manufacturer, the three stat numbers with "higher" / "lower" where the
// movie colours the bar against the equipped item, greyed (cannot equip) and junk marks. Up/Down
// are replayed to the movie (GameList), Left/Right go to the movie too and change the slot exactly
// as vanilla (MoveSelectedSlot: InvSlotChange sound, the new list). Enter = the movie's Enter
// (equipOnPress: the equip animation and sound, the "transfer upgrades?" message box first when
// the old item has upgrades), Backspace = salvage the row (salvageOnPress, after the game's cursor
// is on it: the Yes / No / Convert all junk message box), Space = the details pane (description,
// manufacturer, installed upgrades). Stop 2 = the equipped item (same fields; Space = its details).
// Stop 3 = the slot tabs (Enter = the slot's own click), stop 4 = the squad member tabs (Enter =
// selectCharNOnPress), stop 5 = the buttons (Upgrades, Sort, Equip, Omni-gel, Exit) and the
// resources box (credits, medi-gel, grenades, omni-gel).
//
// Upgrades mode (guiMode 1, ShowMods): the list is the upgrades that fit the selected upgrade
// slot plus "[empty]" (uninstall) at the end; Enter = EquipXMod (installs and returns to
// Equipment), Left/Right = the previous / next upgrade slot; the slot tabs are the upgrade slots;
// the buttons are Uninstall Upgrade, Confirm and Exit (CloseMods), Omni-gel and Sort. Esc is the
// game's own (CloseMods / CloseIGG) in both modes.

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "log.h"
#include "speech.h"
#include "vocab.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Navigator {
namespace Recipes {
namespace {

constexpr const char* kHandler = "BioSFHandler_PCInventory";
constexpr int kModeEquipment = 0, kModeUpgrades = 1; // the movie's guiMode
constexpr int kDisabledFrame = 31;                   // nDisabledFrame: a button's "disabled" frame

constexpr int kSrEquip = 112267;
constexpr int kSrOmniGel = 139614; // strSalvage: the salvage button
constexpr int kSrUpgrades = 151386;
constexpr int kSrExit = 103236;
constexpr int kSrUninstall = 165760;
constexpr int kSrConfirmExit = 165762;
constexpr int kSrSort = 184385;     // "Sort: "
constexpr int kSrEquipped = 151387; // "Equipped Item"
// The resource box shows icons, not words; these name them (credits: GameUI::CreditsLabel).
constexpr int kSrMediGel = 171472, kSrGrenades = 169892, kSrOmniGelRes = 171473;

constexpr const char* kSlots = "ArrowSwitch.sideList.Slot"; // + 1..8
constexpr const char* kEquipped = "equippedItemObject";
constexpr const char* kResources = "ArrowSwitch.resourceMC.subResourceMC.";

// A salvage waiting for the game's list cursor to reach the row it was asked on.
struct PendingPress {
    std::string key;
    int index = -1;
    uint64_t until = 0;
};
PendingPress gSalvage;

// The line spoken after a junk toggle (NodeVtable::StateText), set by the action itself.
std::string gResult;

// An upgrade slot of the equipped item that was opened (1-based; 0 = none). Upgrades opens on
// slot 1 (Mod1OnPress); the build then clicks this slot's tab once the tabs are there. Not
// Mod2/3OnPress: ShowMods(n) only tells the handler the slot when n differs from the equipment
// tab index the movie still holds, so it could list slot 1's upgrades under slot n's tab.
struct PendingSlot {
    int slot = 0;
    uint64_t until = 0;
};
PendingSlot gOpenSlot;

NodeVtable Button(const std::string& label)
{
    NodeVtable vt;
    vt.Type = &ButtonType();
    vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
    vt.Announcements.back().Kind = AnnouncementKinds::Label;
    return vt;
}

void AddState(NodeVtable& vt, const std::string& text)
{
    if (!text.empty())
        vt.Announcements.emplace_back(NodeAnnouncement::Static(text));
}

std::function<void()> Speak(std::string text)
{
    return [text = std::move(text)]() {
        if (!text.empty())
            Speech::Speak(text, /*interrupt*/ true);
    };
}

std::string Join(const std::string& a, const std::string& b, const char* sep = ". ")
{
    if (a.empty())
        return b;
    if (b.empty())
        return a;
    return a + sep + b;
}

std::string TextOr(const std::string& text, int stringRef)
{
    return text.empty() ? GameUI::StringRef(stringRef) : text;
}

std::string ButtonLabel(void* panel, const std::string& mc, int fallback)
{
    for (const char* field : {".textMC.textBox.text", ".textBox.text", ".text"}) {
        std::string label = FlashText(panel, mc + field);
        if (!label.empty())
            return label;
    }
    return GameUI::StringRef(fallback);
}

bool ButtonEnabled(void* panel, const std::string& mc)
{
    return GameUI::FlashInt(panel, mc + "._currentframe") != kDisabledFrame;
}

std::string Block(void* panel, int i)
{
    return FlashElement(panel, "itemSlider.blocks", i);
}

// SetItemCurrentStats: the first number with one decimal (Math.round(x * 10) / 10), the others
// rounded to whole numbers.
std::string StatNumber(float value, bool decimal)
{
    char buf[32];
    if (decimal) {
        const float r = std::round(value * 10.0f) / 10.0f;
        std::snprintf(buf, sizeof buf, "%.1f", r);
        std::string s = buf;
        if (s.size() > 2 && s.compare(s.size() - 2, 2, ".0") == 0)
            s.resize(s.size() - 2);
        return s;
    }
    std::snprintf(buf, sizeof buf, "%ld", std::lround(value));
    return buf;
}

// The three stat bars of an item: "<label> <number>", plus "higher" / "lower" where the movie
// colours the bar against the equipped item (SetItemCompareColor compares the absolutes).
// `names` / `values` are the movie's field prefixes, numbered 1..3.
std::string Stats(void* panel, const std::string& obj, const char* names, const char* values, bool compare)
{
    std::string out;
    for (int k = 1; k <= 3; k++) {
        const std::string label = FlashText(panel, obj + "." + names + std::to_string(k));
        if (label.empty())
            continue;
        const float value = GameUI::FlashFloat(panel, obj + "." + values + std::to_string(k));
        std::string part = label + " " + StatNumber(value, k == 1);
        if (compare) {
            const float equipped = GameUI::FlashFloat(panel, std::string(kEquipped) + ".StatAbsolute" + std::to_string(k));
            if (value > equipped)
                part += " " + std::string(Vocab::StatHigher);
            else if (value < equipped)
                part += " " + std::string(Vocab::StatLower);
        }
        out = Join(out, part, ", ");
    }
    return out;
}

// The details pane (SetItemDetails): installed upgrades (a slot that is not empty and has an
// icon), the manufacturer's text, the item's.
std::string Details(void* panel, const std::string& desc, const std::string& manufacturer,
    const std::string& modInfo, const std::string& modEmpty, const std::string& modIcon)
{
    std::string out = Join(FlashText(panel, desc), FlashText(panel, manufacturer));
    for (int i = 0; i < 4; i++) {
        if (GameUI::FlashInt(panel, modEmpty + std::to_string(i)) != 0
            || GameUI::FlashInt(panel, modIcon + std::to_string(i)) == 0)
            continue;
        out = Join(out, FlashText(panel, modInfo + std::to_string(i)));
    }
    return out;
}

// The upgrade slot icons on the item card (SetXModIcons): slot 0 is the manufacturer logo, slots
// 1..3 show the installed upgrade's icon or an empty-slot icon (BioSFHandler_Inventory
// PopulateEquippedItem: isEmpty 0 = installed; icon 0 = no such slot). "Upgrades 1 of 2", or
// nothing for an item without upgrade slots.
std::string UpgradeSlots(void* panel, const std::string& modIcon, const std::string& modEmpty)
{
    int slots = 0, filled = 0;
    for (int i = 1; i < 4; i++) {
        if (GameUI::FlashInt(panel, modIcon + std::to_string(i)) <= 0)
            continue;
        slots++;
        const std::string empty = modEmpty + std::to_string(i);
        if (GameUI::FlashAvailable(panel, empty) && GameUI::FlashInt(panel, empty) == 0)
            filled++;
    }
    return slots > 0 ? Vocab::UpgradeSlots(GameUI::StringRef(kSrUpgrades), filled, slots) : std::string();
}

bool EquippedShown(void* panel)
{
    return FlashVisible(panel, "ArrowSwitch.CharacterInfo.scrollMC");
}

std::string EquippedName(void* panel)
{
    return EquippedShown(panel) ? FlashText(panel, std::string(kEquipped) + ".ItemName") : std::string();
}

std::string EquippedTitle(void* panel)
{
    return TextOr(FlashText(panel, "ArrowSwitch.textE.textBox.text"), kSrEquipped);
}

// "Sort: Level ▼" — the arrows are the sort direction (SetupSortTextfield).
std::string SortLabel(void* panel)
{
    std::string text = FlashText(panel, "ArrowSwitch.Filter.textMC.textBox.text");
    if (!text.empty() && text[0] == '$') { // constSortString was concatenated untranslated
        size_t n = 1;
        while (n < text.size() && text[n] >= '0' && text[n] <= '9')
            n++;
        text = GameUI::StringRef(kSrSort) + text.substr(n);
    }
    auto replace = [&text](const char* glyph, const char* word) {
        const size_t at = text.find(glyph);
        if (at != std::string::npos)
            text = text.substr(0, at) + ", " + word;
    };
    replace(" \xE2\x96\xBC", Vocab::SortDescending); // ▼
    replace(" \xE2\x96\xB2", Vocab::SortAscending);  // ▲
    return text.empty() ? GameUI::StringRef(kSrSort) : text;
}

// ---- stops ----

void AddList(GraphBuilder& b, void* panel, int mode, const std::string& prefix, const std::string& context)
{
    const int total = GameUI::FlashInt(panel, "itemSlider.totalBlocks");
    const int active = GameUI::FlashInt(panel, "itemSlider.activeIndex");
    const bool compare = mode == kModeEquipment && EquippedShown(panel);

    b.PushContext(context);
    b.BeginStop("list");
    for (int i = 0; i < total && i < 1000; i++) {
        const std::string block = Block(panel, i);
        const std::string key = prefix + "i" + std::to_string(i);
        std::string label = FlashText(panel, block + ".ItemName.ItemText.text");
        if (label.empty())
            label = Vocab::UnnamedItem(i);
        NodeVtable vt = Button(label);
        AddState(vt, FlashText(panel, block + (mode == kModeEquipment ? ".ItemName.DescriptionText.text" : ".ItemType.ItemTXT.text")));
        if (mode == kModeEquipment) {
            AddState(vt, FlashText(panel, block + ".oManufacturer"));
            AddState(vt, Stats(panel, block, "itemStatName", "itemStatAbsolute", compare));
            // The highlighted row's card (ShopInfo) shows its upgrade slot icons.
            AddState(vt, UpgradeSlots(panel, block + ".itemXModIconIndexArray.", block + ".itemXModIsEmptyArray."));
            // Greyed rows (grayNormal): the class can't use it.
            if (GameUI::FlashAvailable(panel, block + ".isEquippable") && GameUI::FlashInt(panel, block + ".isEquippable") == 0)
                AddState(vt, Vocab::NotEquippable);
            vt.OnTooltip = Speak(Details(panel, block + ".itemDesc", block + ".manufacturerDesc",
                block + ".itemXModInfoArray.", block + ".itemXModIsEmptyArray.", block + ".itemXModIconIndexArray."));
        } else {
            // The installed upgrade (PopulateEquippedSlotAsItemListEntry) is the only row besides
            // the last, "[empty]", whose junk icon the movie hides (bIsEquipped).
            if (i != total - 1 && !FlashVisible(panel, block + ".JunkIcon"))
                AddState(vt, Vocab::UpgradeInstalled);
            vt.OnTooltip = Speak(FlashText(panel, block + ".itemDesc"));
        }
        // JunkIcon: frame 1 = marked (aSetItemValues), hidden on rows that can't be junked (the
        // installed upgrade, "[empty]"). Shift+Enter toggles it as the icon's click does
        // (MarkAsJunk / MarkXmodAsJunk; the handler's index runs the other way, one less in
        // Upgrades for the "[empty]" row).
        if (FlashVisible(panel, block + ".JunkIcon")) {
            const bool junk = GameUI::FlashInt(panel, block + ".JunkIcon._currentframe") == 1;
            if (junk)
                AddState(vt, Vocab::Junk);
            const int index = total - 1 - i - (mode == kModeUpgrades ? 1 : 0);
            vt.OnActivateShift = [mode, index, junk]() {
                if (GameUI::InventoryMarkJunk(mode == kModeUpgrades, index, !junk))
                    gResult = !junk ? Vocab::Junk : Vocab::NotJunk;
                else
                    LOG_WARN("Inventory: junk mark failed (mode %d, index %d)", mode, index);
            };
            vt.StateText = []() { return gResult; };
            // Enter stays the movie's Enter, without repeating the last junk result.
            vt.OnActivate = []() {
                gResult.clear();
                InputArbiter::InjectKey(VK_RETURN);
            };
        }
        if (GameUI::FlashInt(panel, block + ".ItemSalvageValue") > 0)
            vt.OnSecondary = [key, i]() { gSalvage = {key, i, GetTickCount64() + 2000}; };
        GameList::AddRow(b, key, std::move(vt), i == active, GameList::kActivate);
    }
    if (total <= 0) {
        // Nothing to list: a row to stand on, so Left/Right still reach the next slot.
        NodeVtable vt = Button(Vocab::NoItems);
        b.AddItem(ControlId::Structural(prefix + "empty"), std::move(vt));
    }
    b.PopContext();
}

void AddEquipped(GraphBuilder& b, void* panel)
{
    b.BeginStop("equipped");
    const std::string title = EquippedTitle(panel);
    if (!EquippedShown(panel)) {
        b.AddItem(ControlId::Structural("inv/equipped"), Button(title + ": " + Vocab::NothingEquipped));
        return;
    }
    const std::string obj = kEquipped;
    NodeVtable vt = Button(title + ": " + FlashText(panel, obj + ".ItemName"));
    AddState(vt, FlashText(panel, obj + ".SlotName"));
    AddState(vt, FlashText(panel, obj + ".ManufacturerName"));
    AddState(vt, Stats(panel, obj, "StatBarLabel", "StatAbsolute", false));
    AddState(vt, UpgradeSlots(panel, obj + ".XModIconIndex", obj + ".XModIsEmpty"));
    vt.OnTooltip = Speak(Details(panel, obj + ".Description", obj + ".ManufacturerDesc", obj + ".XModInfo", obj + ".XModIsEmpty", obj + ".XModIconIndex"));

    // The card's upgrade slot icons (Xmod02..04, buttons BUTTON_MOD1..3: ShowMods(n)) follow the
    // item on its row: "Upgrade slot 1, <the installed upgrade's effect>" or "empty"; Enter opens
    // Upgrades on that slot.
    b.StartRow();
    b.AddItem(ControlId::Structural("inv/equipped"), std::move(vt));
    const bool canOpen = ButtonEnabled(panel, "ArrowSwitch.modsBtn");
    // The slot names the Upgrades tabs show (BioSFHandler_XMods.lstXModSlotTypeTitles by slot type).
    static constexpr int kSlotTitles[] = {165480, 165481, 143783, 143782, 165482, 165483, 143781};
    const std::vector<int> types = GameUI::InventoryEquippedUpgradeTypes();
    for (int n = 1; n < 4; n++) {
        const std::string i = std::to_string(n);
        if (GameUI::FlashInt(panel, obj + ".XModIconIndex" + i) <= 0)
            continue;
        const int type = n <= static_cast<int>(types.size()) ? types[n - 1] : -1;
        std::string name = type >= 0 && type < 7 ? GameUI::StringRef(kSlotTitles[type]) : std::string();
        NodeVtable slot = Button(name.empty() ? Vocab::UpgradeSlot(n) : name);
        const std::string empty = obj + ".XModIsEmpty" + i;
        if (GameUI::FlashAvailable(panel, empty) && GameUI::FlashInt(panel, empty) == 0) {
            const std::string info = FlashText(panel, obj + ".XModInfo" + i);
            AddState(slot, info.substr(0, info.find('\n')));
            slot.OnTooltip = Speak(info);
        } else {
            AddState(slot, Vocab::UpgradeSlotEmpty);
        }
        if (canOpen) {
            slot.OnActivate = [panel, n]() {
                gOpenSlot = {n > 1 ? n : 0, GetTickCount64() + 3000};
                GameUI::FlashInvoke(panel, "Mod1OnPress");
            };
        } else {
            AddState(slot, Vocab::Unavailable);
        }
        b.AddItem(ControlId::Structural("inv/equipped/slot" + i), std::move(slot));
    }
    b.EndRow();
}

int SlotCount(void* panel, int mode)
{
    return mode == kModeEquipment ? GameUI::FlashInt(panel, "nNumberOfActiveSlots") : GameUI::FlashInt(panel, "numXMods");
}

const char* SlotTextField(int mode)
{
    return mode == kModeEquipment ? ".szFilterText" : ".szModTypeText";
}

// The selected slot tab (1-based), or 0 while the tabs are not filled yet. The Upgrades button
// opens ShowMods() without an index, so the movie's SelectIcon leaves nCurrentSlotIndex undefined
// (NaN after an arrow key) while it shows the first upgrade slot as selected; fall back to the
// tab whose name the movie shows (sideList.filterName), then to the first.
int CurrentSlot(void* panel, int mode)
{
    const int count = SlotCount(panel, mode);
    if (count <= 0)
        return 0;
    const int slot = GameUI::FlashInt(panel, "nCurrentSlotIndex");
    if (slot >= 1 && slot <= count && slot <= 8)
        return slot;
    const std::string shown = FlashText(panel, "ArrowSwitch.sideList.filterName.text");
    for (int n = 1; n <= count && n <= 8; n++)
        if (!shown.empty() && FlashText(panel, kSlots + std::to_string(n) + SlotTextField(mode)) == shown)
            return n;
    return 1;
}

// The slot tabs down the side: item slots (szFilterText) or, in Upgrades, upgrade slots
// (szModTypeText). Enter = the slot icon's own click (SelectIcon).
void AddSlots(GraphBuilder& b, void* panel, int mode, int current)
{
    const int count = SlotCount(panel, mode);
    std::vector<std::pair<int, NodeVtable>> tabs;
    for (int n = 1; n <= count && n <= 8; n++) {
        const std::string clip = kSlots + std::to_string(n);
        std::string label = FlashText(panel, clip + SlotTextField(mode));
        if (label.empty())
            continue;
        NodeVtable vt = Button(label);
        if (n == current) {
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Selected));
            vt.Announcements.back().Kind = AnnouncementKinds::Selected;
        }
        vt.OnActivate = [panel, clip]() { GameUI::FlashInvoke(panel, clip + ".onPress"); };
        tabs.emplace_back(n, std::move(vt));
    }
    // Mid-switch (ShowMods / CloseMods) the tabs can all be blank for a frame: no empty row.
    if (tabs.empty())
        return;
    b.BeginStop("slots");
    b.StartRow();
    for (auto& [n, vt] : tabs)
        b.AddItem(ControlId::Structural("inv/slot/" + std::to_string(mode) + "/" + std::to_string(n)), std::move(vt));
    b.EndRow();
}

void AddSquad(GraphBuilder& b, void* panel)
{
    if (!FlashVisible(panel, "switchTeam"))
        return;
    const int current = GameUI::FlashInt(panel, "CurrentSelectedChar");
    std::vector<std::pair<int, NodeVtable>> members;
    for (int n = 0; n < 3; n++) {
        const std::string clip = "switchTeam.subSelector" + std::to_string(n + 1);
        std::string name = FlashText(panel, clip + ".switchChar.switchChar.text");
        if (name.empty())
            continue;
        NodeVtable vt = Button(name);
        if (n == current) {
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Selected));
            vt.Announcements.back().Kind = AnnouncementKinds::Selected;
        }
        // SwitchToChar: InvSetSelectecChar → ChangeTargetCharacter (ChangeCharacter sound).
        const std::string fn = "selectChar" + std::to_string(n) + "OnPress";
        vt.OnActivate = [panel, fn]() { GameUI::FlashInvoke(panel, fn); };
        members.emplace_back(n, std::move(vt));
    }
    if (members.empty())
        return;
    b.BeginStop("squad");
    b.StartRow();
    for (auto& [n, vt] : members)
        b.AddItem(ControlId::Structural("inv/squad" + std::to_string(n)), std::move(vt));
    b.EndRow();
}

void AddButton(GraphBuilder& b, const std::string& key, NodeVtable vt)
{
    b.AddItem(ControlId::Structural("inv/btn/" + key), std::move(vt));
}

void AddButtons(GraphBuilder& b, void* panel, int mode)
{
    b.BeginStop("buttons");
    auto action = [&](const char* key, const char* mc, int fallback, const char* fn) {
        const std::string clip = std::string("ArrowSwitch.") + mc;
        NodeVtable vt = Button(ButtonLabel(panel, clip, fallback));
        if (ButtonEnabled(panel, clip))
            vt.OnActivate = [panel, fn]() { GameUI::FlashInvoke(panel, fn); };
        else
            AddState(vt, Vocab::Unavailable);
        AddButton(b, key, std::move(vt));
    };
    if (mode == kModeEquipment) {
        // Not the button's own upgradesOnPress: its ShowMods() has no slot index, so SelectIcon
        // sends SetXModsSlot "undefined" (slot 0: the handler lists every upgrade of every type)
        // and EquipXMod then sends slot "undefined" too, so installing does nothing. Mod1OnPress
        // (the equipped card's first upgrade icon) is ShowMods(1): the first upgrade slot.
        action("upgrades", "modsBtn", kSrUpgrades, "Mod1OnPress");
        action("equip", "equipBtn", kSrEquip, "equipOnPress");
    } else {
        action("uninstall", "uninstallBtn", kSrUninstall, "uninstallOnPress");
        action("confirm", "confirmBtn", kSrConfirmExit, "confirmOnPress");
    }
    action("salvage", "salvageBtn", kSrOmniGel, "salvageOnPress");
    {
        NodeVtable vt = Button(SortLabel(panel));
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "sortOnPress"); };
        AddButton(b, "sort", std::move(vt));
    }
    if (mode == kModeEquipment) {
        NodeVtable vt = Button(ButtonLabel(panel, "ExitBtn", kSrExit));
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "exitOnPress"); };
        AddButton(b, "exit", std::move(vt));
    }

    // The resources box (SetResourceValues; medi-gel and grenades show "N / max").
    auto resource = [&](const char* key, const std::string& label, const char* field, const char* maxField) {
        const std::string value = FlashText(panel, std::string(kResources) + field + ".text");
        if (value.empty())
            return;
        std::string text = label + " " + value;
        if (maxField) {
            const std::string max = FlashText(panel, std::string(kResources) + maxField + ".text");
            if (!max.empty())
                text = label + " " + Vocab::OfMax(std::atoi(value.c_str()), std::atoi(max.c_str()));
        }
        b.AddLabel(ControlId::Structural(std::string("inv/res/") + key), [text]() { return text; });
    };
    resource("credits", GameUI::CreditsLabel(), "creditsText", nullptr);
    resource("medigel", GameUI::StringRef(kSrMediGel), "medigelsText", "medigelsMaxText");
    resource("grenades", GameUI::StringRef(kSrGrenades), "grenadesText", "grenadesMaxText");
    resource("omnigel", GameUI::StringRef(kSrOmniGelRes), "salvageText", nullptr);
}

// ---- build ----

std::unique_ptr<GraphRender> BuildInventory()
{
    void* panel = gScreen;
    const int mode = GameUI::FlashInt(panel, "guiMode");
    // RefreshIcons (equipment) / createPCXModList (upgrades) have filled the slot tabs.
    const int slot = CurrentSlot(panel, mode);
    if (slot <= 0)
        return nullptr;

    const int character = GameUI::FlashInt(panel, "CurrentSelectedChar");
    const std::string slotClip = kSlots + std::to_string(slot);
    const std::string slotName = FlashText(panel, slotClip + SlotTextField(mode));
    const std::string prefix = "inv/list/" + std::to_string(mode) + "/" + std::to_string(character) + "/" +
        std::to_string(GameUI::FlashInt(panel, slotClip + (mode == kModeEquipment ? ".FilterID" : ".ModTypeID"))) + "/";
    const int total = GameUI::FlashInt(panel, "itemSlider.totalBlocks");
    const int active = GameUI::FlashInt(panel, "itemSlider.activeIndex");

    // A new mode / member / slot: forget a pending salvage; an empty list has no game cursor to
    // follow, so land on its placeholder.
    static std::string sView;
    static std::string sEquipped;
    if (prefix != sView) {
        sView = prefix;
        sEquipped = EquippedName(panel);
        gSalvage = {};
        LOG_INFO("Inventory: mode %d, member %d, slot %d (%s), %d items, active %d, block 0 %s", mode, character, slot,
            slotName.c_str(), total, active, GameUI::FlashAvailable(panel, Block(panel, 0)) ? "readable" : "NOT readable");
        if (total <= 0)
            gState.NextSuggestedMove = ControlId::Structural(prefix + "empty");
    } else if (mode == kModeEquipment) {
        // Equipping swaps the equipped item in place: say what is equipped now.
        std::string equipped = EquippedName(panel);
        if (equipped != sEquipped) {
            sEquipped = equipped;
            if (!equipped.empty())
                Speech::Speak(EquippedTitle(panel) + ": " + equipped, /*interrupt*/ true);
        }
    }

    // A deferred salvage: press once the game's cursor is on the row that was spoken.
    if (!gSalvage.key.empty()) {
        if (GetTickCount64() > gSalvage.until) {
            LOG_WARN("Inventory: cursor never reached item %d (at %d) - salvage dropped", gSalvage.index, active);
            gSalvage = {};
        } else if (active == gSalvage.index && GameList::St().expectKey.empty()) {
            gSalvage = {};
            GameUI::FlashInvoke(panel, "salvageOnPress");
        }
    }

    // An upgrade slot opened from the equipped item: Upgrades came up on slot 1; click the slot's
    // tab (SelectIcon: SetXModsSlot n, the InvXModSlotChange sound) once ShowMods' frame script is
    // done (it deletes ArrowSwitch.onEnterFrame after InitializeXMods, which resets the handler
    // to slot 1, and its own SelectIcon).
    if (gOpenSlot.slot > 0) {
        if (GetTickCount64() > gOpenSlot.until) {
            LOG_WARN("Inventory: upgrade slot %d never came up", gOpenSlot.slot);
            gOpenSlot = {};
        } else if (mode == kModeUpgrades && !GameUI::FlashAvailable(panel, "ArrowSwitch.onEnterFrame")
            && SlotCount(panel, mode) >= gOpenSlot.slot) {
            if (slot != gOpenSlot.slot)
                GameUI::FlashInvoke(panel, kSlots + std::to_string(gOpenSlot.slot) + ".onPress");
            gOpenSlot = {};
        }
    }

    std::string context = slotName;
    if (mode == kModeUpgrades)
        context = Join(FlashText(panel, "ArrowSwitch.detailstext.ArrowName.text"), slotName, ", ");

    GraphBuilder b(&gState.Expanded);
    GameList::Begin();
    AddList(b, panel, mode, prefix, context);
    if (mode == kModeEquipment)
        AddEquipped(b, panel);
    AddSlots(b, panel, mode, slot);
    if (mode == kModeEquipment)
        AddSquad(b, panel);
    AddButtons(b, panel, mode);
    return b.Build();
}

void* ProbeInventory()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler(kHandler);
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

// "Equipment, Shepard" — the title and the member whose gear is shown.
std::string InventoryName()
{
    std::string title = FlashText(gScreen, "guiTitleText.text");
    if (title.empty())
        title = Vocab::ScreenEquipment;
    return Join(title, FlashText(gScreen, "nameBox.text"), ", ");
}

// Up/Down past the list's ends go to the movie (as vanilla); Left/Right on the list are the
// movie's slot change (MoveSelectedSlot), silent at the first and last slot as vanilla.
void InventoryEdge(GraphDir dir)
{
    const std::string& key = gState.CurKey.StructuralKey;
    if (key.rfind("inv/list/", 0) != 0)
        return;
    if (dir == GraphDir::Left || dir == GraphDir::Right) {
        const int mode = GameUI::FlashInt(gScreen, "guiMode");
        if (mode == kModeUpgrades) {
            // MoveSelectedSlot does nCurrentSlotIndex + 1, which is NaN after ShowMods() (see
            // CurrentSlot); click the neighbouring tab instead (same SelectIcon, same sound).
            // Silent at the ends, as MoveSelectedSlot is.
            const int target = CurrentSlot(gScreen, mode) + (dir == GraphDir::Left ? -1 : 1);
            if (target >= 1 && target <= SlotCount(gScreen, mode) && target <= 8)
                GameUI::FlashInvoke(gScreen, kSlots + std::to_string(target) + ".onPress");
        } else {
            InputArbiter::InjectKey(dir == GraphDir::Left ? VK_LEFT : VK_RIGHT);
        }
    } else if (key.size() < 5 || key.compare(key.size() - 5, 5, "empty") != 0)
        GameList::OnEdge(dir);
}

} // namespace

const Recipe kInventoryRecipe{"inventory", ProbeInventory, BuildInventory, InventoryName, InventoryEdge};

} // namespace Recipes
} // namespace Navigator
