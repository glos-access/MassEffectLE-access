#pragma once

// Cutscene recorder (dev builds only): the game's own picture and the game's own sound, nothing
// else — no screen reader, no other window, no overlay on top of the game.
//
//   video  IDXGISwapChain::Present hook: the back buffer is copied to a ring of staging textures
//          and read back two frames later (no GPU stall), stamped with QPC, resampled to a constant
//          frame rate (gaps repeat the previous frame, extra frames are dropped) and piped as raw
//          frames to an ffmpeg child: H.264 lossless (-qp 0) yuv420p, the audio-description
//          service's codec, so the export only trims and muxes.
//   audio  WASAPI process loopback of this process tree (Windows 10 2004+), 48 kHz float stereo,
//          to a WAV; silence the engine does not deliver is padded from QPC so the track stays
//          aligned with the video. The mod's own speech is muted while recording.
//   marks  `<base>.marks.tsv`: seconds since the recording's t0, then free text.
//
// Both streams share one t0 (the QPC at Start), so the export muxes them with no offset.
// Manual: docs/dev-harness.md (/record), docs/cutscene-capture.md (pipeline).

#ifdef LE1ACCESS_DEVSERVER

#include <string>

namespace Recorder {

/// Every recording's file name starts with this (added when missing), so the files say which
/// game they come from once they leave this machine.
inline constexpr const char* kFilePrefix = "me1le_";

using HookInstaller = bool (*)(const char* name, void* target, void* detour, void** original);

/// Hook Present/Present1 (vtable taken from a throwaway swap chain). Call once at attach.
bool Init(HookInstaller install);

using HookRemover = bool (*)(const char* name);

/// Unload (hot reload): stop a running recording (finishing its files), then remove the Present
/// hooks. Calls already inside them are counted by CoreCalls; the caller waits those out.
void Shutdown(HookRemover remove);

struct Options {
    std::string base;    // output path without extension: <base>.mkv, .wav, .marks.tsv, .txt;
                         // the file name always gets the kFilePrefix
    std::string ffmpeg;  // ffmpeg.exe (empty: search PATH)
    int fps = 30;        // 30: the audio-description deliverable's rate, half the size of 60
    std::string videoArgs = "-c:v libx264 -preset ultrafast -qp 0 -pix_fmt yuv420p";
};

/// Start recording. Returns a one-line result ("recording ..." or "error: ...").
std::string Start(const Options& options);
/// Stop, finish the files and return the summary.
std::string Stop();
/// Append a marker at the current time.
std::string Mark(const std::string& text);
/// Counters of the running (or the last) recording.
std::string Status();
bool Active();

} // namespace Recorder

#endif // LE1ACCESS_DEVSERVER
