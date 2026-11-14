#include "sfx.h"

#include "exit_safe_thread.h"
#include "log.h"
#include "settings.h"

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <vector>

namespace Sfx {

namespace {

constexpr std::array<const wchar_t*, size_t(Id::Count)> kFiles = {
    L"hit.wav", L"hit_shield.wav", L"hit_head.wav", L"kill.wav", L"aim_lock.wav",
};

constexpr size_t kSampleVoices = 24;
constexpr size_t kSynthVoices = 16;
constexpr float kRampSeconds = 0.005f; // tone attack / release and level glide: no clicks

// ---- the tone generator: a mono miniaudio data source with live parameters ----

struct Synth {
    ma_data_source_base base{};
    ma_uint32 rate = 48000;

    // Written by the game thread, read by the audio thread.
    std::atomic<int> wave{0};
    std::atomic<float> hz{440.0f};
    std::atomic<float> gain{0.0f};
    std::atomic<float> pulseHz{0.0f};
    std::atomic<float> duty{0.5f};
    std::atomic<int64_t> framesLeft{-1}; // -1 = held; a beep counts down to its release
    std::atomic<bool> release{false};

    // Audio thread only.
    double phase = 0.0;
    double pulse = 0.0;
    float env = 0.0f;
    float level = 0.0f;
};

float Oscillate(int wave, double phase)
{
    switch (Wave(wave)) {
    case Wave::Triangle: return float(4.0 * std::fabs(phase - 0.5) - 1.0);
    case Wave::Square: return phase < 0.5 ? 0.6f : -0.6f; // matched loudness to the sine
    case Wave::Saw: return float(2.0 * phase - 1.0) * 0.7f;
    case Wave::Sine:
    default: return float(std::sin(phase * 6.283185307179586));
    }
}

ma_result SynthRead(ma_data_source* ds, void* out, ma_uint64 frameCount, ma_uint64* framesRead)
{
    Synth& s = *static_cast<Synth*>(ds);
    float* dst = static_cast<float*>(out);
    const int wave = s.wave.load();
    const double step = double(s.hz.load()) / s.rate;
    const double pulseStep = double(s.pulseHz.load()) / s.rate;
    const float duty = s.duty.load();
    const float gain = s.gain.load();
    const float rampStep = 1.0f / (kRampSeconds * s.rate);
    int64_t left = s.framesLeft.load();
    const bool released = s.release.load();

    ma_uint64 i = 0;
    for (; i < frameCount; i++) {
        const bool ending = released || left == 0;
        if (ending && s.env <= 0.0f)
            break;
        const bool gate = !ending && (pulseStep <= 0.0 || s.pulse < duty);
        s.env = gate ? std::min(1.0f, s.env + rampStep) : std::max(0.0f, s.env - rampStep);
        s.level += std::clamp(gain - s.level, -rampStep, rampStep);
        dst[i] = Oscillate(wave, s.phase) * s.env * s.level;
        s.phase += step;
        s.phase -= std::floor(s.phase);
        if (pulseStep > 0.0) {
            s.pulse += pulseStep;
            s.pulse -= std::floor(s.pulse);
        }
        if (left > 0)
            left--;
    }
    if (s.framesLeft.load() > 0)
        s.framesLeft.store(left);
    if (framesRead)
        *framesRead = i;
    return i == 0 && frameCount > 0 ? MA_AT_END : MA_SUCCESS;
}

ma_result SynthSeek(ma_data_source*, ma_uint64)
{
    return MA_SUCCESS;
}

ma_result SynthFormat(ma_data_source* ds, ma_format* format, ma_uint32* channels, ma_uint32* rate,
                      ma_channel* map, size_t mapCap)
{
    *format = ma_format_f32;
    *channels = 1;
    *rate = static_cast<Synth*>(ds)->rate;
    if (map)
        ma_channel_map_init_standard(ma_standard_channel_map_default, map, mapCap, 1);
    return MA_SUCCESS;
}

ma_data_source_vtable kSynthVtable = {SynthRead, SynthSeek, SynthFormat, nullptr, nullptr, nullptr, 0};

// ---- player state (heap: nothing here may run a destructor at process exit) ----

struct SampleVoice {
    ma_audio_buffer_ref ref{};
    ma_sound sound{};
    bool live = false;
    bool loop = false;
    Id id = Id::Hit;
    uint64_t started = 0;
};

struct SynthVoice {
    Synth synth;
    ma_sound sound{};
    bool live = false;
    unsigned serial = 0;
};

struct Sample {
    std::vector<float> frames; // interleaved stereo at the engine rate
    size_t Count() const { return frames.size() / 2; }
};

struct State {
    ma_engine engine{};
    ma_uint32 rate = 48000;
    std::array<Sample, size_t(Id::Count)> samples;
    std::array<SampleVoice, kSampleVoices> sampleVoices;
    std::array<SynthVoice, kSynthVoices> synthVoices;
    std::mutex lock;
    uint64_t plays = 0;
};

State* g = nullptr;
unsigned gSerial = 0; // never reset: a Voice from before a reinit can't match a new slot

bool LoadSample(const std::filesystem::path& path, ma_uint32 rate, Sample& out)
{
    ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 2, rate);
    ma_decoder decoder;
    if (ma_decoder_init_file_w(path.c_str(), &config, &decoder) != MA_SUCCESS) {
        LOG_WARN("Sfx: no readable sound file %s", path.string().c_str());
        return false;
    }
    float chunk[2 * 4096];
    for (;;) {
        ma_uint64 got = 0;
        if (ma_decoder_read_pcm_frames(&decoder, chunk, 4096, &got) != MA_SUCCESS || got == 0)
            break;
        out.frames.insert(out.frames.end(), chunk, chunk + 2 * got);
    }
    ma_decoder_uninit(&decoder);
    return out.Count() > 0;
}

// Uninit every voice that finished (lock held).
void Reap()
{
    for (SampleVoice& v : g->sampleVoices)
        if (v.live && !v.loop && ma_sound_at_end(&v.sound)) {
            ma_sound_uninit(&v.sound);
            ma_audio_buffer_ref_uninit(&v.ref);
            v.live = false;
        }
    for (SynthVoice& v : g->synthVoices)
        if (v.live && ma_sound_at_end(&v.sound)) {
            ma_sound_uninit(&v.sound);
            ma_data_source_uninit(&v.synth.base);
            v.live = false;
        }
}

SampleVoice* StartSample(Id id, bool loop, float pan)
{
    const Sample& s = g->samples[size_t(id)];
    if (s.Count() == 0)
        return nullptr;
    Reap();
    auto free = std::find_if(g->sampleVoices.begin(), g->sampleVoices.end(), [](const SampleVoice& v) { return !v.live; });
    if (free == g->sampleVoices.end()) {
        // Full: drop the oldest one-shot (loops are long-lived state, keep them).
        SampleVoice* oldest = nullptr;
        for (SampleVoice& v : g->sampleVoices)
            if (!v.loop && (!oldest || v.started < oldest->started))
                oldest = &v;
        if (!oldest)
            return nullptr;
        ma_sound_uninit(&oldest->sound);
        ma_audio_buffer_ref_uninit(&oldest->ref);
        oldest->live = false;
        free = g->sampleVoices.begin() + (oldest - g->sampleVoices.data());
    }
    SampleVoice& v = *free;
    if (ma_audio_buffer_ref_init(ma_format_f32, 2, s.frames.data(), s.Count(), &v.ref) != MA_SUCCESS)
        return nullptr;
    if (ma_sound_init_from_data_source(&g->engine, &v.ref, MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr, &v.sound) != MA_SUCCESS) {
        ma_audio_buffer_ref_uninit(&v.ref);
        return nullptr;
    }
    ma_sound_set_looping(&v.sound, loop ? MA_TRUE : MA_FALSE);
    ma_sound_set_pan(&v.sound, std::clamp(pan, -1.0f, 1.0f));
    v.live = true;
    v.loop = loop;
    v.id = id;
    v.started = ++g->plays;
    ma_sound_start(&v.sound);
    return &v;
}

void Apply(Synth& s, const Tone& t)
{
    s.wave = int(t.wave);
    s.hz = std::max(1.0f, t.hz);
    s.gain = std::clamp(t.gain, 0.0f, 1.0f);
    s.pulseHz = std::max(0.0f, t.pulseHz);
    s.duty = std::clamp(t.duty, 0.05f, 0.95f);
}

// A new tone voice, started (lock held). null when all are busy.
SynthVoice* StartSynth(const Tone& tone, int64_t frames)
{
    Reap();
    auto free = std::find_if(g->synthVoices.begin(), g->synthVoices.end(), [](const SynthVoice& v) { return !v.live; });
    if (free == g->synthVoices.end())
        return nullptr;
    SynthVoice& v = *free;
    Synth& s = v.synth;
    s.rate = g->rate;
    s.phase = s.pulse = 0.0;
    s.env = 0.0f;
    s.level = std::clamp(tone.gain, 0.0f, 1.0f); // start at level: only the envelope ramps in
    s.release = false;
    s.framesLeft = frames;
    Apply(s, tone);
    ma_data_source_config dsc = ma_data_source_config_init();
    dsc.vtable = &kSynthVtable;
    if (ma_data_source_init(&dsc, &s.base) != MA_SUCCESS)
        return nullptr;
    if (ma_sound_init_from_data_source(&g->engine, &s.base, MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr, &v.sound) != MA_SUCCESS) {
        ma_data_source_uninit(&s.base);
        return nullptr;
    }
    ma_sound_set_pan_mode(&v.sound, ma_pan_mode_pan);
    ma_sound_set_pan(&v.sound, std::clamp(tone.pan, -1.0f, 1.0f));
    v.live = true;
    v.serial = ++gSerial;
    ma_sound_start(&v.sound);
    return &v;
}

} // namespace

void Init()
{
    if (g)
        return;
    const auto dir = Settings::ModuleDir();
    auto* state = new State;
    ma_engine_config config = ma_engine_config_init();
    config.channels = 2;
    if (ma_engine_init(&config, &state->engine) != MA_SUCCESS) {
        LOG_ERROR("Sfx: audio output failed to open — the mod's sound cues stay silent");
        delete state;
        return;
    }
    state->rate = ma_engine_get_sample_rate(&state->engine);
    const float volume = Settings::Fraction(Settings::Id::SoundsVolume);
    ma_engine_set_volume(&state->engine, volume);
    static bool sListening = false; // one listener per module load; it follows g across Shutdown
    if (!sListening) {
        sListening = true;
        Settings::OnChange([](Settings::Id id) {
            if (id == Settings::Id::SoundsVolume && g)
                ma_engine_set_volume(&g->engine, Settings::Fraction(id));
        });
    }

    int loaded = 0;
    for (size_t i = 0; i < kFiles.size(); i++) {
        Sample& s = state->samples[i];
        if (!LoadSample(dir / L"LE1Access" / L"Sounds" / kFiles[i], state->rate, s))
            continue;
        loaded++;
        // The source samples sit far below full scale (kill and headshot peak near -17 dBFS) and
        // were lost under gunfire (2026-11-13). Normalise each to a set peak: the one-shot cues
        // near full scale, the held aim tone lower since it plays under everything.
        float peak = 0;
        for (float v : s.frames)
            peak = std::max(peak, std::fabs(v));
        const float target = Id(i) == Id::AimLock ? 0.5f : 0.9f;
        if (peak > 0.001f)
            for (float& v : s.frames)
                v *= target / peak;
    }
    g = state;
    LOG_INFO("Sfx: miniaudio %s, %u Hz, %d of %zu sounds loaded, volume %.2f", MA_VERSION_STRING, state->rate,
             loaded, kFiles.size(), volume);
}

void Shutdown()
{
    if (!g)
        return;
    State* state = g;
    {
        std::lock_guard lock(state->lock);
        g = nullptr;
        for (SampleVoice& v : state->sampleVoices)
            if (v.live) {
                ma_sound_uninit(&v.sound);
                ma_audio_buffer_ref_uninit(&v.ref);
            }
        for (SynthVoice& v : state->synthVoices)
            if (v.live) {
                ma_sound_uninit(&v.sound);
                ma_data_source_uninit(&v.synth.base);
            }
    }
    ma_engine_uninit(&state->engine);
    delete state;
}

void Play(Id id, float pan)
{
    if (!g)
        return;
    std::lock_guard lock(g->lock);
    StartSample(id, false, pan);
}

void Loop(Id id, bool on)
{
    if (!g)
        return;
    std::lock_guard lock(g->lock);
    auto it = std::find_if(g->sampleVoices.begin(), g->sampleVoices.end(),
                           [&](const SampleVoice& v) { return v.live && v.loop && v.id == id; });
    const bool running = it != g->sampleVoices.end();
    if (on == running)
        return;
    if (on) {
        StartSample(id, true, 0.0f);
    } else {
        ma_sound_uninit(&it->sound);
        ma_audio_buffer_ref_uninit(&it->ref);
        it->live = false;
    }
}

void Beep(const Tone& tone, int ms)
{
    if (!g || ms <= 0)
        return;
    std::lock_guard lock(g->lock);
    StartSynth(tone, std::max<int64_t>(1, int64_t(g->rate) * ms / 1000));
}

// ---- Voice ----

void Voice::Set(const Tone& tone)
{
    if (!g)
        return;
    std::lock_guard lock(g->lock);
    if (slot_ >= 0) {
        SynthVoice& v = g->synthVoices[size_t(slot_)];
        if (v.live && v.serial == generation_ && !v.synth.release) {
            Apply(v.synth, tone);
            ma_sound_set_pan(&v.sound, std::clamp(tone.pan, -1.0f, 1.0f));
            return;
        }
    }
    SynthVoice* v = StartSynth(tone, -1);
    if (!v) {
        slot_ = -1;
        return;
    }
    slot_ = int(v - g->synthVoices.data());
    generation_ = v->serial;
}

void Voice::Stop()
{
    const int slot = slot_;
    slot_ = -1;
    if (slot < 0 || !g || ExitSafe::ProcessExiting())
        return;
    std::lock_guard lock(g->lock);
    SynthVoice& v = g->synthVoices[size_t(slot)];
    if (v.live && v.serial == generation_)
        v.synth.release = true; // fades out, then Reap frees it
}

Voice::~Voice()
{
    Stop();
}

} // namespace Sfx
