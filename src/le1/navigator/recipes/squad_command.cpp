// Squad command recipe: the PC HUD in GameMode_Command ("Active Pose", the paused power and
// weapon pad). docs/surfaces/squad-command.md has the map; the toggle and the targeting live in
// src/le1/game/command_impl.inl.
//
// Layout, after the console's two wheels: two Tab stops, Powers and Weapons. Each is one list of
// every member's slots, Shepard first; each member is a region (Ctrl+Up/Down) headed by the name.
// The target is the enemy selected in the object scanner, which stays live here (PageUp/PageDown,
// Alt+PageUp/PageDown for the category; the scanner opens on Enemies), and is spoken with the
// screen name. Enter on a power queues it (again: un-queues), on a weapon switches to it; Space
// reads a power's description; Ctrl+1..8 put one of Shepard's powers on a hotkey slot (the PC
// movie's drag onto the hotkey bar). Everything is the movie's own mouse path (the icon clip's
// onRollOver then onRelease for a power, onRollOver then onPress for a weapon,
// onReleaseOutside after a "drag" for a hotkey), so the sounds and icons are vanilla. Leaving the
// mode (Shift) applies the orders.
//
// What a sighted player sees and we read (PC_ME_HUD frame_1/DoAction.as):
// - mapPowerList[member*10 + slot] (slot 1..10) .powerName, .powerActivatable, .powerIcon (<2 =
//   empty slot), .detailedInfo ("Title\n\nBody"); powerQueuedForActivate[member] = the queued slot
//   or -1. The icon's bar (subPowerIconMC.barMC.subBarMC, frame = PopulateMapPowerItem's
//   barLength, the native DerivePowerBarPercentage) and count (subPowerIconMC.textMC.textBox,
//   grenades and other consumables) are drawn on the icon.
// - mapWeaponList[member*4 + slot-1] .sName, .bTrained; weaponWheelStates[same] 7 = not carried,
//   13 = equipped or queued. Shepard's heat bar: EquipBG.weaponheatMC.
// - mapBlockMemberPowerDisplay / mapBlockMemberWeaponDisplay[member]: a label ("Blocked",
//   "Switching") covers that member's icons (<prefix>.squadMC.Powers<m>00 / Weapons<m>00).
// - The hotkey bar: topLeft.keymap.keys.keymapMC1..8 (iconMC frame = the power's icon, textMC =
//   the key), kmMember1..8 = whose power.
// - squadMemberExists/Name/Health.

#include "navigator/navigator.h"
#include "navigator/recipes.h"

#include "game/command.h"
#include "game/game_ui.h"
#include "input_arbiter.h"
#include "log.h"
#include "scanner/scanner.h"
#include "speech.h"
#include "vocab.h"

#include <cstdlib>
#include <string>

namespace Navigator {
namespace Recipes {
namespace {

constexpr const char* kHandler = "BioSFHandler_PCHUD";
constexpr int kHudModeCommand = 4;   // HUDMode _CommandMode
constexpr int kWeaponHidden = 7;     // weaponWheelStates: not carried
constexpr int kWeaponSelected = 13;  // weaponWheelStates: equipped or queued
constexpr int kHotkeySlots = 8;      // assignHotKeys sets up keymapMC1..8
constexpr int kSrUnavailable = 171729;
constexpr int kSrUntrained = 171886;
// The type each weapon slot holds; its icon (weaponColor frame = slot) shows it. The native
// behind ChangeSelectedWeapon fills slots 1..4 from m_QuickSlotArray[3, 0, 2, 1]
// (EBioItemWeaponRangedType), so: Sniper Rifle, Pistol, Assault Rifle, Shotgun (TLK singulars).
constexpr int kSrSlotType[4] = {125348, 125345, 125347, 125346};
constexpr const char* kPrefix[] = {"BottomUI", "leftUI", "rightUI"};  // squadMCPrefixes

std::string Path(const char* array, int i, const char* field = nullptr)
{
    std::string p = std::string(array) + "." + std::to_string(i);
    return field ? p + "." + field : p;
}

// The icons' clips (DoAction.as, the lstSquadIcons setup and setupWeapon). Their own mouse
// handlers take no arguments: InvokeMethodArgs called from outside script loses its argument array
// (an `out` parameter), so activatePower(i) and friends ran with no index and did nothing
// (2026-11-14).
std::string IconClip(int m, const char* kind, int slot)
{
    return std::string(kPrefix[m]) + ".squadMC." + kind + std::to_string(m) + (slot < 10 ? "0" : "") +
           std::to_string(slot);
}
std::string PowerClip(int m, int slot) { return IconClip(m, "Icon", slot); }
std::string WeaponClip(int m, int slot) { return IconClip(m, "weapon", slot); }
std::string KeymapClip(int k) { return "topLeft.keymap.keys.keymapMC" + std::to_string(k); }

// "Title\n\nBody" -> "Title. Body"
std::string Describe(const std::string& info)
{
    std::string out = info;
    for (size_t at; (at = out.find("\n\n")) != std::string::npos;)
        out.replace(at, 2, ". ");
    for (char& c : out)
        if (c == '\n' || c == '\r')
            c = ' ';
    return out;
}

void* Probe()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler(kHandler);
    if (!info.panel || !info.visible)
        return nullptr;
    return GameUI::FlashInt(info.panel, "HUDMode") == kHudModeCommand ? info.panel : nullptr;
}

std::string TargetText()
{
    void* actor = nullptr;
    int index = -1;
    std::string label;
    bool enemy = false;
    if (Scanner::Selected(actor, index, label, enemy) && enemy)
        return Vocab::CommandTarget(label);
    return Vocab::CommandNoTarget;
}

bool MemberExists(void* panel, int m)
{
    return m == 0 || GameUI::FlashBool(panel, Path("squadMemberExists", m));
}

std::string MemberName(void* panel, int m)
{
    std::string name = GameUI::FlashString(panel, Path("squadMemberName", m));
    return name.empty() ? (m == 0 ? "Shepard" : "Squad " + std::to_string(m)) : name;
}

// The member's heading: the name, "down", and the label covering the icons ("Blocked",
// "Switching") when the movie shows one.
std::string MemberHeading(void* panel, int m, const char* blockArray, const char* blockClip)
{
    std::string text = MemberName(panel, m);
    if (GameUI::FlashInt(panel, Path("squadMemberHealth", m)) == 0)
        text += ", " + std::string(Vocab::MemberDown);
    if (GameUI::FlashBool(panel, Path(blockArray, m))) {
        const std::string label = GameUI::FlashString(
            panel, std::string(kPrefix[m]) + ".squadMC." + blockClip + std::to_string(m) + "00.textBox.text");
        if (!label.empty())
            text += ", " + label;
    }
    return text;
}

bool MemberBlocked(void* panel, int m, const char* blockArray)
{
    return GameUI::FlashInt(panel, Path("squadMemberHealth", m)) == 0 || GameUI::FlashBool(panel, Path(blockArray, m));
}

std::string PowerName(void* panel, int m, int slot)
{
    return GameUI::FlashString(panel, Path("mapPowerList", m * 10 + slot, "powerName"));
}

// The hotkey slot (1..8) showing this power, or 0.
int HotkeyOf(void* panel, int m, int slot)
{
    const int icon = GameUI::FlashInt(panel, Path("mapPowerList", m * 10 + slot, "powerIcon"));
    for (int k = 1; k <= kHotkeySlots; k++) {
        if (GameUI::FlashInt(panel, "kmMember" + std::to_string(k)) != m)
            continue;
        if (GameUI::FlashInt(panel, KeymapClip(k) + ".iconMC._currentframe") == icon)
            return k;
    }
    return 0;
}

std::string HotkeyLabel(void* panel, int k)
{
    std::string key = GameUI::FlashString(panel, KeymapClip(k) + ".textMC.text.text");
    return key.empty() ? std::to_string(k) : key;
}

// What the icon shows besides its name: queued, the count on it, the recharge bar.
std::string PowerState(void* panel, int m, int slot, bool memberBlocked)
{
    const int i = m * 10 + slot;
    const std::string icon = PowerClip(m, slot) + ".powerIconMC.subPowerIconMC";
    std::string out;
    auto add = [&out](const std::string& part) {
        if (!part.empty())
            out += (out.empty() ? "" : ", ") + part;
    };
    if (GameUI::FlashInt(panel, Path("powerQueuedForActivate", m)) == slot)
        add(Vocab::Queued);
    const std::string count = GameUI::FlashString(panel, icon + ".textMC.textBox.text");
    if (!count.empty())
        add(Vocab::Remaining(std::atoi(count.c_str())));
    if (!memberBlocked && !GameUI::FlashBool(panel, Path("mapPowerList", i, "powerActivatable"))) {
        const int bar = GameUI::FlashInt(panel, icon + ".barMC.subBarMC._currentframe");
        if (bar > 1 && bar < 100)
            add(Vocab::Recharging(bar));
        else if (count.empty() || std::atoi(count.c_str()) > 0)
            add(GameUI::StringRef(kSrUnavailable));
    }
    if (const int k = HotkeyOf(panel, m, slot))
        add(Vocab::OnHotkey(HotkeyLabel(panel, k)));
    return out;
}

// The member's one order (a power or a weapon), as a name, before an action replaces it.
std::string QueuedPowerName(void* panel, int m)
{
    const int q = GameUI::FlashInt(panel, Path("powerQueuedForActivate", m));
    return q > 0 ? PowerName(panel, m, q) : std::string();
}

void AddPowers(GraphBuilder& b, void* panel, int m)
{
    const bool blocked = MemberBlocked(panel, m, "mapBlockMemberPowerDisplay");
    for (int slot = 1; slot <= 10; slot++) {
        const int i = m * 10 + slot;
        const std::string name = PowerName(panel, m, slot);
        if (name.empty() || GameUI::FlashInt(panel, Path("mapPowerList", i, "powerIcon")) < 2)
            continue;
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(name));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        // Live: the recharge bar fills while the player sits on the power.
        vt.Announcements.emplace_back(NodeAnnouncement(
            [panel, m, slot, blocked]() { return PowerState(panel, m, slot, blocked); }, /*live*/ true,
            AnnouncementKinds::Value));
        vt.OnActivate = [panel, m, slot]() {
            const std::string before = QueuedPowerName(panel, m);
            // The game picks the target as the power is queued, along the player's view: the mod
            // bends that view onto the scanner's enemy for this one call.
            const std::string clip = PowerClip(m, slot);
            const std::string target = SquadCommand::WithScannerTarget([panel, &clip]() {
                GameUI::FlashInvoke(panel, clip + ".onRollOver");
                GameUI::FlashInvoke(panel, clip + ".onRelease");
            });
            const bool now = GameUI::FlashInt(panel, Path("powerQueuedForActivate", m)) == slot;
            if (!now) {
                Speech::Speak(Vocab::NotQueued, true);
                return;
            }
            std::string line = target.empty() ? std::string(Vocab::Queued) : Vocab::QueuedAt(target);
            if (!before.empty() && before != PowerName(panel, m, slot))
                line += ", " + Vocab::Replaces(before);
            Speech::Speak(line, true);
        };
        const std::string info = GameUI::FlashString(panel, Path("mapPowerList", i, "detailedInfo"));
        if (!info.empty())
            vt.OnTooltip = [text = Describe(info)]() { Speech::Speak(text, true); };
        b.AddItem(ControlId::Structural("cmd/power/" + std::to_string(m) + "/" + std::to_string(slot)), std::move(vt));
    }
}

// Shepard's always-visible weapon readout: heat, overheated, "no weapons here".
std::string ShepardHeat(void* panel)
{
    if (!GameUI::FlashBool(panel, "EquipBG.weaponheatMC._visible"))
        return {};
    std::string out;
    const int heat = GameUI::FlashInt(panel, "EquipBG.weaponheatMC.heatBar._currentframe");
    if (GameUI::FlashBool(panel, "EquipBG.weaponheatMC.heatBar.overHeatMC._visible"))
        out = Vocab::Overheated;
    else if (heat > 1)
        out = Vocab::Heat(heat);
    if (GameUI::FlashBool(panel, "EquipBG.weaponheatMC.noWeapons._visible"))
        out += (out.empty() ? "" : ", ") + std::string(Vocab::WeaponsUnusable);
    return out;
}

void AddWeapons(GraphBuilder& b, void* panel, int m)
{
    for (int slot = 1; slot <= 4; slot++) {
        const int idx = m * 4 + slot - 1;
        const int state = GameUI::FlashInt(panel, Path("weaponWheelStates", idx));
        const std::string name = GameUI::FlashString(panel, Path("mapWeaponList", idx, "sName"));
        if (state == kWeaponHidden || name.empty())
            continue;
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(name));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.Announcements.emplace_back(NodeAnnouncement::Static(GameUI::StringRef(kSrSlotType[slot - 1])));
        vt.Announcements.emplace_back(NodeAnnouncement(
            [panel, m, idx]() {
                std::string out;
                if (GameUI::FlashInt(panel, Path("weaponWheelStates", idx)) == kWeaponSelected) {
                    out = Vocab::Equipped;
                    if (m == 0)
                        if (const std::string heat = ShepardHeat(panel); !heat.empty())
                            out += ", " + heat;
                }
                return out;
            },
            /*live*/ true, AnnouncementKinds::Value));
        if (!GameUI::FlashBool(panel, Path("mapWeaponList", idx, "bTrained")))
            vt.Announcements.emplace_back(NodeAnnouncement::Static(GameUI::StringRef(kSrUntrained)));
        vt.OnActivate = [panel, m, idx, clip = WeaponClip(m, slot)]() {
            const std::string before = QueuedPowerName(panel, m);
            GameUI::FlashInvoke(panel, clip + ".onRollOver");
            GameUI::FlashInvoke(panel, clip + ".onPress");
            if (GameUI::FlashInt(panel, Path("weaponWheelStates", idx)) != kWeaponSelected)
                return;  // nothing happened (blocked): the movie stays silent too
            std::string line = Vocab::Queued;
            if (!before.empty())
                line += ", " + Vocab::Replaces(before);
            Speech::Speak(line, true);
        };
        b.AddItem(ControlId::Structural("cmd/weapon/" + std::to_string(m) + "/" + std::to_string(slot)), std::move(vt));
    }
}

std::unique_ptr<GraphRender> Build()
{
    void* panel = gScreen;
    if (!panel)
        return nullptr;
    GraphBuilder b(&gState.Expanded);

    int members = 0;
    b.BeginStop("powers");
    b.PushContext(Vocab::CommandPowers);
    for (int m = 0; m < 3; m++) {
        if (!MemberExists(panel, m))
            continue;
        b.SetRegion("powers/" + std::to_string(m));
        b.PushContext(MemberHeading(panel, m, "mapBlockMemberPowerDisplay", "Powers"), Vocab::RoleHeading);
        AddPowers(b, panel, m);
        b.PopContext();
        members++;
    }
    b.PopContext();

    b.BeginStop("weapons");
    b.PushContext(Vocab::CommandWeapons);
    for (int m = 0; m < 3; m++) {
        if (!MemberExists(panel, m))
            continue;
        b.SetRegion("weapons/" + std::to_string(m));
        b.PushContext(MemberHeading(panel, m, "mapBlockMemberWeaponDisplay", "Weapons"), Vocab::RoleHeading);
        AddWeapons(b, panel, m);
        b.PopContext();
    }
    b.PopContext();

    if (members == 0)
        return nullptr;
    return b.Build();
}

// The screen name, then the target the next queued power will go to.
std::string Name()
{
    return std::string(Vocab::ScreenSquadCommand) + ". " + TargetText();
}

// The target is an enemy: open on the scanner's Enemies, nearest first.
void OnAttach()
{
    Scanner::ShowEnemies();
}

// "cmd/power/0/<slot>": the focused power is one of Shepard's (the movie lets only those be
// dragged onto the hotkey bar). Returns the slot, or 0.
int FocusedShepardPower()
{
    static const std::string kPrefixKey = "cmd/power/0/";
    const std::string key = FocusedKey();
    if (key.compare(0, kPrefixKey.size(), kPrefixKey) != 0)
        return 0;
    return std::atoi(key.c_str() + kPrefixKey.size());
}

bool SquadCommandAttached();

// The movie's drag onto the hotkey bar, without the mouse: the drag's state as startPowerDrag and
// doPowerDrag leave it, then the icon's own onReleaseOutside, which drops it (stopPowerDrag(true):
// the PCDropPower sound and AssignPowerToHotKeyHUD).
void AssignHotkey(int k)
{
    void* panel = gScreen;
    const int slot = FocusedShepardPower();
    if (!panel || !slot || !SquadCommandAttached())
        return;
    const std::string power = PowerName(panel, 0, slot);
    GameUI::FlashSetBool(panel, "dragFromWheel", true);
    GameUI::FlashSetFloat(panel, "dragIndex", static_cast<float>(slot - 1));
    GameUI::FlashSetFloat(panel, "dragMember", 0.0f);
    GameUI::FlashSetFloat(panel, "currTarget", static_cast<float>(k));
    GameUI::FlashSetBool(panel, "keysWereHidden", false);
    GameUI::FlashSetBool(panel, "isDragging", true);
    GameUI::FlashInvoke(panel, PowerClip(0, slot) + ".onReleaseOutside");
    if (GameUI::FlashBool(panel, "isDragging")) {
        GameUI::FlashSetBool(panel, "isDragging", false);  // the movie refused it: leave no drag behind
        LOG_INFO("SquadCommand: hotkey %d for %s not taken", k, power.c_str());
        return;
    }
    LOG_INFO("SquadCommand: %s onto hotkey slot %d", power.c_str(), k);
    Speech::Speak(Vocab::AssignedHotkey(HotkeyLabel(panel, k)), true);
}

} // namespace

// The scanner stays live here: it picks the target.
const Recipe kSquadCommandRecipe{"squad command", Probe, Build, Name, nullptr, false, true, /*allowScanner*/ true,
                                 /*KeysToGame*/ nullptr, OnAttach};

namespace {
bool SquadCommandAttached()
{
    return AttachedRecipeName() == kSquadCommandRecipe.logName;
}
} // namespace

void SquadCommandInit()
{
    using namespace InputArbiter;
    static constexpr void (*kAssign[kHotkeySlots])() = {
        [] { AssignHotkey(1); }, [] { AssignHotkey(2); }, [] { AssignHotkey(3); }, [] { AssignHotkey(4); },
        [] { AssignHotkey(5); }, [] { AssignHotkey(6); }, [] { AssignHotkey(7); }, [] { AssignHotkey(8); },
    };
    for (int k = 1; k <= kHotkeySlots; k++) {
        RegisterClaim({static_cast<uint8_t>('0' + k), ModCtrl,
                       []() { return SquadCommandAttached() && FocusedShepardPower() > 0; },
                       [fn = kAssign[k - 1]](const KeyEvent& e) {
                           if (e.down && !e.repeat)
                               fn();
                       },
                       "squad command: power onto hotkey"});
    }
}

} // namespace Recipes
} // namespace Navigator
