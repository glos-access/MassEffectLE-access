# Codex

Recipe: `src/navigator/recipes/ingame_menu.cpp` (`kCodexRecipe`). Built from the movie script;
not yet verified live.

- Opened from the pause wheel (`lstPages[5]`, TLK 126260) or the Codex key (`PC_ShowCodex`) → panel
  tag `Codex`, handler `SFXGame.BioSFHandler_DataCodex` (id 16, mostly native), movie
  `GUI_SF_Journal.PC_Codex` (BIOUI.ini). The main menu's manual entry opens the same panel with
  `bFromMainMenu` / `_global.bIsInMainMenu` (exit → `GoBackToMainMenuFromCodex`).
- Script: `reference/extracted/as/PC_Codex/scripts/frame_1/DoAction.as`. Like the journal it holds
  TWO implementations; the later PC one (from ~line 2968, key listener ~3884) overrides the console one.
- The handler plays a voice-over for an entry (`m_oVoiceOver`, after `fVoiceOverDelay` 0.5 s).

## Movie state

| What | Path |
|---|---|
| tab | `bInPrimary`; names `srPrimary` 163664 / `srSecondary` 163665 (TLK ids) |
| section list | `itemSlider` (`com.PCItemSlider`): `totalBlocks`, `activeIndex`, `bZoomed`, `zoomIndex`, `blocks.N` |
| section row | `blocks.N.ItemName.ItemText.text`, `.sectionID`, `.sectionDesc` (TLK), `.sectionUpdated` ("new"), `.bDoNotExpand` |
| empty tab | `bNoRealEntries`: one row "No Primary Sections" 163666 / "No Secondary Sections" 163667 |
| pages (expanded) | `subSlider.blocks.N.ItemName.ItemText.text`, `.entryID`, `.pageDesc` (TLK), `.pageUpdated`; `.ItemName.ChapterText` only from the main menu (6 args per page) |
| details pane | `detailMC.Title.text`, `detailMC.Subject.Subject.text` (section or page text), `detailMC.CodexImage` |
| buttons | `markReadMC` (`MarkAllReadonPress`; enabled while `m_nUpdatedPrimaries + m_nUpdatedSecondaries > 0`, label TLK 163677), `ExitBtn` (`exitOnPress`, "Back" 103236) |

## Flow

- Native fills: `StartCodexList(n)`, `AddSection(i, id, name, srDesc, texture, updated)`,
  `EndCodexList(cur)`, `SetUpdatedCodexCounts(p, s)`; after `ExpandSection` → `SetCodexPages(…)`.
- Key listener: Up/Down → `itemSlider.moveActive` (or `subSlider` while expanded); Left/Right →
  `SwitchToPrimary` / `SwitchToSecondary` (not while expanded; SwapMissionAssignment sound);
  Esc/Backspace/B → collapse, else `exitOnPress`; **Space = `MarkAllReadonPress`**; PageUp/Down
  scroll the list or the text under the mouse. No Enter: PC expand is a double click → `CodexOnPress`.
- Selecting a row runs `ShowItem` / `ShowSubItem` → fills the details pane; showing a page sends
  `SetEntryViewed(section, entry)` and clears its "new" mark.
- `doExpandCollapseItem` → fscommand `ExpandSection` / `ExitEntries`; sounds QuestExpand / QuestContract.

## Recipe

Arrows replayed through `GameList`; edges go to the movie (Left/Right switch tabs), never from the
button stop. Enter on a section = `CodexOnPress`, deferred until the game's cursor is on the spoken
section. On a page Enter and Space read the details pane (title + text); Backspace collapses.
Space is claimed by the navigator, so the game's Space → Mark All Viewed never fires; the button is
its own stop.
