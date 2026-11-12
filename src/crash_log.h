#pragma once

// Crash logger: a first-chance vectored exception handler that records faults raised INSIDE this
// module (access violations and the like) with an unwound stack — module + offset per frame — to
// LE1Access.crash.log beside the .asi. Resolve offsets with:
//   llvm-symbolizer --relative-address --obj=build/ninja/bin/LE1Access.asi <offset>...
//
// It never handles anything (the game's own crash path still runs), logs only the first fault, and
// writes with raw Win32 calls into stack buffers: no heap, no locks, so a crash inside the logger,
// the allocator or a lock holder cannot deadlock or recurse.

namespace CrashLog {

void Install();
void Uninstall();

} // namespace CrashLog
