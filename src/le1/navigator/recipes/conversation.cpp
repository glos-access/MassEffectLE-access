// Conversation recipe — the reply wheel. docs/surfaces/conversation.md has the map: wheel slots,
// the handler's mouse-vector arrow, and what each vanilla key does.
//
// Keys (agreed with the player 2026-11-12):
//   wheel up     arrows move between replies (the game's arrow follows, with its own sound)
//                Enter     = left click: queue the reply, the current line plays out (default)
//                Backspace = vanilla Space: pick the reply AND skip the current line
//                Space     = the game's own (the same pick-and-skip)
//   line playing Enter     = left click: bring the wheel up early
//                Backspace = vanilla Space: skip the line
//                Space     = the game's (also skips)
//
// Parity with the screen, nothing more: the wheel shows only paraphrases, so Shepard's full line
// is NOT offered (a sighted player first sees it as the subtitle once it is spoken). What IS on
// screen alongside the wheel is the NPC's last line — the movie lifts that subtitle above the
// wheel — so it is a read-only item at the top of the list while it shows.
// Ambient barks leave the panel input-disabled; then nothing here is claimed.

#include "navigator/recipes.h"

#include "game/game_ui.h"
#include "input_arbiter.h"
#include "log.h"
#include "navigator/navigator.h"
#include "vocab.h"

#include <windows.h>

#include <atomic>
#include <memory>
#include <string>

namespace Navigator {
namespace Recipes {
namespace {

// Reading order: the right column top to bottom, then the left (Flash slot numbers).
constexpr int kSlotOrder[] = {5, 0, 1, 4, 3, 2};

// Flash nMode values (frame_1/DoAction.as).
constexpr int kModeInvestigate = 1;
constexpr int kModeCharm = 2;
constexpr int kModeIntimidate = 3;
constexpr int kModeIllegal = 4;

std::string SlotPath(int slot)
{
    return "ConversationWheel.Con" + std::to_string(slot);
}

bool WheelVisible(void* panel)
{
    return GameUI::FlashBool(panel, "ConversationWheel._visible");
}

// ---- state shared with the key predicates (read inside the window procedure) ----

std::atomic<bool> gConvLive{false}; // a real conversation's panel has input

// ---- picking ----
//
// The arrow moves on the game's NEXT Update after ConversationAim, and both vanilla pick paths
// (SelectConversationSegment, the movie's Space handler) act on the slot under the arrow. So a
// pick whose slot the arrow hasn't reached yet waits for it, briefly.

enum class PickKind { Queue, Skip };

struct Pending {
    int slot = -1;
    PickKind kind = PickKind::Queue;
    uint64_t deadline = 0;
};
Pending gPending;

void DoPick(void* handler, PickKind kind)
{
    if (kind == PickKind::Queue)
        GameUI::ConversationSelect(handler);
    else
        InputArbiter::InjectKey(VK_SPACE);
}

void Pick(void* panel, void* handler, int slot, PickKind kind)
{
    GameUI::ConversationAim(handler, slot);
    if (GameUI::FlashInt(panel, "m_nSelectedSegment") == slot) {
        DoPick(handler, kind);
        return;
    }
    gPending = {slot, kind, GetTickCount64() + 500};
}

void PumpPending()
{
    if (gPending.slot < 0)
        return;
    GameUI::ConversationInfo conv = GameUI::Conversation();
    if (!conv.live || !WheelVisible(conv.panel)) {
        gPending.slot = -1;
        return;
    }
    if (GameUI::FlashInt(conv.panel, "m_nSelectedSegment") == gPending.slot) {
        DoPick(conv.handler, gPending.kind);
        gPending.slot = -1;
    } else if (GetTickCount64() > gPending.deadline) {
        LOG_WARN("Conversation: arrow never reached slot %d — pick dropped", gPending.slot);
        gPending.slot = -1;
    }
}

// ---- the recipe ----

void* ProbeConversation()
{
    GameUI::ConversationInfo conv = GameUI::Conversation();
    if (!conv.live || !conv.focused || !WheelVisible(conv.panel))
        return nullptr;
    return conv.panel;
}

std::unique_ptr<GraphRender> BuildConversation()
{
    void* panel = gScreen;
    GameUI::ConversationInfo conv = GameUI::Conversation();
    if (conv.panel != panel || !conv.handler)
        return nullptr;
    void* handler = conv.handler;
    const int selected = GameUI::FlashInt(panel, "m_nSelectedSegment");
    const std::string prefix = conv.investigateMenu ? "investigate/" : "reply/";

    GraphBuilder b(&gState.Expanded);

    // The NPC's line still on screen above the wheel. Keyed on its text, so a new line is a new
    // node; focus never lands here on its own (the start is the game's arrow, else the first
    // reply), Up reaches it.
    GameUI::SubtitleInfo sub = GameUI::CurrentSubtitle();
    if (!sub.text.empty())
        b.AddLabel(ControlId::Structural("line/" + sub.text), [text = sub.text]() { return text; });

    std::string logLine;
    ControlId startId, firstReply;
    for (int slot : kSlotOrder) {
        const std::string path = SlotPath(slot);
        if (!GameUI::FlashBool(panel, path + "._visible"))
            continue;
        std::string text = GameUI::FlashString(panel, path + ".Text.text");
        if (text.empty())
            continue;
        const int mode = GameUI::FlashInt(panel, path + ".nMode");

        std::string detail = Vocab::WheelPlace[slot];
        if (mode == kModeCharm)
            detail = std::string(Vocab::ReplyCharm) + ", " + detail;
        else if (mode == kModeIntimidate)
            detail = std::string(Vocab::ReplyIntimidate) + ", " + detail;
        else if (mode == kModeIllegal) {
            // Greyed out: the charm / intimidate colour is gone, only the slot tells which it was
            // (upper left = charm, lower left = intimidate on the main wheel). The reason (points
            // needed) is never on screen, so neither is it here.
            std::string what = Vocab::ReplyUnavailable;
            if (!conv.investigateMenu && slot == 4)
                what = std::string(Vocab::ReplyCharm) + ", " + what;
            else if (!conv.investigateMenu && slot == 2)
                what = std::string(Vocab::ReplyIntimidate) + ", " + what;
            detail = what + ", " + detail;
        }
        (void)kModeInvestigate; // its label already says "Investigate"

        // Keyed on the text too: the investigate submenu, or the next wheel, is a new node.
        ControlId id = ControlId::Structural(prefix + std::to_string(slot) + "/" + text);
        gWriteBack[id.StructuralKey] = [handler, slot]() { GameUI::ConversationAim(handler, slot); };

        NodeVtable vt;
        vt.Announcements.emplace_back(NodeAnnouncement::Static(text));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.Announcements.emplace_back(NodeAnnouncement::Static(detail));
        vt.OnActivate = [panel, handler, slot]() { Pick(panel, handler, slot, PickKind::Queue); };
        vt.OnSecondary = [panel, handler, slot]() { Pick(panel, handler, slot, PickKind::Skip); };
        if (slot == selected)
            startId = id;
        else if (!firstReply.IsValid())
            firstReply = id;
        b.AddItem(std::move(id), std::move(vt));
        logLine += " [" + std::to_string(slot) + ":" + text + " m" + std::to_string(mode) + "]";
    }
    if (logLine.empty())
        return nullptr;
    // When the wheel opens the arrow is often on no slot yet; the builder's fallback (the first
    // node) would then be the NPC's line, which the subtitle reader has already spoken.
    b.SetStart(startId.IsValid() ? startId : firstReply);

    static std::string sLogged;
    if (logLine != sLogged) {
        sLogged = logLine;
        LOG_INFO("Conversation: %s wheel, arrow on %d:%s", conv.investigateMenu ? "investigate" : "reply",
            selected, logLine.c_str());
    }
    std::unique_ptr<GraphRender> render = b.Build();

    // "n of m" counts replies only: the NPC's line sits above them in the arrow order but is not
    // one of the choices. It is declared first, so every reply moves down by one.
    if (!sub.text.empty()) {
        if (GraphNode* line = render->NodeAt(ControlId::Structural("line/" + sub.text))) {
            line->PositionIndex = line->PositionCount = 0;
            for (GraphNode* node : render->Order) {
                if (node == line || node->PositionCount == 0)
                    continue;
                node->PositionIndex--;
                node->PositionCount--;
                if (node->PositionCount < 2) // a lone reply gets no "1 of 1", as the builder does
                    node->PositionIndex = node->PositionCount = 0;
            }
        }
    }
    return render;
}

std::string ConversationName()
{
    return Vocab::ScreenReplies;
}

} // namespace

const Recipe kConversationRecipe{"conversation", ProbeConversation, BuildConversation, ConversationName,
    /*OnEdge*/ nullptr, /*readAll*/ false, /*interruptOnAttach*/ false};

void ConversationInit()
{
    using namespace InputArbiter;
    // Active only while no recipe is attached: with the wheel up the graph's own Enter /
    // Backspace (the node's OnActivate / OnSecondary) take over.
    auto lineKeys = []() { return gConvLive.load() && !Navigator::IsAttached(); };
    auto onPress = [](void (*fn)()) {
        return [fn](const KeyEvent& e) {
            if (e.down && !e.repeat)
                fn();
        };
    };
    RegisterClaim({VK_RETURN, ModNone, lineKeys, onPress([] {
        GameUI::ConversationInfo conv = GameUI::Conversation();
        if (conv.live)
            GameUI::ConversationSelect(conv.handler);
    }), "conversation: show replies (left click)"});
    RegisterClaim({VK_BACK, ModNone, lineKeys, onPress([] { InputArbiter::InjectKey(VK_SPACE); }),
        "conversation: skip line (vanilla Space)"});
}

void ConversationTick()
{
    GameUI::ConversationInfo conv = GameUI::Conversation();
    const bool live = conv.live && conv.focused;
    if (live != gConvLive.load())
        LOG_INFO("Conversation: %s", live ? "player conversation started" : "player conversation over");
    gConvLive = live;
    PumpPending();
}

} // namespace Recipes
} // namespace Navigator
