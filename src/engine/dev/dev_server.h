#pragma once

// Dev harness: a loopback HTTP server for observing and driving the live game without eyes or
// hands on it — the LE1 sibling of the XCOM2 (8774), RTAccess (8772) and CyberAccess (8773)
// harnesses. Manual: docs/dev-harness.md.
//
// Double-gated. Compile: -DLE1ACCESS_DEVSERVER=ON (the justfile's `devserver` variable); OFF means
// none of this is built and a release .asi holds no socket code. Runtime: the marker file
// `Binaries/Win64/ASI/LE1Access.devserver` (optional first line = port), written by `just arm`.
//
// Threading: the accept thread owns the socket and never touches engine memory. Engine work is
// queued as a job that Pump() runs on the GAME thread (the viewport tick). /health, /log,
// /speech, SendInput /input and /screenshot answer off-thread, so they keep working while the
// game thread is the broken thing.

#ifdef LE1ACCESS_DEVSERVER

#include <string>
#include <vector>

namespace DevServer {

void Start(const std::string& asiDir);
/// `exiting`: process exit (loader lock, bounded wait); otherwise the accept thread is joined.
void Stop(bool exiting);

/// Game thread, once per frame: runs queued jobs and stamps the liveness clock.
void Pump();

} // namespace DevServer

// The engine half, implemented in src/engine/game/dev_host_impl.inl (the SDK translation unit).
// GAME THREAD ONLY, every function.
namespace DevHost {

/// Map, player pawn location, cinematic state, plot sanity.
std::string Status();

/// PlayerController.ConsoleCommand(cmd) — the exec functions of BioCheatManager included
/// (`AT <area> <start>`, `InitPlotManagerValueByIndex`, `CauseEvent`, `StreamLevelIn`, ...).
std::string Console(const std::string& cmd);

/// Plot variable read, or write when `set` is non-empty. kind: bool | int | float.
std::string Plot(const std::string& kind, int index, const std::string& set);

/// BioGamerProfile option `type` (5 = subtitles), after setting it to `set` when set >= 0.
/// In memory only; -1 when there is no world/profile yet.
int ProfileOption(int type, int set);
inline constexpr int kOptionSubtitles = 5;

/// Fire every live SeqEvent_RemoteEvent named `name` (case-insensitive), as
/// SeqAct_ActivateRemoteEvent would.
std::string RemoteEvent(const std::string& name, bool force = false);

/// Set a named world streaming state (as BioSeqAct_SetStreamingState does), or with an empty
/// name list every state the world's BioTriggerStreams declare plus the enabled ones.
std::string Stream(const std::string& state, bool on);

/// The world's streaming levels and their load/visibility flags; with `pkg`, set
/// bShouldBeLoaded/bShouldBeVisible (-1 = leave) on every level whose package contains it.
std::string Levels(const std::string& pkg, int load, int visible);

/// End the world's current conversation (BioWorldInfo.EndCurrentConversation).
std::string EndConversation();

/// Live objects whose class name contains `classFilter` and whose full path contains
/// `pathFilter` (both case-insensitive), at most `limit`.
std::string Objects(const std::string& classFilter, const std::string& pathFilter, int limit);

/// Write natives.tsv and types.tsv (every native function's code address, every class and struct
/// with its reflected fields) into `dir`, for the Ghidra import (tools/ghidra/README.md).
std::string DumpReflection(const std::string& dir);

/// Read Flash variables (GetVariable, as strings) on the panel whose handler class contains
/// `handler`: one "path = value" line per comma-separated path, "(unavailable)" when absent.
std::string Flash(const std::string& handler, const std::string& paths);

/// ProcessEvent trace: record every call whose function name contains one of the watched
/// substrings (case-insensitive). Empty list = off. Read back with TraceSince.
void SetTraceWatch(const std::vector<std::string>& substrings);
std::string TraceWatchList();

/// Called from the ProcessEvent hook for every event. Cheap when no watch is set.
void ObserveEvent(void* object, void* function);

/// Called from the ProcessEvent hook before the original: true = skip the event. Used for the
/// theater's no-save switch: a map opened from the main menu has no career, and the game crashes
/// a few seconds after autosaving there (seen twice, 2026-11-14).
bool BlockEvent(void* object, void* function);

/// The no-save switch: blocks BioSeqAct_AutoSave. Turned on by the theater calls themselves
/// (/exec open, /levels with a package); -1 = just report.
std::string NoSave(int on);

/// Cheat for testing a fight: MakeInvulnerable on the player's vehicle and Shepard (1), undo (0),
/// report (-1).
std::string Invulnerable(int on);

/// Move the player's pawn (the vehicle when driving) to a point: Actor.SetLocation, velocity zeroed.
std::string Teleport(float x, float y, float z);

/// Called from the ProcessEvent hook after every event: while recording, hides the subtitle
/// line right after the conversation panel's per-frame Update puts it up.
void AfterEvent(void* object, void* function);

} // namespace DevHost

// Trace ring shared by the two halves (dev_server.cpp owns it; the host appends to it).
namespace DevServer {
void RecordTrace(const std::string& line);
}

#endif // LE1ACCESS_DEVSERVER
