# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

LE1Access: a screen-reader accessibility mod for Mass Effect 1 (Legendary Edition), plus LELAccess
for the LE launcher. Native C++20 ASI plugins loaded by ME3Tweaks' LEBinkProxy, talking to the game
through the LEASIMods LE1 SDK and to screen readers through Prism. Windows x64, MSVC, static `/MT`.

## Commands

Everything goes through `just` (see `justfile`). Run it from the **PowerShell** tool, not Bash:
from the Bash sandbox CMake's Ninja generator silently skips writing `rules.ninja`. The recipes
enter the VS Developer shell themselves (`VS_INSTALL_DIR`); game path comes from `.env`
(`MELE_GAME_DIR`, see `env.example`).

| Command | What |
|---|---|
| `just build` | Configure if needed (`build/ninja`, Release, trace + dev server ON), build stub, core, launcher plugin |
| `just test` | Graph kernel tests (`GraphTests`) + `GraphKernelBoundary` include check via ctest. No game needed |
| `ctest --test-dir build/ninja -R GraphTests --output-on-failure` | One test (only two exist; the GraphTests binary runs all kernel suites) |
| `just sdk-audit` | SDK layout audit (`tools/sdk_layout_audit.py`): compiled vs documented offset of every SDK field, direct reads of mis-laid-out fields/`*_Parms` in `src/` (fails), documented vs live offsets (`reference/ghidra/types.tsv`). No game needed |
| `just go` | Kill game, build + deploy to the game's ASI folders, relaunch (launcher `-game 1 -autoterminate`) |
| `just package` | Tester zip in `dist/` (extract into the game folder): separate `build/release` tree, trace + dev server OFF, AD WAVs built, PDBs included, plus `LE1Access-install-loader.cmd` (downloads M3's LEBinkProxy from ME3TweaksCore at a pinned commit + SHA-256; bump both in `packaging/LE1Access-install-loader.ps1`) |
| `just reload` | Hot-swap a rebuilt `LE1Access.core.dll` into the running game (needs `just arm` before launch) |
| `just arm` / `disarm` | Write/remove the runtime marker that enables the dev server (port 8775) and hot reload |
| `just log` / `stublog` | Mod log / stub log (in `Game/ME1/Binaries/Win64/ASI/`) |
| `just dev-status`, `dev-log`, `dev-speech`, `dev-exec "<cmd>"`, `dev-input "Down,Enter" [graph\|game]`, `dev-shot`, `just dev '<endpoint>?<query>'` | Drive the live game via the dev harness (`docs/dev-harness.md`) |

Launch with `just run`: it starts `Game/Launcher/MassEffectLauncher.exe -game 1 -autoterminate`
directly (LEBinkProxy autoboots LE1; `-game 2` boots ME2). Running `MassEffect1.exe` itself just
exits, and `steam://run` with arguments triggers a blocking Steam prompt. Don't drive the live game
while the user or another session is testing in it.

Header deps depend on the console code page: cl prints its localized `/showIncludes` lines in that
code page, and Ninja only records deps when they match the `msvc_deps_prefix` CMake saved at
configure (UTF-8 here). The `just` recipes force UTF-8 first, so build through them. Running
cmake/ninja by hand from a code-page-866 console compiles objects with `#deps 0` (check with
`ninja -C build/ninja -t deps`), and those won't rebuild on header changes: fix with
`cmake --build build/ninja --clean-first`. Changing the compiler's language (e.g. `VSLANG`) changes
the prefix, so the build trees must be deleted and reconfigured.

## Architecture

**Source layout.**
- `src/common/`: no game or engine content (Graph, navigator, speech, sfx, input, scanner core,
  recorder).
- `src/engine/`: the UE3/LE layer (stub, `game_ui`, `fields`, `world`, reflection, dev server). It is
  the same source for every LE game, compiled against that game's SDK.
- `src/le1/`: ME1 content (the SDK TU `plugin.cpp`, recipes, combat, galaxy, Mako, HUD feed, `vocab.h`,
  settings, mod keys).
- `src/launcher/`: LELAccess.

Each game target puts `common`, `engine` and its game folder on the include path, and includes are
root-relative (`"navigator/recipe.h"`, `"game/world.h"`, never `../`). So a per-game header (`vocab.h`,
`settings.h`, `navigator/recipes.h`) resolves to that game's copy. New ME1-only code goes in
`src/le1/`; see `docs/me2-port.md` for the remaining seams.

**Three modules** (`CMakeLists.txt`):
- `LE1Access.asi` (target `LE1AccessStub`, `src/engine/stub/`) — what the proxy loads. No mod logic: owns
  the `ProcessEvent`/`ProcessInternal` hooks and loads/hot-swaps the core. Contract is
  `src/engine/stub/stub_api.h` (bump `Stub::kApiVersion` on shape changes; a stub change needs a game
  restart). State that must survive a reload goes in `Stub::Persist`.
- `LE1Access.core.dll` (target `LE1Access`) — the mod. Exports `le1a_core_start`/`le1a_core_stop`.
  **Rule:** every new hook, callback, window-proc subclass or thread needs teardown in
  `le1a_core_stop`; anything the game calls outside `ProcessEvent` holds a `CoreCalls::Scope`
  (`src/common/core_calls.h`). Details: `docs/hot-reload.md`.
- `LELAccess.asi` (`src/launcher/`) — the launcher is a standalone Scaleform GFx app; no LE SDK.

**The single SDK translation unit.** The LEASIMods/SDK headers define non-inline functions, so
only `src/le1/game/plugin.cpp` may include them (compiled `/permissive /w /bigobj`). Engine-facing code
lives in `src/engine/game/*_impl.inl` (and per-game `src/le1/game/*_impl.inl`) files that `plugin.cpp` `#include`s after the SDK; everything else
sees the game only through SDK-free interfaces with opaque pointers and STL types
(`src/engine/game/game_ui.h`, `world.h`, `command.h`). `plugin.cpp` resets `#pragma pack()` after the SDK
headers — keep that, or our structs get different layouts across TUs.

**Don't trust the SDK's compiled layout.** Its generator packs with `pack(4)`, so ~600 fields
(FQuat-holding structs such as `ASVehicle::VState` and everything after it, many `*_Parms` with an
FName after a byte) compile to a different offset than the game uses. Call functions by name
(`GameUI::Call`) rather than reading fields where you can; read fields of a mis-laid-out type through
`FIELD_GET` / `FIELD_PTR` / `FIELD_BOOL` (`src/engine/game/fields_impl.inl`, resolved from live reflection);
never pass a mis-laid-out `*_Parms` to the game; run `just sdk-audit` after touching a new SDK type.

**Threading.** `GameViewportClient.Tick` (seen in the `ProcessEvent` hook) is the once-per-frame
pump on the game thread; anything that calls ProcessEvent or reads panels must run there. GameUI
handles are valid for one tick only. The input arbiter (`src/common/input_arbiter.*`) subclasses the
window procedure, swallows *claimed* chords at message time and runs handlers later on the tick.

**Graph kernel (`src/common/Graph/`).** Engine-neutral menu/navigation core shared with the author's other
accessibility mods (XCOM2/X2Access, CyberAccess, RTAccess; spec in
`E:/Games/modding/WH40KRTAccess/docs/graph-a11y-spec.md`). STL-only by contract: no SDK, engine or
Windows headers. `tests/` compiles it standalone and `tests/CheckKernelIncludes.cmake` enforces an
allowlist of STL headers.

**Navigator + recipes (`src/common/navigator/`, recipes in `src/le1/navigator/recipes/`).** The navigator probes for the topmost ready screen,
attaches one `Recipe` (`recipe.h`) at a time, builds a graph from it every poll (immediate mode,
never cache widget reads) and owns all speech for graph screens. Each recipe maps one Scaleform
`BioSFPanel` + its `BioSFHandler_*` script object. Adding a recipe: define it in its family TU
under `recipes/`, declare it in `recipes.h`, bump `kRecipeCount`, and place it in the `kRecipes`
probe order in `navigator.cpp`. Per-screen research (handlers, Flash event ids, entry points) goes
in `docs/surfaces/<screen>.md`.

**Other subsystems** in `src/`: `speech` (Prism, thread-safe, mutable for capture), `subtitles`,
`hud_feed`, `sfx` (miniaudio, sounds in `assets/sounds`), `ad_player` (cutscene audio description
from `audio-description/`, pipeline in `docs/cutscene-capture.md` and `tools/*.py`), `scanner/`
(object scanner, nav grid, auto-walk), `settings.h` (`LE1Access.ini`, defaults written on first
read), `vocab.h` (every English string the mod itself says — the game's own TLK labels supply the
localized content), `src/engine/dev/` (dev server) + `src/common/dev/` (screenshot, cutscene recorder; compiled only with
`LE1ACCESS_DEVSERVER`).

## Design rules for UI work

- The graph navigator owns the navigation keys on every screen (arrows, Home/End, Tab, Space for
  description). Don't hand keys back to the game and follow its cursor.
- Keep vanilla feedback: act by calling the movie's own entry points / click handlers, or replay
  keys with `InputArbiter::InjectKey` (held one frame) via `GameList` in
  `src/common/navigator/recipes/flash_util.h`, so move/edge (`guierror`)/select sounds still play. Route
  edges through `Recipe::OnEdge`.
- Screen parity: expose exactly what a sighted player sees — read all on-screen text, but never
  data the game doesn't display.

## Repo conventions

- Commit directly on `main`. Other sessions may share the worktree: stage only your own hunks.
- Research material, third-party tool sources and game extractions go in the git-ignored
  `reference/` (index in `reference/README.md`; extraction via `reference/tools/LexDump` and
  `reference/tools/decompile_swf.sh`). Never in sibling folders.
- `plugin.cpp`, `CMakeLists.txt`, `dev_server.cpp` and `justfile` are CRLF: edit with the Edit tool,
  not `sed -i`/MSYS scripts (they convert to LF).
- `justfile` is matched by the user's global gitignore but tracked: `git add -f justfile`.
- `third_party/` submodules (prism v0.18.3, LEBinkProxy, LEASIMods, miniaudio 0.11.26) are
  vendored unmodified.
