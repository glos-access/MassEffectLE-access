#pragma once

// The launcher's screens, read from its Flash movies and spoken.
//
// Everything here runs on the launcher's window thread, which is also its GFx thread: the
// ExternalInterface callback, the host's Invoke calls, and the window procedure (keys and the poll
// timer) all arrive there. Nothing is locked.

#include "launcher/gfx.h"

#include <cstdint>

namespace LauncherUI {

// imageBase: MassEffectLauncher.exe's load address.
void Init(uintptr_t imageBase);

// The movie called the host: ExternalInterface.call(method, args...). Runs before the host handles it.
void OnExternalCall(void* view, const char* method, const Gfx::Value* args, unsigned argc);

// The host called into a movie: Invoke(path, args...). Runs before the movie handles it.
void OnHostInvoke(const char* path, const Gfx::Value* args, unsigned argc);

// From the poll timer: compare what is focused now with what was last spoken.
void Poll();

// A key-down reached the launcher window. True = handled here; the launcher must not see it.
bool OnKeyDown(unsigned vk);

} // namespace LauncherUI
