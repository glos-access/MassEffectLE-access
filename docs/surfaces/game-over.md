# Death screen (game over)

Recipe: `src/le1/navigator/recipes/shell.cpp` (`kGameOverRecipe`).

- Shepard dies → `MassEffectGuiManager` shows panel with handler `SFXGame.BioSFHandler_GameOver`
  (`nHandlerID` 22), movie `GUI_SF_GameOver.GameOver`.
- Movie script: `reference/extracted/as/GUI_SF_GameOver.GameOver/scripts/frame_1/DoAction.as`.
- On first frame the movie sends `InitializeGameOver` (cmd 1) → `SetupGameOver` →
  `SetGameOverString` fills `{GameOver,PCGameOver}.deathButtons.GameOverMsg` with
  `m_srGameOverString` (TLK 157152, "CRITICAL MISSION FAILURE").
- `_root` frame 1 = gamepad layout (`GameOver`: A/X/B legend `textBoxCross`/`textBoxLoad`/
  `textBoxCircle`, TLK 157151 Resume / 157150 Load / 157149 Exit), frame 2 = PC layout
  (`PCGameOver`), chosen by `RefreshButtonHelp(bUsingGamepad)`.
- PC buttons `PCGameOver.deathButtons.btnGroup.{resumeLast,showLoad,exitTo}`, one
  `com.PCActionButtonManager` (`buttonManager`). Labels are static text inside unnamed child
  clips: TLK 174530 "Resume Last Save", 174531 "Show Load Screen", 174529 "Exit to Main Menu".
- Press functions (root): `resumeOnPress` → cmd 3 `LoadLastSave`, `loadOnPress` → cmd 5
  `ShowLoadScreen` (opens the `Load` panel in `SAVELOAD_GUI_GAMEOVER` mode), `exitOnPress` → cmd 4
  `GoToMainMenu`. The handler plays `GameOverResume` / `GameOverLoadScreen` / `GameOverMainMenu`.
  Resume with no save found → `OnSaveGameNotFound` message box, then main menu.
- Resume disables the panel's input (`SetInputDisabled`) while loading — the probe skips it then.
- The key listener only handles XInput A/B/X; any other key plays `guierror`.

Recipe: three buttons; the title is the screen name. Focus write-back hovers the button through
its own `onRollOver` / `onRollOut` (highlight + `PCMouseHover`); Enter calls the root press
function. Edges inject the arrow so the movie answers with `guierror`.
