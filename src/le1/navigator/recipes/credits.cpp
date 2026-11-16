// Credits (BioSFHandler_Credits on GUI_SF_Utility.Credits): from the main menu, the extras menu or
// the end of the game. docs/surfaces/credits.md.
//
// Not a graph screen: nothing to navigate, Esc (the movie's own key) ends them. They are read
// along at the game's pace: each fading card as it comes up (the handler's nCreditIndex), then
// each scrolling section as its top enters the screen (credits.scrollSections[i] in
// credits.scrollContainer). The text comes from the handler's own lists, which feed the movie in
// the same order.

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "speech.h"

#include <windows.h>

#include <cstdint>
#include <string>

namespace Navigator {
namespace Recipes {
namespace {

constexpr float kStageHeight = 720.0f; // the movie's own height (originalMovieHeight)
constexpr float kEnterMargin = 40.0f;  // a section is "on screen" once its top is this far in

struct ReadAlong {
    void* panel = nullptr;
    int card = -1;    // last fading card spoken
    int section = -1; // last scrolling section spoken
    bool first = true;
};
ReadAlong gCredits;

std::string Text(const GameUI::CreditSection& s)
{
    std::string names = s.names;
    for (std::size_t p; (p = names.find_first_of("|\r\n")) != std::string::npos;) {
        const std::size_t len = names.compare(p, 2, "\r\n") == 0 ? 2 : 1;
        names.replace(p, len, ", ");
    }
    std::string out;
    for (const std::string& part : {s.heading, s.title, names}) {
        if (part.empty())
            continue;
        if (!out.empty())
            out += ". ";
        out += part;
    }
    return out;
}

void Say(const std::string& text)
{
    if (text.empty())
        return;
    Speech::Speak(text, /*interrupt*/ gCredits.first);
    gCredits.first = false;
}

} // namespace

void CreditsTick()
{
    static uint64_t sNext = 0;
    const uint64_t now = GetTickCount64();
    if (now < sNext)
        return;
    sNext = now + 100;

    const GameUI::PanelInfo info = GameUI::FindPanelByHandler("BioSFHandler_Credits");
    if (!info.panel || !info.visible) {
        gCredits = {};
        return;
    }
    void* panel = info.panel;
    if (panel != gCredits.panel)
        gCredits = {panel};

    const GameUI::CreditsData data = GameUI::Credits(info.handler);
    const int sections = GameUI::FlashInt(panel, "credits.scrollSections.length");

    if (sections <= 0) {
        // The cards: one at a time, set by setFlashingCredit once the movie has initialised.
        const int card = data.flashIndex;
        if (card != gCredits.card && card >= 0 && card < static_cast<int>(data.flashing.size())
            && !FlashText(panel, "credits.fadeCreditField.titleTxt.text").empty()) {
            gCredits.card = card;
            Say(Text(data.flashing[card]));
        }
        return;
    }

    // The scroll: every section whose top has come up into view, in order (several can enter
    // between two polls; none is skipped).
    const float containerY = GameUI::FlashFloat(panel, "credits.scrollContainer._y");
    const int count = sections < static_cast<int>(data.scrolling.size()) ? sections : static_cast<int>(data.scrolling.size());
    for (int i = gCredits.section + 1; i < count; i++) {
        const float top = containerY + GameUI::FlashFloat(panel, FlashElement(panel, "credits.scrollSections", i) + "._y");
        if (top > kStageHeight - kEnterMargin)
            break;
        gCredits.section = i;
        Say(Text(data.scrolling[i]));
    }
}

} // namespace Recipes
} // namespace Navigator
