# Inventory (Equipment)

Recipe: `src/le1/navigator/recipes/inventory.cpp` (`kInventoryRecipe`).

- Opened from the pause wheel's Equipment page → panel tag `Inventory`, handler
  `SFXGame.BioSFHandler_PCInventory` (id 1), movie `GUI_SF_Inventory.PCInventory` (BIOUI.ini).
  The Upgrades mode runs on the same panel through `BioSFHandler_XMods` (id 14).
- Script: `reference/extracted/as/PCInventory/scripts/frame_1/DoAction.as` (many functions are
  defined twice; the later, PC definition wins); handlers
  `reference/extracted/script/SFXGame/BioSFHandler_{Inventory,PCInventory,XMods}.uc`.

## Movie state

| What | Path |
|---|---|
| mode | `guiMode`: 0 equipment, 1 upgrades (`ShowMods` / `CloseMods`) |
| title / member | `guiTitleText.text` ("Equipment" / "Upgrades"), `nameBox.text` |
| slot tabs | `ArrowSwitch.sideList.SlotN` (1-based): `.szFilterText`, `.FilterID` (equipment; count `nNumberOfActiveSlots`) or `.szModTypeText`, `.ModTypeID` (upgrades; count `numXMods`); current `nCurrentSlotIndex` |
| item list | `itemSlider` (`com.PCItemSlider`): `totalBlocks`, `activeIndex`, `blocks.N`; block order is the reverse of the handler's (`getGameSideItemIndex`) |
| item row | `.ItemName.ItemText.text`, `.ItemName.DescriptionText.text` (type), `.oManufacturer`, `.itemStatName1..3`, `.itemStatAbsolute1..3`, `.isEquippable` (0 = greyed), `.ItemSalvageValue`, `.itemDesc`, `.manufacturerDesc`, `.itemXModInfoArray.N` + `.itemXModIsEmptyArray.N` (0 = installed), `.JunkIcon` frame 1 = junk; upgrades rows: `.ItemType.ItemTXT.text`, last row "[empty]" = uninstall |
| equipped item | `equippedItemObject`: `ItemName`, `SlotName`, `ManufacturerName`, `StatBarLabel1..3`, `StatAbsolute1..3`, `Description`, `ManufacturerDesc`, `XModInfo0..3`, `XModIsEmpty0..3`; shown while `ArrowSwitch.CharacterInfo.scrollMC._visible` |
| upgrade slots | `XModIconIndex0..3` / `XModIsEmpty0..3` (list rows: `itemXModIconIndexArray.N` / `itemXModIsEmptyArray.N`): index 0 = manufacturer logo / inherent property; 1..3 = upgrade slots, icon 0 = no slot, isEmpty 0 = installed, else an empty-slot icon (90 ammo, 91 emitter, 92 feature, 100 other). Shown as icons on the equipped and highlighted item cards (`SetXModIcons`); the details pane lists the installed upgrades' effect text (`XModInfoN`, no names). The recipe speaks "Upgrades N of M". Upgrades mode: the installed upgrade is a list row whose junk icon is hidden (`bIsEquipped`) |
| stats display | first number one decimal, others whole; a list row's bar is coloured greater / lesser against the equipped absolute (`SetItemCompareColor`) |
| squad tabs | `switchTeam` (visible with >1 member), `switchTeam.subSelectorN.switchChar.switchChar.text`, `CurrentSelectedChar` |
| buttons | `ArrowSwitch.{equipBtn, salvageBtn, modsBtn, uninstallBtn, confirmBtn}`, `ExitBtn`; frame 31 (`nDisabledFrame`) = disabled; sort `ArrowSwitch.Filter.textMC.textBox.text` ("Sort: Level ▼") |
| resources | `ArrowSwitch.resourceMC.subResourceMC.{creditsText, medigelsText, medigelsMaxText, grenadesText, grenadesMaxText, salvageText}`; icons, no words, under "$135200" Resources. Credits name = 162627 (RU "Кредиты"; EN 'Credits ("Creds")'). Not 169889 / 134503 / 174535: those are the authors screen in RU ("Авторы") |
| upgrades slot | `ShowMods()` from the PC button has no index, so `SelectIcon(undefined, undefined)` leaves `nCurrentSlotIndex` undefined (NaN after an arrow key, so `MoveSelectedSlot` breaks); `sideList.filterName.text` still names the shown slot. The recipe resolves the slot from it and moves with `SlotN.onPress`. Worse, SelectIcon sends SetXModsSlot "undefined" (handler slot 0: every upgrade of every type listed) and EquipXMod sends slot "undefined", so nothing installs. The recipe opens Upgrades with `Mod1OnPress` (= `ShowMods(1)`, the equipped card's first upgrade icon) instead |

## Input (PC key listener)

Up/Down = `itemSlider.moveActive`, Left/Right = `MoveSelectedSlot` (SelectIcon: `InvSlotChange` /
`InvXModSlotChange` sound, fscommand InvSetSlot 16 / SetXModsSlot), Enter = `equipOnPress`, PgUp/PgDn
scroll, Esc = close details / `CloseMods` / CloseIGG. Everything else (salvage Y, junk R3, sort L3,
member triggers) is gamepad or mouse only; the recipe calls the click functions instead
(`salvageOnPress`, `sortOnPress`, `selectCharNOnPress`, `upgradesOnPress`, `uninstallOnPress`,
`confirmOnPress`, `exitOnPress`, `SlotN.onPress`).

## Flow

- Equip: `EquipItem` → EquipItemConfirmation (14) → Yes/No "transfer upgrades?" message box when the
  old item has upgrades → `equipItemConfirmation` → animation → EquipItem (6) → list repopulated.
- Salvage: `SalvageItem` → SalvageItem (7) → Yes / No / Convert all Junk message box.
- Upgrades: Enter on a row = `EquipXMod` (SwapInXMod, then `CloseMods`); on "[empty]" = uninstall.

## Recipe

Stop 1: the list (Up/Down replayed through `GameList`, Left/Right = the movie's slot change, Enter =
the movie's Enter, Backspace = salvage once the game's cursor is on the row, Space = details).
Stop 2: the equipped item (equipment mode), with its upgrade slots to the right on the same row
(the card's slot icons `BUTTON_MOD1..3`; Enter = `Mod1OnPress`, then the slot's tab for slots 2-3,
since `ShowMods(n)` skips SetXModsSlot when n equals the equipment tab index still in
`nCurrentSlotIndex`). Stop 3: slot tabs. Stop 4: squad tabs. Stop 5: buttons and
resources. After an equip the new equipped item is spoken.

Junk: the movie marks junk only by mouse (JunkIcon hit test) or R3 (key code 79 = keyboard 'O',
which the GUI bindings send to the Codex — not injectable). Shift+Enter on a row calls the handler
instead (`GameUI::InventoryMarkJunk`: `BioSFHandler_Inventory.MarkItemAsJunk` /
`BioSFHandler_XMods.MarkModAsJunk` with the handler-side index, then `PopulateForCharacter(false)` /
`PopulateItemList(false)` so the icon is redrawn with the cursor kept).
