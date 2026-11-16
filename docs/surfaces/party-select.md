# Squad selection

Recipe: `src/le1/navigator/recipes/party_select.cpp` (`kPartySelectRecipe`).

- Opened before a mission (`BioSeqAct_ShowPartySelectionGUI`) → panel tag `PartySelect`, handler
  `SFXGame.BioSFHandler_PCPartySelection` (extends `BioSFHandler_PartySelection`, id 13), movie
  `GUI_SF_PartySelect.PartySelect`.
- Script: `reference/extracted/as/GUI_SF_PartySelect.PartySelect/scripts/frame_1/DoAction.as`;
  handler `reference/extracted/script/SFXGame/BioSFHandler_PartySelection.uc`.

## Movie state

| What | Path |
|---|---|
| members | `lstPartyInfo.N` (N 0..5) = `[name, memberId, stat1, stat2, stat3, discovered, available, inParty, required]`; order = handler `lstMemberInfo` (Ashley, Kaidan, Liara, Wrex, Garrus, Tali) |
| portraits | `CharSelect01..06` in a row, left to right; `.Text` (name, hidden when undiscovered), `.Bar1..3` (frame = stat × 50 + 1) |
| game cursor | `nSelectedIndex` (only available, non-required members are selectable) |
| counts | `nMembersInParty`, `nMembersAvailable`, `nMaxPartyMembers` (2), `nMaxStatValue` (2) |
| totals | `nPartyStat1..3` (Shepard + members); bars `CurrentSquad.Total1..3` (frame = sum × 100/6 + 1) |
| skill labels | `CurrentSquad.textBox01..03.text` (Biotic / Tech / Combat skills) |
| examine | `bExamineOpen`; `CurrentSquad.SquadPanel.Player` + `.Bar1..3`, `.Henchman01/02` (`._visible`, `.Text`, `.Bar1..3`) |
| buttons | baked art, labels from TLK: Examine Squad 135848, Close Examine 144013, Accept Squad 135849; Add / Remove 135846 / 135847 (gamepad legend) |

## Flow

- Keys (`defaultKeyListener`): DPad Left/Right wrap through the selectable members
  (PartySelectChangeChar), X = `SelectSquadMember` (add / remove, PartySelectAddMember /
  RemoveMember, guierror on a full squad), Y = `PressExamine`, A = `AcceptParty`; anything else is
  guierror. While Examine is open, only B (`PressCloseExamine`) works.
- Mouse: `CharSelect0N.onRollOver` → `RollOverHenchman(N-1)`, `.onPress` → `PressHenchman(N-1)`.
- `AcceptParty` (refused with guierror until the squad is full or everyone available is in) →
  fscommand `SelectParty` → `HandleEvent(2)` → Yes/No message box (168244, the message-box recipe)
  → `FinalizeParty` sets the plot bools and closes the screen.

**Arguments do not reach this movie:** `InvokeMethodArgs("RollOverHenchman", i)` and
`("PressHenchman", i)` run but change nothing (as `buttonManager.tabSelectElement` on the pause
menu). The recipe invokes the portraits' own no-argument handlers instead, which is also the mouse
path, so the sounds come with it.

## Recipe

Stop 1: the six portraits as a Left/Right row that wraps at the ends like the movie's DPad: name (or "Unknown" for an undiscovered silhouette), "in squad"
/ "unavailable", the three skill bars as percent. Focus on a selectable member = `onRollOver` then
`onRollOut` (so a later real mouse move doesn't snap back); Enter = `onPress`, then "in squad" /
"not in squad" when it changed. Enter on a member who can't be picked, or Up/Down in the row, =
an injected Up, which the movie answers with guierror. Stop 2: squad totals, Examine Squad, Accept
Squad ("unavailable" until the squad is complete). Examine replaces the screen with Shepard's and
the chosen members' bars plus the totals, and Close Examine.
