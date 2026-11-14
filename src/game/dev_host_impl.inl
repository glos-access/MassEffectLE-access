// DevHost — the engine half of the dev harness (src/dev/dev_server.h). Included by plugin.cpp
// ONLY, after game_ui_impl.inl: it reuses GameUI's string and call helpers, and like them calls
// the ORIGINAL ProcessEvent with the SDK's own parameter structs (never the generated wrappers,
// which rewrite UFunction::FunctionFlags around every call).
//
// GAME THREAD ONLY.

#ifdef LE1ACCESS_DEVSERVER

#include "../dev/dev_server.h"
#include "../dev/recorder.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <mutex>
#include <unordered_map>

namespace DevHost {

namespace {

std::string Lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
    return s;
}

bool IsDefault(UObject* obj)
{
    return strncmp(obj->Name.GetName(), "Default__", 9) == 0;
}

// Newest live, non-default instance of exactly-or-derived class. GObjects order is creation
// order, so walking backward finds the current world's object first after a map change.
template <typename T>
T* FindLive()
{
    TArray<UObject*>* objs = UObject::GObjObjects();
    if (!objs)
        return nullptr;
    for (int i = objs->Count - 1; i >= 0; i--) {
        UObject* o = objs->Data[i];
        if (o && o->Class && o->IsA(T::StaticClass()) && !IsDefault(o))
            return static_cast<T*>(o);
    }
    return nullptr;
}

ABioWorldInfo* World() { return FindLive<ABioWorldInfo>(); }

APlayerController* LocalPC(AActor* world)
{
    if (!world)
        return nullptr;
    AActor_execGetALocalPlayerController_Parms p{};
    if (!GameUI::Call(world, "Function Engine.Actor.GetALocalPlayerController", &p))
        return nullptr;
    return p.ReturnValue;
}

UBioGlobalVariableTable* Plots(ABioWorldInfo* world)
{
    if (!world)
        return nullptr;
    ABioWorldInfo_execGetGlobalVariables_Parms p{};
    if (!GameUI::Call(world, "Function SFXGame.BioWorldInfo.GetGlobalVariables", &p))
        return nullptr;
    return p.ReturnValue;
}

std::mutex gWatchLock;
std::vector<std::string> gWatch; // lowercased substrings
std::atomic<bool> gWatching{false};
std::atomic<unsigned> gWatchGeneration{0};  // bumped per watch change: the script-call cache drops

// Script calls (ProcessInternal) run thousands of times a frame: the substring match is made once
// per function and remembered until the watch list changes. Game thread only.
std::unordered_map<void*, bool> gScriptMatch;
unsigned gScriptMatchGeneration = 0;

} // namespace

std::string Status()
{
    std::string out;
    char buf[256];
    ABioWorldInfo* world = World();
    if (!world)
        return "world: none (front end / loading?)\n";

    AWorldInfo_execGetMapName_Parms mp{};
    mp.bIncludePrefix = 1;
    GameUI::Call(world, "Function Engine.WorldInfo.GetMapName", &mp);
    out += "map: " + GameUI::TakeFString(mp.ReturnValue) + "\n";
    snprintf(buf, sizeof(buf), "world: %s\n", world->GetFullName(false));
    out += buf;

    APlayerController* pc = LocalPC(world);
    if (!pc) {
        out += "player-controller: none\n";
    } else {
        snprintf(buf, sizeof(buf), "player-controller: %s cinematic=%d cheats=%s\n",
            pc->Name.GetName(), pc->bCinematicMode ? 1 : 0,
            pc->CheatManager ? pc->CheatManager->Class->Name.GetName() : "none");
        out += buf;
        if (APawn* pawn = pc->Pawn) {
            snprintf(buf, sizeof(buf), "pawn: %s at (%.0f, %.0f, %.0f) yaw %d\n", pawn->GetFullName(false),
                pawn->Location.X, pawn->Location.Y, pawn->Location.Z, pawn->Rotation.Yaw);
            out += buf;
        } else {
            out += "pawn: none\n";
        }
    }
    out += std::string("plot table: ") + (Plots(world) ? "yes" : "NO") + "\n";
    return out;
}

std::string Console(const std::string& cmd)
{
    APlayerController* pc = LocalPC(World());
    if (!pc)
        return "[exec] no local player controller\n";
    GameUI::BorrowedFString command(cmd);
    APlayerController_execConsoleCommand_Parms p{};
    p.Command = command.value;
    p.bWriteToLog = 1;
    if (!GameUI::Call(pc, "Function Engine.PlayerController.ConsoleCommand", &p))
        return "[exec] ConsoleCommand not found\n";
    std::string result = GameUI::TakeFString(p.ReturnValue);
    LOG_INFO("DevHost exec: %s -> \"%s\"", cmd.c_str(), result.c_str());
    return result;
}

void AfterEvent(void* object, void* function)
{
    // While recording, keep subtitles out of the picture without touching the player's option:
    // BioSFHandler_Conversation.Update (an event, once per frame) is what calls the movie's
    // setSubtitle; hiding right after it runs is before the frame is drawn. Update itself only
    // re-shows on a new line, so this is one GFx call per frame only while a line is up.
    static UFunction* convUpdate = nullptr;
    if (!convUpdate) {
        static unsigned tries = 0;
        if ((++tries % 4096) != 1) return;
        convUpdate = UObject::FindObject<UFunction>(const_cast<char*>("Function SFXGame.BioSFHandler_Conversation.Update"));
        if (!convUpdate) return;
    }
    if (function != convUpdate || !object || !Recorder::Active())
        return;
    auto* handler = static_cast<UBioSFHandler*>(object);
    if (handler->oPanel && !GameUI::CurrentSubtitle().text.empty())
        GameUI::FlashInvoke(handler->oPanel, "HideSubtitle");
}

int ProfileOption(int type, int set)
{
    // The profile is a single transient object; BioWorldInfo.GetBioGamerProfile returned None from
    // the main menu (two worlds live there: entrymenu and BIOG_UIWorld).
    struct { UBioGamerProfile* ReturnValue; } p{FindLive<UBioGamerProfile>()};
    if (!p.ReturnValue)
        return -1;
    if (set >= 0) {
        // In memory only (as the options page's Apply, before its profile save).
        UBioGamerProfile_execSetOption_Parms s{};
        s.i_nOptionType = type;
        s.i_nOptionValue = set;
        s.i_bSuppressUpdate = 0;
        GameUI::Call(p.ReturnValue, "Function SFXGame.BioGamerProfile.SetOption", &s);
    }
    UBioGamerProfile_execGetOption_Parms g{};
    g.i_nOptionType = type;
    GameUI::Call(p.ReturnValue, "Function SFXGame.BioGamerProfile.GetOption", &g);
    return g.i_nOptionValue;
}

std::string Plot(const std::string& kind, int index, const std::string& set)
{
    UBioGlobalVariableTable* table = Plots(World());
    if (!table)
        return "[plot] no plot table (no world yet?)\n";
    char buf[160];
    const char* pre = "Function SFXGame.BioGlobalVariableTable.";
    if (kind == "bool") {
        if (!set.empty()) {
            UBioGlobalVariableTable_execSetBool_Parms s{};
            s.nIndex = index;
            s.bValue = (set != "0" && set != "false") ? 1 : 0;
            GameUI::Call(table, (std::string(pre) + "SetBool").c_str(), &s);
        }
        UBioGlobalVariableTable_execGetBool_Parms g{};
        g.nIndex = index;
        GameUI::Call(table, (std::string(pre) + "GetBool").c_str(), &g);
        snprintf(buf, sizeof(buf), "bool %d = %d\n", index, g.ReturnValue ? 1 : 0);
    } else if (kind == "int") {
        if (!set.empty()) {
            UBioGlobalVariableTable_execSetInt_Parms s{};
            s.nIndex = index;
            s.nValue = atoi(set.c_str());
            GameUI::Call(table, (std::string(pre) + "SetInt").c_str(), &s);
        }
        UBioGlobalVariableTable_execGetInt_Parms g{};
        g.nIndex = index;
        GameUI::Call(table, (std::string(pre) + "GetInt").c_str(), &g);
        snprintf(buf, sizeof(buf), "int %d = %d\n", index, g.ReturnValue);
    } else if (kind == "float") {
        if (!set.empty()) {
            UBioGlobalVariableTable_execSetFloat_Parms s{};
            s.nIndex = index;
            s.fValue = static_cast<float>(atof(set.c_str()));
            GameUI::Call(table, (std::string(pre) + "SetFloat").c_str(), &s);
        }
        UBioGlobalVariableTable_execGetFloat_Parms g{};
        g.nIndex = index;
        GameUI::Call(table, (std::string(pre) + "GetFloat").c_str(), &g);
        snprintf(buf, sizeof(buf), "float %d = %g\n", index, g.ReturnValue);
    } else {
        return "[plot] kind must be bool, int or float\n";
    }
    return buf;
}

std::string RemoteEvent(const std::string& name)
{
    ABioWorldInfo* world = World();
    APlayerController* pc = LocalPC(world);
    AActor* instigator = pc && pc->Pawn ? static_cast<AActor*>(pc->Pawn) : static_cast<AActor*>(pc);
    const std::string want = Lower(name);
    std::string out;
    int found = 0;
    TArray<UObject*>* objs = UObject::GObjObjects();
    for (int i = 0; objs && i < objs->Count; i++) {
        UObject* o = objs->Data[i];
        if (!o || !o->Class || !o->IsA(USeqEvent_RemoteEvent::StaticClass()) || IsDefault(o))
            continue;
        auto* ev = static_cast<USeqEvent_RemoteEvent*>(o);
        if (Lower(ev->EventName.GetName()) != want)
            continue;
        found++;
        USequenceEvent_execCheckActivate_Parms p{};
        p.InOriginator = world;
        p.InInstigator = instigator;
        GameUI::Call(ev, "Function Engine.SequenceEvent.CheckActivate", &p);
        out += std::string(p.ReturnValue ? "fired   " : "refused ") + ev->GetFullName(false) + "\n";
    }
    if (!found)
        out = "[remote] no live SeqEvent_RemoteEvent named " + name + " (is its level streamed in?)\n";
    LOG_INFO("DevHost remote event %s: %d listener(s)", name.c_str(), found);
    return out;
}

std::string Stream(const std::string& state, bool on)
{
    ABioWorldInfo* world = World();
    if (!world)
        return "[stream] no world\n";
    std::string out;
    const std::string want = Lower(state);

    // The FName comes from a BioTriggerStream's own state table: no name-pool lookup of our own.
    FName name{};
    bool haveName = false;
    TArray<UObject*>* objs = UObject::GObjObjects();
    UBioSeqAct_SetStreamingState* op = nullptr;
    for (int i = 0; objs && i < objs->Count; i++) {
        UObject* o = objs->Data[i];
        if (!o || !o->Class || IsDefault(o))
            continue;
        if (o->IsA(ABioTriggerStream::StaticClass())) {
            auto* t = static_cast<ABioTriggerStream*>(o);
            for (int s = 0; s < t->StreamingStates.Count; s++) {
                const FBioStreamingState& st = t->StreamingStates.Data[s];
                if (state.empty()) {
                    out += std::string("  ") + st.StateName.GetName() + "  (in " + st.InChunkName.GetName() + ")\n";
                } else if (!haveName && Lower(st.StateName.GetName()) == want) {
                    name = st.StateName;
                    haveName = true;
                }
            }
        } else if (!op && o->IsA(UBioSeqAct_SetStreamingState::StaticClass())) {
            op = static_cast<UBioSeqAct_SetStreamingState*>(o);
        }
    }
    if (state.empty()) {
        out = "trigger states:\n" + out + "enabled world states:\n";
        for (int i = 0; i < world->m_WorldStreamingStates.Count; i++)
            if (world->m_WorldStreamingStates.Data[i].Enabled)
                out += std::string("  ") + world->m_WorldStreamingStates.Data[i].Name.GetName() + "\n";
        return out;
    }
    if (!haveName)
        return "[stream] no BioTriggerStream in this world declares state " + state + "\n";
    if (!op)
        return "[stream] no live BioSeqAct_SetStreamingState to borrow\n";

    // Borrow a live op: point it at our state, run its own Activated (which sets
    // BioWorldInfo.m_WorldStreamingStates and Retouches a trigger), then put it back.
    const FName oldName = op->StateName;
    const unsigned long oldValue = op->NewValue;
    op->StateName = name;
    op->NewValue = on ? 1 : 0;
    unsigned char frame[64] = {}; // Activated takes no parameters; its locals live in the engine's frame
    GameUI::Call(op, "Function SFXGame.BioSeqAct_SetStreamingState.Activated", frame);
    op->StateName = oldName;
    op->NewValue = oldValue;
    LOG_INFO("DevHost stream %s -> %d", state.c_str(), on ? 1 : 0);
    return "state " + state + (on ? " ON" : " OFF") + " (via " + op->GetFullName(false) + ")\n";
}

std::string Objects(const std::string& classFilter, const std::string& pathFilter, int limit)
{
    const std::string cf = Lower(classFilter), pf = Lower(pathFilter);
    std::string out;
    int shown = 0, matched = 0;
    TArray<UObject*>* objs = UObject::GObjObjects();
    for (int i = 0; objs && i < objs->Count; i++) {
        UObject* o = objs->Data[i];
        if (!o || !o->Class || IsDefault(o))
            continue;
        if (!cf.empty() && Lower(o->Class->Name.GetName()).find(cf) == std::string::npos)
            continue;
        std::string path = o->GetFullName(false);
        if (!pf.empty() && Lower(path).find(pf) == std::string::npos)
            continue;
        matched++;
        if (shown < limit) {
            char buf[64];
            snprintf(buf, sizeof(buf), "%p ", static_cast<void*>(o));
            out += buf + std::string(o->Class->Name.GetName()) + " " + path;
            if (o->IsA(AActor::StaticClass())) {
                // Where it is (for SetLocation) and its tag (what Kismet finds it by).
                auto* a = static_cast<AActor*>(o);
                char at[160];
                snprintf(at, sizeof(at), " at (%.0f %.0f %.0f) tag=%s", a->Location.X, a->Location.Y,
                         a->Location.Z, a->Tag.GetName());
                out += at;
            }
            out += "\n";
            shown++;
        }
    }
    out += std::to_string(matched) + " matched" + (matched > shown ? " (list truncated)" : "") + "\n";
    return out;
}

std::string Flash(const std::string& handler, const std::string& paths)
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler(handler.c_str());
    if (!info.panel)
        return "[flash] no live panel with handler " + handler + "\n";
    std::string out;
    size_t start = 0;
    while (start <= paths.size()) {
        size_t comma = paths.find(',', start);
        std::string path = paths.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        if (!path.empty())
            out += path + " = " + (GameUI::FlashAvailable(info.panel, path) ? GameUI::FlashString(info.panel, path)
                                                                               : std::string("(unavailable)")) + "\n";
        if (comma == std::string::npos)
            break;
        start = comma + 1;
    }
    return out;
}

void SetTraceWatch(const std::vector<std::string>& substrings)
{
    std::lock_guard lock(gWatchLock);
    gWatch.clear();
    for (const std::string& s : substrings)
        if (!s.empty())
            gWatch.push_back(Lower(s));
    gWatching.store(!gWatch.empty());
    gWatchGeneration.fetch_add(1);
}

std::string TraceWatchList()
{
    std::lock_guard lock(gWatchLock);
    std::string out = "watch:";
    for (const std::string& s : gWatch)
        out += " " + s;
    return out + "\n";
}

namespace {

bool WatchMatches(UStruct* fn)
{
    const std::string name = Lower(fn->Name.GetName());
    std::lock_guard lock(gWatchLock);
    return std::any_of(gWatch.begin(), gWatch.end(), [&](const std::string& w) { return name.find(w) != std::string::npos; });
}

void RecordCall(void* object, UStruct* fn, const char* via);

} // namespace

void ObserveEvent(void* object, void* function)
{
    if (!gWatching.load(std::memory_order_relaxed) || !function)
        return;
    if (WatchMatches(static_cast<UFunction*>(function)))
        RecordCall(object, static_cast<UFunction*>(function), "");
}

// Script-to-script calls (ProcessInternal), tagged [script] in the trace.
void ObserveScript(void* object, void* node)
{
    if (!gWatching.load(std::memory_order_relaxed) || !node)
        return;
    if (const unsigned gen = gWatchGeneration.load(); gen != gScriptMatchGeneration) {
        gScriptMatch.clear();
        gScriptMatchGeneration = gen;
    }
    auto [it, fresh] = gScriptMatch.try_emplace(node, false);
    if (fresh)
        it->second = WatchMatches(static_cast<UStruct*>(node));
    if (it->second)
        RecordCall(object, static_cast<UStruct*>(node), "[script] ");
}

namespace {

void RecordCall(void* object, UStruct* fn, const char* via)
{
    // GetFullName returns a shared static buffer: copy each before the next call.
    std::string fnName = via + std::string(fn->GetFullName(false));
    std::string ctx = object ? static_cast<UObject*>(object)->GetFullName(true) : "<null>";
    char stamp[32];
    snprintf(stamp, sizeof(stamp), "%llu ", static_cast<unsigned long long>(GetTickCount64()));
    DevServer::RecordTrace(stamp + fnName + "  on  " + ctx);
    // While recording, the trace doubles as the capture's event log: cut points come from these.
    if (Recorder::Active())
        Recorder::Mark(fnName + "  on  " + ctx);
}

} // namespace

} // namespace DevHost

#endif // LE1ACCESS_DEVSERVER
