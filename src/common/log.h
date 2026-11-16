#pragma once

#include <string>
#include <vector>

// Plain-text UTF-8 log beside the .asi (Binaries/Win64/ASI/LE1Access.log, or the name given).
// Thread-safe; every line is flushed so a crash never loses the tail.

namespace Log {

/// `append`: keep what an earlier run wrote (a hot-reloaded core continues the game's log).
void Init(const wchar_t* fileName = L"LE1Access.log", bool append = false);
void Shutdown();

void Write(const char* level, const char* fmt, ...);

/// The most recent lines (bounded ring); `base` receives the global index of the first one.
std::vector<std::string> Recent(long long& base);

} // namespace Log

#define LOG_INFO(...)  ::Log::Write("INFO", __VA_ARGS__)
#define LOG_WARN(...)  ::Log::Write("WARN", __VA_ARGS__)
#define LOG_ERROR(...) ::Log::Write("ERROR", __VA_ARGS__)
#define LOG_DEBUG(...) ::Log::Write("DEBUG", __VA_ARGS__)
