// See dev_server.h for the gating and the threading contract. Ported from the XCOM2 harness
// (E:/Games/modding/XCOM2/src/dev_server.cpp); manual in docs/dev-harness.md.
//
// This TU owns Winsock: <winsock2.h> MUST come before anything that drags in <windows.h>.
#ifdef LE1ACCESS_DEVSERVER

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <windows.h>

#include "dev/dev_server.h"
#include "dev/recorder.h"
#include "dev/screen_capture.h"

#include "exit_safe_thread.h"
#include "game/galaxy.h"
#include "game/game_ui.h"
#include "game/world.h"
#include "input_arbiter.h"
#include "log.h"
#include "navigator/navigator.h"
#include "scanner/autodrive.h"
#include "scanner/drivegrid.h"
#include "scanner/navgrid.h"
#include "speech.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace DevServer {

namespace {

// 8772 RTAccess, 8773 CyberAccess, 8774 X2Access: distinct ports so every harness can be armed
// at once and a stray curl never hits the wrong game.
constexpr uint16_t kDefaultPort = 8775;

constexpr size_t kRingCapacity = 2000;
constexpr size_t kMaxHeaderBytes = 16 * 1024;
constexpr size_t kMaxBodyBytes = 256 * 1024;
constexpr uint32_t kJobTimeoutMs = 15'000;
constexpr size_t kMaxJobsPerPump = 4;

// One queued unit of game-thread work. shared_ptr on both sides: a timed-out HTTP caller
// abandons its job, and the pump may still run and complete it later without dangling.
struct Job {
    std::function<std::string()> work;
    std::string result;
    std::mutex lock;
    std::condition_variable done;
    bool finished = false;
};

std::atomic<bool> gEnabled{false};
std::atomic<bool> gStopping{false};
bool gWsaInitialized = false;
SOCKET gListener = INVALID_SOCKET;
std::atomic<SOCKET> gClient{INVALID_SOCKET};
ExitSafe::Thread gThread;
uint16_t gPort = kDefaultPort;
std::string gAsiDir;
std::string gAsiStamp = "unknown";

// THE liveness signal: written by Pump on the game thread, read by /health off it. The pump rides
// the viewport tick, so a large age means "the game is not running frames" (a load, a hang) — not
// "the harness is broken".
std::atomic<uint64_t> gLastPumpMs{0};

std::mutex gJobsLock;
std::vector<std::shared_ptr<Job>> gJobs;

// Cursor-paged rings: /speech and /trace. "cursor: N" then "<index>: <line>".
struct Ring {
    std::mutex lock;
    std::deque<std::string> lines;
    long long base = 0;

    void Push(std::string line)
    {
        std::lock_guard<std::mutex> guard(lock);
        lines.push_back(std::move(line));
        while (lines.size() > kRingCapacity) {
            lines.pop_front();
            base++;
        }
    }
};
Ring gSpeech;
Ring gTrace;

void FinishJob(const std::shared_ptr<Job>& job, std::string result)
{
    {
        std::lock_guard<std::mutex> lock(job->lock);
        job->result = std::move(result);
        job->finished = true;
    }
    job->done.notify_all();
}

// Accept thread: run one unit of work on the game thread, blocking up to the timeout.
std::string OnGameThread(std::function<std::string()> work, uint32_t timeoutMs = kJobTimeoutMs)
{
    auto job = std::make_shared<Job>();
    job->work = std::move(work);
    {
        // Checked under the lock Stop takes: no job can be queued after Stop failed the queue.
        std::lock_guard<std::mutex> lock(gJobsLock);
        if (gStopping.load())
            return "[shutdown]\n";
        gJobs.push_back(job);
    }
    std::unique_lock<std::mutex> lock(job->lock);
    if (!job->done.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] { return job->finished; })) {
        char msg[160];
        snprintf(msg, sizeof(msg),
            "[timeout] game thread did not run the job (last pump %llu ms ago — loading / movie / hang?)\n",
            static_cast<unsigned long long>(GetTickCount64() - gLastPumpMs.load()));
        return msg;
    }
    return job->result;
}

template <typename Lines>
std::string RenderLines(const Lines& lines, long long base, long long since)
{
    const long long end = base + static_cast<long long>(lines.size());
    std::string out = "cursor: " + std::to_string(end) + "\n";
    for (long long i = std::max(since, base); i < end; i++)
        out += std::to_string(i) + ": " + lines[static_cast<size_t>(i - base)] + "\n";
    return out;
}

std::string RenderRing(Ring& ring, long long since)
{
    std::lock_guard<std::mutex> guard(ring.lock);
    return RenderLines(ring.lines, ring.base, since);
}

void OnSpeak(const std::string& text)
{
    gSpeech.Push(text);
    // Subtitle lines and announcements, timed against the picture: the describer's script.
    if (Recorder::Active())
        Recorder::Mark("say " + text);
}

// ---- endpoint bodies ------------------------------------------------------------------------

// Last-write time of the loaded .asi: answers "is the build I just made the one running?",
// which a __DATE__ of one TU cannot.
std::string AsiStamp()
{
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&AsiStamp), &self) || !self)
        return "unknown";
    wchar_t path[MAX_PATH] = {};
    WIN32_FILE_ATTRIBUTE_DATA info{};
    SYSTEMTIME utc{}, local{};
    if (!GetModuleFileNameW(self, path, MAX_PATH) || !GetFileAttributesExW(path, GetFileExInfoStandard, &info)
        || !FileTimeToSystemTime(&info.ftLastWriteTime, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local))
        return "unknown";
    char buf[32];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d", local.wYear, local.wMonth, local.wDay,
        local.wHour, local.wMinute, local.wSecond);
    return buf;
}

std::string HealthText()
{
    const uint64_t last = gLastPumpMs.load();
    std::string out = "ok\nasi: " + gAsiStamp + "\nport: " + std::to_string(gPort) + "\n";
    out += last == 0 ? std::string("pump: never (the game thread has not ticked yet)\n")
                     : "pump-age-ms: " + std::to_string(GetTickCount64() - last) + "\n";
    out += std::string("speech: ") + (Speech::Muted() ? "MUTED" : "on") + "\n";
    return out;
}

// Game thread: the engine half plus the UI layer.
std::string StatusText()
{
    std::string out = DevHost::Status();
    out += std::string("speech: ") + (Speech::Muted() ? "MUTED" : "on") + "\n";
    out += "navigator: ";
    out += Navigator::IsAttached() ? std::string("attached (") + (Navigator::AttachedRecipeName() ? Navigator::AttachedRecipeName() : "?") + ")\n"
                                   : std::string("detached\n");
    const GameUI::SubtitleInfo sub = GameUI::CurrentSubtitle();
    if (sub.available && !sub.text.empty())
        out += "subtitle (mode " + std::to_string(sub.renderMode) + "): " + sub.text + "\n";
    const GameUI::ConversationInfo conv = GameUI::Conversation();
    if (conv.panel)
        out += std::string("conversation: ") + (conv.live ? "live" : "not live") + (conv.focused ? ", focused" : "") + "\n";
    if (!GameUI::Ready()) {
        out += "gui: manager not seen yet\n";
        return out;
    }
    out += "panels:\n";
    for (const GameUI::PanelInfo& p : GameUI::ListPanels()) {
        char buf[256];
        snprintf(buf, sizeof(buf), "  %-36s tag=%-28s %s%s%s%s\n", p.handlerClass.c_str(), p.tag.c_str(),
            p.visible ? "visible" : "hidden", p.focus ? " FOCUS" : "", p.modal ? " modal" : "",
            p.inputDisabled ? " input-off" : "");
        out += buf;
    }
    return out;
}

// ---- synthetic input ---------------------------------------------------------------------------

struct KeySpec {
    uint8_t vk = 0;
    uint8_t mods = 0;
    bool extended = false; // the arrows/nav cluster need KEYEVENTF_EXTENDEDKEY to scan correctly
    std::string token;
};

struct NamedKey {
    const char* name;
    uint8_t vk;
    bool extended;
};

const NamedKey kNamedKeys[] = {
    {"up", VK_UP, true}, {"down", VK_DOWN, true}, {"left", VK_LEFT, true}, {"right", VK_RIGHT, true},
    {"home", VK_HOME, true}, {"end", VK_END, true}, {"pageup", VK_PRIOR, true}, {"pagedown", VK_NEXT, true},
    {"insert", VK_INSERT, true}, {"delete", VK_DELETE, true}, {"del", VK_DELETE, true},
    {"enter", VK_RETURN, false}, {"return", VK_RETURN, false}, {"esc", VK_ESCAPE, false},
    {"escape", VK_ESCAPE, false}, {"space", VK_SPACE, false}, {"tab", VK_TAB, false},
    {"backspace", VK_BACK, false}, {"back", VK_BACK, false}, {"comma", VK_OEM_COMMA, false},
    {"period", VK_OEM_PERIOD, false}, {"tilde", VK_OEM_3, false}, {"backquote", VK_OEM_3, false},
};

bool ParseKeySpec(std::string token, KeySpec& out)
{
    // Modifier prefixes, repeatable. A SPACE separates too: in a query string "+" is a space.
    for (;;) {
        const size_t plus = token.find_first_of("+ ");
        if (plus == std::string::npos || plus == 0)
            break;
        std::string mod = token.substr(0, plus);
        std::transform(mod.begin(), mod.end(), mod.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
        if (mod == "ctrl" || mod == "control")
            out.mods |= InputArbiter::ModCtrl;
        else if (mod == "shift")
            out.mods |= InputArbiter::ModShift;
        else if (mod == "alt")
            out.mods |= InputArbiter::ModAlt;
        else
            return false;
        token = token.substr(plus + 1);
    }
    if (token.empty())
        return false;
    std::string lower = token;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
    for (const NamedKey& k : kNamedKeys) {
        if (lower == k.name) {
            out.vk = k.vk;
            out.extended = k.extended;
            return true;
        }
    }
    if (lower.size() >= 2 && lower[0] == 'f') {
        const int n = atoi(lower.c_str() + 1);
        if (n >= 1 && n <= 24) {
            out.vk = static_cast<uint8_t>(VK_F1 + n - 1);
            return true;
        }
    }
    if (lower.size() == 1 && ((lower[0] >= 'a' && lower[0] <= 'z') || (lower[0] >= '0' && lower[0] <= '9'))) {
        out.vk = static_cast<uint8_t>(toupper(lower[0]));
        return true;
    }
    return false;
}

std::vector<std::string> SplitCommas(const std::string& text)
{
    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos <= text.size()) {
        const size_t comma = text.find(',', pos);
        const size_t end = comma == std::string::npos ? text.size() : comma;
        std::string part = text.substr(pos, end - pos);
        while (!part.empty() && isspace(static_cast<unsigned char>(part.front())))
            part.erase(part.begin());
        while (!part.empty() && isspace(static_cast<unsigned char>(part.back())))
            part.pop_back();
        if (!part.empty())
            parts.push_back(part);
        if (comma == std::string::npos)
            break;
        pos = comma + 1;
    }
    return parts;
}

BOOL CALLBACK FindOurWindow(HWND hwnd, LPARAM lParam)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr)
        return TRUE;
    *reinterpret_cast<HWND*>(lParam) = hwnd;
    return FALSE;
}

HWND GameWindow()
{
    HWND found = nullptr;
    EnumWindows(FindOurWindow, reinterpret_cast<LPARAM>(&found));
    return found;
}

// Synthetic input goes to the FOREGROUND window, and Desktop Duplication photographs what is
// VISIBLE, so both raise the game first.
HWND RaiseGameWindow()
{
    HWND hwnd = GameWindow();
    if (hwnd && GetForegroundWindow() != hwnd) {
        SetForegroundWindow(hwnd);
        Sleep(120);
    }
    return hwnd;
}

void SendScanKey(uint8_t vk, bool extended, bool down)
{
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)); // scancode-only: UE3 reads Raw Input
    in.ki.dwFlags = KEYEVENTF_SCANCODE | (extended ? KEYEVENTF_EXTENDEDKEY : 0) | (down ? 0 : KEYEVENTF_KEYUP);
    SendInput(1, &in, sizeof(in));
}

// Accept thread (it sleeps between keys; on the game thread that would stall the frame it drives).
std::string SendInputKeys(const std::vector<KeySpec>& keys, uint32_t holdMs, uint32_t gapMs)
{
    if (!RaiseGameWindow())
        return "[input] game window not found\n";
    for (const KeySpec& k : keys) {
        if (k.mods & InputArbiter::ModCtrl) SendScanKey(VK_CONTROL, false, true);
        if (k.mods & InputArbiter::ModShift) SendScanKey(VK_SHIFT, false, true);
        if (k.mods & InputArbiter::ModAlt) SendScanKey(VK_MENU, false, true);
        SendScanKey(k.vk, k.extended, true);
        Sleep(holdMs);
        SendScanKey(k.vk, k.extended, false);
        if (k.mods & InputArbiter::ModAlt) SendScanKey(VK_MENU, false, false);
        if (k.mods & InputArbiter::ModShift) SendScanKey(VK_SHIFT, false, false);
        if (k.mods & InputArbiter::ModCtrl) SendScanKey(VK_CONTROL, false, false);
        Sleep(gapMs);
    }
    return "sent " + std::to_string(keys.size()) + " key(s) via SendInput\n";
}

// mode=graph: straight into the claim that owns the chord — drives ONLY our layer, works with the
// game in the background, and says per key whether a claim took it.
std::string InjectGraphKeys(const std::vector<KeySpec>& keys)
{
    std::string out;
    for (const KeySpec& k : keys) {
        InputArbiter::KeyEvent down{};
        down.vk = k.vk;
        down.mods = k.mods;
        down.down = true;
        const bool claimed = InputArbiter::InjectSynthetic(down);
        if (claimed) {
            InputArbiter::KeyEvent up = down;
            up.down = false;
            InputArbiter::InjectSynthetic(up);
        }
        out += k.token + ": " + (claimed ? "claimed" : "NOT claimed (this chord reaches the game)") + "\n";
    }
    return out;
}

// mode=game: below every claim, through the game's original window procedure (InjectKey) — the
// game sees an ordinary key even when it is in the background. Game thread.
std::string InjectGameKeys(const std::vector<KeySpec>& keys)
{
    std::string out;
    for (const KeySpec& k : keys) {
        if (k.mods)
            return "[input] mode=game takes bare keys only (no modifiers)\n";
        out += k.token + ": " + (InputArbiter::InjectKey(k.vk) ? "queued" : "FAILED (arbiter not installed)") + "\n";
    }
    return out;
}

std::string ScreenshotText(const std::string& pathParam, bool foreground, int outputOverride)
{
    const std::string path = pathParam.empty() ? gAsiDir + "\\LE1Access-shot.png" : pathParam;
    HWND hwnd = foreground ? RaiseGameWindow() : GameWindow();
    void* monitor = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : nullptr;
    int width = 0, height = 0;
    const std::string error = CaptureScreenToPng(path, monitor, outputOverride, width, height);
    if (!error.empty())
        return error + "\n";
    return path + "\n" + std::to_string(width) + "x" + std::to_string(height) + "\n";
}

// ---- HTTP -----------------------------------------------------------------------------------

struct Request {
    std::string method, path, query, body;
};

std::string UrlDecode(const std::string& in)
{
    std::string out;
    for (size_t i = 0; i < in.size(); i++) {
        if (in[i] == '+') {
            out += ' ';
        } else if (in[i] == '%' && i + 2 < in.size() && isxdigit(static_cast<unsigned char>(in[i + 1]))
                   && isxdigit(static_cast<unsigned char>(in[i + 2]))) {
            const char hex[3] = {in[i + 1], in[i + 2], '\0'};
            out += static_cast<char>(strtoul(hex, nullptr, 16));
            i += 2;
        } else {
            out += in[i];
        }
    }
    return out;
}

std::string QueryParam(const std::string& query, const char* name)
{
    const std::string needle = std::string(name) + "=";
    size_t pos = 0;
    while (pos < query.size()) {
        const size_t amp = query.find('&', pos);
        const size_t end = amp == std::string::npos ? query.size() : amp;
        if (query.compare(pos, needle.size(), needle) == 0)
            return UrlDecode(query.substr(pos + needle.size(), end - pos - needle.size()));
        if (amp == std::string::npos)
            break;
        pos = amp + 1;
    }
    return {};
}

long long QueryInt(const std::string& query, const char* name, long long fallback)
{
    const std::string value = QueryParam(query, name);
    return value.empty() ? fallback : _strtoi64(value.c_str(), nullptr, 10);
}

bool RecvRequest(SOCKET sock, Request& out, int& status)
{
    std::string buf;
    size_t headerEnd = std::string::npos;
    char chunk[2048];
    while (headerEnd == std::string::npos) {
        if (buf.size() > kMaxHeaderBytes) {
            status = 400;
            return false;
        }
        const int n = recv(sock, chunk, sizeof(chunk), 0);
        if (n <= 0) {
            status = 400;
            return false;
        }
        buf.append(chunk, static_cast<size_t>(n));
        headerEnd = buf.find("\r\n\r\n");
    }
    const std::string line = buf.substr(0, buf.find("\r\n"));
    const size_t sp1 = line.find(' ');
    const size_t sp2 = sp1 == std::string::npos ? std::string::npos : line.find(' ', sp1 + 1);
    if (sp2 == std::string::npos) {
        status = 400;
        return false;
    }
    out.method = line.substr(0, sp1);
    const std::string target = line.substr(sp1 + 1, sp2 - sp1 - 1);
    const size_t q = target.find('?');
    out.path = target.substr(0, q);
    out.query = q == std::string::npos ? std::string{} : target.substr(q + 1);

    size_t contentLength = 0;
    std::string headers = buf.substr(0, headerEnd);
    std::transform(headers.begin(), headers.end(), headers.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
    if (const size_t cl = headers.find("content-length:"); cl != std::string::npos)
        contentLength = strtoul(headers.c_str() + cl + 15, nullptr, 10);
    if (contentLength > kMaxBodyBytes) {
        status = 400;
        return false;
    }
    out.body = buf.substr(headerEnd + 4);
    while (out.body.size() < contentLength) {
        const int n = recv(sock, chunk, sizeof(chunk), 0);
        if (n <= 0)
            break;
        out.body.append(chunk, static_cast<size_t>(n));
    }
    return true;
}

// The walk planner's view along a line: the floor under each of n+1 samples (a vertical trace from
// z+up down to z-down) and whether the pawn's box sweeps clear from the previous floor to it.
std::string FloorProbe(const World::Vec& a, const World::Vec& b, int n, float up, float down)
{
    World::PawnShape shape;
    if (!World::Shape(shape))
        return "no player pawn\n";
    char line[256];
    snprintf(line, sizeof line, "pawn r=%.0f hh=%.0f step=%.0f walkZ=%.2f\n", shape.radius, shape.halfHeight,
             shape.maxStep, shape.walkableZ);
    std::string out = line;
    bool havePrev = false;
    World::Vec prev;
    for (int i = 0; i <= n; i++) {
        float t = static_cast<float>(i) / n;
        float x = a.x + (b.x - a.x) * t, y = a.y + (b.y - a.y) * t;
        World::TraceHit h = World::Trace({x, y, a.z + up}, {x, y, a.z - down}, {0, 0, 0}, false);
        if (!h.blocked) {
            snprintf(line, sizeof line, "%3d (%.0f, %.0f)  no floor\n", i, x, y);
            out += line;
            havePrev = false;
            continue;
        }
        World::Vec centre{x, y, h.loc.z + shape.halfHeight};
        snprintf(line, sizeof line, "%3d (%.0f, %.0f)  floor z=%.0f  normalZ=%.2f  [%s %s]", i, x, y, h.loc.z,
                 h.normal.z, h.by ? World::ActorPackage(h.by).c_str() : "-",
                 h.by ? World::ActorLabel(h.by).c_str() : "");
        out += line;
        if (havePrev) {
            snprintf(line, sizeof line, "  dz=%+.0f  %s", centre.z - prev.z,
                     NavGrid::ClearBetween(prev, centre) ? "clear" : "BLOCKED");
            out += line;
        }
        out += "\n";
        prev = centre;
        havePrev = true;
    }
    return out;
}

// Run the walk planner's grid search from the player to a pawn-centre point, all in one frame.
std::string GridPlan(const World::Vec& goal, float reach, bool wide, bool squeeze, bool transition)
{
    World::PlayerView pv;
    if (!World::Player(pv))
        return "no player pawn\n";
    NavGrid::Squeeze(squeeze);
    NavGrid::Begin(pv.pos, goal, reach, wide ? NavGrid::kWideExpansions : NavGrid::kUsualExpansions);
    NavGrid::Squeeze(false);
    NavGrid::Status st = NavGrid::Step(1 << 30);
    static const char* kNames[] = {"idle", "running", "found", "partial", "failed"};
    char line[160];
    snprintf(line, sizeof line, "from (%.0f, %.0f, %.0f): %s\n", pv.pos.x, pv.pos.y, pv.pos.z, kNames[static_cast<int>(st)]);
    std::string out = line;
    for (const World::Vec& p : NavGrid::Path()) {
        snprintf(line, sizeof line, "  (%.0f, %.0f, %.0f)\n", p.x, p.y, p.z);
        out += line;
    }
    if (transition && (st == NavGrid::Status::Partial || st == NavGrid::Status::Failed)) {
        World::Vec landing;
        const auto& path = NavGrid::Path();
        if (NavGrid::DropToTransition(path.empty() ? pv.pos : path.back(), goal, landing)) {
            snprintf(line, sizeof line, "  transition drop to (%.0f, %.0f, %.0f)\n", landing.x, landing.y, landing.z);
            out += line;
        } else {
            out += "  no transition drop\n";
        }
    }
    NavGrid::Cancel();
    return out;
}

// Run the Mako's drive planner from `from` (default: the player) to `goal` in one frame. Hazards as
// auto-drive reads them; the map lands in drivegrid-N.ppm and the verdict in the log.
std::string DrivePlan(bool haveFrom, World::Vec from, const World::Vec& goal, float reach, bool climb)
{
    if (AutoDrive::Driving())
        return "auto drive is running\n";
    if (!haveFrom) {
        World::PlayerView pv;
        if (!World::Player(pv))
            return "no player pawn\n";
        from = pv.pos;
    }
    DriveGrid::Begin(from, goal, reach, World::Hazards(), {}, climb);
    const DriveGrid::Status st = DriveGrid::Step(1 << 30);
    static const char* kNames[] = {"idle", "running", "found", "partial", "failed"};
    char line[200];
    snprintf(line, sizeof line, "from (%.0f, %.0f, %.0f): %s after %d expansions%s\n", from.x, from.y, from.z,
             kNames[static_cast<int>(st)], DriveGrid::Expansions(), DriveGrid::Exhausted() ? " (walled off)" : "");
    std::string out = line;
    for (const World::Vec& p : DriveGrid::Path()) {
        snprintf(line, sizeof line, "  (%.0f, %.0f, %.0f)\n", p.x, p.y, p.z);
        out += line;
    }
    for (const World::ClosedGate& g : World::ClosedGates()) {
        snprintf(line, sizeof line, "closed gate %s at (%.0f, %.0f) half (%.0f, %.0f)%s\n", g.why.c_str(), g.door.x,
                 g.door.y, g.doorExtent.x, g.doorExtent.y,
                 DriveGrid::Touches(g.door, g.doorExtent, 1200.f) ? ", on the edge of the reached area" : "");
        out += line;
    }
    DriveGrid::Cancel();
    return out;
}

// What the scanner sees: every census entity with kind, name, state, position.
std::string CensusText()
{
    static const char* kKinds[] = {"squad", "person", "enemy", "body", "door", "container", "interactive", "mapnote", "vehicle", "obstacle"};
    std::string out;
    char line[400];
    for (const World::Entity& e : World::Census()) {
        snprintf(line, sizeof line, "%-11s (%.0f, %.0f, %.0f) %s%s%s%s%s\n", kKinds[static_cast<int>(e.kind)], e.pos.x,
                 e.pos.y, e.pos.z, e.name.c_str(), e.state.empty() ? "" : " [", e.state.c_str(),
                 e.state.empty() ? "" : "]", e.objective.empty() ? "" : " OBJECTIVE");
        out += line;
    }
    return out.empty() ? "nothing\n" : out;
}

// Every surface a vertical line at (x, y) passes from z+up down to z-down (each trace restarts just
// under the last hit): floors under roofs and arches.
std::string Column(float x, float y, float z, float up, float down)
{
    std::string out;
    char line[200];
    float top = z + up;
    for (int i = 0; i < 12 && top > z - down; i++) {
        World::TraceHit h = World::Trace({x, y, top}, {x, y, z - down}, {0, 0, 0}, false);
        if (!h.blocked)
            break;
        snprintf(line, sizeof line, "z=%.0f normalZ=%.2f [%s]\n", h.loc.z, h.normal.z,
                 h.by ? World::ActorPackage(h.by).c_str() : "-");
        out += line;
        top = h.loc.z - 20.f;
    }
    return out.empty() ? "nothing\n" : out;
}

// Streaming volumes within `range` of the player: box, chunks each state shows (* = not visible).
std::string GatesText(float range, bool haveTarget, const World::Vec& target)
{
    World::PlayerView pv;
    if (!World::Player(pv))
        return "no player pawn\n";
    std::string out;
    char line[200];
    if (haveTarget) {
        World::StreamGate g;
        if (!World::GateToward(pv.pos, target, g))
            return "target not streamed out, or no gate toward it from here\n";
        snprintf(line, sizeof line, "gate toward (%.0f, %.0f, %.0f): centre (%.0f, %.0f, %.0f) half (%.0f, %.0f, %.0f)\n",
                 target.x, target.y, target.z, g.centre.x, g.centre.y, g.centre.z, g.extent.x, g.extent.y, g.extent.z);
        return line + std::string("   ") + g.detail + "\n";
    }
    for (const World::StreamGate& g : World::StreamGates()) {
        float dx = g.centre.x - pv.pos.x, dy = g.centre.y - pv.pos.y, dz = g.centre.z - pv.pos.z;
        if (std::sqrt(dx * dx + dy * dy + dz * dz) > range)
            continue;
        snprintf(line, sizeof line, "%p centre (%.0f, %.0f, %.0f) half (%.0f, %.0f, %.0f) opens %zu%s\n", g.actor,
                 g.centre.x, g.centre.y, g.centre.z, g.extent.x, g.extent.y, g.extent.z, g.missing.size(),
                 World::InGate(g, pv.pos) ? "  PLAYER INSIDE" : "");
        out += line + std::string("   ") + g.detail + "\n";
    }
    return World::StreamingLevelsText() + (out.empty() ? "no streaming volumes in range\n" : out);
}

std::string ElevatorsText()
{
    std::string out = World::InElevator() ? "player is riding an elevator\n" : "";
    char line[400];
    for (const World::Elevator& e : World::Elevators()) {
        snprintf(line, sizeof line,
                 "panel %p at (%.0f, %.0f, %.0f)\n   stop0 (%.0f, %.0f, %.0f) \"%s\"\n   stop1 (%.0f, %.0f, %.0f) \"%s\"\n   %s\n",
                 e.panel, e.panelPos.x, e.panelPos.y, e.panelPos.z, e.stop[0].x, e.stop[0].y, e.stop[0].z,
                 e.label[0].c_str(), e.stop[1].x, e.stop[1].y, e.stop[1].z, e.label[1].c_str(), e.detail.c_str());
        out += line;
    }
    return out.empty() ? "no elevators\n" : out;
}

const char* kUsage =
    "unknown endpoint\n"
    "  GET  /health                 liveness, .asi stamp, game-thread pump age, speech mute\n"
    "  GET  /log?since=N&tail=N     the ASI log ring, cursor-paged\n"
    "  GET  /speech?since=N         everything Speech::Speak was handed, cursor-paged\n"
    "  GET  /status                 map, player, cinematic, plot table, navigator, subtitle, panels\n"
    "  GET  /exec?cmd=<command>     console command via PlayerController.ConsoleCommand (or POST it)\n"
    "                               e.g. AT BIOA_STA00 | CauseEvent X | StreamLevelIn P | slomo 1\n"
    "  GET  /plot?kind=bool|int|float&id=N[&set=V]   read (or write) a plot variable\n"
    "  GET  /remote?name=<event>    fire every live SeqEvent_RemoteEvent with that name\n"
    "  GET  /stream[?state=S&on=1|0]  set a world streaming state; bare: list states\n"
    "  GET  /levels[?pkg=P&load=1|0&visible=1|0]  world streaming levels; with pkg, set their flags\n"
    "  GET  /conversation?end=1    end the current conversation\n"
    "  GET  /nosave[?on=1|0]       block autosaves (auto-on after /exec open or /levels?pkg=)\n"
    "  GET  /invulnerable[?on=1|0] the Mako and Shepard take no damage (MakeInvulnerable)\n"
    "  GET  /teleport?x=&y=&z=  move the player's pawn (or the Mako) there (SetLocation)\n"
    "  GET  /objects?class=X&path=Y&limit=N          live objects (class / full-path substring)\n"
    "  GET  /reflect?out=DIR                        natives.tsv + types.tsv for Ghidra (tools/ghidra)\n"
    "  GET  /flash?handler=H&path=a,b                Flash variables on handler H's panel (strings)\n"
    "  GET  /galaxy[?hover=Tag]                      galaxy map camera + objects; hover moves the crosshair\n"
    "  GET  /floor?ax=&ay=&bx=&by=&z=[&n=20&up=600&down=1200]  floor heights along a line + pawn-box\n"
    "                               sweeps between them (the walk planner's view of the geometry)\n"
    "  GET  /plan?x=&y=&z=[&reach=120]  walk-planner grid search from the player to that pawn-centre point\n"
    "  GET  /driveplan?x=&y=&z=[&fx=&fy=&fz=&reach=1500]  Mako drive planner (from the player or fx..),\n"
    "                               route + closed gates; map in drivegrid-N.ppm\n"
    "  GET  /column?x=&y=&z=[&up=2000&down=2000]  every surface on a vertical line (floors under arches)\n"
    "  GET  /census                what the scanner sees: kind, position, name, state, objective\n"
    "  GET  /gates[?range=4000]     streaming volumes near the player: box, states, chunks (* = not visible)\n"
    "  GET  /gates?x=&y=&z=         the volume the walker would enter first to reach that point\n"
    "  GET  /elevators              every elevator read from its Kismet prefab: panel, stops, labels\n"
    "  GET  /trace?watch=a,b       ProcessEvent trace of functions whose name contains a or b\n"
    "  GET  /trace?since=N          read the trace ring; /trace?watch= (empty) turns it off\n"
    "  GET  /input?keys=Down,Enter  keys: SendInput scancodes to the raised game window (default),\n"
    "                               &mode=graph (into our claims only), &mode=game (game's window\n"
    "                               proc, below claims, works backgrounded); &hold= &gap= ms\n"
    "  GET  /mute?on=1|0            mute the mod's own speech (cutscene capture)\n"
    "  GET  /screenshot[?path=&foreground=0&output=N]  PNG of the game's monitor\n"
    "  GET  /record?out=<base>[&ffmpeg=<exe>&fps=30&vargs=<ffmpeg video args>]  start recording (name gets me1le_)\n"
    "  GET  /option?id=N[&set=V]    BioGamerProfile option (5 = subtitles), in memory\n"
    "  GET  /record?mark=<text> | /record?stop=1 | /record   marker, stop + summary, status\n";

std::string Route(const Request& req, int& status)
{
    // Off-thread endpoints first: they must answer while the game thread is the broken thing.
    if (req.path == "/" || req.path == "/health")
        return HealthText();
    if (req.path == "/speech")
        return RenderRing(gSpeech, QueryInt(req.query, "since", 0));
    if (req.path == "/log") {
        long long base = 0;
        const std::vector<std::string> lines = Log::Recent(base);
        const long long cursor = base + static_cast<long long>(lines.size());
        const long long tail = QueryInt(req.query, "tail", 50);
        return RenderLines(lines, base, QueryInt(req.query, "since", std::max(0LL, cursor - tail)));
    }
    if (req.path == "/mute") {
        Speech::SetMuted(QueryInt(req.query, "on", 1) != 0);
        return std::string("speech ") + (Speech::Muted() ? "MUTED" : "on") + "\n";
    }
    if (req.path == "/trace") {
        if (req.query.find("watch=") != std::string::npos) {
            DevHost::SetTraceWatch(SplitCommas(QueryParam(req.query, "watch")));
            return DevHost::TraceWatchList();
        }
        return RenderRing(gTrace, QueryInt(req.query, "since", 0));
    }
    if (req.path == "/option") {
        const int type = static_cast<int>(QueryInt(req.query, "id", DevHost::kOptionSubtitles));
        const int set = static_cast<int>(QueryInt(req.query, "set", -1));
        return "option " + std::to_string(type) + " = " +
            OnGameThread([type, set] { return std::to_string(DevHost::ProfileOption(type, set)); }) + "\n";
    }
    if (req.path == "/record") {
        // Off-thread: the recorder hooks Present and owns its threads; nothing here touches the engine.
        if (req.query.find("start=") != std::string::npos || req.query.find("out=") != std::string::npos) {
            Recorder::Options o;
            o.base = QueryParam(req.query, "out");
            o.ffmpeg = QueryParam(req.query, "ffmpeg");
            o.fps = static_cast<int>(QueryInt(req.query, "fps", 30));
            const std::string args = QueryParam(req.query, "vargs");
            if (!args.empty()) o.videoArgs = args;
            // Subtitles are kept out of the picture by hiding the subtitle movie clip each frame
            // while recording (DevHost::AfterEvent): the player's option is never touched, since
            // character creation saves options to the profile mid-recording.
            return Recorder::Start(o);
        }
        if (req.query.find("stop=") != std::string::npos)
            return Recorder::Stop();
        if (req.query.find("mark=") != std::string::npos)
            return Recorder::Mark(QueryParam(req.query, "mark"));
        return Recorder::Status();
    }
    if (req.path == "/screenshot")
        return ScreenshotText(QueryParam(req.query, "path"), QueryInt(req.query, "foreground", 1) != 0,
            static_cast<int>(QueryInt(req.query, "output", -1)));
    if (req.path == "/input") {
        const std::string spec = QueryParam(req.query, "keys");
        if (spec.empty()) {
            status = 400;
            return "usage: /input?keys=Down,Down,Enter[&mode=graph|game][&hold=ms][&gap=ms]\n"
                   "  names: Up Down Left Right Home End PageUp PageDown Insert Delete Enter Esc Space\n"
                   "         Tab Backspace Comma Period Tilde F1-F24 A-Z 0-9; modifiers Ctrl+ Shift+ Alt+\n";
        }
        std::vector<KeySpec> keys;
        for (const std::string& token : SplitCommas(spec)) {
            KeySpec k;
            if (!ParseKeySpec(token, k)) {
                status = 400;
                return "[input] unrecognised key: " + token + "\n";
            }
            k.token = token;
            keys.push_back(k);
        }
        const std::string mode = QueryParam(req.query, "mode");
        if (mode == "graph")
            return InjectGraphKeys(keys); // the claim queue is locked; any thread
        if (mode == "game")
            return OnGameThread([keys] { return InjectGameKeys(keys); });
        return SendInputKeys(keys, static_cast<uint32_t>(QueryInt(req.query, "hold", 40)),
            static_cast<uint32_t>(QueryInt(req.query, "gap", 90)));
    }

    // Game-thread endpoints.
    if (req.path == "/status")
        return OnGameThread(StatusText);
    if (req.path == "/exec") {
        std::string cmd = req.body.empty() ? QueryParam(req.query, "cmd") : req.body;
        while (!cmd.empty() && (cmd.back() == '\n' || cmd.back() == '\r'))
            cmd.pop_back();
        if (cmd.empty()) {
            status = 400;
            return "usage: /exec?cmd=<console command>   (or POST the command as the body)\n";
        }
        const std::string result = OnGameThread([cmd] { return DevHost::Console(cmd); });
        return result.empty() ? "(ran; ConsoleCommand returned nothing)\n" : result + "\n";
    }
    if (req.path == "/plot") {
        const std::string kind = QueryParam(req.query, "kind").empty() ? "bool" : QueryParam(req.query, "kind");
        const int id = static_cast<int>(QueryInt(req.query, "id", -1));
        if (id < 0) {
            status = 400;
            return "usage: /plot?kind=bool|int|float&id=N[&set=V]\n";
        }
        const std::string set = QueryParam(req.query, "set");
        return OnGameThread([kind, id, set] { return DevHost::Plot(kind, id, set); });
    }
    if (req.path == "/remote") {
        const std::string name = QueryParam(req.query, "name");
        if (name.empty()) {
            status = 400;
            return "usage: /remote?name=<remote event name>\n";
        }
        const bool force = QueryInt(req.query, "force", 0) != 0;
        return OnGameThread([name, force] { return DevHost::RemoteEvent(name, force); });
    }
    if (req.path == "/stream") {
        const std::string state = QueryParam(req.query, "state");
        const bool on = QueryInt(req.query, "on", 1) != 0;
        return OnGameThread([state, on] { return DevHost::Stream(state, on); });
    }
    if (req.path == "/levels") {
        const std::string pkg = QueryParam(req.query, "pkg");
        const int load = QueryInt(req.query, "load", -1);
        const int visible = QueryInt(req.query, "visible", -1);
        return OnGameThread([pkg, load, visible] { return DevHost::Levels(pkg, load, visible); });
    }
    if (req.path == "/teleport") {
        const std::string xs = QueryParam(req.query, "x"), ys = QueryParam(req.query, "y"), zs = QueryParam(req.query, "z");
        if (xs.empty() || ys.empty() || zs.empty())
            return "usage: /teleport?x=&y=&z= (moves the player's pawn or vehicle there)\n";
        const float x = std::stof(xs), y = std::stof(ys), z = std::stof(zs);
        return OnGameThread([x, y, z] { return DevHost::Teleport(x, y, z); });
    }
    if (req.path == "/invulnerable") {
        const int on = QueryInt(req.query, "on", -1);
        return OnGameThread([on] { return DevHost::Invulnerable(on); });
    }
    if (req.path == "/nosave") {
        const int on = QueryInt(req.query, "on", -1);
        return OnGameThread([on] { return DevHost::NoSave(on); });
    }
    if (req.path == "/conversation") {
        if (QueryInt(req.query, "end", 0) == 0)
            return "usage: /conversation?end=1 (ends the current conversation)\n";
        return OnGameThread([] { return DevHost::EndConversation(); });
    }
    if (req.path == "/reflect") {
        const std::string out = QueryParam(req.query, "out");
        if (out.empty())
            return "usage: /reflect?out=<directory> (writes natives.tsv and types.tsv there)\n";
        return OnGameThread([out] { return DevHost::DumpReflection(out); });
    }
    if (req.path == "/objects") {
        const std::string cls = QueryParam(req.query, "class"), path = QueryParam(req.query, "path");
        const int limit = static_cast<int>(QueryInt(req.query, "limit", 200));
        return OnGameThread([cls, path, limit] { return DevHost::Objects(cls, path, limit); });
    }
    if (req.path == "/sweep") { // one box sweep a->b (half-size ex,ey,ez), actors on: what it hits
        auto f = [&](const char* k, float d) {
            const std::string v = QueryParam(req.query, k);
            return v.empty() ? d : std::strtof(v.c_str(), nullptr);
        };
        const World::Vec a{f("ax", 0), f("ay", 0), f("az", 0)}, b{f("bx", 0), f("by", 0), f("bz", 0)},
            ext{f("ex", 30), f("ey", 30), f("ez", 88)};
        return OnGameThread([a, b, ext] {
            World::TraceHit h = World::Trace(a, b, ext, true);
            char line[320];
            snprintf(line, sizeof line, "%s at (%.0f, %.0f, %.0f) normal (%.2f, %.2f, %.2f) by %s [%s] soft=%d\n",
                     h.blocked ? "HIT" : "clear", h.loc.x, h.loc.y, h.loc.z, h.normal.x, h.normal.y, h.normal.z,
                     h.by ? World::ActorLabel(h.by).c_str() : "-", h.by ? World::ActorPackage(h.by).c_str() : "-",
                     h.soft ? 1 : 0);
            return std::string(line);
        });
    }
    if (req.path == "/floor") {
        auto f = [&](const char* k, float d) {
            const std::string v = QueryParam(req.query, k);
            return v.empty() ? d : std::strtof(v.c_str(), nullptr);
        };
        const World::Vec a{f("ax", 0), f("ay", 0), f("z", 0)}, b{f("bx", 0), f("by", 0), f("z", 0)};
        const int n = std::clamp(static_cast<int>(QueryInt(req.query, "n", 20)), 1, 200);
        const float up = f("up", 600), down = f("down", 1200);
        return OnGameThread([a, b, n, up, down] { return FloorProbe(a, b, n, up, down); });
    }
    if (req.path == "/elevators")
        return OnGameThread(ElevatorsText);
    if (req.path == "/gates") {
        const float range = static_cast<float>(QueryInt(req.query, "range", 4000));
        const bool haveTarget = !QueryParam(req.query, "x").empty();
        const World::Vec target{std::strtof(QueryParam(req.query, "x").c_str(), nullptr),
                                std::strtof(QueryParam(req.query, "y").c_str(), nullptr),
                                std::strtof(QueryParam(req.query, "z").c_str(), nullptr)};
        return OnGameThread([range, haveTarget, target] { return GatesText(range, haveTarget, target); });
    }
    if (req.path == "/plan") {
        auto f = [&](const char* k, float d) {
            const std::string v = QueryParam(req.query, k);
            return v.empty() ? d : std::strtof(v.c_str(), nullptr);
        };
        const World::Vec goal{f("x", 0), f("y", 0), f("z", 0)};
        const float reach = f("reach", 120);
        const bool wide = !QueryParam(req.query, "wide").empty();
        const bool squeeze = !QueryParam(req.query, "squeeze").empty();
        const bool transition = QueryParam(req.query, "transition") == "1";
        return OnGameThread([=] { return GridPlan(goal, reach, wide, squeeze, transition); });
    }
    if (req.path == "/census")
        return OnGameThread(CensusText);
    if (req.path == "/driveplan" || req.path == "/column") {
        auto f = [&](const char* k, float d) {
            const std::string v = QueryParam(req.query, k);
            return v.empty() ? d : std::strtof(v.c_str(), nullptr);
        };
        if (req.path == "/column") {
            const float x = f("x", 0), y = f("y", 0), z = f("z", 0), up = f("up", 2000), down = f("down", 2000);
            return OnGameThread([x, y, z, up, down] { return Column(x, y, z, up, down); });
        }
        const bool haveFrom = !QueryParam(req.query, "fx").empty();
        const World::Vec from{f("fx", 0), f("fy", 0), f("fz", 0)}, goal{f("x", 0), f("y", 0), f("z", 0)};
        const float reach = f("reach", 1500);
        const bool climb = !QueryParam(req.query, "climb").empty();
        return OnGameThread(
            [haveFrom, from, goal, reach, climb] { return DrivePlan(haveFrom, from, goal, reach, climb); });
    }
    if (req.path == "/flash") {
        const std::string handler = QueryParam(req.query, "handler"), paths = QueryParam(req.query, "path");
        if (handler.empty() || paths.empty()) {
            status = 400;
            return "usage: /flash?handler=<BioSFHandler_X>&path=<var>[,<var>...]\n";
        }
        return OnGameThread([handler, paths] { return DevHost::Flash(handler, paths); });
    }
    if (req.path == "/galaxy") {
        const std::string hover = QueryParam(req.query, "hover");
        return OnGameThread([hover] {
            if (hover.empty())
                return Galaxy::Dump();
            for (const Galaxy::Object& o : Galaxy::Objects())
                if (o.tag == hover)
                    return std::string(Galaxy::MoveCrosshair(o.actor) ? "moved\n" : "move failed\n");
            return "no object tagged " + hover + "\n";
        });
    }

    status = 404;
    return kUsage;
}

void SendAll(SOCKET sock, const char* data, size_t len)
{
    size_t sent = 0;
    while (sent < len) {
        const int n = send(sock, data + sent, static_cast<int>(std::min<size_t>(len - sent, 1 << 20)), 0);
        if (n <= 0)
            return;
        sent += static_cast<size_t>(n);
    }
}

void SendResponse(SOCKET sock, int status, const std::string& body)
{
    const char* reason = status == 200 ? "OK" : status == 400 ? "Bad Request" : status == 404 ? "Not Found" : "Internal Server Error";
    const std::string head = "HTTP/1.1 " + std::to_string(status) + " " + reason
        + "\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: " + std::to_string(body.size())
        + "\r\nConnection: close\r\n\r\n";
    SendAll(sock, head.data(), head.size());
    SendAll(sock, body.data(), body.size());
}

// Serial, one request per connection: a dev harness needs no concurrency, and one thread keeps
// the shutdown reasoning trivial under the loader lock.
void AcceptLoop()
{
    while (!gStopping.load()) {
        const SOCKET client = accept(gListener, nullptr, nullptr);
        if (client == INVALID_SOCKET)
            continue;
        gClient.store(client);
        DWORD recvTimeoutMs = 5000;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&recvTimeoutMs), sizeof(recvTimeoutMs));
        Request req;
        int status = 200;
        if (!RecvRequest(client, req, status)) {
            SendResponse(client, status, "bad request\n");
        } else {
            std::string body;
            try {
                body = Route(req, status);
            } catch (const std::exception& e) {
                status = 500;
                body = std::string("[handler error] ") + e.what() + "\n";
            } catch (...) {
                status = 500;
                body = "[handler error]\n";
            }
            SendResponse(client, status, body);
        }
        const SOCKET mine = gClient.exchange(INVALID_SOCKET);
        if (mine != INVALID_SOCKET)
            closesocket(mine);
    }
}

} // namespace

void RecordTrace(const std::string& line) { gTrace.Push(line); }

void Start(const std::string& asiDir)
{
    if (gEnabled.load() || gThread.joinable())
        return;
    gAsiStamp = AsiStamp();
    const std::string marker = asiDir + "\\LE1Access.devserver";
    {
        std::ifstream probe(marker);
        if (!probe) {
            LOG_INFO("Dev server: disarmed (no marker file at %s)", marker.c_str());
            return;
        }
        long value = 0;
        if (probe >> value && value >= 1024 && value <= 65535)
            gPort = static_cast<uint16_t>(value);
    }
    gAsiDir = asiDir;

    WSADATA wsaData{};
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        LOG_ERROR("Dev server: WSAStartup failed");
        return;
    }
    gWsaInitialized = true;
    gListener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(gPort);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // loopback only
    if (gListener == INVALID_SOCKET || bind(gListener, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR
        || listen(gListener, 4) == SOCKET_ERROR) {
        LOG_ERROR("Dev server: bind/listen on 127.0.0.1:%u failed (WSA error %d)", static_cast<unsigned>(gPort), WSAGetLastError());
        if (gListener != INVALID_SOCKET)
            closesocket(gListener);
        gListener = INVALID_SOCKET;
        WSACleanup();
        gWsaInitialized = false;
        return;
    }
    Speech::SetObserver(OnSpeak);
    gStopping.store(false);
    gThread = std::thread(AcceptLoop);
    gEnabled.store(true);
    LOG_INFO("Dev server listening on 127.0.0.1:%u", static_cast<unsigned>(gPort));
}

void Stop(bool exiting)
{
    if (!gThread.joinable())
        return;
    Speech::SetObserver(nullptr);
    {
        std::lock_guard<std::mutex> lock(gJobsLock);
        gStopping.store(true);
        for (auto& job : gJobs)
            FinishJob(job, "[shutdown]\n");
        gJobs.clear();
    }
    if (gListener != INVALID_SOCKET) {
        closesocket(gListener); // unblocks accept()
        gListener = INVALID_SOCKET;
    }
    if (const SOCKET client = gClient.exchange(INVALID_SOCKET); client != INVALID_SOCKET)
        closesocket(client);
    // At process exit Stop runs under the loader lock, and an exiting thread needs that lock:
    // BOUNDED wait. A hot reload unloads this code next, so there the thread must be gone.
    if (!exiting || WaitForSingleObject(gThread.native_handle(), 1000) == WAIT_OBJECT_0)
        gThread.join();
    else
        gThread.detach();
    if (gWsaInitialized) {
        WSACleanup();
        gWsaInitialized = false;
    }
    gEnabled.store(false);
}

void Pump()
{
    if (!gEnabled.load(std::memory_order_relaxed))
        return;
    gLastPumpMs.store(GetTickCount64(), std::memory_order_relaxed);
    std::vector<std::shared_ptr<Job>> jobs;
    {
        std::lock_guard<std::mutex> lock(gJobsLock);
        if (gJobs.empty())
            return;
        const size_t take = std::min(gJobs.size(), kMaxJobsPerPump);
        jobs.assign(gJobs.begin(), gJobs.begin() + take);
        gJobs.erase(gJobs.begin(), gJobs.begin() + take);
    }
    for (auto& job : jobs) {
        std::string result;
        try {
            result = job->work();
        } catch (const std::exception& e) {
            result = std::string("[host error] ") + e.what() + "\n";
        } catch (...) {
            result = "[host error]\n";
        }
        FinishJob(job, std::move(result));
    }
}

} // namespace DevServer

#endif // LE1ACCESS_DEVSERVER
