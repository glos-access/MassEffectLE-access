# Select Career (replay a finished character)

Recipe: `kSelectCareerRecipe` in `src/le1/navigator/recipes/ingame_menu.cpp` (beside save/load, whose
career view shares the right pane). Opened from the character creator's "use an existing career"
choice (`SelectPreviousChar`, event 10 in new-character.md), which removes the creator panel.

## Movie and handler

- Movie `PC_ReplayCharacterSelect` (package `GUI_SF_ReplayCharacterSelect`; console
  `ReplayCharacterSelect`), script `reference/extracted/as/gui_sf_replaycharacterselect.PC_ReplayCharacterSelect/scripts/frame_1/DoAction.as`.
- Handler `BioSFHandler_ReplayCharacterSelect` (id 32, BIOUI ZOrder 198), native: `lstRecords`
  (`array<SaveGameRecord>`), `m_ActiveCharId`. UnrealScript only does `HandleButtonRefresh` /
  `OnPanelAdded`; the list comes from native code answering `InitializeReplayCharacterSelect`
  (sent on the movie's first frame) with `StartSlotList(n)` + `AddCharacterEntry(...)` per career.
- Titles: `mainTitleTxt` $166172 "Select Career", `subTitleTxt` $168994 "Careers available for
  replay". Buttons `LoadBtn` $171462 "Start game" (`loadPress`), `ExitBtn` $166183 "Back" (`exit`),
  hidden with a gamepad.
- List: `itemSlider` (`com.PCItemSlider`, blocks `contenthold0.content<i>`): `totalBlocks`,
  `activeIndex`; each block holds `charName`, `charLevel`, `charClass`, `charOrigin`,
  `charReputation`, `charCreationDate`, `timePlayed`, and `LoadBox.textBox.text` = "name\nLevel: n".
  `selectProfile(i)` fills `rightPaneChara.{date,origin,rep,class,level,time}Txt` (titles in the
  matching `*TitleTxt`) and plays `SaveLoadMove`.
- Keys (`keyListener.onKeyDown`): Up/Down `moveActive(∓1)`, PageUp/PageDown scroll bar only,
  Enter `loadPress` (= `IRC_SelectCharacter` on the ACTIVE career, `LoadGame` sound), Esc `exit`
  (`IRC_QuitToMainMenu`, `LoadGameQuitToMain` sound).

## Recipe

The careers as one list ("name, Level: n") under the subtitle; Space reads the right pane (date,
origin, reputation, class, level, time played). Focus replays Up/Down through `GameList`. Enter on a
career (or Start game) is deferred until the game's cursor is on it, as save/load does, then calls
`loadPress`. Back calls `exit`. No careers: "No careers" (the movie shows an empty list).

**verify** live: the list fills within the first second; the right pane strings resolve (origin /
reputation are `$` strrefs set from script).
