// The ONE translation unit that includes the LE1 SDK and the LEASIMods shared headers.
//
// Those headers define non-inline functions (Common.h, the generated SDK's *_functions.h), so a
// second TU including them is a duplicate-symbol link error. Anything else that needs the game goes
// through a small interface exported from here.

#define GAMELE1

#include "../../third_party/LEASIMods/Shared-ASI/Interface.h"
#include "../../third_party/LEASIMods/Shared-ASI/Common.h"
#include "../../third_party/LEASIMods/Shared-ASI/ME3Tweaks/ME3TweaksHeader.h"

// Shared-ASI/ME3Tweaks/Utilities.h sets `#pragma pack(4)` and never restores it. Left active, every
// struct of OURS declared below (game_ui.h, input_arbiter.h, ...) gets a different layout here than
// in the other translation units — a SubtitleInfo returned from this TU put its std::string at +4
// while its callers read +8, and the game crashed on the first subtitle read. The SDK's own types
// are already defined above with their intended packing; reset to the compiler default for ours.
#pragma pack()

#include "ad_player.h"
#include "input_arbiter.h"
#include "crash_log.h"
#include "log.h"
#include "navigator/navigator.h"
#include "speech.h"
#include "scanner/scanner.h"
#include "subtitles.h"
#include "vocab.h"

#include <mutex>
#include <unordered_set>

#define MYHOOK "LE1Access_"

namespace AudioDescription { void OnTick(); }  // audio_description_impl.inl, included below

// SPI v3 minimum: every LEBinkProxy that M3 has shipped since 2022 accepts it; v4 only appends.
SPI_PLUGINSIDE_SUPPORT(L"LE1Access", L"alex19EP", L"" LE1ACCESS_VERSION, SPI_GAME_LE1, SPI_VERSION_ANY);
// After DRM decryption (the SDK's pattern scans need the real code), on the proxy's own thread.
SPI_PLUGINSIDE_POSTLOAD;
SPI_PLUGINSIDE_ASYNCATTACH;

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
        Subtitles::OnTick();
        Scanner::OnTick();
        AudioDescription::OnTick();
    } catch (const std::exception& e) {
        LOG_ERROR("Game tick exception: %s", e.what());
    } catch (...) {
        LOG_ERROR("Game tick exception (unknown)");
    }
}

void ProcessEvent_hook(UObject* Context, UFunction* Function, void* Parms, void* Result);

} // namespace

// The SDK-facing half of the GameUI interface (src/game/game_ui.h) — it needs the SDK and
// ProcessEvent_orig, so it is compiled as part of this translation unit.
#include "game_ui_impl.inl"
#include "dev_host_impl.inl"
#include "world_impl.inl"
#include "cinematic_text_impl.inl"
#include "audio_description_impl.inl"

namespace {

void ProcessEvent_hook(UObject* Context, UFunction* Function, void* Parms, void* Result) {
#ifdef LE1ACCESS_TRACE_EVENTS
    if (Function) TraceEvent(Context, Function);
#endif
#ifdef LE1ACCESS_DEVSERVER
    DevHost::ObserveEvent(Context, Function);
    if (Function && Function == gViewportTick)
        DevServer::Pump();
#endif
    GameUI::ObserveEvent(Context, Function);
    CinematicText::ObserveEvent(Context, Function);
    AudioDescription::ObserveEvent(Context, Function);
    ResolveTickFunction();
    // Before the original: PlayerTick reads the movement axes auto-walk writes.
    World::ObserveEventPre(Context, Function);
    ProcessEvent_orig(Context, Function, Parms, Result);
    AudioDescription::AfterEvent(Context, Function);
#ifdef LE1ACCESS_DEVSERVER
    DevHost::AfterEvent(Context, Function);
#endif
    if (Function && Function == gViewportTick)
        GameTick();
}

} // namespace

SPI_IMPLEMENT_ATTACH
{
    Log::Init();
    CrashLog::Install();
    LOG_INFO("LE1Access %s attaching", LE1ACCESS_VERSION);

    INIT_CHECK_SDK()
    LOG_INFO("SDK initialised (name pools and GObjects found)");

    // Claims go in before the hook can deliver a single tick (the arbiter's registry is not
    // locked against the window procedure).
    Navigator::Init();

    INIT_FIND_PATTERN_POSTHOOK(ProcessEvent, LE_PATTERN_POSTHOOK_PROCESSEVENT);
    if (auto rc = InterfacePtr->InstallHook(MYHOOK "ProcessEvent", ProcessEvent, ProcessEvent_hook,
                                            reinterpret_cast<void**>(&ProcessEvent_orig));
        rc != SPIReturn::Success) {
        LOG_ERROR("Failed to hook ProcessEvent: %ls", SPIReturnToString(rc));
        return false;
    }
    LOG_INFO("ProcessEvent hooked at %p", ProcessEvent);

    if (Speech::Init())
        Speech::Speak(Vocab::Loaded);
    AdPlayer::Init();

    Scanner::Init();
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
    static ISharedProxyInterface* sSpi = InterfacePtr;  // a capture-less lambda converts to a fn pointer
    Recorder::Init([](const char* name, void* target, void* detour, void** original) {
        return sSpi->InstallHook(name, target, detour, original) == SPIReturn::Success;
    });
#endif

    return true;
}

SPI_IMPLEMENT_DETACH
{
    LOG_INFO("LE1Access detaching");
#ifdef LE1ACCESS_DEVSERVER
    DevServer::Stop();
#endif
    InputArbiter::Shutdown();
    AdPlayer::Shutdown();
    Speech::Shutdown();
    CrashLog::Uninstall();
    Log::Shutdown();
    return true;
}
