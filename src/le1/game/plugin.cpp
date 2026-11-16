// The ONE translation unit that includes the LE1 SDK and the LEASIMods shared headers.
//
// Those headers define non-inline functions (Common.h, the generated SDK's *_functions.h), so a
// second TU including them is a duplicate-symbol link error. Anything else that needs the game goes
// through a small interface exported from here.

#define GAMELE1

#include "../../../third_party/LEASIMods/Shared-ASI/Interface.h"
#include "../../../third_party/LEASIMods/Shared-ASI/Common.h"
#include "../../../third_party/LEASIMods/Shared-ASI/ME3Tweaks/ME3TweaksHeader.h"

// Shared-ASI/ME3Tweaks/Utilities.h sets `#pragma pack(4)` and never restores it. Left active, every
// struct of OURS declared below (game_ui.h, input_arbiter.h, ...) gets a different layout here than
// in the other translation units — a SubtitleInfo returned from this TU put its std::string at +4
// while its callers read +8, and the game crashed on the first subtitle read. The SDK's own types
// are already defined above with their intended packing; reset to the compiler default for ours.
#pragma pack()

#include "ad_player.h"
#include "core_calls.h"
#include "input_arbiter.h"
#include "crash_log.h"
#include "log.h"
#include "galaxy/galaxy_map.h"
#include "navigator/navigator.h"
#include "scanner/scanner.h"
#include "sfx.h"
#include "speech.h"
#include "stub/stub_api.h"
#include "subtitles.h"
#include "hud_feed.h"
#include "mod_settings.h"
#include "vocab.h"

#include <atomic>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#define MYHOOK "LE1Access_"

namespace AudioDescription { void OnTick(); }  // audio_description_impl.inl, included below
namespace Combat { void Init(); void ResolveFunctions(); void Tick(); }  // combat_impl.inl, included below
namespace SquadCommand { void Init(); void Tick(); }      // command_impl.inl, included below
namespace Loading { void Init(); void Tick(); void Shutdown(bool exiting); } // loading_impl.inl, included below

// This is LE1Access.core.dll: LEBinkProxy loads the stub (LE1Access.asi, src/engine/stub/stub.cpp), which
// loads this module and calls le1a_core_start / le1a_core_stop at the bottom of this file, and
// can swap in a rebuilt one while the game runs (docs/hot-reload.md). The stub owns the
// ProcessEvent hook and routes it to ProcessEvent_hook here.

namespace {

// ---- ProcessEvent -------------------------------------------------------------------------------
//
// Every UnrealScript event and script-callable function goes through here: GUI handlers, dialogue,
// subtitles, HUD updates. It is the main observation point for the whole mod.

using tProcessEvent = void (*)(UObject* Context, UFunction* Function, void* Parms, void* Result);
tProcessEvent ProcessEvent = nullptr;
tProcessEvent ProcessEvent_orig = nullptr;

#ifdef LE1ACCESS_TRACE_EVENTS
// Research aid: log each distinct UFunction the first time it fires, with the object it fired on.
// Keyed by pointer so the hot path is one hash lookup; names are only built for new entries.
std::mutex gTraceMutex;
std::unordered_set<UFunction*> gSeenFunctions;

void TraceEvent(UObject* context, UFunction* function) {
    std::lock_guard lock(gTraceMutex);
    if (!gSeenFunctions.insert(function).second) return;
    // GetFullName/GetFullPath return a shared static buffer: copy before the next call.
    std::string fn = function->GetFullName(false);
    std::string ctx = context ? context->GetFullPath() : "<null>";
    LOG_DEBUG("PE %s  on  %s", fn.c_str(), ctx.c_str());
}
#endif

// ---- the game tick ----
//
// GameViewportClient.Tick fires once per frame on the game thread, menus and loading included,
// which makes it the pump for everything that must run where ProcessEvent calls are legal: the
// input arbiter's drain and the navigator. Resolved lazily — GObjects is still filling when the
// proxy attaches us.
UFunction* gViewportTick = nullptr;
unsigned gTickLookups = 0;

void ResolveTickFunction()
{
    if (gViewportTick || (++gTickLookups % 2000) != 1)
        return;
    gViewportTick = UObject::FindObject<UFunction>(const_cast<char*>("Function Engine.GameViewportClient.Tick"));
    if (gViewportTick)
        LOG_INFO("Game tick: Engine.GameViewportClient.Tick at %p", gViewportTick);
}

void GameTick()
{
    try {
        InputArbiter::OnTick();
        Navigator::OnTick();
        Scanner::OnTick();
        GalaxyMap::OnTick();
        Subtitles::OnTick();
        HudFeed::OnTick();
        AudioDescription::OnTick();
        Combat::ResolveFunctions();
        Combat::Tick();
        SquadCommand::Tick();
        ModSettings::Tick();
        Loading::Tick();
    } catch (const std::exception& e) {
        LOG_ERROR("Game tick exception: %s", e.what());
    } catch (...) {
        LOG_ERROR("Game tick exception (unknown)");
    }
}

void ProcessEvent_hook(UObject* Context, UFunction* Function, void* Parms, void* Result);

// ---- ProcessInternal ----------------------------------------------------------------------------
//
// Runs every UnrealScript function body, including the script-to-script calls ProcessEvent never
// sees (the damage chain). Thousands of calls a frame: the path for a function nobody watches is
// a pointer compare and a flag load.

using tProcessInternal = void (*)(UObject* Context, FFrame* Stack, void* Result);
tProcessInternal ProcessInternal = nullptr;
tProcessInternal ProcessInternal_orig = nullptr;

void ProcessInternal_hook(UObject* Context, FFrame* Stack, void* Result);

} // namespace

// The SDK-facing half of the GameUI interface (src/engine/game/game_ui.h) — it needs the SDK and
// ProcessEvent_orig, so it is compiled as part of this translation unit.
#include "game/game_ui_impl.inl"
#include "game/fields_impl.inl"
#include "game/world_impl.inl"
#include "galaxy_impl.inl"
#include "game/dev_host_impl.inl"
#include "game/reflection_dump_impl.inl"
#include "cinematic_text_impl.inl"
#include "audio_description_impl.inl"
#include "combat_impl.inl"
#include "inventory_impl.inl"
#include "command_impl.inl"
#include "mod_settings_impl.inl"
#include "game/loading_impl.inl"

namespace {

void ProcessInternal_hook(UObject* Context, FFrame* Stack, void* Result)
{
    UStruct* node = Stack ? Stack->Node : nullptr;
#ifdef LE1ACCESS_DEVSERVER
    DevHost::ObserveScript(Context, node);
#endif
    if (Combat::Watches(node)) {
        const Combat::Before before = Combat::Pre(Context, Stack);
        ProcessInternal_orig(Context, Stack, Result);
        Combat::Post(Context, Stack, before);
        return;
    }
    if (ModSettings::Watches(node)) {
        ModSettings::Pre(Context, Stack);
        ProcessInternal_orig(Context, Stack, Result);
        ModSettings::Post(Context, Stack);
        return;
    }
    ProcessInternal_orig(Context, Stack, Result);
}

// When the viewport tick stops while the world still runs events (suspected: a full-screen Bink
// movie inside a cutscene, whose voice lines keep coming), the subtitle reader (and, recording,
// the subtitle hold) still need to run: from the event stream, at most every 50 ms. Logged on
// entry and exit so the suspicion can be checked.
uint64_t gLastViewportTick = 0;
uint64_t gLastStalledPump = 0;
bool gStalled = false;

void StalledTick()
{
    const uint64_t now = GetTickCount64();
    if (!gLastViewportTick)
        return;
    if (now - gLastViewportTick < 100) {
        if (gStalled) {
            gStalled = false;
            LOG_INFO("Game tick: viewport tick resumed");
        }
        return;
    }
    if (now - gLastStalledPump < 50)
        return;
    gLastStalledPump = now;
    if (!gStalled) {
        gStalled = true;
        LOG_INFO("Game tick: viewport tick stalled %llu ms while events run: pumping subtitles from events",
                 static_cast<unsigned long long>(now - gLastViewportTick));
    }
    try {
        Subtitles::OnTick();
#ifdef LE1ACCESS_DEVSERVER
        DevHost::AfterEvent(nullptr, gViewportTick);  // the recorder's subtitle hold
#endif
    } catch (...) {
        LOG_ERROR("Stalled tick exception");
    }
}

void ProcessEvent_hook(UObject* Context, UFunction* Function, void* Parms, void* Result) {
#ifdef LE1ACCESS_TRACE_EVENTS
    if (Function) TraceEvent(Context, Function);
#endif
#ifdef LE1ACCESS_DEVSERVER
    DevHost::ObserveEvent(Context, Function);
    if (DevHost::BlockEvent(Context, Function))
        return;
    if (Function && Function == gViewportTick)
        DevServer::Pump();
#endif
    GameUI::ObserveEvent(Context, Function);
    CinematicText::ObserveEvent(Context, Function);
    AudioDescription::ObserveEvent(Context, Function);
    Combat::ObserveEvent(Function, Parms);
    SquadCommand::BeforeEvent(Context, Function, Parms);
    // Before the original: PlayerTick reads the movement axes auto-walk writes.
    World::ObserveEventPre(Context, Function);
    ResolveTickFunction();
    ProcessEvent_orig(Context, Function, Parms, Result);
    AudioDescription::AfterEvent(Context, Function);
    SquadCommand::AfterEvent(Context, Function, Parms);
#ifdef LE1ACCESS_DEVSERVER
    DevHost::AfterEvent(Context, Function);
#endif
    if (Function && Function == gViewportTick) {
        gLastViewportTick = GetTickCount64();
        GameTick();
    } else {
        StalledTick();
    }
}

} // namespace

namespace {
ISharedProxyInterface* gSpi = nullptr;  // a capture-less lambda converts to a fn pointer
Stub::Persist* gPersist = nullptr;
bool (*gRouteHook)(const char*, void*, void*, void**) = nullptr;  // Stub::Api::routeHook
} // namespace

extern "C" __declspec(dllexport) bool le1a_core_start(const Stub::Api* api)
{
    if (!api || api->version != Stub::kApiVersion)
        return false;
    const bool reloaded = api->generation > 0;
    Log::Init(L"LE1Access.log", /*append*/ reloaded);
    CrashLog::Install();
    LOG_INFO("LE1Access %s %s (core generation %u)", LE1ACCESS_VERSION, reloaded ? "reloaded" : "attaching",
             api->generation);
    auto* InterfacePtr = static_cast<ISharedProxyInterface*>(api->spi);  // the SDK macros use this name
    gSpi = InterfacePtr;
    gPersist = api->persist;
    Speech::SetMuted(gPersist->muted);

    // SDKInitializer finds MassEffect1.exe through a Toolhelp module snapshot, which fails
    // (ERROR_BAD_LENGTH) while the loader's module list is changing. It then keeps ModuleBase null
    // for the whole run and every name or object read faults at the bare RVA (2026-11-13: read of
    // 0x16a2090 = the name pools' RVA, in TraceEvent's GetFullName). INIT_CHECK_SDK cannot see it:
    // it null-checks base + RVA. ModuleBase is the class's only member; take it from the loader.
    {
        static_assert(sizeof(SDKInitializer) == sizeof(BYTE*), "SDKInitializer layout changed");
        auto* exeBase = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
        auto** sdkBase = reinterpret_cast<BYTE**>(SDKInitializer::Instance());
        if (*sdkBase != exeBase) {
            LOG_WARN("SDK: module snapshot gave base %p, the exe is at %p; using the exe's", *sdkBase, exeBase);
            *sdkBase = exeBase;
        }
    }

    INIT_CHECK_SDK()
    LOG_INFO("SDK initialised (name pools and GObjects found)");
    Settings::Load(); // LE1Access.ini, logged once; every subsystem reads it from memory

    // Claims go in before the hook can deliver a single tick (the arbiter's registry is not
    // locked against the window procedure).
    Navigator::Init();
    Scanner::Init();
    GalaxyMap::Init();
    HudFeed::Init();
    SquadCommand::Init();
    Combat::Init();

    // The stub owns the hook (it outlives this module) and routes every call to ProcessEvent_hook.
    INIT_FIND_PATTERN_POSTHOOK(ProcessEvent, LE_PATTERN_POSTHOOK_PROCESSEVENT);
    if (!api->routeProcessEvent(reinterpret_cast<void*>(ProcessEvent), reinterpret_cast<void*>(&ProcessEvent_hook),
                                reinterpret_cast<void**>(&ProcessEvent_orig))) {
        LOG_ERROR("Failed to hook ProcessEvent (see LE1Access.stub.log)");
        return false;
    }
    LOG_INFO("ProcessEvent routed (target %p)", ProcessEvent);

    // Without it the mod still runs; only the combat cues (and /trace of script calls) are lost.
    // (Not INIT_FIND_PATTERN_POSTHOOK: that returns false, which would stand the whole mod down.)
    // The pattern starts 5 bytes into the function, as the LEASIMods posthook patterns do.
    if (InterfacePtr->FindPattern(reinterpret_cast<void**>(&ProcessInternal), LE_PATTERN_POSTHOOK_PROCESSINTERNAL) ==
        SPIReturn::Success)
        ProcessInternal = reinterpret_cast<tProcessInternal>(reinterpret_cast<char*>(ProcessInternal) - 5);
    else
        ProcessInternal = nullptr;
    if (ProcessInternal && api->routeProcessInternal(reinterpret_cast<void*>(ProcessInternal),
                                                     reinterpret_cast<void*>(&ProcessInternal_hook),
                                                     reinterpret_cast<void**>(&ProcessInternal_orig)))
        LOG_INFO("ProcessInternal routed (target %p)", ProcessInternal);
    else
        LOG_ERROR("ProcessInternal not hooked: no combat sounds (see LE1Access.stub.log)");

    if (Speech::Init())
        Speech::Speak(Vocab::Loaded);
    AdPlayer::Init();
    Sfx::Init();

    Loading::Init(); // the loading-screen watcher thread

    // Through the stub, which never removes them (stub_api.h, routeHook).
    gRouteHook = api->routeHook;

#ifdef LE1ACCESS_DEVSERVER
    {
        // The marker file sits beside the .asi; resolve our own module, not the working directory.
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&ProcessEvent_hook), &self);
        char path[MAX_PATH] = {};
        GetModuleFileNameA(self, path, MAX_PATH);
        std::string dir(path);
        DevServer::Start(dir.substr(0, dir.find_last_of("\\/")));
    }
    Recorder::Init([](const char* name, void* target, void* detour, void** original) {
        return gRouteHook(name, target, detour, original);
    });
#endif

    return true;
}

// The stub has already stopped routing ProcessEvent here and waited out the calls in progress.
// What is left: take away every other way in (window procedure, Present hooks), wait out the
// calls already inside them, then join every thread this module started.
extern "C" __declspec(dllexport) bool le1a_core_stop(bool exiting)
{
    LOG_INFO("LE1Access %s", exiting ? "detaching" : "unloading for a reload");
#ifdef LE1ACCESS_DEVSERVER
    DevServer::Stop(exiting);
    Recorder::Shutdown();
#endif
    Loading::Shutdown(exiting);
    bool unloadable = InputArbiter::Shutdown();
    if (!exiting) {
        const ULONGLONG deadline = GetTickCount64() + 5000;
        while (CoreCalls::gInFlight.load() != 0 && GetTickCount64() < deadline)
            Sleep(1);
        if (CoreCalls::gInFlight.load() != 0) {
            LOG_WARN("%d call(s) still inside the core after 5 s: it stays mapped", CoreCalls::gInFlight.load());
            unloadable = false;
        }
    }
    AdPlayer::Shutdown();
    Sfx::Shutdown();
    if (gPersist)
        gPersist->muted = Speech::Muted();
    Speech::Shutdown();
    CrashLog::Uninstall();
    Log::Shutdown();
    return unloadable;
}
