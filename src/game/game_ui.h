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
void FlashInvoke(void* panel, const std::string& method);

// ---- script ----

/// The handler's HandleEvent(nCommand, []) — exactly what an fscommand from the movie delivers.
/// `function` is the full UFunction path, e.g. "Function SFXGame.BioSFHandler_MainMenu.HandleEvent".
bool CallHandleEvent(void* handler, const char* function, int command);

/// Text for a TLK string id ("$134501" style labels), or empty when unresolved.
std::string StringRef(int id);

/// Flash text after Scaleform's own translation: a label still reading "$<id>" is resolved
/// through StringRef. Anything else passes through.
std::string ResolveLabel(const std::string& text);

} // namespace GameUI
