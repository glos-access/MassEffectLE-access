#include "navigator/navigator.h"
#include "navigator/recipe.h"
#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "input_arbiter.h"
#include "log.h"
#include "speech.h"
#include "vocab.h"

#include <windows.h>

#include <atomic>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace Navigator {

using namespace LE1Access::Graph;
using namespace Recipes;

namespace Recipes {

const ControlType& ButtonType()
{
    static const ControlType type{
        /*Key*/ "button",
        /*Order*/ {AnnouncementKinds::Label, AnnouncementKinds::Role, AnnouncementKinds::Enabled,
            AnnouncementKinds::Value, AnnouncementKinds::Selected},
        /*Common*/ []() {
            return std::vector<NodeAnnouncement>{
                NodeAnnouncement([]() { return std::string(Vocab::RoleButton); }, false,
                    AnnouncementKinds::Role),
            };
        },
    };
    return type;
}

void* gScreen = nullptr;
GraphState gState;
std::unordered_map<std::string, std::function<void()>> gWriteBack;

} // namespace Recipes

namespace {

// Read by the claims' activeWhen predicates inside the window procedure, which may run on a
// different thread from the game tick in this engine build — hence atomic.
std::atomic<bool> gAttached{false};

const Recipe* gActive = nullptr;
const Recipe* gPending = nullptr;
int gSettle = 0;
uint64_t gLastPollMs = 0;
uint64_t gDetachMs = 0;

std::unique_ptr<KeyGraph> gGraph;
ControlId gLastSpoken;
std::unordered_map<std::string, std::string> gLiveBase;

// Research aid: every change of the manager's input-focus panel, so unknown screens show up in
// the log with their handler class and movie tag.
void* gLoggedFocusPanel = nullptr;

constexpr int kSettlePolls = 2;
constexpr uint64_t kPollIntervalMs = 100;

// ---- probe order: topmost screen first ----
//
// Like the XCOM 2 roster, this literal IS the rule: first match wins on a stacked screen, so a
// modal that can cover another screen must come before it.
const Recipe* const kRecipes[] = {
    // The message box is its own panel and takes input focus over whatever raised it.
    &kMessageBoxRecipe,
    &kSplashRecipe,
    // The death screen; "no save found" after Resume Last Save is a message box above it.
    &kGameOverRecipe,
    // LE1 Community Patch's Mod Settings Menu (ZOrder 356, over everything; its prologue exit
    // confirmation is a message box above).
    &kModSettingsRecipe,
    // Save/load opens over the main menu or the pause wheel's world; it holds input focus.
    &kSaveLoadRecipe,
    // The journal opens from the pause wheel and takes input focus over it.
    &kJournalRecipe,
    // The codex opens from the pause wheel (or the main menu's manual), same as the journal.
    &kCodexRecipe,
    // The area map opens from the pause wheel (or its key) over the world; the journal it opens
    // and its Return to Normandy Yes/No are probed first.
    &kAreaMapRecipe,
    // Loot opens over the world (or the inventory); its salvage Yes/No is a message box above.
    &kLootRecipe,
    // The store opens from a merchant's conversation; its Yes/No, "Insufficient Credits" and
    // inventory-full notices are message boxes above.
    &kShopRecipe,
    // The skill game opens over the world (the "low omni-gel" notice is a message box above).
    &kSkillGameRecipe,
    &kSkillGameResultRecipe,
    // Squad selection opens over the world; its Confirm Yes/No is a message box above.
    &kPartySelectRecipe,
    // The specialization picker is a one-time modal over the world; the character record (the
    // pause wheel's Squad page, level up) holds input focus over the wheel.
    &kSpecializationRecipe,
    &kCharacterRecordRecipe,
    // The inventory (the wheel's Equipment page) holds input focus over the wheel; loot opened
    // from it and its Yes/No boxes are probed first.
    &kInventoryRecipe,
    &kPauseMenuRecipe,
    // Achievements replace the main menu panel (closing them creates a new one).
    &kAchievementsRecipe,
    // Select Career (new game with an existing character) replaces the character creator.
    &kSelectCareerRecipe,
    &kMainMenuRecipe,
    &kOptionsRecipe,
    &kNewCharacterRecipe,
    &kConversationRecipe,
    // The HUD in command mode (Shift): the world paused behind it.
    &kSquadCommandRecipe,
    // The galaxy map's planet panel; its travel / survey message boxes are probed first.
    &kPlanetPanelRecipe,
};
static_assert(sizeof(kRecipes) / sizeof(kRecipes[0]) == Recipes::kRecipeCount,
    "a recipe was declared in recipes.h and not listed here — it would never be probed");

// ---- speech/focus plumbing ----

void WriteBackFocus(const GraphNode* node)
{
    if (!node)
        return;
    auto it = gWriteBack.find(node->Id.StructuralKey);
    if (it != gWriteBack.end() && it->second)
        it->second();
}

void RefreshLiveBaseline(const GraphNode* node)
{
    gLiveBase.clear();
    if (!node)
        return;
    std::vector<NodeAnnouncement> parts = GraphAnnouncer::EffectiveAnnouncements(node);
    for (std::size_t i = 0; i < parts.size(); i++) {
        if (!parts[i].Live || !parts[i].Text)
            continue;
        std::string key = parts[i].Kind.empty() ? ("#" + std::to_string(i)) : parts[i].Kind;
        gLiveBase[key] = parts[i].Text();
    }
}

void WatchLiveParts(const GraphNode* node)
{
    if (!node)
        return;
    std::vector<NodeAnnouncement> parts = GraphAnnouncer::EffectiveAnnouncements(node);
    for (std::size_t i = 0; i < parts.size(); i++) {
        if (!parts[i].Live || !parts[i].Text)
            continue;
        std::string key = parts[i].Kind.empty() ? ("#" + std::to_string(i)) : parts[i].Kind;
        std::string text = parts[i].Text();
        auto it = gLiveBase.find(key);
        if (it == gLiveBase.end()) {
            gLiveBase.emplace(std::move(key), std::move(text));
            continue;
        }
        if (it->second != text) {
            it->second = text;
            if (!text.empty())
                Speech::Speak(text);
        }
    }
}

// Speak a focus change once and remember it, so the differ stays quiet about it (spec A4).
void SpeakMove(const GraphNode* from, const GraphNode* to, const std::string& transition)
{
    if (!to)
        return;
    std::string line = GraphAnnouncer::Compose(from, to, transition);
    if (!line.empty())
        Speech::Speak(line, /*interrupt*/ true);
    gLastSpoken = to->Id;
    RefreshLiveBaseline(to);
}

void Detach()
{
    const char* name = gActive ? gActive->logName : "?";
    gAttached = false;
    gActive = nullptr;
    gPending = nullptr;
    gGraph.reset();
    gWriteBack.clear();
    gLiveBase.clear();
    gLastSpoken = {};
    gSettle = 0;
    gDetachMs = GetTickCount64();
    InputArbiter::SetPassAll(false);
    LOG_INFO("Navigator: detached from %s", name);
}

void Attach()
{
    gState = GraphState{};
    Recipes::GameList::Reset();
    gLastSpoken = {};
    gLiveBase.clear();
    if (gActive->OnAttach)
        gActive->OnAttach();
    // The write-back map is reset HERE, the single entry into Build(): it holds actions bound to
    // the render that produced them.
    gGraph = std::make_unique<KeyGraph>([]() {
        gWriteBack.clear();
        return gActive->Build();
    }, &gState);
    if (!gGraph->Rerender()) {
        gGraph.reset();
        return; // not readable yet — stay detached, poll again
    }
    gAttached = true;

    bool interrupt = gActive->interruptOnAttach; // a new screen's first line cuts off the old one
    auto say = [&interrupt](const std::string& line) {
        if (line.empty())
            return;
        Speech::Speak(line, interrupt);
        interrupt = false;
    };
    say(gActive->ScreenName());
    GraphNode* landing = gGraph->CurrentNode();
    if (gActive->readAllOnAttach) {
        GraphRender* render = gGraph->Current();
        for (const ControlId& id : KeyGraph::ComputeOrder(*render))
            if (GraphNode* node = render->NodeAt(id))
                say(GraphAnnouncer::ComposeFull(node));
    } else if (landing) {
        say(GraphAnnouncer::ComposeFull(landing));
    }
    if (landing) {
        gLastSpoken = landing->Id;
        RefreshLiveBaseline(landing);
        WriteBackFocus(landing);
    }

    if (gDetachMs) {
        LOG_INFO("Navigator: attached to %s — %llu ms after detach", gActive->logName,
            static_cast<unsigned long long>(GetTickCount64() - gDetachMs));
        gDetachMs = 0;
    } else {
        LOG_INFO("Navigator: attached to %s", gActive->logName);
    }
}

// After an activate/adjust: the action may have closed or rebuilt the screen. Revalidate, rebuild,
// and speak either the new landing or the node's fresh state.
void SpeakStateAfterChange()
{
    if (!gActive || gActive->Probe() != gScreen || !gGraph->Rerender()) {
        Detach();
        return;
    }
    GraphNode* node = gGraph->CurrentNode();
    if (!node)
        return;
    if (!(node->Id == gLastSpoken)) {
        GraphNode* from = gGraph->Current()->NodeAt(gLastSpoken);
        SpeakMove(from, node, "");
        WriteBackFocus(node);
        return;
    }
    if (node->Vtable.StateText) {
        std::string line = node->Vtable.StateText();
        if (!line.empty())
            Speech::Speak(line, /*interrupt*/ true);
        RefreshLiveBaseline(node);
    }
    // No StateText: the change may land a poll later (a key injected into the game), so keep the
    // old baseline and let the live watch speak the value when it actually changes.
}

void LogFocusPanel()
{
    GameUI::PanelInfo focus = GameUI::FocusPanel();
    if (focus.panel == gLoggedFocusPanel)
        return;
    gLoggedFocusPanel = focus.panel;
    if (!focus.panel) {
        LOG_INFO("Navigator: no input-focus panel");
        return;
    }
    LOG_INFO("Navigator: focus panel %p tag \"%s\" handler %s (visible %d, input disabled %d, modal %d)",
        focus.panel, focus.tag.c_str(), focus.handlerClass.c_str(), focus.visible,
        focus.inputDisabled, focus.modal);
}

// ---- key handlers (game thread, via the arbiter's drain) ----
//
// The arbiter drains before Navigator::OnTick, and the poll that revalidates the screen runs only
// every kPollIntervalMs: a key can land after the game closed the screen (HideSkillGame, a menu's
// own close) but before the poll noticed. Moving rebuilds the graph and actions call into the
// movie, both against gScreen — re-probe first, or Build() reads a torn-down movie and the engine
// dereferences null. Probes are written to be safe on a closing screen (they run every poll).
bool ScreenStillUp()
{
    if (!gGraph || !gActive)
        return false;
    if (gActive->Probe() != gScreen) {
        Detach();
        return false;
    }
    return true;
}

void OnArrow(GraphDir dir)
{
    if (!ScreenStillUp())
        return;
    if (dir == GraphDir::Left || dir == GraphDir::Right) {
        if (gGraph->TryAdjust(dir == GraphDir::Right ? 1 : -1, /*large*/ false)) {
            SpeakStateAfterChange();
            return;
        }
    }
    MoveResult r = gGraph->Move(dir);
    if (r.Moved) {
        WriteBackFocus(r.To);
        SpeakMove(r.From, r.To, r.TransitionLabel);
    } else if (gActive && gActive->OnEdge) {
        // Edge: no speech, but the game's own edge feedback (its refusal sound) — the claim
        // swallowed the key, so without this the vanilla sound would be lost.
        gActive->OnEdge(dir);
    }
}

void OnEdgeJump(GraphDir dir)
{
    if (!ScreenStillUp())
        return;
    MoveResult r = gGraph->MoveToEdge(dir);
    if (r.Moved) {
        WriteBackFocus(r.To);
        SpeakMove(r.From, r.To, "");
    }
}

void OnStop(int dir)
{
    if (!ScreenStillUp())
        return;
    MoveResult r = gGraph->MoveStop(dir, /*wrap*/ true);
    if (r.Moved) {
        WriteBackFocus(r.To);
        SpeakMove(r.From, r.To, r.TransitionLabel);
    }
}

// Ctrl+Up/Down: the previous / next group (region) of the current stop, landing on its first
// node. Silent where the screen has no regions, or at the first / last group.
void OnRegion(int dir)
{
    if (!ScreenStillUp())
        return;
    MoveResult r = gGraph->MoveRegion(dir);
    if (r.Moved) {
        WriteBackFocus(r.To);
        SpeakMove(r.From, r.To, "");
    }
}

void OnTooltipKey()
{
    if (ScreenStillUp())
        gGraph->Tooltip(); // the node's action owns the speech; none → silent
}

void OnSecondaryKey()
{
    if (ScreenStillUp() && gGraph->Secondary())
        SpeakStateAfterChange();
}

void OnActivateShiftKey()
{
    if (ScreenStillUp() && gGraph->ActivateShift())
        SpeakStateAfterChange();
}

} // namespace

namespace Recipes {

void OnActivate()
{
    if (ScreenStillUp() && gGraph->Activate())
        SpeakStateAfterChange();
}

} // namespace Recipes

void Init()
{
    using namespace InputArbiter;

    GraphAnnouncer::PositionText = [](int index, int count) { return Vocab::Position(index, count); };
    // The selected part steers landings and reconciliation onto the game's own cursor; write-back
    // keeps that cursor on ours, so speaking it would only echo every landing.
    GraphAnnouncer::PartFilter = [](const ControlType*, const NodeAnnouncement& part) {
        return part.Kind != AnnouncementKinds::Selected;
    };

    auto attached = []() { return gAttached.load(); };
    auto onPress = [](void (*fn)()) {
        return [fn](const KeyEvent& e) {
            if (e.down && !e.repeat)
                fn();
        };
    };
    auto onDown = [](void (*fn)()) {
        return [fn](const KeyEvent& e) {
            if (e.down)
                fn();
        };
    };

    RegisterClaim({VK_UP, ModNone, attached, onDown([] { OnArrow(GraphDir::Up); }), "menu: up"});
    RegisterClaim({VK_DOWN, ModNone, attached, onDown([] { OnArrow(GraphDir::Down); }), "menu: down"});
    RegisterClaim({VK_LEFT, ModNone, attached, onDown([] { OnArrow(GraphDir::Left); }), "menu: left"});
    RegisterClaim({VK_RIGHT, ModNone, attached, onDown([] { OnArrow(GraphDir::Right); }), "menu: right"});
    RegisterClaim({VK_HOME, ModNone, attached, onDown([] { OnEdgeJump(GraphDir::Up); }), "menu: first"});
    RegisterClaim({VK_END, ModNone, attached, onDown([] { OnEdgeJump(GraphDir::Down); }), "menu: last"});
    RegisterClaim({VK_TAB, ModNone, attached, onDown([] { OnStop(1); }), "menu: next stop"});
    RegisterClaim({VK_TAB, ModShift, attached, onDown([] { OnStop(-1); }), "menu: previous stop"});
    RegisterClaim({VK_UP, ModCtrl, attached, onDown([] { OnRegion(-1); }), "menu: previous group"});
    RegisterClaim({VK_DOWN, ModCtrl, attached, onDown([] { OnRegion(1); }), "menu: next group"});
    // Enter and Space only where the focused node has something for them; elsewhere they stay
    // the game's ("press any key", a notice the game dismisses itself). activeWhen reads the
    // already-built graph and never rebuilds.
    auto focusedHas = [](std::function<void()> NodeVtable::*slot) {
        return [slot]() {
            if (!gAttached || !gGraph)
                return false;
            const GraphNode* node = gGraph->CurrentNode();
            return node && static_cast<bool>(node->Vtable.*slot);
        };
    };
    RegisterClaim({VK_RETURN, ModNone, focusedHas(&NodeVtable::OnActivate), onPress([] { OnActivate(); }),
        "menu: activate"});
    RegisterClaim({VK_SPACE, ModNone, focusedHas(&NodeVtable::OnTooltip), onPress([] { OnTooltipKey(); }),
        "menu: tooltip"});
    // Backspace only where the focused node has a secondary action; elsewhere it stays the game's.
    // CurrentNode reads the already-built graph — activeWhen must never rebuild.
    RegisterClaim({VK_BACK, ModNone, focusedHas(&NodeVtable::OnSecondary), onPress([] { OnSecondaryKey(); }),
        "menu: secondary action"});
    // Shift+Enter only where the focused node has a second toggle (the inventory's junk mark).
    RegisterClaim({VK_RETURN, ModShift, focusedHas(&NodeVtable::OnActivateShift), onPress([] { OnActivateShiftKey(); }),
        "menu: shift activate"});
    // Escape is NOT claimed: it is the game's own back/close key on every screen, and the differ
    // follows whatever it changes.

    // Conversation keys while a line plays (no wheel, so no graph): Enter / Backspace.
    ConversationInit();
    // Squad command: Ctrl+1..8 assign the focused power to a hotkey slot.
    SquadCommandInit();

    LOG_INFO("Navigator: initialized (%zu screen recipes)", sizeof(kRecipes) / sizeof(kRecipes[0]));
}

void OnTick()
{
    if (GameUI::Ready()) {
        ConversationTick(); // every frame: deferred picks and the conversation-key predicates
        SkillGameTick();    // every frame: the rings game's tuning and audio radar
        CreditsTick();      // the credits, read along as they play (not a graph screen)
    }

    uint64_t now = GetTickCount64();
    if (now - gLastPollMs < kPollIntervalMs)
        return;
    gLastPollMs = now;

    try {
        if (!GameUI::Ready())
            return;
        LogFocusPanel();

        if (!gAttached) {
            const Recipe* found = nullptr;
            void* screen = nullptr;
            for (const Recipe* recipe : kRecipes) {
                if ((screen = recipe->Probe()) != nullptr) {
                    found = recipe;
                    break;
                }
            }
            if (!found) {
                gPending = nullptr;
                gSettle = 0;
                return;
            }
            if (found != gPending || screen != gScreen) {
                gPending = found;
                gScreen = screen;
                gSettle = 1; // settle: don't build against a half-constructed screen (§9)
                return;
            }
            if (++gSettle < kSettlePolls)
                return;
            gActive = found;
            Attach();
            return;
        }

        if (gActive->Probe() != gScreen) {
            Detach();
            return;
        }

        // The frame differ (spec §7.3): rebuild, reconcile, and speak only when the focused
        // identity differs from the one last spoken; on a held identity, watch live parts.
        if (!gGraph->Rerender()) {
            Detach();
            return;
        }
        InputArbiter::SetPassAll(gActive->KeysToGame && gActive->KeysToGame());
        GraphNode* node = gGraph->CurrentNode();
        if (node && !(node->Id == gLastSpoken)) {
            GraphNode* from = gGraph->Current()->NodeAt(gLastSpoken);
            SpeakMove(from, node, "");
            WriteBackFocus(node);
        } else {
            WatchLiveParts(node);
        }
    } catch (const std::exception& e) {
        // Fault isolation (spec §7.9): a throw must not mute the layer or repeat every frame.
        LOG_ERROR("Navigator: tick exception: %s", e.what());
        Detach();
    } catch (...) {
        LOG_ERROR("Navigator: tick exception (unknown)");
        Detach();
    }
}

bool IsAttached()
{
    return gAttached;
}

const char* AttachedRecipeName()
{
    return (gAttached && gActive) ? gActive->logName : nullptr;
}

bool AttachedAllowsScanner()
{
    return gAttached && gActive && gActive->allowScanner;
}

std::string FocusedKey()
{
    if (!gAttached || !gGraph)
        return {};
    const GraphNode* node = gGraph->CurrentNode();
    return node ? node->Id.StructuralKey : std::string();
}

} // namespace Navigator
