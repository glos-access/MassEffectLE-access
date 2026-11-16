# Character record (level up) and specialization

Recipes: `src/le1/navigator/recipes/character_record.cpp` (`kCharacterRecordRecipe`,
`kSpecializationRecipe`).

## Character record

- The pause wheel's Squad page → handler `SFXGame.BioSFHandler_PCCharacterRecord` (extends
  `BioSFHandler_CharacterRecord`, id 3), movie `GUI_SF_CharacterRecord.PC_CharacterRecord`. This is
  where talent points from a level up are spent.
- Script: `reference/extracted/as/GUI_SF_CharacterRecord.PC_CharacterRecord/scripts/frame_1/DoAction.as`;
  handlers `reference/extracted/script/SFXGame/BioSFHandler_{PC,}CharacterRecord.uc`; instance tree
  `reference/extracted/swfxml/GUI_SF_CharacterRecord.PC_CharacterRecord.xml` (FFDec `-swf2xml`).
- Opens on the first squad member with unspent points, else on one with a pending talent notice,
  else on Shepard (`InitializeCharacterRecord`).

### Movie state

| What | Path |
|---|---|
| talents | `lstTalentElements` (length = talent count); clip `talentHold.content0<i>` (`content00`..`content09`, `content010`..): `.InputTalentName.text`, `.bUnlocked`, `.srTalentDescription` (strref), `.sUnlockDetails` (string), `.lstRankElements.length` |
| ranks | `talentHold.content0<i>.BlockHold.rank<r>`: `.nState` (0 locked, 1 buyable, 2 bought), `.bExpands` (unlocks a power), `.srRankZoomText` (that power's name), `.srRankDescription`, `.srRankUnlockText` (strrefs) |
| movie cursor | `nSelectedTalent` (-1 after a mouse rollout), `nSelectedRank`, `bInRanks` |
| points | `nAvailablePoints`; `TalentFlasher.TalentFlasherMC.InputTalentPoints.text`; label strref 103242 "Points:" (unnamed static text) |
| undo available | `isResetActive` (points spent since the screen opened) |
| record | `InputName`, `InputDescription` (class), `InputLevel` ("Level N"), `TextHealth` + `InputCurrentHealth` / `InputMaxHealth`, `XPText` + `XPDetails` (hidden at max level), `Paragon` / `Renegade` (`._visible` only for Shepard; `.ParagonBar` / `.RenegadeBar` frame = percent + 1; `.textBox`), `InputFaceCode` |
| squad switch | `switchTeam` (`._visible` when the squad has members, PC layout); `switchTeam.subSelector1..3.switchChar.switchChar.text`; current = `CurrentSelectedChar` |
| buttons | `autoLevelBtn`, `undoBtn`, `PCToggleHelmMC` (`.textMC.textBox.text`); `ExitBtn` is art (label: strref 103236 "Back", the gamepad legend) |
| loading | `loading._visible` / `bEnterFrameOccupied` while a character switch settles (`SuspendWithPeriod`, then `CharRecEndSuspend` → `UpdateCharacter`) |

`setCharStats` also sends precision / stamina / coordination / focus, but the LE1 PC movie has no
fields for them: not shown, not read.

### Flow

- Keys (`keyListener`): Up/Down = talent (`MoveUD`, CharRecChangeTalent), Right = into the rank
  boxes / next rank, Left = back (`MoveLR`, CharRecChangeRank); A (Enter) = buy
  (`PurchaseTalentRank` → `HandleEvent(4)`, CharRecBuyRank); X = undo (`CancelCharRecChanges`, 6);
  Y = auto level (`CharRecAutoLevelup`, 3); triggers = previous / next member (8 / 2); R1 = helmet;
  B / Start / Esc = `ExitUI`. Anything refused = guierror.
- PC `ExitUI` sends `ConfirmCommitCharRecChanges` (12): the PC handler commits and closes — no
  confirmation box despite the `srCommitApply` constants. Then `ReturnToBrowser` (the wheel).
- Mouse: the row's `leftHover` and `addPoint` rollovers = `HoverOnTalent(i)` (MainMenuChangeOption);
  a rank's `onRollOver` (ignored once `bUsingKeyboard`) enters the ranks on that box; `addPoint` /
  rank / `leftHover` `onPress` = `BuyTalent` (for `nSelectedTalent`); `removePoint.onPress` =
  `RemoveTalent(i)` → `HandleEvent(10)` (`DecrementLevelUpRank`; only points spent this visit).
- Buying refused while points remain = `TalentNotAvailable` (13), which does nothing (silent).
- Squad switch: `selectChar<n>OnPress` → `SetSelectecChar` (9) → commit + `ChangeToCharacter`
  (ChangeCharacter sound); the new record arrives a few frames later.

### Recipe

Stop 1: the talent grid — one row per talent: the talent (name, "N of M", "locked"), then its rank
boxes (rank N, bought / available / locked, the power a rank unlocks). Rows share a key, so Up/Down
keep the column as the movie keeps `nSelectedRank`. Focus = the mouse rollovers above (the
highlight and the description box follow). Enter = `BuyTalent`, then "N of M, Points: P" or why not
(no points / highest rank / locked / next rank not available yet). Backspace = `removePoint.onPress`.
Space = the description box's text (unlock details + talent description; for a rank, its unlock
text + description). Stop 2: the record lines. Stop 3: the squad switch row; the build announces
the new member's summary when the record changes. Stop 4: Auto Level Up / Undo Talent Points
("unavailable" when the movie would answer guierror), Toggle Helmet, Back. Attach speaks "Squad. Name, Class, Level N. Points: P".

## Specialization

- `MassEffectGuiManager.ShowSpecializationGui` (once per career, after the specialization unlock)
  → handler `SFXGame.BioSFHandler_Specialization` (id 23), movie
  `GUI_SF_CharacterRecord.Specialization`.
- State: `specializationMC.textMC0/1.textBoxMC.textBox.text` (the two names),
  `strArrInfoBottom[0/1]` (descriptions, shown in `specializationBottomMC.storyBox.textBox`),
  `infoTextTop.text` (158582 "Select Specialization Class"), `guiSelection`, `acceptBTN`
  (`.textMC.textBox.text`, 174599).
- Keys: Up/Down toggle (`ChangeSelection`, CharacterCreateMove), Enter / A = `guiChangeStart` — final:
  fade out, then `ChooseAndCloseSpecialization` → `HandleEvent(1)`. Mouse: `textMC<i>.onPress`
  selects, `acceptBTN.onPress` = `guiChangeStart`.
- Recipe: the two options (name, "selected"; Space = description) and Accept. Focus = the option's
  `onPress` (select); Enter on an option or on Accept = `acceptBTN.onPress`, as the movie's Enter.
