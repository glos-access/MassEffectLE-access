#pragma once

#include <string>

// Audio-description player: plays a clip's narration (made by the AD service from the capture of
// that clip, tools/build_ad.py) on its own WASAPI stream, kept in sync with the game clock the
// trigger hands it (src/game/audio_description_impl.inl).
//
// The stream gets its own audio session, so the game's sessions can be lowered under the narration
// without lowering the narration itself. Ducking is optional (LE1Access.ini, [AudioDescription]
// Ducking=0|1): it only acts while a passage is actually speaking, and the game's level is always
// put back, also after a crash (the saved level is restored at the next start).
//
// Thread-safe; the audio runs on a thread of its own.

namespace AdPlayer {

struct Settings {
    bool enabled = true;
    bool ducking = true;
    float duckLevel = 0.5f;  // the game's level while a passage speaks, 0..1
    float volume = 1.0f;     // narration level, 0..2
};

void Init();
void Shutdown();
const Settings& Current();

/// Start `<asi dir>/LE1Access/AD/<clip>.wav` from its beginning. False if missing or disabled.
bool Start(const std::string& clip);
void Stop();
bool Playing();

/// Where the scene is now, in seconds since the clip's first frame, by the game's clock. The
/// player follows it: a stalled clock (pause, a loading hitch) holds the narration, a jump moves it.
void Sync(double sceneSeconds);

} // namespace AdPlayer
