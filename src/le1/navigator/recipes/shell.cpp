// Shell recipes — the screens before a career is loaded. docs/surfaces/main-menu.md has the map
// these are built from (handler commands, Flash paths, TLK ids).

#include "navigator/recipes.h"

#include "game/game_ui.h"
#include "input_arbiter.h"
#include "log.h"
#include "vocab.h"

#include <cstdio>
#include <iterator>
#include <memory>
#include <string>

#include <windows.h>

namespace Navigator {
namespace Recipes {
namespace {

// ---- main menu (BioSFHandler_PCMainMenu on gui_sf_mainmenu.MainMenu) ----
//
// The Flash movie owns the list: two lists in fact, the main one (menuOptionsMC) and the Extras
// submenu (extraMC), with `bInExtras` saying which is showing and `nSelectedEntry` the game's
// cursor in it. We read both every poll and drive the game through the movie's own entry points:
// DPadUP / DPadDOWN to move its cursor (which also plays the native scroll sound), and doClick to
// press the selected item — the exact path its own Enter/click takes, Extras submenu included.

constexpr const char* kMainMenuHandler = "BioSFHandler_PCMainMenu";

std::string ItemPath(bool extras, int index)
{
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%s.Text%02d", extras ? "extraMC" : "menuOptionsMC", index + 1);
    return buf;
}

// Step the movie's cursor to `index` one DPad press at a time, re-reading after each so a press
// the movie refused (list edge) cannot loop us.
void MoveGameCursor(void* panel, int index)
{
    for (int guard = 0; guard < 8; guard++) {
        int current = GameUI::FlashInt(panel, "nSelectedEntry");
        if (current == index)
            return;
        GameUI::FlashInvoke(panel, current < index ? "DPadDOWN" : "DPadUP");
        if (GameUI::FlashInt(panel, "nSelectedEntry") == current) {
            LOG_WARN("MainMenu: cursor stuck at %d moving to %d", current, index);
            return;
        }
    }
}

std::unique_ptr<GraphRender> BuildMainMenu()
{
    void* panel = gScreen;
    const bool extras = GameUI::FlashBool(panel, "bInExtras");
    const int count = GameUI::FlashInt(panel, extras ? "nExtrasOptions" : "nMainMenuOptions");
    if (count <= 0 || count > 6)
        return nullptr; // movie not initialised yet (InitializeMainMenu not run)
    const int selected = GameUI::FlashInt(panel, "nSelectedEntry");

    // A list switch (into Extras, or Escape back out) replaces every id; land on the item the
    // movie selected for the new list (Extras itself, on the way back) rather than by position.
    static int sLastMode = -1;
    const std::string prefix = extras ? "extras/" : "main/";
    if (sLastMode != static_cast<int>(extras)) {
        sLastMode = static_cast<int>(extras);
        gState.NextSuggestedMove = ControlId::Structural(prefix + std::to_string(selected));
        std::string labels;
        for (int i = 0; i < count; i++)
            labels += " [" + GameUI::FlashString(panel, ItemPath(extras, i) + ".textBoxMC.textBox.text") + "]";
        LOG_INFO("MainMenu: %s list, %d items, selected %d:%s", extras ? "extras" : "main", count,
            selected, labels.c_str());
    }

    GraphBuilder b(&gState.Expanded);
    if (extras)
        b.PushContext(Vocab::ContextExtras);
    for (int i = 0; i < count; i++) {
        std::string label = GameUI::ResolveLabel(
            GameUI::FlashString(panel, ItemPath(extras, i) + ".textBoxMC.textBox.text"));
        if (label.empty())
            label = Vocab::UnnamedItem(i);

        ControlId id = ControlId::Structural(prefix + std::to_string(i));
        gWriteBack[id.StructuralKey] = [panel, i]() { MoveGameCursor(panel, i); };

        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.Announcements.emplace_back(NodeAnnouncement(
            [on = (i == selected)]() { return on ? std::string("selected") : std::string(); }, false,
            AnnouncementKinds::Selected));
        vt.OnActivate = [panel, i]() {
            MoveGameCursor(panel, i);
            GameUI::FlashInvoke(panel, "doClick");
        };
        b.AddItem(std::move(id), std::move(vt));
    }
    if (extras)
        b.PopContext();
    return b.Build();
}

void* ProbeMainMenu()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler(kMainMenuHandler);
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

std::string MainMenuName()
{
    return Vocab::ScreenMainMenu;
}

// At a list edge the movie's own DPad handler refuses the move and plays `guierror` — exactly the
// vanilla feedback, so hand the press to it.
void MainMenuEdge(GraphDir dir)
{
    if (dir == GraphDir::Up)
        GameUI::FlashInvoke(gScreen, "DPadUP");
    else if (dir == GraphDir::Down)
        GameUI::FlashInvoke(gScreen, "DPadDOWN");
}

// ---- the panel probe shared by the simple recipes ----

void* ProbeFocusedHandler(const char* handlerClass)
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler(handlerClass);
    if (!info.panel || !info.focus || !info.visible)
        return nullptr;
    return info.panel;
}

// A read-only line keyed on its own text, so a changed message is a new node and the differ
// speaks it (a key that stayed put would keep the old words silent).
void AddText(GraphBuilder& b, const std::string& key, const std::string& text)
{
    if (text.empty())
        return;
    b.AddLabel(ControlId::Structural(key + "/" + text), [text]() { return text; });
}

// ---- splash: "PRESS ANY KEY" (BioSFHandler_PCSplash on gui_sf_mainmenu.Splash) ----
//
// Two text fields: the legal blurb (LegalMC.LegalBlurb, shown on first boot and faded out by
// script) and the pulsing prompt StartPulse.Text (TLK 178791). Read-only: any key except the
// arrows (claimed for review) reaches the movie's own key listener and advances, Enter included,
// because nothing here is activatable.

std::unique_ptr<GraphRender> BuildSplash()
{
    void* panel = gScreen;
    GraphBuilder b(&gState.Expanded);
    if (GameUI::FlashBool(panel, "LegalMC._visible"))
        AddText(b, "splash/legal", GameUI::FlashString(panel, "LegalMC.LegalBlurb.text"));
    AddText(b, "splash/prompt", GameUI::ResolveLabel(GameUI::FlashString(panel, "StartPulse.Text.text")));
    return b.Build();
}

void* ProbeSplash()
{
    return ProbeFocusedHandler("BioSFHandler_PCSplash");
}

std::string NoName()
{
    return {};
}

// ---- message box (BioSFHandler_MessageBox on gui_sf_utility.WindowPop) ----
//
// Natives fill it (DisplayMessageBox*), so everything is read back from the movie: the rendered
// message at windowMC.boxMC.Internal.Text and up to three buttons, each present when its
// s{A,B,Y}ButtonText is non-empty. A button press goes through the movie's own aOnPress /
// bOnPress / yOnPress — its sound, its fade-out, then the fscommand to script.

struct MsgButton {
    const char* key;
    const char* textVar;
    const char* field;
    const char* press;
};

constexpr MsgButton kMsgButtons[] = {
    {"a", "sAButtonText", "windowMC.boxMC.Internal.ABtn.textMC.textBox.text", "aOnPress"},
    {"y", "sYButtonText", "windowMC.boxMC.Internal.YBtn.textMC.textBox.text", "yOnPress"},
    {"b", "sBButtonText", "windowMC.boxMC.Internal.BBtn.textMC.textBox.text", "bOnPress"},
};

std::string MessageText(void* panel)
{
    std::string text = GameUI::FlashString(panel, "windowMC.boxMC.Internal.Text.text");
    if (text.empty())
        text = GameUI::FlashString(panel, "sCurrentMessage");
    return GameUI::ResolveLabel(text);
}

std::unique_ptr<GraphRender> BuildMessageBox()
{
    void* panel = gScreen;
    std::string message = MessageText(panel);

    GraphBuilder b(&gState.Expanded);
    b.BeginStop("message");
    AddText(b, "msg/text", message);

    b.BeginStop("buttons");
    bool any = false;
    for (const MsgButton& btn : kMsgButtons) {
        std::string label = GameUI::FlashString(panel, btn.textVar);
        if (label.empty())
            continue;
        std::string shown = GameUI::FlashString(panel, btn.field);
        label = GameUI::ResolveLabel(shown.empty() ? label : shown);

        // Keyed on the message too: a new box with the same buttons must land and speak again.
        ControlId id = ControlId::Structural("msg/" + std::string(btn.key) + "/" + message);
        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.OnActivate = [panel, press = btn.press]() { GameUI::FlashInvoke(panel, press); };
        if (!any)
            b.SetStart(id);
        any = true;
        b.AddItem(std::move(id), std::move(vt));
    }

    static std::string sLogged;
    if (message != sLogged) {
        sLogged = message;
        LOG_INFO("MessageBox: \"%s\" (buttons A=\"%s\" B=\"%s\" Y=\"%s\")", message.c_str(),
            GameUI::FlashString(panel, "sAButtonText").c_str(),
            GameUI::FlashString(panel, "sBButtonText").c_str(),
            GameUI::FlashString(panel, "sYButtonText").c_str());
    }
    return b.Build();
}

void* ProbeMessageBox()
{
    return ProbeFocusedHandler("BioSFHandler_MessageBox");
}

// The message itself is the "name": spoken first, then the landing button.
std::string MessageBoxName()
{
    return MessageText(gScreen);
}

// ---- death screen: "CRITICAL MISSION FAILURE" (BioSFHandler_GameOver on GUI_SF_GameOver.GameOver) ----
//
// docs/surfaces/game-over.md. The title is SetGameOverString's text (TLK 157152); the PC frame
// (_root frame 2, PCGameOver) has three PCActionButtonManager buttons whose labels are static
// text in unnamed clips, so they are read from the same TLK ids the movie shows. The gamepad
// frame (GameOver) has only the A/X/B legend. Activation calls the movie's own press functions
// (the fscommands to the handler, which plays the GameOver* sounds); focus write-back hovers the
// button through its own onRollOver/onRollOut (highlight + PCMouseHover, as with the mouse).

struct DeathButton {
    const char* key;
    const char* clip;   // under PCGameOver.deathButtons.btnGroup
    int pcLabel;        // the PC button's text
    int padLabel;       // the gamepad legend's text
    const char* press;  // root function
};

constexpr DeathButton kDeathButtons[] = {
    {"resume", "resumeLast", 174530, 157151, "resumeOnPress"}, // Resume Last Save
    {"load", "showLoad", 174531, 157150, "loadOnPress"},       // Show Load Screen
    {"exit", "exitTo", 174529, 157149, "exitOnPress"},         // Exit to Main Menu
};

constexpr const char* kDeathButtonGroup = "PCGameOver.deathButtons.btnGroup.";

std::string GameOverText(void* panel)
{
    std::string text = GameUI::FlashString(panel, "PCGameOver.deathButtons.GameOverMsg.text");
    if (text.empty())
        text = GameUI::FlashString(panel, "GameOver.deathButtons.GameOverMsg.text");
    text = GameUI::ResolveLabel(text);
    return text.empty() ? GameUI::StringRef(157152) : text;
}

void* gDeathPanel = nullptr; // the panel gDeathHovered belongs to
int gDeathHovered = -1;      // the button our write-back last hovered

void HoverDeathButton(void* panel, int index)
{
    if (gDeathPanel != panel) {
        gDeathPanel = panel;
        gDeathHovered = -1;
    }
    if (gDeathHovered == index || GameUI::FlashBool(panel, "bUsingGamepad"))
        return;
    if (gDeathHovered >= 0)
        GameUI::FlashInvoke(panel, std::string(kDeathButtonGroup) + kDeathButtons[gDeathHovered].clip + ".onRollOut");
    GameUI::FlashInvoke(panel, std::string(kDeathButtonGroup) + kDeathButtons[index].clip + ".onRollOver");
    gDeathHovered = index;
}

std::unique_ptr<GraphRender> BuildGameOver()
{
    void* panel = gScreen;
    const bool gamepad = GameUI::FlashBool(panel, "bUsingGamepad");

    GraphBuilder b(&gState.Expanded);
    for (int i = 0; i < static_cast<int>(std::size(kDeathButtons)); i++) {
        const DeathButton& btn = kDeathButtons[i];
        std::string label = GameUI::StringRef(gamepad ? btn.padLabel : btn.pcLabel);
        if (label.empty())
            label = Vocab::UnnamedItem(i);

        ControlId id = ControlId::Structural(std::string("gameover/") + btn.key);
        gWriteBack[id.StructuralKey] = [panel, i]() { HoverDeathButton(panel, i); };

        NodeVtable vt;
        vt.Type = &ButtonType();
        vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
        vt.Announcements.back().Kind = AnnouncementKinds::Label;
        vt.OnActivate = [panel, press = btn.press]() {
            LOG_INFO("GameOver: %s", press);
            GameUI::FlashInvoke(panel, press);
        };
        b.AddItem(std::move(id), std::move(vt));
    }
    return b.Build();
}

void* ProbeGameOver()
{
    // Input is disabled while "Resume Last Save" loads; nothing to drive then.
    GameUI::PanelInfo info = GameUI::FindPanelByHandler("BioSFHandler_GameOver");
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

std::string GameOverName()
{
    return GameOverText(gScreen);
}

// The movie's key listener answers every key it does not use with `guierror`: hand it the arrow.
void GameOverEdge(GraphDir dir)
{
    switch (dir) {
    case GraphDir::Up: InputArbiter::InjectKey(VK_UP); break;
    case GraphDir::Down: InputArbiter::InjectKey(VK_DOWN); break;
    case GraphDir::Left: InputArbiter::InjectKey(VK_LEFT); break;
    case GraphDir::Right: InputArbiter::InjectKey(VK_RIGHT); break;
    }
}

} // namespace

const Recipe kGameOverRecipe{"game over", ProbeGameOver, BuildGameOver, GameOverName, GameOverEdge};
const Recipe kMainMenuRecipe{"main menu", ProbeMainMenu, BuildMainMenu, MainMenuName, MainMenuEdge};
const Recipe kSplashRecipe{"splash", ProbeSplash, BuildSplash, NoName, nullptr, /*readAll*/ true};
const Recipe kMessageBoxRecipe{"message box", ProbeMessageBox, BuildMessageBox, MessageBoxName};

} // namespace Recipes
} // namespace Navigator
