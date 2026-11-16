# Achievements

Recipe: `src/le1/navigator/recipes/achievements.cpp`. Opened from the main menu (its Achievements
entry); closing re-creates the main menu panel with `nSelectedEntry = MM_ENTRY_ACHIEVEMENTS`.

## Movie and handler

- Movie `PC_Achievement` (package `GUI_SF_Achievement`; console `Achievement`), script
  `reference/extracted/as/PC_Achievement/scripts/frame_1/DoAction.as`. Title `$134502`.
- Handler `BioSFHandler_Achievement` (id 18). Events: CloseAchievement 1, Initialize 2 (on the
  movie's first frame: `setGlobalVars`, `PopulateAchievementItemList`, layout), NextItem 3,
  PrevItem 4, UpdateItemList 5.
- Data: `m_lstAchievements` (0x9C, `array<BioGamerProfile.AchievementInfo>`: `sIcon`,
  `nAchievementID`, `srTitle`, `srIncomplete`, `srComplete`, `nIconRef`, `bEarned`; 40 bytes, SDK
  layout matches live) from `BioGamerProfile.GetAllAchievementInfo`.
- `contentHold.createList(N)`, then `contentHold.PopulateAchievementItem(i, icon, bEarned, srTitle,
  srText, sIcon)` per medal, `srText` = srComplete when earned, else srIncomplete. Achievement i
  lands on carousel element (i + 3) mod N; `inventorySlider.slotIndexArray[inventorySlider.activeSlot]`
  is the centred element, whose name and text fill `nameText` / `informationText`
  (`honorSlideComplete`). Earned medals are lit (`honorMC` frame 1, else 2).
- Keys (`keyListener.onKeyDown`): Left / PageUp = `honorSlideRight` (previous), Right / PageDown =
  `honorSlideLeft` (next), both with `AchievementsScroll`, wrapping; Esc / B = `InGameGuiExit` +
  `CloseAchievements`; anything else `guierror`. Exit button: `ExitGui` (same as Esc).

## Recipe

One list in the handler's order: title, "earned" / "not earned", the shown text. Focus write-back
replays Left / Right (the shorter way round the carousel) so the vanilla sound plays and the centred
medal is the focused one; the start is the centred medal. A Back button calls `ExitGui`.

**verify** live: the element mapping (the first focused medal is the first one shown), that the
injected arrows reach the movie's Key listener.
