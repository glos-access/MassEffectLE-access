#pragma once

// The mod's one sound player (miniaudio's engine, third_party/miniaudio): every cue the mod plays
// that is not speech — sample cues (combat hits, the aim lock tone) and synthesized tones (the
// skill game's radar) — mixed on one output stream of its own, so they stay clear over the game.
//
// Samples: `<asi dir>/LE1Access/Sounds/<name>.wav` (the repo's assets/sounds, copied by the deploy
// target), any format miniaudio decodes; each is normalised to a set peak at load. A missing file
// is logged once and that cue stays silent. Level: LE1Access.ini [Sounds] Volume=0..200 (percent).
//
// Call from the game thread (the pools are locked, so another thread is safe, just not needed).
// Mixing runs on miniaudio's own audio thread.

namespace Sfx {

enum class Id {
    Hit,        // a shot that hurt health
    HitShield,  // a shot the shields took
    HitHead,    // a headshot
    Kill,
    AimLock,    // looped while the shot is clear (Loop)
    Count,
};

void Init();
void Shutdown();

/// Fire and forget. Overlapping plays of the same cue mix. pan: -1 left .. +1 right.
void Play(Id id, float pan = 0.0f);

/// Start (on) or stop (off) the cue as a loop. One instance: starting a running loop is a no-op.
void Loop(Id id, bool on);

// ---- synthesized tones ----

enum class Wave { Sine, Triangle, Square, Saw };

struct Tone {
    Wave wave = Wave::Sine;
    float hz = 440.0f;
    float gain = 0.3f;     // 0..1, before the master volume
    float pan = 0.0f;      // -1 left .. +1 right
    float pulseHz = 0.0f;  // 0 = steady; else the tone gates on and off this many times a second
    float duty = 0.5f;     // the "on" share of each pulse
};

/// A one-shot tone of `ms` milliseconds (soft attack and release, no click).
void Beep(const Tone& tone, int ms);

/// A held tone the owner retunes as often as it likes (every frame is fine): Set starts it or
/// changes it in place — pitch, level, pan and pulse rate glide without restarting the sound —
/// and Stop (or destruction) fades it out.
class Voice {
public:
    Voice() = default;
    ~Voice();
    Voice(const Voice&) = delete;
    Voice& operator=(const Voice&) = delete;

    void Set(const Tone& tone);
    void Stop();
    bool Playing() const { return slot_ >= 0; }

private:
    int slot_ = -1;
    unsigned generation_ = 0; // the player's generation the slot belongs to (a reinit frees it)
};

} // namespace Sfx
