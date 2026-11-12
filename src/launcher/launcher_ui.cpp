#include "launcher/launcher_ui.h"

#include "launcher/vocab.h"
#include "log.h"
#include "speech.h"

#include <windows.h>

#include <cstring>
#include <iterator>
#include <string>
#include <unordered_map>

// Sources: reference/extracted/launcher/as/{LauncherUI,OptionsUI,EulaUI,ErrorDialog,Credits}; the
// surface notes are docs/surfaces/launcher.md.

namespace LauncherUI {

namespace {

namespace V = LauncherVocab;
using Gfx::Movie;
using Gfx::PlainText;

// ---- the native app object (LauncherApp_PC), recovered from the launcher binary ----
constexpr uintptr_t kRvaAppInstance = 0xd530d8; // LauncherApp_PC* global
constexpr size_t kAppState = 0xe4;               // int: which screen the host is driving
constexpr size_t kAppMovies = 0x1b8;             // std::vector<MovieWrapper*>
constexpr size_t kWrapperView = 0x38;            // GPtr<GFxMovieView>

constexpr int kStateLegal = 6;    // ShowEula / first-run legal screens
constexpr int kStateCredits = 11; // ShowCredits

uintptr_t sBase = 0;

void* App() { return *reinterpret_cast<void**>(sBase + kRvaAppInstance); }

int AppState() {
    void* app = App();
    return app ? *reinterpret_cast<int*>(static_cast<char*>(app) + kAppState) : -1;
}

enum class MovieKind { Unknown, Launcher, Legal, Credits, Error };

std::unordered_map<void*, MovieKind> sKinds;

MovieKind Classify(Movie m) {
    if (m.IsDefined("_root.theScreen.inSceneOptionsPanel")) return MovieKind::Launcher;
    if (m.IsDefined("_root.theScreen.eulaText")) return MovieKind::Legal;
    if (m.IsDefined("_root.credits")) return MovieKind::Credits;
    if (m.IsDefined("_root.ErrorPopup")) return MovieKind::Error;
    return MovieKind::Unknown;
}

Movie FindMovie(MovieKind kind) {
    void* app = App();
    if (!app) return Movie{};
    auto* vec = reinterpret_cast<void**>(static_cast<char*>(app) + kAppMovies);
    auto** begin = static_cast<void**>(vec[0]);
    auto** end = static_cast<void**>(vec[1]);
    if (!begin || end < begin || end - begin > 16) return Movie{};
    for (auto** it = begin; it != end; ++it) {
        if (!*it) continue;
        void* view = *reinterpret_cast<void**>(static_cast<char*>(*it) + kWrapperView);
        if (!view) continue;
        auto found = sKinds.find(view);
        MovieKind k = found != sKinds.end() ? found->second : MovieKind::Unknown;
        if (k == MovieKind::Unknown) {
            k = Classify(Movie{view});
            if (k != MovieKind::Unknown) {
                sKinds[view] = k;
                LOG_INFO("Movie %p classified as %d", view, static_cast<int>(k));
            }
        }
        if (k == kind) return Movie{view};
    }
    return Movie{};
}

// ---- what was last said ----

enum class Screen { None, PressStart, Cards, Options, Legal, Credits, Error, Starting };

Screen sScreen = Screen::None;
bool sErrorActive = false;
std::string sLastAnnouncement; // what R repeats

// Per-screen focus memory, reset whenever the screen changes.
int sLastGame = -1;
std::string sLastItem;
int sLastRow = -1;
std::string sLastValue;
std::string sLastStage;

bool sCardsHelpGiven = false;
bool sOptionsHelpGiven = false;

void Say(const std::string& text, bool interrupt = true) {
    if (text.empty()) return;
    LOG_INFO("Say: %s", text.c_str());
    Speech::Speak(text, interrupt);
}

void Announce(const std::string& text) {
    sLastAnnouncement = text;
    Say(text, true);
}

bool EnterScreen(Screen s) {
    if (sScreen == s) return false;
    LOG_INFO("Screen %d -> %d", static_cast<int>(sScreen), static_cast<int>(s));
    sScreen = s;
    sLastGame = -1;
    sLastItem.clear();
    sLastRow = -1;
    sLastValue.clear();
    sLastStage.clear();
    return true;
}

std::string Join(std::string a, const std::string& sep, const std::string& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    return a + sep + b;
}

const char* GameName(int idx) { return idx >= 0 && idx < 3 ? V::GameNames[idx] : ""; }

std::string Text(Movie m, const std::string& path) { return PlainText(m.GetString(path.c_str())); }

// ---- main screen: game cards ----

constexpr const char* kScreen = "_root.theScreen";

std::string LastSaveText(Movie m, int idx) {
    const std::string save = std::string(kScreen) + ".lastSaveData";
    if (static_cast<int>(m.GetNumber((save + ".gameIdx").c_str(), 0)) != idx + 1) return {};
    std::string details = Join(Text(m, save + ".characterName"), ", ", Text(m, save + ".classText"));
    details = Join(details, ", ", Text(m, save + ".levelText"));
    return details.empty() ? std::string{} : std::string(V::LastSave) + " " + details;
}

void PollCards(Movie m) {
    const int idx = static_cast<int>(m.GetNumber("_root.theScreen.selectedIndex", -1));
    const std::string item = Text(m, "_root.theScreen.m_activeCardMenuItem.Text.text");
    const bool entered = EnterScreen(Screen::Cards);
    if (!entered && idx == sLastGame && item == sLastItem) return;

    std::string text;
    if (entered || idx != sLastGame) {
        text = Join(GameName(idx), ", ", item);
        text = Join(text, ". ", LastSaveText(m, idx));
    } else {
        text = item;
    }
    sLastGame = idx;
    sLastItem = item;
    Announce(text);
    if (entered && !sCardsHelpGiven) {
        sCardsHelpGiven = true;
        Say(V::CardsHelp, false);
    }
}

// ---- options panel ----

constexpr const char* kPanel = "_root.theScreen.inSceneOptionsPanel";

struct OptionRow {
    const char* label;  // TextField with the row name
    const char* widget; // TextSlider or RadioGroup
    bool slider;
};

// OptionsPanel.setOptionSelections() order.
constexpr OptionRow kRows[] = {
    {"languageSelectionText", "languageTextSlider", true},
    {"englishVOText", "englishVOOption", false},
    {"fontSizeText", "fontSizeTextSlider", true},
    {"controllerVibrationText", "rumbleOption", false},
    {"gameplayFeedbackText", "feedbackOption", false},
    {"crashFeedbackText", "bugOption", false},
};

std::string RowLabel(Movie m, int row) {
    if (row < 0 || row >= static_cast<int>(std::size(kRows))) return {};
    return Text(m, std::string(kPanel) + "." + kRows[row].label + ".text");
}

std::string RowValue(Movie m, int row) {
    if (row < 0 || row >= static_cast<int>(std::size(kRows))) return {};
    const std::string w = std::string(kPanel) + "." + kRows[row].widget;
    if (kRows[row].slider) return Text(m, w + ".labelTxt.text");
    const bool on = m.GetBool((w + "._isOn").c_str());
    return Text(m, w + (on ? ".rightButton" : ".leftButton") + ".Label.textBox.text");
}

void PollOptions(Movie m) {
    const int row = static_cast<int>(m.GetNumber((std::string(kPanel) + ".selectedIndex").c_str(), -1));
    const std::string value = RowValue(m, row);
    const bool entered = EnterScreen(Screen::Options);
    if (!entered && row == sLastRow && value == sLastValue) return;

    const bool rowChanged = entered || row != sLastRow;
    sLastRow = row;
    sLastValue = value;
    if (!rowChanged) {
        Announce(value);
        return;
    }
    std::string text = Join(RowLabel(m, row), ", ", value);
    if (entered) text = Join(Text(m, std::string(kPanel) + ".optionsTitleText.text"), ". ", text);
    Announce(text);
    Say(Text(m, std::string(kPanel) + ".detailsText.text"), false);
    if (entered && !sOptionsHelpGiven) {
        sOptionsHelpGiven = true;
        Say(V::OptionsHelp, false);
    }
}

// ---- legal screens (EulaUI): three stages of scrolling text ----

std::string ButtonLabel(Movie m, const char* pcButton, const char* consoleButton) {
    std::string s = Text(m, std::string(kScreen) + "." + pcButton + ".textMC.textBox.text");
    if (s.empty()) s = Text(m, std::string(kScreen) + "." + consoleButton + ".textBox.text");
    return s;
}

void PollLegal() {
    Movie m = FindMovie(MovieKind::Legal);
    if (!m) return;
    const std::string stage = m.GetString("_root.theScreen.currentStage._name");
    const bool entered = EnterScreen(Screen::Legal);
    if (!entered && stage == sLastStage) return;
    sLastStage = stage;
    if (stage.empty()) return;

    std::string text = Text(m, "_root.theScreen.currentStage.text");
    if (m.GetBool("_root.theScreen.acceptanceText._visible"))
        text = Join(text, "\n", Text(m, "_root.theScreen.acceptanceText.text"));
    std::string keys = V::LegalHelp;
    const std::string accept = ButtonLabel(m, "acceptButton", "acceptConsole");
    const std::string decline = ButtonLabel(m, "declineButton", "declineConsole");
    if (!accept.empty()) keys += std::string(" ") + V::Enter + " " + accept + ".";
    if (!decline.empty()) keys += std::string(" ") + V::Escape + " " + decline + ".";
    Announce(Join(text, "\n", keys));
}

// ---- credits ----

void PollCredits() {
    if (!EnterScreen(Screen::Credits)) return;
    std::string label;
    if (Movie m = FindMovie(MovieKind::Launcher)) label = Text(m, "_root.theScreen.CreditsBtn_PC.Text.text");
    Announce(Join(label, ". ", V::CreditsHelp));
}

// Press a PC-only main-screen button through its own handlers, as a mouse click would: onPress
// plays the vanilla click and highlight, onRelease performs the action.
bool PressButton(const char* button) {
    Movie m = FindMovie(MovieKind::Launcher);
    if (!m) return false;
    const std::string base = std::string(kScreen) + "." + button;
    m.Invoke((base + ".onPress").c_str());
    m.Invoke((base + ".onRelease").c_str());
    LOG_INFO("Pressed %s", button);
    return true;
}

} // namespace

void Init(uintptr_t imageBase) { sBase = imageBase; }

void OnExternalCall(void*, const char* method, const Gfx::Value* args, unsigned argc) {
    if (!method) return;
    if (strcmp(method, "HandleErrorInput") == 0) {
        // The dialog listens to Enter/Escape even while hidden; only a visible one ends our state.
        if (sErrorActive) {
            sErrorActive = false;
            EnterScreen(Screen::None); // re-announce whatever is underneath
        }
        return;
    }
    if (strcmp(method, "PlaySound") != 0 && strcmp(method, "Localize") != 0 && strncmp(method, "Get", 3) != 0 &&
        strncmp(method, "Is", 2) != 0 && strcmp(method, "UsePS4CircleToAccept") != 0) {
        std::string first = argc > 0 ? args[0].ToString() : std::string{};
        LOG_DEBUG("AS -> host: %s(%s%s)", method, first.c_str(), argc > 1 ? ", ..." : "");
    }
}

void OnHostInvoke(const char* path, const Gfx::Value* args, unsigned argc) {
    if (!path) return;
    if (strcmp(path, "theScreen.UpdateInstallAll") != 0) // every frame
        LOG_DEBUG("host -> AS: %s (%u args)", path, argc);
    if (strstr(path, "ShowErrorPopup")) {
        // ShowErrorPopup(errorTitle, errorBody, button1Str, button1_PCStr, button2Str, button2_PCStr)
        auto arg = [&](unsigned i) { return i < argc ? PlainText(args[i].ToString()) : std::string{}; };
        std::string text = Join(arg(0), ". ", arg(1));
        std::string b1 = arg(3).empty() ? arg(2) : arg(3);
        std::string b2 = arg(5).empty() ? arg(4) : arg(5);
        if (!b1.empty()) text = Join(text, ". ", std::string(V::Enter) + " " + b1);
        if (!b2.empty()) text = Join(text, ". ", std::string(V::Escape) + " " + b2);
        sErrorActive = true;
        EnterScreen(Screen::Error);
        Announce(text);
        return;
    }
    if (strcmp(path, "theScreen.GameStarting") == 0) {
        int idx = -1;
        if (Movie m = FindMovie(MovieKind::Launcher)) idx = static_cast<int>(m.GetNumber("_root.theScreen.selectedIndex", -1));
        EnterScreen(Screen::Starting);
        Announce(Join(V::Starting, " ", GameName(idx)));
        return;
    }
}

void Poll() {
    if (sErrorActive) return;

    const int state = AppState();
    if (state == kStateLegal) {
        PollLegal();
        return;
    }
    if (state == kStateCredits) {
        PollCredits();
        return;
    }

    Movie m = FindMovie(MovieKind::Launcher);
    if (!m) return;
    if (m.GetBool("_root.theScreen.textAnim._visible")) {
        if (EnterScreen(Screen::PressStart))
            Announce(Text(m, "_root.theScreen.textAnim.pressStartText.theText.text"));
        return;
    }
    if (m.GetBool((std::string(kPanel) + "._visible").c_str())) {
        PollOptions(m);
        return;
    }
    if (m.GetBool("_root.theScreen.GameFadeAnim._visible")) {
        EnterScreen(Screen::Starting); // announced by the GameStarting invoke
        return;
    }
    if (m.GetBool("_root.theScreen.m_navButtonsVisible")) PollCards(m);
}

bool OnKeyDown(unsigned vk) {
    Poll(); // act on the screen as it is now, not as of the last tick

    if (vk == 'R' && sScreen != Screen::None && sScreen != Screen::PressStart) {
        Say(sLastAnnouncement, true);
        return true;
    }
    if (sScreen != Screen::Cards || sErrorActive) return false;
    switch (vk) {
    case 'O': return PressButton("OptionsBtn_PC");
    case 'C': return PressButton("CreditsBtn_PC");
    case VK_ESCAPE: return PressButton("ExitBtn_PC");
    default: return false;
    }
}

} // namespace LauncherUI
