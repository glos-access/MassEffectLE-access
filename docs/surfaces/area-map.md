# Navigation aids: area map, HUD radar, journal objectives

Exploration notes (2026-11-13). Recipe: `src/le1/navigator/recipes/area_map.cpp` (below).

## What a sighted player gets

1. **HUD radar** (always on): blips for nearby actors by radar type, a north ring, and a
   **destination arrow** pointing toward the pin the player set on the area map.
2. **Area map** (pause wheel → Map, or the Map key): the level's drawing with named map notes,
   the player's position, and one player-placed **Destination** pin. Hovering a note shows its
   name (`MapPinTitle`) and, for objective notes, the **current journal task** (`PlotAssociation`).
   Clicking an objective note opens the journal at that quest.
3. **Journal**: quest → goal text (the paragraph) → active task ("Head to the Dig Site").

There is no on-screen 3D objective marker or compass in the world itself: the radar arrow toward the
pin the player set is the only direction hint.

## Data

- `BioMapNote` (SFXGame, placeable actor). Editor fields: `m_sMapNoteName` (strref),
  `m_bShowOnRadar`, `m_bShowOnAreamap`, `m_bLinkedToJournal`, `m_fVisibleRange`, `m_oAreaMap`
  (which area-map movie it belongs to), plot condition (`Region`/`Plot`/`Conditional`/`Argument`).
  Runtime (transient, filled natively): `m_nLinkedQuest`, `m_sJournalTask`, `m_bSeen`.
  Verified live (2026-11-13, Eden Prime, area map never opened): the note keeps itself linked
  (`m_nLinkedQuest` = quest id, flag `m_bSeen` set) while its quest's **newest** task names it, and
  drops to -1 once a newer task is added (here "Continue to Dig Site", which has no marker).
  `m_sJournalTask` is not cleared, so test `m_nLinkedQuest > 0`. Unlinked notes read 0.
- **Which notes show** (native 0x140a64ca0, used by the area map 0x140af6290 with `1` and the
  radar 0x140c78fd0 with `0`): the matching `m_bShowOnAreamap`/`m_bShowOnRadar` flag; then a
  `m_bLinkedToJournal` note shows only while `m_nLinkedQuest != -1` (refreshed by the quest lookup
  0x140abb560), its plot conditional **not** consulted; any other note needs its conditional
  (`m_nIndex` -1 = none). The note's tick (0x140a65250) re-evaluates this every `m_fUpdateDelay`
  (1 s) into `m_bSeen`, only for area-map notes. Most Citadel `mapj_` notes are linked: hidden
  before and after their task.
- **Area-map filter**: both the area map and the radar keep only notes whose `m_oAreaMap` is the
  current area-map movie (0x140b5abc0): the highest-priority `BioTriggerStream` holding the player
  (0x140b3adf0) gives `m_oAreaMapOverride`, else its live state's `InChunkName` + `_DSG`/`_DS1`/
  `_DS2`/`_LAY` names a loaded level whose own `BioWorldInfo.m_oAreaMap` it is; outside every
  volume the persistent level's. One level often holds several maps (`BIOA_STA60_00_DSG`: three;
  `BIOA_STA20_01_DSG` holds Wards-map notes loaded on the Presidium). The scanner mirrors both
  (`World::Census`, verified live on the Presidium 2026-11-14: 35 → 23 notes, area map MapSTA20),
  with one scanner navigation assist. Across numbered maps sharing an area name (such as
  `MapWAR40_01` and `MapWAR40_04`), the scanner also lists eligible area-map transitions,
  active journal markers and named points of interest in visible levels. This keeps the
  shuttle bay door controls available from the main level of ExoGeni. Across differently
  named areas, only transitions and active journal markers within 100 meters qualify.
  It describes markers outside the current map as “on another area map.”
- Journal runtime state (which tasks were added, in what order): native
  `BioQuestProgressionMap.QuestProgression` (TMap, `m_oQuestProgress` on the plot manager);
  the journal handler's `lstQuests` holds `GuiQuestInfo {sName, nID, nAdded, bComplete, bUpdated}`
  while the journal is open. Quest states are plot bools (plotdb: quest 9827 = bools 5024–5032, 6014).
- Every `Actor` has `m_eRadarType` (`EBioRadarType`: Friendly, Neutral, Hostile, Vehicle, Store,
  Destination, Plot, Mineral, Anomaly, Point_Of_Interest, Debris, Surveyed, Henchmen, Transition,
  TextNote) and `m_bRadarDisabled` (Kismet `BioSeqAct_SetRadarDisplay`).
- Journal: `BioQuestMap` (native binary, in `BIOC_Materials`), parsed by LEC
  `BinaryConverters/BioQuestMap.cs`. A task's `WaypointRef` is the **Tag of a `BioMapNote`**:
  that is the join between "what to do" and "where".
- Area-map table: `BIOG_2DA_AreaMap_X.AreaMap_AreaMap` (Label = movie, Title strref, zooms).

Dumps: `reference/extracted/mapnotes/mapnotes.tsv`, `reference/extracted/quests/{tasks,goals}.tsv`
(LexDump `mapnotes`, `quests`).

## Eden Prime (quest 9827, persistent level `BIOA_PRO00`)

| Task | Text | WaypointRef → note name |
|---|---|---|
| 0 | Speak to the Captain | — |
| 1 | Head to the Dig Site | `mapj_CritPath_dig_site` → Excavation Site |
| 2 | Continue to Dig Site | — |
| 3 | Investigate Research Camp | `mapj_CritPath_Research` → Camp |
| 4 | Head to Spaceport | `mapj_CritPath_Spaceport` → Cargo Train Platform |
| 7 | Take the Train | `mapj_CritPath_train controls` → Train Controls (BRT_Plot) |
| 5 | Speak to Joker | — |
| 6 | Complete | — |

Other `BIOA_PRO00` notes: Dig Site, Camp, Train Station (TextNote labels), Beacon, Cargo Station
(second map `MapPRO02`, "Eden Prime: Spaceport"), Normandy notes (Bridge, CIC, Communications,
Comm Room). `BIOA_PRO10_06_DSG` holds two unnamed tutorial Destination notes.

## Area-map movie (`GUI_SF_AreaMap.PCMap`, handler `BioSFHandler_PCAreaMap`, id 19)

Script: `reference/extracted/as/GUI_SF_AreaMap.PCMap/scripts/__Packages/PC_Map.as`.
- Native → movie: `setPlanetName(cursorSpeed, title, areaMapMovie, startX, startY, minZoom,
  maxZoom, startZoom, scrollSpeed, returnToNormandy)`, then
  `addMapNote(x, y, type, name, journalTask, linkedQuest, facing)` per note (x/y normalised 0..1).
- Movie → native: `SetDestination "x y"` (normalised, `"-1 -1"` clears), `OpenJournal <quest>`.
  Handler consts: Initialize 1, SetDestination 2, OpenJournal 3, ReturnToNormandy 4, Hide/Show
  mouse 5/6, UpdateZoom 7.
- Sounds: ChangeCharacter on set, GuiError on clear, MainMenuSelect on open journal.
- Strings: Destination 164221, Set 164230, Clear 164231, Open Journal 164723.

## HUD radar (`GUI_SF_HUD.PC_ME_HUD`, `frame_1/DoAction.as`)

`addRadarElement(index, type, size)`, `updateRadarElement(index, x, y, z)` / `…Batch`,
`removeRadarElement`, `updateRadarArrow(dir 0..359, show)` (destination arrow),
`updateNorthIndicator(dir)`, `setRadarParameters(range, FOV, bg, jammed)` (jammed → TLK 172912).
Icon order `lstRadarIcons` matches `EBioRadarType` minus None.

## Recipe (src/le1/navigator/recipes/area_map.cpp)

Movie paths (instance tree `reference/extracted/swfxml/GUI_SF_AreaMap.PCMap.xml`): title `AreaMapName.text`;
notes `map.nMapNotes`, arrays `map.aMapNotesType` / `aMapNotesName` / `aMapNotesJournalTask` /
`aMapNotesLinkedQuest`; note clip i = `map.mapLoader.playerPositionContainer.MapNote<i>` (its `_x`/`_y`
are map pixels, `map.ORIG_W`/`ORIG_H` the map size, 0 until `initPos` ran); buttons
`PCButtons.returnNormandy` (`map.returnOnPress`, native asks Yes/No) and `PCButtons.ExitBtn` (`map.ExitMap`).
A pin placed by `setDestination` has no `aMapNotesPositionX` entry (and a reused pin slot keeps a stale
one): read positions from the clip. Hidden types (neutral 2, hostile 3) and a cleared pin have `_visible` false.

Native Initialize (0x140af6290): `setPlanetName` start x/y is the **player's** map position; then squad
members (type 13), then other radar actors of the map, then the map notes (`m_sMapNoteName`,
`m_sJournalTask`, `m_nLinkedQuest`, -1 for Destination notes). Map x/y = world X/Y normalised by the
handler's `m_levelBox` (0x9C Min, 0xA8 Max); when exactly one axis has Max <= Min the axes are swapped.
SetDestination "x y" inverts the same mapping.

One list, nearest first (the Destination pin on top): name, legend word (TLK 164219..164229), journal
task, meters and direction from the player (the scanner's camera-relative sectors, the note's map
position mapped back through `m_levelBox` — `GameUI::AreaMapLevelBox`), then the on-screen hint
"Set Destination" / "Clear Destination", and "Open Journal, Backspace" on objective notes. Enter =
`map.setDestination` with `map.cursorPosition._x/_y` set to the note clip's and `map.nSelected` -1 (on
the pin: `nSelected` = the pin, which clears it); Backspace = `map.onButtonY` with `nSelected` = the
note. Both are the movie's own paths (sounds, pin, fscommand). Then a buttons stop: Return To
Normandy (when shown) and Back. Arrows no longer pan the picture (the graph owns them).

## Destination pin in the world (scanner, auto-walk, auto-drive)

The native SetDestination writes `BioWorldInfo.m_vDestination` (0xAD0, X/Y; Z 0) and
`m_sDestinationAreaMap` (0x938, the map's name; empty after a clear). `World::Census` adds it as a
map marker without an actor ("Destination", TLK 164221) while that name is the area map the player
stands in, its height the floor under it (trace down from the player's height, else from 200 m up).
The scanner's map-marker category lists it right after the current objective's marker; Home faces
it (tap) and walks or drives there (hold) like any other entry. Logged as "World: destination pin …".
