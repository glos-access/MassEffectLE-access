// Character record (the pause wheel's Squad page, where talent points are spent on level up):
// GUI_SF_CharacterRecord.PC_CharacterRecord (BioSFHandler_PCCharacterRecord); and the one-time
// class specialization picker, GUI_SF_CharacterRecord.Specialization (BioSFHandler_Specialization).
// docs/surfaces/character-record.md has the map.
//
// Layout: stop 1 = the talent grid, one row per talent in the movie's order: the talent (name,
// ranks bought of its total, "locked"), then its rank boxes left to right (rank N, bought /
// available / locked, the power a rank unlocks). Up/Down keep the column, as the movie's DPad keeps
// nSelectedRank. Focus = the talent's / rank's own mouse rollover (HoverOnTalent: highlight, the
// description box). Enter = BuyTalent (CharRecBuyRank, or guierror without points), Backspace =
// the row's remove-point button (RemoveTalent), Space = the description box's text. Stop 2 = the
// record: name, class, level, health, experience, paragon / renegade, points, face code. Stop 3 =
// the squad member switch (when the squad has members), stop 4 = Auto Level Up, Undo Talent
// Points, Toggle Helmet, Back — all through the movie's own click functions, so the sounds come
// with them.

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "log.h"
#include "speech.h"
#include "vocab.h"

#include <memory>
#include <string>

namespace Navigator {
namespace Recipes {
namespace {

// ---- character record ----

constexpr const char* kRecordHandler = "BioSFHandler_PCCharacterRecord";
constexpr int kStateBuyable = 1, kStateBought = 2; // the movie's STATE_* (0 = locked)

constexpr int kSrPoints = 103242; // "Points:" (static text beside the counter)
constexpr int kSrBack = 103236;   // "Back" (the exit button is art; the controller legend's B)

// The line spoken after an activation (NodeVtable::StateText), set by the action itself.
std::string gResult;

// CreateTalentList attaches "content0" + i under talentHold (content00 .. content09, content010 ..).
std::string Talent(int i)
{
    return "talentHold.content0" + std::to_string(i);
}

std::string Rank(int i, int r)
{
    return Talent(i) + ".BlockHold.rank" + std::to_string(r);
}

int RankCount(void* panel, int i)
{
    return GameUI::FlashInt(panel, Talent(i) + ".lstRankElements.length");
}

int Bought(void* panel, int i)
{
    int n = 0;
    const int ranks = RankCount(panel, i);
    for (int r = 0; r < ranks; r++)
        if (GameUI::FlashInt(panel, Rank(i, r) + ".nState") == kStateBought)
            n++;
    return n;
}

int Points(void* panel)
{
    return GameUI::FlashInt(panel, "nAvailablePoints");
}

std::string PointsLine(void* panel)
{
    std::string label = GameUI::StringRef(kSrPoints);
    return (label.empty() ? std::string("Points:") : label) + " " + std::to_string(Points(panel));
}

std::string RankLine(void* panel, int i)
{
    return Vocab::TalentRank(Bought(panel, i), RankCount(panel, i));
}

std::string StringRefOf(void* panel, const std::string& path)
{
    const int id = GameUI::FlashInt(panel, path);
    return id > 0 ? GameUI::StringRef(id) : std::string();
}

// "Shepard, Soldier, Level 5. Points: 3" — what a sighted player reads at the top of the record.
std::string Summary(void* panel)
{
    std::string s = FlashText(panel, "InputName.text");
    for (const char* field : {"InputDescription.text", "InputLevel.text"}) {
        std::string part = FlashText(panel, field);
        if (!part.empty())
            s += (s.empty() ? "" : ", ") + part;
    }
    return s + ". " + PointsLine(panel);
}

// Move the movie's highlight (and its description box) to talent i, the way the mouse does.
void HoverTalent(void* panel, int i)
{
    const bool inRanks = GameUI::FlashBool(panel, "bInRanks");
    const int sel = GameUI::FlashInt(panel, "nSelectedTalent");
    if (sel == i && !inRanks)
        return;
    if (inRanks && sel >= 0) // leave the rank boxes first: its rollout clears bInRanks
        GameUI::FlashInvoke(panel, Rank(sel, GameUI::FlashInt(panel, "nSelectedRank")) + ".onRollOut");
    GameUI::FlashInvoke(panel, Talent(i) + ".leftHover.onRollOver");
}

void HoverRank(void* panel, int i, int r)
{
    if (GameUI::FlashBool(panel, "bInRanks") && GameUI::FlashInt(panel, "nSelectedTalent") == i &&
        GameUI::FlashInt(panel, "nSelectedRank") == r)
        return;
    // The rank's rollover ignores the mouse once the movie has seen a key; our keys never reach it,
    // but a stray one might have.
    GameUI::FlashSetBool(panel, "bUsingKeyboard", false);
    GameUI::FlashInvoke(panel, Rank(i, r) + ".onRollOver");
}

// Enter on a talent or one of its ranks: the movie's BuyTalent buys the talent's next rank.
void Buy(void* panel, int i)
{
    if (GameUI::FlashInt(panel, "nSelectedTalent") != i)
        HoverTalent(panel, i);
    const int before = Bought(panel, i);
    GameUI::FlashInvoke(panel, "BuyTalent");
    const int after = Bought(panel, i);
    if (after != before)
        gResult = RankLine(panel, i) + ", " + PointsLine(panel);
    else if (Points(panel) <= 0)
        gResult = Vocab::NoTalentPoints; // the movie answers with guierror
    else if (after >= RankCount(panel, i))
        gResult = Vocab::TalentMaxed;
    else if (!GameUI::FlashBool(panel, Talent(i) + ".bUnlocked"))
        gResult = Vocab::TalentLocked;
    else
        gResult = Vocab::TalentNotAvailable;
}

// Backspace: the row's "-" button (RemoveTalent, the InvStartPreviewing sound). It only takes back
// points spent since the screen opened; the handler ignores the rest.
void Remove(void* panel, int i)
{
    const int before = Bought(panel, i);
    GameUI::FlashInvoke(panel, Talent(i) + ".removePoint.onPress");
    gResult = Bought(panel, i) != before ? RankLine(panel, i) + ", " + PointsLine(panel) : std::string();
}

std::function<void()> Speak(std::string text)
{
    return [text = std::move(text)]() {
        if (!text.empty())
            Speech::Speak(text, /*interrupt*/ true);
    };
}

NodeVtable Button(const std::string& label)
{
    NodeVtable vt;
    vt.Type = &ButtonType();
    vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
    vt.Announcements.back().Kind = AnnouncementKinds::Label;
    return vt;
}

void AddTalents(GraphBuilder& b, void* panel, int talents)
{
    const int selected = GameUI::FlashInt(panel, "nSelectedTalent");
    for (int i = 0; i < talents; i++) {
        const std::string key = "cr/talent" + std::to_string(i);
        const int ranks = RankCount(panel, i);
        const bool unlocked = GameUI::FlashBool(panel, Talent(i) + ".bUnlocked");

        b.StartRow("talents");
        {
            NodeVtable vt = Button(FlashText(panel, Talent(i) + ".InputTalentName.text"));
            vt.Announcements.emplace_back([panel, i]() { return RankLine(panel, i); }, /*live*/ true,
                AnnouncementKinds::Value);
            if (!unlocked)
                vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::TalentLocked));
            // The description box: unlock requirements above the description while locked
            // (SetTalentSelected).
            std::string desc = StringRefOf(panel, Talent(i) + ".srTalentDescription");
            std::string unlock = GameUI::FlashString(panel, Talent(i) + ".sUnlockDetails");
            if (!unlocked && !unlock.empty())
                desc = unlock + "\n" + desc;
            vt.OnTooltip = Speak(desc);
            vt.OnActivate = [panel, i]() { Buy(panel, i); };
            vt.OnSecondary = [panel, i]() { Remove(panel, i); };
            vt.StateText = []() { return gResult; };
            gWriteBack[key] = [panel, i]() { HoverTalent(panel, i); };
            if (i == (selected < 0 ? 0 : selected))
                b.SetStart(ControlId::Structural(key));
            b.AddItem(ControlId::Structural(key), std::move(vt));
        }
        for (int r = 0; r < ranks; r++) {
            const std::string rank = Rank(i, r);
            const std::string rkey = key + "/rank" + std::to_string(r);
            NodeVtable vt = Button(Vocab::RankNumber(r + 1));
            vt.Announcements.emplace_back(
                [panel, rank]() {
                    switch (GameUI::FlashInt(panel, rank + ".nState")) {
                    case kStateBought: return std::string(Vocab::RankBought);
                    case kStateBuyable: return std::string(Vocab::RankAvailable);
                    default: return std::string(Vocab::RankLocked);
                    }
                },
                /*live*/ true, AnnouncementKinds::Value);
            // A rank that unlocks a power or ability shows its name in the zoomed highlight.
            if (GameUI::FlashBool(panel, rank + ".bExpands")) {
                std::string zoom = StringRefOf(panel, rank + ".srRankZoomText");
                if (!zoom.empty())
                    vt.Announcements.emplace_back(NodeAnnouncement::Static(zoom));
            }
            std::string desc = StringRefOf(panel, rank + ".srRankDescription");
            std::string unlock = StringRefOf(panel, rank + ".srRankUnlockText");
            vt.OnTooltip = Speak(unlock.empty() ? desc : unlock + "\n" + desc);
            vt.OnActivate = [panel, i]() { Buy(panel, i); };
            vt.OnSecondary = [panel, i]() { Remove(panel, i); };
            vt.StateText = []() { return gResult; };
            gWriteBack[rkey] = [panel, i, r]() { HoverRank(panel, i, r); };
            b.AddItem(ControlId::Structural(rkey), std::move(vt));
        }
        b.EndRow();
    }
}

void AddRecord(GraphBuilder& b, void* panel)
{
    auto line = [&b](const std::string& key, std::string text) {
        if (!text.empty())
            b.AddLabel(ControlId::Structural("cr/info/" + key), [text]() { return text; });
    };
    std::string who = FlashText(panel, "InputName.text");
    for (const char* field : {"InputDescription.text", "InputLevel.text"}) {
        std::string part = FlashText(panel, field);
        if (!part.empty())
            who += (who.empty() ? "" : ", ") + part;
    }
    line("name", who);
    line("health", FlashText(panel, "TextHealth.text") + " " + FlashText(panel, "InputCurrentHealth.text") + " / " +
                       FlashText(panel, "InputMaxHealth.text"));
    if (FlashVisible(panel, "XPDetails"))
        line("xp", FlashText(panel, "XPText.text") + " " + FlashText(panel, "XPDetails.text"));
    // The morality bars (Shepard only): frame = percent + 1.
    for (const char* bar : {"Paragon", "Renegade"}) {
        const std::string clip = bar;
        if (!FlashVisible(panel, clip))
            continue;
        const int frame = GameUI::FlashInt(panel, clip + "." + clip + "Bar._currentframe");
        line(clip, FlashText(panel, clip + ".textBox.text") + " " + Vocab::Percent(frame > 0 ? frame - 1 : 0));
    }
    line("points", PointsLine(panel));
    line("facecode", FlashText(panel, "InputFaceCode.text"));
}

void AddSquad(GraphBuilder& b, void* panel)
{
    if (!FlashVisible(panel, "switchTeam"))
        return;
    const int current = GameUI::FlashInt(panel, "CurrentSelectedChar");
    b.StartRow();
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
        // SwitchToChar: SetSelectecChar → the handler swaps the pawn (ChangeCharacter sound); the
        // new record arrives a few frames later and the build announces it.
        const std::string fn = "selectChar" + std::to_string(n) + "OnPress";
        vt.OnActivate = [panel, fn]() { GameUI::FlashInvoke(panel, fn); };
        b.AddItem(ControlId::Structural("cr/squad" + std::to_string(n)), std::move(vt));
    }
    b.EndRow();
}

void AddButtons(GraphBuilder& b, void* panel)
{
    {
        NodeVtable vt = Button(FlashText(panel, "autoLevelBtn.textMC.textBox.text"));
        if (Points(panel) <= 0)
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Unavailable));
        vt.OnActivate = [panel]() {
            GameUI::FlashInvoke(panel, "autoLevelOnPress");
            gResult = PointsLine(panel);
        };
        vt.StateText = []() { return gResult; };
        b.AddItem(ControlId::Structural("cr/btn/auto"), std::move(vt));
    }
    {
        NodeVtable vt = Button(FlashText(panel, "undoBtn.textMC.textBox.text"));
        if (!GameUI::FlashBool(panel, "isResetActive"))
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Unavailable));
        // The movie sends CancelCharRecChanges even with nothing to undo; the handler re-reads.
        vt.OnActivate = [panel]() {
            GameUI::FlashInvoke(panel, "UndoOnPress");
            gResult = PointsLine(panel);
        };
        vt.StateText = []() { return gResult; };
        b.AddItem(ControlId::Structural("cr/btn/undo"), std::move(vt));
    }
    {
        NodeVtable vt = Button(FlashText(panel, "PCToggleHelmMC.textMC.textBox.text"));
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "toggleHelmetOnPress"); };
        b.AddItem(ControlId::Structural("cr/btn/helmet"), std::move(vt));
    }
    {
        std::string back = GameUI::StringRef(kSrBack);
        NodeVtable vt = Button(back.empty() ? std::string(Vocab::Back) : back);
        // exitOnPress → ExitUI: ConfirmCommitCharRecChanges (the PC handler applies the points and
        // closes) + ReturnToBrowser — Esc does the same.
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "exitOnPress"); };
        b.AddItem(ControlId::Structural("cr/btn/back"), std::move(vt));
    }
}

// The record of another squad member arrives a few frames after the switch: say who it is now.
void AnnounceCharacterChange(void* panel)
{
    static void* sPanel = nullptr;
    static std::string sName;
    std::string name = FlashText(panel, "InputName.text");
    if (panel != sPanel) {
        sPanel = panel;
        sName = name;
        return;
    }
    if (name.empty() || name == sName)
        return;
    sName = name;
    Speech::Speak(Summary(panel), /*interrupt*/ true);
}

std::unique_ptr<GraphRender> BuildRecord()
{
    void* panel = gScreen;
    const int talents = GameUI::FlashInt(panel, "lstTalentElements.length");
    if (talents <= 0 || FlashText(panel, "InputName.text").empty())
        return nullptr; // InitializeCharacterRecord not answered yet

    static void* sLogged = nullptr;
    if (sLogged != panel) {
        sLogged = panel;
        LOG_INFO("CharacterRecord: %d talents, points %d, selected %d, squad switch %d", talents, Points(panel),
            GameUI::FlashInt(panel, "nSelectedTalent"), FlashVisible(panel, "switchTeam"));
    }
    AnnounceCharacterChange(panel);

    GraphBuilder b(&gState.Expanded);
    b.BeginStop("talents");
    AddTalents(b, panel, talents);
    b.BeginStop("record");
    AddRecord(b, panel);
    b.BeginStop("squad");
    AddSquad(b, panel);
    b.BeginStop("buttons");
    AddButtons(b, panel);
    return b.Build();
}

void* ProbeRecord()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler(kRecordHandler);
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

std::string RecordName()
{
    std::string summary = Summary(gScreen);
    return std::string(Vocab::ScreenSquadRecord) + ". " + summary;
}

// ---- specialization ----

constexpr const char* kSpecHandler = "BioSFHandler_Specialization";

std::string SpecOption(int i)
{
    return "specializationMC.textMC" + std::to_string(i);
}

std::unique_ptr<GraphRender> BuildSpecialization()
{
    void* panel = gScreen;
    // populateSpecializations fills the names and the two descriptions in one call.
    if (FlashText(panel, SpecOption(1) + ".textBoxMC.textBox.text").empty())
        return nullptr;
    const int selected = GameUI::FlashInt(panel, "guiSelection");

    GraphBuilder b(&gState.Expanded);
    b.BeginStop("options");
    for (int i = 0; i < 2; i++) {
        const std::string key = "spec/option" + std::to_string(i);
        NodeVtable vt = Button(FlashText(panel, SpecOption(i) + ".textBoxMC.textBox.text"));
        if (i == selected) {
            vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Selected));
            vt.Announcements.back().Kind = AnnouncementKinds::Selected;
        }
        vt.OnTooltip = Speak(FlashText(panel, FlashElement(panel, "strArrInfoBottom", i)));
        // Focus = the option's own click (guiSelection, the CharacterCreateMove sound, the story
        // box); Enter = the movie's Enter (guiChangeStart: the choice is final).
        gWriteBack[key] = [panel, i]() {
            if (GameUI::FlashInt(panel, "guiSelection") != i)
                GameUI::FlashInvoke(panel, SpecOption(i) + ".onPress");
        };
        vt.OnActivate = [panel, i]() {
            if (GameUI::FlashInt(panel, "guiSelection") != i)
                GameUI::FlashInvoke(panel, SpecOption(i) + ".onPress");
            GameUI::FlashInvoke(panel, "acceptBTN.onPress");
        };
        if (i == selected)
            b.SetStart(ControlId::Structural(key));
        b.AddItem(ControlId::Structural(key), std::move(vt));
    }
    {
        NodeVtable vt = Button(FlashText(panel, "acceptBTN.textMC.textBox.text"));
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "acceptBTN.onPress"); };
        b.AddItem(ControlId::Structural("spec/accept"), std::move(vt));
    }
    return b.Build();
}

void* ProbeSpecialization()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler(kSpecHandler);
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

// The movie's own heading ("Select Specialization Class").
std::string SpecializationName()
{
    std::string top = FlashText(gScreen, "infoTextTop.text");
    return top.empty() ? std::string(Vocab::ScreenSpecialization) : top;
}

} // namespace

const Recipe kCharacterRecordRecipe{"character record", ProbeRecord, BuildRecord, RecordName};
const Recipe kSpecializationRecipe{"specialization", ProbeSpecialization, BuildSpecialization, SpecializationName};

} // namespace Recipes
} // namespace Navigator
