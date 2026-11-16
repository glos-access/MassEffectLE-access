# Options (LE1)

Sources:
- Script: `reference/extracted/script/SFXGame/BioSFHandler_PCOptions.uc` (← `BioSFHandler_Options.uc`)
- Flash: `reference/extracted/as/GUI_SF_Options.PCOptions/scripts/frame_1/DoAction.as` (`AS`), widgets in
  `__Packages/com/PCDropdown.as`, `PCCheckBox.as`, `PCScrollBar.as`, `PCItemSlider.as`
- Instance tree: `reference/extracted/swfxml/GUI_SF_Options.PCOptions.xml` (FFDec `-swf2xml`)

## Objects

- Handler `BioSFHandler_PCOptions`, panel tag "Options". Opened in three modes (`Initialize(mode)`):
  0 browser wheel (in game), 1 main menu, 2 character creation (lands on the Gameplay page, Accept instead of
  Apply/Back, Escape disabled).

## Pages

`nCurrentPanelID`: 0 main · 1 graphics · 2 calibration · 3 sound · 4 input · 5 controls (key bindings) ·
6 gameplay · 7 = "quit to main menu" action. Cursor per page: `nSelectedEntry[panel]`. Page title
`title.titleInfo.infoTextTop.text` (empty on the main page).

| page | rows | widgets (MasterItemsList order) |
|---|---|---|
| 0 main | `mainList.textMC0..6`, label `.textBox.Text.text` (textMC6 hidden from main menu/in game) | — (Enter → `ActivateSubMenu(i+1)`) |
| 1 graphics | `graphicOptions.Option01..10` | DDResolution, DDWinMode, DDMultiMonitor, CheckShadowDetail, CheckShaderBlur, CheckWaitVSync, DDUncappedFramerate, CheckShaderFilm, CheckAntiAliasing, CheckAmbientOcclusion |
| 2 calibration | `calibrationOptions.Option01..04` | SliderBrightness, CheckHDREnable, SliderHDRContrast, SliderHDRBrightness |
| 3 sound | `soundOptions.Option01..03` | SliderVolumeVoice, SliderVolumeFX, SliderVolumeMusic |
| 4 input | `inputOptions.Option01..06` | CheckInvertYAxis, SliderMouseSense, MakoSteering, DDThumbSense, DDStickConfig, DDShootConfig |
| 6 gameplay | `gameplayOptions.Option01..08` (09 = gamepad-only Confirm) | DDCombatDiff, DDAutoLevelUp, DDLevelScaling, DDSquadPowerUse, CheckCaptions, CheckAutoSave, CheckTutTutorials, ResetTutorials row |

Row label `<row>.textBox.Text.text`. Values:
- dropdown `<row>.dropDown.optionSelectedText.textBox.text`; open state `<DD>.bActive`, highlighted
  `<DD>.num_HighlightedOption`, options `<DD>.a_mc_Options[i].optionText.textBox.text` (raw `a_OptionsList[i]`).
- checkbox `<row>.optionMC.optionText.text` (Yes/No or On/Off text).
- slider `<row>.Slider.TextHilight.value.text` (the shown number).

Description of the highlighted row: `infoBoxMC.storyBoxMC.subStoryBoxMC.textBoxSlider.textBox.text`
(`SetStoryBox`, every `DoHighlight`).

Buttons after the list, at cursor indices `len`, `len+1`, `len+2`: `defaultBTN` (174645), `applyBTN` (177145)
or `acceptBTN` (174599) — labels at `<btn>.textMC.textBox.text` — and `BackBtn` (static art, no text field).

Controls page (5, key bindings): a `PCItemSlider` of DataBlocks (`StartControlList` / `AddControl` /
`AddControlHeader`, AS:1173-1320), `MasterItemsList[5]` = `itemSlider.getBlocksArray()`, cursor
`nSelectedEntry[5]` = block index (headers included; Up/Down → `KeyboardHighlightControl`).
- Block: name `<block>.ItemName.ItemText.text`, header flag `<block>.bIsHeader`, keys
  `<block>.primaryCustom.input.text` / `<block>.secondaryCustom.input.text` (localized key names).
- The blocks have no `IsEnabled`, so the key listener never forwards Left/Right/Enter to their
  `ProcessInput`: in vanilla a binding changes only by clicking a key button —
  `<slot>.onPress` → `DoClickBinding(index, slot)`: blanks the slot, shows `mc_ClickWall`, disables the
  key listener, `fscommand SetBinding "i,slot"` → `CaptureNewBinding` (hooks
  `PlayerInput.OnReceivedNativeInputKey`).
- Capture (native 0x140a8b820): skips the first event, then acts on the next key RELEASE. Escape → cancel;
  the key already in that slot → cancel; a fixed key → story box `CannotBindConstantKey`, keeps waiting;
  a key bound to another action → `ConfirmKeybindOverwrite` message box (0x140a80220 finishes it); otherwise
  binds, story box `KeyHasBeenBound`. Two other special keys clear the slot (`KeyHasBeenUnbound`). Every end
  calls `UpdateKeyToSF` and `ReleaseControlsClickWall` and unhooks the input delegate.

## Input

All keys go through `keyListener.onKeyDown` (AS ~2300) reading `Key.getCode()`: the selected widget's
`ProcessInput(code)` first (dropdown: Left/Right shift value, Enter opens, Up/Down move inside an open list,
Enter/Esc close; checkbox: Left/Right/Enter toggle; slider: Left/Right step), then Up/Down `MoveSelector(±1)`,
Enter/Tab/T `ActivateSelectedOption` or the button at the cursor, Escape `BackBtn.onPress` (closes a dirty page
with apply), Shift = defaults. Sounds: `MainMenuChangeOption` on moves/changes, `StoreSellItem` on apply,
`InvDetailsClose` on back. No no-argument move entry point exists, so the recipe replays keys to the movie (below).

## Implementation (src/le1/navigator/recipes/options.cpp)

The graph owns the keys (same claims as every screen); the movie still does the work. Each graph move is
replayed to the game as the same number of Up/Down presses, Left/Right on a widget row and Enter on any row
as that key — `GameList` in `recipes/flash_util.h`, through `InputArbiter::InjectKey`, which calls the game's
original window procedure below our claims. Edges hand the arrow to the game (`GameList::OnEdge`). The build
follows `nSelectedEntry[panel]` when the game moves on its own (page change, opened dropdown), except while our
presses are landing (1 s expectation; injected presses are held one frame each). An open dropdown replaces the page: its options are the whole list.
Values are live parts, spoken when the game changes them. Array element path syntax (`a.N` vs `a[N]`) is
detected at runtime and logged ("Flash: array element paths use …").

Buttons (Default / Apply or Accept / Back) are `kDetached` rows: focusing them moves nothing in the game, and
Enter runs `<btn>.onPress` (the mouse click path, with its own sound). Verified in game 2026-11-12: from the
gameplay page's last row the movie's keyboard cursor bounces back (Option08/09 hidden), so injected Down never
reached them. Fast repeats occasionally drop an injected press; the follow logic re-sends the remainder once.

Controls page: one stop; each header block opens a group — a region (`SetRegion`) with the header as
context (role "heading"), announced on entry. The header is not a node but keeps its ordinal
(`GameList::SkipRow`), so presses step over it and a game cursor resting on it is still known. Arrows walk
the whole list in the game's order; Ctrl+Up/Down (navigator → `KeyGraph::MoveRegion`) jump to the previous /
next group's first row. The top edge is silent (handing Up to the game would move its cursor onto the first
heading). After the game's groups comes "LE1Access keys" (`kOffList` rows, outside the game's order): the mod's rebindable world keys
(`src/le1/mod_keys.h`, `LE1Access.ini [Keys]`), captured by `InputArbiter::BeginCapture` — Escape cancels,
Backspace clears, a key another mod action had is taken from it — plus "Reset LE1Access keys". Then the
Default / Apply / Back buttons, a group of their own. An action row reads "name, key 1: W, key 2: Up" with the slot Enter acts on first; Left/Right pick
key 1 / key 2 (our own state: vanilla has no keyboard path to it). Enter calls that slot's `onPress`. While
`mc_ClickWall` shows, `Recipe::KeysToGame` turns on `InputArbiter::SetPassAll`, so every key, arrows and
Enter included, reaches the capture. The slot reads "press the new key, Escape cancels" until the game is done; then
the new key is spoken (live part) and the game's story-box verdict.
