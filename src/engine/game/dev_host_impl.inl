// DevHost — the engine half of the dev harness (src/engine/dev/dev_server.h). Included by plugin.cpp
// ONLY, after game_ui_impl.inl: it reuses GameUI's string and call helpers, and like them calls
// the ORIGINAL ProcessEvent with the SDK's own parameter structs (never the generated wrappers,
// which rewrite UFunction::FunctionFlags around every call).
//
// GAME THREAD ONLY.

#ifdef LE1ACCESS_DEVSERVER

#include "dev/dev_server.h"
#include "dev/recorder.h"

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
        if (o && o->Class && o->IsA(GameClassOf<T>()) && !IsDefault(o))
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
    GameUI::BorrowedFString command(cmd);
    if (Lower(cmd).rfind("open ", 0) == 0)
        NoSave(1);  // a map opened from here has no career: an autosave would crash the game
    if (!pc) {
        // A map with no player start (a cutscene level opened on its own) spawns no controller:
        // the viewport's console still reaches the engine (open, exit, ...), not the cheat execs.
        UGameViewportClient* viewport = FindLive<UGameViewportClient>();
        if (!viewport)
            return "[exec] no local player controller, no game viewport\n";
        UGameViewportClient_execConsoleCommand_Parms vp{};
        vp.Command = command.value;
        if (!GameUI::Call(viewport, "Function Engine.GameViewportClient.ConsoleCommand", &vp))
            return "[exec] GameViewportClient.ConsoleCommand not found\n";
        std::string result = GameUI::TakeFString(vp.ReturnValue);
        LOG_INFO("DevHost exec (viewport): %s -> \"%s\"", cmd.c_str(), result.c_str());
        return "(no player controller: ran through the viewport)\n" + result;
    }
    APlayerController_execConsoleCommand_Parms p{};
    p.Command = command.value;
    p.bWriteToLog = 1;
    if (!GameUI::Call(pc, "Function Engine.PlayerController.ConsoleCommand", &p))
        return "[exec] ConsoleCommand not found\n";
    std::string result = GameUI::TakeFString(p.ReturnValue);
    LOG_INFO("DevHost exec: %s -> \"%s\"", cmd.c_str(), result.c_str());
    return result;
}

namespace {

// The second subtitle system: BioSubtitles, drawn on the canvas at the top of the screen, carries
// the lines a cutscene plays outside a conversation (Joker in the Citadel arrival). While
// recording, its render mode is held at NONE (re-checked every frame after the world tick, before
// the frame is drawn); the mode is restored at the end.
UBioSubtitles* gSubs = nullptr;
int gSubsSavedMode = -1;

// The third system: the engine's own subtitle manager, fed natively by sounds whose wave carries
// subtitles (a Matinee sound track over the arrival's Bink shots: Joker, Citadel control). No
// script sees it; GEngine.bSubtitlesForcedOff stops it drawing. In memory only, restored at stop.
UEngine* gEngineForced = nullptr;

void HoldEngineSubtitles(bool recording)
{
    // The FaceOnlyVO lines over Bink shots draw on the render thread past both switches: hidden
    // through the nodes themselves (GameUI keeps the list and restores them).
    static bool sVoHidden = false;
    if (recording != sVoHidden) {
        sVoHidden = recording;
        GameUI::HideRenderThreadSubtitles(recording);
    }
    if (recording && !gEngineForced) {
        UEngine* engine = FindLive<UEngine>();
        if (engine && !engine->bSubtitlesForcedOff) {
            engine->bSubtitlesForcedOff = 1;
            gEngineForced = engine;
            LOG_INFO("DevHost: engine subtitles forced off for the recording");
        }
    } else if (!recording && gEngineForced) {
        gEngineForced->bSubtitlesForcedOff = 0;
        gEngineForced = nullptr;
        LOG_INFO("DevHost: engine subtitles restored");
    }
}

void HoldCanvasSubtitles()
{
    const bool recording = Recorder::Active();
    HoldEngineSubtitles(recording);
    if (!recording && gSubsSavedMode < 0)
        return;
    APlayerController* pc = LocalPC(World());
    auto* world = pc && pc->WorldInfo && pc->WorldInfo->IsA(GAME_CLASS(ABioWorldInfo))
                      ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
    UBioSubtitles* subs = world ? world->m_Subtitles : nullptr;
    if (subs != gSubs) {  // a map change: the saved mode belonged to the old object
        gSubs = subs;
        gSubsSavedMode = -1;
    }
    if (!subs)
        return;
    if (!recording) {
        subs->m_CurrentRenderMode = static_cast<unsigned char>(gSubsSavedMode);
        LOG_INFO("DevHost: canvas subtitles restored (mode %d)", gSubsSavedMode);
        gSubsSavedMode = -1;
        return;
    }
    if (subs->m_CurrentRenderMode != 0) {  // SUBTITLE_RENDER_NONE
        if (gSubsSavedMode < 0)
            gSubsSavedMode = subs->m_CurrentRenderMode;
        subs->m_CurrentRenderMode = 0;
    } else if (gSubsSavedMode < 0) {
        gSubsSavedMode = subs->m_DefaultRenderMode;
    }
    // No mark of our own: the subtitle reader still speaks each line, and speech while recording
    // is already a `say` mark.
}

} // namespace

void AfterEvent(void* object, void* function)
{
    if (function && function == gViewportTick)
        HoldCanvasSubtitles();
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

std::string RemoteEvent(const std::string& name, bool force)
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
        if (!o || !o->Class || !o->IsA(GAME_CLASS(USeqEvent_RemoteEvent)) || IsDefault(o))
            continue;
        auto* ev = static_cast<USeqEvent_RemoteEvent*>(o);
        if (Lower(ev->EventName.GetName()) != want)
            continue;
        found++;
        if (force) {
            // A dev theater fires scenes out of story order: clear the event's own gates.
            ev->bEnabled = 1;
            ev->TriggerCount = 0;
            ev->ActivationTime = 0;
        }
        // CheckActivate's return value is not reliable here (the arrival reported false and still
        // played): the trigger count rising is what says the event fired.
        const int before = ev->TriggerCount;
        USequenceEvent_execCheckActivate_Parms p{};
        p.InOriginator = pc && pc->WorldInfo ? pc->WorldInfo : world;
        p.InInstigator = instigator;
        GameUI::Call(ev, "Function Engine.SequenceEvent.CheckActivate", &p);
        char diag[192];
        snprintf(diag, sizeof(diag), "  (enabled=%d triggered=%d/%d retrigger=%.1f sequence-enabled=%d instigator=%s)\n",
                 ev->bEnabled ? 1 : 0, ev->TriggerCount, ev->MaxTriggerCount, ev->ReTriggerDelay,
                 ev->ParentSequence ? (ev->ParentSequence->bEnabled ? 1 : 0) : -1,
                 instigator ? instigator->GetName() : "none");
        const bool fired = p.ReturnValue || ev->TriggerCount > before;
        out += std::string(fired ? "fired   " : "refused ") + ev->GetFullName(false) + "\n" + diag;
    }
    if (!found)
        out = "[remote] no live SeqEvent_RemoteEvent named " + name + " (is its level streamed in?)\n";
    LOG_INFO("DevHost remote event %s: %d listener(s)", name.c_str(), found);
    return out;
}

// The world's streaming levels with their flags, or (pkg non-empty) set the wanted flags on every
// entry whose package name contains pkg: the engine's per-tick streaming update loads/shows it,
// with no BioTriggerStream or plot state involved.
std::string Levels(const std::string& pkg, int load, int visible)
{
    // Every loaded package has a WorldInfo of its own; only the persistent level's lists the
    // streaming levels, and that is the one the player's actors point at.
    ABioWorldInfo* found = World();
    APlayerController* pc = LocalPC(found);
    AWorldInfo* world = pc && pc->WorldInfo ? pc->WorldInfo : found;
    if (!world)
        return "[levels] no world\n";
    const std::string want = Lower(pkg);
    std::string out;
    int changed = 0;
    if (!want.empty())
        NoSave(1);  // levels loaded by hand = a theater state, not a game to save
    for (int i = 0; i < world->StreamingLevels.Count; i++) {
        ULevelStreaming* l = world->StreamingLevels.Data[i];
        if (!l)
            continue;
        const std::string name = l->PackageName.GetName();
        if (!want.empty()) {
            if (Lower(name).find(want) == std::string::npos)
                continue;
            if (load >= 0)
                l->bShouldBeLoaded = load ? 1 : 0;
            if (visible >= 0)
                l->bShouldBeVisible = visible ? 1 : 0;
            changed++;
        }
        char buf[256];
        snprintf(buf, sizeof(buf), "  %-36s %-22s loaded=%d visible=%d should-load=%d should-show=%d%s\n",
                 name.c_str(), l->Class->Name.GetName(), l->LoadedLevel ? 1 : 0, l->bIsVisible ? 1 : 0,
                 l->bShouldBeLoaded ? 1 : 0, l->bShouldBeVisible ? 1 : 0, l->bHasLoadRequestPending ? " pending" : "");
        out += buf;
    }
    if (!want.empty()) {
        LOG_INFO("DevHost levels %s load=%d visible=%d: %d entr(ies)", pkg.c_str(), load, visible, changed);
        if (!changed)
            return "[levels] no streaming level matches " + pkg + "\n";
    }
    return out;
}

// End the world's current conversation (BioWorldInfo.EndCurrentConversation): a theater scene
// fired over a story conversation (the Normandy wake-up) would otherwise keep its reply wheel up.
std::string EndConversation()
{
    ABioWorldInfo* found = World();
    APlayerController* pc = LocalPC(found);
    AWorldInfo* info = pc && pc->WorldInfo ? pc->WorldInfo : found;
    if (!info || !info->IsA(GAME_CLASS(ABioWorldInfo)))
        return "[conversation] no world\n";
    auto* world = static_cast<ABioWorldInfo*>(info);
    UBioConversation* conv = world->m_oCurrentConversation;
    if (!conv)
        return "[conversation] none live\n";
    const std::string name = conv->GetName();
    if (!GameUI::Call(world, "Function SFXGame.BioWorldInfo.EndCurrentConversation", nullptr))
        return "[conversation] EndCurrentConversation not found\n";
    LOG_INFO("DevHost ended conversation %s", name.c_str());
    return "[conversation] ended " + name + (world->m_oCurrentConversation ? " (still current)\n" : "\n");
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
        if (o->IsA(GAME_CLASS(ABioTriggerStream))) {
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
        } else if (!op && o->IsA(GAME_CLASS(UBioSeqAct_SetStreamingState))) {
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

std::string EventsDetail(AActor* p);

// What the scanner's placeable checks see on it, and its Kismet events (enabled, fired/max).
std::string PlaceableDetail(ABioArtPlaceable* p)
{
    std::string s = " hidden=" + std::to_string(int(p->bHidden)) + " collide=" + std::to_string(int(p->bCollideActors)) +
                    " fsm=" + std::to_string(p->FSM != nullptr);
    if (UBioArtPlaceableBehavior* b = p->m_oBehavior) {
        s += " state='" + World::PlaceableState(p, b) + "'";
        s += " targetable=" + std::to_string(int(World::PlaceableTargetable(b)));
        s += " interactive=" + std::to_string(int(World::PlaceableInteractive(b)));
        s += " treasure=" + std::to_string(int(World::PlaceableHasTreasure(b)));
        s += " name='" + World::GameName(b) + "'";
        if (ABioPawn* player = World::Shepard(); player && player->m_oBehavior) {
            UBioActorBehavior_execGetTargetTipText_Parms tp{};
            tp.oSourcePawnBehav = player->m_oBehavior;
            if (GameUI::Call(b, "Function SFXGame.BioActorBehavior.GetTargetTipText", &tp))
                s += " tip='" + GameUI::TakeFString(tp.strTip) + "'";
        }
    }
    return s + EventsDetail(p);
}

// An actor's Kismet events: class, enabled, fired/max, output links.
std::string EventsDetail(AActor* p)
{
    std::string s;
    for (int i = 0; i < p->GeneratedEvents.Count; i++) {
        USequenceEvent* ev = p->GeneratedEvents.Data[i];
        if (!ev)
            continue;
        int links = 0;
        for (int j = 0; j < ev->OutputLinks.Count; j++)
            links += ev->OutputLinks.Data[j].Links.Count;
        s += std::string(" | ") + ev->Class->GetName() + " en=" + std::to_string(int(ev->bEnabled)) + " " +
             std::to_string(ev->TriggerCount) + "/" + std::to_string(ev->MaxTriggerCount) + " links=" +
             std::to_string(links);
    }
    return s;
}

std::string Objects(const std::string& classFilter, const std::string& pathFilter, int limit)
{
    const std::string cf = Lower(classFilter), pf = Lower(pathFilter);
    std::string out;
    int shown = 0, matched = 0;
    std::vector<ULevelBase*> live; // the persistent level and the visible streamed chunks
    if (ABioPlayerController* pc = World::LivePC())
        World::CollectLevels(pc, live);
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
            if (o->IsA(GAME_CLASS(AActor))) {
                // Where it is (for SetLocation) and its tag (what Kismet finds it by).
                auto* a = static_cast<AActor*>(o);
                char at[160];
                snprintf(at, sizeof(at), " at (%.0f %.0f %.0f) tag=%s", a->Location.X, a->Location.Y,
                         a->Location.Z, a->Tag.GetName());
                out += at;
                // Placed actors in a visible level only: a prefab archetype (Prefab.X_Arc0) has no
                // owner/world, and its script (IsInteractive reads Owner.FSM) crashed the game
                // (2026-11-14); so did a placeable of a streamed-out chunk (Peak 15, 2026-11-15).
                if (a->IsA(GAME_CLASS(ABioArtPlaceable)) && !a->bDeleteMe &&
                    std::find(live.begin(), live.end(), a->Outer) != live.end())
                    out += PlaceableDetail(static_cast<ABioArtPlaceable*>(a));
                else if (!a->bDeleteMe && std::find(live.begin(), live.end(), a->Outer) != live.end())
                    out += " hidden=" + std::to_string(int(a->bHidden)) + EventsDetail(a);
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

namespace {
bool gNoSave = false;  // game thread
}

std::string NoSave(int on)
{
    if (on >= 0 && gNoSave != (on != 0)) {
        gNoSave = on != 0;
        LOG_INFO("DevHost no-save %s", gNoSave ? "ON (autosaves blocked)" : "off");
    }
    return std::string("no-save: ") + (gNoSave ? "on (autosaves blocked)\n" : "off\n");
}

namespace {
// Behaviors made invulnerable by the switch (the game counts MakeInvulnerable calls: undo each once).
std::vector<std::pair<UBioActorBehavior*, int>> gInvulnerable; // behavior, its GObjects slot
}

std::string Invulnerable(int on)
{
    auto make = [](UBioActorBehavior* b, bool v) {
        UBioActorBehavior_execMakeInvulnerable_Parms p{};
        p.B = v ? 1 : 0;
        return GameUI::Call(b, "Function SFXGame.BioActorBehavior.MakeInvulnerable", &p);
    };
    auto isLive = [](UBioActorBehavior* b, int index) {
        return index >= 0 && index < UObject::GObjObjects()->Count && UObject::GObjObjects()->Data[index] == b;
    };
    std::string out;
    if (on == 0) {
        for (auto& [b, index] : gInvulnerable)
            if (isLive(b, index) && make(b, false))
                out += "  off: " + std::string(b->GetFullName(false)) + '\n';
        gInvulnerable.clear();
    } else if (on == 1) {
        std::vector<UBioActorBehavior*> targets;
        if (ABioVehicleBase* v = World::PlayerVehicle())
            if (UBioVehicleBehaviorBase* b = FIELD_GET(v, ABioVehicleBase, m_oBehavior))
                targets.push_back(b);
        if (ABioPawn* s = World::Shepard())
            if (s->oBioComponent && s->oBioComponent->IsA(GAME_CLASS(UBioActorBehavior)))
                targets.push_back(static_cast<UBioActorBehavior*>(s->oBioComponent));
        for (UBioActorBehavior* b : targets) {
            const bool already = std::any_of(gInvulnerable.begin(), gInvulnerable.end(),
                                             [&](const auto& e) { return e.first == b; });
            if (!already && make(b, true)) {
                gInvulnerable.emplace_back(b, b->ObjectInternalInteger);
                out += "  on: " + std::string(b->GetFullName(false)) + '\n';
            }
        }
    }
    LOG_INFO("DevHost invulnerable %d: %zu behavior(s)", on, gInvulnerable.size());
    std::string report = "invulnerable: " + std::to_string(gInvulnerable.size()) + " behavior(s)" + '\n' + out;
    for (auto& [b, index] : gInvulnerable) {
        UBioActorBehavior_execIsInvulnerable_Parms p{};
        if (isLive(b, index) && GameUI::Call(b, "Function SFXGame.BioActorBehavior.IsInvulnerable", &p))
            report += "  " + std::string(b->GetFullName(false)) + (p.ReturnValue ? " is invulnerable" : " is NOT invulnerable") + '\n';
    }
    return report;
}

std::string Teleport(float x, float y, float z)
{
    APawn* pawn = World::ControlledPawn();
    if (!pawn)
        return "no player pawn\n";
    AActor_execSetLocation_Parms p{};
    p.NewLocation = FVector{x, y, z};
    const bool called = GameUI::Call(pawn, "Function Engine.Actor.SetLocation", &p);
    pawn->Velocity = FVector{0, 0, 0};
    // A vehicle is a rigid body: its physics puts the actor back unless the body moves too.
    if (UPrimitiveComponent* body = pawn->CollisionComponent) {
        UPrimitiveComponent_execSetRBPosition_Parms rb{};
        rb.NewPos = FVector{x, y, z};
        GameUI::Call(body, "Function Engine.PrimitiveComponent.SetRBPosition", &rb);
        UPrimitiveComponent_execSetRBLinearVelocity_Parms v{};
        GameUI::Call(body, "Function Engine.PrimitiveComponent.SetRBLinearVelocity", &v);
    }
    char buf[256];
    std::snprintf(buf, sizeof buf, "%s SetLocation(%.0f, %.0f, %.0f): %s; now at (%.0f, %.0f, %.0f)\n",
                  pawn->GetName(), x, y, z, !called ? "call failed" : p.ReturnValue ? "moved" : "refused",
                  pawn->Location.X, pawn->Location.Y, pawn->Location.Z);
    LOG_INFO("DevHost teleport: %s", buf);
    return buf;
}

bool BlockEvent(void* object, void* function)
{
    if (!gNoSave || !function)
        return false;
    static UFunction* sAutoSave = nullptr;
    if (!sAutoSave)
        sAutoSave = UObject::FindObject<UFunction>(const_cast<char*>("Function SFXGame.BioSeqAct_AutoSave.Activated"));
    if (function != sAutoSave)
        return false;
    // Do what Activated + UpdateOp would on a successful save: impulse Success, and bAbort makes
    // UpdateOp finish at once without asking the save system.
    auto* op = static_cast<UBioSeqAct_AutoSave*>(object);
    op->bAbort = 1;
    if (op->OutputLinks.Count > 0)
        op->OutputLinks.Data[0].bHasImpulse = 1;
    LOG_INFO("DevHost no-save: blocked %s", static_cast<UObject*>(object)->GetFullName(false));
    return true;
}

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
