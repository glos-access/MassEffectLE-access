// Squad selection: GUI_SF_PartySelect.PartySelect (BioSFHandler_PCPartySelection), the screen
// before a mission where Shepard picks two squad members. docs/surfaces/party-select.md has the map.
//
// Layout: stop 1 = the six portraits, a Left/Right row in the movie's order (CharSelect01..06,
// wrapping): name, "in squad", the three skill bars; an undiscovered member is a silhouette with no
// name, an unrecruited one is greyed out. Focus = the movie's own RollOverHenchman (ring moves, PartySelectChangeChar sound);
// Enter = PressHenchman (add / remove, PartySelectAddMember / RemoveMember, guierror on a full
// squad) — both through the portrait's own mouse handlers. Stop 2 = the squad's skill totals, Examine Squad and Accept Squad (AcceptParty: guierror
// until the squad is full, else the handler's Yes/No message box). Examine (PressExamine) expands
// the squad panel with Shepard and the chosen members' own bars; while it is open the screen is
// that panel plus Close Examine (PressCloseExamine), as the movie's compare key listener allows
// nothing else.
//
// Movie data (frame_1/DoAction.as): lstPartyInfo[i] = [name, memberId, stat1, stat2, stat3,
// discovered, available, inParty, required]; nSelectedIndex; nMembersInParty / nMembersAvailable /
// nMaxPartyMembers; nPartyStat1..3 (the totals: Shepard + members, each stat 0..nMaxStatValue);
// bExamineOpen. Bars are frame = round(percent) + 1.

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "input_arbiter.h"
#include "log.h"
#include "speech.h"
#include "vocab.h"

#include <cmath>
#include <memory>
#include <string>

#include <windows.h>

namespace Navigator {
namespace Recipes {
namespace {

constexpr const char* kHandler = "BioSFHandler_PCPartySelection";
constexpr int kMembers = 6;
constexpr int kName = 0, kDiscovered = 5, kAvailable = 6, kInParty = 7, kRequired = 8;

constexpr int kSrExamine = 135848;      // "Examine Squad"
constexpr int kSrAccept = 135849;       // "Accept Squad"
constexpr int kSrCloseExamine = 144013; // "Close Examine"
constexpr int kSrUnavailable = 171729;

std::string Info(int member, int field)
{
    return "lstPartyInfo." + std::to_string(member) + "." + std::to_string(field);
}

std::string Portrait(int member)
{
    return "CharSelect0" + std::to_string(member + 1);
}

// The three skill labels under the totals ("Biotic Skills", ...), as the movie shows them.
std::string StatLabel(void* panel, int stat)
{
    return FlashText(panel, "CurrentSquad.textBox0" + std::to_string(stat) + ".text");
}

// A bar movie clip's fill, as the percent its frame shows.
std::string BarText(void* panel, const std::string& bar, int stat)
{
    const int frame = GameUI::FlashInt(panel, bar + "._currentframe");
    return StatLabel(panel, stat) + " " + Vocab::Percent(frame > 0 ? frame - 1 : 0);
}

// One person's three bars (a portrait, Shepard or a member on the examine panel).
void AddBars(NodeVtable& vt, void* panel, const std::string& clip)
{
    for (int s = 1; s <= 3; s++)
        vt.Announcements.emplace_back(NodeAnnouncement::Static(BarText(panel, clip + ".Bar" + std::to_string(s), s)));
}

NodeVtable Button(const std::string& label)
{
    NodeVtable vt;
    vt.Type = &ButtonType();
    vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
    vt.Announcements.back().Kind = AnnouncementKinds::Label;
    return vt;
}

void AddTotals(GraphBuilder& b, void* panel, const std::string& prefix)
{
    const int max = GameUI::FlashInt(panel, "nMaxStatValue") * (GameUI::FlashInt(panel, "nMaxPartyMembers") + 1);
    for (int s = 1; s <= 3; s++) {
        const int value = GameUI::FlashInt(panel, "nPartyStat" + std::to_string(s));
        const int percent = max > 0 ? static_cast<int>(std::lround(value * 100.0 / max)) : 0;
        const std::string text = StatLabel(panel, s) + " " + Vocab::Percent(percent);
        b.AddLabel(ControlId::Structural(prefix + "total" + std::to_string(s)), [text]() { return text; });
    }
}

std::unique_ptr<GraphRender> BuildExamine(void* panel)
{
    GraphBuilder b(&gState.Expanded);
    b.PushContext(GameUI::StringRef(kSrExamine));
    b.BeginStop("examine");
    {
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(FlashText(panel, "CurrentSquad.SquadPanel.Player.text")));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        AddBars(vt, panel, "CurrentSquad.SquadPanel");
        b.SetStart(ControlId::Structural("party/examine/player"));
        b.AddItem(ControlId::Structural("party/examine/player"), std::move(vt));
    }
    for (const char* hench : {"Henchman01", "Henchman02"}) {
        const std::string clip = std::string("CurrentSquad.SquadPanel.") + hench;
        if (!FlashVisible(panel, clip))
            continue;
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(FlashText(panel, clip + ".Text.text")));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        AddBars(vt, panel, clip);
        b.AddItem(ControlId::Structural(std::string("party/examine/") + hench), std::move(vt));
    }
    AddTotals(b, panel, "party/examine/");
    b.PopContext();
    b.BeginStop("examine/buttons");
    NodeVtable close = Button(GameUI::StringRef(kSrCloseExamine));
    close.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "PressCloseExamine"); };
    b.AddItem(ControlId::Structural("party/btn/closeexamine"), std::move(close));
    return b.Build();
}

std::unique_ptr<GraphRender> BuildPartySelect()
{
    void* panel = gScreen;
    if (GameUI::FlashInt(panel, "lstPartyInfo.length") < kMembers)
        return nullptr; // InitializePartySelection not answered yet

    static bool sLogged = false;
    if (!sLogged) {
        sLogged = true;
        LOG_INFO("PartySelect: selected %d, in party %d, available %d", GameUI::FlashInt(panel, "nSelectedIndex"),
            GameUI::FlashInt(panel, "nMembersInParty"), GameUI::FlashInt(panel, "nMembersAvailable"));
    }

    if (GameUI::FlashBool(panel, "bExamineOpen"))
        return BuildExamine(panel);

    const int selected = GameUI::FlashInt(panel, "nSelectedIndex");
    const std::string unavailable = [] {
        std::string s = GameUI::StringRef(kSrUnavailable);
        return s.empty() ? std::string(Vocab::Unavailable) : s;
    }();

    GraphBuilder b(&gState.Expanded);
    b.BeginStop("members");
    b.StartRow(); // the portraits stand in a row: Left/Right, as in the game
    for (int i = 0; i < kMembers; i++) {
        const bool discovered = GameUI::FlashBool(panel, Info(i, kDiscovered));
        const bool available = GameUI::FlashBool(panel, Info(i, kAvailable));
        const bool inParty = GameUI::FlashBool(panel, Info(i, kInParty));
        const bool required = GameUI::FlashBool(panel, Info(i, kRequired));
        const bool selectable = available && !required;
        const std::string key = "party/member" + std::to_string(i);

        NodeVtable vt;
        vt.Type = &ButtonType();
        // An undiscovered member is a silhouette: the movie hides the name and the bars.
        vt.Announcements.emplace_back(NodeAnnouncement::Static(
            discovered ? FlashText(panel, Info(i, kName)) : std::string(Vocab::UnknownMember)));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        if (inParty)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(required ? Vocab::RequiredMember : Vocab::InSquad));
        else if (discovered && !available)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(unavailable));
        if (discovered)
            AddBars(vt, panel, Portrait(i));

        if (selectable) {
            // The portraits' own mouse handlers (InvokeMethodArgs with an index does nothing in
            // this game): onRollOver = RollOverHenchman(i), onPress = PressHenchman(i). onRollOut
            // clears nLastHovered, or the next real mouse move would snap the ring back here.
            gWriteBack[key] = [panel, i]() {
                if (GameUI::FlashInt(panel, "nSelectedIndex") == i)
                    return;
                GameUI::FlashInvoke(panel, Portrait(i) + ".onRollOver");
                GameUI::FlashInvoke(panel, Portrait(i) + ".onRollOut");
            };
            vt.OnActivate = [panel, i]() {
                const bool before = GameUI::FlashBool(panel, Info(i, kInParty));
                GameUI::FlashInvoke(panel, Portrait(i) + ".onPress");
                const bool after = GameUI::FlashBool(panel, Info(i, kInParty));
                if (after != before)
                    Speech::Speak(after ? Vocab::InSquad : Vocab::NotInSquad, /*interrupt*/ true);
            };
        } else {
            // The movie ignores a click on these; a key it doesn't handle answers with guierror.
            vt.OnActivate = []() { InputArbiter::InjectKey(VK_UP); };
        }
        if (i == selected)
            b.SetStart(ControlId::Structural(key));
        b.AddItem(ControlId::Structural(key), std::move(vt));
    }
    b.EndRow();

    b.BeginStop("squad");
    AddTotals(b, panel, "party/");
    {
        NodeVtable vt = Button(GameUI::StringRef(kSrExamine));
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "PressExamine"); };
        b.AddItem(ControlId::Structural("party/btn/examine"), std::move(vt));
    }
    {
        const int inParty = GameUI::FlashInt(panel, "nMembersInParty");
        const bool ready = inParty == GameUI::FlashInt(panel, "nMaxPartyMembers") ||
                           inParty == GameUI::FlashInt(panel, "nMembersAvailable");
        NodeVtable vt = Button(GameUI::StringRef(kSrAccept));
        if (!ready)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(unavailable));
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "AcceptParty"); };
        b.AddItem(ControlId::Structural("party/btn/accept"), std::move(vt));
    }
    return b.Build();
}

void* ProbePartySelect()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler(kHandler);
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

std::string PartySelectName()
{
    return Vocab::ScreenSquadSelection;
}

// Left/Right wrap around the row, as the movie's DPad does; Up/Down get the movie's answer to a key
// it doesn't handle, guierror.
void PartySelectEdge(GraphDir dir)
{
    if (gState.CurKey.StructuralKey.rfind("party/member", 0) != 0)
        return;
    if (dir == GraphDir::Left)
        gState.NextSuggestedMove = ControlId::Structural("party/member" + std::to_string(kMembers - 1));
    else if (dir == GraphDir::Right)
        gState.NextSuggestedMove = ControlId::Structural("party/member0");
    else
        InputArbiter::InjectKey(VK_UP);
}

} // namespace

const Recipe kPartySelectRecipe{"squad selection", ProbePartySelect, BuildPartySelect, PartySelectName, PartySelectEdge};

} // namespace Recipes
} // namespace Navigator
