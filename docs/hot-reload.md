# Hot reload — the stub and the core

LE1Access ships as two modules in `Game/ME1/Binaries/Win64/ASI/`, for everyone:

| File | Target | What |
|---|---|---|
| `LE1Access.asi` | `LE1AccessStub` (`src/engine/stub/stub.cpp`) | What LEBinkProxy loads. No mod logic: owns the `ProcessEvent` and `ProcessInternal` hooks, loads the core, swaps it on a rebuild. Imports only `KERNEL32.dll`. |
| `LE1Access.core.dll` | `LE1Access` (everything else) | The mod. Exports `le1a_core_start` / `le1a_core_stop`; its `DllMain` does nothing. A `.dll`, never `.asi`, so the proxy does not load it on its own. |

The whole contract between them is `src/engine/stub/stub_api.h` (bump `Stub::kApiVersion` when it
changes shape). Same model as Stellaris' `version.dll` stub (`E:/Games/modding/Stellaris`,
`docs/dev/loading-proxy.md`), itself after FactorioAccess.

## Dev loop

1. `just arm` once (the dev-harness marker `LE1Access.devserver` also switches reload on), then
   `just go`.
2. Edit, then `just reload`: builds, copies `LE1Access.core.dll` (+ PDB) into the ASI folder and
   waits for the stub to log `reload took N ms`. You hear "Loaded" again when the new core is up.
3. A change to the stub itself (`src/engine/stub/`) needs a restart: `just reload` warns, `just go` does it.

`just stublog` prints `LE1Access.stub.log` (truncated per launch): every core load, reload, abort.
The core keeps appending to `LE1Access.log` across reloads.

Without the marker (every player) the stub loads `LE1Access.core.dll` in place and starts no
watcher: nothing is copied or polled.

## What the stub does on a reload

With the marker it loads a **copy**, `LE1Access.core.live-<pid>-<gen>.dll`, so the build can
overwrite `LE1Access.core.dll`, and polls the original every 500 ms. Once it has changed and
stayed unchanged for one more look:

1. Stops routing `ProcessEvent` and `ProcessInternal` to the core (calls go straight to the game) and waits until no
   call is inside the core any more (`gInCore`, counted around every routed call, nested ones
   included). A harness job such as `/exec AT ...` can hold the game thread in one call for a
   while: after 30 s the reload is **aborted** and the old core keeps running.
2. `le1a_core_stop(false)`, below.
3. `FreeLibrary` + delete the copy (unless the core asked to stay mapped), copy the new build to
   the next generation's file, `LoadLibrary`, `le1a_core_start`.

Live copies left by a crash are swept at the next start.

## What `le1a_core_stop` must leave behind: nothing that calls into the core

The game reaches the core five ways; each must be gone before the unload.

- **ProcessEvent** — the stub's hook; the stub drains it (above).
- **ProcessInternal** (every UnrealScript function body: the combat cues, `/trace` of script
  calls) — also the stub's hook, on the same `gInCore` count. Added in API version 3: a stub
  older than the core makes the core refuse to start, so a stub change needs a game restart.
- **The window procedure subclass** (`InputArbiter`) — restored by `InputArbiter::Shutdown`. If
  someone subclassed on top of us it cannot be removed: the core reports "stay mapped".
- **The recorder's Present hooks** (dev builds) — owned by the stub (`Api::routeHook`) like
  ProcessEvent, on the same `gInCore` count; `Recorder::Shutdown` only finishes a running
  recording. Never `UninstallHook` anything while the game runs: LEBinkProxy (2.0.0.17) takes any
  jump at the target for its own hook chain and calls through it, and the Steam and EA overlays
  jump from Present. The first reload with the recorder's hooks in died that way (2026-11-14,
  execute at 0 under `UninstallHook`). Added in API version 4.
- **The crash handler** (VEH) — `CrashLog::Uninstall`.

Calls already inside the window procedure or Present hold a `CoreCalls::Scope`
(`src/common/core_calls.h`); stop waits up to 5 s for them, else the core stays mapped (harmless: its
hooks are gone, the new core installs its own).

Then every thread the core started is joined: the dev server's accept thread (`DevServer::Stop`;
a reload joins it fully, process exit keeps the bounded loader-lock wait), the AD player's WASAPI
thread (`AdPlayer::Shutdown`, which also undoes its ducking), the sound effects' WASAPI thread
(`Sfx::Shutdown`), Prism (`Speech::Shutdown`).

**Rule for new code:** any new hook, callback, window procedure or thread in the core needs its
teardown in `le1a_core_stop`; anything the game can call into outside `ProcessEvent` holds a
`CoreCalls::Scope` for its whole body.

## Known issue: the old copy stays mapped

First live reload (2026-11-13, 718 ms): generation 0 reported itself freeable and the stub
`FreeLibrary`'d it, yet `LE1Access.core.live-<pid>-0.dll` stayed loaded (and its file
undeletable): something else holds a reference. Not our code (no `GetModuleHandleEx` without
`UNCHANGED_REFCOUNT`, no system callback registrations) and not Prism's module lookup. Harmless as
far as known (mapped code cannot fault), but each reload leaks ~1.9 MB, and if the holder is a live
thread or callback, old code still runs. Next step: list the live threads' frames in the old
copy's range (the `frida` skill) to find the holder. Dev-only: players never reload.

## State across a reload

A new core starts fresh. Values that must survive go in `Stub::Persist` (today: the `/mute`
flag). Everything else is rebuilt from the game: `GameUI` finds the GUI manager from the next
event on it and reads `m_lstPanels` every tick, so the navigator is back within a frame or two.
Lost: the line being spoken, a subtitle or AD clip in progress, the navigator's cursor.
