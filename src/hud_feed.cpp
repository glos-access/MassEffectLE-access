#include "hud_feed.h"

#include "game/game_ui.h"
#include "log.h"
#include "speech.h"
#include "vocab.h"

#include <windows.h>

#include <algorithm>
#include <string>
#include <vector>

namespace HudFeed {

namespace {

constexpr ULONGLONG kPollMs = 150;
constexpr int kMaxSlots = 128; // highestEventIndex only grows; slots are reused as entries fade

// What each context's icon shows, as the game's own strings (BioEventNotifier contexts;
// GUI_SF_HUD CreateIconDumpListItem). 0 = none.
constexpr int kContextName[] = {
    143385, // 0 Journal
    143384, // 1 Codex
    151385, // 2 Inventory
    143387, // 3 Level Up
    134572, // 4 Experience
    171472, // 5 Medi-gel
    171473, // 6 Omni-gel (salvage)
    134503, // 7 Credits
    169892, // 8 Grenades
    156472, // 9 Paragon
    156473, // 10 Renegade
    166288, // 11 Area Map
    167873, // 12 Ability
};

struct Slot {
    bool live = false;
    std::string said; // the line last spoken for this entry
};

ULONGLONG gPolledAt = 0;
std::vector<Slot> gSlots;

std::string ContextWord(int context)
{
    if (context < 0 || context >= static_cast<int>(std::size(kContextName)))
        return {};
    return GameUI::StringRef(kContextName[context]);
}

// The entry as the player sees it: the icon's meaning, then the text box. A count entry first
// shows the change, then racks its total up (oQuantity -> newQuantity): both are said.
std::string Line(void* panel, const std::string& mc, int context)
{
    std::string word = ContextWord(context);
    if (GameUI::FlashBool(panel, mc + ".performRack")) {
        int delta = GameUI::FlashInt(panel, mc + ".dQuantity");
        int total = GameUI::FlashInt(panel, mc + ".newQuantity");
        return Vocab::HudCount(word, delta, total);
    }
    std::string text = GameUI::FlashString(panel, mc + ".EventIcon.textFade.textFadeContent.textBox.text");
    if (text.empty())
        return word;
    if (word.empty() || text.find(word) != std::string::npos)
        return text;
    return word + ", " + text;
}

} // namespace

void OnTick()
{
    ULONGLONG now = GetTickCount64();
    if (now - gPolledAt < kPollMs)
        return;
    gPolledAt = now;
    GameUI::PanelInfo hud = GameUI::FindPanelByHandler("BioSFHandler_PCHUD");
    if (!hud.panel)
        hud = GameUI::FindPanelByHandler("BioSFHandler_HUD");
    if (!hud.panel || !hud.visible) {
        for (Slot& s : gSlots)
            s = Slot{};
        return;
    }
    int highest = std::clamp(GameUI::FlashInt(hud.panel, "highestEventIndex"), 0, kMaxSlots - 1);
    if (static_cast<int>(gSlots.size()) < highest + 1)
        gSlots.resize(highest + 1);
    for (int i = 0; i <= highest; i++) {
        Slot& slot = gSlots[i];
        std::string mc = "lstEventIcons." + std::to_string(i);
        if (!GameUI::FlashAvailable(hud.panel, mc + ".context")) {
            slot = Slot{};
            continue;
        }
        int context = GameUI::FlashInt(hud.panel, mc + ".context");
        std::string line = Line(hud.panel, mc, context);
        if (line.empty() || (slot.live && line == slot.said)) {
            slot.live = true;
            continue;
        }
        slot.live = true;
        slot.said = line;
        LOG_INFO("HudFeed: slot %d context %d: %s", i, context, line.c_str());
        Speech::Speak(line, false);
    }
}

} // namespace HudFeed
