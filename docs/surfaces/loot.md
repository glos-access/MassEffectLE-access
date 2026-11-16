# Loot

Recipe: `src/le1/navigator/recipes/ingame_menu.cpp` (`kLootRecipe`).

- Opened by using a container or body (`BioSeqAct_PopupLootGui`, or from the inventory) → panel
  tag `Loot`, handler `SFXGame.BioSFHandler_Loot` (id 4), movie `GUI_SF_Loot.PC_Loot` (BIOUI.ini).
- Script: `reference/extracted/as/GUI_SF_Loot.PC_Loot/scripts/frame_1/DoAction.as`; handler
  `reference/extracted/script/SFXGame/BioSFHandler_Loot.uc`.

## Movie state

| What | Path |
|---|---|
| title | baked text, TLK 160951 "Recovered Items" |
| item list | `itemSlider` (`com.PCItemSlider`, same class as the journal): `totalBlocks`, `activeIndex`, `blocks.N` |
| item row | `blocks.N.ItemName.ItemText.text` (name), `.ItemType.text` (category, "- race" suffix), `.Manufacturer.text`; `blocks.N.nSalvageValue` |
| selected value | `LootBox.value.text` = "Value: N" (TLK 161207) for the active item |
| omni-gel total | `LootBox.qtySalvage.text` (racks up after a salvage); label TLK 139614 |
| buttons | `takeAllBtn` (`takeAllOnPress`; label TLK 139615, "Close" 161206 for an empty list), `salvageBtn` (`salvageOnPress`; baked label TLK 158740 "Reduce to omni-gel") |
| inventory full | `nItemsLeftToSalvage` (from `setItemsLeftToSalvage`): Take All is hidden until that many items are salvaged |

## Flow

- `InitializeLootGui` → handler `HandleEvent(2)`: `createList(n)` + `PopulateLootItem` per item,
  `setInitialSalvage`, then `DetermineLootConstraints` (message box: inventory full / near the cap).
  `createList(0)` closes at once (empty container).
- Key listener: Up/Down = `itemSlider.moveActive`, PgUp/PgDn scroll; no PC key for the buttons
  (gamepad A/X only).
- Take All → fscommand `CloseLootGui` → `HandleEvent(1)`: LootTakeAll sound, items and resources
  move to the squad inventory, the screen closes. Refused (guierror) while items are left to salvage.
- Salvage → fscommand `BreakIntoSalvageLoot(index)` → `HandleEvent(9)` → Yes/No message box
  (164137) → `LootSalvageItemProcessDoubleCheck`: item converted, `proceedWithSalvage` (LootSalvage
  sound), list rebuilt.

## Recipe

Stop 1: items (label, type, manufacturer, value), Up/Down replayed through `GameList`; Backspace on
an item = salvage it, deferred until the game's cursor is on it. Stop 2: Take All, Reduce to
omni-gel (names the selected item), omni-gel total. The Yes/No and inventory-full notices are the
message-box recipe.
