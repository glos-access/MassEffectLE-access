#pragma once

// The game's Scaleform UI, as seen from outside the SDK.
//
// LE1 builds every screen the same way (docs/surfaces/README.md): a BioSFPanel is one Flash movie,
// and one or more BioSFHandler_* script objects drive it. The BioSFManager (the viewport client's
// MassEffectGuiManager) owns the panel list, the modal stack and the input-focus panel.
//
// Implemented in game_ui_impl.inl, which plugin.cpp includes after the SDK — the SDK headers
// define non-inline symbols and may live in one translation unit only. Everything here takes and
// returns opaque pointers and STL types, so the navigator and the recipes stay SDK-free.
//
// GAME THREAD ONLY: every function that reads a panel or calls into script runs ProcessEvent.
// Handles are valid for the tick that produced them; never keep one across ticks without
// revalidating it with IsLivePanel.

#include <cstddef>
#include <string>
#include <vector>

namespace GameUI {

/// Called from the ProcessEvent hook for every event; picks up the GUI manager the first time
/// it ticks. Cheap: one pointer compare per call after that.
void ObserveEvent(void* object, void* function);

/// One panel as the manager lists it.
struct PanelInfo {
    void* panel = nullptr;
    void* handler = nullptr;   // first script handler (the one the movie talks to), or null
    std::string handlerClass;  // e.g. "BioSFHandler_PCMainMenu"
    std::string tag;           // the panel's movie tag (nmTag)
    bool visible = false;
    bool inputDisabled = false;
    bool modal = false;        // on the modal stack
    bool focus = false;        // the manager's input-focus panel
};

/// True once the GUI manager has been seen.
bool Ready();

/// Every panel the manager has, in its list order, with modal-stack membership and focus marked.
std::vector<PanelInfo> ListPanels();

/// The panel that has input focus (the manager's focus panel), or null.
PanelInfo FocusPanel();

/// The live panel whose first handler is exactly this class (no subclasses), or an empty info.
PanelInfo FindPanelByHandler(const char* handlerClass);

/// Still in the manager's panel list (and not being removed).
bool IsLivePanel(void* panel);

// ---- Flash, via the panel's natives (paths are relative to _root, e.g. "menuOptionsMC.Text01") ----

bool FlashAvailable(void* panel, const std::string& path);
std::string FlashString(void* panel, const std::string& path);
int FlashInt(void* panel, const std::string& path);
bool FlashBool(void* panel, const std::string& path);
float FlashFloat(void* panel, const std::string& path);
void FlashInvoke(void* panel, const std::string& method);
/// The same with integer arguments (BioSFPanel.InvokeMethodArgs), e.g. the HUD's activatePower(i).
void FlashInvokeInts(void* panel, const std::string& method, std::initializer_list<int> args);

// Writes: a movie variable, as its own script would set it (no setter runs, no event fires).
void FlashSetBool(void* panel, const std::string& path, bool value);
void FlashSetFloat(void* panel, const std::string& path, float value);
void FlashSetString(void* panel, const std::string& path, const std::string& value);

// ---- subtitles ----

/// The game's one BioSubtitles object (BioWorldInfo.m_Subtitles). Every on-screen subtitle goes
/// through it: conversation lines, ambient barks, cinematics, the loading-screen text
/// (docs/surfaces/conversation.md).
struct SubtitleInfo {
    bool available = false;  // a world with a subtitles object exists
    std::string text;        // m_sSubtitle, whitespace collapsed; empty when nothing is showing
    int renderMode = 0;      // ESubtitlesRenderMode: 0 none, 1 default, 2 top, 3 bottom, 4 ambient, 5 loadscreen
    bool alert = false;      // m_bAlert
};

SubtitleInfo CurrentSubtitle();

/// Cutscene lines whose subtitle never reaches BioSubtitles: a BioSeqAct_FaceOnlyVO with
/// m_bUseRenderThreadSubtitles draws its own on the render thread (the Citadel arrival's lines
/// over the Bink shots: Joker, Citadel control). Each new subtitle such a node shows, once,
/// "Speaker: line" as on screen; lines the scene hides (m_bForceHideSubtitles) are not returned.
/// Game thread; call every tick.
std::vector<std::string> NewRenderThreadSubtitles();

/// Keep those subtitles off the screen (the dev recorder): sets m_bForceHideSubtitles on the
/// nodes, restored on false. Their lines are still returned by NewRenderThreadSubtitles.
void HideRenderThreadSubtitles(bool hide);
// Every TU must lay these structs out alike; plugin.cpp includes this after the SDK, whose
// Utilities.h leaks `#pragma pack(4)` (reset there with `#pragma pack()`). Fails the build if it
// ever leaks again instead of crashing the game.
static_assert(offsetof(SubtitleInfo, text) == 8, "GameUI structs under a leaked #pragma pack");

// ---- conversation (docs/surfaces/conversation.md) ----

/// The Conversation panel (BioSFHandler_Conversation on GUI_SF_Conversation.Conversation).
struct ConversationInfo {
    void* panel = nullptr;
    void* handler = nullptr;
    bool live = false;            // up, visible and input-enabled: a real conversation, not a bark
    bool focused = false;         // the input-focus panel, or at least no other modal panel covers it
    bool investigateMenu = false; // m_bDisplayInvestigateSubMenu
};

ConversationInfo Conversation();

/// Point the handler's mouse vector at a slot; its own Update moves the arrow next frame (with
/// the vanilla ConversationOptionChange sound).
void ConversationAim(void* handler, int slot);

/// handler.SelectConversationSegment() — exactly a left click (SelectResponse): queue the reply
/// under the arrow, or bring the wheel up early while a line plays.
void ConversationSelect(void* handler);

// ---- pause menu (docs/surfaces/pause-menu.md) ----

/// Point the browser wheel handler's stick vector (vInput) at `degrees` (the movie's
/// setArrowPosition angle). Its own Update turns the arrow there every frame and selects that
/// segment, with the vanilla BrowserSegmentChange sound when the segment changes.
void BrowserWheelAim(void* handler, int degrees);

// ---- inventory (docs/surfaces/inventory.md) ----

/// Mark or unmark an item as junk, as the movie's junk icon does (ExternalInterface MarkItemAsJunk
/// / fscommand JunkXMod), then have the handler repopulate its list so the icon shows the new
/// state. `index` is the handler's list index (the movie's getGameSideItemIndex; minus one more
/// in Upgrades mode). The movie's own path is mouse / right stick only.
bool InventoryMarkJunk(bool upgrades, int index, bool junk);

/// The upgrade slot types of the item equipped in the shown slot, in slot order (BioItemXModdable
/// m_slotSpecs, as RetrieveXModAtVirtualSlot walks them; BioSFHandler_XMods.lstXModSlotTypeTitles
/// names them). Empty when nothing is equipped or the item takes no upgrades. LE1 only
/// (src/le1/game/inventory_impl.inl).
std::vector<int> InventoryEquippedUpgradeTypes();

// ---- credits (docs/surfaces/credits.md) ----

/// BioSFHandler_Credits' sections, resolved: the fading cards, then the scrolling sections, in the
/// order the movie shows them. `names` is the TLK string as sent to the movie ("|" between names).
struct CreditSection {
    std::string heading, title, names;
};
struct CreditsData {
    std::vector<CreditSection> flashing, scrolling;
    int flashIndex = 0; // nCreditIndex: the card on screen while the cards play
};
CreditsData Credits(void* handler);

// ---- achievements (docs/surfaces/achievements.md) ----

/// One medal of BioSFHandler_Achievement.m_lstAchievements, in the handler's order: its title and
/// the text the screen shows under it (srComplete once earned, else srIncomplete).
struct AchievementInfo {
    std::string title, text;
    bool earned = false;
};
std::vector<AchievementInfo> Achievements(void* handler);

// ---- area map (docs/surfaces/area-map.md) ----

/// The area-map handler's m_levelBox: the world X/Y rectangle the movie's 0..1 map coordinates
/// span. When exactly one axis runs backwards (Max <= Min) the native swaps them: map x is then
/// world Y and map y world X (0x140af6290, Initialize and SetDestination alike).
struct AreaMapBox {
    float minX = 0, minY = 0, maxX = 0, maxY = 0;
    bool valid = false;
};
AreaMapBox AreaMapLevelBox(void* handler);

// ---- store (docs/surfaces/store.md) ----

/// Mark or unmark the store's current item (the handler's m_currentGUIIndex, which follows the
/// movie's cursor through SelectItemShop) as junk, as the movie's junk icon does (ExternalInterface
/// MarkItemAsJunk), then RebuildAndUpdateShopInventory(guiIndex, false) so the icon is redrawn with
/// the cursor kept. The movie's own path is mouse / right stick only.
bool ShopMarkJunk(int guiIndex, bool junk);

// ---- script ----

/// The handler's HandleEvent(nCommand, []) — exactly what an fscommand from the movie delivers.
/// `function` is the full UFunction path, e.g. "Function SFXGame.BioSFHandler_MainMenu.HandleEvent".
bool CallHandleEvent(void* handler, const char* function, int command);

/// Text for a TLK string id ("$134501" style labels), or empty when unresolved.
std::string StringRef(int id);

/// The currency's name, for labels the game shows only as a credits icon (the HUD feed, the
/// inventory's resource box). 162627: RU "Кредиты", EN 'Credits ("Creds")' — the trailing
/// translator's note is dropped. Not 169889 / 134503 / 174535: in RU those are the authors
/// screen ("Авторы").
inline std::string CreditsLabel()
{
    std::string label = StringRef(162627);
    const size_t note = label.find(" (");
    if (note != std::string::npos && !label.empty() && label.back() == ')')
        label.resize(note);
    return label;
}

/// Flash text after Scaleform's own translation: a label still reading "$<id>" is resolved
/// through StringRef. Anything else passes through.
std::string ResolveLabel(const std::string& text);

} // namespace GameUI
