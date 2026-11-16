#pragma once

// What LE1Access.asi ("the stub", src/engine/stub/stub.cpp) and LE1Access.core.dll ("the core",
// src/le1/game/plugin.cpp and everything else) hand each other. Header-only on purpose: the stub links
// nothing from the mod, and this is the whole contract between them. Manual: docs/hot-reload.md.
//
// LEBinkProxy loads the stub once and never unloads it, so the stub owns everything that must
// outlive a core: the ProcessEvent hook (it routes to the current core's handler, or straight to
// the game while none is loaded) and the few values a reload must not lose. The core can be
// stopped, unloaded and a rebuilt one loaded while the game runs (dev reload, the Stellaris /
// FactorioAccess stub model). The core never starts itself: its DllMain does nothing, and
// le1a_core_start is the only way in.

#include <cstdint>

namespace Stub {

// Bump when Api or Persist changes shape; the core refuses a stub that speaks another one.
inline constexpr uint32_t kApiVersion = 4;

// Values a reload hands from one core to the next. Owned by the stub; the core reads them in
// start and writes them back in stop.
struct Persist {
    bool muted = false;  // the dev harness's /mute
};

struct Api {
    uint32_t version;
    // The ASI folder (Game/ME1/Binaries/Win64/ASI): where both modules, the log and the marker
    // files sit. No trailing separator.
    const wchar_t* directory;
    // 0 for the core loaded as the game starts, then one more per reload.
    uint32_t generation;
    // The ISharedProxyInterface* LEBinkProxy gave the stub (opaque here: the core has the header).
    void* spi;
    // Route the game's ProcessEvent (`target`) through `handler`, with the same signature. The
    // stub installs its own hook on the first call and keeps it for the whole run; `handler` gets
    // every call until the core is stopped. The original to call through is written to
    // *original BEFORE the handler goes live. False when the hook could not be installed.
    bool (*routeProcessEvent)(void* target, void* handler, void** original);
    Persist* persist;
    // The same for UObject::ProcessInternal (Context, FFrame* Stack, Result), which runs every
    // UnrealScript function body, including the script-to-script calls ProcessEvent never sees.
    bool (*routeProcessInternal)(void* target, void* handler, void** original);
    // Any other hook the core needs (the recorder's Present/Present1): the same routing, for a
    // function of at most four integer or pointer arguments returning an integer, pointer or void.
    // The stub installs the hook on the first call for `target` and NEVER removes it: LEBinkProxy's
    // UninstallHook follows any jump at the target as if it were its own hook chain, and the Steam
    // and EA overlays jump from Present (2026-11-14: call through a null pointer, the game died on
    // the first reload with the recorder's hooks in). Calls go to `handler` until the core is
    // stopped, then straight to the original. A few slots only (kHookSlots in stub.cpp).
    bool (*routeHook)(const char* name, void* target, void* handler, void** original);
};

}  // namespace Stub

extern "C" {
// Runs the core's whole init on the calling thread (the stub's). False when the core stood down;
// le1a_core_stop is still called before an unload.
using Le1aCoreStartFn = bool (*)(const Stub::Api* api);
// Undoes everything start did. `exiting` = the process is going away (called under the loader
// lock: bounded waits only). True when the module may be FreeLibrary'd; false when code of the
// core may still be reached (a thread did not drain, someone subclassed the window on top of
// us), in which case the stub leaves it mapped.
using Le1aCoreStopFn = bool (*)(bool exiting);
}
