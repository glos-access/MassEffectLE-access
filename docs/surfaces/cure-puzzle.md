# Cure mixing (Noveria, Rift Station quarantine lab)

Quest "Make a Cure" (journal TLK 155865, map note 170311 "Create a Cure", `mapj_infection_lab`).
Code: `World::RiftCurePuzzle` / `TuneCurePuzzle` (`src/engine/game/world_impl.inl`), `PollCure` /
`CureTick` (`src/le1/hud_feed.cpp`).

## Game side

- Kismet `BIOA_ICE60_10_DSG` `Main_Sequence.Level_Events.Cure_Puzzle` (dump:
  `reference/extracted/kismet/BIOA_ICE60_10_DSG.txt`), started from the lab console
  (`BioSeqEvt_ArtPlaceableUsed`) while plot 2608 "Cure manufactured?" is false.
- DesignerUI minigame 2 with `BioSeqAct_DUISetToxinCureLayout` = movie frame 5 of
  `GUI_SF_HUD.DesignerUI`. On PC the buttons are `modalMinigame.{A,X,Y}Button.toxinBtnMC`
  (A "Start mixing" 163880 → "Finish Mixing" 178814, X/Y "Switch Vial" 178812); B "Cancel" 163881
  is pad-only on screen but still cancels.
- Named ints in `Cure_Puzzle`: `nPuzzleState` (0 idle, 1 mixing), `nCompletionCount` (vial 1..4),
  `nButtonColor` (1 X, 2 Y, 3 A), `nBarFill`, `nLowRange`, `nHighRange`, float `nFillDelay`.
- Input (`BioSeqEvt_PlayerInput`, minigame mode: A = Down/S, B = Right/D, X = Left/A, Y = Up/W):
  A at state 0 starts vial 1. In state 1 a press of the vial's button with the bar inside
  [low, high] counts the vial; a wrong button or a press outside fails. B cancels. The bar
  reaching 100 fails. Failure shows 163883 "Failed to make cure", success 163884 "Cure created"
  (+ plot transition 597); either way the minigame closes after 1.5 s.

| Vial | Button | Markers | Delay per 1% (vanilla) |
|---|---|---|---|
| 1 | X | 50–70 | 0.025 s |
| 2 | Y | 50–60 | 0.025 s |
| 3 | X | 60–80 | 0.020 s |
| 4 | A | 40–50 | 0.015 s |

Each vial copies its delay from an unnamed `SeqVar_Float` literal in `Start_Mixing.Vial_<n>`.

## Mod

- Opening the layout: the rules, then "Start mixing, Down arrow" (label from the movie, key from
  the minigame mode's bindings). Each vial as it starts: "Vial n, <key>". Result text comes through
  the DesignerUI modal text as before. `/` re-reads the rules, the vial's key, the markers and the fill.
- Tone every frame while a bar fills: pulsed triangle rising 220 → 880 Hz with the bar, a louder
  steady sine while the bar is between the markers.
- `LE1Access.ini` `[CurePuzzle] FillSpeed` (default 50%, 10–100): the vial literals are written
  as vanilla delay × 100 / FillSpeed while the layout is up (before Start mixing copies them).
