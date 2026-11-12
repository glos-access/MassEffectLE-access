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

Controls page (5): a `PCItemSlider` of DataBlocks (`StartControlList` / `AddControl` / `AddControlHeader`,
AS:1173-1320) — not mapped yet.

## Input

All keys go through `keyListener.onKeyDown` (AS ~2300) reading `Key.getCode()`: the selected widget's
`ProcessInput(code)` first (dropdown: Left/Right shift value, Enter opens, Up/Down move inside an open list,
Enter/Esc close; checkbox: Left/Right/Enter toggle; slider: Left/Right step), then Up/Down `MoveSelector(±1)`,
Enter/Tab/T `ActivateSelectedOption` or the button at the cursor, Escape `BackBtn.onPress` (closes a dirty page
with apply), Shift = defaults. Sounds: `MainMenuChangeOption` on moves/changes, `StoreSellItem` on apply,
`InvDetailsClose` on back. No no-argument move entry point exists, so the recipe replays keys to the movie (below).

## Implementation (src/navigator/recipes/options.cpp)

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
