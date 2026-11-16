#pragma once

// A std::thread that may still be joinable when the game exits.
//
// LEBinkProxy never calls SpiOnDetach at process exit (only from an explicit LEBinkProxyShutdown),
// so none of our Shutdown functions run then. Windows kills every other thread and then lets the
// CRT destroy our globals under the loader lock; a joinable std::thread's destructor calls
// std::terminate, and the game "exits" through a fail-fast crash (0xc0000409) and a Windows Error
// Reporting dump every time. During process teardown the thread is already gone, so detaching it
// is the whole cleanup. At any other time (a hot reload's FreeLibrary) a joinable thread is a real
// bug and still terminates, as std::thread would.

#include <windows.h>

#include <thread>
#include <utility>

namespace ExitSafe {

// True while the process is being torn down (DLL_PROCESS_DETACH of ExitProcess).
inline bool ProcessExiting() {
    using Fn = BOOLEAN(NTAPI*)();
    static const Fn fn =
        reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlDllShutdownInProgress"));
    return fn && fn();
}

class Thread : public std::thread {
public:
    Thread() noexcept = default;
    template <class F, class... Args>
    explicit Thread(F&& f, Args&&... args) : std::thread(std::forward<F>(f), std::forward<Args>(args)...) {}
    Thread(Thread&&) noexcept = default;
    Thread& operator=(Thread&&) noexcept = default;
    Thread& operator=(std::thread&& other) noexcept {
        std::thread::operator=(std::move(other));
        return *this;
    }
    ~Thread() {
        if (joinable() && ProcessExiting()) detach();
    }
};

} // namespace ExitSafe
