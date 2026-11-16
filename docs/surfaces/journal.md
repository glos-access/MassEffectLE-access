# Journal

Recipe: `src/le1/navigator/recipes/ingame_menu.cpp` (`kJournalRecipe`). Verified live 2026-11-13 (Eden
Prime, Russian game text).

- Opened from the pause wheel (`lstPages[4]`, TLK 126261) or the Journal key → panel tag `Journal`,
  handler `SFXGame.BioSFHandler_Journal` (id 11), movie `GUI_SF_Journal.PC_Journal` (BIOUI.ini).
- Script: `reference/extracted/as/PC_Journal/scripts/frame_1/DoAction.as`. It holds TWO
  implementations; the later PC one (from ~line 3518, key listener ~4771) overrides the console one.

## Movie state

| What | Path |
|---|---|
| tab | `bInMissions`; names `srMissions` 141937 / `srAssignments` 141938 (TLK ids) |
| quest list | `itemSlider` (`com.PCItemSlider`): `totalBlocks`, `activeIndex`, `bZoomed`, `zoomIndex`, `blocks.N` |
| quest row | `blocks.N.ItemName.ItemText.text`, `.questID`, `.questComplete`, `.questUpdated` ("new") |
| empty tab | `bNoRealEntries`: one row "No missions" (163587) / "No assignments" (163588) |
| tasks (expanded) | `subSlider.blocks.N.ItemName.ItemText.text`, `.questTaskID`; `.SubIcon` visible = done. Row 0 = current task (newest first) |
| details pane | `detailMC.Subject.detailText.text`; plot items `detailMC.PlotItem1..4` (`.Item.nameText.text`, frame 1 = obtained, 2 = not) |
| buttons | `markReadMC` (`MarkAllViewed`; enabled while `m_nUpdatedMissions + m_nUpdatedAssignments > 0`), `radioGroup.radio1..3` (`sortByName/Newest/OldestOnPress`, `SortType` 1/0/2, labels TLK 134551–3), `ExitBtn` (`exitOnPress`) |

## Flow

- Key listener: Up/Down → `itemSlider.moveActive` (or `subSlider` while expanded); Left/Right →
  `SwitchToMissions` / `SwitchToAss` (not while expanded; plays SwapMissionAssignment); Esc/B →
  collapse, else `ReturnToBrowser`. No Enter: PC expand is a double click → `journalOnPress`.
- Selecting a row runs `QuestRollOver`/`TaskRollOver` → fscommand `EnteredQuest`/`EnteredTask` →
  native `SetDetails`/`SetTaskDetails` fill the details pane.
- `doExpandCollapseItem` → fscommand `ExpandQuest` → native `SetQuestTasks(id, name, …)`; sounds
  QuestExpand / QuestContract; expanding clears the quest's "new" mark.

## Recipe

Arrows replayed through `GameList`; edges go to the movie (Left/Right switch tabs), never from the
button stop. Enter = `journalOnPress`, deferred until the game's cursor is on the spoken quest.
Backspace on a task = collapse. Space = details pane + plot items.

Open: `ExitBtn` label did not resolve (`.textMC.textBox.text` / `.textBox.text` / `.text`), so it
reads the `Vocab::Back` fallback — find its text field.
