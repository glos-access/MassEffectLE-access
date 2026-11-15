#include "hud_feed.h"

#include "game/game_ui.h"
#include "game/world.h"
#include "input_arbiter.h"
#include "log.h"
#include "mod_keys.h"
#include "speech.h"
#include "vocab.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <map>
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
    0,      // 7 Credits: GameUI::CreditsLabel() (169889 reads "Авторы", the authors, in RU)
    169892, // 8 Grenades
    156472, // 9 Paragon
    156473, // 10 Renegade
    166288, // 11 Area Map
    167873, // 12 Ability
};

constexpr int kOverheated = 162381; // the HUD's srOverHeat, shown on the heat bar
constexpr int kExhausted = 166327;  // srExhaustion, shown on the sprint bar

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
    if (context == 7)
        return GameUI::CreditsLabel();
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

// ---- one-shot text on screen: said when it appears or changes ----

std::map<std::string, std::string> gShown; // channel -> text last spoken

std::string Clean(const std::string& raw)
{
    std::string t = GameUI::ResolveLabel(raw), out;
    bool space = false;
    for (char c : t) {
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            space = !out.empty();
            continue;
        }
        if (space)
            out += ' ';
        space = false;
        out += c;
    }
    return out;
}

/// Speak `text` on `channel` when it differs from what that channel last said; empty resets it.
void SayOnChange(const std::string& channel, const std::string& text)
{
    std::string& last = gShown[channel];
    if (text == last)
        return;
    last = text;
    if (text.empty())
        return;
    LOG_INFO("HudFeed: %s: %s", channel.c_str(), text.c_str());
    Speech::Speak(text, false);
}

void Forget(const char* prefix)
{
    for (auto& [k, v] : gShown)
        if (k.rfind(prefix, 0) == 0)
            v.clear();
}

bool Visible(void* panel, const std::string& mc)
{
    return GameUI::FlashAvailable(panel, mc + "._visible") && GameUI::FlashBool(panel, mc + "._visible");
}

// A DesignerUI element's text: a plain text field, or one wrapped in InnerText/InnerAlignedText.
std::string ElementText(void* panel, const std::string& mc)
{
    for (const char* f : {".text", ".InnerText.text", ".InnerAlignedText.text", ".textBox.text"}) {
        if (GameUI::FlashAvailable(panel, mc + f)) {
            std::string t = Clean(GameUI::FlashString(panel, mc + f));
            if (!t.empty())
                return t;
        }
    }
    return {};
}

// Tutorial pop-ups (the Tutorials movie, BioSFHandler_Tutorial).
void PollTutorial()
{
    GameUI::PanelInfo p = GameUI::FindPanelByHandler("BioSFHandler_Tutorial");
    std::string text;
    if (p.panel && p.visible && Visible(p.panel, "currentTutorialMC"))
        text = Clean(GameUI::FlashString(p.panel, "currentTutorialMC.BG.Text.text"));
    SayOnChange("tutorial", text);
}

// Timed messages (BioSeqAct_ShowMessage without buttons): a message box that never takes focus.
// One with buttons takes focus, and the navigator reads it.
void PollTimedMessage()
{
    GameUI::PanelInfo p = GameUI::FindPanelByHandler("BioSFHandler_MessageBox");
    std::string text;
    if (p.panel && p.visible && !p.focus) {
        text = Clean(GameUI::FlashString(p.panel, "windowMC.boxMC.Internal.Text.text"));
        if (text.empty())
            text = Clean(GameUI::FlashString(p.panel, "sCurrentMessage"));
    }
    SayOnChange("message", text);
}

// "m:ss" -> seconds, or -1.
int ClockSeconds(const std::string& t)
{
    int m = 0, sec = 0;
    char extra = 0;
    if (std::sscanf(t.c_str(), "%d:%d%c", &m, &sec, &extra) != 2)
        return -1;
    return m * 60 + sec;
}

// A countdown is said when it appears, then each whole minute, at 30 and 10 seconds, and the last 5.
void SayTimer(const std::string& channel, const std::string& text)
{
    int secs = ClockSeconds(text);
    if (text.empty() || secs < 0) {
        SayOnChange(channel, text);
        return;
    }
    std::string& last = gShown[channel];
    if (text == last)
        return;
    bool first = last.empty();
    last = text;
    if (first || secs % 60 == 0 || secs == 30 || secs == 10 || secs <= 5) {
        LOG_INFO("HudFeed: %s: %s", channel.c_str(), text.c_str());
        Speech::Speak(text, false);
    }
}

// Peak 15's memory core puzzle: the DesignerUI shows only the core buttons; the stacks are 3D
// models. Say them all when the puzzle opens, then what each pick-up or drop changed.
std::atomic<bool> gHanoiOn{false}; // read by the re-read key's claim from the window procedure
std::atomic<bool> gHanoiReread{false};
World::HanoiPuzzle gHanoi;

void PollHanoi(void* ui, bool shown)
{
    World::HanoiPuzzle now;
    const bool read = shown && World::MiraPuzzle(now);
    {
        static int sLogged = -1; // diagnostics: why the puzzle is (not) read, once per change
        const int why = !shown ? 0 : read ? 2 : 1;
        if (why != sLogged) {
            sLogged = why;
            LOG_INFO("HudFeed: hanoi screen %s", why == 0 ? "not shown" : why == 1 ? "shown, state unreadable" : "read");
        }
    }
    if (!read) {
        gHanoiOn = false;
        return;
    }
    auto label = [&](int c) {
        const std::string n = std::to_string(c + 1);
        std::string t = ElementText(ui, "modalMinigame.core" + n + "mc.core" + n + ".textMC.textBox");
        return t.empty() ? Vocab::HanoiCoreFallback(c + 1) : t;
    };
    auto stack = [&](int c) { return Vocab::HanoiStack(label(c), now.cores[c]); };
    std::string say;
    const bool reread = gHanoiReread.exchange(false);
    if (!gHanoiOn || reread) {
        say = Vocab::HanoiIntro;
        if (now.held)
            say += ". " + Vocab::HanoiHolding(now.held);
        for (int c = 0; c < 3; c++)
            say += ". " + stack(c);
        // The buttons on screen and their keys, in the pad's order A B X Y as the movie wires
        // them (SetupMiraButtons): shutdown, core 3, core 1, core 2. Said as core 1, 2, 3, exit.
        const std::vector<std::string> keys = World::MinigameButtonKeys(4);
        const std::string exitLabel = ElementText(ui, "modalMinigame.shutdownmc.shutdown.shutdownPC.textMC.textBox");
        say += ". " + Vocab::MinigameButtonKey(label(0), keys[2]) + ". " +
               Vocab::MinigameButtonKey(label(1), keys[3]) + ". " + Vocab::MinigameButtonKey(label(2), keys[1]);
        if (!exitLabel.empty())
            say += ". " + Vocab::MinigameButtonKey(exitLabel, keys[0]);
        LOG_INFO("HudFeed: hanoi keys A=%s B=%s X=%s Y=%s", keys[0].c_str(), keys[1].c_str(), keys[2].c_str(),
                 keys[3].c_str());
    } else {
        for (int c = 0; c < 3; c++) {
            if (now.cores[c] == gHanoi.cores[c])
                continue;
            if (now.held && now.held != gHanoi.held)
                say = Vocab::HanoiHolding(now.held) + ". " + stack(c);
            else
                say = stack(c);
        }
        if (say.empty() && now.held != gHanoi.held && now.held)
            say = Vocab::HanoiHolding(now.held);
    }
    gHanoiOn = true;
    gHanoi = now;
    if (say.empty())
        return;
    LOG_INFO("HudFeed: hanoi: %s", say.c_str());
    Speech::Speak(say, reread);
}

// DesignerUI: the mission text, counter and timer level scripts put over the HUD.
void PollDesignerUI()
{
    GameUI::PanelInfo p = GameUI::FindPanelByHandler("BioSFHandler_DesignerUI");
    if (!p.panel || !p.visible) {
        Forget("dui.");
        gHanoiOn = false;
        return;
    }
    void* ui = p.panel;
    auto text = [&](const std::string& mc) { return Visible(ui, mc) ? ElementText(ui, mc) : std::string(); };
    SayOnChange("dui.text", text("minigameInfo"));
    SayTimer("dui.timer", text("minigameNumber"));
    bool modal = Visible(ui, "modalMinigame");
    auto mtext = [&](const char* mc) { return modal ? text(std::string("modalMinigame.") + mc) : std::string(); };
    SayOnChange("dui.modal.text", mtext("minigameInfo"));
    SayOnChange("dui.modal.counter", mtext("minigameCounter"));
    SayTimer("dui.modal.timer", mtext("minigameNumber"));
    PollHanoi(ui, modal && GameUI::FlashAvailable(ui, "modalMinigame.core1mc._visible"));
}

// HUD state changes: a squad member down or back up, weapon overheated, sprint exhausted.
struct HudState {
    bool init = false;
    std::string name[3];
    bool down[3] = {};
    bool overheated = false;
    bool exhausted = false;
};
HudState gState;

void PollHudState(void* hud)
{
    HudState now;
    now.init = true;
    for (int i = 1; i < 3; i++) { // 0 is Shepard: down there is game over
        std::string n = std::to_string(i);
        now.name[i] = Clean(GameUI::FlashString(hud, "squadMemberName." + n));
        int health = GameUI::FlashInt(hud, "squadMemberHealth." + n); // -1 = not reported yet
        now.down[i] = !now.name[i].empty() && health == 0;
    }
    now.overheated = Visible(hud, "EquipBG.weaponheatMC") && Visible(hud, "EquipBG.weaponheatMC.heatBar.overHeatMC");
    now.exhausted = Visible(hud, "TeamBG.stormMC") && Visible(hud, "TeamBG.stormMC.overHeatMC");
    if (gState.init) {
        for (int i = 1; i < 3; i++)
            if (!now.name[i].empty() && now.name[i] == gState.name[i] && now.down[i] != gState.down[i]) {
                std::string line = Vocab::HudMemberState(now.name[i], now.down[i]);
                LOG_INFO("HudFeed: squad: %s", line.c_str());
                Speech::Speak(line, false);
            }
        if (now.overheated && !gState.overheated) {
            std::string line = GameUI::StringRef(kOverheated);
            LOG_INFO("HudFeed: weapon: %s", line.c_str());
            Speech::Speak(line, false);
        }
        if (now.exhausted && !gState.exhausted) {
            std::string line = GameUI::StringRef(kExhausted);
            LOG_INFO("HudFeed: sprint: %s", line.c_str());
            Speech::Speak(line, false);
        }
    }
    gState = now;
}

// ---- the status report (/): the HUD's gauges, read on demand ----

std::atomic<bool> gHudShown{false};
constexpr int kMediGel = 171472;
constexpr int kGrenades = 169892;

std::string Count(void* hud, const std::string& mc)
{
    return Clean(GameUI::FlashString(hud, mc + ".textMC.textBox.text"));
}

void SpeakStatus()
{
    GameUI::PanelInfo hud = GameUI::FindPanelByHandler("BioSFHandler_PCHUD");
    if (!hud.panel)
        hud = GameUI::FindPanelByHandler("BioSFHandler_HUD");
    if (!hud.panel || !hud.visible)
        return;
    void* h = hud.panel;
    std::vector<std::string> parts;
    // The squad panel: Shepard, then the two squad members (health and shields, in percent).
    for (int i = 0; i < 3; i++) {
        std::string n = std::to_string(i);
        std::string name = Clean(GameUI::FlashString(h, "squadMemberName." + n));
        if (name.empty())
            continue;
        int health = GameUI::FlashInt(h, "squadMemberHealth." + n);
        if (health == 0) {
            parts.push_back(Vocab::HudMemberState(name, true));
            continue;
        }
        int shield = GameUI::FlashAvailable(h, "squadMemberShield." + n + ".0")
                         ? GameUI::FlashInt(h, "squadMemberShield." + n + ".0")
                         : -1;
        parts.push_back(Vocab::HudMemberGauges(name, health, shield));
    }
    if (Visible(h, "EquipBG.weaponheatMC") && Visible(h, "EquipBG.weaponheatMC.heatBar")) {
        int heat = GameUI::FlashInt(h, "EquipBG.weaponheatMC.heatBar._currentframe");
        bool over = Visible(h, "EquipBG.weaponheatMC.heatBar.overHeatMC");
        parts.push_back(over ? GameUI::StringRef(kOverheated) : Vocab::HudHeat(heat <= 1 ? 0 : heat));
    }
    std::string medi = Count(h, "TeamBG.firstAid.equipMC");
    if (!medi.empty())
        parts.push_back(GameUI::StringRef(kMediGel) + " " + medi);
    std::string gren = Count(h, "EquipBG.grenade.equipMC");
    if (!gren.empty())
        parts.push_back(GameUI::StringRef(kGrenades) + " " + gren);
    if (Visible(h, "TeamBG.stormMC") && Visible(h, "TeamBG.stormMC.overHeatMC"))
        parts.push_back(GameUI::StringRef(kExhausted));
    std::string line;
    for (const std::string& p : parts)
        line += (line.empty() ? "" : ". ") + p;
    LOG_INFO("HudFeed: status: %s", line.c_str());
    Speech::Speak(line, true);
}

} // namespace

void Init()
{
    using namespace InputArbiter;
    // In the memory core puzzle the status key reads the puzzle's layout and keys instead.
    // Registered first: the first active claim on a chord takes the key.
    RegisterClaim({VK_OEM_2, ModNone, [] { return gHanoiOn.load(); },
                   [](const KeyEvent& e) {
                       if (e.down && !e.repeat)
                           gHanoiReread = true;
                   },
                   "hud: memory core puzzle layout", false, ModKeys::Chord(ModKeys::Action::HudStatus)});
    RegisterClaim({VK_OEM_2, ModNone, [] { return gHudShown.load(); },
                   [](const KeyEvent& e) {
                       if (e.down && !e.repeat)
                           SpeakStatus();
                   },
                   "hud: status report", false, ModKeys::Chord(ModKeys::Action::HudStatus)});
}

void OnTick()
{
    ULONGLONG now = GetTickCount64();
    if (now - gPolledAt < kPollMs)
        return;
    gPolledAt = now;
    int step = 0;
    if (const int verdict = World::TakeMinigameFeedback(step)) {
        LOG_INFO("HudFeed: code minigame press %s (step %d)", verdict > 0 ? "right" : "wrong", step);
        Speech::Speak(verdict > 0 ? Vocab::MinigameRight(step) : std::string(Vocab::MinigameWrong), true);
    }
    PollTutorial();
    PollTimedMessage();
    PollDesignerUI();
    GameUI::PanelInfo hud = GameUI::FindPanelByHandler("BioSFHandler_PCHUD");
    if (!hud.panel)
        hud = GameUI::FindPanelByHandler("BioSFHandler_HUD");
    if (!hud.panel || !hud.visible) {
        for (Slot& s : gSlots)
            s = Slot{};
        gState = HudState{};
        gHudShown = false;
        return;
    }
    gHudShown = World::PlayerHasControl();
    PollHudState(hud.panel);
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
