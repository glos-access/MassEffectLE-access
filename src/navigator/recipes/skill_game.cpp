// The decryption / electronics skill game (BioSkillGame_PCHandler on GUI_SF_SkillGame.PCMiniGame).
// docs/surfaces/skill-game.md has the map these are built from.
//
// Two recipes over the one movie, by its nGameState: the pre-game box (GAME_START: Begin manual
// bypass / Cancel / Bypass using omni-gel) and the result banner (GAME_END: "Bypass Succeeded" /
// "Bypass Failed"). While the game itself runs (GAME_PLAYING) neither probes, the navigator stays
// detached and the arrows reach the movie.

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "log.h"

#include <memory>
#include <string>

namespace Navigator {
namespace Recipes {
namespace {

constexpr const char* kHandler = "BioSkillGame_PCHandler";
constexpr int kGameStart = 0;
constexpr int kGameEnd = 2;
constexpr int kSrDecrypting = 168968; // the baked title (decryptTxt), shown over every phase

void* ProbeState(int state)
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler(kHandler);
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    if (GameUI::FlashInt(info.panel, "nGameState") != state)
        return nullptr;
    return info.panel;
}

std::string Title(void* panel)
{
    std::string title = FlashText(panel, "decryptTxt.text");
    return title.empty() ? GameUI::StringRef(kSrDecrypting) : title;
}

// ---- pre-game box ----
//
// Three PCActionButtonManager elements in id order (= the on-screen order): A manual (start the
// game), B override (Cancel; also Esc), X cancel (finish with omni-gel). Hidden ones are both
// _visible = false and disabled in the manager; Down/Up in the movie run moveTabbedElement, which
// skips them, wraps, and plays the hover sound — so focus moves are replayed as Down/Up through
// GameList (the manager's nElementHighlighted is the game's cursor; -1 = nothing tabbed yet, and
// GameList never presses blind). Enter calls the button's own PreGameButton?OnPress (its sound,
// the fade-out, the fscommand).

struct PreGameButton {
    const char* key;
    int element;      // buttonManager id
    const char* text; // its label field
    const char* press;
};

constexpr PreGameButton kButtons[] = {
    {"manual", 0, "preGameButtonAText.text", "PreGameButtonAOnPress"},
    {"cancel", 1, "preGameButtonBText.text", "PreGameButtonBOnPress"},
    {"omnigel", 2, "preGameButtonXText.text", "PreGameButtonXOnPress"},
};

std::unique_ptr<GraphRender> BuildPreGame()
{
    void* panel = gScreen;
    if (GameUI::FlashInt(panel, "buttonManager.aElements.length") < 3)
        return nullptr; // movie still constructing
    const int highlighted = GameUI::FlashInt(panel, "buttonManager.nElementHighlighted");

    GraphBuilder b(&gState.Expanded);
    GameList::Begin();
    std::string logged;
    for (const PreGameButton& btn : kButtons) {
        const std::string element = FlashElement(panel, "buttonManager.aElements", btn.element);
        if (!GameUI::FlashBool(panel, element + ".visible") || !GameUI::FlashBool(panel, element + ".enabled"))
            continue;
        std::string label = FlashText(panel, btn.text);
        if (label.empty())
            label = btn.key;
        logged += std::string(" [") + label + "]";

        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.OnActivate = [panel, press = btn.press]() { GameUI::FlashInvoke(panel, press); };
        GameList::AddRow(b, std::string("skill/") + btn.key, std::move(vt), btn.element == highlighted, 0);
    }

    static std::string sLogged;
    if (logged != sLogged) {
        sLogged = logged;
        LOG_INFO("SkillGame: pre-game buttons%s, highlighted %d, doNotUseSalvage %d", logged.c_str(),
            highlighted, GameUI::FlashBool(panel, "_bDoNotUseSalvage") ? 1 : 0);
    }
    return b.Build();
}

void* ProbePreGame()
{
    void* panel = ProbeState(kGameStart);
    if (panel && !GameUI::FlashBool(panel, "MiniTitle._visible"))
        return nullptr; // faded out: a press is on its way
    return panel;
}

std::string PreGameName()
{
    return Title(gScreen);
}

// ---- result banner ----
//
// StartEndSequence writes gameTextSuccess / gameTextFail into TextMC.AnimationMC.textBox and plays
// its EndGame animation; the movie then reports to script (EndGameFromEndFrame) and the panel
// closes. Read-only.

std::unique_ptr<GraphRender> BuildResult()
{
    void* panel = gScreen;
    std::string text = FlashText(panel, "TextMC.AnimationMC.textBox.text");
    if (text.empty())
        text = FlashText(panel, GameUI::FlashInt(panel, "nPlayerWin") ? "gameTextSuccess" : "gameTextFail");
    if (text.empty())
        return nullptr;
    GraphBuilder b(&gState.Expanded);
    b.AddLabel(ControlId::Structural("skill/result/" + text), [text]() { return text; });
    return b.Build();
}

void* ProbeResult()
{
    return ProbeState(kGameEnd);
}

std::string NoName()
{
    return {};
}

} // namespace

const Recipe kSkillGameRecipe{"skill game", ProbePreGame, BuildPreGame, PreGameName};
const Recipe kSkillGameResultRecipe{"skill game result", ProbeResult, BuildResult, NoName, nullptr, /*readAll*/ true};

} // namespace Recipes
} // namespace Navigator
