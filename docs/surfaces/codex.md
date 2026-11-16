# Codex

Recipe: `src/le1/navigator/recipes/ingame_menu.cpp` (`kCodexRecipe`). Verified live 2026-11-14 (first version).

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

No keys are replayed: selecting a row (`setActive`) shows its entry, starts the voice-over and
marks a page read, so arrows only move our focus. The focus write-back HOVERS the row through the
block's own mouse handler (`blocks.N.onRollOver`: hover highlight + the slider's hover sound
`MainMenuChangeOption`; the previous hover gets `onRollOut`). The slider ignores mouse handlers
unless `bUseMouseInput`, so the recipe sets that flag directly (`useMouseInput(true)` would also
hover whatever is under the real mouse; the movie's key listener clears it again).

- Enter on a section, two steps as a sighted player sees them: on an unselected one
  `blocks.N.onPress` (setActive, click sound `MainMenuSelect`; its one-line summary `sectionDesc`
  fills the text area); on the selected one `CodexOnPress` (expand, QuestExpand) with mouse mode
  off — `expandCollapseItem` bails while the real mouse is on the row's toggle. Opening selects
  page 0, whose text replaces the summary. `bDoNotExpand` / the empty-tab row: no Enter.
- One list, as drawn: an open section's pages (`subSlider`, in `itemSlider.zoomHolder` below
  block `zoomIndex`) push the sections under it down; every other section stays visible (verified
  live: `_visible`, `_alpha` 100, `_y` shifted one row per page). Rows: section "collapsed" /
  "expanded", its pages nested (context = section name). The keyboard only moves among pages while
  a section is open; the mouse can still click any section — the path the recipe uses.
- Enter on a page: `subSlider.blocks.N.onPress` (select: text, voice-over, read mark).
- Enter on the open header, or Backspace anywhere while one is open: collapse. `CodexOnPress` acts
  on the ACTIVE section, so the open one is clicked first (Enter may have selected another);
  focus moves to its header. Enter-Enter on another section while one is open: the game closes
  the old one and opens the new (`doExpandCollapseItem` with a different index).
- Hover write-back also rolls out the other slider's hover (section ↔ page).
- Left/Right off a section row: `SwitchToPrimary` / `SwitchToSecondary`. Up/Down at an end: silent.
- Text stop (Tab): `detailMC.Subject.Subject` split on `\r` into paragraphs, one node each,
  keyed on a hash of the whole text (a newly selected entry = new nodes, Tab lands on its first
  paragraph). No title: the script writes `detailMC.Title`, which the LE movie lacks (unavailable).
- Rows: every section shows an expand toggle (`ItemName.toggleShow`, frame 1 closed / 11 open);
  pages have none. Sections always hold pages; pages are plain text entries.
- Space is the navigator's, so the game's Space → Mark All Viewed never fires; the button is a stop.

Open: hovering a block scrolled out of the 9-row view does not scroll the list (only `setActive`
calls `showIndex`), so a sighted helper may not see the highlight on long lists.
