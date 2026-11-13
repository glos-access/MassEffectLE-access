#include "log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace Log {

namespace {

std::mutex sMutex;
FILE* sFile = nullptr;

// The last lines, for the dev harness's /log (cursor-paged by global line index).
constexpr size_t kRingCapacity = 2000;
std::deque<std::string> sRing;
long long sRingBase = 0;

// The directory this .asi was loaded from, not the game's working directory.
std::filesystem::path ModuleDir() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&ModuleDir), &self);
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(self, path, MAX_PATH);
    return std::filesystem::path(path).parent_path();
}

} // namespace

void Init(const wchar_t* fileName, bool append) {
    std::lock_guard lock(sMutex);
    if (sFile) return;
    const auto path = ModuleDir() / fileName;
    sFile = _wfsopen(path.c_str(), append ? L"a" : L"w", _SH_DENYWR);
}

void Shutdown() {
    std::lock_guard lock(sMutex);
    if (sFile) {
        fclose(sFile);
        sFile = nullptr;
    }
}

void Write(const char* level, const char* fmt, ...) {
    std::lock_guard lock(sMutex);
    if (!sFile) return;

    SYSTEMTIME t;
    GetLocalTime(&t);
    char head[48];
    snprintf(head, sizeof(head), "%02u:%02u:%02u.%03u [%s] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, level);

    va_list args;
    va_start(args, fmt);
    const int n = vsnprintf(nullptr, 0, fmt, args);
    va_end(args);
    std::string body(n > 0 ? static_cast<size_t>(n) : 0, '\0');
    if (n > 0) {
        va_start(args, fmt);
        vsnprintf(body.data(), body.size() + 1, fmt, args);
        va_end(args);
    }

    fputs(head, sFile);
    fputs(body.c_str(), sFile);
    fputc('\n', sFile);
    fflush(sFile);

    sRing.push_back(std::string(head) + body);
    while (sRing.size() > kRingCapacity) {
        sRing.pop_front();
        sRingBase++;
    }
}

std::vector<std::string> Recent(long long& base) {
    std::lock_guard lock(sMutex);
    base = sRingBase;
    return {sRing.begin(), sRing.end()};
}

} // namespace Log
