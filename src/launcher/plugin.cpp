// LELAccess: the Mass Effect Legendary Edition launcher (Game/Launcher/MassEffectLauncher.exe).
//
// The launcher is a standalone Scaleform GFx 3.3 + D3D11 app, not Unreal, so none of LE1Access's
// SDK applies. LEBinkProxy loads this .asi from Game/Launcher/ASI/ (SPI_GAME_LEL).
//
// Two hooks, both recovered from the launcher binary (docs/surfaces/launcher.md):
//   - ExternalInterfaceHandler::Callback: every ExternalInterface.call the movies make.
//   - the launcher's movie wrapper Invoke: every call the host makes into a movie.
// Speech is driven by a 100 ms poll on the launcher's window thread (= its GFx thread) that diffs
// the focused element, read from the movies' ActionScript state.

#include "../../third_party/LEASIMods/Shared-ASI/Interface.h"

#include "launcher/gfx.h"
#include "launcher/launcher_ui.h"
#include "launcher/vocab.h"
#include "log.h"
#include "speech.h"

#include <windows.h>

#include <atomic>

#define MYHOOK "LELAccess_"

SPI_PLUGINSIDE_SUPPORT(L"LELAccess", L"alex19EP", L"" LE1ACCESS_VERSION, SPI_GAME_LEL, SPI_VERSION_ANY);
// After DRM decryption: the launcher's .text is encrypted on disk.
SPI_PLUGINSIDE_POSTLOAD;
SPI_PLUGINSIDE_ASYNCATTACH;

namespace {

// The only launcher build there has ever been (2021-05-27). Every RVA below belongs to it.
constexpr DWORD kExpectedTimestamp = 0x60aee701;
constexpr DWORD kExpectedImageSize = 0xe2b000;

constexpr uintptr_t kRvaExtCallback = 0x2cbb80; // ExternalInterfaceHandler::Callback
constexpr uintptr_t kRvaHostInvoke = 0x2c7ba0;  // MovieWrapper::Invoke

constexpr wchar_t kWindowTitle[] = L"Mass Effect Launcher";
constexpr UINT_PTR kPollTimer = 0x4C454C41; // 'LELA'
constexpr UINT kPollMs = 100;

uintptr_t sBase = 0;

using tExtCallback = void (*)(void* self, void* view, const char* method, const Gfx::Value* args, unsigned argc);
using tHostInvoke = bool (*)(void* wrapper, const char* path, Gfx::Value* result, const Gfx::Value* args, unsigned argc);
tExtCallback ExtCallback_orig = nullptr;
tHostInvoke HostInvoke_orig = nullptr;

// ---- the launcher window ----

HWND sWindow = nullptr;
WNDPROC sOrigProc = nullptr;
bool sAnnouncedLoaded = false;
std::atomic<bool> sSubclassTried{false};
UINT sSwallowedKey = 0; // a key-down we took: its key-up is ours as well

// ---- the mouse is disabled ----
//
// The movies re-select whatever card or option row is under the pointer on every frame, so a pointer
// resting on a card undoes every arrow press. The launcher reads the pointer with GetCursorPos, so
// that is hooked to report the window's top-left corner (nothing interactive there), and every mouse
// message to the window is dropped. The system cursor itself is untouched.

using tGetCursorPos = BOOL(WINAPI*)(LPPOINT);
tGetCursorPos GetCursorPos_orig = nullptr;

BOOL WINAPI GetCursorPos_hook(LPPOINT p) {
    if (p && sWindow) {
        POINT corner{0, 0};
        if (ClientToScreen(sWindow, &corner)) {
            *p = corner;
            return TRUE;
        }
    }
    return GetCursorPos_orig(p);
}

bool IsMouseMessage(UINT msg) {
    switch (msg) {
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_MBUTTONDBLCLK:
    case WM_XBUTTONDOWN: case WM_XBUTTONUP: case WM_XBUTTONDBLCLK:
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
        return true;
    default:
        return false;
    }
}

void SafePoll() {
    try {
        LauncherUI::Poll();
    } catch (...) {
        LOG_ERROR("Poll threw");
    }
}

// Steam's overlay (gameoverlayrenderer64.dll) keeps posting this to the launcher window, always with
// the same wParam/lParam. While the game runs the launcher's thread sits in a wait and pumps nothing,
// so thousands pile up (up to the 10,000-message queue limit); afterwards the launcher's loop takes
// one message per frame, and keys, our poll timer and the screen reader wait minutes behind them.
// Vanilla bug, not ours. The overlay's own subclass consumes these, so our WindowProc never sees
// them: drain the backlog from the host's first call after the game exits (same thread as the
// queue). Identical copies carry nothing new, so one is put back and the rest dropped.
constexpr UINT kSteamOverlayMsg = 0x14FD;

void DrainSteamOverlayBacklog() {
    MSG m{}, last{};
    unsigned n = 0;
    while (PeekMessageW(&m, nullptr, kSteamOverlayMsg, kSteamOverlayMsg, PM_REMOVE | PM_NOYIELD)) {
        last = m;
        ++n;
    }
    if (n == 0) return;
    PostMessageW(last.hwnd, last.message, last.wParam, last.lParam);
    if (n > 1) LOG_INFO("Dropped %u queued Steam overlay messages", n - 1);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_TIMER:
        if (wp == kPollTimer) {
            if (IsWindowVisible(hwnd) && !IsIconic(hwnd)) {
                if (!sAnnouncedLoaded) {
                    sAnnouncedLoaded = true;
                    Speech::Speak(LauncherVocab::Loaded);
                }
                SafePoll();
            }
            return 0;
        }
        break;
    case WM_KEYDOWN:
        if (!(lp & (1 << 30)) || wp == 'R') { // first press (R may repeat)
            bool handled = false;
            try {
                handled = LauncherUI::OnKeyDown(static_cast<unsigned>(wp));
            } catch (...) {
                LOG_ERROR("OnKeyDown threw");
            }
            if (handled) {
                sSwallowedKey = static_cast<UINT>(wp);
                return 0;
            }
        } else if (sSwallowedKey == wp) {
            return 0;
        }
        break;
    case WM_CHAR:
        if (sSwallowedKey && (wp == L'o' || wp == L'O' || wp == L'c' || wp == L'C' || wp == L'r' || wp == L'R' || wp == 27))
            return 0;
        break;
    case WM_KEYUP:
        if (sSwallowedKey == wp) {
            sSwallowedKey = 0;
            return 0;
        }
        break;
    case WM_NCDESTROY:
        KillTimer(hwnd, kPollTimer);
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(sOrigProc));
        break;
    }
    if (IsMouseMessage(msg)) return 0;
    return CallWindowProcW(sOrigProc, hwnd, msg, wp, lp);
}

BOOL CALLBACK FindThreadWindow(HWND hwnd, LPARAM out) {
    wchar_t title[64]{};
    GetWindowTextW(hwnd, title, static_cast<int>(std::size(title)));
    if (wcscmp(title, kWindowTitle) == 0) {
        *reinterpret_cast<HWND*>(out) = hwnd;
        return FALSE;
    }
    return TRUE;
}

// Called on the GFx thread. The window must belong to this same thread: the poll timer and the
// key handler touch GFx, which is single-threaded.
void TrySubclass() {
    if (sWindow) return;
    HWND hwnd = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), FindThreadWindow, reinterpret_cast<LPARAM>(&hwnd));
    if (!hwnd) {
        if (!sSubclassTried.exchange(true)) {
            HWND other = FindWindowW(nullptr, kWindowTitle);
            LOG_INFO("No launcher window on GFx thread %lu yet (one elsewhere: %p); waiting", GetCurrentThreadId(), other);
        }
        return;
    }
    sOrigProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WindowProc)));
    if (!sOrigProc) {
        LOG_ERROR("Subclassing the launcher window failed (%lu)", GetLastError());
        return;
    }
    sWindow = hwnd;
    // Tell GFx once that the pointer is in the parked corner (GetCursorPos now says so too).
    CallWindowProcW(sOrigProc, hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(0, 0));
    SetTimer(hwnd, kPollTimer, kPollMs, nullptr);
    LOG_INFO("Launcher window %p subclassed on thread %lu", hwnd, GetCurrentThreadId());
}

// ---- hooks ----

void ExtCallback_hook(void* self, void* view, const char* method, const Gfx::Value* args, unsigned argc) {
    try {
        TrySubclass();
        LauncherUI::OnExternalCall(view, method, args, argc);
    } catch (...) {
        LOG_ERROR("OnExternalCall threw");
    }
    ExtCallback_orig(self, view, method, args, argc);
}

bool HostInvoke_hook(void* wrapper, const char* path, Gfx::Value* result, const Gfx::Value* args, unsigned argc) {
    // The host's first call after the game exits (also sent at startup and on resize; harmless).
    if (path && strcmp(path, "theScreen.DisplayWideAspectRatio") == 0) DrainSteamOverlayBacklog();
    try {
        LauncherUI::OnHostInvoke(path, args, argc);
    } catch (...) {
        LOG_ERROR("OnHostInvoke threw");
    }
    return HostInvoke_orig(wrapper, path, result, args, argc);
}

bool IsSupportedBuild(uintptr_t base) {
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const DWORD stamp = nt->FileHeader.TimeDateStamp;
    const DWORD size = nt->OptionalHeader.SizeOfImage;
    if (stamp == kExpectedTimestamp && size == kExpectedImageSize) return true;
    LOG_ERROR("Unsupported launcher build: timestamp %08lx size %08lx (expected %08lx %08lx)", stamp, size,
              kExpectedTimestamp, kExpectedImageSize);
    return false;
}

bool Hook(ISharedProxyInterface* spi, const char* name, uintptr_t rva, void* detour, void** orig) {
    void* target = reinterpret_cast<void*>(sBase + rva);
    if (auto rc = spi->InstallHook(name, target, detour, orig); rc != SPIReturn::Success) {
        LOG_ERROR("Failed to hook %s: %ls", name, SPIReturnToString(rc));
        return false;
    }
    LOG_INFO("Hooked %s at %p", name, target);
    return true;
}

} // namespace

SPI_IMPLEMENT_ATTACH
{
    Log::Init(L"LELAccess.log");
    LOG_INFO("LELAccess %s attaching", LE1ACCESS_VERSION);

    sBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!IsSupportedBuild(sBase)) return false;

    Gfx::Init(sBase);
    LauncherUI::Init(sBase);
    Speech::Init();

    if (!Hook(InterfacePtr, MYHOOK "ExtCallback", kRvaExtCallback, reinterpret_cast<void*>(&ExtCallback_hook),
              reinterpret_cast<void**>(&ExtCallback_orig)))
        return false;
    if (auto* getCursorPos = GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetCursorPos"); !getCursorPos ||
        InterfacePtr->InstallHook(MYHOOK "GetCursorPos", reinterpret_cast<void*>(getCursorPos),
                                  reinterpret_cast<void*>(&GetCursorPos_hook),
                                  reinterpret_cast<void**>(&GetCursorPos_orig)) != SPIReturn::Success)
        LOG_ERROR("Failed to hook GetCursorPos: the mouse can still steal focus");
    else
        LOG_INFO("Hooked GetCursorPos (mouse disabled)");
    if (!Hook(InterfacePtr, MYHOOK "HostInvoke", kRvaHostInvoke, reinterpret_cast<void*>(&HostInvoke_hook),
              reinterpret_cast<void**>(&HostInvoke_orig)))
        return false;
    return true;
}

SPI_IMPLEMENT_DETACH
{
    LOG_INFO("LELAccess detaching");
    Speech::Shutdown();
    Log::Shutdown();
    return true;
}
