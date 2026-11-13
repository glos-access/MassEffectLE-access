#include "ad_player.h"

#include "exit_safe_thread.h"
#include "log.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

namespace AdPlayer {

namespace {

constexpr int kRate = 48000;
constexpr double kResyncSeconds = 0.25;   // drift beyond this moves the narration
constexpr double kStallSeconds = 0.15;    // a game clock unchanged this long holds it
constexpr double kDuckFadeSeconds = 0.25;
constexpr int kSpeechWindow = kRate / 50;  // 20 ms analysis windows
constexpr float kSpeechThreshold = 0.0056f;  // -45 dBFS RMS
constexpr int kSpeechHangWindows = 20;     // 400 ms: no ducking pumps between words

// Our own session: the game's audio sessions are everything else in this process.
constexpr GUID kSession = {0x6c45a1d7, 0x3b2e, 0x4c8e, {0x9a, 0x1f, 0x4e, 0x31, 0x4c, 0x45, 0x41, 0x44}};

Settings gSettings;
std::filesystem::path gDir;

struct Clip {
    std::string name;
    std::vector<float> samples;  // mono
    std::vector<uint8_t> speaking;  // per analysis window
};

std::mutex gLock;  // guards gClip, gSync*
std::shared_ptr<Clip> gClip;
double gSyncValue = 0;
double gSyncAt = 0;  // Now() when gSyncValue last changed, 0 = never
bool gSyncSeen = false;
std::atomic<bool> gPlaying{false};
std::atomic<bool> gQuit{false};
HANDLE gWake = nullptr;
ExitSafe::Thread gThread;

double Now()
{
    static LARGE_INTEGER f{};
    if (!f.QuadPart)
        QueryPerformanceFrequency(&f);
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return double(c.QuadPart) / double(f.QuadPart);
}

std::filesystem::path ModuleDir()
{
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&ModuleDir), &self);
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(self, path, MAX_PATH);
    return std::filesystem::path(path).parent_path();
}

void ReadSettings()
{
    const std::wstring ini = (gDir / L"LE1Access.ini").wstring();
    if (!std::filesystem::exists(ini)) {
        // Written once with the defaults, so the player can find and change them.
        WritePrivateProfileStringW(L"AudioDescription", L"Enabled", L"1", ini.c_str());
        WritePrivateProfileStringW(L"AudioDescription", L"Ducking", L"1", ini.c_str());
        WritePrivateProfileStringW(L"AudioDescription", L"DuckLevel", L"50", ini.c_str());
        WritePrivateProfileStringW(L"AudioDescription", L"Volume", L"100", ini.c_str());
    }
    gSettings.enabled = GetPrivateProfileIntW(L"AudioDescription", L"Enabled", 1, ini.c_str()) != 0;
    gSettings.ducking = GetPrivateProfileIntW(L"AudioDescription", L"Ducking", 1, ini.c_str()) != 0;
    gSettings.duckLevel = std::clamp(int(GetPrivateProfileIntW(L"AudioDescription", L"DuckLevel", 50, ini.c_str())), 0, 100) / 100.0f;
    gSettings.volume = std::clamp(int(GetPrivateProfileIntW(L"AudioDescription", L"Volume", 100, ini.c_str())), 0, 200) / 100.0f;
    LOG_INFO("AD: enabled=%d ducking=%d duckLevel=%.2f volume=%.2f", gSettings.enabled, gSettings.ducking,
             gSettings.duckLevel, gSettings.volume);
}

// 16-bit PCM WAV, 48 kHz, mono or stereo (tools/build_ad.py writes mono).
std::shared_ptr<Clip> LoadClip(const std::string& name)
{
    auto path = gDir / L"LE1Access" / L"AD" / (name + ".wav");
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        LOG_WARN("AD: no narration file %s", path.string().c_str());
        return nullptr;
    }
    std::vector<char> data((std::istreambuf_iterator<char>(f)), {});
    auto u16 = [&](size_t o) { return uint16_t(uint8_t(data[o]) | uint8_t(data[o + 1]) << 8); };
    auto u32 = [&](size_t o) { return uint32_t(u16(o) | uint32_t(u16(o + 2)) << 16); };
    if (data.size() < 12 || memcmp(data.data(), "RIFF", 4) || memcmp(data.data() + 8, "WAVE", 4))
        return nullptr;
    int channels = 0, bits = 0;
    uint32_t rate = 0;
    for (size_t o = 12; o + 8 <= data.size();) {
        uint32_t size = u32(o + 4);
        if (!memcmp(data.data() + o, "fmt ", 4) && size >= 16) {
            channels = u16(o + 10);
            rate = u32(o + 12);
            bits = u16(o + 22);
        } else if (!memcmp(data.data() + o, "data", 4)) {
            if (channels < 1 || channels > 2 || bits != 16 || rate != kRate) {
                LOG_WARN("AD: %s: need 16-bit 48 kHz mono/stereo (got %d ch, %d bit, %u Hz)",
                         name.c_str(), channels, bits, rate);
                return nullptr;
            }
            size = std::min<uint32_t>(size, uint32_t(data.size() - o - 8));
            auto clip = std::make_shared<Clip>();
            clip->name = name;
            size_t frames = size / (2 * channels);
            clip->samples.resize(frames);
            const int16_t* pcm = reinterpret_cast<const int16_t*>(data.data() + o + 8);
            for (size_t i = 0; i < frames; i++) {
                float s = 0;
                for (int c = 0; c < channels; c++)
                    s += pcm[i * channels + c];
                clip->samples[i] = s / (32768.0f * channels);
            }
            // Where a passage speaks, with a hang-over so the duck does not pump between words.
            size_t windows = (frames + kSpeechWindow - 1) / kSpeechWindow;
            clip->speaking.assign(windows, 0);
            int hang = 0;
            for (size_t w = 0; w < windows; w++) {
                double e = 0;
                size_t a = w * kSpeechWindow, b = std::min(frames, a + kSpeechWindow);
                for (size_t i = a; i < b; i++)
                    e += double(clip->samples[i]) * clip->samples[i];
                bool loud = b > a && std::sqrt(e / double(b - a)) > kSpeechThreshold;
                hang = loud ? kSpeechHangWindows : std::max(0, hang - 1);
                clip->speaking[w] = loud || hang > 0;
            }
            // Duck a little ahead of the first word, so the fade is done when it starts.
            int lead = int(kDuckFadeSeconds * kRate / kSpeechWindow);
            for (size_t w = 0; w + 1 < windows; w++)
                if (!clip->speaking[w] && clip->speaking[w + 1])
                    for (int k = 0; k < lead && w >= size_t(k); k++)
                        clip->speaking[w - k] = 1;
            LOG_INFO("AD: loaded %s (%.1f s)", name.c_str(), frames / double(kRate));
            return clip;
        }
        o += 8 + size + (size & 1);
    }
    return nullptr;
}

// ---- the game's session levels (ducking) ----

struct GameSessions {
    std::vector<ISimpleAudioVolume*> volumes;
    std::vector<float> original;
    float applied = 1.0f;

    std::filesystem::path SavedPath() const { return gDir / L"LE1Access.duck"; }

    // The level Windows remembers for the game is only changed while a passage speaks; it is
    // saved first, so a crash mid-duck is undone at the next start.
    void Open(IMMDevice* device, const std::wstring& ours)
    {
        Close();
        IAudioSessionManager2* mgr = nullptr;
        IAudioSessionEnumerator* list = nullptr;
        if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&mgr))))
            return;
        if (SUCCEEDED(mgr->GetSessionEnumerator(&list))) {
            int n = 0;
            list->GetCount(&n);
            for (int i = 0; i < n; i++) {
                IAudioSessionControl* c = nullptr;
                IAudioSessionControl2* c2 = nullptr;
                if (FAILED(list->GetSession(i, &c)))
                    continue;
                DWORD pid = 0;
                LPWSTR id = nullptr;
                if (SUCCEEDED(c->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&c2))) &&
                    SUCCEEDED(c2->GetProcessId(&pid)) && pid == GetCurrentProcessId() &&
                    SUCCEEDED(c2->GetSessionInstanceIdentifier(&id)) && ours != id) {
                    ISimpleAudioVolume* v = nullptr;
                    float level = 1.0f;
                    if (SUCCEEDED(c->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&v)))) {
                        v->GetMasterVolume(&level);
                        volumes.push_back(v);
                        original.push_back(level);
                    }
                }
                if (id)
                    CoTaskMemFree(id);
                if (c2)
                    c2->Release();
                c->Release();
            }
            list->Release();
        }
        mgr->Release();
        LOG_INFO("AD: %zu game audio session(s) for ducking", volumes.size());
    }

    void Apply(float factor)
    {
        if (std::fabs(factor - applied) < 0.005f)
            return;
        if (applied == 1.0f && factor != 1.0f) {
            if (FILE* f = _wfopen(SavedPath().c_str(), L"w")) {
                for (float o : original)
                    fprintf(f, "%f\n", o);
                fclose(f);
            }
        }
        for (size_t i = 0; i < volumes.size(); i++)
            volumes[i]->SetMasterVolume(original[i] * factor, nullptr);
        applied = factor;
        if (factor == 1.0f)
            std::filesystem::remove(SavedPath());
    }

    void Close()
    {
        Apply(1.0f);
        for (auto* v : volumes)
            v->Release();
        volumes.clear();
        original.clear();
    }
};

// A crash while ducked left the game's remembered level low: put back what was saved.
void RestoreAfterCrash(IMMDevice* device)
{
    GameSessions s;
    FILE* f = _wfopen(s.SavedPath().c_str(), L"r");
    if (!f)
        return;
    std::vector<float> saved;
    float v;
    while (fscanf(f, "%f", &v) == 1)
        saved.push_back(v);
    fclose(f);
    s.Open(device, L"");
    for (size_t i = 0; i < s.volumes.size(); i++)
        s.volumes[i]->SetMasterVolume(saved.empty() ? 1.0f : saved[std::min(i, saved.size() - 1)], nullptr);
    s.original.clear();  // levels already restored; Close must not write them again
    for (auto* p : s.volumes)
        p->Release();
    s.volumes.clear();
    std::filesystem::remove(s.SavedPath());
    LOG_INFO("AD: restored the game's audio level saved before a crash");
}

// ---- render thread ----

void Run()
{
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* devices = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* client = nullptr;
    IAudioRenderClient* render = nullptr;
    IAudioSessionControl* ourControl = nullptr;
    std::wstring ourId;
    GameSessions game;
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    auto release = [&] {
        game.Close();
        if (render) render->Release(), render = nullptr;
        if (client) client->Stop(), client->Release(), client = nullptr;
        if (ourControl) ourControl->Release(), ourControl = nullptr;
        if (device) device->Release(), device = nullptr;
    };
    // Opened per clip on the then-default device: the player may have switched outputs.
    auto open = [&]() -> bool {
        release();
        if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)))
            return false;
        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        fmt.nChannels = 2;
        fmt.nSamplesPerSec = kRate;
        fmt.wBitsPerSample = 32;
        fmt.nBlockAlign = 8;
        fmt.nAvgBytesPerSec = kRate * 8;
        HRESULT hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
        if (SUCCEEDED(hr))
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                        AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                    1000000 /* 100 ms */, 0, &fmt, &kSession);
        if (SUCCEEDED(hr))
            hr = client->SetEventHandle(ready);
        if (SUCCEEDED(hr))
            hr = client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&render));
        if (FAILED(hr)) {
            LOG_ERROR("AD: audio output failed (0x%08lx)", hr);
            release();
            return false;
        }
        IAudioSessionControl2* c2 = nullptr;
        LPWSTR id = nullptr;
        if (SUCCEEDED(client->GetService(__uuidof(IAudioSessionControl), reinterpret_cast<void**>(&ourControl))) &&
            SUCCEEDED(ourControl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&c2))) &&
            SUCCEEDED(c2->GetSessionInstanceIdentifier(&id))) {
            ourId = id;
            CoTaskMemFree(id);
        }
        if (c2)
            c2->Release();
        if (gSettings.ducking)
            game.Open(device, ourId);
        client->Start();
        return true;
    };

    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                   reinterpret_cast<void**>(&devices)))) {
        if (SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device))) {
            RestoreAfterCrash(device);
            device->Release();
            device = nullptr;
        }
    }

    std::shared_ptr<Clip> clip;
    size_t pos = 0;      // next frame to write
    float duck = 1.0f;   // current game level factor
    UINT32 bufferFrames = 0;

    while (!gQuit && devices) {
        HANDLE waits[2] = {gWake, ready};
        WaitForMultipleObjects(client ? 2 : 1, waits, FALSE, client ? 50 : INFINITE);
        if (gQuit)
            break;

        std::shared_ptr<Clip> want;
        double syncValue, syncAge;
        bool seen;
        {
            std::lock_guard<std::mutex> g(gLock);
            want = gClip;
            seen = gSyncSeen;
            syncValue = gSyncValue;
            syncAge = gSyncAt ? Now() - gSyncAt : 0;
        }
        if (want != clip) {
            clip = want;
            pos = 0;
            if (clip) {
                if (!open())
                    clip = nullptr;
                else
                    client->GetBufferSize(&bufferFrames);
            } else {
                release();
            }
            duck = 1.0f;
        }
        if (!client || !clip)
            continue;

        UINT32 padding = 0;
        if (FAILED(client->GetCurrentPadding(&padding))) {
            gPlaying = false;
            release();
            clip = nullptr;
            continue;
        }
        // Where the listener is (written minus still queued) against where the scene is.
        // Before the clip's first frame (the anchor can precede it) the narration waits silent too.
        bool stalled = !seen || syncAge > kStallSeconds || syncValue + syncAge < 0;
        double heard = (double(pos) - padding) / kRate;
        if (!stalled) {
            double scene = syncValue + syncAge;
            if (std::fabs(scene - heard) > kResyncSeconds) {
                LOG_INFO("AD: resync %.2f -> %.2f", heard, scene);
                pos = size_t(std::max(0.0, scene) * kRate) + padding;
            }
        }

        UINT32 frames = bufferFrames - padding;
        if (frames == 0)
            continue;
        BYTE* out = nullptr;
        if (FAILED(render->GetBuffer(frames, &out)))
            continue;
        float* dst = reinterpret_cast<float*>(out);
        if (stalled) {
            memset(dst, 0, frames * 8);  // hold: the scene's clock is not moving
        } else {
            for (UINT32 i = 0; i < frames; i++) {
                float s = pos + i < clip->samples.size() ? clip->samples[pos + i] * gSettings.volume : 0.0f;
                dst[2 * i] = dst[2 * i + 1] = s;
            }
            pos += frames;
        }
        render->ReleaseBuffer(frames, 0);

        // Ducking follows what is being heard now, faded.
        if (gSettings.ducking) {
            size_t w = size_t(std::max(0.0, heard) * kRate) / kSpeechWindow;
            bool speaking = !stalled && w < clip->speaking.size() && clip->speaking[w];
            float target = speaking ? gSettings.duckLevel : 1.0f;
            float step = float(frames / (kDuckFadeSeconds * kRate)) * (1.0f - gSettings.duckLevel);
            duck = target < duck ? std::max(target, duck - step) : std::min(target, duck + step);
            game.Apply(duck);
        }
        if (heard * kRate >= double(clip->samples.size())) {
            LOG_INFO("AD: %s finished", clip->name.c_str());
            std::lock_guard<std::mutex> g(gLock);
            if (gClip == clip)
                gClip = nullptr;
            gPlaying = false;
        }
    }
    release();
    if (devices)
        devices->Release();
    CloseHandle(ready);
    CoUninitialize();
}

} // namespace

void Init()
{
    gDir = ModuleDir();
    ReadSettings();
    gWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    gThread = std::thread(Run);
}

void Shutdown()
{
    if (!gThread.joinable())
        return;
    gQuit = true;
    SetEvent(gWake);
    gThread.join();
    CloseHandle(gWake);
}

const Settings& Current() { return gSettings; }

bool Start(const std::string& name)
{
    if (!gSettings.enabled || !gThread.joinable())
        return false;
    auto clip = LoadClip(name);
    if (!clip)
        return false;
    {
        std::lock_guard<std::mutex> g(gLock);
        gClip = clip;
        gSyncSeen = false;
        gSyncAt = 0;
    }
    gPlaying = true;
    SetEvent(gWake);
    LOG_INFO("AD: start %s", name.c_str());
    return true;
}

void Stop()
{
    bool was;
    {
        std::lock_guard<std::mutex> g(gLock);
        was = gClip != nullptr;
        gClip = nullptr;
    }
    gPlaying = false;
    SetEvent(gWake);
    if (was)
        LOG_INFO("AD: stopped");
}

bool Playing() { return gPlaying; }

void Sync(double sceneSeconds)
{
    std::lock_guard<std::mutex> g(gLock);
    if (gSyncSeen && sceneSeconds == gSyncValue)
        return;  // unchanged: its age grows, which is how a stall is seen
    gSyncValue = sceneSeconds;
    gSyncAt = Now();
    gSyncSeen = true;
}

} // namespace AdPlayer
