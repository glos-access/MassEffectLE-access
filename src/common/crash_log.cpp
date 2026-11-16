#include "crash_log.h"

#include <windows.h>

#include <atomic>
#include <cstdio>

namespace CrashLog {

namespace {

HMODULE sSelf = nullptr;
uintptr_t sSelfBegin = 0;
uintptr_t sSelfEnd = 0;
wchar_t sPath[MAX_PATH] = {};
PVOID sHandle = nullptr;
std::atomic<bool> sFired{false};

bool IsFatal(DWORD code)
{
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_STACK_OVERFLOW:
    case EXCEPTION_IN_PAGE_ERROR:
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
    case 0xC0000374: // STATUS_HEAP_CORRUPTION
    case 0xC0000409: // STATUS_STACK_BUFFER_OVERRUN (also /GS and fast-fail)
        return true;
    default:
        return false;
    }
}

bool InSelf(uintptr_t pc)
{
    return pc >= sSelfBegin && pc < sSelfEnd;
}

// "Module.dll+0x1234" for any code address.
void Describe(uintptr_t pc, char* out, size_t size)
{
    HMODULE mod = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(pc), &mod) || !mod) {
        snprintf(out, size, "0x%016llx", static_cast<unsigned long long>(pc));
        return;
    }
    char path[MAX_PATH] = {};
    GetModuleFileNameA(mod, path, MAX_PATH);
    const char* base = path;
    for (const char* p = path; *p; p++)
        if (*p == '\\' || *p == '/')
            base = p + 1;
    snprintf(out, size, "%s+0x%llx", base, static_cast<unsigned long long>(pc - reinterpret_cast<uintptr_t>(mod)));
}

void Append(HANDLE file, const char* text)
{
    DWORD written = 0;
    WriteFile(file, text, static_cast<DWORD>(strlen(text)), &written, nullptr);
}

LONG CALLBACK OnException(EXCEPTION_POINTERS* info)
{
    const EXCEPTION_RECORD* rec = info->ExceptionRecord;
    const uintptr_t pc = reinterpret_cast<uintptr_t>(rec->ExceptionAddress);
    if (!IsFatal(rec->ExceptionCode))
        return EXCEPTION_CONTINUE_SEARCH;
    // Ours: the fault is in the mod, or the mod is on the stack below it (a game function the mod
    // called, ProcessEvent on a stale object). Walk a copy of the context to find out.
    bool ours = InSelf(pc);
    if (!ours) {
        CONTEXT probe = *info->ContextRecord;
        for (int frame = 0; frame < 24 && probe.Rip && !ours; frame++) {
            DWORD64 imageBase = 0;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(probe.Rip, &imageBase, nullptr);
            if (fn) {
                PVOID handlerData = nullptr;
                DWORD64 establisher = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, probe.Rip, fn, &probe, &handlerData, &establisher,
                                 nullptr);
            } else {
                if (!probe.Rsp)
                    break;
                probe.Rip = *reinterpret_cast<DWORD64*>(probe.Rsp);
                probe.Rsp += 8;
            }
            ours = InSelf(probe.Rip);
        }
    }
    if (!ours)
        return EXCEPTION_CONTINUE_SEARCH;
    if (sFired.exchange(true))
        return EXCEPTION_CONTINUE_SEARCH;

    HANDLE file = CreateFileW(sPath, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return EXCEPTION_CONTINUE_SEARCH;

    char line[512];
    char where[300];
    SYSTEMTIME t;
    GetLocalTime(&t);
    Describe(pc, where, sizeof(where));
    snprintf(line, sizeof(line), "%04u-%02u-%02u %02u:%02u:%02u.%03u exception 0x%08lx at %s, thread %lu\r\n",
        t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
        static_cast<unsigned long>(rec->ExceptionCode), where, GetCurrentThreadId());
    Append(file, line);
    if (rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec->NumberParameters >= 2) {
        snprintf(line, sizeof(line), "  %s 0x%016llx\r\n",
            rec->ExceptionInformation[0] == 0 ? "read of" : rec->ExceptionInformation[0] == 1 ? "write to" : "execute at",
            static_cast<unsigned long long>(rec->ExceptionInformation[1]));
        Append(file, line);
    }

    // Unwind from the faulting context: exact frames, no dependence on the dispatcher's stack.
    CONTEXT ctx = *info->ContextRecord;
    for (int frame = 0; frame < 40 && ctx.Rip; frame++) {
        Describe(ctx.Rip, where, sizeof(where));
        snprintf(line, sizeof(line), "  #%02d %s\r\n", frame, where);
        Append(file, line);

        DWORD64 imageBase = 0;
        PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &imageBase, nullptr);
        if (fn) {
            PVOID handlerData = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, ctx.Rip, fn, &ctx, &handlerData, &establisher, nullptr);
        } else {
            // A leaf function: the return address is at the top of the stack.
            if (!ctx.Rsp)
                break;
            ctx.Rip = *reinterpret_cast<DWORD64*>(ctx.Rsp);
            ctx.Rsp += 8;
        }
    }
    Append(file, "\r\n");
    CloseHandle(file);
    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

void Install()
{
    if (sHandle)
        return;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&Install), &sSelf);
    if (!sSelf)
        return;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(sSelf);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const BYTE*>(sSelf) + dos->e_lfanew);
    sSelfBegin = reinterpret_cast<uintptr_t>(sSelf);
    sSelfEnd = sSelfBegin + nt->OptionalHeader.SizeOfImage;

    // <dir of the .asi>\LE1Access.crash.log
    DWORD n = GetModuleFileNameW(sSelf, sPath, MAX_PATH);
    while (n > 0 && sPath[n - 1] != L'\\' && sPath[n - 1] != L'/')
        n--;
    wcscpy_s(sPath + n, MAX_PATH - n, L"LE1Access.crash.log");

    sHandle = AddVectoredExceptionHandler(/*first*/ 1, OnException);
}

void Uninstall()
{
    if (sHandle)
        RemoveVectoredExceptionHandler(sHandle);
    sHandle = nullptr;
}

} // namespace CrashLog
