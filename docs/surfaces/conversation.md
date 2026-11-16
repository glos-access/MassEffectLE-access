# Conversation wheel and subtitles (LE1)

Status: researched 2026-11-12; the subtitle reader and the reply wheel recipe are implemented and in
use in the game (see Implementation). Items still marked **verify** are inferred from the scripts.

Sources (regenerate with `reference/tools/LexDump` + `reference/tools/decompile_swf.sh`):
- Script: `reference/extracted/script/SFXGame/BioSFHandler_Conversation.uc`, `BioConversation.uc`,
  `BioSubtitles.uc`, `SFXGameModeConversation.uc`, `MassEffectGuiManager.uc` (`Update`, `ShowConversationGui`)
- Flash: `reference/extracted/as/GUI_SF_Conversation.Conversation/scripts/frame_1/DoAction.as`
- fscommand ids: `.../scripts/__Packages/com/UnrealMessages.as` (`ConversationHandler` = 5)

## Objects

- Panel: tag `Conversation`, movie `GUI_SF_Conversation.Conversation`. The manager keeps it in
  `MassEffectGuiManager.m_oConversationPanel` and adds or removes it with `ShowConversationGui(bShow, IsAmbient)`.
  `OnPanelAdded` disables its input, then `ShowConversationGui(IsAmbient)` sets `bInputDisabled = IsAmbient`:
  input-enabled in a real conversation, disabled for ambient barks. Whether it becomes the focus panel is
  still open; a recipe should find it by tag or handler class, not through `FocusPanel()`. **verify**
- Handler: `BioSFHandler_Conversation` (`nHandlerID` 5). The panel's default handler.
- Live conversation: `BioWorldInfo.m_oCurrentConversation` (`BioConversation`), or None.
- Subtitles: `BioWorldInfo.GetSubtitles()` (native) → one `BioSubtitles` object.
- `MassEffectGuiManager.Update` adds the Conversation panel whenever a subtitle exists, even
  outside a conversation. So ambient lines, cinematic subtitles and the loading-screen text all
  go through the same panel and the same `BioSubtitles` object.

## Subtitles

`BioSubtitles` fields: `m_sSubtitle` (string; set to "" when `m_fTimeRemaining` reaches 0), `m_bAlert`,
`m_fTimeRemaining`, `m_CurrentRenderMode` (`ESubtitlesRenderMode`: NONE, DEFAULT, TOP, BOTTOM,
AMBIENT, LOADSCREEN).

`BioSFHandler_Conversation.Update` (runs every frame) pushes a change to Flash only when the subtitle
object or its text changes (`m_oLastSubtitle` / `m_szLastSubtitleText`):
`setSubtitle(text, position, rgb, alpha, bBackground=m_bAlert, size)`. Position values are
0 = bottom (render mode BOTTOM), 1 = top/ambient, 2 = conversation (in a conversation, or `m_bAlert`),
and 5 = loading screen (render mode LOADSCREEN). Without a subtitle it calls `HideSubtitle`.

Speaker name: the movie's `RunTests` sample is `"Nihlus: Obviously this goes beyond…"`, and
`BioConversation.m_bDisplayNonAmbientName` defaults to TRUE. So the name is probably already part
of `m_sSubtitle`. **verify**

Cinematic subtitles: `BioEvtSysTrackSubtitles` (matinee track, `nStrRefID` + `fLength`) presumably calls
`DisplaySubtitle(text, duration)` natively, so they end up in the same object. **verify**

**Reading strategy:** poll `GetSubtitles()->m_sSubtitle` from the game tick. When it changes to
a non-empty value, speak it (interrupting the previous line). Keep a history for review. The hook
can't see script-to-native calls (`InvokeMethodArgs("setSubtitle")` never reaches ProcessEvent), so
polling is the reliable path. The handler's `m_szLastSubtitleText` gives the same value.

## Reply wheel

### When it is up

`Update` calls `UpdateConversationOptions` once whenever `oConversation.NeedToDisplayReplies()` turns
true (and Movie Mode, profile option 1, is off). Then it sets `m_bDisplayingWheel = TRUE`. When the
replies go away it calls `HideWheel`. Flash: `ConversationWheel._visible`.

### Slots

Six wheel positions (`BioConvWheelPositions`), also the Flash `ConN` / `CW.ConN` indices:

| pos | place | reply category (defaults) | arrow angle (center) |
|---|---|---|---|
| 0 | middle right | DEFAULT (0) — neutral / continue | 0° |
| 5 | top right | AGREE (1) — paragon/nice | 60° |
| 1 | bottom right | DISAGREE (2) — renegade/end | 300° |
| 4 | top left | FRIENDLY (3) — charm | 120° |
| 3 | middle left | INVESTIGATE (5) | 180° |
| 2 | bottom left | HOSTILE (4) — intimidate | 240° |

(`m_nReplyLocation*` config values: TopRight=1, BottomRight=2, TopLeft=3, BottomLeft=4,
MiddleLeft=5, MiddleRight=0.)

Investigate submenu: when more than one INVESTIGATE reply exists, the middle-left slot shows
"Investigate" (`$122746`). Picking it sets `m_bDisplayInvestigateSubMenu` and redraws the wheel with
the investigate replies plus "Return" (`$122747`). The submenu uses its own slot map (`m_nInvestigateLocation*`).

### Reading the options

Two ways to read them:
1. **Flash** (what's on screen): `ConversationWheel.ConN._visible`, `ConversationWheel.ConN.Text.text`,
   `ConversationWheel.ConN.nMode` (0 none, 1 investigate, 2 charm, 3 intimidate, 4 illegal/disabled),
   and `m_nSelectedSegment` (the slot under the arrow).
2. **Script**: `oConversation.m_lstCurrentReplyIndices`, plus the natives
   `GetReplyParaphraseText(i)` (the wheel text), **`GetReplyText(i)` (Shepard's full line)**,
   `GetReplyCategory(i)` and `GetReplyGUIStyle(i)` (`EConvGUIStyles`: NONE, CHARM, INTIMIDATE,
   PLAYER_ALERT, ILLEGAL). (Not offered: the screen never shows the full line before it is spoken.)

Mode 4 / GUI_STYLE_ILLEGAL is a greyed-out charm/intimidate option (not enough points). Picking it
plays `ConvError`. The Flash `Disabled` frame drops the blue/red colour and shows no reason (no
points needed); only the slot (upper left = charm, lower left = intimidate) tells which check it was.
Which failed replies are greyed rather than hidden is decided natively (the transient
`BioDialogReplyNode.bIllegal`; `GetReplyGUIStyle` is vtable +0x380, not traced). Expected: failed
charm/intimidate checks greyed, other unmet conditions hidden. **verify** (log shows `m4`).

No "already asked" marking: the five modes (none, investigate, charm, intimidate, illegal) are all
the wheel can show, so asked topics look the same as new ones (dimming came with later games).

### Moving the selection (keeping vanilla sound and animation)

On PC with a mouse, `Update` → `CalculateArrowPosition` does
`vMouseInput += vInput / AccumulationDivisor` (normalized, minimum length 0.3), and calls
`setArrowPosition(yaw°)` **every frame**. Flash maps degrees to a segment (0 = 330–30°,
5 = <90°, 4 = <150°, 3 = <210°, 2 = <270°, else 1). On a change to a visible segment it plays
`ConversationOptionChange` and highlights the segment.

So a direct `setArrowPosition` gets overwritten the next frame. Instead, **write the handler's
`vMouseInput` = (cos θ, sin θ, 0)** for the target slot's center angle (table above). The game's own
`Update` then moves the arrow and plays the vanilla change sound. **verify** (Y sign; whether
`bUsingGamepad` switches the path to `vInput`).

### Choosing

- Vanilla PC: left mouse → binding `PC_ConvSelect` → exec `SelectResponse` (`SFXGameModeConversation`)
  → `handler.SelectConversationSegment()` → Flash `SelectConversationSegment` → if the slot's arm is
  visible, `fscommand(QueueEntry, slot)`, otherwise `guierror`. If the wheel is hidden it sends `ShowReplyWheel`.
- Script `HandleEvent`: 1 SkipNode · 2 SelectEntry(slot) (select, then skip the current line) ·
  3 ShowReplyWheel (`m_bForceShowReplies`) · 4 QueueEntry(slot).
- `SelectConversationEntry` plays `ConvSelect` / `ConvError` itself and handles the investigate submenu.

Plan: move the arrow (above), then call `handler.SelectConversationSegment()` through ProcessEvent.
That is exactly what a click does, with all the vanilla sounds.

### Keys (from `reference/extracted/coalesced/BIOInput.ini`, LexDump `coalesced` mode)

`[SFXGame.SFXGameModeConversation]` binds ONE key: `LeftMouseButton` → `PC_ConvSelect` → exec
`SelectResponse`. Nothing binds `SkipConversation` on PC.

Everything else comes from the **Flash keyListener**, which does get keys during a real conversation:
`ShowConversationGui(IsAmbient)` sets `bInputDisabled = IsAmbient` after adding the panel, so the panel is
input-enabled for real conversations and disabled for ambient barks:

| key | wheel visible | wheel hidden (line playing) |
|---|---|---|
| Space (32) | `SelectEntry(slot under arrow)`: pick it and skip the current line; `guierror` on an empty slot | `SkipNode` (skip the line; `ConvError` if unskippable) |
| Left mouse | `SelectResponse` → `QueueEntry(slot)`: pick it, the current line plays out | `ShowReplyWheel` |

So vanilla Space means "skip / choose"; the recipe leaves it to the game and mirrors it on Backspace.

Cinematics (`SFXGameModeCinematic`): Space / Escape = `SkipCinematic`, LeftControl = fast-forward
(disabled by `bCineFastForwardEnabled=false`). Movies: Space / Escape = `SkipMovie`.

Keys the game never binds on PC (free for the mod): `[ ] ; ' , . / \`, `B K L N`, `Nine Zero`,
`F6–F8`, `F10–F12`.

## Implementation

### Subtitle reader — `src/engine/subtitles.cpp` (in use)

- `GameUI::CurrentSubtitle()` reads `MassEffectGuiManager.oBioWorldInfo.m_Subtitles` (the manager
  nulls `oBioWorldInfo` in `GameSessionEnded`, so it is current or null).
- Every tick: when `m_sSubtitle` changes to a non-empty value, collapse whitespace, log it with the render
  mode and speak it **queued** (no interrupt; XCOM2 narrator convention).
- `m_sSubtitle` carries the speaker as `"Name: line"`. The name is dropped when the same speaker talks
  again within 30 s.

## Open points

- Is the Conversation panel ever the focus panel? (Probe by tag/handler instead.)
- Do the same `m_sSubtitle` lines repeat back to back (same object, same text) and get swallowed by our
  change check? (Same issue as the game's own `m_szLastSubtitleText` check.)
- Does `m_sSubtitle` stay set while the subtitles option is off (or does the reader go silent)?
- The loading screen (render mode 5) uses the same field: is it tips text worth reading?

### Reply wheel — `src/le1/navigator/recipes/conversation.cpp` (in use)

- Probe: the Conversation panel is live (visible, input-enabled), is the focus panel or has no other
  modal panel over it, and `ConversationWheel._visible`. Attaches without interrupting (the NPC's subtitle
  is usually still being read); screen name "Replies".
- Nodes: visible `ConN` in reading order 5, 0, 1, 4, 3, 2 (right column top→bottom, then left). Spoken as
  text, then charm / intimidate / unavailable, then the place ("upper right"…). Start = `m_nSelectedSegment`.
  A greyed-out option on the main wheel says "charm, unavailable" (slot 4) or "intimidate, unavailable"
  (slot 2): the slot is what tells a sighted player which check failed.
- Focus write-back: `ConversationAim` sets the handler's `vMouseInput` to the slot's sector centre.
- Enter = `SelectConversationSegment` (left click, the default). Backspace = inject Space (pick + skip).
  Both wait (≤ 500 ms) until `m_nSelectedSegment` equals the slot, since the arrow moves on the next `Update`.
- Space is left to the game (vanilla pick + skip). Shepard's full line is deliberately NOT offered: the
  wheel shows only paraphrases, and a sighted player first sees the full line as its subtitle.
- The NPC line still on screen (the movie lifts the subtitle above the wheel) is a read-only item at the top
  of the list while it shows; landing stays on the game's arrow, Up reaches the line.
- No wheel, real conversation, nothing attached: Enter = `SelectConversationSegment` (wheel up early),
  Backspace = inject Space (skip line), Space left to the game.
