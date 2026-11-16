# Pause menu (Esc) and save / load

Recipes: `src/le1/navigator/recipes/ingame_menu.cpp` (`kPauseMenuRecipe`, `kSaveLoadRecipe`).

## Pause menu — browser wheel

- Esc (`PC_Menu`, BIOInput.ini) → `MassEffectGuiManager.ShowBrowserWheel` → panel tag `MenuBrowser`,
  handler `SFXGame.BioSFHandler_BrowserWheel`, movie `GUI_SF_InGameGui.PC_MainWheel` (BIOUI.ini).
- Movie script: `reference/extracted/as/GUI_SF_InGameGui.PC_MainWheel/scripts/frame_1/DoAction.as`.
- `initBrowser(nInitialArrow, label0, state0, …, label7, state7)` fills segments `BUTTON00..07` from
  the handler's `lstPages` (Map, Save, Squad, Load, Journal, Codex, Equipment, Options).
  `BUTTON08` = Exit (`exitPress` → message box TLK 176289), `BUTTON09` = Main Menu
  (`mainmenuPress` → TLK 176290). PC-only buttons: `ExitBtn` = Resume (`closePress`),
  `PC_Photo` = Photo Mode.
- `BUTTONnn`, `CLOSE`, `PHOTO` are element ids of one `com.PCActionButtonManager`
  (`buttonManager`); its keyboard cursor is `buttonManager.nElementHighlighted`.
- Arrows move spatially through the `Directions` table; Enter → `buttonManager.handleKeyDown(13)`
  → the tabbed element's press function. A disabled element ignores Enter silently.
- `lstButtonStates[n]`: 0 normal, 1 alert (new content), 2 disabled (Save, when
  `IsAbleToSave` fails — the reason goes to the tip line `tip.tipMC.tipText.text`).
- `m_nSelectedSegment`: the segment the arrow points at (last page opened).
- After a press the movie sets `finished` and plays the flyout; `flyoutFinished` sends the command.

Recipe: one list in RING order (Map, Save, Load, Exit, Options, Main Menu, Equipment, Codex,
Journal, Squad; then Resume, Photo Mode) plus the tip line as a second Tab stop. The wheel's
selection is its arrow, `m_nSelectedSegment`, which the handler's `Update` re-aims every frame
from its stick vector `vInput` (`setArrowPosition`, BrowserSegmentChange sound on change).
Focus sets `vInput` toward the segment's angle (`GameUI::BrowserWheelAim`); Enter is the
game's own Enter, which opens the segment under the arrow. The movie's arrow keys walk the ring
spatially (Left/Right jump sides), so they are never replayed. Calling Flash with arguments
(`InvokeMethodArgs("buttonManager.tabSelectElement", id)`) did nothing in game.

## Save / load

- Handlers `BioSFHandler_SaveGame` (tag `Save`) and `BioSFHandler_LoadGame` (tag `Load`, also from
  the main menu and game over), movie `GUI_SF_SaveLoad.PCLoadSave`. Handlers are mostly native.
- Movie script: `reference/extracted/as/GUI_SF_SaveLoad.PCLoadSave/scripts/frame_1/DoAction.as`.
- `SetLoadSave(bSave, bCanSave, bFromMainMenu, mode, bSkipToAllCharacters)` sets `bInitted`,
  `bLoadGame`, `bIsAbleToSave`. `bSelectProfile` = the career list (load: "Switch Careers").
- The list is a `com.PCItemSlider` (`itemSlider`): `totalBlocks`, `activeIndex`; blocks are
  attached clips `contenthold0.content<i>`. `AddEntry` stores `LoadBox.textBox.text` (name),
  `sAreaName`, `Time`, `LastDate`, `LastTime`, `bCanDelete`, `bDefaultNewSaveRecord` (save
  list row 0 = new save). `AddCharacterEntry` stores `charName`, `charClass`, … for careers.
- Right pane (active slot only): `rightPane.InputLocation/Time/LastDate/LastTime`, titles
  `rightPane.TimeName/LastTimeName`; careers: `rightPaneChara.<date|origin|rep|class|level|time>Txt`
  with matching `…TitleTxt`. `sCharacterLevel` is stored but never displayed.
- Keys: Up/Down → `itemSlider.moveActive(±1)` → `setActive` → `SelectBlock` (SaveLoadMove sound,
  right pane). Esc → `exitOnPress`. PgUp/PgDn scroll. Enter is NOT in the listener on PC
  (ButtonA = 65).
- Buttons (mouse): `SaveLoadBtn` `saveLoadOnPress`, `DeleteBtn` `deleteOnPress`, `SwitchBtn`
  `switchOnPress` (load only), `ExitBtn` `exitOnPress`. Overwrite / delete / load confirmations are
  message boxes (TLK 147163, 153187, 152355).

Recipe: list stop (name + location; Space = right pane), buttons stop. Moves are replayed Up/Down
(GameList; the list is linear, so this is exactly the keyboard path). Enter is deferred until
`itemSlider.activeIndex` equals the spoken slot, then calls `saveLoadOnPress`.
