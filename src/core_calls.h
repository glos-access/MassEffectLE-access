#pragma once

// Calls the game makes into the core outside ProcessEvent (which the stub counts itself): the
// window procedure subclass and the dev recorder's Present hooks. Every such entry point holds a
// CoreCall for its whole body; le1a_core_stop takes the entry points away, then waits for the
// count to drain before the module may be unloaded. Manual: docs/hot-reload.md.

#include <atomic>

namespace CoreCalls {

inline std::atomic<int> gInFlight{0};

struct Scope {
    Scope() { gInFlight.fetch_add(1); }
    ~Scope() { gInFlight.fetch_sub(1); }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

} // namespace CoreCalls
