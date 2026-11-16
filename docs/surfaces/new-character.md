# New Career / character creation (LE1)

Sources (already decompiled; regenerate with `reference/tools/LexDump` + `reference/tools/decompile_swf.sh`):
- Script: `reference/extracted/script/SFXGame/BioSFHandler_NewCharacter.uc` (`NC.uc` below),
  `BioSFHandler_PCNewCharacter.uc`
- Flash: `reference/extracted/as/gui_sf_mainmenu.CharacterCreation/scripts/frame_1/DoAction.as` (`AS` below);
  sprite scripts under `scripts/DefineSprite_*`; fscommand ids in `scripts/__Packages/com/UnrealMessages.as:125-150`.

## Objects

- Handler: `BioSFHandler_PCNewCharacter` ← `BioSFHandler_NewCharacter` (`nHandlerID = 9`, NC.uc:1177).
  Panel = `oPanel`, movie `gui_sf_mainmenu.CharacterCreation`. Opened from main menu (cmd 1); exit (cmd 6)
  re-creates `MainMenu` (or `SelectCharacter`) and removes this panel (NC.uc:1033-1040).
- Handler state: `UIState` / `LastUIState` (enum `NewCharacterUIState`, NC.uc:6-23). Its values equal the
  movie's `guiMode` numbers and are kept in sync by fscommand 26 `UpdateGuiMode` (AS:2010, 2099 → NC.uc:1104).
  `m_bMaleSelected`, `m_sMaleName` / `m_sFemaleName`, `m_sCode` (face code), `bZoomedInOnFace`.
- PC subclass only adds right-mouse look-around and `HandleButtonRefresh` → Flash `RefreshButtonHelp(bool)`.

## Flash → script: `HandleEvent(nCommand, args)` (NC.uc:912-1109)

A Flash call is `fscommand(HandlerEvent + chr(9) + chr(n), "a,b,c")`; args arrive split on commas.

| n | constant (AS name) | args | effect |
|---|---|---|---|
| 1 | NextGeneratedHead | – | next pregenerated head code, `UpdateCode` |
| 2 | SliderValueChanged | cat,slider,value | morph change + `UpdateCode` (cat = `nSelectedFaceTitle-1`) |
| 3 | CompleteCharacterIconic | gender,talentID | iconic/quick start → `StartNewGame` (opens Options panel, difficulty etc.) |
| 4 | InitializeCharacterCreation | – | sent on first frame (AS:2435); pushes names, class list, previous-chars flag, iconic defaults |
| 5 | CompleteCharacterCreation | class,sex,origin,notoriety,talentID | custom start → `StartNewGame` |
| 6 | ExitCharacterCreation | – | back to MainMenu |
| 7 | ShowNameKeyboard | – | console keyboard only; on PC just plays voice `AllianceComputerPleaseLogin` |
| 8 | ConfirmCharCreate | – | opens the confirmation message box (below) |
| 9 | CCClassSelected | classLabel | sets class on all templates, refreshes 3D model |
| 10 | SelectPreviousChar | – | opens `ReplayCharacterSelect` panel, removes this one |
| 11 / 13 | Hide / Show3DModel | – | pawn visibility |
| 12 | StartCustomCreation | – | builds face categories/sliders (`PopulateCustomFaceList`), applies first pregenerated head |
| 14 / 15 | ZoomInOnFace / ZoomOutFromFace | – | camera |
| 16 | ResetCategory | row | row 0 → reset all, else reset category row-1 |
| 17 | Inform3DModelState | template 0-3 | swap pawn (iconic M/F, custom M/F) |
| 18 | PopulateBonusTalents | classLabel | sends talent list back synchronously (`createTalentList`/`populateTalentChoice`) |
| 19 | SetCustomName | name | store name for current gender |
| 20 | PreloadData | – | preload morph package |
| 21 | ShowCodeKeyboard | – | console only |
| 22 | SetCode | code | apply typed face code |
| 24 / 25 | CopyCode / PasteCode | – | clipboard |
| 26 | UpdateGuiMode | mode | `UpdateUIState` |

## Script → Flash

On cmd 4: `setCustomName(male,female)` (TLK 158528/158529), `createClassList(n)` + `populateClassChoice(i,
label, srName, srDesc, srPrimary, srSecondary)` (AS function only takes the first 4; primary/secondary ability
texts are dropped, AS:1098), `setHasPreviousCharacters(bool)`, `populateIconicDefaults(origin,notoriety,class)`.
Later: `createTalentList`/`populateTalentChoice(i,id,srName,srDesc)`, `clearSliderData`,
`populateFaceTitleChoice`, `AddCategorySlider`, `finishedPopulatingFaceTitles`, `SetSliderValue(cat+1,slider,v)`,
`setFaceCode(code)`, `HandleConfirmInput(bool)`, `nameEntryCancelled`, `RefreshButtonHelp(bool)`.

## Which page is showing

- `_root.guiMode` (int) is authoritative. Root timeline frame = `guiMode + 2` (AS:2006). Constants AS:2298-2312:
  0 database · 1 iconic · 2 sex · 3 name · 4 database_corrupt · 5 origin · 6 notoriety · 7 class ·
  (8, 9 unused) · 10 talent · 11 face_custom · 12 face_title · 13 face_detail · 14 summary.
- Page title: `_root.infoTextTop.text` (set from `strArrInfoTop[guiMode]`, AS:2008, ids AS:2371; on PC with
  mouse/keyboard face pages use 176110, AS:2279-2292).
- Flow flags: `bIconicSelected`, `bQuickSelected`, `bInDetails`, `bLeavingCustomFace`, `bTextInputOverride`
  (true while a TextField owns the keyboard), `bUsingGamepad`, `ScreenLayout` (PC = `com.XPlatform.PC`).
- Selection per page: `_root.guiSelection[guiMode]` (array, AS:2390). Name page stores the name string in
  `guiSelection[3]`. (Array path syntax for `GetVariable*` — `guiSelection.7` vs `guiSelection[7]` — needs checking.)

## Flow (nextGuiMode AS:1870-2012, lastGuiMode AS:2023-2101)

Forward:
- database → iconic (auto: sprite 207 frame 561 calls `DatabaseConnect(); doneFadeOut()`; key listener is
  disabled during this intro, AS:2436).
- iconic: row 0/1 (default male/female Shepard) → name; row 2 (custom) → sex; row 3 (previous character,
  only if `m_bPreviousCharsExist`) → cmd 10, leaves this panel.
- sex: rows 0/1 custom male/female → name; rows 2/3 quick male/female (`bQuickSelected`) → name.
- name: iconic/quick → talent (if class has bonus talents) else summary. Custom → database_corrupt cutscene
  (keys disabled; sprite 325 frame 409 `doneFadeOut` auto-advances) → origin.
- origin → notoriety → class → talent (if any) → face_custom.
- face_custom: row 0 (default face) → summary; row 1 (custom face) → cmd 12 → face_title.
- face_title ⇄ face_detail (pick a category / go back); "Finish" row or Accept button → summary.
- summary → cmd 8 confirm box → on Yes: cmd 3 (iconic/quick) or cmd 5 (custom).

Back (Esc/B or `back` button): name → iconic (iconic path) or sex; origin → name (skips corrupt);
notoriety → origin; class → notoriety; talent → name (iconic/quick) or class; face_custom → talent or class;
face_title → face_custom; face_detail → face_title; summary → talent/name (iconic/quick) or face_custom;
iconic or database → `cancelCharacterCreation` → cmd 6 (main menu). No confirmation on leaving.

## Pages and items

Every list: rows `<mc>.TextNN` (`NN` = 01.., `pad(i+1,2)`), label `<mc>.TextNN.textBoxMC.textBox.text`
(already translated). Cursor `guiSelection[mode]`. Description of the highlighted row (the important text for
a blind player) is in **`_root.infoBoxMC.storyBoxMC.subStoryBoxMC.textBoxSlider.textBox.text`**, written by
`setBottomText` (AS:2119); raw `"$id"` copy in `_root.sCurrentBottomText`. It is updated on every move.

| mode | list MC | count | labels (TLK, AS) | descriptions (TLK) |
|---|---|---|---|---|
| 1 iconic | `iconMC` | 3, or 4 if `m_bPreviousCharsExist` | 144878, 150335, 134491, 168257 (AS:713-716) | 144879, 184007, 144880, 168258 |
| 2 sex | `sexMC` | 4 | custom M 165554, custom F 165555, quick M 165556, quick F 165557 | 165550-165553 |
| 5 origin | `originMC` | 3 | 45477, 45478, 45508 (Text04 hidden) | 34931, 34971, 34940 |
| 6 notoriety | `notorietyMC` | 3 | 45482, 45483, 45484 | 34934, 34936, 34938 |
| 7 class | `classMC` | `classList.length` (≤ 6) | `classList[i].displayName` (from script) | `classList[i].displayDescription` |
| 10 talent | `talentMC` | `talentList.length` (≤ 15) | `talentList[i].displayName` | **not shown**: info box hidden (AS:885); raw id only in `talentList[i].displayDescription` (needs TLK lookup) |
| 11 face_custom | `customFaceMC` | 2 | default face 163088, custom face 163089 | 163081, 163082 |
| 12 face_title | `faceTitleMC` | `categoryList.length` (≤ 15) | `categoryList[i].srName` | `categoryList[i].srDescription` |

Class extras: `classList[i].classLabel` (e.g. "Soldier", string) is what cmds 5/9/18 receive.

### Face title (12) rows (`clearSliderData` AS:1165, `populateFaceTitleChoice` AS:1181)
Row 0 "next generated head" 157733 (desc 157734) · rows 1..n script categories (all share desc 168957) ·
row len-2 "Finish" 164573 (desc 164574) · row len-1 face-code row 184351 (no desc). Below the list:
code TextField `faceTitleMC.codeBlock.CodeValue` (`.text` = current code, set by `setFaceCode`), and on PC
mouse mode `faceTitleMC.CopyPasteButtons.codeCopy` / `.codePaste` (labels `…textMC.textBox`, 184404/184405).
Activate (`ExecuteAButton`, AS:1602): row 0 → cmd 1 + sound `FacialCustomizationRandom` (stays on page);
Finish → summary; code row (PC keyboard/mouse) → focuses code field, `BeginTextInput`; code row with gamepad
on PC → nothing; category → face_detail. List may not be filled yet: `bIsCategoryListPopulated`.

### Face detail (13) — sliders
- Category title: `faceDetailMC.detailsTitleMC.textBox.text`. Category index `nSelectedFaceTitle`
  (into `categoryList`; script category = value-1).
- Rows `faceDetailMC.Property1`..`Property10` (no zero-pad!), label `.TextHilight.Text.text`; count
  `categoryList[nSelectedFaceTitle].lstCategories.length`. Cursor `guiSelection[13]`.
- Value: `categoryList[c].lstCategories[i].nCurValue`, range `nMinValue..nMaxValue`, `bNotched`;
  `srDescription` exists but is never displayed. Visual: `PropertyN.propertyDetails` frame = percent+1.
- Left/right (AS:2786-2829): step 1 if notched, else `floor(nSliderRepeats/2)+1` (accelerates while held,
  reset on key up); plays `FacialCustomizationAdjust`, sends cmd 2; at min/max → `guierror`.
- Mouse arrows `faceDetailMC.PropertyN.arrowL.onPress` / `.arrowR.onPress` (no-arg, AS:1426/1446) step the
  *selected* slider by exactly 1 with the same sound + cmd 2, silent no-op at the edge, no `updateNavigation`.
- Enter does nothing here (no error sound). Esc → back to face_title. Finish only via Accept button (PC
  mouse) or by going back and choosing the Finish row.

### Name (3)
- TextField `_root.nameMC.NameBlock.PlayerName` (real Flash input field; `.text` = name). Default
  name per gender from TLK 158528/158529 (`getCustomName`, AS:436: female if iconic row 1 or sex row 1/3).
- PC keyboard/mouse: `InitName` (AS:1006) focuses it and `BeginTextInput` → fscommand `SetTextInputStream "Yes"`
  (game streams typed characters into Scaleform), `bTextInputOverride = true`. While true, the key listener
  forwards everything to `NameBlock.onKeyDown`: Enter (13) → `EndTextInput` + forward; Esc (27) →
  `EndTextInput` + back. Arrow keys go to the field. Gamepad: no override; console keyboard (cmd 7) only on console.
- Leaving sends cmd 19 with `PlayerName.text` (AS:1826). Handler `nMaxNameLength = 11` applies only to the
  console keyboard; the Flash field's `maxChars` is not in the AS (check in game). No visible list.

### Summary (14)
`summaryMC.Text01..Text05.textBoxMC.textBoxTitle` / `.textBox`: Name (103244: name + " " + 125303 "Shepard"),
Origin 144501, Notoriety 144502, Class 103245, Bonus talent 143779 (Text05 hidden if no talents; AS:1506).
Bottom text 156265 (but `infoBoxMC._visible=false` in PC mouse mode, AS:992 — still readable).

### Database (0) / Corrupt (4)
Cutscenes with voice lines (`AllianceComputer*` from sprites 207/325); no items. Keys disabled.

## Confirmation message box (summary → Accept)

cmd 8 → `ConfirmComplete` (NC.uc:144): `BioSFHandler_MessageBox`, text `srNewCharQuestion` 168237,
A = 168235, B = 168236. Delegate `ConfirmButtonPressed(bAPressed)` → Flash `HandleConfirmInput(bAPressed)`:
yes → `doneFadeOut` → start game; no → re-enables the key listener (AS:1688). It is a separate panel and will
take focus (see main-menu exit box).

## Input → movie entry points

Keys arrive through `keyListener.onKeyDown` (AS:2555), registered with `com.Nav.enable/disable`, switching on
`Key.getCode()`: 38/`DPadUp`, 40/`DPadDown`, 37/39 Left/Right (face_detail only), 13/`ButtonA` →
`ExecuteAButton()` (not in face_detail), 27/`ButtonB` → `guiChangeStart(MODE_BACKWARD)`, `ButtonY` (89) →
reset category on face_title. `com.XInput` codes: A=65, B=66, X=88, Y=89 — the same as keyboard letters
A/B/X/Y (whether keyboard letters trigger them on PC: check in game).
Sounds: successful move `CharacterCreateMove`; blocked move / unhandled key `guierror` (AS:2865-2872);
forward/back `CharacterCreateForward` / `CharacterCreateBack` (AS:1848-1857); hover `MainMenuChangeOption`.
Edges: every list clamps (no wrap); up at row 0 / down at last row → `guierror`.

**There are no no-argument DPadUP/DPadDOWN functions in this movie** (unlike MainMenu). No-arg entry points
the mod can `InvokeMethod`:
- `ExecuteAButton` — accept/activate current row (same as Enter). Do NOT use `doClick`: with no `mc` it only
  sets `bCanRollOver` (AS:526).
- `back.onRelease` — Back with the button animation + `CharacterCreateBack` (AS:2443; on iconic it exits).
- `accept.onRelease` — Accept button: on face_title/face_detail it means **Finish** (to summary), AS:2486.
- `<mc>.TextNN.onRollOver` then `.onRelease` — mouse path: `doHighlight` → `MoveMouse` jumps the cursor to that
  row with hover + `CharacterCreateMove` sounds, updates description, class/3D model (AS:544-628, 654). Needs
  `bCanRollOver` true and uses `nSelectedEntry` (mouse index) as the origin; if the target equals
  `nSelectedEntry` it does nothing even when `guiSelection` differs (sync `nSelectedEntry` first, or rely on keys).
- Slider: `faceDetailMC.PropertyN.arrowL.onPress` / `arrowR.onPress`; select a slider with
  `faceDetailMC.PropertyN.HitBox.onRollOver` (only acts when `bMouseLastUsed`).
- Code field: `faceTitleMC.CopyPasteButtons.codeCopy.onRelease` / `codePaste.onRelease`.
- Cutscene skip (inferred): `DatabaseConnect` / `DataCorrupt` (AS:1267-1276) play the fade-out.
Up/down with native sounds therefore means letting the real key reach the movie (or injecting a key event);
calling `keyListener.onKeyDown` with no args would read a stale `Key.getCode()`.

## Button bar / nav hints

- PC keyboard/mouse: `_root.back` (Back, visible on all list pages) and `_root.accept`, label
  `accept.Text.text`, shown only on name (174522), face_title / face_detail ("Finish" 164573) and summary
  (Accept 134492). Both hidden on database/corrupt.
- Gamepad: `NavInfo` via `com.XController` (B "$103236", A "$134492"); A label switches on face_title to
  Select 166256 / Accept 134492 / Set code 184296, Y = Reset 164581 (`updateNavigation`, AS:1527-1601).
  Arrow hints `controller.setArrowActive` mirror the list edges.
- Right-stick / `scrollDetailsAnalog` scrolls long descriptions; the full text is in the field regardless.

## Open questions (check in game)
1. `GetVariable*` path syntax for array elements and object fields (`guiSelection[7]`, `classList[2].displayName`).
2. Do keyboard letters A/B/X/Y hit the `ButtonA/B/X/Y` cases (e.g. `Y` resetting a face category)? Is there a
   keyboard binding for face-category reset at all on PC?
3. Name field `maxChars` and which characters the text stream accepts.
4. Whether the summary confirmation box is the standard `BioSFHandler_MessageBox` focus panel (expected yes).
5. Database intro: can Enter skip it, or is `DatabaseConnect` the only skip (key listener is disabled)?

## Implementation (src/le1/navigator/recipes/new_character.cpp)

Same `GameList` scheme as options.md: graph-owned keys, each move/adjust/Enter replayed to the movie as the
key itself, so `moveSelector` + `setBottomText` + class pick + 3D model all run vanilla. Rows read
`<mc>.TextNN`; the current row carries the story-box description. Name page: one edit node whose value is the
field (live); Enter/Escape/typed characters are unclaimed and reach the field, arrows reach it via the edge
hook. Face sliders: Left/Right injected one tap at a time (vanilla's hold-to-accelerate is lost: each tap is a
press + release). Summary: read-only lines, Enter unclaimed (vanilla accept → confirmation box).
