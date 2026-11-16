# Dev harness — the loopback server and how to drive it

Loopback HTTP server for observing and driving the live game, sibling of the XCOM2 (8774),
RTAccess (8772) and CyberAccess (8773) harnesses; this one owns **8775**. Source: `src/engine/dev/` + `src/common/dev/`
(server, screenshot) and `src/engine/game/dev_host_impl.inl` (the engine half, compiled into the SDK
translation unit).

**Double-gated.** Compile: `-DLE1ACCESS_DEVSERVER=ON` (the justfile's `devserver` variable, ON for
the local tree; a release tree leaves it OFF and the `.asi` holds no socket code). Runtime: the
marker file `Game/ME1/Binaries/Win64/ASI/LE1Access.devserver` (optional first line = port), written
by `just arm`, removed by `just disarm`. A file rather than an env var: neither Steam nor `just run`
passes our environment to the game. The marker also switches on hot reload (`just reload`,
docs/hot-reload.md).

**Threading.** The accept thread owns the socket and never touches engine memory. Engine-facing
endpoints queue a job that `DevServer::Pump()` runs on the game thread, at the
`GameViewportClient.Tick` ProcessEvent (once per frame, menus included). `/health`, `/log`,
`/speech`, `/trace`, `/mute`, `/screenshot` and SendInput `/input` answer off-thread, so they work
while the game thread is the broken thing. A game-thread `[timeout]` means the game is not ticking
(loading screen, Bink movie, hang): check `pump-age-ms` in `/health` first.

⛔ **Shared-harness rule:** do not drive the live game while another session or the user is
testing in it. Ask first.

## Endpoints

| Endpoint | Thread | What |
|---|---|---|
| `/health` | off | core mtime (is the new build the one running? a hot-reloaded live copy keeps the build's mtime), port, `pump-age-ms`, speech mute |
| `/log?since=N&tail=N` | off | the ASI log ring (2000 lines), cursor-paged |
| `/speech?since=N` | off | everything `Speech::Speak` was handed, muted or not |
| `/status` | game | map, world, player controller (cinematic flag, cheat manager), pawn location, plot table, navigator recipe, current subtitle, conversation panel, every GUI panel with focus/modal/visible |
| `/exec?cmd=…` (or POST body) | game | `PlayerController.ConsoleCommand`: every `exec function` of `BioCheatManager`/`CheatManager` — `AT <area> [start]`, `InitPlotManagerValueByIndex`, `CauseEvent`, `StreamLevelIn`, `BioSaveGame`/`BioLoadGame`, `slomo`, ... Returns ConsoleCommand's string (often empty: exec output goes to the game log). With no player controller (a map without a PlayerStart) it goes through `GameViewportClient.ConsoleCommand` (engine commands: `open`, `exit`). `open …` turns `/nosave` on |
| `/plot?kind=bool\|int\|float&id=N[&set=V]` | game | read/write a plot variable (`BioGlobalVariableTable`); names in `reference/extracted/plotdb/le1.json` |
| `/remote?name=E` | game | `CheckActivate` every live `SeqEvent_RemoteEvent` named E (what `SeqAct_ActivateRemoteEvent` does). Says per listener fired/refused (fired = the trigger count rose: CheckActivate returned false for the arrival and it still played) with the event's gates; `&force=1` clears them (enabled, trigger count). None found = its level is not streamed in |
| `/stream[?state=S&on=1\|0]` | game | set a world streaming state exactly as `BioSeqAct_SetStreamingState` does (borrows a live op, runs its own `Activated`). Bare: every state the world's `BioTriggerStream`s declare, and the enabled ones |
| `/levels[?pkg=P&load=1\|0&visible=1\|0]` | game | the persistent world's `StreamingLevels` with their flags; with `pkg` (substring), sets `bShouldBeLoaded`/`bShouldBeVisible` on the matches and the engine streams them on its next update. No trigger volume involved, but the map's own Kismet can switch them back. Turns `/nosave` on |
| `/conversation?end=1` | game | `BioWorldInfo.EndCurrentConversation` (ends the current conversation; a chain may start the next one) |
| `/nosave[?on=1\|0]` | game | block autosaves (`BioSeqAct_AutoSave.Activated` is skipped and its Success output fired). A map opened from the menu has no career and the game crashes after autosaving there |
| `/invulnerable[?on=1\|0]` | game | `BioActorBehavior.MakeInvulnerable` on the player's Mako (when driving) and Shepard, or undo it; reports which behaviors are invulnerable. Lasts until a load; turn it off before saving |
| `/teleport?x=&y=&z=` | game | move the player's pawn there (`Actor.SetLocation`; a vehicle's rigid body too, `SetRBPosition`, velocity zeroed). `BugItGo` does not move the Mako |
| `/objects?class=X&path=Y&limit=N` | game | live objects by class-name / full-path substring, with addresses |
| `/floor?ax=&ay=&bx=&by=&z=[&n=20&up=600&down=1200]` | game | the walk planner's view along a line: the floor under each sample (height, slope, owning streaming level) and whether the pawn's box sweeps clear between them |
| `/plan?x=&y=&z=[&reach=120&wide=1]` | game | run the walk planner (`wide`: the long weighted search auto-walk falls back to)'s grid search from the player to that pawn-centre point in one frame: found / partial / failed and the route (end point in the log) |
| `/driveplan?x=&y=&z=[&fx=&fy=&fz=&reach=1500&climb=1]` | game | run the Mako drive planner (`DriveGrid`; `climb`: the steep-slope search auto-drive falls back to when walled in) in one frame from the player (or `fx/fy/fz`) to that point, with auto-drive's hazards: found / partial / failed, "walled off" when it ran out of drivable cells, the route, and every gate a live panel would open (and whether it borders the reached area). Map in `drivegrid-N.ppm`. Refused while auto-drive runs |
| `/census` | game | what the scanner sees: every census entity with kind, position, name, FSM state and an OBJECTIVE flag (map notes of the active journal task) |
| `/column?x=&y=&z=[&up=2000&down=2000]` | game | every surface on a vertical line (each trace restarts just under the last hit): roofs, arches and floors under them |
| `/gates[?range=4000]` / `/gates?x=&y=&z=` | game | the world's streaming levels (loaded / visible) and the `BioTriggerStream` volumes near the player: box, states (LIVE = the one applied now), chunks (`*` = not visible). With a point: the volume auto-walk would enter first to reach it |
| `/elevators` | game | every elevator read from its Kismet prefab (HUB elevator sequence references): in-car panel, the exterior door at each stop, the trip label at each stop; and whether the player is riding one (`bInElevator`) |
| `/flash?handler=H&path=a,b` | game | Flash `GetVariable` (as string) on the panel of handler class H (`BioSFHandler_Journal`), one line per comma-separated path; `(unavailable)` when absent |
| `/galaxy[?hover=Tag]` | game | galaxy map camera state (level, zoom, hover, ship / highlight codes) and the current level's objects with markers and plane position; `hover=Cluster07` moves the crosshair onto that object (the camera picks it next frame) |
| `/trace?watch=a,b` / `/trace?since=N` | off | record every ProcessEvent whose function name contains a or b (with the object it ran on, timestamped); `watch=` empty turns it off |
| `/input?keys=Down,Enter[&mode=graph\|game][&hold=&gap=]` | off / game | default: SendInput scancodes to the raised game window (drives everything; UE3 reads Raw Input). `mode=graph`: straight into our claims (drives only the graph UI, says claimed / not claimed). `mode=game`: the game's original window procedure, below our claims, works backgrounded (bare keys only) |
| `/mute?on=1\|0` | off | mute the mod's own speech (capture must not record it) |
| `/screenshot[?path=&foreground=0&output=N]` | off | PNG of the game's monitor via DXGI Desktop Duplication |
| `/record?out=<base>[&ffmpeg=&fps=30&vargs=]` | off | start the cutscene recorder (`src/common/dev/recorder.h`); the file name always gets the `me1le_` prefix: game frames from the `Present` hook → ffmpeg (`<base>.mkv`, H.264 lossless yuv420p), game-only audio via process loopback (`<base>.wav`), marks (`<base>.marks.tsv`). Mutes the mod's speech until stop; hides the subtitle line every frame (the player's option is never touched); every line the mod would have spoken becomes a `say …` mark. While recording, every `/trace` hit is also written as a mark |
| `/option?id=N[&set=V]` | game | read / set (in memory) a `BioGamerProfile` option; 5 = subtitles |
| `/record?mark=T` / `?stop=1` / bare | off | add a mark / stop (waits for ffmpeg, returns the summary, also saved as `<base>.txt`) / status counters |

Keys: `Up Down Left Right Home End PageUp PageDown Insert Delete Enter Esc Space Tab Backspace Comma
Period Tilde F1-F24 A-Z 0-9`, modifiers `Ctrl+ Shift+ Alt+` (a space separates too, since `+` is a
space in a query string).

## Driving it

`just arm`, launch, then `just dev-health` / `dev-status` / `dev-log [tail]` / `dev-speech [since]`
/ `dev-exec "<cmd>"` / `dev-input <keys> [graph|game]` / `dev-shot`, or `just dev '<endpoint>?<query>'`
for anything else. Recorder: `just rec-start <name>` (writes to `LE1_CAPTURE_DIR`, default
`D:/LE1Capture`, and passes our ffmpeg — the game's PATH may not have it), `rec-mark <text>`,
`rec-stop`, `rec-status`, `rec-export <name> [from] [to]`. The recipes call `$env:SystemRoot/System32/curl.exe`: the MSYS2 curl on PATH
mangles URL arguments.
