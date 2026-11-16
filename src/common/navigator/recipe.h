#pragma once

// What a screen recipe is, and everything it may reach back into the navigator for. Adapted from
// the XCOM 2 mod's recipe_context.h; the navigator state machine lives in navigator.cpp.
//
// A recipe maps one LE1 screen — a BioSFPanel (the Flash movie) and its BioSFHandler_* script
// object — onto a graph render. Builds read the game through GameUI (src/engine/game/game_ui.h) and run
// on the game thread, every poll while attached (immediate mode: never cache a widget read).

#include "Graph/GraphAnnouncer.hpp"
#include "Graph/GraphBuilder.hpp"
#include "Graph/KeyGraph.hpp"

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace Navigator {
namespace Recipes {

using namespace LE1Access::Graph;

struct Recipe {
    const char* logName;
    void* (*Probe)();                        // the ready, input-focused screen (its panel), or null
    std::unique_ptr<GraphRender> (*Build)(); // reads gScreen; null = not readable right now
    std::string (*ScreenName)();             // spoken first on attach; empty = say nothing

    // An arrow that found no node to move to. The game's own handler usually answers that with a
    // sound (the main menu plays `guierror`) — route it there so the edge sounds like vanilla.
    void (*OnEdge)(GraphDir dir) = nullptr;

    // Read-only screens (splash, notices): on attach, speak EVERY node in order rather than just
    // the landing — the player needs the whole message, not its first line.
    bool readAllOnAttach = false;

    // The first utterance on attach cuts off whatever is being spoken (a new screen replaces the
    // old one). False for a screen that appears over speech worth finishing — the reply wheel
    // comes up while the NPC's subtitle is still being read.
    bool interruptOnAttach = true;

    // The world stays in view behind this screen (the squad command mode over the paused fight):
    // the object scanner keeps its keys, PageUp/PageDown and Alt+PageUp/PageDown, which the
    // graph does not use. Home/End stay the graph's.
    bool allowScanner = false;

    // True while the screen is capturing "the next key the player presses" (the options' key
    // rebinding): the mod claims no key at all, so any key, arrows and Enter included, reaches the
    // game. Read on the game tick after every build; null = never.
    bool (*KeysToGame)() = nullptr;

    // Runs once as the navigator attaches, before the first Build(). Null = nothing.
    void (*OnAttach)() = nullptr;
};

// The screen the attached recipe was probed onto — what every Build() reads.
extern void* gScreen;

// The kernel's persistent state (expanded groups, stop memory), for builders that need it.
extern GraphState gState;

// Focus write-back (spec P11), per node structural key: moves the GAME's cursor to match ours so
// the screen a sighted helper sees, and the game's own Enter path, agree with what was spoken.
// Reset by the navigator before every Build(), never by a builder.
extern std::unordered_map<std::string, std::function<void()>> gWriteBack;

// Control types (spec §3.3: one registry, keys unique).
const ControlType& ButtonType();

// The activate handler every activatable node's action ends in.
void OnActivate();

} // namespace Recipes
} // namespace Navigator
