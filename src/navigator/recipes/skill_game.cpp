// The decryption / electronics skill game (BioSkillGame_PCHandler on GUI_SF_SkillGame.PCMiniGame).
// docs/surfaces/skill-game.md has the map these are built from.
//
// Two recipes over the one movie, by its nGameState: the pre-game box (GAME_START: Begin manual
// bypass / Cancel / Bypass using omni-gel) and the result banner (GAME_END: "Bypass Succeeded" /
// "Bypass Failed"). While the game itself runs (GAME_PLAYING) neither probes, the navigator stays
// detached and the arrows reach the movie; SkillGameTick plays it as sound (bottom of the file).

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "log.h"
#include "settings.h"
#include "sfx.h"

#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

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

// ---- the rings game: tuning and the audio radar ----
//
// The movie (docs/surfaces/skill-game.md): four rings round a centre, the player starts outside
// the outer one. Up / Down jump one ring in / out, Left / Right (held) walk along the ring — Left
// raises the angle, which on screen is the player's own left (they face the centre). Moving
// blocks on a ring all turn together and send the player back to the start on contact; static
// barriers stop a jump or a walk.
//
// Tuning (LE1Access.ini [SkillGame], applied while the pre-game box is up, before StartGame builds
// the rings): Timer=0 switches the clock off (bUseClock), BlockSpeed / MovingBlocks are percent
// of vanilla (nMinMaxBlockSpeed, nNumObjectsPerRingPerDiff). Values are written absolutely, from
// the vanilla tables in the movie's script, so applying twice is harmless.
//
// Radar, every frame while playing, from the movie's own positions:
// - go tone: a steady sine while jumping inward NOW is safe — no barrier where you would land and
//   no block reaching that spot for kGoLeadSeconds. Its pitch rises ring by ring.
// - danger: a pulsed saw while a block on your ring is coming, panned to the side it comes from,
//   pulsing faster as it closes in (from kWarnSeconds out).
// - wall: a low pulsed triangle while a barrier blocks the jump, panned toward the nearest gap you
//   can walk to, pulsing faster as you get closer.

constexpr const char* kClip = "decryptWindow.decryptMC.";
constexpr float kRingRadius[4] = {78.0f, 109.0f, 144.0f, 180.0f}; // nDistancesFromCenter[1..4]
// Tangential half-extent of each ring's block / barrier art (blockerT4..T1, barrier4..1 bounds);
// the player touches with its tip only (Arrow.PawnCol0, on its own centre line).
constexpr float kHalfWidth[4] = {18.75f, 23.6f, 24.8f, 21.65f};
constexpr float kMargin = 3.0f;          // px of slack on top of the art
constexpr float kMovieFps = 30.0f;       // the movie's frame rate: velocities are per frame
constexpr float kGoLeadSeconds = 0.8f;   // reaction + the jump itself
constexpr float kWarnSeconds = 1.5f;
constexpr int kVanillaBlocks[3][4] = {{2, 2, 4, 5}, {3, 3, 5, 7}, {4, 4, 6, 8}};
constexpr float kVanillaSpeed = 0.4f;
constexpr float kPi = 3.14159265358979f;

struct Options {
    bool timer = false;
    int speedPct = 50;
    int blocksPct = 100;
};

Options LoadOptions()
{
    Options o;
    o.timer = Settings::Bool(L"SkillGame", L"Timer", false);
    o.speedPct = Settings::Int(L"SkillGame", L"BlockSpeed", 50, 10, 100);
    o.blocksPct = Settings::Int(L"SkillGame", L"MovingBlocks", 100, 0, 100);
    return o;
}

struct MovingBlock {
    std::string path;
    int ring;
    float omega; // rad/s
};

struct Radar {
    void* panel = nullptr;
    int lastState = -1;
    bool discovered = false;
    uint64_t discoverUntil = 0;
    std::vector<MovingBlock> blocks;
    std::vector<std::pair<int, float>> barriers; // ring, angle
    Sfx::Voice go, danger, wall;

    void Silence()
    {
        go.Stop();
        danger.Stop();
        wall.Stop();
    }
};

Radar& R()
{
    static Radar r;
    return r;
}

float Wrap(float a)
{
    a = std::fmod(a + kPi, 2 * kPi);
    if (a < 0)
        a += 2 * kPi;
    return a - kPi;
}

float Reach(int ring)
{
    return (kHalfWidth[ring] + kMargin) / kRingRadius[ring];
}

void Tune(void* panel, const Options& o)
{
    GameUI::FlashSetBool(panel, "bUseClock", o.timer);
    for (int d = 0; d < 3; d++) {
        const std::string speed = FlashElement(panel, "nMinMaxBlockSpeed", d);
        for (int k = 0; k < 2; k++)
            GameUI::FlashSetFloat(panel, FlashElement(panel, speed, k), kVanillaSpeed * o.speedPct / 100.0f);
        const std::string counts = FlashElement(panel, "nNumObjectsPerRingPerDiff", d);
        for (int r = 0; r < 4; r++) {
            int n = (kVanillaBlocks[d][r] * o.blocksPct + 50) / 100;
            if (o.blocksPct > 0 && n < 1)
                n = 1;
            GameUI::FlashSetFloat(panel, FlashElement(panel, counts, r), float(n));
        }
    }
    LOG_INFO("SkillGame: tuned (clock %s, block speed %d%%, moving blocks %d%%)", o.timer ? "on" : "off",
        o.speedPct, o.blocksPct);
}

// The rings exist once StartGame ran (a frame or so after the press). Names: Block<ring>-<slot>
// with slots 0..9 where aRingSetup placed one; StaticBlock<ring>-<n> numbered from 0.
bool Discover(Radar& r, void* panel)
{
    r.blocks.clear();
    r.barriers.clear();
    for (int ring = 0; ring < 4; ring++) {
        for (int slot = 0; slot < 10; slot++) {
            const std::string path = std::string(kClip) + "Block" + std::to_string(ring) + "-" + std::to_string(slot);
            if (!GameUI::FlashAvailable(panel, path + ".nCurrentAngle"))
                continue;
            r.blocks.push_back({path, ring, GameUI::FlashFloat(panel, path + ".nCurrentAngleVelocity") * kMovieFps});
        }
        for (int n = 0; n < 40; n++) {
            const std::string path = std::string(kClip) + "StaticBlock" + std::to_string(ring) + "-" + std::to_string(n);
            if (!GameUI::FlashAvailable(panel, path + ".nCurrentAngle"))
                break;
            r.barriers.push_back({ring, Wrap(GameUI::FlashFloat(panel, path + ".nCurrentAngle"))});
        }
    }
    return !r.blocks.empty() || !r.barriers.empty();
}

bool BarrierAt(const Radar& r, int ring, float angle)
{
    for (const auto& [br, ba] : r.barriers)
        if (br == ring && std::fabs(Wrap(ba - angle)) < Reach(ring))
            return true;
    return false;
}

// Seconds until a moving block on `ring` reaches `angle` (0 = touching now); `side` gets the
// side it comes from (+1 = higher angle = the player's left).
float TimeToContact(void* panel, const Radar& r, int ring, float angle, int* side)
{
    float best = std::numeric_limits<float>::infinity();
    for (const MovingBlock& b : r.blocks) {
        if (b.ring != ring || b.omega == 0.0f)
            continue;
        const float delta = Wrap(GameUI::FlashFloat(panel, b.path + ".nCurrentAngle") - angle);
        float t;
        if (std::fabs(delta) < Reach(ring))
            t = 0.0f;
        else if (delta * b.omega < 0) // heading toward the player
            t = (std::fabs(delta) - Reach(ring)) / std::fabs(b.omega);
        else // moving away: it comes round the other way
            t = (2 * kPi - std::fabs(delta) - Reach(ring)) / std::fabs(b.omega);
        if (t < best) {
            best = t;
            if (side)
                *side = delta > 0 ? 1 : -1;
        }
    }
    return best;
}

// Radians to walk (signed: + = left) to the nearest angle where `target` has no barrier, without
// walking through a barrier on `current` (-1 = outside the rings, nothing to walk into). 0 = none.
float NearestGap(const Radar& r, int current, int target, float angle)
{
    constexpr float kStep = 0.01f;
    for (float d = kStep; d < kPi; d += kStep) {
        for (int dir : {1, -1}) {
            const float a = angle + dir * d;
            if (current >= 0 && BarrierAt(r, current, a))
                continue;
            if (!BarrierAt(r, target, a))
                return dir * d;
        }
    }
    return 0.0f;
}

float Pan(int side)
{
    return side > 0 ? -0.8f : 0.8f; // + angle = the player's left
}

void PlayRadar(Radar& r, void* panel)
{
    // nCurrentDistanceIndex: 5 = outside (start), 4..1 = rings 3..0, 0 = the centre (won).
    const int idx = GameUI::FlashInt(panel, "nCurrentDistanceIndex");
    const float angle = Wrap(GameUI::FlashFloat(panel, "nCurrentPlayerAngle"));
    if (idx <= 0 || idx > 5) {
        r.Silence();
        return;
    }
    const int current = idx - 1 <= 3 ? idx - 1 : -1;
    const int target = idx - 2; // -1 = the centre

    // Go / wall: can the jump inward land?
    static constexpr float kGoHz[5] = {1047.0f, 880.0f, 784.0f, 698.0f, 622.0f}; // by landing index
    bool goSafe = true;
    float gap = 0.0f;
    if (target >= 0) {
        if (BarrierAt(r, target, angle)) {
            goSafe = false;
            gap = NearestGap(r, current, target, angle);
        } else if (TimeToContact(panel, r, target, angle, nullptr) < kGoLeadSeconds) {
            goSafe = false;
        }
    }
    if (goSafe) {
        Sfx::Tone t;
        t.hz = kGoHz[idx - 1];
        t.gain = 0.22f;
        r.go.Set(t);
    } else {
        r.go.Stop();
    }
    if (gap != 0.0f) {
        Sfx::Tone t;
        t.wave = Sfx::Wave::Triangle;
        t.hz = 196.0f;
        t.gain = 0.3f;
        t.pan = Pan(gap > 0 ? 1 : -1);
        t.pulseHz = 2.0f + 8.0f * (1.0f - std::min(std::fabs(gap), 1.0f));
        t.duty = 0.6f;
        r.wall.Set(t);
    } else {
        r.wall.Stop();
    }

    // Danger on the ring the player stands on.
    int side = 0;
    const float t = current >= 0 ? TimeToContact(panel, r, current, angle, &side) : std::numeric_limits<float>::infinity();
    if (t > 0.0f && t < kWarnSeconds) {
        const float urgency = 1.0f - t / kWarnSeconds;
        Sfx::Tone tone;
        tone.wave = Sfx::Wave::Saw;
        tone.hz = 330.0f + 220.0f * urgency;
        tone.gain = 0.22f;
        tone.pan = Pan(side);
        tone.pulseHz = 3.0f + 9.0f * urgency;
        tone.duty = 0.4f;
        r.danger.Set(tone);
    } else {
        r.danger.Stop();
    }
}

} // namespace

void SkillGameTick()
{
    static const Options sOptions = LoadOptions();
    Radar& r = R();
    GameUI::PanelInfo info = GameUI::FindPanelByHandler(kHandler);
    if (!info.panel || !info.visible) {
        if (r.panel) {
            r.Silence();
            r.panel = nullptr;
        }
        return;
    }
    void* panel = info.panel;
    if (panel != r.panel) {
        r.Silence();
        r.panel = panel;
        r.lastState = -1;
        r.discovered = false;
    }
    const int state = GameUI::FlashInt(panel, "nGameState");
    if (state != r.lastState) {
        r.lastState = state;
        if (state == kGameStart)
            Tune(panel, sOptions);
        if (state == 1) {
            r.discovered = false;
            r.discoverUntil = GetTickCount64() + 2000;
        } else {
            r.Silence();
        }
    }
    if (state != 1)
        return;
    if (!r.discovered) {
        if (Discover(r, panel)) {
            r.discovered = true;
            LOG_INFO("SkillGame: %zu moving blocks, %zu barriers%s", r.blocks.size(), r.barriers.size(),
                r.blocks.empty() ? "" : (" (ring 0 at " + std::to_string(r.blocks.front().omega) + " rad/s)").c_str());
        } else {
            if (GetTickCount64() > r.discoverUntil) {
                LOG_WARN("SkillGame: no rings readable at %sBlock<r>-<n> — radar off for this game", kClip);
                r.discovered = true; // blocks / barriers stay empty: PlayRadar never runs
            }
            return;
        }
    }
    if (!r.blocks.empty() || !r.barriers.empty())
        PlayRadar(r, panel);
}

const Recipe kSkillGameRecipe{"skill game", ProbePreGame, BuildPreGame, PreGameName};
const Recipe kSkillGameResultRecipe{"skill game result", ProbeResult, BuildResult, NoName, nullptr, /*readAll*/ true};

} // namespace Recipes
} // namespace Navigator
