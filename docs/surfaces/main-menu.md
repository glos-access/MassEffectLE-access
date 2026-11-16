# Main menu (LE1)

Sources (regenerate with `reference/tools/LexDump` + `reference/tools/decompile_swf.sh`):
- Script: `reference/extracted/script/SFXGame/BioSFHandler_MainMenu.uc`, `BioSFHandler_PCMainMenu.uc`
- Flash:  `reference/extracted/as/gui_sf_mainmenu.MainMenu/scripts/frame_1/DoAction.as`
- Bridge: `.../scripts/__Packages/com/UnrealMessages.as` (fscommand ids, shared by every movie)

## Objects

- Handler: `Transient.BioSFHandler_PCMainMenu_N` (class `BioSFHandler_PCMainMenu` ← `BioSFHandler_MainMenu`).
  Live while the panel is up; `oPanel` is its `BioSFPanel` (Flash movie `gui_sf_mainmenu.MainMenu`).
- Handler state worth reading: `nSelectedEntry` (enum `MainMenuEntries`, the entry to *restore* on
  return, not the live cursor), `oPanel.IsVisible`, `oPanel.bInputDisabled`.

## Flash → script: `HandleEvent(nCommand)`

A Flash click is `fscommand(HandlerEvent + MainMenuHandler(8) + chr(n))`, delivered to
`BioSFHandler_MainMenu.HandleEvent(n, [])`. Calling that ourselves = clicking the item (spec A5).

| n | constant | effect |
|---|---|---|
| 1 | StartNewGame | max-careers check, then NewCharacter panel |
| 2 | ShowHonors | Achievement panel |
| 3 | ShowCredits | Credits panel |
| 4 | InitializeMainMenu | Flash asks script to call `SetupMainMenu` |
| 5 | ResumeGame | load most recent save |
| 6 | ShowLoadGui | Load panel (`SAVELOAD_GUI_MAINMENU`) |
| 8 | ShowLiveContent | AdditionalContent panel |
| 9 | ShowOptions | Options / PCOptions panel (`PCOPTION_GUI_MAINMENU`) |
| 10 | ShowManual | in-game manual |
| 11 | ReturnToLauncher | opens the exit confirmation; `ExitConfirm(bAPressed)` → `ReturnToLauncher` |

## Script → Flash

`SetupMainMenu` → `InitializeMainMenu(bHasSaveGames, bShowExtras, nEntry, nGUILayout)`, then
`updateGUILayout`. Flash builds the list itself (`setMainOptions` / `setExtrasOptions`).

## Items (labels are TLK ids hard-coded in the .as; `"$" + id` is resolved by Scaleform)

Main, no saves (3): Start New Career `134501` (cmd 1) · Extras `156621` (submenu) · Exit to Launcher `184145` (cmd 11)
Main, with saves (5): Resume `134506` (5) · Start New Career `134501` (1) · Load Career `156620` (6) ·
Extras `156621` (submenu) · Exit to Launcher `184145` (11)
Extras (3): Achievements `134502` (2) · Options `126265` (9) · Credits `134503` (3).
B/Escape in Extras returns to the main list (`ExecuteBButton`).

Exit confirmation: `180819` "Are you sure you want to exit?" · Yes `153362` · No `153363`
(`BioSFHandler_MessageBox`, input delegate → `ExitConfirm`).

## Flash state (for verification / write-back, read via `oPanel.GetVariable*`)

- `nSelectedEntry` (int, live cursor in the visible list), `bInExtras` (bool),
  `nMainMenuOptions` / `nExtrasOptions` (int, list sizes), `m_bHasSaves` (bool).
- Items: `menuOptionsMC.TextNN` / `extraMC.TextNN` (`NN` = 01..06), label at `.textBoxMC.textBox`,
  action in `.sAction` (undefined = the Extras submenu).
- Selection is moved by `moveSelector(dir, mc, listSize, usingMouse, numToMove)`; the `DPadUP` /
  `DPadDOWN` / `ExecuteAButton(mc)` / `ExecuteBButton()` entry points are what the game's own keys
  drive — candidates for focus write-back (spec P11).

## Implementation (src/le1/navigator/recipes/shell.cpp) — verified in game 2026-11-12

- Probe: the panel whose handler is `BioSFHandler_PCMainMenu` AND is the manager's `m_FocusPanel`
  (`MassEffectGuiManager_0`, captured from ProcessEvent). Covering screens (Options, the exit
  message box, NewCharacter) take focus, so the probe fails and the navigator detaches.
- Labels: `<list>.TextNN.textBoxMC.textBox.text` reads back already TRANSLATED by Scaleform — no TLK
  lookup needed here (`GameUI::StringRef` is still a stub).
- Write-back: `DPadUP` / `DPadDOWN` via `InvokeMethod`, one step at a time (native scroll sound).
  Activate: write-back, then `doClick` — the movie's own path, Extras submenu included.
- List switch (Extras in/out) re-lands on the movie's `nSelectedEntry` via `NextSuggestedMove`.
- The game window is pumped on the game thread (`LaunchUnrealUWindowsClient`, same thread as
  `GameViewportClient.Tick`), so the arbiter's window procedure and the tick share a thread.
