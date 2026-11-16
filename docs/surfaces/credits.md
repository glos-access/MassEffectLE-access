# Credits

Code: `CreditsTick()` in `src/le1/navigator/recipes/credits.cpp`, called every frame from
`Navigator::OnTick`. Not a graph recipe: there is nothing to navigate.

## Movie and handler

- Movie `GUI_SF_Utility.Credits` (BIOUI `Tag=Credits`, ZOrder 300); its root clip `credits` is
  class `com.bioware.masseffect.views.Credits`
  (`reference/extracted/as/gui_sf_utility.Credits/scripts/__Packages/com/bioware/masseffect/views/Credits.as`).
- Opened from the main menu (`SetFromMainMenu`), the extras menu (`SetFromAdditionalContent`) or
  Kismet's `BioSeqAct_ShowCredits` at the end of the game (world paused, `bPlayersOnly`).
- Handler `BioSFHandler_Credits` (`reference/extracted/script/SFXGame/BioSFHandler_Credits.uc`):
  `lstFlashingCredits` / `lstScrollingCredits` (`BioCreditsDetails`: `srHeading`, `srTitle`,
  `srNames`; SDK layout fine), `nCreditIndex`, fade / hold / scroll times. Events: InitializeCredits
  1, GetNextCredit 2, CreditScrollComplete 3, CreditsCancel 4 (3 and 4 close it; from the main menu
  they re-create the MainMenu panel).
- Sequence: six fading cards (`setFlashingCredit(title, names)` into
  `fadeCreditField.titleTxt/bodyTxt`; each fade-out sends GetNextCredit, the handler bumps
  `nCreditIndex`), then `addScrollingCreditSection(title, names, heading)` for every section
  (clips pushed onto `scrollSections`, all named `field`, stacked down `scrollContainer`; names split
  on "|", the TLK strings use newlines) and the container scrolls up. After the scroll, the third-party
  logos (images, no text) fade, then CreditScrollComplete.
- Keys: Esc / B = CreditsCancel. Nothing else.

## Read-along

The player chose read along over a browsable list. Each card is spoken when `nCreditIndex` changes
(once the card's text field is filled); each scrolling section is spoken as its top comes 40 px into
the 720-high stage (`scrollContainer._y + scrollSections[i]._y`), in order, none skipped. Text:
heading, title, names joined with commas, from the handler's lists (same order as the movie). The
first utterance interrupts, the rest queue. Esc is never claimed, so it ends the credits as vanilla.

**verify** live: speech keeps up with the scroll (queued speech may run behind on long sections).
