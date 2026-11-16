# Mod Settings Menu (LE1 Community Patch)

LE1 Community Patch 2.0 (`DLC/DLC_MOD_LE1CP`, mount 5) ships the ME3Tweaks-style **Mod Settings
Menu** framework (MSM) and replaces two vanilla handlers. Steps 1–4 of "Order of work" are
implemented and verified in game (2026-11-14); step 5 is design only.

Extraction: `reference/extracted/le1cp/` (`LEXDUMP_COOKED=<DLC>/CookedPCConsole` LexDump run:
`script/`, `swf_unique/`, `as/`, `tlk/`, `kismet/`).

## What LE1CP changes in the UI

Config deltas (`ConfigDelta-*.m3cd`, merged into `BIOUI.ini Engine.BioSFManager HandlerLibrary`):

| Tag | Vanilla | LE1CP |
|---|---|---|
| `MenuBrowser` (pause wheel) | `SFXGame.BioSFHandler_BrowserWheel` / `GUI_SF_InGameGui.PC_MainWheel` | `LE1CP_MainWheel` (subclass) / `GUI_MOD_LE1CPMainWheel.PC_MainWheel` |
| `Options` | `SFXGame.BioSFHandler_PCOptions` / `GUI_SF_Options.PCOptions` | `PersistentSettings.BioSFHandler_PCOptions_Persistent` (subclass) / `GUI_SF_Options_Persistent.PCOptions` |
| `MSM` (new) | — | `ModSettingsMenu.ModHandler_ModSettingsMenu` / `GUI_MOD_ModSettingsMenu.ModMenu`, ZOrder 356 |

**This breaks two of our recipes as soon as LE1CP is installed.** `GameUI::FindPanelByHandler`
compares the exact class name, so `kPauseMenuRecipe` (`"BioSFHandler_BrowserWheel"`) and
`kOptionsRecipe` (`"BioSFHandler_PCOptions"`) never find their panel. Fix: match the handler's
class *or any superclass* (walk `UStruct::SuperField`); both LE1CP handlers are thin subclasses.

### Pause wheel (`LE1CP_MainWheel`)

Movie diff vs vanilla: one new button, "Mod Settings" (`m_srModSettings = $200006`), shown only
when `IsCommunityPatchInstalled` (`ExternalInterface IsModProperlyInstalled` → always true).
- PC: mouse-only clip `PC_ModSettings` (`modSettingsPress`); gamepad: X (`ButtonX`). No keyboard key.
- `modSettingsPress()` plays `BrowserSelectMenu`, flies out, then `HandleEvent(9)` →
  `LaunchModSettingsMenu()`: removes the wheel, opens MSM with `LaunchMenu("PauseScreen")`; closing
  MSM calls `ReturnToPauseMenu`.
- Recipe work: add a "Mod Settings" row (label = the movie's text) when `_root.IsCommunityPatchInstalled`
  is true; Enter = `FlashInvoke(panel, "modSettingsPress")` (keeps the sound + flyout).

### Options (`BioSFHandler_PCOptions_Persistent`)

- Main list gains an 8th entry, "Mod controlled game settings" (`$3402311`), at **index 7**;
  Quit to Main Menu moves to 8 (`PanelIDMods = 7`, `QuitToMainMenu = 8`).
  `options.cpp` hard-codes `kMainCount = 7` → Quit would be dropped and the Default/Apply/Back
  offsets would shift. Read `MenuOptionStrings.length` instead.
- New page 7, container `modOptions`: `Option01` = Field of View slider `SliderMods01`
  (`$3402320`, 40..151 in steps of 1, applied live via `FOVSliderChanged`, stored in the gamer
  profile int stat 0, default 31); `Option02/03` hidden placeholders; `Option04` = ConfirmChanges
  (hidden). `MasterItemsList[7] = ModItems` (length 1) but `ModOptionStrings` has 4 rows —
  verify the row count and button indices live before adding the `kPanels` entry.
- Defaults button on page 7 → `SetDefaults(7)` → resets FOV.

## The MSM screen (`ModHandler_ModSettingsMenu`)

Scripts: `script/ModSettingsMenu/{ModMenuBase,ModHandler_ModSettingsMenu,ModSettingsSubmenu}.uc`.
Movie: `as/ModMenu/scripts/frame_1/DoAction.as`.

Model:
- A **stack of submenus** (`submenuStack`); root = `ModSettings_Submenus_LE1CP.ModSettingsSubmenu_Root`
  (config class; LE1CP adds one item "Community Patch Settings" → `ModSettingsSubmenu_LE1CP`).
- Each submenu has `sTitle/srTitle`, `sSubtitle/srSubtitle` and `menuItems` (`ModSettingItemData`):
  left / center / right text, action text, description title + text — each as **plain string
  (`s*`) or strref (`sr*`)**, plain string wins (`GetString`). Plus display/enable gating on
  conditionals, plot bools/ints and package exports, `ApplySettingBools/Ints` (plot writes),
  `SubMenuClassName` / `SubmenuClass` / `submenuInstance`, `inlineSubmenu`, `sortPriority`,
  `comment`, `displayVars` (`$strref` tokens), `Images`, `greenHighlight`.
- Items also come from the 2DA `Bio_2DA_LE1CP_X.ModSettingsMenu_Extend` (`MenuToExtend` = submenu
  class path) — how other mods add entries without touching LE1CP.
- A "toggle" is two items with opposite `DisplayBool`; applying one flips the plot bool and
  `RefreshMenu` swaps it for the other (row text "X — DISABLED" → "X — ENABLED").
- `RefreshMenu` → `PopulateFromSubmenu` (class items, then 2DA) → `RenderMenu`: `StartSlotList`,
  insertion sort by `sortPriority`, `AddOrUpdateMenuItem(i, left, center, right, state, showPlus)`
  (`state` 0 normal / 1 disabled / 2 green; `showPlus` = has submenu), `SetListSelectedIndex`.
- Closing emits remote event `re_settings` (Kismet listens to re-read settings).

Flash read paths (screen parity: all of this is on screen):
- Title `TitleTxt.text`, subtitle `SubtitleTxt.text`.
- Rows: `itemSlider` (`com.PCItemSlider`) blocks — `LeftText.LeftTxt.text`,
  `CenterText.centerText.text`, `RightText.RightText.text`, `.state`, `.Plus._visible`;
  cursor = `itemSlider.getActive()`. (Exact block array name in `PCItemSlider.as`.)
- Right pane: title `rightPane.InputLocation.text`, body `rightPane.text` (the Space description;
  read it whole — no need to drive the detail scrollbar). Picture = image only, nothing to read.
- Buttons: `ActionBtn.textMC.textBox.text` (Enable / Disable / Open / default `$177145`),
  `AuxBtn` "Next Image" (pictures only), `BackBtn`; visibility via `bActionButtonActive` etc.

Input (movie key listener + `PCActionButtonManager`):
- Up/Down (38/40): `itemSlider.moveActive(±1)` → `SelectBlock` plays `SaveLoadMove` →
  `ItemSelectedEx` (updates right pane + action button). Replay as keys (`GameList`).
- Enter: handled by `PCActionButtonManager` (action button steals tab) → `ActionButtonPressedEx`
  → push submenu, or `ApplyItem` + `RefreshMenu`. Replay Enter; fallback `FlashInvoke("actionOnPress")`.
- Esc (27) → `backOnPress` → pop submenu / close. PageUp/PageDown → scroll wheel emulation.
- Disabled rows (`state 1`): action button hidden, Enter does nothing — say "unavailable".

`LaunchMenu("prologue")` exists (adds an exit confirmation `BioSFHandler_MessageBox`, `$200013`)
but no LE1CP level package we dumped calls it; the message box recipe would cover it.

### Recipe sketch (`kModSettingsRecipe`, `recipes/ingame_menu.cpp` family)

- Probe `FindPanelByHandler("ModHandler_ModSettingsMenu")`, focused + visible; place above the
  pause menu in `kRecipes` (MSM ZOrder 356 sits over everything).
- Context = title (+ subtitle as the screen's description).
- One row per block: label = left text (or center text when left is empty), value = right text
  (ENABLED / DISABLED), role "submenu" when `Plus._visible`, "unavailable" when `state == 1`;
  action-button text as a hint after the value ("Enable"). Space = right-pane title + body.
- Rebuild each poll (rows swap on apply); keep focus by index after Enter.
- Edge sound: the list doesn't wrap and has no edge sound of its own → `GameList::OnEdge`.

## Using MSM for LE1Access settings

Our settings are `LE1Access.ini` keys read ad hoc (`Settings::Int/Bool`: `[Sounds] Volume`,
`[SkillGame] Timer/BlockSpeed/MovingBlocks`). Options:

1. **Inject at runtime from the core (recommended).** No DLC, no M3 install, works with whatever
   MSM build is present. Through the stub's `ProcessInternal` route:
   - post-`PopulateFromSubmenuClass(root)`: append an "LE1Access" item to `currentDisplayItems`
     whose `submenuInstance` is a `ModSettingsMenu.ModSettingsSubmenu` we construct (outer = the
     handler, so it dies with the menu);
   - pre-`PopulateFromSubmenuClass(ours)`: rewrite its `menuItems` from the INI — one item per
     setting, plain `s*` strings from `vocab.h` (left = name, right = value, description), and
     `comment = "LE1A:<section>.<key>"` as our tag;
   - pre-`ApplyItem(item)` with an `LE1A:` comment: step the value (bool flip, int cycle through
     presets), write the INI, notify the subsystem, skip the original; the script's own
     `RefreshMenu` then re-renders with the new value.
   - Field offsets of `ModSettingItemData` / `ModHandler_ModSettingsMenu` aren't in our SDK (it's
     generated from the base game): resolve them at runtime by property name through reflection
     (like `reflection_dump_impl.inl`), never hard-code.
   - Needs: a settings registry (name, section/key, type, range/presets, description) instead of
     scattered `Settings::Int` calls, and subsystems that re-read on change (today they read once).
   - Hot reload: all hooks are routed through the stub, torn down in `le1a_core_stop`; the
     constructed submenu is owned by the game (outer = handler).
2. **Ship a `DLC_MOD_LE1Access`** with a config delta adding a root item + compiled
   `ModSettingsSubmenu` subclass, or a 2DA extend row. Native look for free, but the values would
   have to live in plot bools/ints (that's all `ApplyItem` writes) and be mirrored to the INI, it
   needs M3 install, and it only exists with LE1CP. Not worth it.
3. **Own settings screen** (graph-only, hotkey or a pause-wheel row). Needed anyway as the
   fallback when LE1CP isn't installed; option 1 can reuse the same registry.

Recommendation: registry + option 3 as the baseline, option 1 layered on when MSM is present, so
sighted helpers see our settings in the same place as other mods'.

## Order of work

1. Done: `FindPanelByHandler` matches subclasses (`IsHandlerClass`, `game_ui_impl.inl`).
2. Done: options main count from `MenuOptionStrings.length`; `kPanels` page 7 = `modOptions` /
   `SliderMods01`, count 1 (`MasterItemsList[7].length`, the button offsets follow it).
3. Done: pause wheel off-ring button `PC_ModSettings` → `modSettingsPress` (hidden in vanilla).
4. Done: `kModSettingsRecipe` (`recipes/ingame_menu.cpp`), probed right after the splash.
5. Done: settings registry (`src/le1/settings.{h,cpp}`: `Settings::Id`, one `kDefs` row +
   one `Vocab::Setting` label/description each, atomic in-memory values, `Set`/`Step`/`ValueText`,
   `OnChange` listeners). Every reader migrated and live: combat/command read per tick, AD per
   mix buffer, skill game per game, sound-cue volume through a listener.
6. MSM injection (option 1 above) — `src/le1/game/mod_settings{.h,_impl.inl}`, not yet verified
   in game. Root gets an "LE1Access" entry (`sCenterText`, `sortPriority` 1000 = last,
   `SubmenuClass` = the plain `ModSettingsMenu.ModSettingsSubmenu`; the instance the menu creates is
   ours, known by pointer); our submenu lists every `Settings::Id` (left = label, right =
   `ValueText`, action "Change", comment `LE1A:<id>`); `ApplyItem` on a tagged row steps it with wrap
   (mouse / menu Enter); `RenderMenu` post retitles via `FlashSetString(TitleTxt/SubtitleTxt)`.
   Functions and offsets are resolved per menu instance from the handler class's `Children`
   chains (the package may unload between openings), then one forced `RefreshMenu`.
   The recipe gives our rows Enter = step round, Left/Right = step down/up (`ModSettings::SettingAtRow`).
7. Fallback screen when LE1CP is absent.
