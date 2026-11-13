# Skill game (decryption / electronics bypass)

Recipes: `src/navigator/recipes/skill_game.cpp` (`kSkillGameRecipe`, `kSkillGameResultRecipe`).

- Opened by using a locked container / door / console (`BioSeqAct_SkillGame`, or an
  `BioArtPlaceable`'s use) → panel tag `SkillGame`, handler `SFXGame.BioSkillGame_PCHandler`
  (id 30), movie `GUI_SF_SkillGame.PCMiniGame` (BIOUI.ini). The console `MiniGame` movie (press
  the shown button) is not used on PC.
- Script: `reference/extracted/as/GUI_SF_SkillGame.PCMiniGame/scripts/frame_1/DoAction.as`;
  handlers `reference/extracted/script/SFXGame/BioSkillGame_{Handler,PCHandler}.uc`, config
  `BioSkillGame.uc`.
- Type (`m_nSkillGameType`): 0 decryption ("Override", TLK 166514-166519), 1 electronics
  ("Bypass", TLK 166520-166525): success / failure / during / manual / Cancel / "… using %d
  omni-gel".

## Movie state

| What | Path |
|---|---|
| phase | `nGameState`: 0 GAME_START (pre-game box), 1 GAME_PLAYING, 2 GAME_END |
| title | `decryptTxt.text`, baked TLK 168968 "DECRYPTING" (shown in every phase) |
| pre-game box | `MiniTitle` (`mcIntro`), fades out on a press |
| buttons | `preGameButton{A,B,X}` = `MiniTitle.{manual,override,cancel}`; labels `preGameButton{A,B,X}Text.text` |
| button manager | `buttonManager` (`com.PCActionButtonManager`): elements 0 A, 1 B, 2 X; `aElements.N.visible/.enabled`; `nElementHighlighted` (-1 = none) |
| omni-gel option | X hidden when `_bDoNotUseSalvage` (not enough omni-gel / script says so); A hidden when `_bSuppressSkillGameOption` |
| timer | `decryptWindow.decryptMC.timerMC.timer.text` (`TimeLeft`), 15 s (`nMaxGameTime`) |
| result | `TextMC.AnimationMC.textBox.text` = `gameTextSuccess` / `gameTextFail`; `nPlayerWin` |

## Flow

- Pre-game: A "Begin manual bypass" → `PreGameButtonAOnPress` (SkillGamePreGameButton sound,
  fscommand StartGame, state 1). B "Cancel" (also Esc) → `CancelGame`. X "Bypass using N omni-gel"
  → `EndGame` (script spends the omni-gel; "Low omni-gel" message box 159232 / 159238 if short).
- Keys in GAME_START: Up/Down = `buttonManager.moveTabbedElement(∓1)` (wraps, skips hidden, hover
  sound MainMenuChangeOption), Enter = press the tabbed button (first Enter with nothing tabbed only
  tabs A), Esc = Cancel.
- Playing (the "frogger" rings): the player arrow starts on the outer ring (index 5 of
  `nDistancesFromCenter` = 0,78,109,144,180,216) at angle π/2. Up = `MovePlayerRing(-1)` one ring
  inward (sound StoreBuyItem), Down = outward (StoreSellItem), Left/Right hold = rotate (velocity
  ±1 while held). Four rings of moving blockers (`mcDecrypt.Block<ring>-<n>`, all on a ring share
  one angular velocity) — a touch sends the arrow back to the start (CinematicSkipError sound);
  static barriers (`mcDecrypt.StaticBlock<ring>-<n>`) just stop movement. Reaching index 0
  (centre) wins (SkillGameGameSuccess); the clock reaching 0 loses (SkillGameGameFailure).
- End: `StartEndSequence` shows the result text, its animation ends in fscommand
  EndGameFromEndFrame → script succeeds / fails the placeable, the panel closes.

## Recipe

Pre-game box: the title is the screen name, then the visible buttons in on-screen order; focus
moves are replayed as Down/Up (GameList over `nElementHighlighted`: the hover sound plays), Enter
calls the button's own press. GAME_PLAYING: no recipe, the navigator detaches and the keys reach
the movie (the accessible game itself is still to be designed). GAME_END: the result text is read
once.
