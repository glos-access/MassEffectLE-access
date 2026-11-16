// LE1Access.asi — the stub LEBinkProxy loads. It holds no mod logic: it loads LE1Access.core.dll,
// keeps the ProcessEvent hook for the whole run and routes it to the core, and (with the dev
// marker) swaps in a rebuilt core while the game runs. Manual: docs/hot-reload.md.
//
// Links nothing from the mod: only the SPI header and src/engine/stub/stub_api.h. Logs to its own small
// file (LE1Access.stub.log, opened per line) because the core holds LE1Access.log exclusively.

#include "../../../third_party/LEASIMods/Shared-ASI/Interface.h"
#include "stub/stub_api.h"

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <utility>

SPI_PLUGINSIDE_SUPPORT(L"LE1Access", L"alex19EP", L"" LE1ACCESS_VERSION, SPI_GAME_LE1, SPI_VERSION_ANY);
// After DRM decryption (the core's pattern scans need the real code), on the proxy's own thread.
SPI_PLUGINSIDE_POSTLOAD;
SPI_PLUGINSIDE_ASYNCATTACH;

namespace {

constexpr const wchar_t* kCoreName = L"LE1Access.core.dll";
constexpr const wchar_t* kLivePrefix = L"LE1Access.core.live-";
// Same marker as the dev harness: an armed game is a development game.
constexpr const wchar_t* kDevMarker = L"LE1Access.devserver";
constexpr DWORD kPollMs = 500;

std::wstring gDir;
ISharedProxyInterface* gSpi = nullptr;
Stub::Persist gPersist;

// ---- log --------------------------------------------------------------------------------------

void Logf(const char* fmt, ...)
{
    static bool truncated = false;
    FILE* f = _wfopen((gDir + L"\\LE1Access.stub.log").c_str(), truncated ? L"a" : L"w");
    if (!f)
        return;
    truncated = true;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "%02u:%02u:%02u.%03u ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list args;
    va_start(args, fmt);
    vfprintf(f, fmt, args);
    va_end(args);
    fputc('\n', f);
    fclose(f);
}

// ---- ProcessEvent routing ---------------------------------------------------------------------

using tProcessEvent = void (*)(void* Context, void* Function, void* Parms, void* Result);
tProcessEvent gProcessEventOrig = nullptr;
std::atomic<tProcessEvent> gHandler{nullptr};
// Calls currently inside the core's handler (nested calls count once per level). The swap clears
// gHandler, then waits for this to reach 0: increment BEFORE reading the handler, so a call that
// read a handler is always counted.
std::atomic<int> gInCore{0};

void ProcessEvent_stub(void* Context, void* Function, void* Parms, void* Result)
{
    gInCore.fetch_add(1);
    if (tProcessEvent handler = gHandler.load()) {
        handler(Context, Function, Parms, Result);
        gInCore.fetch_sub(1);
        return;
    }
    gInCore.fetch_sub(1);
    gProcessEventOrig(Context, Function, Parms, Result);
}

bool RouteProcessEvent(void* target, void* handler, void** original)
{
    if (!gProcessEventOrig) {
        if (auto rc = gSpi->InstallHook("LE1Access_ProcessEvent", target, reinterpret_cast<void*>(&ProcessEvent_stub),
                                        reinterpret_cast<void**>(&gProcessEventOrig));
            rc != SPIReturn::Success) {
            Logf("ProcessEvent hook FAILED: %ls", SPIReturnToString(rc));
            return false;
        }
        Logf("ProcessEvent hooked at %p", target);
    }
    // The core's handler calls through *original: it must be in place before the first call.
    *original = reinterpret_cast<void*>(gProcessEventOrig);
    gHandler.store(reinterpret_cast<tProcessEvent>(handler));
    return true;
}

// ---- ProcessInternal routing (every UnrealScript function body) --------------------------------
//
// Same scheme as ProcessEvent, on the same in-core counter. Far hotter: every script call of the
// game passes here, so the path without a handler is one atomic load.

using tProcessInternal = void (*)(void* Context, void* Stack, void* Result);
tProcessInternal gProcessInternalOrig = nullptr;
std::atomic<tProcessInternal> gInternalHandler{nullptr};

void ProcessInternal_stub(void* Context, void* Stack, void* Result)
{
    gInCore.fetch_add(1);
    if (tProcessInternal handler = gInternalHandler.load()) {
        handler(Context, Stack, Result);
        gInCore.fetch_sub(1);
        return;
    }
    gInCore.fetch_sub(1);
    gProcessInternalOrig(Context, Stack, Result);
}

bool RouteProcessInternal(void* target, void* handler, void** original)
{
    if (!gProcessInternalOrig) {
        if (auto rc = gSpi->InstallHook("LE1Access_ProcessInternal", target,
                                        reinterpret_cast<void*>(&ProcessInternal_stub),
                                        reinterpret_cast<void**>(&gProcessInternalOrig));
            rc != SPIReturn::Success) {
            Logf("ProcessInternal hook FAILED: %ls", SPIReturnToString(rc));
            return false;
        }
        Logf("ProcessInternal hooked at %p", target);
    }
    *original = reinterpret_cast<void*>(gProcessInternalOrig);
    gInternalHandler.store(reinterpret_cast<tProcessInternal>(handler));
    return true;
}

// ---- other hooks (Api::routeHook) -------------------------------------------------------------
//
// Same scheme again, for the core's other hooks (the recorder's Present and Present1). Installed
// once and never removed (why: stub_api.h). One detour per slot, each forwarding four
// register-sized arguments: x64 passes the first four integer/pointer arguments in registers, so
// this is exact for any such function of up to four arguments, whatever its real types.

using tHook4 = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
constexpr int kHookSlots = 4;

struct HookSlot {
    void* target = nullptr;
    tHook4 original = nullptr;
    std::atomic<tHook4> handler{nullptr};
};
HookSlot gSlots[kHookSlots];

template <int I>
uintptr_t HookSlot_stub(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d)
{
    gInCore.fetch_add(1);
    if (tHook4 handler = gSlots[I].handler.load()) {
        const uintptr_t r = handler(a, b, c, d);
        gInCore.fetch_sub(1);
        return r;
    }
    gInCore.fetch_sub(1);
    return gSlots[I].original(a, b, c, d);
}

template <int... I>
void* SlotDetour(int i, std::integer_sequence<int, I...>)
{
    static void* const detours[] = {reinterpret_cast<void*>(&HookSlot_stub<I>)...};
    return detours[i];
}

bool RouteHook(const char* name, void* target, void* handler, void** original)
{
    HookSlot* slot = nullptr;
    int index = -1;
    for (int i = 0; i < kHookSlots && !slot; i++)
        if (gSlots[i].target == target)
            slot = &gSlots[i], index = i;
    if (!slot) {
        for (int i = 0; i < kHookSlots && !slot; i++)
            if (!gSlots[i].target)
                slot = &gSlots[i], index = i;
        if (!slot) {
            Logf("%s: no free hook slot (kHookSlots = %d)", name, kHookSlots);
            return false;
        }
        void* detour = SlotDetour(index, std::make_integer_sequence<int, kHookSlots>{});
        if (auto rc = gSpi->InstallHook(name, target, detour, reinterpret_cast<void**>(&slot->original));
            rc != SPIReturn::Success) {
            Logf("%s hook FAILED: %ls", name, SPIReturnToString(rc));
            return false;
        }
        slot->target = target;
        Logf("%s hooked at %p (slot %d)", name, target, index);
    }
    *original = reinterpret_cast<void*>(slot->original);
    slot->handler.store(reinterpret_cast<tHook4>(handler));
    return true;
}

// ---- core lifetime ----------------------------------------------------------------------------

struct Core {
    HMODULE module = nullptr;
    Le1aCoreStartFn start = nullptr;
    Le1aCoreStopFn stop = nullptr;
    std::wstring path;
};
Core gCore;
uint32_t gGeneration = 0;
bool gReloading = false;  // dev marker present at start: load copies and watch the original

bool Load(const std::wstring& path)
{
    Core c;
    c.path = path;
    c.module = LoadLibraryW(path.c_str());
    if (!c.module) {
        Logf("LoadLibrary(%ls) FAILED (error %lu)", path.c_str(), GetLastError());
        return false;
    }
    c.start = reinterpret_cast<Le1aCoreStartFn>(GetProcAddress(c.module, "le1a_core_start"));
    c.stop = reinterpret_cast<Le1aCoreStopFn>(GetProcAddress(c.module, "le1a_core_stop"));
    if (!c.start || !c.stop) {
        Logf("%ls exports no le1a_core_start/stop", path.c_str());
        FreeLibrary(c.module);
        return false;
    }
    Stub::Api api{Stub::kApiVersion, gDir.c_str(), gGeneration, gSpi, &RouteProcessEvent, &gPersist,
                  &RouteProcessInternal, &RouteHook};
    const bool ok = c.start(&api);
    Logf("core generation %u %s (%ls)", gGeneration, ok ? "started" : "STOOD DOWN", path.c_str());
    gCore = c;  // kept even when it stood down: stop still runs before an unload
    return ok;
}

// Stop the running core and unload it. False when the reload must not go on: the core is still
// in use and keeps running (only possible when not exiting).
bool Unload(bool exiting)
{
    if (!gCore.module)
        return true;
    // No new calls into the core; then let the ones in progress (the game thread mid-tick) finish.
    // A harness job such as `/exec AT <area>` can keep the game thread inside one call for a
    // while, hence the generous wait.
    const tProcessEvent handler = gHandler.exchange(nullptr);
    const tProcessInternal internalHandler = gInternalHandler.exchange(nullptr);
    tHook4 slotHandlers[kHookSlots];
    for (int i = 0; i < kHookSlots; i++)
        slotHandlers[i] = gSlots[i].handler.exchange(nullptr);
    if (exiting) {
        // Process exit: every other thread is already gone.
        gCore.stop(true);
        gCore = {};
        return true;  // never FreeLibrary'd at exit
    }
    const ULONGLONG deadline = GetTickCount64() + 30000;
    while (gInCore.load() != 0) {
        if (GetTickCount64() > deadline) {
            Logf("reload ABORTED: %d ProcessEvent call(s) still inside the core after 30 s; it keeps running",
                 gInCore.load());
            gHandler.store(handler);
            gInternalHandler.store(internalHandler);
            for (int i = 0; i < kHookSlots; i++)
                gSlots[i].handler.store(slotHandlers[i]);
            return false;
        }
        Sleep(1);
    }
    const bool freeable = gCore.stop(false);
    if (freeable)
        FreeLibrary(gCore.module);
    else
        Logf("core asked to stay mapped (%ls)", gCore.path.c_str());
    const std::wstring live = gCore.path;
    gCore = {};
    if (freeable && gReloading)
        DeleteFileW(live.c_str());
    return true;
}

// Each generation runs from its own copy, so the build can overwrite LE1Access.core.dll.
std::wstring MakeLiveCopy()
{
    wchar_t name[96];
    swprintf_s(name, L"%ls%lu-%u.dll", kLivePrefix, GetCurrentProcessId(), gGeneration);
    std::wstring live = gDir + L"\\" + name;
    if (!CopyFileW((gDir + L"\\" + kCoreName).c_str(), live.c_str(), FALSE)) {
        Logf("copying %ls to %ls FAILED (error %lu)", kCoreName, name, GetLastError());
        return {};
    }
    return live;
}

// Live copies of earlier runs (a crash leaves them behind). The ones a running game holds fail
// to delete, which is what we want.
void SweepLiveCopies()
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((gDir + L"\\" + kLivePrefix + L"*.dll").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
        DeleteFileW((gDir + L"\\" + fd.cFileName).c_str());
    while (FindNextFileW(h, &fd));
    FindClose(h);
}

// ---- the watcher (dev reload) -----------------------------------------------------------------

HANDLE gWatcherQuit = nullptr;
HANDLE gWatcher = nullptr;

struct Stamp {
    FILETIME written{};
    ULONGLONG size = 0;
    bool operator==(const Stamp& o) const
    {
        return CompareFileTime(&written, &o.written) == 0 && size == o.size;
    }
};

bool ReadStamp(Stamp& out)
{
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW((gDir + L"\\" + kCoreName).c_str(), GetFileExInfoStandard, &info))
        return false;
    out.written = info.ftLastWriteTime;
    out.size = (ULONGLONG(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    return true;
}

void Reload()
{
    const ULONGLONG t0 = GetTickCount64();
    Logf("LE1Access.core.dll changed: reloading");
    if (!Unload(false))
        return;
    gGeneration++;
    const std::wstring live = MakeLiveCopy();
    if (live.empty() || !Load(live)) {
        Logf("reload FAILED; the game runs without the mod until the next change");
        return;
    }
    Logf("reload took %llu ms (generation %u)", GetTickCount64() - t0, gGeneration);
}

DWORD WINAPI WatcherThread(void*)
{
    Stamp loaded{};
    ReadStamp(loaded);
    Stamp pending{};
    bool seen = false;  // a change was seen; reload once it stays put for one more look
    while (WaitForSingleObject(gWatcherQuit, kPollMs) == WAIT_TIMEOUT) {
        Stamp now{};
        if (!ReadStamp(now) || now == loaded) {
            seen = false;
            continue;
        }
        if (!seen || !(now == pending)) {
            seen = true;
            pending = now;
            continue;
        }
        seen = false;
        loaded = now;
        Reload();
    }
    return 0;
}

std::wstring ModuleDir()
{
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&ModuleDir), &self);
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(self, path, MAX_PATH);
    std::wstring dir(path);
    return dir.substr(0, dir.find_last_of(L"\\/"));
}

} // namespace

SPI_IMPLEMENT_ATTACH
{
    gDir = ModuleDir();
    gSpi = InterfacePtr;
    Logf("LE1Access stub %s attaching", LE1ACCESS_VERSION);

    gReloading = GetFileAttributesW((gDir + L"\\" + kDevMarker).c_str()) != INVALID_FILE_ATTRIBUTES;
    std::wstring path = gDir + L"\\" + kCoreName;
    if (gReloading) {
        SweepLiveCopies();
        path = MakeLiveCopy();
        if (path.empty())
            return false;
    }
    Logf("dev reload %s", gReloading ? "ON (dev marker present)" : "off (no dev marker)");
    if (!Load(path))
        return false;
    if (gReloading) {
        gWatcherQuit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        gWatcher = CreateThread(nullptr, 0, WatcherThread, nullptr, 0, nullptr);
    }
    return true;
}

SPI_IMPLEMENT_DETACH
{
    // Only an explicit LEBinkProxyShutdown gets here: LEBinkProxy does not call SpiOnDetach when the
    // game exits, so at exit nothing of ours runs and the core's globals must survive being
    // destroyed as they are (ExitSafe::Thread). No reload can be in progress.
    if (gWatcher) {
        SetEvent(gWatcherQuit);
        WaitForSingleObject(gWatcher, 1000);
        CloseHandle(gWatcher);
        gWatcher = nullptr;
    }
    Unload(true);
    Logf("LE1Access stub detached");
    return true;
}
