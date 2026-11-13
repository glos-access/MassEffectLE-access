// Cutscene recorder — see recorder.h.

#ifdef LE1ACCESS_DEVSERVER

#include <windows.h>

#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <mmdeviceapi.h>
#include <wrl/implements.h>

#include "dev/recorder.h"
#include "core_calls.h"
#include "exit_safe_thread.h"
#include "log.h"
#include "speech.h"

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace Recorder {

namespace {

using Microsoft::WRL::ComPtr;

// ---- clock ----------------------------------------------------------------------------------------

long long QpcNow()
{
    LARGE_INTEGER v;
    QueryPerformanceCounter(&v);
    return v.QuadPart;
}

long long QpcFreq()
{
    static const long long f = [] { LARGE_INTEGER v; QueryPerformanceFrequency(&v); return v.QuadPart; }();
    return f;
}

std::wstring Widen(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

// ---- session state --------------------------------------------------------------------------------

struct Frame {
    long long qpc = 0;
    std::vector<uint8_t> pixels;  // tightly packed rows, 4 bytes per pixel
};

struct Session {
    Options opt;
    long long t0 = 0;  // QPC at Start: time zero of video, audio and marks

    // frame queue: Present hook -> writer thread
    std::mutex qMutex;
    std::condition_variable qCv;
    std::deque<std::unique_ptr<Frame>> queue;
    std::vector<std::unique_ptr<Frame>> pool;
    bool stopping = false;

    // fixed at the first frame
    UINT width = 0, height = 0;
    std::string pixFmt;

    // counters
    std::atomic<long long> captured{0}, queueDrops{0}, written{0}, repeated{0}, skipped{0};
    std::atomic<long long> audioFrames{0}, audioPadded{0};
    std::atomic<bool> videoFailed{false}, audioFailed{false};
    std::string videoError, audioError;  // set before the matching *Failed flag

    ExitSafe::Thread writer, audio;  // a recording can still be running when the game exits
    HANDLE audioStop = nullptr;

    std::mutex markMutex;
    FILE* marks = nullptr;
    bool previousMute = false;
};

constexpr size_t kMaxQueued = 24;  // ~200 MB at 1080p: the writer has fallen behind past that

std::mutex gSessionMutex;              // Start/Stop and the Present hook's view of the session
std::shared_ptr<Session> gSession;     // live recording, or null
std::shared_ptr<Session> gLast;        // the finished one, for Status
std::atomic<bool> gRecording{false};

// ---- Present hook (render thread) -----------------------------------------------------------------

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
PresentFn gPresentOrig = nullptr;
Present1Fn gPresent1Orig = nullptr;
thread_local bool tInPresent = false;  // Present1 may route through Present: capture once

// GPU readback ring; render-thread only.
struct Readback {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    D3D11_TEXTURE2D_DESC desc{};
    ComPtr<ID3D11Texture2D> resolve;  // MSAA back buffers only
    static constexpr int kRing = 3;
    ComPtr<ID3D11Texture2D> staging[kRing];
    long long stamp[kRing] = {};
    int head = 0, pending = 0;
};
Readback gRb;

const char* PixFmtFor(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: return "bgr0";
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return "rgb0";
    case DXGI_FORMAT_R10G10B10A2_UNORM: return "x2bgr10le";
    default: return nullptr;
    }
}

DXGI_FORMAT ResolveFormat(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    default: return f;
    }
}

bool PrepareReadback(ID3D11Device* device, const D3D11_TEXTURE2D_DESC& src)
{
    if (gRb.device.Get() == device && gRb.desc.Width == src.Width && gRb.desc.Height == src.Height &&
        gRb.desc.Format == src.Format && gRb.desc.SampleDesc.Count == src.SampleDesc.Count)
        return true;
    gRb = Readback{};
    gRb.device = device;
    device->GetImmediateContext(&gRb.ctx);
    gRb.desc = src;
    D3D11_TEXTURE2D_DESC d = src;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.SampleDesc = {1, 0};
    d.MiscFlags = 0;
    if (src.SampleDesc.Count > 1) {
        D3D11_TEXTURE2D_DESC r = d;
        r.Usage = D3D11_USAGE_DEFAULT;
        r.BindFlags = 0;
        r.CPUAccessFlags = 0;
        if (FAILED(device->CreateTexture2D(&r, nullptr, &gRb.resolve))) return false;
    }
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (auto& s : gRb.staging)
        if (FAILED(device->CreateTexture2D(&d, nullptr, &s))) return false;
    return true;
}

void Fail(Session& s, std::atomic<bool>& flag, std::string& slot, const std::string& why)
{
    if (flag.exchange(true)) return;
    slot = why;
    LOG_ERROR("Recorder: %s", why.c_str());
}

// Map the oldest pending staging texture and hand its pixels to the writer.
void DrainOne(Session& s)
{
    const int idx = (gRb.head - gRb.pending + Readback::kRing) % Readback::kRing;
    --gRb.pending;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(gRb.ctx->Map(gRb.staging[idx].Get(), 0, D3D11_MAP_READ, 0, &m))) return;

    std::unique_ptr<Frame> f;
    {
        std::lock_guard lock(s.qMutex);
        if (s.queue.size() >= kMaxQueued) {
            ++s.queueDrops;
        } else if (!s.pool.empty()) {
            f = std::move(s.pool.back());
            s.pool.pop_back();
        } else {
            f = std::make_unique<Frame>();
        }
    }
    if (f) {
        const size_t row = static_cast<size_t>(gRb.desc.Width) * 4;
        f->pixels.resize(row * gRb.desc.Height);
        const auto* src = static_cast<const uint8_t*>(m.pData);
        for (UINT y = 0; y < gRb.desc.Height; ++y)
            memcpy(f->pixels.data() + row * y, src + static_cast<size_t>(m.RowPitch) * y, row);
        f->qpc = gRb.stamp[idx];
    }
    gRb.ctx->Unmap(gRb.staging[idx].Get(), 0);
    if (f) {
        std::lock_guard lock(s.qMutex);
        s.queue.push_back(std::move(f));
        s.qCv.notify_one();
    }
}

void CaptureFrame(IDXGISwapChain* sc)
{
    std::lock_guard lock(gSessionMutex);
    Session* s = gSession.get();
    if (!s || s->videoFailed) return;
    const long long now = QpcNow();

    ComPtr<ID3D11Texture2D> back;
    if (FAILED(sc->GetBuffer(0, IID_PPV_ARGS(&back)))) return;  // not a D3D11 swap chain
    ComPtr<ID3D11Device> device;
    back->GetDevice(&device);
    D3D11_TEXTURE2D_DESC desc;
    back->GetDesc(&desc);

    const char* fmt = PixFmtFor(desc.Format);
    if (!fmt) {
        Fail(*s, s->videoFailed, s->videoError, "unsupported back buffer format " + std::to_string(desc.Format));
        return;
    }
    if (s->width == 0) {
        s->width = desc.Width;
        s->height = desc.Height;
        s->pixFmt = fmt;
    } else if (s->width != desc.Width || s->height != desc.Height || s->pixFmt != fmt) {
        Fail(*s, s->videoFailed, s->videoError, "back buffer changed size/format mid-recording");
        return;
    }
    if (!PrepareReadback(device.Get(), desc)) {
        Fail(*s, s->videoFailed, s->videoError, "cannot create staging textures");
        return;
    }

    if (gRb.pending == Readback::kRing) DrainOne(*s);  // ring full: oldest first
    ID3D11Texture2D* dst = gRb.staging[gRb.head].Get();
    if (gRb.resolve) {
        gRb.ctx->ResolveSubresource(gRb.resolve.Get(), 0, back.Get(), 0, ResolveFormat(desc.Format));
        gRb.ctx->CopyResource(dst, gRb.resolve.Get());
    } else {
        gRb.ctx->CopyResource(dst, back.Get());
    }
    gRb.stamp[gRb.head] = now;
    gRb.head = (gRb.head + 1) % Readback::kRing;
    ++gRb.pending;
    ++s->captured;
    // Read back what was copied two Presents ago: the GPU has finished it by now.
    if (gRb.pending >= Readback::kRing - 1) DrainOne(*s);
}

HRESULT STDMETHODCALLTYPE PresentHook(IDXGISwapChain* sc, UINT sync, UINT flags)
{
    CoreCalls::Scope inCore;  // le1a_core_stop waits for this (hot reload)
    if (tInPresent) return gPresentOrig(sc, sync, flags);
    tInPresent = true;
    if (gRecording.load(std::memory_order_acquire) && !(flags & DXGI_PRESENT_TEST)) CaptureFrame(sc);
    const HRESULT hr = gPresentOrig(sc, sync, flags);
    tInPresent = false;
    return hr;
}

HRESULT STDMETHODCALLTYPE Present1Hook(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p)
{
    CoreCalls::Scope inCore;  // le1a_core_stop waits for this (hot reload)
    if (tInPresent) return gPresent1Orig(sc, sync, flags, p);
    tInPresent = true;
    if (gRecording.load(std::memory_order_acquire) && !(flags & DXGI_PRESENT_TEST)) CaptureFrame(sc);
    const HRESULT hr = gPresent1Orig(sc, sync, flags, p);
    tInPresent = false;
    return hr;
}

// ---- video writer thread --------------------------------------------------------------------------

struct Child {
    HANDLE process = nullptr;
    HANDLE stdinWrite = nullptr;
};

Child LaunchFfmpeg(Session& s)
{
    Child c;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE readEnd = nullptr, writeEnd = nullptr;
    if (!CreatePipe(&readEnd, &writeEnd, &sa, 16 << 20)) return c;
    SetHandleInformation(writeEnd, HANDLE_FLAG_INHERIT, 0);
    const std::wstring logPath = Widen(s.opt.base + ".ffmpeg.log");
    HANDLE log = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);

    const std::string exe = s.opt.ffmpeg.empty() ? "ffmpeg" : s.opt.ffmpeg;
    const std::string cmd = "\"" + exe + "\" -hide_banner -loglevel warning -y -f rawvideo -pix_fmt " + s.pixFmt +
        " -video_size " + std::to_string(s.width) + "x" + std::to_string(s.height) +
        " -framerate " + std::to_string(s.opt.fps) + " -i - " + s.opt.videoArgs +
        " \"" + s.opt.base + ".mkv\"";
    LOG_INFO("Recorder: %s", cmd.c_str());
    std::wstring wcmd = Widen(cmd);

    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = readEnd;
    si.hStdOutput = log;
    si.hStdError = log;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                       nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        c.process = pi.hProcess;
        c.stdinWrite = writeEnd;
    } else {
        CloseHandle(writeEnd);
    }
    CloseHandle(readEnd);
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    return c;
}

bool WriteAll(HANDLE h, const uint8_t* data, size_t size)
{
    while (size > 0) {
        DWORD n = 0;
        if (!WriteFile(h, data, static_cast<DWORD>(std::min<size_t>(size, 1 << 30)), &n, nullptr) || n == 0)
            return false;
        data += n;
        size -= n;
    }
    return true;
}

void WriterThread(std::shared_ptr<Session> sp)
{
    Session& s = *sp;
    Child child;
    long long next = 0;  // index of the next output frame
    std::unique_ptr<Frame> last;
    bool broken = false;

    for (;;) {
        std::unique_ptr<Frame> f;
        {
            std::unique_lock lock(s.qMutex);
            s.qCv.wait(lock, [&] { return !s.queue.empty() || s.stopping; });
            if (s.queue.empty()) break;  // stopping and drained
            f = std::move(s.queue.front());
            s.queue.pop_front();
        }
        if (!broken && !child.process) {
            child = LaunchFfmpeg(s);
            if (!child.process) {
                Fail(s, s.videoFailed, s.videoError, "cannot start ffmpeg (set ffmpeg= to its full path)");
                broken = true;
            }
        }
        if (!broken) {
            // Constant frame rate: this frame belongs at output index n. Gaps repeat the previous
            // frame (loading hitches, Present stalls); a frame for an index already written is dropped.
            const long long n = std::llround(double(f->qpc - s.t0) * s.opt.fps / double(QpcFreq()));
            if (n < next) {
                ++s.skipped;
            } else {
                const Frame& filler = last ? *last : *f;
                for (; next < n && !broken; ++next, ++s.repeated)
                    broken = !WriteAll(child.stdinWrite, filler.pixels.data(), filler.pixels.size());
                if (!broken) {
                    broken = !WriteAll(child.stdinWrite, f->pixels.data(), f->pixels.size());
                    ++next;
                    ++s.written;
                }
                if (broken) Fail(s, s.videoFailed, s.videoError, "ffmpeg closed its input (see .ffmpeg.log)");
                std::swap(last, f);
                // Health on the timeline: where in the recording frames were lost, if any.
                if (next / (s.opt.fps * 10) != (next - 1) / (s.opt.fps * 10)) {
                    char buf[160];
                    snprintf(buf, sizeof buf, "stats written=%lld repeated=%lld skipped=%lld queue-drops=%lld queued=%zu",
                             s.written.load(), s.repeated.load(), s.skipped.load(), s.queueDrops.load(),
                             [&] { std::lock_guard l(s.qMutex); return s.queue.size(); }());
                    Mark(buf);
                }
            }
        }
        if (f) {
            std::lock_guard lock(s.qMutex);
            s.pool.push_back(std::move(f));
        }
    }
    if (child.stdinWrite) CloseHandle(child.stdinWrite);
    if (child.process) {
        if (WaitForSingleObject(child.process, 120000) != WAIT_OBJECT_0)
            Fail(s, s.videoFailed, s.videoError, "ffmpeg did not finish within 2 minutes");
        DWORD code = 0;
        GetExitCodeProcess(child.process, &code);
        if (code != 0) Fail(s, s.videoFailed, s.videoError, "ffmpeg exit code " + std::to_string(code));
        CloseHandle(child.process);
    }
}

// ---- audio: process loopback ----------------------------------------------------------------------

class ActivationHandler
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          Microsoft::WRL::FtmBase, IActivateAudioInterfaceCompletionHandler> {
public:
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HRESULT result = E_FAIL;
    ComPtr<IAudioClient> client;
    ~ActivationHandler() override { CloseHandle(done); }
    STDMETHOD(ActivateCompleted)(IActivateAudioInterfaceAsyncOperation* op) override
    {
        ComPtr<IUnknown> unk;
        HRESULT hr = E_FAIL;
        if (SUCCEEDED(op->GetActivateResult(&hr, &unk)) && SUCCEEDED(hr))
            hr = unk.As(&client);
        result = hr;
        SetEvent(done);
        return S_OK;
    }
};

constexpr DWORD kRate = 48000;
constexpr WORD kChannels = 2;

struct WavFile {
    FILE* f = nullptr;
    unsigned long long dataBytes = 0;
    bool Open(const std::string& path)
    {
        f = _wfopen(Widen(path).c_str(), L"wb");
        if (!f) return false;
        WriteHeader();
        return true;
    }
    void WriteHeader()
    {
        // RIFF/WAVE, IEEE float. Sizes are patched on Close (capped at 4 GiB: ~3 h of audio).
        const uint32_t data = static_cast<uint32_t>(std::min<unsigned long long>(dataBytes, 0xFFFFFFFFull - 36));
        const uint32_t riff = data + 36;
        const uint16_t fmtTag = 3, ch = kChannels, bits = 32, align = kChannels * 4;
        const uint32_t fmtSize = 16, rate = kRate, bps = kRate * align;
        fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
        fwrite(&fmtSize, 4, 1, f); fwrite(&fmtTag, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&rate, 4, 1, f);
        fwrite(&bps, 4, 1, f); fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f);
        fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
    }
    void Write(const void* p, size_t frames)
    {
        fwrite(p, kChannels * 4, frames, f);
        dataBytes += frames * kChannels * 4;
    }
    void Silence(size_t frames)
    {
        static const float zeros[4096 * kChannels] = {};
        while (frames > 0) {
            const size_t n = std::min<size_t>(frames, 4096);
            Write(zeros, n);
            frames -= n;
        }
    }
    void Close()
    {
        if (!f) return;
        fseek(f, 0, SEEK_SET);
        WriteHeader();
        fclose(f);
        f = nullptr;
    }
};

void AudioThread(std::shared_ptr<Session> sp)
{
    Session& s = *sp;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    WavFile wav;
    HANDLE ready = nullptr;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> capture;

    [&] {
        if (!wav.Open(s.opt.base + ".wav")) return Fail(s, s.audioFailed, s.audioError, "cannot create .wav");

        AUDIOCLIENT_ACTIVATION_PARAMS ap{};
        ap.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
        ap.ProcessLoopbackParams.TargetProcessId = GetCurrentProcessId();
        ap.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
        PROPVARIANT pv{};
        pv.vt = VT_BLOB;
        pv.blob.cbSize = sizeof(ap);
        pv.blob.pBlobData = reinterpret_cast<BYTE*>(&ap);
        auto handler = Microsoft::WRL::Make<ActivationHandler>();
        ComPtr<IActivateAudioInterfaceAsyncOperation> op;
        HRESULT hr = ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &pv,
                                                 handler.Get(), &op);
        if (FAILED(hr) || WaitForSingleObject(handler->done, 5000) != WAIT_OBJECT_0 || FAILED(handler->result)) {
            char buf[96];
            snprintf(buf, sizeof buf, "process loopback activation failed (0x%08lX / 0x%08lX)",
                     static_cast<unsigned long>(hr), static_cast<unsigned long>(handler->result));
            return Fail(s, s.audioFailed, s.audioError, buf);
        }
        client = handler->client;

        WAVEFORMATEX wf{};
        wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        wf.nChannels = kChannels;
        wf.nSamplesPerSec = kRate;
        wf.wBitsPerSample = 32;
        wf.nBlockAlign = kChannels * 4;
        wf.nAvgBytesPerSec = kRate * wf.nBlockAlign;
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                                    AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                2000000 /* 200 ms */, 0, &wf, nullptr);
        ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (SUCCEEDED(hr)) hr = client->SetEventHandle(ready);
        if (SUCCEEDED(hr)) hr = client->GetService(IID_PPV_ARGS(&capture));
        if (SUCCEEDED(hr)) hr = client->Start();
        if (FAILED(hr)) {
            char buf[64];
            snprintf(buf, sizeof buf, "loopback client setup failed (0x%08lX)", static_cast<unsigned long>(hr));
            return Fail(s, s.audioFailed, s.audioError, buf);
        }

        // Position of each packet on the recording's clock: QPC positions come in 100 ns units.
        const double t0Hns = double(s.t0) * 1e7 / double(QpcFreq());
        const HANDLE waits[2] = {s.audioStop, ready};
        for (;;) {
            const DWORD w = WaitForMultipleObjects(2, waits, FALSE, 200);
            UINT32 packet = 0;
            while (SUCCEEDED(capture->GetNextPacketSize(&packet)) && packet > 0) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                UINT64 devPos = 0, qpcPos = 0;
                if (FAILED(capture->GetBuffer(&data, &frames, &flags, &devPos, &qpcPos))) break;
                if (qpcPos != 0) {
                    const long long expected = std::llround((double(qpcPos) - t0Hns) * kRate / 1e7);
                    const long long have = static_cast<long long>(wav.dataBytes / (kChannels * 4));
                    if (expected > have + kRate / 100) {  // > 10 ms behind: the engine went quiet
                        wav.Silence(static_cast<size_t>(expected - have));
                        s.audioPadded += expected - have;
                    }
                }
                if (flags & AUDCLNT_BUFFERFLAGS_SILENT) wav.Silence(frames);
                else wav.Write(data, frames);
                s.audioFrames += frames;
                capture->ReleaseBuffer(frames);
            }
            if (w == WAIT_OBJECT_0) break;
        }
        client->Stop();
        // Close the tail: pad to the stop time so the track is as long as the recording.
        const long long end = std::llround(double(QpcNow() - s.t0) * kRate / double(QpcFreq()));
        const long long have = static_cast<long long>(wav.dataBytes / (kChannels * 4));
        if (end > have) wav.Silence(static_cast<size_t>(end - have));
    }();

    wav.Close();
    capture.Reset();
    client.Reset();
    if (ready) CloseHandle(ready);
    CoUninitialize();
}

// ---- hooks ----------------------------------------------------------------------------------------

bool FindPresentSlots(void*& present, void*& present1)
{
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LE1AccessRecorderProbe";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 16, 16, nullptr, nullptr,
                                wc.hInstance, nullptr);
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Width = 16;
    sd.BufferDesc.Height = 16;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    ComPtr<IDXGISwapChain> sc;
    ComPtr<ID3D11Device> dev;
    const HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                                     D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, nullptr);
    bool ok = false;
    if (SUCCEEDED(hr)) {
        void** vt = *reinterpret_cast<void***>(sc.Get());
        present = vt[8];
        ComPtr<IDXGISwapChain1> sc1;
        present1 = SUCCEEDED(sc.As(&sc1)) ? (*reinterpret_cast<void***>(sc1.Get()))[22] : nullptr;
        ok = true;
    }
    sc.Reset();
    dev.Reset();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return ok;
}

std::string Summary(const Session& s)
{
    char buf[1024];
    const double secs = double(QpcNow() - s.t0) / double(QpcFreq());
    snprintf(buf, sizeof buf,
             "base: %s\nvideo: %ux%u %s @ %d fps, captured %lld, written %lld (+%lld repeated, %lld skipped, "
             "%lld dropped in queue)%s%s\naudio: %.2f s delivered, %.2f s padded%s%s\nelapsed: %.2f s\n",
             s.opt.base.c_str(), s.width, s.height, s.pixFmt.empty() ? "?" : s.pixFmt.c_str(), s.opt.fps,
             s.captured.load(), s.written.load(), s.repeated.load(), s.skipped.load(), s.queueDrops.load(),
             s.videoFailed ? "\nvideo ERROR: " : "", s.videoFailed ? s.videoError.c_str() : "",
             double(s.audioFrames.load()) / kRate, double(s.audioPadded.load()) / kRate,
             s.audioFailed ? "\naudio ERROR: " : "", s.audioFailed ? s.audioError.c_str() : "", secs);
    return buf;
}

} // namespace

bool Init(HookInstaller install)
{
    void* present = nullptr;
    void* present1 = nullptr;
    if (!FindPresentSlots(present, present1)) {
        LOG_ERROR("Recorder: no D3D11 swap chain to read the Present slot from");
        return false;
    }
    bool ok = install("LE1Access_Present", present, reinterpret_cast<void*>(&PresentHook),
                      reinterpret_cast<void**>(&gPresentOrig));
    if (present1)
        ok = install("LE1Access_Present1", present1, reinterpret_cast<void*>(&Present1Hook),
                     reinterpret_cast<void**>(&gPresent1Orig)) && ok;
    LOG_INFO("Recorder: Present hooks %s (Present %p, Present1 %p)", ok ? "installed" : "FAILED", present, present1);
    return ok;
}

void Shutdown(HookRemover remove)
{
    if (gRecording.load()) LOG_INFO("Recorder: stopping the recording for the unload\n%s", Stop().c_str());
    if (gPresentOrig) remove("LE1Access_Present");
    if (gPresent1Orig) remove("LE1Access_Present1");
}

bool Active() { return gRecording.load(); }

std::string Start(const Options& options)
{
    std::lock_guard lock(gSessionMutex);
    if (gSession) return "error: already recording " + gSession->opt.base + "\n";
    if (!gPresentOrig) return "error: Present is not hooked\n";
    if (options.base.empty()) return "error: no output path (out=)\n";
    if (options.fps < 1 || options.fps > 240) return "error: fps out of range\n";

    auto s = std::make_shared<Session>();
    s->opt = options;
    {
        const size_t slash = s->opt.base.find_last_of("/\\");
        const size_t name = slash == std::string::npos ? 0 : slash + 1;
        if (s->opt.base.compare(name, strlen(kFilePrefix), kFilePrefix) != 0)
            s->opt.base.insert(name, kFilePrefix);
    }
    s->marks = _wfopen(Widen(s->opt.base + ".marks.tsv").c_str(), L"w");
    if (!s->marks) return "error: cannot write " + s->opt.base + ".marks.tsv (does the folder exist?)\n";
    s->previousMute = Speech::Muted();
    Speech::SetMuted(true);
    s->audioStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    s->t0 = QpcNow();
    fprintf(s->marks, "0.000\tstart\n");
    fflush(s->marks);
    s->writer = std::thread(WriterThread, s);
    s->audio = std::thread(AudioThread, s);
    gSession = s;
    gRecording.store(true, std::memory_order_release);
    LOG_INFO("Recorder: start %s", s->opt.base.c_str());
    return "recording " + s->opt.base + "\n";
}

std::string Stop()
{
    std::shared_ptr<Session> s;
    {
        std::lock_guard lock(gSessionMutex);  // waits out a Present that is mid-capture
        gRecording.store(false, std::memory_order_release);
        s = std::move(gSession);
        gRb.pending = 0;  // frames still on the GPU are abandoned (< 3 frames)
    }
    if (!s) return "error: not recording\n";
    {
        std::lock_guard lock(s->markMutex);
        fprintf(s->marks, "%.3f\tstop\n", double(QpcNow() - s->t0) / double(QpcFreq()));
    }
    SetEvent(s->audioStop);
    {
        std::lock_guard lock(s->qMutex);
        s->stopping = true;
        s->qCv.notify_all();
    }
    s->writer.join();
    s->audio.join();
    CloseHandle(s->audioStop);
    {
        std::lock_guard lock(s->markMutex);
        fclose(s->marks);
        s->marks = nullptr;
    }
    Speech::SetMuted(s->previousMute);

    const std::string summary = Summary(*s);
    if (FILE* j = _wfopen(Widen(s->opt.base + ".txt").c_str(), L"w")) {
        fputs(summary.c_str(), j);
        fclose(j);
    }
    LOG_INFO("Recorder: stop\n%s", summary.c_str());
    gLast = s;
    return summary;
}

std::string Mark(const std::string& text)
{
    std::shared_ptr<Session> s;
    {
        std::lock_guard lock(gSessionMutex);
        s = gSession;
    }
    if (!s) return "error: not recording\n";
    const double t = double(QpcNow() - s->t0) / double(QpcFreq());
    std::lock_guard lock(s->markMutex);
    if (!s->marks) return "error: marks closed\n";
    fprintf(s->marks, "%.3f\t%s\n", t, text.c_str());
    fflush(s->marks);
    char buf[64];
    snprintf(buf, sizeof buf, "%.3f\n", t);
    return buf;
}

std::string Status()
{
    std::lock_guard lock(gSessionMutex);
    if (gSession) return "RECORDING\n" + Summary(*gSession);
    if (gLast) return "idle; last recording:\n" + Summary(*gLast);
    return std::string("idle") + (gPresentOrig ? "" : " (Present NOT hooked)") + "\n";
}

} // namespace Recorder

#endif // LE1ACCESS_DEVSERVER
