# Loading screen

Code: `src/engine/game/loading_impl.inl` (in the SDK translation unit, hooked from `plugin.cpp`).

## What a sighted player sees

No tips. A Bink loading movie (`SFXLoadMovieManager.DefaultLoadingMovie` = `GLO_Relay_LOAD`, levels
set others through `BioSeqAct_PlayLoadingMovie` / `SetupLoadingMovie`) with the GFx overlay
`GUI_SF_LoadScreenToolTips.LoadScreenToolTips` (`BIOUI.ini` `FSFXGFx_RTLevelLoadTip_Resource`) on
top. Its one function `setLoadingText(txt, bIsSubtitle)` shows either the word "Loading" (`loading`
text field) or a subtitle (`SubtitleText`). The pause wheel's tips (`BioSFHandler_BrowserWheel`
`m_TipText2DA`) are a different thing.

## Natives (Ghidra)

- `0x140cb7310` starts the loading movie: `(USFXLoadMovieManager*, FString* levelName)`, TRUE when
  started. Asks `GFullScreenMovie` (`DAT_141b9b410`) whether a movie is already playing, sets the
  overlay text, sets `PlaybackState` (0x80) = 1, plays the movie through the full-screen movie
  player. Called by `execPlayLoadingMovie` (0x140b95f50), by `UGameEngine::LoadMap` (0x1403c44d0,
  with the global manager `DAT_1417813f8`) and by 0x140aedff0.
- `0x140ce7de0` / `0x140ce8280`: `SFXGFX_RTLevelLoadTip` render-thread side. Without a subtitle it
  reads `[BIOGame.Movies] LoadScreenContinueStrref` (170447, "Loading") and calls
  `setLoadingText(text, bIsSubtitle)`.
- `execIsLoadingMoviePlaying` (0x140b960c0) = `PlaybackState == 1`.

The game thread is blocked inside `LoadMap` while the movie plays: no `GameViewportClient.Tick`, no
`ProcessEvent`. So the start can only be seen off the game thread; the end from the first ticks
after.

**Never hook 0x140cb7310.** With a pass-through detour on it (the stub's `routeHook`, handler
cleared, nothing but forwarding the one argument) the loading movie played without its sound;
taking the hook out brought the sound back (A/B tested live, 2026-11-16; cause not found).

## What the mod does

- A watcher thread (`Loading::Init`, stopped in `le1a_core_stop`) polls every 50 ms the
  `PlaybackState` (byte, 0x80) of the live `SFXLoadMovieManager` instances, which the tick re-finds
  in GObjects every 2 s (newest first, at most 4, each re-checked through its GObjects slot before a
  read). When one reads 1, it speaks TLK 170447 "Loading" (read on the game thread beforehand)
  once per load.
- Tick: once `PlaybackState` is no longer 1 and a player pawn exists, speak the title of the area map
  the player stands in: `World::CurrentAreaMap` (the movie, e.g. `MapPRO02`) → the row of
  `BIOG_2DA_AreaMap_X.AreaMap_AreaMap` whose `Label` is that name → its `Title` strref (the area
  map's title and the save slot's area name). No pawn within 20 s (quit to the main menu): nothing.
- Log lines: `Loading: movie started`, `Loading: AreaMap 2DA columns Label N, Title N`,
  `Loading: area map <movie>, title strref <n>`, `Loading: done after N ms, area '<title>'`.

**verify** live: that every load (travel, save load, galaxy map landing) is seen by the watcher
(the global manager `LoadMap` uses is among the instances found); that
the 2DA's `Label` is a column (else the row name is used); areas without an area map say nothing.
