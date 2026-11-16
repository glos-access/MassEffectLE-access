# Galaxy map

Exploration notes (2026-11-14). No recipe yet. Native findings are static (Ghidra) and **not yet
verified live**; full write-up with addresses in `reference/research/galaxy-map-native.md`.

## What a sighted player gets

Opened from the Normandy's galaxy map console (Kismet `BIOA_NOR10_03_DSG`, sequence
`Main_Sequence.GalaxyMap`: `BioSeqAct_ActivateGalaxyMap`; before the Citadel is done a
"Only the commanding officer…" popup conversation plays instead).

A 3D scene with a free crosshair (mouse / left stick) and four levels:

1. **Galaxy** ("The Milky Way"): clusters, joined by mass relays.
2. **Cluster**: its systems. Selecting a system other than the ship's asks "Travel to another
   system?" (message box, Yes/No).
3. **System**: its planets, asteroids, ships, debris.
4. **Planet panel**: description text (+ picture), action button (Land / Survey / Board / Scan).

Labels drawn on screen: the title (level name), a name tag on the hovered object (plus sub-label for
plot planets), the ship-location marker, a quest highlight (`BioSeqAct_HighlightGalaxyMapObject`,
e.g. "MSV Ontario", "planet Nepmos"), and plot-planet tags (Citadel, Noveria, Feros, Virmire,
Ilos, Liara's dig site; DLC Asteroid X57). Undiscovered objects read "Unknown" with a Scan button.
Buttons: Travel / Scan, Zoom Out, Exit.

Connected UI (all existing recipes / systems): message boxes (travel confirm, survey results via
`BioSeqAct_ShowMessage` — one `BioSeqEvt_GalaxyMap sEvent="<PlanetName>"` per survey planet in the
same Kismet), incoming transmissions on cluster/system/planet transitions (Hackett, Joker, Nassana:
`TransitionEvents` sequence → conversations), loading movie on landing, then the Mako / level.

## Implementation (2026-11-14, built, not yet tested live)

- `src/le1/game/galaxy.h` / `galaxy_impl.inl`: camera state, the level's objects (name, markers from
  the movie's visible tags, plane position), crosshair move (`Actor.SetLocation`), relay route
  hops (visible `m_pDynamicClusterPath` lines), click = movie `selectHighlightedGalaxy`.
- `src/le1/galaxy/galaxy_map.cpp`: the keys below; every hover change (ours or the mouse's) is spoken
  one tick later; the level title + object count on each settled zoom.
- `recipes/galaxy.cpp`: planet panel recipe (title, description, action `landOnPress`, Back
  `backOnPress` labelled with TLK 136914).
- Scanning: the movie's Enter always sends Select (refused with GuiError on an undiscovered
  object). On PC the left click scans (`leftClickAction` = ScanGalaxy while the Y label is set),
  gamepad Y scans; keyboard-only vanilla cannot scan. So Enter is claimed and sends the click;
  the revealed name is spoken once the object stops being undiscovered (verified live 2026-11-14).
- Dev: `/galaxy` dumps the camera and objects, `/galaxy?hover=Cluster07` moves the crosshair.

Live (2026-11-14, Knossos system): a crosshair move is picked on the next frame (hover sound, tag,
announcement). The camera stays put while the crosshair moves; world +X = screen right confirmed;
+Y = farther = higher on screen holds roughly (tag heights also vary with the planet's size, and
the system plane's vertical spread on screen is small). Plot tags below the galaxy level: the game
did not assign Liara's Dig Site (140410) at the Artemis Tau cluster or the Knossos system level
(`m_pScaleformObjects[8]` null, tag off-screen), and its Planet10 is hidden + unusable there, so
the mod's silence matches the screen.

## Agreed design (2026-11-14)

Map levels (galaxy / cluster / system) use the **scanner keys** (scanner is idle while a
navigator screen is attached) **and** the arrows:

| Key | Action |
|---|---|
| PageDown/PageUp, Down/Up | next / previous object on this level, screen reading order (top→bottom, left→right); moves the crosshair so vanilla hover sound + labels play |
| Alt+PageDown/PageUp | category: All, Marked (ship, quest highlight, plot tags), Unknown (scannable) |
| End | repeat: name, markers, action (Travel/Scan), rough screen position, relay route (galaxy level) |
| Alt+End | jump to the quest highlight on this level (galaxy analogue of the objective marker) |
| Home tap / hold | say position / Select (zoom in, travel confirm, open planet panel) |
| Enter | the movie's left click (`selectHighlightedGalaxy`): Select, or Scan when the object is undiscovered |
| Esc | vanilla Back (zoom out / exit) |

Item text = name + visible markers + action; undiscovered = "Unknown, Scan". No "landable/survey"
category: the action label is only visible on the planet panel. Level title spoken on each zoom.
Planet panel = normal graph screen: description, action button (Land/Survey/Board), Back.

Before building, verify live: marker resolution at upper levels, crosshair picking reliability
(first-in-range wins), state during the zoom.

## Verified live (2026-11-14, Russian locale, ship at the Citadel)

- Flash state readable via `/flash?handler=BioSFHandler_GalaxyMap`: `guiLevel` ("planet" while the
  panel is up, else ""), `titleMC.titleText.text` (level title), `selectedObjectIndex`,
  `currentObjectIndex`, `highlightObjectIndex`, `PlanetName<i>` (`_visible`, `_currentframe`,
  `PlanetText.text`, `PlanetTextSub.text`, `_x/_y`; off-screen tags sit at -666666).
  `nTagCount` = 10 = 3 + 7 PlotPlanet rows (base + DLC).
- Plot tags **are drawn at the galaxy level over their clusters** (Noveria, Feros, Liara's Dig Site,
  Asteroid X57 visible as frame-4 tags with screen positions); the selection tag shows its name +
  plot sub-label (frame 3). At the cluster/system level the tag carries the system/planet name.
  So "follow the marker" down the levels matches what a sighted player can do.
- Actors: `InterpActor` named by the Name strref (`TheWorld.PersistentLevel.135731`), Tag
  `ClusterNN`; companion `StaticMeshActor` "`<strref> Circle`" tag `ClusterNNCircle`. Crosshair is an
  `InterpActor` tagged `CrosshairSystem`. Relay route lines: `StaticMeshActor` tag `XClusterPathLine`.
  Actors of the previous level linger after zooming out (filter by the current level's tag prefix).
  Scanned lists: `BioWorldInfo.m_pScannedClusters` (and systems/planets).
- Dev input: SendInput (default `/input`) goes to the foreground window, not the game when it is
  backgrounded; `/input?keys=Escape&mode=game` works.

Still to verify (needs code): crosshair picking reliability, state during the zoom.

## Data — `reference/extracted/galaxy/` (LexDump `galaxy`)

Base tables live in `Engine.pcc` (`BIOG_2DA_GalaxyMap_X.*`), DLC rows in `BIOG_2DA_UNC_GalaxyMap_X`.
`NameText` = resolved `Name` strref.

| Table | Rows | Key columns |
|---|---|---|
| Cluster | 17 | Label `ClusterNN`, X/Y (0..1), Name, Visible/Usable conditional (plot fn + param) |
| System | 43 | Label `SystemNN`, Cluster (row id), X/Y, Name, ExitMap, Visible/Usable |
| Planet | 233 (+7 DLC) | Label `PlanetNN`, System, X/Y, Name, ActiveWorld code, Description, ButtonLabel, Map, Event, EventMessage, Visible/Usable/UsablePlanet, ImageIndex |
| Relay | 17 | StartCluster/EndCluster (ActiveWorld codes) |
| Map | 106 | Map package + StartPoint (landing) |
| PlotPlanet | 6 (+1 DLC) | Code (ActiveWorld), Name, Visible/Usable |

ActiveWorld code = cluster×10000 + system×100 + planet (70201). Plot int `Active_World` = ship location.
Button labels: 136217 Land, 138062 Survey, 138063/156697 Board, 136916 Scan.

## Runtime (native, `BioCameraBehaviorGalaxy`, unverified)

- Get it: `GameModeManager.HACK_GetCameraMode` for GameMode_Galaxy, or `SFXGameModeGalaxy.GalaxyCam`.
  Handler: `BioSFHandler_GalaxyMap` (id 7), `HandleEvent` native only (vtable +0x318).
- `m_nCurrentState`: 1 galaxy, 2 cluster, 3 system, 4 planet panel. Stable when `m_fZoomTime == 0`.
  Input frozen while `m_bPaused` (Kismet pause / message box) or handler `m_bWaitingForMsgBox`.
- Context: `m_pSelectedCluster/System/Planet`; hovered: `m_pSelectedObject`; ship: `m_nActiveWorld`.
- Selectable actors: `m_pDynamicObjects` with Tag = `ClusterNN`/`SystemNN`/`PlanetNN`; object Name =
  Name strref as text. Hidden+usable = undiscovered ("Unknown", Scan).
- Selection = per frame, first object within `m_nScanRange` of the crosshair actor
  (`m_pCrossHairObject`). To select programmatically: move the crosshair onto the target, wait a
  frame, confirm `m_pSelectedObject`, then send Select (Enter into the movie, or HandleEvent 3).
  Caveat: first-in-range wins, so a close neighbour can steal it.
- Events: 3 Select (zoom in / travel confirm / UsePlanet → land, Kismet event, message), 4 Back
  (close panel / zoom out / exit at galaxy), 5 Scan (reveal undiscovered), 1 Close (exit map).
  Movie keys: Enter/E select, Esc back; arrows do nothing.
- Relays: not a static network. On hover at the galaxy level (`UpdateSelectors` →
  `ShowRelayRoute` 0x140c3fd00) the game unhides the relay-line actors along the shortest relay
  path from the ship's cluster (`Cluster%02d` of `m_nActiveWorld / 10000`) to the hovered
  cluster (BFS hop counts in `ComputeRelayHops` over the Relay table). The ship's object also
  pulses ("Pulsing" material param).
- Markers: `m_pScaleformObjects` [1] ship = the actor whose digits match `m_nActiveWorld` at the
  current level; [2] highlight and [3+i] plot planets presumably resolve the same way (e.g.
  "Feros" tag over its cluster at galaxy level) — **verify live**.
- Kismet events fired: SystemTransition, ClusterTransition, PlanetTransition, ZoomTransition,
  CloseMap, and the planet's `Event` column.
