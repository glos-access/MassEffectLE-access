// Achievements (BioSFHandler_Achievement on gui_sf_achievement / GUI_SF_Achievement.PC_Achievement),
// from the main menu. docs/surfaces/achievements.md.
//
// The movie is a carousel of medals: the centred one shows its title and its text (how to earn
// it, or what was done once earned), its medal lit when earned. Left / Right (PageUp / PageDown)
// turn it with the AchievementsScroll sound, wrapping; Esc / the Exit button close it back to the
// main menu.
//
// Here the medals are one list in the handler's order (m_lstAchievements, what the carousel shows
// from its first medal on): title, earned or not, the text. Moving focus turns the carousel by
// replaying Left / Right to the movie (the shorter way round), so the vanilla sound plays and the
// centred medal is the spoken one.

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "input_arbiter.h"
#include "vocab.h"

#include <windows.h>

#include <string>
#include <vector>

namespace Navigator {
namespace Recipes {
namespace {

constexpr int kSrTitle = 134502; // the movie's titleString, "Achievements"

// The data index of the centred medal. PopulateAchievementItem puts achievement i on carousel
// element (i + 3) mod N (the first three elements hold the last three), and the slider centres
// element slotIndexArray[activeSlot].
int Centred(void* panel, int count)
{
    if (count <= 0)
        return -1;
    const int slot = GameUI::FlashInt(panel, "inventorySlider.activeSlot");
    const int element = GameUI::FlashInt(panel, FlashElement(panel, "inventorySlider.slotIndexArray", slot));
    return ((element - 3) % count + count) % count;
}

// Where our replayed presses will leave the carousel, while they are still landing.
struct Turn {
    int target = -1;
    ULONGLONG until = 0;
};
Turn gTurn;

void TurnTo(void* panel, int index, int count)
{
    const ULONGLONG now = GetTickCount64();
    const int from = (now < gTurn.until && gTurn.target >= 0) ? gTurn.target : Centred(panel, count);
    if (from < 0 || from == index)
        return;
    int delta = ((index - from) % count + count) % count; // forward (Right) steps
    if (delta > count / 2)
        delta -= count;
    for (int i = 0; i < (delta < 0 ? -delta : delta); i++)
        InputArbiter::InjectKey(delta > 0 ? VK_RIGHT : VK_LEFT);
    gTurn.target = index;
    gTurn.until = now + 500 + 100 * static_cast<ULONGLONG>(delta < 0 ? -delta : delta);
}

std::unique_ptr<GraphRender> BuildAchievements()
{
    void* panel = gScreen;
    const GameUI::PanelInfo info = GameUI::FindPanelByHandler("BioSFHandler_Achievement");
    const std::vector<GameUI::AchievementInfo> list = GameUI::Achievements(info.handler);
    if (list.empty())
        return nullptr; // not initialised yet (InitializeAchievements runs on the movie's first frame)
    const int count = static_cast<int>(list.size());
    const int centred = Centred(panel, count);

    GraphBuilder b(&gState.Expanded);
    b.BeginStop("medals");
    for (int i = 0; i < count; i++) {
        const GameUI::AchievementInfo& a = list[i];
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(a.title.empty() ? Vocab::UnnamedItem(i) : a.title));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.Announcements.emplace_back(
            NodeAnnouncement::Static(a.earned ? Vocab::AchievementEarned : Vocab::AchievementNotEarned));
        if (!a.text.empty())
            vt.Announcements.emplace_back(NodeAnnouncement::Static(a.text));
        const std::string key = "achievements/" + std::to_string(i);
        gWriteBack[key] = [panel, i, count]() { TurnTo(panel, i, count); };
        if (i == centred && GetTickCount64() >= gTurn.until)
            b.SetStart(ControlId::Structural(key));
        b.AddItem(ControlId::Structural(key), std::move(vt));
    }

    b.BeginStop("buttons");
    {
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Back));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "ExitGui"); };
        b.AddItem(ControlId::Structural("achievements/exit"), std::move(vt));
    }
    return b.Build();
}

void* ProbeAchievements()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler("BioSFHandler_Achievement");
    if (!info.panel || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

std::string AchievementsName()
{
    return GameUI::StringRef(kSrTitle);
}

} // namespace

const Recipe kAchievementsRecipe{"achievements", ProbeAchievements, BuildAchievements, AchievementsName};

} // namespace Recipes
} // namespace Navigator
