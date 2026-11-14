// Squad command recipe: the PC HUD in GameMode_Command ("Active Pose", the paused power and
// weapon pad). docs/surfaces/squad-command.md has the map; the toggle and the targeting live in
// src/game/command_impl.inl.
//
// Layout: one Tab stop per squad member (Shepard first), each with that member's powers, then
// weapons. A first stop holds the target: the enemy selected in the object scanner, which stays
// live here (PageUp/PageDown, Alt+PageUp/PageDown for the category). Enter on a power queues it
// (again: un-queues), on a weapon switches to it; Space reads a power's description. Everything
// is the movie's own mouse path (the icon clip's onRollOver then onRelease for a power, onRollOver
// then onPress for a weapon), so the queueing sounds and icons are vanilla. Leaving the mode (Shift)
// applies the orders.
//
// The movie's data (frame_1/DoAction.as): mapPowerList[member*10 + slot] (slot 1..10) .powerName,
// .powerActivatable, .powerIcon (<2 = empty slot), .detailedInfo ("Title\n\nBody");
// powerQueuedForActivate[member] = the queued slot or -1; mapWeaponList[member*4 + slot-1] .sName,
// .bTrained; weaponWheelStates[same] 7 = not carried, 13 = selected; squadMemberExists/Name/Health.

#include "navigator/recipes.h"

#include "game/command.h"
#include "game/game_ui.h"
#include "log.h"
#include "scanner/scanner.h"
#include "speech.h"
#include "vocab.h"

#include <string>

namespace Navigator {
namespace Recipes {
namespace {

constexpr const char* kHandler = "BioSFHandler_PCHUD";
constexpr int kHudModeCommand = 4;   // HUDMode _CommandMode
constexpr int kWeaponHidden = 7;     // weaponWheelStates: not carried
constexpr int kWeaponSelected = 13;  // weaponWheelStates: equipped or queued
constexpr int kSrUnavailable = 171729;
constexpr int kSrUntrained = 171886;

std::string Path(const char* array, int i, const char* field = nullptr)
{
    std::string p = std::string(array) + "." + std::to_string(i);
    return field ? p + "." + field : p;
}

// The icons' clips (DoAction.as, the lstSquadIcons setup and setupWeapon): Shepard on BottomUI, the
// squad on leftUI and rightUI. Their own mouse handlers take no arguments: InvokeMethodArgs called
// from outside script loses its argument array (an `out` parameter), so activatePower(i) and
// friends ran with no index and did nothing (2026-11-14).
std::string IconClip(int m, const char* kind, int slot)
{
    static const char* const kPrefix[] = {"BottomUI", "leftUI", "rightUI"};
    return std::string(kPrefix[m]) + ".squadMC." + kind + std::to_string(m) + (slot < 10 ? "0" : "") +
           std::to_string(slot);
}
std::string PowerClip(int m, int slot) { return IconClip(m, "Icon", slot); }
std::string WeaponClip(int m, int slot) { return IconClip(m, "weapon", slot); }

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

void AddPowers(GraphBuilder& b, void* panel, int m)
{
    const int queued = GameUI::FlashInt(panel, Path("powerQueuedForActivate", m));
    for (int slot = 1; slot <= 10; slot++) {
        const int i = m * 10 + slot;
        const std::string name = GameUI::FlashString(panel, Path("mapPowerList", i, "powerName"));
        if (name.empty() || GameUI::FlashInt(panel, Path("mapPowerList", i, "powerIcon")) < 2)
            continue;
        const bool ready = GameUI::FlashBool(panel, Path("mapPowerList", i, "powerActivatable"));
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(name));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        if (queued == slot)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Queued));
        else if (!ready)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(GameUI::StringRef(kSrUnavailable)));
        vt.OnActivate = [panel, m, slot]() {
            // The game picks the target as the power is queued, along the player's view: the mod
            // bends that view onto the scanner's enemy for this one call.
            const std::string clip = PowerClip(m, slot);
            const std::string target = SquadCommand::WithScannerTarget([panel, &clip]() {
                GameUI::FlashInvoke(panel, clip + ".onRollOver");
                GameUI::FlashInvoke(panel, clip + ".onRelease");
            });
            const bool now = GameUI::FlashInt(panel, Path("powerQueuedForActivate", m)) == slot;
            if (!now)
                Speech::Speak(Vocab::NotQueued, true);
            else
                Speech::Speak(target.empty() ? std::string(Vocab::Queued) : Vocab::QueuedAt(target), true);
        };
        const std::string info = GameUI::FlashString(panel, Path("mapPowerList", i, "detailedInfo"));
        if (!info.empty())
            vt.OnTooltip = [text = Describe(info)]() { Speech::Speak(text, true); };
        b.AddItem(ControlId::Structural("cmd/" + std::to_string(m) + "/power/" + std::to_string(slot)), std::move(vt));
    }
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
        if (state == kWeaponSelected)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Selected));
        if (!GameUI::FlashBool(panel, Path("mapWeaponList", idx, "bTrained")))
            vt.Announcements.emplace_back(NodeAnnouncement::Static(GameUI::StringRef(kSrUntrained)));
        vt.OnActivate = [panel, clip = WeaponClip(m, slot)]() {
            GameUI::FlashInvoke(panel, clip + ".onRollOver");
            GameUI::FlashInvoke(panel, clip + ".onPress");
        };
        b.AddItem(ControlId::Structural("cmd/" + std::to_string(m) + "/weapon/" + std::to_string(slot)), std::move(vt));
    }
}

std::unique_ptr<GraphRender> Build()
{
    void* panel = gScreen;
    if (!panel)
        return nullptr;
    GraphBuilder b(&gState.Expanded);

    b.BeginStop("target");
    {
        NodeVtable vt;
        vt.Announcements.emplace_back(NodeAnnouncement::Static(TargetText()));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        b.AddItem(ControlId::Structural("cmd/target"), std::move(vt));
    }

    int members = 0;
    for (int m = 0; m < 3; m++) {
        if (m > 0 && !GameUI::FlashBool(panel, Path("squadMemberExists", m)))
            continue;
        std::string name = GameUI::FlashString(panel, Path("squadMemberName", m));
        if (name.empty())
            name = m == 0 ? "Shepard" : "Squad " + std::to_string(m);
        const int health = GameUI::FlashInt(panel, Path("squadMemberHealth", m));
        if (health == 0)
            name += ", " + std::string(Vocab::MemberDown);
        b.BeginStop("member" + std::to_string(m));
        b.PushContext(name);
        AddPowers(b, panel, m);
        AddWeapons(b, panel, m);
        b.PopContext();
        members++;
    }
    if (members == 0)
        return nullptr;
    return b.Build();
}

std::string Name()
{
    return Vocab::ScreenSquadCommand;
}

} // namespace

// The scanner stays live here: it picks the target.
const Recipe kSquadCommandRecipe{"squad command", Probe, Build, Name, nullptr, false, true, /*allowScanner*/ true};

} // namespace Recipes
} // namespace Navigator
