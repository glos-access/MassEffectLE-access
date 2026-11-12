#include "log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <mutex>

namespace Log {

namespace {

std::mutex sMutex;
FILE* sFile = nullptr;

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

void Init(const wchar_t* fileName) {
    std::lock_guard lock(sMutex);
    if (sFile) return;
    const auto path = ModuleDir() / fileName;
    sFile = _wfsopen(path.c_str(), L"w", _SH_DENYWR);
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
    fprintf(sFile, "%02u:%02u:%02u.%03u [%s] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, level);

    va_list args;
    va_start(args, fmt);
    vfprintf(sFile, fmt, args);
    va_end(args);

    fputc('\n', sFile);
    fflush(sFile);
}

} // namespace Log
