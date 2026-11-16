# Porting to Mass Effect 2 LE (LE2Access)

Status: exploration done (2026-11-16), no code changed yet. This is the map of what carries over, what
breaks and in which order to bring ME2 up.

## Verdict

The engine layer ports. ME2 LE is the same UE3 build family, and our way of reaching the game
(pattern-scanned `ProcessEvent`/`ProcessInternal`, classes and functions by name, `FIELD_GET` from live
reflection) never relied on an ME1 address. The UI is the same `BioSFManager` / `BioSFPanel` /
`BioSFHandler_*` Scaleform model, so the navigator + recipe design carries over unchanged. The work is
ME1 *content*: recipes, combat, galaxy map, HUD feed, vocab, and ME2's new systems.

Of 31.2k lines in `src/` + tooling:

| Category | Lines | Examples |
|---|---|---|
| Game-neutral, reuse as-is | ~10.2k | Graph kernel, input arbiter, navigator core + `flash_util.h`, speech, sfx, log/crash, `ad_player`, settings, navgrid/drivegrid, recorder/screen capture, LELAccess (launcher is shared by all three games) |
| Build/tooling, rename only | ~1.4k | CMake, justfile, packaging, `sdk_layout_audit.py`, Ghidra script |
| UE3/LE-generic, needs a game switch | ~8.6k | stub, `plugin.cpp`, `fields_impl`, `game_ui_impl`, reflection dump, dev host/server, `world_impl` (~30% ME1 content), loading, scanner, autowalk |
| ME1 content | ~10.9k | 25 recipes (5.8k), combat, squad command, galaxy, Mako autodrive, hud_feed, LE1CP settings, vocab, AD tables |

## Engine layer (verified against the ME2 memory dump)

- **Hooks.** Every LE2 pattern in `LEASIMods/Shared-ASI/Common.h` matches exactly once in the decrypted
  dump: `ProcessEvent` (shared pattern, RVA `0xD8D50`), `ProcessInternal` (LE2 pattern, RVA `0xD9090`),
  Exec, FName ctor, GWorld, appMalloc/Free/Realloc. GNatives is not used by us.
- **GNames / GObjects** are fixed RVAs in `LE2-SDK/SdkInitializer.h` (`0x1668A10`, `0x173CC48`); both
  hold valid data in the dump (100,258 objects). Name-entry format identical to LE1.
- **Core layout.** UObject/UField and UStruct up to `Script` match LE1. `UStruct` is 8 bytes shorter, so
  UFunction members shift −8 (`FunctionFlags 0xD0`, `iNative 0xD4`, `ParmsSize 0xE2`, `Func 0xF0`;
  the LE2 SDK has these right). The UProperty fields we read are identical (`ArrayDim 0x70`,
  `ElementSize 0x74`, `PropertyFlags 0x78`, `Offset 0x94`).
- **LE2 SDK gaps.**
  - `UProperty`, its subclasses and `UScriptStruct` are opaque (`UnknownData`), so `fields_impl.inl`,
    `reflection_dump_impl.inl` and `mod_settings_impl.inl` need hand-written definitions (LE1 member
    layout).
  - Function bodies live in `*_functions.cpp`, which `SdkHeaders.h` leaves commented out. Linking needs
    `SDK_HEADERS/Core_functions.cpp` (3 symbols: `GObjObjects`, `GetFullName`, `IsA`); we never call
    the other generated wrappers anyway.
- **Layout drift is real here too.** 708 of 35,018 fields compile to a different offset (405
  class/struct, 303 `*_Parms`). The worst are `USFXSFHandler_PowerWheel` (85), `ASFXVehicleHover` (61)
  and `ASVehicle` (42). Same rule as LE1: `FIELD_GET`, never pass a mis-laid-out `*_Parms`.
  `sdk_layout_audit.py` needs three changes:
  - a game parameter;
  - skipping commented `//#include` lines;
  - linking `Core_functions.cpp`.

  It also needs a live `types-le2.tsv` from `/reflect`.
- **UI manager.**
  - LE2's `BioSFManager` has **no `m_lstModalStack`**, so the `modal` flag in `game_ui_impl.inl`
    (~:149) needs another source.
  - `m_FocusPanel` is at `0x108`.
  - `BioSFPanel` fields sit 4 bytes later (`ScriptHandlers 0xA4`, per the SDK; live offsets still to
    verify).
- **Loader.**
  - LEBinkProxy supports LE2: it detects the game by exe name and loads `Game\ME2\Binaries\Win64\ASI\*.asi`
    (the folder exists, empty).
  - ME2's `bink2w64.dll` is still vanilla. The installer needs ME2 folder, exe and process names; the
    pinned proxy commit and hash stay the same.
  - The stub must declare `SPI_GAME_LE2`.
- **Prism, miniaudio:** no game coupling.

## UI surfaces (`reference/extracted-le2/ui_inventory.md`)

`coalesced/BIOUI.ini [Engine.BioSFManager] HandlerLibrary=(Tag, HandlerClass, PanelResource)` is the
authoritative tag → handler → movie map (no DLC overrides it). 59 unique movies.

AS → UnrealScript:
1. **fscommand.** Same `UnrealMessages.as` → `HandleEvent(n)` convention as LE1. IDs 1–34 are
   unchanged. New: PCPauseMenu=35, PCDesignerUI=37, ChoiceGUI=38, SniperOverlay=39; `CloseMenu` = chr 11.
2. **`ExternalInterface.call("Name")`** calls the handler's UnrealScript function of that name. It is
   much more common in ME2, and the only channel on ME2-new screens. These calls are named UFunctions
   going through ProcessEvent, so they can be hooked by name.

| LE1 recipe / handler | LE2 counterpart | Notes |
|---|---|---|
| Main menu, splash, new character, options, message box, game over, credits, achievements (Honors), journal, codex, party select, specialization, conversation, intro text | same `BioSFHandler_PC*` name | Port first; mostly re-target IDs/TLK |
| Pause menu (BrowserWheel) | `BioSFHandler_PCPauseMenu` (MenuBrowser) | |
| Character record | `BioSFHandler_PCCharacterRecord2` | Different screen: squad power level-up |
| Save / Load | `SFXSFHandler_PCSave` / `PCLoad` | ME2-style, ExternalInterface |
| Area map | `SFXSFHandler_PCAreaMap` (+`Ex`) | Hub maps |
| HUD feed | `SFXSFHandler_PCHUD` + `BioSFHandler_PCDesignerUI` | `ShowMessage` (862 Kismet uses), `ShowHint` (109), designer timers/counters |
| Squad command | `SFXSFHandler_PCPowerWheel` | Heavily drifted layout; call by name |
| Skill game (ME1 frogger) | `BioSkillGame_Bypass_PCHandler`, `BioSkillGame_Decryption_PCHandler` | New minigame designs |
| Shop / inventory / loot / XMods | `BioSFHandler_PCChoiceGUI` (+ `SFXGameChoiceGUIData_*`) | One recipe covers stores, weapon locker, heavy weapons, research, power retrain, Shadow Broker mail, **and** MissionComplete |
| Galaxy map | `BioSFHandler_PCGalaxyMap` + `SFXGameModeGalaxy` / `SFXGameModeOrbital` | Free-flying Normandy, fuel, probes, planet scanning: new design |
| — | `SFXSFHandler_PCPersonalization` | Armour locker (new) |
| — | `SFXSFHandler_PCEANetworking`, `SFXSFHandler_PRCShop` | Cerberus Network login/store at start |
| — | `BioSFHandler_SniperOverlay` | Scripted sniper sections |
| Subtitles, load tips, saving spinner | **native** `FSFXGFx_RT*` (render thread) | No UnrealScript: need a native hook (find in Ghidra) |
| LE1CP mod settings | none | ME2 has no community-patch settings menu |

## Gameplay layer

- **51 of 90 function names** we call exist with the same full name: the Flash bridge, Tick/PlayerTick,
  Trace, the conversation functions, GetGlobalVariables, SkipCinematic, CommandMenu. `Engine.Bio2DA.*`
  moves to `SFXGame.Bio2DA.*`.
- **Missing in LE2, need ME2 replacements:**
  - `SFXGameModeDefault.TapAction` and `ToggleCrouch`; ME2 has `Used`, `UseAbility`, `TryUsePower`, ….
  - `BioActorBehavior` IsCombatSelectable / IsExploreSelectable / GetTargetable / invulnerability.
  - `PushOffCover`, `BioGamerProfile`, `BioItem`, `BioWeapon(Ranged)` (→ `SFXWeapon`).
  - Mako classes (→ `SFXVehicleHover` + `SFXGameModeVehicle`, the Hammerhead).
  - `AutoSave`, `ShowIntroText`.
- **Same name in LE2:** BioPawn, BioPlayerController, BioWorldInfo, BioConversation, BioSubtitles,
  SFXLoadMovieManager, SFXPlayerCamera, the SFXGameMode* classes we use.
- **TLK.** None of our ~90 string IDs carry over. ME2 strings are standalone `.tlk` files
  (`reference/extracted-le2/tlk/`, 76,400 strings).
- **Raw offset to remove:** `galaxy_impl.inl:87` (`+0x270`).

ME2-only systems to design (not just port):
- **Conversation interrupts:** timed Paragon/Renegade prompts (`SelectParagonInterrupt` /
  `SelectRenegadeInterrupt`). Must be announced and actionable without sight. Top priority, since it is
  in every cinematic.
- **Cover-based combat:** cover detection and announcements, thermal clips/ammo, heavy weapons,
  regenerating health (no health bar, only screen effects: needs an audio cue).
- **Planet scanning and probing:** a continuous search over a surface, with a resource "spike" signal.
  An audio-tone design like the aim tone.
- **Galaxy map:** you fly the Normandy freely; fuel, mass relays, anomalies.
- **Hacking minigames:** Bypass (circuit matching) and Decryption (code matching).
- **ME1 save import:** in character creation.
- **Normandy hub:** deck elevator, terminals (private terminal, research), squad loyalty conversations.
- **Hammerhead** (Overlord/Firewalker DLC): reuse the autodrive / DriveGrid planner; it hovers and
  jumps.

## Code structure

**Done (2026-11-16): pure move, no behaviour change.**
- `src/` is now `common/` (no game content), `engine/` (UE3/LE layer, built per game against its SDK),
  `le1/` (ME1 content) and `launcher/`.
- Includes are root-relative, and each game target puts `common`, `engine` and its game folder on the
  include path. A per-game header with the same name (`vocab.h`, `settings.h`, `navigator/recipes.h`)
  therefore resolves to that game's copy, and `src/le2/` can supply its own.

Seams still to cut, where shared code reaches into `le1/`:

| Shared file | Includes from `le1/` | Fix during the port |
|---|---|---|
| `common/navigator/navigator.cpp` | `navigator/recipes.h` (the `kRecipes` probe order lives in navigator.cpp) | move the recipe list into the game folder |
| `common/navigator/navigator.cpp`, `common/scanner/{scanner,autowalk}.cpp` | `vocab.h` | split vocab: generic words → `common/vocab_common.h`, game words stay per game |
| `common/scanner/{scanner,autowalk}.cpp`, `engine/dev/dev_server.cpp` | `scanner/autodrive.h` (Mako) | a vehicle hook interface; LE2 Hammerhead implements it or stubs it |
| `common/scanner/scanner.cpp` | `mod_keys.h` | generic key machinery to `common/`, action table per game |
| `common/{sfx,ad_player}.cpp` | `settings.h` | generic settings registry to `common/`, `Id` table per game |
| `engine/dev/dev_server.cpp` | `game/galaxy.h` | per-game endpoint registration |
| `engine/game/world_impl.inl` | (none, but ~30% is ME1 content: Mako, cure puzzle, ME1 hazards) | split ME1 parts into `le1/game/` |

Remaining plan, one repo with shared code and per-game content:
- **CMake game switch** `LEA_GAME=LE1|LE2` drives:
  - `GAMELE1`/`GAMELE2`, `SPI_GAME_LE*` and the SDK path;
  - the output names (`LE1Access` / `LE2Access`) and the ASI folder;
  - the dev port (8775 → e.g. 8776 for LE2, so both can run builds side by side).
- `src/le2/` beside `src/le1/` (its own `game/plugin.cpp` SDK TU, recipes, vocab, settings table),
  after the seams above are cut.
- **justfile:** a `game` variable; `MassEffect2` process names; `Game/ME2/...` paths.
- **Launch:** starting `Game\Launcher\MassEffectLauncher.exe -game 2 -autoterminate` directly works
  (verified 2026-11-16: ME2 started with Steam running). It needs no Steam launch options; `just run`
  now launches LE1 the same way with `-game 1`.

Do the split **after the ME1 playthrough is finished**, so `main` stays stable while it is in use.

## Order of work

1. **Skeleton:**
   - game switch;
   - the LE2 SDK translation unit plus hand-written UProperty types and `Core_functions.cpp`;
   - stub with `SPI_GAME_LE2`;
   - deploy to the ME2 ASI folder;
   - install LEBinkProxy for ME2;
   - first goal: the mod speaks at the main menu.
2. **Introspection:** dev server on LE2, then:
   - `/reflect` → `reference/ghidra-le2/types.tsv`, `natives.tsv`;
   - generalise `Le1ReflectionApply.java` (its RVAs → per game);
   - run it on `/MassEffect2.exe`;
   - `sdk-audit` for LE2.
3. **Shell:** splash, Cerberus Network popups, main menu, new character (incl. ME1 import), options,
   message box, save/load, pause menu, game over.
4. **Story path:** conversation and interrupts, subtitles (native hook), loading screens, intro text.
5. **Exploration:** use action, scanner, auto-walk, area map, HUD feed (ShowMessage/hint/DesignerUI).
6. **Combat:** power wheel, cover, auto-aim, ammo and health cues.
7. **Normandy and meta:** ChoiceGUI (stores, research, locker, mission complete), squad record,
   specialization, party select, personalization, journal, codex, achievements.
8. **Galaxy map and planet scanning.**
9. **Minigames:** Bypass, Decryption.
10. **DLC:** Hammerhead, Lair of the Shadow Broker, Arrival, Kasumi, Zaeed.
11. **Audio description:** cutscene pipeline per game; `tools/*.py` take LE2 paths.
12. **Packaging:** `LE2Access` zip, installer for ME2.

## Done so far (2026-11-16)

- **Memory dump.** ME2 dumped from memory with `reference/tools/dump_image.ps1 MassEffect2
  reference/extracted-le2/game/dump/MassEffect2_mem.exe`. It is decrypted: `.text` entropy 6.50 vs
  8.00 on disk, with 8,653 function prologues.
- **Ghidra.**
  - Imported as `/MassEffect2.exe` in the MassEffectLegendaryEdition project.
  - Loader: PE (don't pass a language on import, or you get Raw Binary).
  - Rebased to `0x140000000` with `RebaseTo140.java`, now copied to `~/ghidra_scripts`.
  - Auto-analysed: 57,348 functions.
  - `UObject::ProcessEvent` (`0x1400D8D50`) and `UObject::ProcessInternal` (`0x1400D9090`) are named.
- **Data extraction.** LexDump is game-selectable (`LEXDUMP_GAME=LE2`), and the full ME2 extraction is in
  `reference/extracted-le2/`:
  - 59 unique SWFs, decompiled AS (4,059 files);
  - 22,835 script classes;
  - 60 TLK tables;
  - coalesced files;
  - 1,388 conversations (452 with a reply wheel);
  - interp, movies, Kismet.

  The regenerate commands are in `reference/README.md`.
