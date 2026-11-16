# Store

Recipe: `src/le1/navigator/recipes/shop.cpp` (`kShopRecipe`).

- Opened from a merchant's conversation (`BioSeqAct_OpenShop`) → panel tag `shop`, handler
  `SFXGame.BioSFHandler_Shop`, movie `GUI_SF_Shop.PCShop` (BIOUI.ini, ZOrder 162).
- Script: `reference/extracted/as/PCShop/scripts/frame_1/DoAction.as`; handler
  `reference/extracted/script/SFXGame/BioSFHandler_Shop.uc`.

## Movie state

| What | Path |
|---|---|
| trade tab | `g_currentStoreState`: 0 buy, 1 sell, 2 buyback; tab clips `storeMC.{buy,sell,buyback}` (`.textMC.textBox.text`, frame 21 = selected) |
| credits | `g_currentPlayerCredits` (also `storeMC.storeWindowMC.creditsMC.StoreInfoTopMC.creditsText.text`) |
| item list | `itemSlider` (`com.PCItemSlider`): `totalBlocks`, `activeIndex`, `blocks.N`; block index = handler GUI index (no reversal) |
| item row | `.ItemName.ItemText.text`, `.ItemType.TypeText.text`, `.price`, `.statText.statName0K.text` / `.statValue0K.text` (K 1..3; `.statText._visible`), `.extraValuesSet` → `.premiumCategory` (0 Common 168094, 1 Limited, 2 Rare), `.manufacturerName`, `.specialPropertyName`, `.specialPropertyDesc`; `.plotDescSet` → `.plotDesc`; `.JunkIcon` frame 1 = junk (sell tab only) |
| price text | "Cost N" (168089) / "Sell Value N" (168090); `detailScrollMC.costMC` frame 2 = red (can't afford, not on sell) |
| compare panel | open = `g_isComparePanelOpen`; `storeMC.teamMC.subTeamMC.compareItemMC1` = the selected item, `MC2..4` = squad members (`.SquadMemberName.text`, `.ItemName.text`, `.warning.text`, `.statName0K.text`, `.statValue0K.text`) |
| buttons | `storeMC.storeAccept` (pressAccept), `storeMC.details` (pressDetails; `.detailstxt.text.text` Compare 174895 / Details 174896), `storeMC.btnFilter` (sortOnPress; `.filtertxt.text.text`), `storeMC.storeAcceptJunk` (sellAllJunk, 184384), `exitBtn.onPress` (Back 103236); frame 31 = disabled |

## Input (PC key listener)

Up/Down = `itemSlider.moveActive` (SelectItemShop → HandleEvent 5), Left/Right = the trade tab
(wraps Buy → Sell → Buyback), Shift = accept, Enter/A = the button manager's tabbed element (the
accept button after any arrow), Space = Compare/Details, Esc = CloseShopGui. Junk: mouse on the
icon or R3 only.

## Flow

- Buy: `BuyItemShop` → HandleEvent 6: insufficient credits = a self-closing message box (168093)
  + GuiError; inventory full = modal message box.
- Sell: `SellItemShop` → HandleEvent 7: an item with upgrades asks Yes/No (168188) first.
- Sell all junk: ExternalInterface `SellAllJunk` → Yes/No (184392).
- Junk mark: handler `MarkItemAsJunk(bool)` on `m_currentGUIIndex`; the recipe then calls
  `RebuildAndUpdateShopInventory(index, false)` (`GameUI::ShopMarkJunk`).

## Recipe

Stop 1: items (Enter = pressAccept, deferred until the game's cursor is on the row; Shift+Enter =
junk on the sell tab; Space = special properties; Left/Right = the movie's tab switch). Stop 2:
compare panel while open. Stop 3: Buy / Sell / Buyback. Stop 4: buttons and credits. A credits
change within a tab (a purchase or sale) is spoken.
