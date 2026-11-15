#pragma once

// Small Flash-reading helpers shared by the recipe families (one recipe TU each).

#include "game/game_ui.h"
#include "input_arbiter.h"
#include "log.h"
#include "navigator/recipe.h"
#include "speech.h"

#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

#include <windows.h>

namespace Navigator {
namespace Recipes {

// An AS2 array element as a GetVariable path. AS2 arrays are objects whose members are "0", "1",
// …; nothing we have documents which spelling GFx's path resolver takes, so try "a.N" then "a[N]"
// once, keep whichever IsAvailable accepts, and log the choice.
inline std::string FlashElement(void* panel, const std::string& array, int index)
{
    static int sStyle = -1; // 0 = dotted, 1 = bracketed
    const std::string dotted = array + "." + std::to_string(index);
    if (sStyle == 0)
        return dotted;
    const std::string bracketed = array + "[" + std::to_string(index) + "]";
    if (sStyle == 1)
        return bracketed;
    if (GameUI::FlashAvailable(panel, dotted))
        sStyle = 0;
    else if (GameUI::FlashAvailable(panel, bracketed))
        sStyle = 1;
    else
        return dotted;
    LOG_INFO("Flash: array element paths use %s", sStyle == 0 ? "a.N" : "a[N]");
    return sStyle == 0 ? dotted : bracketed;
}

inline bool FlashVisible(void* panel, const std::string& path)
{
    return GameUI::FlashAvailable(panel, path) && GameUI::FlashBool(panel, path + "._visible");
}

inline std::string FlashText(void* panel, const std::string& path)
{
    return GameUI::ResolveLabel(GameUI::FlashString(panel, path));
}

// A Flash text block as paragraphs (Flash breaks lines with \r), trimmed, empty lines dropped.
inline std::vector<std::string> SplitParagraphs(const std::string& text)
{
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&]() {
        const size_t a = cur.find_first_not_of(" \t");
        if (a != std::string::npos)
            out.push_back(cur.substr(a, cur.find_last_not_of(" \t") - a + 1));
        cur.clear();
    };
    for (char c : text) {
        if (c == '\r' || c == '\n')
            flush();
        else
            cur += c;
    }
    flush();
    return out;
}

// A long text as its own Tab stop, one node per paragraph, read as plain text (no "n of m": it is
// reading, not a list). Keyed on a hash of the whole text, so a new text is new nodes and Tab lands
// on its first paragraph, not on the paragraph number left from the previous one. Returns false
// (and adds nothing) when the text is empty.
inline bool AddParagraphs(GraphBuilder& b, const std::string& keyPrefix, const std::string& stop,
                          const std::string& text)
{
    const std::vector<std::string> paragraphs = SplitParagraphs(text);
    if (paragraphs.empty())
        return false;
    const std::string base = keyPrefix + std::to_string(std::hash<std::string>{}(text)) + "/";
    b.BeginStop(stop);
    for (size_t n = 0; n < paragraphs.size(); n++) {
        NodeVtable vt;
        vt.Announcements.emplace_back(NodeAnnouncement::Static(paragraphs[n]));
        vt.SpeaksOwnPosition = true;
        b.AddItem(ControlId::Structural(base + std::to_string(n)), std::move(vt));
    }
    return true;
}

// ---- a game-driven list: the graph navigates and speaks, injected keys move the movie ----
//
// For movies whose cursor has no callable entry point (their Key listener reads Key.getCode()):
// every graph move is replayed to the game as the same number of Up/Down presses
// (InputArbiter::InjectKey), so the movie runs its own move code — sound, description, 3D model.
// The build also FOLLOWS the movie's cursor when the game moves it on its own (a page change, an
// opened dropdown), except while our own injected presses are still landing.
namespace GameList {

enum Flags : unsigned {
    kActivate = 1, // Enter on the row = Enter to the game
    kAdjust = 2,   // Left/Right on the row = Left/Right to the game (dropdown, checkbox, slider)
    // The game's keyboard cursor can't reach this row (a mouse-only button): focusing it moves
    // nothing in the game, the caller supplies OnActivate (its click handler), and an arrow at its
    // edge stays silent rather than nudging the game's cursor somewhere else. It still counts in
    // the order, so a game that DOES put its cursor there is followed and stepped from correctly.
    kDetached = 4,
    // Not the game's row at all (the mod's own rows on a game screen): takes no place in the
    // game's order, so the rows after it keep their ordinals. Implies kDetached.
    kOffList = 8,
};

struct State {
    int buildOrdinal = 0;   // rows added so far in this build
    int gameOrdinal = 0;    // the game's cursor, as a row ordinal (or where our presses take it)
    bool haveGame = false;  // the latest build saw the game's cursor on one of its rows
    std::string lastGameKey;
    std::string expectKey;  // our injected presses are on their way to this row
    int expectOrdinal = 0;
    uint64_t expectUntil = 0;
    bool retried = false;   // the presses for this expectation were re-sent once already
    std::unordered_set<std::string> detached; // kDetached rows of the latest build
};

inline State& St()
{
    static State s;
    return s;
}

// A fresh screen: forget the previous screen's cursor and any presses still "landing" on it.
// Stale state here re-sent old presses into the new list (moving the game's cursor away from ours).
inline void Reset()
{
    St() = State{};
}

// Call at the start of every build that uses AddRow.
inline void Begin()
{
    St().buildOrdinal = 0;
    St().haveGame = false;
    St().detached.clear();
}

inline void Press(int delta)
{
    for (int i = 0; i < (delta < 0 ? -delta : delta); i++)
        InputArbiter::InjectKey(delta > 0 ? VK_DOWN : VK_UP);
}

inline void StepTo(int ordinal, const std::string& key)
{
    State& st = St();
    if (!st.haveGame)
        return; // we don't know where the game's cursor is — never press blind
    const int delta = ordinal - st.gameOrdinal;
    if (delta == 0)
        return;
    Press(delta);
    st.gameOrdinal = ordinal;
    st.expectKey = key;
    st.expectOrdinal = ordinal;
    st.retried = false;
    st.lastGameKey = key;
    st.expectUntil = GetTickCount64() + 1000; // two ticks per injected press
}

inline void ObserveGameCursor(GraphBuilder& b, const std::string& key, int ordinal)
{
    State& st = St();
    st.haveGame = true;
    ControlId id = ControlId::Structural(key);
    b.SetStart(id);
    if (!st.expectKey.empty()) {
        if (key != st.expectKey && GetTickCount64() < st.expectUntil)
            return; // our presses are still landing: don't yank focus back to an old row
        if (key != st.expectKey && !st.retried) {
            // The game dropped a press now and then under fast repeats: send the rest once more.
            LOG_INFO("GameList: game cursor at %s, expected %s — re-sending", key.c_str(), st.expectKey.c_str());
            Press(st.expectOrdinal - ordinal);
            st.retried = true;
            st.expectUntil = GetTickCount64() + 1000;
            return;
        }
        if (key != st.expectKey)
            LOG_WARN("GameList: game cursor went to %s, expected %s", key.c_str(), st.expectKey.c_str());
        st.expectKey.clear();
    }
    st.gameOrdinal = ordinal;
    if (key != st.lastGameKey) {
        st.lastGameKey = key;
        gState.NextSuggestedMove = id; // the game moved by itself — follow it
    }
}

// One row, in the game's own order. `current` = the movie's cursor is on it.
// A row of the game's list that is not a graph node (a heading the graph shows as a group): it
// keeps its place in the order, so presses step over it, and the game's cursor resting on it is
// still known — the next move counts from there.
inline void SkipRow(bool current)
{
    State& st = St();
    const int ordinal = st.buildOrdinal++;
    if (!current)
        return;
    st.haveGame = true;
    if (st.expectKey.empty())
        st.gameOrdinal = ordinal;
}

inline void AddRow(GraphBuilder& b, const std::string& key, NodeVtable vt, bool current, unsigned flags)
{
    if (flags & kOffList) {
        St().detached.insert(key);
        b.AddItem(ControlId::Structural(key), std::move(vt));
        return;
    }
    const int ordinal = St().buildOrdinal++;
    if (flags & kDetached)
        St().detached.insert(key);
    else
        gWriteBack[key] = [ordinal, key]() { StepTo(ordinal, key); };
    if ((flags & kActivate) && !vt.OnActivate)
        vt.OnActivate = []() { InputArbiter::InjectKey(VK_RETURN); };
    if (flags & kAdjust)
        vt.OnAdjust = [](int sign, bool) { InputArbiter::InjectKey(sign > 0 ? VK_RIGHT : VK_LEFT); };
    if (current)
        ObserveGameCursor(b, key, ordinal);
    b.AddItem(ControlId::Structural(key), std::move(vt));
}

// NodeVtable::OnTooltip for a row whose description lives in one shared text field that the movie
// rewrites for ITS current row (the story box). Speaks it only once the game's cursor has caught up
// with ours — while our injected presses are still landing the box describes the previous row.
inline std::function<void()> DescriptionTooltip(void* panel, std::string path)
{
    return [panel, path = std::move(path)]() {
        if (!St().expectKey.empty())
            return;
        std::string text = FlashText(panel, path);
        if (!text.empty())
            Speech::Speak(text, /*interrupt*/ true);
    };
}

// Recipe::OnEdge: hand the refused arrow to the game, which answers it as vanilla does (guierror,
// or nothing where vanilla is silent).
inline void OnEdge(GraphDir dir)
{
    if (St().detached.count(gState.CurKey.StructuralKey))
        return;
    switch (dir) {
    case GraphDir::Up: InputArbiter::InjectKey(VK_UP); break;
    case GraphDir::Down: InputArbiter::InjectKey(VK_DOWN); break;
    case GraphDir::Left: InputArbiter::InjectKey(VK_LEFT); break;
    case GraphDir::Right: InputArbiter::InjectKey(VK_RIGHT); break;
    }
}

} // namespace GameList

} // namespace Recipes
} // namespace Navigator
