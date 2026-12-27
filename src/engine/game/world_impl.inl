// World implementation вЂ” see world.h. Included by plugin.cpp ONLY, after game_ui_impl.inl: it
// reuses GameUI's call and string helpers, and like them calls the ORIGINAL ProcessEvent with the
// SDK's own parameter structs (never the generated wrappers, which rewrite FunctionFlags).
//
// GAME THREAD ONLY.

#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <queue>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace World {

namespace {

// The local player controller, captured from its own PlayerTick (which fires every frame the
// player has a pawn or spectates; it stops in menus that pause the world).
ABioPlayerController* gPC = nullptr;
ULONGLONG gPCSeenAt = 0;
int gPCIndex = -1;

// PlayerTick's FName, resolved once; every state's PlayerTick override shares the name.
FName gPlayerTickName{};
bool gNameResolved = false;
unsigned gResolveAttempts = 0;

MoveHook gMoveHook;
int gTraceLog = 0; // log the next N traces in full (planner diagnostics)

void ResolveNames()
{
    if (gNameResolved || (++gResolveAttempts % 2000) != 1)
        return;
    if (UFunction* fn = UObject::FindObject<UFunction>(const_cast<char*>("Function Engine.PlayerController.PlayerTick"))) {
        gPlayerTickName = fn->Name;
        gNameResolved = true;
        LOG_INFO("World: PlayerTick resolved");
    }
}

bool SameName(const FName& a, const FName& b)
{
    return a.Offset == b.Offset && a.Chunk == b.Chunk && a.Number == b.Number;
}

bool HandleAlive(void* actor, int index);

ABioPlayerController* LivePC()
{
    // A map change frees the controller; check its GObjects slot before touching it.
    if (!gPC || GetTickCount64() - gPCSeenAt > 1000 || !HandleAlive(gPC, gPCIndex))
        return nullptr;
    return gPC;
}

// Shepard's pawn while on foot. Null while driving: the controller then possesses the vehicle.
ABioPawn* PlayerPawn()
{
    ABioPlayerController* pc = LivePC();
    if (!pc || !pc->Pawn || !pc->Pawn->IsA(GAME_CLASS(ABioPawn)))
        return nullptr;
    return static_cast<ABioPawn*>(pc->Pawn);
}

// The vehicle the player drives (the Mako), else null. Shepard rides in it hidden, as its Driver.
ABioVehicleBase* PlayerVehicle()
{
    ABioPlayerController* pc = LivePC();
    if (!pc || !pc->Pawn || !pc->Pawn->IsA(GAME_CLASS(ABioVehicleBase)))
        return nullptr;
    return static_cast<ABioVehicleBase*>(pc->Pawn);
}

// What the player moves: Shepard on foot, the vehicle while driving. Positions, traces (which
// never hit the actor they run on) and "is that me" checks go through this.
APawn* ControlledPawn()
{
    if (ABioPawn* p = PlayerPawn())
        return p;
    return PlayerVehicle();
}

// Shepard, on foot or driving: the behavior that carries the squad hostility and target tips
// are judged from.
ABioPawn* Shepard()
{
    if (ABioPawn* p = PlayerPawn())
        return p;
    ABioVehicleBase* v = PlayerVehicle();
    if (v && v->Driver && v->Driver->IsA(GAME_CLASS(ABioPawn)))
        return static_cast<ABioPawn*>(v->Driver);
    return nullptr;
}

// A handle stays usable only while the object still sits in its GObjects slot: a level unload
// frees the actor, and the slot is reused or emptied. Checked without touching the actor.
bool HandleAlive(void* actor, int index)
{
    TArray<UObject*>* objs = UObject::GObjObjects();
    return actor && objs && index >= 0 && index < objs->Count && objs->Data[index] == actor;
}

std::string GameName(UBioActorBehavior* behavior)
{
    if (!behavior)
        return {};
    UBioActorBehavior_eventGetActorGameName_Parms p{};
    if (!GameUI::Call(behavior, "Function SFXGame.BioActorBehavior.GetActorGameName", &p))
        return {};
    std::string name = GameUI::TakeFString(p.ReturnValue);
    // A stringref that did not resolve comes back as its number.
    if (!name.empty() && name.find_first_not_of("0123456789-") == std::string::npos)
        return {};
    return name;
}

// The game's own test, from the player squad's side (BioBaseSquad.IsBioPawnHostile: alive, in a
// squad, not in stasis, faction relationship hostile), as the squad AI picks targets. The native
// BioEpicPawnBehavior.IsHostile(PlayerController) listed no enemies in a fight (2026-11-13).
bool IsHostile(UBioEpicPawnBehavior* behavior, ABioPlayerController* pc)
{
    ABioPawn* player = Shepard();
    ABioBaseSquad* ours = player && player->m_oBehavior ? player->m_oBehavior->Squad : nullptr;
    if (!ours || !behavior->Owner)
        return false;
    ABioBaseSquad_execIsBioPawnHostile_Parms p{};
    p.oTestActor = behavior->Owner;
    p.bRequiresTargetFlag = 0;  // the scanner lists every enemy, targetable or not
    return GameUI::Call(ours, "Function SFXGame.BioBaseSquad.IsBioPawnHostile", &p) && p.ReturnValue != 0;
}

bool PlaceableInteractive(UBioArtPlaceableBehavior* behavior)
{
    UBioArtPlaceableBehavior_eventIsInteractive_Parms p{};
    return GameUI::Call(behavior, "Function SFXGame.BioArtPlaceableBehavior.IsInteractive", &p) && p.ReturnValue;
}

// Whether the selection reticle may land on it (BioActorBehavior.GetTargetable). Level scripts
// switch this on when an object becomes usable; until then the use key cannot reach it.
// Weapons can destroy it: the game gives it health (GetMaxHealth, which applies the health
// override) and some is left. Logged once per object with its numbers.
bool PlaceableDestructible(UBioArtPlaceableBehavior* behavior, AActor* actor)
{
    UBioArtPlaceableBehavior_execGetMaxHealth_Parms p{};
    if (!GameUI::Call(behavior, "Function SFXGame.BioArtPlaceableBehavior.GetMaxHealth", &p))
        return false;
    const float current = FIELD_GET(behavior, UBioArtPlaceableBehavior, m_fCurrentHealth);
    static std::set<void*> sLogged;
    if (sLogged.insert(actor).second)
        LOG_INFO("World: inert %s health %.0f of %.0f", actor->GetFullName(false), current, p.ReturnValue);
    return p.ReturnValue > 0.f && current > 0.f;
}

bool PlaceableTargetable(UBioArtPlaceableBehavior* behavior)
{
    UBioActorBehavior_execGetTargetable_Parms p{};
    return GameUI::Call(behavior, "Function SFXGame.BioActorBehavior.GetTargetable", &p) && p.ReturnValue;
}

// Whether the selection reticle could land on it with the weapon holstered (BioPlayerSelection.
// IsSelectable, native 0x140c758a0): the behavior is active and alive, then GetPlayerSelectable
// (0x140aab340), which is explore-selectable (GetTargetable, 0x140bf8b60, and for a person not
// in a conversation) or combat-selectable. With a weapon drawn (0x140c75920) it demands
// combat-selectable, which crates and panels never are: the scanner asks both itself, so drawing
// a weapon (after leaving the Mako) does not empty the list. Level scripts switch things off
// through bActive and the targetable flags: Signal Sources and Keepers before their quests.
bool ActorSelectable(UBioActorBehavior* behavior, ABioPlayerController* pc)
{
    if (!behavior->bActive || behavior->m_bIsDead || !pc)
        return false;
    UBioActorBehavior_execIsExploreSelectable_Parms ex{};
    ex.pPlayerController = pc;
    if (GameUI::Call(behavior, "Function SFXGame.BioActorBehavior.IsExploreSelectable", &ex) && ex.ReturnValue)
        return true;
    UBioActorBehavior_execIsCombatSelectable_Parms co{};
    co.pPlayerController = pc;
    return GameUI::Call(behavior, "Function SFXGame.BioActorBehavior.IsCombatSelectable", &co) && co.ReturnValue;
}

bool PlaceableHasTreasure(UBioArtPlaceableBehavior* behavior)
{
    UBioArtPlaceableBehavior_eventContainsTreasure_Parms p{};
    return GameUI::Call(behavior, "Function SFXGame.BioArtPlaceableBehavior.ContainsTreasure", &p) && p.ReturnValue;
}

std::string PlaceableState(ABioArtPlaceable* placeable, UBioArtPlaceableBehavior* behavior)
{
    // GetCurrentState warns into the log when the FSM is missing; check first.
    if (!placeable->FSM)
        return {};
    UBioArtPlaceableBehavior_eventGetCurrentState_Parms p{};
    if (!GameUI::Call(behavior, "Function SFXGame.BioArtPlaceableBehavior.GetCurrentState", &p))
        return {};
    std::string s = p.ReturnValue.GetName();
    return s == "None" || s == "Error" ? std::string() : s;
}

// Every distinct placeable state name once, to grow the scanner's word table from real data.
void LogStateOnce(const std::string& state, AActor* owner)
{
    static std::unordered_set<std::string> sSeen;
    if (sSeen.insert(state).second)
        LOG_INFO("World: placeable state '%s' (%s)", state.c_str(), owner->GetFullName(false));
}

Vec ToVec(const FVector& v) { return {v.X, v.Y, v.Z}; }
FVector ToF(const Vec& v)
{
    FVector f;
    f.X = v.x;
    f.Y = v.y;
    f.Z = v.z;
    return f;
}

// The persistent level and the visible sub-levels. `hidden` (optional): also the sub-levels loaded
// but not shown now (the hub's next areas, kept loaded to show quickly), gathered there.
void CollectLevels(ABioPlayerController* pc, std::vector<ULevelBase*>& out, std::vector<ULevelBase*>* hidden = nullptr)
{
    AWorldInfo* wi = pc->WorldInfo;
    if (!wi)
        return;
    if (wi->Outer && wi->Outer->IsA(GAME_CLASS(ULevelBase)))
        out.push_back(static_cast<ULevelBase*>(wi->Outer));
    for (int i = 0; i < wi->StreamingLevels.Count; i++) {
        ULevelStreaming* s = wi->StreamingLevels.Data[i];
        if (!s || !s->LoadedLevel)
            continue;
        if (s->bIsVisible)
            out.push_back(s->LoadedLevel);
        else if (hidden)
            hidden->push_back(s->LoadedLevel);
    }
}

// What the use key does to a character (SFXGameModeDefault.Used -> BioAiController.PlayerActivate):
// fire its Kismet "On Player Activate" events, which start its conversation or bark. Activatable =
// one such event is enabled, wired to something, and not used up. GetPlayerSelectable is NOT this:
// it is false for Joker, who talks.
// Every state change a placeable's "used" scripts would make is already made: a gate panel whose
// gates stand open. Follows the events' output links (through transitions and subsequences) to
// BioSeqAct_ChangeAPState ops and compares each target's state with the one it would set. Works
// after a save is loaded too, unlike the events' trigger counts (not saved). False when no such op
// is found (the panel does something else: nothing known to be spent).
struct APChange {
    UObject* target = nullptr; // what the op changes (null: unknown)
    std::string want;          // the state it sets (empty: unknown)
};

// Every BioSeqAct_ChangeAPState op a placeable's enabled "used" events lead to, following output
// links through transitions and subsequences (60 ops at most). `events` / `ops`: how many events
// started the walk and how many ops it followed (diagnostics).
std::vector<APChange> UsedScriptChanges(AActor* a, int* events = nullptr, int* ops = nullptr)
{
    std::vector<APChange> out;
    std::vector<USequenceOp*> stack;
    for (int i = 0; i < a->GeneratedEvents.Count; i++) {
        USequenceEvent* ev = a->GeneratedEvents.Data[i];
        if (ev && ev->bEnabled && ev->IsA(GAME_CLASS(UBioSeqEvt_ArtPlaceableUsed)))
            stack.push_back(ev);
    }
    if (events)
        *events = static_cast<int>(stack.size());
    std::vector<USequenceOp*> seen;
    while (!stack.empty() && seen.size() < 60) {
        USequenceOp* op = stack.back();
        stack.pop_back();
        if (!op || std::find(seen.begin(), seen.end(), op) != seen.end())
            continue;
        seen.push_back(op);
        if (op->IsA(GAME_CLASS(UBioSeqAct_ChangeAPState))) {
            auto* change = static_cast<UBioSeqAct_ChangeAPState*>(op);
            APChange c;
            c.target = change->oPlaceable;
            c.want = change->nmNewState.GetName();
            for (int v = 0; v < op->VariableLinks.Count; v++)
                for (int k = 0; k < op->VariableLinks.Data[v].LinkedVariables.Count; k++) {
                    USequenceVariable* var = op->VariableLinks.Data[v].LinkedVariables.Data[k];
                    if (var && var->IsA(GAME_CLASS(USeqVar_Object)) && static_cast<USeqVar_Object*>(var)->ObjValue)
                        c.target = static_cast<USeqVar_Object*>(var)->ObjValue;
                    else if (var && var->IsA(GAME_CLASS(USeqVar_Name)))
                        c.want = static_cast<USeqVar_Name*>(var)->NameValue.GetName();
                }
            if (c.want == "None")
                c.want.clear();
            out.push_back(std::move(c));
        }
        for (int o = 0; o < op->OutputLinks.Count; o++)
            for (int l = 0; l < op->OutputLinks.Data[o].Links.Count; l++)
                stack.push_back(op->OutputLinks.Data[o].Links.Data[l].LinkedOp);
    }
    if (ops)
        *ops = static_cast<int>(seen.size());
    return out;
}

// The placeable's current FSM state when it is one, else empty.
std::string StateOf(UObject* target)
{
    if (!target || !target->IsA(GAME_CLASS(ABioArtPlaceable)))
        return {};
    auto* placeable = static_cast<ABioArtPlaceable*>(target);
    return placeable->m_oBehavior ? PlaceableState(placeable, placeable->m_oBehavior) : std::string();
}

bool StateChangesDone(AActor* a)
{
    // Diagnostics: each placeable's verdict once per distinct outcome.
    static std::set<std::string> sLogged;
    std::string trail;
    auto verdict = [&](bool r) {
        const std::string line = std::string(a->GetFullName(false)) + ": " + (r ? "spent" : "live") + trail;
        if (sLogged.insert(line).second)
            LOG_INFO("World: used-script check %s", line.c_str());
        return r;
    };
    int events = 0, ops = 0;
    const std::vector<APChange> changes = UsedScriptChanges(a, &events, &ops);
    trail += " events " + std::to_string(events);
    int found = 0;
    for (const APChange& c : changes) {
        trail += std::string("; change ") + (c.target ? c.target->GetName() : "none") + " -> " + c.want;
        if (!c.target || !c.target->IsA(GAME_CLASS(ABioArtPlaceable)) || c.want.empty())
            return verdict(false); // a change we cannot judge: assume it still matters
        const std::string now = StateOf(c.target);
        trail += " (now " + now + ")";
        if (_stricmp(now.c_str(), c.want.c_str()) != 0)
            return verdict(false);
        found++;
    }
    trail += "; ops " + std::to_string(ops);
    return verdict(found > 0);
}

// Any enabled event of this class wired to something (spent or not).
bool HasEventOfClass(AActor* a, UClass* eventClass)
{
    for (int i = 0; i < a->GeneratedEvents.Count; i++) {
        USequenceEvent* ev = a->GeneratedEvents.Data[i];
        if (!ev || !ev->IsA(eventClass) || !ev->bEnabled)
            continue;
        for (int j = 0; j < ev->OutputLinks.Count; j++)
            if (ev->OutputLinks.Data[j].Links.Count > 0)
                return true;
    }
    return false;
}

bool HasLiveEvent(AActor* a, UClass* eventClass)
{
    for (int i = 0; i < a->GeneratedEvents.Count; i++) {
        USequenceEvent* ev = a->GeneratedEvents.Data[i];
        if (!ev || !ev->IsA(eventClass) || !ev->bEnabled)
            continue;
        if (ev->MaxTriggerCount > 0 && ev->TriggerCount >= ev->MaxTriggerCount)
            continue;
        for (int j = 0; j < ev->OutputLinks.Count; j++)
            if (ev->OutputLinks.Data[j].Links.Count > 0)
                return true;
    }
    return false;
}

// A placeable the level script waits to see shot (a live TakeDamage event): listed as an obstacle
// even when hidden itself (Feros' geth transmitter tower: BioUseable_5 'Р Р°РґРёРѕРІС‹С€РєР°' in
// BIOA_WAR20_12a_DSG, hidden, the visible tower being other meshes, 7 m off its map note).
bool ShotTarget(AActor* a)
{
    if (!a->IsA(GAME_CLASS(ABioArtPlaceable)) || !a->bCollideActors)
        return false;
    UBioArtPlaceableBehavior* b = static_cast<ABioArtPlaceable*>(a)->m_oBehavior;
    return b && !b->m_bIsDead && HasLiveEvent(a, GAME_CLASS(UBioSeqEvt_TakeDamage));
}

// WAR30_02H_DSG keeps all six damage proxies loaded as the lair opens floor by floor.
int ThorianNode(AActor* a)
{
    if (!a->IsA(GAME_CLASS(ABioInert)))
        return 0;
    constexpr char prefix[] = "plc_ThorianNode";
    const std::string_view tag(a->Tag.GetName());
    if (!tag.starts_with(prefix) || tag.size() != sizeof(prefix) || tag.back() < '1' || tag.back() > '6')
        return 0;
    return tag.back() - '0';
}

bool ActiveThorianNode(AActor* actor, int node)
{
    if (!node || !ShotTarget(actor))
        return false;
    ABioWorldInfo_execGetGlobalVariables_Parms globals{};
    if (!GameUI::Call(actor->WorldInfo, "Function SFXGame.BioWorldInfo.GetGlobalVariables", &globals) ||
        !globals.ReturnValue)
        return false;
    // Node_1_Destroyed through Node_6_Destroyed are consecutive plot booleans.
    constexpr int firstDestroyed = 4646;
    UBioGlobalVariableTable_execGetBool_Parms flag{};
    auto matches = [&](int id, bool value) {
        flag.nIndex = id;
        return GameUI::Call(globals.ReturnValue, "Function SFXGame.BioGlobalVariableTable.GetBool", &flag) &&
               bool(flag.ReturnValue) == value;
    };
    return matches(firstDestroyed + node - 1, false) && (node == 1 || matches(firstDestroyed + node - 2, true));
}

// A map note can be gated on a plot conditional: m_nIndex is the conditional id (-1 = ungated),
// Argument its parameter (m_sVarName is "Conditional" on every note in the game). The Normandy's
// squad notes use NPCInParty (418) with the henchman id, so Garrus/Liara stay off the area map
// until they have joined; others are e.g. "Ashley_at_station" (1630). Same check the area map makes.
bool MapNoteConditionPasses(ABioMapNote* n, ABioPlayerController* pc)
{
    if (n->m_nIndex < 0)
        return true;
    AWorldInfo* wi = pc ? pc->WorldInfo : nullptr;
    if (!wi || !wi->IsA(GAME_CLASS(ABioWorldInfo)))
        return true;
    ABioWorldInfo_execCheckConditional_Parms p{};
    p.nConditional = n->m_nIndex;
    p.nParam = n->Argument;
    if (!GameUI::Call(wi, "Function SFXGame.BioWorldInfo.CheckConditional", &p))
        return true;
    return p.ReturnValue;
}

// The area map the game shows where the player stands (native 0x140b5abc0, read in Ghidra): the
// highest-priority BioTriggerStream holding the point (0x140b3adf0) gives its m_oAreaMapOverride,
// else its live state's InChunkName names the chunk, and the loaded level "<chunk>_DSG" (_DS1,
// _DS2, _LAY) carries the map in its own BioWorldInfo.m_oAreaMap. Outside every stream volume the
// persistent level's WorldInfo does. The area map and the HUD radar list only the map notes whose
// m_oAreaMap is this movie: one Citadel level holds several (Lower Wards: markets, Flux, Chora's
// Den), each with its own notes. Null when unknown: then no note is filtered by map.
UObject* CurrentAreaMap(ABioPlayerController* pc, const std::vector<ULevelBase*>& levels, const FVector& at)
{
    AWorldInfo* wi = pc->WorldInfo;
    if (!wi || !wi->IsA(GAME_CLASS(ABioWorldInfo)))
        return nullptr;
    auto* bw = static_cast<ABioWorldInfo*>(wi);
    ABioTriggerStream* trigger = nullptr;
    for (ULevelBase* level : levels)
        for (int i = 0; i < level->Actors.Count; i++) {
            AActor* a = level->Actors.Data[i];
            if (!a || !a->Class || a->bDeleteMe || !a->IsA(GAME_CLASS(ABioTriggerStream)))
                continue;
            auto* t = static_cast<ABioTriggerStream*>(a);
            if (trigger && t->m_nPriorityLevel <= trigger->m_nPriorityLevel)
                continue;
            AVolume_execEncompassesPoint_Parms p{};
            p.Loc = at;
            if (GameUI::Call(t, "Function Engine.Volume.EncompassesPoint", &p) && p.ReturnValue)
                trigger = t;
        }
    std::vector<std::string> wanted;
    if (trigger) {
        if (trigger->m_oAreaMapOverride)
            return trigger->m_oAreaMapOverride;
        if (trigger->StreamingStates.Count <= 0)
            return nullptr;
        // Its live state (0x140b34970): the first after state 0 whose name is an enabled world
        // state, else state 0.
        int live = 0;
        for (int s = 1; s < trigger->StreamingStates.Count && live == 0; s++)
            for (int w = 0; w < bw->m_WorldStreamingStates.Count; w++)
                if (bw->m_WorldStreamingStates.Data[w].Enabled &&
                    SameName(bw->m_WorldStreamingStates.Data[w].Name, trigger->StreamingStates.Data[s].StateName)) {
                    live = s;
                    break;
                }
        const std::string chunk = trigger->StreamingStates.Data[live].InChunkName.GetName();
        for (const char* suffix : {"_DSG", "_DS1", "_DS2", "_LAY"})
            wanted.push_back(chunk + suffix);
    } else {
        UObject* pkg = wi;
        while (pkg->Outer)
            pkg = pkg->Outer;
        wanted.push_back(pkg->Name.GetName());
    }
    for (ULevelBase* level : levels) {
        UObject* pkg = level;
        while (pkg->Outer)
            pkg = pkg->Outer;
        const char* name = pkg->Name.GetName();
        if (std::none_of(wanted.begin(), wanted.end(), [&](const std::string& w) { return _stricmp(w.c_str(), name) == 0; }))
            continue;
        AActor* info = level->Actors.Count > 0 ? level->Actors.Data[0] : nullptr;
        if (info && info->IsA(GAME_CLASS(ABioWorldInfo)) && static_cast<ABioWorldInfo*>(info)->m_oAreaMap)
            return static_cast<ABioWorldInfo*>(info)->m_oAreaMap;
    }
    return nullptr;
}

UObject* gCensusAreaMap = nullptr; // CurrentAreaMap for the census in progress

#ifdef GAMELE1
#include "game/exit_console_impl.inl"
#endif

// A contiguous area can be drawn on several numbered maps, e.g. MapWAR40_01
// through MapWAR40_05 on the Feros skyway. Keep unrelated map names distinct.
bool SameMapArea(const std::string& a, const std::string& b)
{
    const auto split = a.rfind('_');
    return split != std::string::npos && split > 0 && b.rfind('_') == split &&
           a.compare(0, split, b, 0, split) == 0 && a.size() > split + 1 && b.size() > split + 1 &&
           a.find_first_not_of("0123456789", split + 1) == std::string::npos &&
           b.find_first_not_of("0123456789", split + 1) == std::string::npos;
}

// `self` = what the player controls (Shepard or the vehicle), never listed; `player` =
// Shepard, whose squad and behavior the rest is judged from.
void Classify(AActor* a, ABioPlayerController* pc, AActor* self, ABioPawn* player, std::vector<Entity>& out)
{
    if (a == self || a == player)
        return;
    Entity e;
    e.actor = a;
    e.index = a->ObjectInternalInteger;
    e.pos = ToVec(a->Location);

    if (a->IsA(GAME_CLASS(ABioPawn))) {
        ABioPawn* pawn = static_cast<ABioPawn*>(a);
        UBioPawnBehavior* b = pawn->m_oBehavior;
        if (!b)
            return;
        e.name = GameName(b);
        UBioPawnBehavior* pb = player ? player->m_oBehavior : nullptr;
        if (b->m_bIsDead)
            e.kind = Kind::Body;
        else if (pb && pb->Squad && b->Squad == pb->Squad)
            e.kind = Kind::Squad;
        else if (IsHostile(b, pc))
            e.kind = Kind::Enemy;
        else
            e.kind = Kind::Person;
        if (e.kind == Kind::Person) {
            e.usable = HasLiveEvent(a, GAME_CLASS(UBioSeqEvt_OnPlayerActivate));
            // The reticle must also be able to land on them (same test as for placeables): Keepers
            // the player cannot scan yet, Avina before her scripts switch her on.
            if (e.usable && !ActorSelectable(b, pc)) {
                e.usable = false;
                static std::unordered_set<int> sLogged;
                if (sLogged.insert(a->ObjectInternalInteger).second)
                    LOG_INFO("World: %s '%s' not selectable now", a->GetFullName(false), e.name.c_str());
            }
        }
        out.push_back(std::move(e));
        return;
    }
    if (a->IsA(GAME_CLASS(ABioVehicleBase))) {
        ABioVehicleBase* v = static_cast<ABioVehicleBase*>(a);
        e.kind = Kind::Vehicle;
        const int nameRef = FIELD_GET(v, ABioVehicleBase, m_sVehicleName); // after VState: SDK offset wrong
        e.name = nameRef ? GameUI::StringRef(nameRef) : std::string();
        out.push_back(std::move(e));
        return;
    }
    if (a->IsA(GAME_CLASS(ABioArtPlaceable))) {
        ABioArtPlaceable* p = static_cast<ABioArtPlaceable*>(a);
        UBioArtPlaceableBehavior* b = p->m_oBehavior;
        if (!b)
            return;
        e.state = PlaceableState(p, b);
        LogStateOnce(e.state, a);
        const bool selectable = ActorSelectable(b, pc);
        {
            // Diagnostics: each placeable the reticle refuses although GetTargetable allows it
            // (Presidium 2026-11-15: both Signal Sources, the rogue-VI terminal and the "Welcome
            // to the Presidium" terminal, all bActive 0 until their quest scripts switch them on).
            static std::set<std::string> sLogged;
            const bool targetable = PlaceableTargetable(b);
            const std::string line = std::string(a->GetFullName(false)) + " '" + GameName(b) + "' targetable " +
                                     std::to_string(targetable) + " active " + std::to_string(b->bActive != 0) +
                                     " selectable " + std::to_string(selectable);
            if (targetable != selectable && sLogged.insert(line).second)
                LOG_INFO("World: selection %s", line.c_str());
        }
        if (a->IsA(GAME_CLASS(ABioDoor))) {
            e.kind = Kind::Door;
        } else if (int node = ThorianNode(a)) {
            if (!ActiveThorianNode(a, node))
                return;
            e.kind = Kind::Enemy;
        } else if (ShotTarget(a)) {
            // Selectable or not (combat-selectable with a weapon drawn), but never usable.
            e.kind = Kind::Obstacle;
        } else if (!selectable) {
            // Not usable, but breakable: a cargo crate with health left. Peak 15's quarantine lab:
            // one knocked into the only walkway to the lab door had to be shot away. Listed so the
            // player can face it and fire.
            if (!a->IsA(GAME_CLASS(ABioInert)) || a->bHidden || !a->bCollideActors || b->m_bIsDead ||
                !PlaceableDestructible(b, a))
                return; // the reticle never lands on it: nothing the player can use (yet)
            e.kind = Kind::Obstacle;
        } else if (a->IsA(GAME_CLASS(ABioContainer)) || PlaceableHasTreasure(b)) {
            e.kind = Kind::Container;
        } else if (PlaceableInteractive(b)) {
            // Spent: every "used" Kismet event on it has run its one time (a gate panel that already
            // opened the gate). The reticle still offers it, but using it does nothing any more.
            // Or every gate it would open stands open already (after a load: trigger counts reset).
            if (HasEventOfClass(a, GAME_CLASS(UBioSeqEvt_ArtPlaceableUsed)) &&
                (!HasLiveEvent(a, GAME_CLASS(UBioSeqEvt_ArtPlaceableUsed)) || StateChangesDone(a)))
                return;
            e.kind = Kind::Interactive;
        } else {
            return;
        }
        e.name = GameName(b);
        // What the reticle shows on it: the action, or a scripted label (elevator panels carry their
        // destination there, "To C-Sec Academy"). Same call the HUD makes for the player's pawn.
        if (e.kind != Kind::Door && player && player->m_oBehavior) {
            UBioActorBehavior_execGetTargetTipText_Parms tp{};
            tp.oSourcePawnBehav = player->m_oBehavior;
            if (GameUI::Call(b, "Function SFXGame.BioActorBehavior.GetTargetTipText", &tp))
                e.tip = GameUI::TakeFString(tp.strTip);
        }
        out.push_back(std::move(e));
        return;
    }
    if (a->IsA(GAME_CLASS(ABioMapNote))) {
        ABioMapNote* n = static_cast<ABioMapNote*>(a);
        if (!n->m_bShowOnAreamap && !n->m_bShowOnRadar)
            return;
        // Same test the area map and radar make (native 0x140a64ca0): a journal-linked note shows
        // only while its quest's newest task names it (m_nLinkedQuest, refreshed each second by
        // the note's own tick, 0x140a65250; -1 = not named, 0 = never evaluated) and its plot
        // conditional is not consulted; any other note passes its conditional. Most Citadel
        // "mapj_" notes (Harkin, Wong, Septimus...) are linked: before or after their task, hidden.
        if (n->m_bLinkedToJournal ? n->m_nLinkedQuest <= 0 : !MapNoteConditionPasses(n, pc))
            return;
        constexpr unsigned char kRadarPointOfInterest = 10; // Engine.Actor.BRT_Point_Of_Interest
        constexpr unsigned char kRadarTransition = 14; // Engine.Actor.BRT_Transition
        e.transition = n->m_bShowOnAreamap && n->m_eRadarType == kRadarTransition;
        if (gCensusAreaMap && n->m_oAreaMap && !SameName(n->m_oAreaMap->Name, gCensusAreaMap->Name)) {
            if (!n->m_bShowOnAreamap)
                return;
            const bool navigationNote = e.transition || n->m_nLinkedQuest > 0;
            if (!navigationNote && n->m_eRadarType != kRadarPointOfInterest)
                return;
            if (!SameMapArea(gCensusAreaMap->GetName(), n->m_oAreaMap->GetName())) {
                if (!navigationNote)
                    return;
                // A visible neighbouring level can start before the active map changes
                // (Feros: skyway MapWAR40 to facility MapWAR50). Include its nearby
                // navigation notes while approaching the entrance from either side.
                constexpr float kNearbyNavigationNote = 10000.f; // 100 metres in 3D
                AActor* at = self ? self : player;
                if (!at)
                    return;
                const auto& p = at->Location;
                const float dx = p.X - e.pos.x, dy = p.Y - e.pos.y, dz = p.Z - e.pos.z;
                if (dx * dx + dy * dy + dz * dz > kNearbyNavigationNote * kNearbyNavigationNote)
                    return;
            }
            e.otherAreaMap = true;
        }
        e.kind = Kind::MapNote;
        e.name = n->m_sMapNoteName ? GameUI::StringRef(n->m_sMapNoteName) : std::string();
        if (e.name.empty())
            return;
        // A journal-linked note keeps itself linked to its quest while the quest's newest task
        // names it (BioQuestMap task WaypointRef = this note's Tag): m_nLinkedQuest is the quest id
        // then, -1 otherwise (0 = not journal-linked); m_sJournalTask goes stale, so test the quest.
        // Verified live on Eden Prime 2026-11-13, area map never opened: linked under "Head to the
        // Dig Site", -1 once "Continue to Dig Site" (no marker) was added.
        if (n->m_nLinkedQuest > 0 && n->m_sJournalTask)
            e.objective = GameUI::StringRef(n->m_sJournalTask);
        if (n->m_sMapNoteName == kFerosCraneName && FerosPassage(e.pos)) {
            e.actor = nullptr; // fixed point; keep the note index distinct from the destination pin
            e.name = Vocab::FerosPassage;
            e.transition = true;
        }
        out.push_back(std::move(e));
    }
}

} // namespace

bool FerosPassage(Vec& position)
{
    auto* manager = GameUI::gManager;
    if (!manager || !manager->IsA(GAME_CLASS(UMassEffectGuiManager)))
        return false;
    auto* world = static_cast<UMassEffectGuiManager*>(manager)->oBioWorldInfo;
    if (!world || ActorPackage(world) != "BIOA_WAR00")
        return false;
    ABioWorldInfo_execGetGlobalVariables_Parms globals{};
    if (!GameUI::Call(world, "Function SFXGame.BioWorldInfo.GetGlobalVariables", &globals) || !globals.ReturnValue)
        return false;
    UBioGlobalVariableTable_execGetBool_Parms flag{};
    auto read = [&](int id) {
        flag.nIndex = id;
        return GameUI::Call(globals.ReturnValue, "Function SFXGame.BioGlobalVariableTable.GetBool", &flag);
    };
    if (!read(4124) || !flag.ReturnValue || !read(3774) || flag.ReturnValue)
        return false; // crane has revealed the lair, and the first lair encounter has not started
    // BIOA_WAR20_13_DSG.Trig_Jump20to30 starts the descent on touch. Its fixed
    // position stays available while the streaming level containing it loads.
    position = {-106413.f, 3426.f, 2016.f};
    return true;
}

// The use action (SFXGameModeDefault.TapAction: PC_Action's tap, whatever key the player bound it
// to). Seen here as the input layer runs the exec function.
UFunction* gTapAction = nullptr;
UFunction* gDuiColor = nullptr;
int gMinigameFeedback = 0; // +1 a code minigame press was right, -1 wrong
UFunction* gDuiLaser = nullptr;
int gMinigameStep = 0;     // right presses in a row (the laser ring reached)
int gTapResolveAttempts = 0;
bool gUseAction = false;
// ToggleCrouch (PC_Crouch, Left Ctrl by default) ran: whether the pawn wanted to crouch before it.
UFunction* gToggleCrouch = nullptr;
bool gCrouchPending = false;
bool gCrouchBefore = false;
bool gSpitWarning = false;

void ObserveEventPre(void* object, void* function)
{
    ResolveNames();
    if (!gTapAction && (++gTapResolveAttempts % 2000) == 1)
        gTapAction = UObject::FindObject<UFunction>(const_cast<char*>("Function SFXGame.SFXGameModeDefault.TapAction"));
    if (function && function == gTapAction)
        gUseAction = true;
    static int sCrouchResolveAttempts = 0;
    if (!gToggleCrouch && (++sCrouchResolveAttempts % 2000) == 1)
        gToggleCrouch =
            UObject::FindObject<UFunction>(const_cast<char*>("Function SFXGame.SFXGameModeDefault.ToggleCrouch"));
    if (function && function == gToggleCrouch && !gCrouchPending) {
        if (ABioPawn* pawn = PlayerPawn()) {
            gCrouchBefore = FIELD_BOOL(pawn, APawn, bWantsToCrouch);
            gCrouchPending = true;
        }
    }
    // A Thresher Maw's acid spit: its power script starts (the projectile flies a second or so).
    static UFunction* sSpit = nullptr;
    static int sSpitResolveAttempts = 0;
    if (!sSpit && (++sSpitResolveAttempts % 2000) == 1) // its package loads with the Maw
        sSpit = UObject::FindObject<UFunction>(
            const_cast<char*>("Function SFXGameContent_Powers.BioToxicSpitScript.StartPhase"));
    if (function && function == sSpit)
        gSpitWarning = true;
    // Kismet code minigames (Therum's mining laser) flash the panel green or red per button press:
    // a DUISetElementColor op inside the CheckInput sequence's Success or Failure subsequence.
    static int sDuiResolveAttempts = 0;
    if (!gDuiColor && (++sDuiResolveAttempts % 2000) == 1)
        gDuiColor = UObject::FindObject<UFunction>(
            const_cast<char*>("Function SFXGame.BioSeqAct_DUISetElementColor.Activated"));
    if (!gDuiLaser && sDuiResolveAttempts % 2000 == 1)
        gDuiLaser = UObject::FindObject<UFunction>(
            const_cast<char*>("Function SFXGame.BioSeqAct_DUISetLaserLayout.Activated"));
    if (function && function == gDuiLaser)
        gMinigameStep = 0; // the laser rings shown (a new game) or hidden
    if (function && function == gDuiColor && object) {
        const std::string path = static_cast<UObject*>(object)->GetFullName(false);
        if (path.find("CheckInput.Success.") != std::string::npos) {
            gMinigameFeedback = 1;
            gMinigameStep++;
        } else if (path.find("CheckInput.Failure.") != std::string::npos) {
            gMinigameFeedback = -1;
            gMinigameStep = 0;
        }
    }
    if (!gNameResolved || !object || !function)
        return;
    UFunction* fn = static_cast<UFunction*>(function);
    if (!SameName(fn->Name, gPlayerTickName))
        return;
    UObject* obj = static_cast<UObject*>(object);
    if (!obj->IsA(GAME_CLASS(ABioPlayerController)))
        return;
    gPC = static_cast<ABioPlayerController*>(obj);
    gPCIndex = obj->ObjectInternalInteger;
    gPCSeenAt = GetTickCount64();

    UPlayerInput* in = gPC->PlayerInput;
    if (!gMoveHook || !in)
        return;
    MoveAxes real{in->aBaseY, in->aStrafe};
    MoveAxes injected;
    static bool sJetsHeld = false; // we set bJumpJetsOn: clear it again when we stop
    const bool injecting = gMoveHook(real, injected);
    if (injecting) {
        in->aBaseY = injected.forward;
        in->aStrafe = injected.strafe;
    }
    const bool jets = injecting && injected.jets;
    if (jets || sJetsHeld)
        gPC->bJumpJetsOn = jets ? 1 : 0;
    sJetsHeld = jets;
    static bool sBoostHeld = false; // likewise bBoostersOn
    const bool boost = injecting && injected.boost;
    if (boost || sBoostHeld)
        gPC->bBoostersOn = boost ? 1 : 0;
    sBoostHeld = boost;
}

void SetMoveHook(MoveHook hook) { gMoveHook = std::move(hook); }

int TakeMinigameFeedback(int& step)
{
    const int r = gMinigameFeedback;
    gMinigameFeedback = 0;
    step = gMinigameStep;
    return r;
}

bool TakeSpitWarning()
{
    const bool was = gSpitWarning;
    gSpitWarning = false;
    return was;
}

bool TakeCrouchChange(bool& crouched)
{
    if (!gCrouchPending)
        return false;
    gCrouchPending = false;
    ABioPawn* pawn = PlayerPawn();
    if (!pawn)
        return false;
    crouched = FIELD_BOOL(pawn, APawn, bWantsToCrouch);
    return crouched != gCrouchBefore;
}

bool TakeUseAction()
{
    const bool was = gUseAction;
    gUseAction = false;
    return was;
}

bool Player(PlayerView& out)
{
    ABioPlayerController* pc = LivePC();
    APawn* pawn = ControlledPawn();
    if (!pc || !pawn)
        return false;
    out.pos = ToVec(pawn->Location);
    out.vehicle = pawn != PlayerPawn();
    out.yaw = pc->Rotation.Yaw;
    if (pc->PlayerCamera)
        out.cameraYaw = pc->PlayerCamera->CameraCache.POV.Rotation.Yaw;
    else
        out.cameraYaw = out.yaw;
    out.pawn = pawn;
    if (out.vehicle) {
        out.bodyYaw = pawn->Rotation.Yaw;
        out.speed = std::sqrt(pawn->Velocity.X * pawn->Velocity.X + pawn->Velocity.Y * pawn->Velocity.Y);
        out.verticalSpeed = pawn->Velocity.Z;
        out.cameraSteering = pc->bUseCameraRelativeVehicleSteering;
        auto* v = static_cast<ASVehicle*>(pawn);
        out.throttleIn = v->Throttle;
        out.steeringIn = v->Steering;
        // Fields after ASVehicle::VState sit 12 bytes off in the SDK build: read the game's offsets.
        out.forwardVel = FIELD_GET(v, ASVehicle, ForwardVel);
        // The game's own flag, the one its upright action checks (SVehicle.bIsInverted).
        out.tilted = FIELD_BOOL(v, ASVehicle, bIsInverted);
        out.onGround = FIELD_BOOL(v, ASVehicle, bVehicleOnGround);
        out.pitch = int16_t(pawn->Rotation.Pitch & 0xFFFF) * 360 / 65536;
        out.roll = int16_t(pawn->Rotation.Roll & 0xFFFF) * 360 / 65536;
    }
    return true;
}

bool PlayerHasControl()
{
    ABioPlayerController* pc = LivePC();
    return pc && ControlledPawn() && !pc->bCinematicMode;
}

bool InVehicle() { return PlayerVehicle() != nullptr; }

bool LeaveCoverIfIn(Vec& away)
{
    ABioPlayerController* pc = LivePC();
    ABioPawn* pawn = PlayerPawn();
    if (!pc || !pawn || !pawn->bInCover)
        return false;
    away = Vec{};
    float len = std::sqrt(pawn->CoverNormal.X * pawn->CoverNormal.X + pawn->CoverNormal.Y * pawn->CoverNormal.Y);
    if (len > 0.01f)
        away = Vec{pawn->CoverNormal.X / len, pawn->CoverNormal.Y / len, 0.f};
    // SFXGameModeDefault.TryExitCover, the exit-cover key. By name: the SDK's generated wrappers
    // fetch their UFunction by a hard-coded GObjObjects index that does not match this install.
    ABioPawn_execIsInAnimatedTransition_Parms t{};
    if (!GameUI::Call(pawn, "Function SFXGame.BioPawn.IsInAnimatedTransition", &t))
        return true;
    if (!t.ReturnValue) {
        ABioPlayerController_execPushOffCover_Parms p{};
        GameUI::Call(pc, "Function SFXGame.BioPlayerController.PushOffCover", &p);
        ABioPawn_eventLeaveCover_Parms l{};
        GameUI::Call(pawn, "Function SFXGame.BioPawn.LeaveCover", &l);
    }
    return true;
}

bool WithinUseRange(void* actor)
{
    auto* a = static_cast<AActor*>(actor);
    APawn* self = ControlledPawn();
    if (!self || !a || !a->oBioComponent || !a->oBioComponent->IsA(GAME_CLASS(UBioActorBehavior)))
        return false;
    UBioActorBehavior_execIsWithinUseRange_Parms r{};
    r.vRefLocation = self->Location;
    return GameUI::Call(a->oBioComponent, "Function SFXGame.BioActorBehavior.IsWithinUseRange", &r) && r.ReturnValue;
}

bool CurrentSelection(Selection& out)
{
    out = Selection{};
    ABioPlayerController* pc = LivePC();
    ABioPawn* player = Shepard();
    APawn* self = ControlledPawn();
    if (!pc || !player || !self || !pc->m_oPlayerSelection)
        return false;
    UBioPlayerSelection* sel = pc->m_oPlayerSelection;
    AActor* a = sel->m_oCurrentSelectionTarget;
    if (!a || a->bDeleteMe || !a->oBioComponent || !a->oBioComponent->IsA(GAME_CLASS(UBioActorBehavior)))
        return false;
    auto* b = static_cast<UBioActorBehavior*>(a->oBioComponent);
    out.actor = a;
    out.combat = sel->m_bCurrentSelectionIsCombatTarget;
    out.name = GameName(b);
    // The HUD's line under the reticle, as the game builds it for the player's pawn.
    UBioActorBehavior_execGetTargetTipText_Parms p{};
    p.oSourcePawnBehav = player->m_oBehavior;
    if (GameUI::Call(b, "Function SFXGame.BioActorBehavior.GetTargetTipText", &p))
        out.tip = GameUI::TakeFString(p.strTip);
    out.inUseRange = WithinUseRange(a);
    return true;
}

// The player's area-map Destination pin, the point the HUD radar's arrow leads to: the native
// SetDestination (0x140af6290) writes BioWorldInfo.m_vDestination (X/Y, Z 0) and the map's name
// into m_sDestinationAreaMap (empty = no pin). Listed as a map marker without an actor, only while
// its map is the one the player stands in; its height is the floor under it (a trace down from the
// player's height, else from high above: outdoors the terrain).
static void AddDestination(ABioPlayerController* pc, AActor* from, std::vector<Entity>& out)
{
    AWorldInfo* wi = pc->WorldInfo;
    if (!from || !wi || !wi->IsA(GAME_CLASS(ABioWorldInfo)))
        return;
    auto* bw = static_cast<ABioWorldInfo*>(wi);
    const FString& mapName = bw->m_sDestinationAreaMap;
    const std::string map = (mapName.Data && mapName.Count > 1) ? GameUI::Narrow(mapName.Data, mapName.Count - 1) : std::string();
    static std::string sLogged = "\x01";
    const std::string current = gCensusAreaMap ? gCensusAreaMap->GetName() : "";
    if (map + "|" + current != sLogged) {
        sLogged = map + "|" + current;
        LOG_INFO("World: destination pin %s (%.0f, %.0f), area map here '%s'", map.empty() ? "(none)" : map.c_str(),
                 bw->m_vDestination.X, bw->m_vDestination.Y, current.c_str());
    }
    if (map.empty() || (!current.empty() && _stricmp(map.c_str(), current.c_str()) != 0))
        return;
    Entity e;
    e.kind = Kind::MapNote;
    e.name = GameUI::StringRef(164221); // "Destination", as the area map names the pin
    e.pos.x = bw->m_vDestination.X;
    e.pos.y = bw->m_vDestination.Y;
    e.pos.z = from->Location.Z;
    const Vec none{};
    TraceHit hit = Trace({e.pos.x, e.pos.y, from->Location.Z + 300.f}, {e.pos.x, e.pos.y, from->Location.Z - 5000.f}, none, false);
    if (!hit.blocked)
        hit = Trace({e.pos.x, e.pos.y, from->Location.Z + 20000.f}, {e.pos.x, e.pos.y, from->Location.Z - 20000.f}, none, false);
    if (hit.blocked)
        e.pos.z = hit.loc.z + 50.f;
    out.push_back(std::move(e));
}

std::vector<Entity> Census()
{
    std::vector<Entity> out;
    ABioPlayerController* pc = LivePC();
    if (!pc)
        return out;
    ABioPawn* player = Shepard();
    APawn* self = ControlledPawn();
    std::vector<ULevelBase*> levels;
    CollectLevels(pc, levels);
    if (AActor* at = self ? static_cast<AActor*>(self) : player)
        gCensusAreaMap = CurrentAreaMap(pc, levels, at->Location);
    else
        gCensusAreaMap = nullptr;
    {
        static int sLoggedMap = -1;
        const int mapIndex = gCensusAreaMap ? gCensusAreaMap->ObjectInternalInteger : 0;
        if (mapIndex != sLoggedMap) {
            sLoggedMap = mapIndex;
            LOG_INFO("World: area map %s", gCensusAreaMap ? gCensusAreaMap->GetFullName(false) : "(none)");
        }
    }
    std::vector<AActor*> proxies;
    for (ULevelBase* level : levels) {
        for (int i = 0; i < level->Actors.Count; i++) {
            AActor* a = level->Actors.Data[i];
            if (!a || !a->Class || a->bDeleteMe || ::IsDefaultObject(a))
                continue;
            if (a->bHidden && !ShotTarget(a)) {
                if (a->IsA(GAME_CLASS(ABioArtPlaceable)) &&
                    (HasLiveEvent(a, GAME_CLASS(UBioSeqEvt_ArtPlaceableUsed)) ||
                     HasLiveEvent(a, GAME_CLASS(UBioSeqEvt_ArtPlaceableSkillGameSuccess))))
                    proxies.push_back(a);
                continue;
            }
            Classify(a, pc, self, player, out);
        }
    }
    // A hidden placeable with a live use is the use point of something the player sees:
    // - a seated character the player talks to may have no use event of its own: the conversation
    //   hangs off an invisible usable placeable over its seat (Joker: BioInert "placu_joker"). Such
    //   a proxy (unnamed, or named as the person) makes the nearest person on it usable and is not
    //   listed itself;
    // - an uncharted world's anomaly or debris is an invisible activator with its own name and
    //   reticle action ("Turian corpse: Recover" over a posed mercenary body, "Crashed probe:
    //   Salvage" through a decryption game, BIOA_UNC71 2026-11-14): listed as itself.
    constexpr float kProxyReach = 250.f;
    for (AActor* proxy : proxies) {
        UBioArtPlaceableBehavior* pb = static_cast<ABioArtPlaceable*>(proxy)->m_oBehavior;
        if (!pb || !ActorSelectable(pb, pc))
            continue;
        const std::string proxyName = GameName(pb);
        Vec at = ToVec(proxy->Location);
        Entity* best = nullptr;
        float bestD = kProxyReach * kProxyReach;
        for (Entity& e : out) {
            if (e.kind != Kind::Person && e.kind != Kind::Squad)
                continue;
            float dx = e.pos.x - at.x, dy = e.pos.y - at.y, dz = e.pos.z - at.z;
            float d = dx * dx + dy * dy + dz * dz;
            if (d < bestD) {
                bestD = d;
                best = &e;
            }
        }
        if (!proxyName.empty() && (!best || best->name != proxyName)) {
            const size_t before = out.size();
            Classify(proxy, pc, self, player, out);  // targetable and interactive, or nothing
            static std::unordered_set<int> sLogged;
            if (out.size() > before && sLogged.insert(proxy->ObjectInternalInteger).second)
                LOG_INFO("World: hidden use point %s listed as '%s'", proxy->GetFullName(false), proxyName.c_str());
            continue;
        }
        if (best && !best->usable) {
            best->usable = true;
            static std::unordered_set<int> sLogged;
            if (sLogged.insert(best->index).second)
                LOG_INFO("World: %s is usable through hidden %s (%.0f units away)", best->name.c_str(),
                         proxy->GetFullName(false), std::sqrt(bestD));
        }
    }
#ifdef GAMELE1
    LabelStationExit(gCensusAreaMap, proxies, out);
#endif
    if (AActor* at = self ? static_cast<AActor*>(self) : player)
        AddDestination(pc, at, out);
    // Background crew and guards nobody can talk to are clutter to a listener: only people the use
    // key does something to are listed.
    out.erase(std::remove_if(out.begin(), out.end(),
                             [](const Entity& e) { return e.kind == Kind::Person && !e.usable; }),
              out.end());
    return out;
}

std::vector<Vec> PawnsNear(const Vec& at, float radius)
{
    std::vector<Vec> out;
    ABioPlayerController* pc = LivePC();
    if (!pc)
        return out;
    APawn* player = ControlledPawn();
    std::vector<ULevelBase*> levels;
    CollectLevels(pc, levels);
    for (ULevelBase* level : levels)
        for (int i = 0; i < level->Actors.Count; i++) {
            AActor* a = level->Actors.Data[i];
            if (!a || !a->Class || a->bDeleteMe || a->bHidden || a == player || ::IsDefaultObject(a) ||
                !a->IsA(GAME_CLASS(ABioPawn)))
                continue;
            auto* pawn = static_cast<ABioPawn*>(a);
            if (pawn->m_oBehavior && pawn->m_oBehavior->m_bIsDead)
                continue;
            Vec p = ToVec(a->Location);
            if (std::sqrt((p.x - at.x) * (p.x - at.x) + (p.y - at.y) * (p.y - at.y)) <= radius &&
                std::fabs(p.z - at.z) < 300.f)
                out.push_back(p);
        }
    return out;
}

bool Locate(void* actor, int index, Vec& out)
{
    if (!HandleAlive(actor, index))
        return false;
    AActor* a = static_cast<AActor*>(actor);
    if (a->bDeleteMe)
        return false;
    // Hidden = removed by the level, except an invisible use point (an uncharted world's anomaly or
    // debris activator is always hidden): it stays while the reticle can still land on it.
    if (a->bHidden && !ShotTarget(a)) {
        if (!a->IsA(GAME_CLASS(ABioArtPlaceable)))
            return false;
        UBioArtPlaceableBehavior* b = static_cast<ABioArtPlaceable*>(a)->m_oBehavior;
        if (!b || !ActorSelectable(b, LivePC()))
            return false;
    }
    out = ToVec(a->Location);
    return true;
}

void SetViewYaw(int yaw)
{
    ABioPlayerController* pc = LivePC();
    if (!pc)
        return;
    FRotator r = pc->Rotation;
    r.Yaw = yaw;
    // LE1's camera keeps its own rotation (the camera mode's POV); SetBaseRotation sets it and the
    // controller's together. A bare controller SetRotation leaves the camera where it was.
    if (pc->PlayerCamera && pc->PlayerCamera->IsA(GAME_CLASS(ASFXPlayerCamera))) {
        ASFXPlayerCamera_execSetBaseRotation_Parms p{};
        p.NewRotation = r;
        GameUI::Call(pc->PlayerCamera, "Function SFXGame.SFXPlayerCamera.SetBaseRotation", &p);
        return;
    }
    AActor_execSetRotation_Parms p{};
    p.NewRotation = r;
    GameUI::Call(pc, "Function Engine.Actor.SetRotation", &p);
}

bool FaceCamera(const Vec& point, float seconds)
{
    ABioPlayerController* pc = LivePC();
    if (!pc || !pc->PlayerCamera || !pc->PlayerCamera->IsA(GAME_CLASS(ASFXPlayerCamera)))
        return false;
    // The game's own eased turn (SFXCameraTransition_FaceTarget), as cutscene hand-offs use.
    ASFXPlayerCamera_execRotateToFace_Parms p{};
    p.AimPoint = ToF(point);
    p.Time = seconds;
    return GameUI::Call(pc->PlayerCamera, "Function SFXGame.SFXPlayerCamera.RotateToFace", &p);
}

TraceHit Trace(const Vec& start, const Vec& end, const Vec& extent, bool actors)
{
    TraceHit hit;
    APawn* pawn = ControlledPawn();
    if (!pawn)
        return hit;
    // Called on the pawn (or the vehicle): Actor.Trace never hits the actor it runs on.
    AActor_execTrace_Parms p{};
    p.TraceEnd = ToF(end);
    p.TraceStart = ToF(start);
    p.bTraceActors = actors ? 1 : 0;
    p.Extent = ToF(extent);
    if (!GameUI::Call(pawn, "Function Engine.Actor.Trace", &p))
        return hit;
    // The native copies the check result out unconditionally: a miss leaves the normal zero. The
    // returned actor is NOT a hit test: level geometry (merged static-mesh collections) can block
    // with no actor to report.
    const FVector& n = p.HitNormal;
    if (gTraceLog > 0) {
        gTraceLog--;
        LOG_INFO("World: trace (%.0f,%.0f,%.0f)->(%.0f,%.0f,%.0f) ext(%.0f,%.0f,%.0f) actors=%d: returned %s, "
                 "loc (%.0f,%.0f,%.0f) normal (%.2f,%.2f,%.2f)",
                 start.x, start.y, start.z, end.x, end.y, end.z, extent.x, extent.y, extent.z, actors ? 1 : 0,
                 p.ReturnValue ? p.ReturnValue->GetFullName(false) : "null", p.HitLocation.X, p.HitLocation.Y,
                 p.HitLocation.Z, n.X, n.Y, n.Z);
    }
    if (n.X * n.X + n.Y * n.Y + n.Z * n.Z < 0.01f)
        return hit;
    hit.blocked = true;
    hit.loc = ToVec(p.HitLocation);
    hit.normal = ToVec(n);
    if (AActor* by = p.ReturnValue) {
        hit.by = by;
        // Vehicles are pawns too. A parked Mako blocks Shepard's walking route.
        hit.soft = by->IsA(GAME_CLASS(ABioDoor)) ||
                   (by->IsA(GAME_CLASS(APawn)) && !by->IsA(GAME_CLASS(ABioVehicleBase)));
        hit.mover = by->IsA(GAME_CLASS(AInterpActor)) || by->IsA(GAME_CLASS(ABioDoor));
    }
    return hit;
}

std::string ActorPackage(void* actor)
{
    UObject* o = static_cast<UObject*>(actor);
    while (o && o->Outer)
        o = o->Outer;
    return o ? o->Name.GetName() : std::string();
}

std::string ActorLabel(void* actor)
{
    UObject* o = static_cast<UObject*>(actor);
    if (!o)
        return "-";
    return std::string(o->Name.GetName()) + " (" + (o->Class ? o->Class->Name.GetName() : "?") + ")";
}

void LogNextTraces(int n) { gTraceLog = n; }

bool Shape(PawnShape& out)
{
    ABioPawn* pawn = PlayerPawn();
    if (!pawn)
        return false;
    if (UCylinderComponent* c = pawn->CylinderComponent) {
        out.radius = c->CollisionRadius;
        out.halfHeight = c->CollisionHeight;
    }
    if (pawn->MaxStepHeight > 0)
        out.maxStep = pawn->MaxStepHeight;
    if (pawn->WalkableFloorZ > 0)
        out.walkableZ = pawn->WalkableFloorZ;
    return true;
}

// ---- level streaming ----

namespace {

// A streaming state names chunks ("BIOA_NOR10_03"); the world streams each as sub-levels with one
// more name segment ("BIOA_NOR10_03_LAY", "_ART", "_DSG"...). "BIOA_NOR10_03_GM_LAY" is another
// chunk's. Names compared lowercased.
struct ChunkView {
    std::vector<std::string> visible;   // sub-level names
    std::vector<std::string> streaming; // every sub-level the world streams (visible or not)
    std::vector<FName> enabledStates;
};

std::string LowerName(const FName& n)
{
    std::string s = n.GetName();
    for (char& c : s)
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

bool ChunkHas(const std::vector<std::string>& levels, const std::string& chunk)
{
    for (const std::string& l : levels) {
        if (l == chunk)
            return true;
        if (l.size() > chunk.size() + 1 && l.compare(0, chunk.size(), chunk) == 0 && l[chunk.size()] == '_' &&
            l.find('_', chunk.size() + 1) == std::string::npos)
            return true;
    }
    return false;
}

// The chunk has a sub-level with collision: anything but design (_DSG: scripting, markers) and
// sound (_SND). Only those matter to the walker.
bool ChunkHasGeometry(const std::vector<std::string>& levels, const std::string& chunk)
{
    for (const std::string& l : levels) {
        if (l == chunk)
            return true;
        if (l.size() > chunk.size() + 1 && l.compare(0, chunk.size(), chunk) == 0 && l[chunk.size()] == '_') {
            std::string suffix = l.substr(chunk.size() + 1);
            if (suffix.find('_') == std::string::npos && suffix != "dsg" && suffix != "snd")
                return true;
        }
    }
    return false;
}

bool HasName(const std::vector<FName>& v, const FName& n)
{
    return std::any_of(v.begin(), v.end(), [&](const FName& x) { return SameName(x, n); });
}

bool ReadChunks(ChunkView& out)
{
    ABioPlayerController* pc = LivePC();
    AWorldInfo* wi = pc ? pc->WorldInfo : nullptr;
    if (!wi)
        return false;
    for (int i = 0; i < wi->StreamingLevels.Count; i++) {
        ULevelStreaming* s = wi->StreamingLevels.Data[i];
        if (!s)
            continue;
        std::string name = LowerName(s->PackageName);
        if (s->LoadedLevel && s->bIsVisible)
            out.visible.push_back(name);
        out.streaming.push_back(std::move(name));
    }
    if (wi->IsA(GAME_CLASS(ABioWorldInfo))) {
        auto* bw = static_cast<ABioWorldInfo*>(wi);
        for (int i = 0; i < bw->m_WorldStreamingStates.Count; i++)
            if (bw->m_WorldStreamingStates.Data[i].Enabled)
                out.enabledStates.push_back(bw->m_WorldStreamingStates.Data[i].Name);
    }
    return true;
}

// The state a volume applies now: the first whose name is an enabled world state, else its
// unnamed ("None") or "Default" state. -1 when none applies.
int LiveState(const ABioTriggerStream* t, const ChunkView& cv)
{
    for (int s = 0; s < t->StreamingStates.Count; s++)
        if (HasName(cv.enabledStates, t->StreamingStates.Data[s].StateName))
            return s;
    for (int s = 0; s < t->StreamingStates.Count; s++) {
        const char* n = t->StreamingStates.Data[s].StateName.GetName();
        if (_stricmp(n, "None") == 0 || _stricmp(n, "Default") == 0)
            return s;
    }
    return -1;
}

} // namespace

std::vector<StreamGate> StreamGates()
{
    std::vector<StreamGate> out;
    ChunkView cv;
    if (!ReadChunks(cv))
        return out;
    TArray<UObject*>* objs = UObject::GObjObjects();
    for (int i = 0; objs && i < objs->Count; i++) {
        UObject* o = objs->Data[i];
        if (!o || !o->Class || !o->IsA(GAME_CLASS(ABioTriggerStream)) ||
            strncmp(o->Name.GetName(), "Default__", 9) == 0)
            continue;
        auto* t = static_cast<ABioTriggerStream*>(o);
        if (!t->BrushComponent)
            continue;
        StreamGate g;
        g.actor = t;
        g.index = t->ObjectInternalInteger;
        g.centre = ToVec(t->BrushComponent->Bounds.Origin);
        g.extent = ToVec(t->BrushComponent->Bounds.BoxExtent);
        g.priority = t->m_nPriorityLevel;
        int live = LiveState(t, cv);
        for (int s = 0; s < t->StreamingStates.Count; s++) {
            const FBioStreamingState& st = t->StreamingStates.Data[s];
            g.detail += std::string(" [") + st.StateName.GetName() + (s == live ? " LIVE" : "") + ":";
            for (int c = 0; c < st.VisibleChunkNames.Count; c++) {
                const FName& n = st.VisibleChunkNames.Data[c];
                std::string chunk = LowerName(n);
                bool vis = ChunkHas(cv.visible, chunk);
                g.detail += std::string(" ") + n.GetName() + (vis ? "" : "*");
                if (s != live)
                    continue;
                // Character levels (BioNPC_*) carry no floors, and the plot keeps many of them out
                // (a squadmate's Normandy level): waiting for one never ends.
                if (!vis && chunk.rfind("bionpc_", 0) != 0 && ChunkHasGeometry(cv.streaming, chunk))
                    g.missing.push_back(chunk);
                g.shows.push_back(std::move(chunk));
            }
            g.detail += "]";
        }
        out.push_back(std::move(g));
    }
    return out;
}

bool ChunksVisible(const std::vector<std::string>& chunks)
{
    ChunkView cv;
    if (!ReadChunks(cv))
        return false;
    return std::all_of(chunks.begin(), chunks.end(), [&](const std::string& c) { return ChunkHas(cv.visible, c); });
}

std::string StreamingLevelsText()
{
    ABioPlayerController* pc = LivePC();
    AWorldInfo* wi = pc ? pc->WorldInfo : nullptr;
    if (!wi)
        return "no world\n";
    std::string out = "streaming levels: " + std::to_string(wi->StreamingLevels.Count) + "\n";
    for (int i = 0; i < wi->StreamingLevels.Count; i++) {
        ULevelStreaming* s = wi->StreamingLevels.Data[i];
        if (!s)
            continue;
        char line[200];
        snprintf(line, sizeof line, "  %s  loaded=%d visible=%d\n", s->PackageName.GetName(), s->LoadedLevel ? 1 : 0,
                 s->bIsVisible ? 1 : 0);
        out += line;
    }
    return out;
}

bool InGate(const StreamGate& g, const Vec& p, float margin)
{
    return std::fabs(p.x - g.centre.x) <= g.extent.x + margin && std::fabs(p.y - g.centre.y) <= g.extent.y + margin &&
           std::fabs(p.z - g.centre.z) <= g.extent.z + margin;
}

namespace {

constexpr float kFloorAbove = 50.f;   // a target's floor: searched from just above its point...
constexpr float kFloorBelow = 400.f;  // ...to this far below (objects and markers float above it)
constexpr float kGateZSlack = 200.f;  // a point (pawn or object centre) may sit this far outside a volume's height

float BoxDistance(const StreamGate& g, const Vec& p)
{
    float dx = std::max(0.f, std::fabs(p.x - g.centre.x) - g.extent.x);
    float dy = std::max(0.f, std::fabs(p.y - g.centre.y) - g.extent.y);
    float dz = std::max(0.f, std::fabs(p.z - g.centre.z) - g.extent.z);
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

bool Encompasses(void* volume, const Vec& p)
{
    AVolume_execEncompassesPoint_Parms q{};
    q.Loc = ToF(p);
    return GameUI::Call(static_cast<UObject*>(volume), "Function Engine.Volume.EncompassesPoint", &q) && q.ReturnValue;
}

// A floor under p (within a floor's height) with room for the pawn standing on it: not inside a
// wall, not over a hidden chunk (no collision there).
bool StandableNear(const Vec& p, const PawnShape& shape)
{
    TraceHit floor = Trace({p.x, p.y, p.z + shape.halfHeight}, {p.x, p.y, p.z - shape.halfHeight - 250.f}, {0, 0, 0}, false);
    if (!floor.blocked || floor.normal.z < shape.walkableZ)
        return false;
    // The pawn's box, lifted a step off the floor, swept up a little: blocked = solid around it.
    float lift = shape.maxStep + 2.f;
    Vec ext{shape.radius * 0.85f, shape.radius * 0.85f, std::max(10.f, shape.halfHeight - lift)};
    Vec a{p.x, p.y, floor.loc.z + lift + ext.z};
    TraceHit room = Trace(a, {a.x, a.y, a.z + 10.f}, ext, false);
    return !room.blocked;
}

constexpr int kSpotGrid = 12;       // a volume the game would not apply everywhere: sampled this many
constexpr float kSpotMinCell = 120.f; // times per side, in cells no smaller than this
constexpr float kSpotInset = 40.f;

// Where in volume `g` the game would apply it to a player standing there. The game applies one
// volume at a time (native 0x140b3adf0): the one applied now while the player is still inside it
// (sticky), else the highest-priority one holding the player. So `g` takes over only outside every
// other volume holding the player now (one of them is the applied one) and outside every volume
// of at least its priority. Sets g.centre/extent to a box round the best such point (least
// straight-line detour from `from` to `p`); false when there is none.
bool ApplySpot(StreamGate& g, const std::vector<StreamGate>& all, const std::vector<void*>& holdingPlayer,
               const Vec& from, const Vec& p)
{
    std::vector<const StreamGate*> blockers;
    for (const StreamGate& v : all) {
        if (v.actor == g.actor)
            continue;
        bool overlaps = std::fabs(v.centre.x - g.centre.x) <= v.extent.x + g.extent.x &&
                        std::fabs(v.centre.y - g.centre.y) <= v.extent.y + g.extent.y &&
                        std::fabs(v.centre.z - g.centre.z) <= v.extent.z + g.extent.z;
        if (!overlaps)
            continue;
        if (v.priority >= g.priority ||
            std::find(holdingPlayer.begin(), holdingPlayer.end(), v.actor) != holdingPlayer.end())
            blockers.push_back(&v);
    }
    if (blockers.empty())
        return true; // applies anywhere inside: the whole box will do
    const float ix = std::max(0.f, g.extent.x - kSpotInset), iy = std::max(0.f, g.extent.y - kSpotInset);
    const int nx = std::clamp(static_cast<int>(2.f * ix / kSpotMinCell), 1, kSpotGrid);
    const int ny = std::clamp(static_cast<int>(2.f * iy / kSpotMinCell), 1, kSpotGrid);
    const float cx = 2.f * ix / nx, cy = 2.f * iy / ny;
    // Nearest the straight line first; the first spot the game would apply it at that has a visible
    // floor with room for the pawn (a corner over a hidden chunk, or inside a wall, cannot be reached).
    std::vector<std::pair<float, Vec>> samples;
    for (int i = 0; i < nx; i++)
        for (int j = 0; j < ny; j++) {
            Vec s{g.centre.x - ix + cx * (i + 0.5f), g.centre.y - iy + cy * (j + 0.5f), 0.f};
            samples.emplace_back(std::hypot(s.x - from.x, s.y - from.y) + std::hypot(p.x - s.x, p.y - s.y), s);
        }
    std::sort(samples.begin(), samples.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    PawnShape shape;
    Shape(shape);
    // A spot is where the pawn would stand: on a visible floor, its centre inside the volume. The
    // player's own height says little (a stairwell's volume starts halfway up the stairs, above the
    // deck the player is on), so each column is searched for floors from the volume's top down.
    const float top = g.centre.z + g.extent.z + shape.halfHeight, bottom = g.centre.z - g.extent.z - shape.halfHeight;
    auto applies = [&](const Vec& s) {
        if (!Encompasses(g.actor, s))
            return false;
        bool beaten = std::any_of(blockers.begin(), blockers.end(), [&](const StreamGate* b) {
            return InGate(*b, s) && Encompasses(b->actor, s);
        });
        return !beaten && StandableNear(s, shape);
    };
    float bestCost = 1e30f;
    Vec best{};
    for (const auto& [cost, xy] : samples) {
        float z = top;
        for (int k = 0; k < 4 && z > bottom; k++) {
            TraceHit h = Trace({xy.x, xy.y, z}, {xy.x, xy.y, bottom}, {0, 0, 0}, false);
            if (!h.blocked)
                break;
            Vec s{xy.x, xy.y, h.loc.z + shape.halfHeight};
            if (h.normal.z >= shape.walkableZ && applies(s)) {
                bestCost = cost;
                best = s;
                break;
            }
            z = h.loc.z - 20.f;
        }
        if (bestCost < 1e30f)
            break;
    }
    if (bestCost >= 1e30f)
        return false;
    g.centre = {best.x, best.y, g.centre.z};
    g.extent = {cx * 0.5f + kSpotInset * 0.5f, cy * 0.5f + kSpotInset * 0.5f, g.extent.z};
    return true;
}

} // namespace

bool GateAppliesAt(const StreamGate& gate, const std::vector<StreamGate>& all, const Vec& from, const Vec& p)
{
    if (!Encompasses(gate.actor, p))
        return false;
    for (const StreamGate& other : all)
        if (other.actor != gate.actor && InGate(other, p) && Encompasses(other.actor, p) &&
            (other.priority >= gate.priority || (InGate(other, from) && Encompasses(other.actor, from))))
            return false;
    return true;
}

// Volumes that stream in missing chunks and span the height of `from` (and of `p` when `spanTarget`),
// least straight-line detour first; one the player stands in, before all. None costing over maxCost.
// Each comes as the part of it where the game would apply it (ApplySpot); one it never would is left out.
std::vector<StreamGate> RankGates(const Vec& from, const Vec& p, bool spanTarget, float maxCost)
{
    auto spans = [](const StreamGate& g, float z) { return std::fabs(z - g.centre.z) <= g.extent.z + kGateZSlack; };
    std::vector<StreamGate> all = StreamGates();
    std::vector<void*> holdingPlayer;
    for (const StreamGate& g : all)
        if (InGate(g, from) && Encompasses(g.actor, from))
            holdingPlayer.push_back(g.actor);
    std::vector<std::pair<float, StreamGate>> ranked;
    for (const StreamGate& vol : all) {
        if (vol.missing.empty() || !spans(vol, from.z) || (spanTarget && !spans(vol, p.z)))
            continue;
        if (!InGate(vol, from) && BoxDistance(vol, from) + BoxDistance(vol, p) > maxCost)
            continue; // its spot can only cost more
        StreamGate g = vol;
        if (!ApplySpot(g, all, holdingPlayer, from, p)) {
            LOG_INFO("World: streaming volume at (%.0f, %.0f, %.0f) priority %d skipped: the game would not apply it "
                     "anywhere the player can stand",
                     vol.centre.x, vol.centre.y, vol.centre.z, vol.priority);
            continue;
        }
        float cost = InGate(g, from) ? -1.f : BoxDistance(g, from) + BoxDistance(g, p);
        if (cost <= maxCost)
            ranked.emplace_back(cost, std::move(g));
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<StreamGate> out;
    for (auto& r : ranked)
        out.push_back(std::move(r.second));
    return out;
}

std::vector<StreamGate> GatesToward(const Vec& from, const Vec& p)
{
    // Streamed out = no solid floor under the point (its chunk has no collision while hidden).
    if (Trace({p.x, p.y, p.z + kFloorAbove}, {p.x, p.y, p.z - kFloorBelow}, {0, 0, 0}, false).blocked)
        return {};
    // A gate loads missing geometry and spans both heights: a stairwell between two decks, or a
    // corridor's volume on one floor.
    std::vector<StreamGate> gates = RankGates(from, p, true, 1e30f);
    // What standing at the point would show: the live chunks of the volume the game applies there
    // (the highest priority holding it). Gates that show one of those hidden now lead there and come
    // first; the others show some other area, and walking into one hides what the last one showed
    // (the Citadel: two volumes either side of a door, walked into in turn). They stay, after: the
    // way out can take two steps (Chora's Den: the hall shows the corridor, whose volume shows the
    // market), and the walker enters each gate once.
    const StreamGate* there = nullptr;
    std::vector<StreamGate> all = StreamGates();
    for (const StreamGate& g : all)
        if (InGate(g, p) && (!there || g.priority > there->priority) && Encompasses(g.actor, p))
            there = &g;
    if (!there || there->missing.empty())
        return gates;
    std::stable_partition(gates.begin(), gates.end(), [&](const StreamGate& g) {
        return std::any_of(g.missing.begin(), g.missing.end(), [&](const std::string& c) {
            return std::find(there->missing.begin(), there->missing.end(), c) != there->missing.end();
        });
    });
    return gates;
}

std::vector<StreamGate> DetourGates(const Vec& from, const Vec& p, float maxCost)
{
    return RankGates(from, p, false, maxCost);
}

bool GateToward(const Vec& from, const Vec& p, StreamGate& out)
{
    std::vector<StreamGate> gates = GatesToward(from, p);
    if (gates.empty())
        return false;
    out = std::move(gates.front());
    return true;
}

// ---- deadly places ----

namespace {

bool NameHasHazardWord(const std::string& name)
{
    std::string s = name;
    for (char& c : s)
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    for (const char* w : {"lava", "kill", "magma", "acid", "deadly"})
        if (s.find(w) != std::string::npos)
            return true;
    return false;
}

// A touch event leads (within a few links) to ending the game or killing: the vehicle kill
// triggers on Feros (WAR40) and Ilos (JUG00) fire BioSeqAct_EndGame straight from the touch.
bool LeadsToDeath(USequenceOp* op, int depth)
{
    if (!op || depth > 3)
        return false;
    for (int i = 0; i < op->OutputLinks.Count; i++) {
        const FSeqOpOutputLink& out = op->OutputLinks.Data[i];
        for (int j = 0; j < out.Links.Count; j++) {
            USequenceOp* next = out.Links.Data[j].LinkedOp;
            if (!next)
                continue;
            if (next->IsA(GAME_CLASS(UBioSeqAct_EndGame)))
                return true;
            std::string cls = next->Class ? next->Class->GetName() : "";
            if (cls.find("Kill") != std::string::npos)
                return true;
            if (LeadsToDeath(next, depth + 1))
                return true;
        }
    }
    return false;
}

// Why this actor's touch is deadly, or empty: its touch event sits in a sequence named for lava or
// kill triggers (any enclosing sequence or sequence reference: Therum's "LavaTriggers", UNC52's
// "KillTriggers"), or leads to death itself.
std::string DeadlyTouch(AActor* a)
{
    for (int i = 0; i < a->GeneratedEvents.Count; i++) {
        USequenceEvent* ev = a->GeneratedEvents.Data[i];
        if (!ev || !ev->IsA(GAME_CLASS(USeqEvent_Touch)) || !ev->bEnabled)
            continue;
        for (UObject* o = ev->Outer; o && o->IsA(GAME_CLASS(USequenceObject)); o = o->Outer) {
            std::string name = o->Name.GetName();
            if (NameHasHazardWord(name))
                return name;
        }
        if (LeadsToDeath(ev, 0))
            return "touch ends the game";
    }
    return {};
}

} // namespace

// A hazard volume taller than this (half height) is a whole map's kill brush: test the brush itself.
constexpr float kShapedHazardZ = 2000.f;

std::vector<Hazard> Hazards()
{
    std::vector<Hazard> out;
    ABioPlayerController* pc = LivePC();
    if (!pc)
        return out;
    std::vector<ULevelBase*> levels;
    CollectLevels(pc, levels);
    for (ULevelBase* level : levels)
        for (int i = 0; i < level->Actors.Count; i++) {
            AActor* a = level->Actors.Data[i];
            if (!a || !a->Class || a->bDeleteMe || ::IsDefaultObject(a) || !a->CollisionComponent)
                continue;
            std::string why;
            if (a->IsA(GAME_CLASS(APhysicsVolume))) {
                auto* v = static_cast<APhysicsVolume*>(a);
                if (v->bPainCausing && v->DamagePerSec > 0)
                    why = std::string("pain volume ") + a->Class->GetName();
            }
            if (why.empty() && a->GeneratedEvents.Count > 0)
                why = DeadlyTouch(a);
            if (why.empty())
                continue;
            const FBoxSphereBounds& b = a->CollisionComponent->Bounds;
            Hazard h;
            h.centre = ToVec(b.Origin);
            h.extent = ToVec(b.BoxExtent);
            h.why = why + " (" + a->GetName() + ")";
            h.actor = a;
            h.index = a->ObjectInternalInteger;
            h.shaped = a->IsA(GAME_CLASS(AVolume)) && h.extent.z > kShapedHazardZ;
            out.push_back(std::move(h));
        }
    return out;
}

bool InHazardShape(const Hazard& h, const Vec& p)
{
    if (!HandleAlive(h.actor, h.index))
        return false;
    AVolume_execEncompassesPoint_Parms parms{};
    parms.Loc = ToF(p);
    return GameUI::Call(static_cast<UObject*>(h.actor), "Function Engine.Volume.EncompassesPoint", &parms) &&
           parms.ReturnValue;
}

// ---- closed gates ----

std::vector<ClosedGate> ClosedGates()
{
    std::vector<ClosedGate> out;
    ABioPlayerController* pc = LivePC();
    if (!pc)
        return out;
    std::vector<ULevelBase*> levels;
    CollectLevels(pc, levels);
    for (ULevelBase* level : levels)
        for (int i = 0; i < level->Actors.Count; i++) {
            AActor* a = level->Actors.Data[i];
            if (!a || !a->Class || a->bDeleteMe || ::IsDefaultObject(a) || !a->IsA(GAME_CLASS(ABioArtPlaceable)) ||
                a->IsA(GAME_CLASS(ABioDoor)) || !HasLiveEvent(a, GAME_CLASS(UBioSeqEvt_ArtPlaceableUsed)))
                continue;
            for (const APChange& c : UsedScriptChanges(a)) {
                if (!c.target || c.want.empty() || !c.target->IsA(GAME_CLASS(ABioDoor)))
                    continue;
                const std::string now = StateOf(c.target);
                if (now.empty() || _stricmp(now.c_str(), c.want.c_str()) == 0)
                    continue;
                auto* door = static_cast<AActor*>(c.target);
                ClosedGate g;
                g.doorActor = door;
                g.opensDoor = _stricmp(c.want.c_str(), "Open") == 0 || _stricmp(c.want.c_str(), "Opened") == 0;
                if (door->CollisionComponent) {
                    g.door = ToVec(door->CollisionComponent->Bounds.Origin);
                    g.doorExtent = ToVec(door->CollisionComponent->Bounds.BoxExtent);
                } else {
                    g.door = ToVec(door->Location);
                }
                g.panel = a;
                g.panelIndex = a->ObjectInternalInteger;
                g.panelPos = ToVec(a->Location);
                g.why = std::string(door->GetName()) + " " + now + " -> " + c.want + " by " + a->GetName();
                out.push_back(std::move(g));
            }
        }
    return out;
}

bool AutoDoor(void* actor)
{
    auto* a = static_cast<AActor*>(actor);
    if (!a || !a->IsA(GAME_CLASS(ABioDoor)))
        return false;
    auto* door = static_cast<ABioArtPlaceable*>(a);
    if (!door->m_oBehavior)
        return false;
    UBioArtPlaceableBehavior_execGetUseCase_Parms p{};
    if (!GameUI::Call(door->m_oBehavior, "Function SFXGame.BioArtPlaceableBehavior.GetUseCase", &p))
        return false;
    // APL_USE_PROXIMITY, _ENTER, _EXIT: the door opens as the player comes up to it.
    return p.ReturnValue >= 5 && p.ReturnValue <= 7;
}

// ---- elevators ----

namespace {

constexpr float kPanelNearCar = 500.f; // an elevator without a labelled panel: its console is this close to the car

// The variable a Kismet op links under `desc` (its first), or null.
USequenceVariable* LinkedVar(USequenceOp* op, const char* desc)
{
    for (int i = 0; i < op->VariableLinks.Count; i++) {
        FSeqVarLink& l = op->VariableLinks.Data[i];
        if (l.LinkedVariables.Count < 1 || !l.LinkDesc.Data || l.LinkDesc.Count < 2)
            continue;
        if (GameUI::Narrow(l.LinkDesc.Data, l.LinkDesc.Count - 1) == desc)
            return l.LinkedVariables.Data[0];
    }
    return nullptr;
}

AActor* LinkedActor(USequenceOp* op, const char* desc)
{
    USequenceVariable* v = LinkedVar(op, desc);
    if (!v || !v->IsA(GAME_CLASS(USeqVar_Object)))
        return nullptr;
    UObject* o = static_cast<USeqVar_Object*>(v)->ObjValue;
    return o && o->IsA(GAME_CLASS(AActor)) ? static_cast<AActor*>(o) : nullptr;
}

std::string LinkedStrRef(USequenceOp* op, const char* desc)
{
    USequenceVariable* v = LinkedVar(op, desc);
    if (!v || !v->IsA(GAME_CLASS(UBioSeqVar_StrRef)))
        return {};
    return GameUI::StringRef(static_cast<UBioSeqVar_StrRef*>(v)->m_srValue);
}

} // namespace

std::vector<Elevator> Elevators()
{
    std::vector<Elevator> out;
    std::vector<Entity> census; // filled on first need: panel fallback
    bool haveCensus = false;
    TArray<UObject*>* objs = UObject::GObjObjects();
    for (int i = 0; objs && i < objs->Count; i++) {
        UObject* o = objs->Data[i];
        if (!o || !o->Class || !o->IsA(GAME_CLASS(USequenceOp)) || strncmp(o->Name.GetName(), "Default__", 9) == 0)
            continue;
        auto* op = static_cast<USequenceOp*>(o);
        // Two prefab generations: the Citadel's (ElevatorCar, ExteriorDoorTop/Bottom, labelled panel)
        // and the Normandy's (Mover_Floor, Exterior_Door_Origin/Dest).
        AActor* car = LinkedActor(op, "ElevatorCar");
        AActor* doors[2] = {LinkedActor(op, "ExteriorDoorTop"), LinkedActor(op, "ExteriorDoorBottom")};
        if (!car) {
            car = LinkedActor(op, "Mover_Floor");
            doors[0] = LinkedActor(op, "Exterior_Door_Origin");
            doors[1] = LinkedActor(op, "Exterior_Door_Dest");
        }
        if (!car || !doors[0] || !doors[1])
            continue;
        Elevator e;
        e.stop[0] = ToVec(doors[0]->Location);
        e.stop[1] = ToVec(doors[1]->Location);
        e.label[0] = LinkedStrRef(op, "LabelAtTop");
        e.label[1] = LinkedStrRef(op, "LabelAtBottom");
        AActor* panel = LinkedActor(op, "TripDirectionLabelledPlaceable");
        if (panel) {
            e.panel = panel;
            e.panelIndex = panel->ObjectInternalInteger;
            e.panelPos = ToVec(panel->Location);
        } else {
            if (!haveCensus) {
                census = Census();
                haveCensus = true;
            }
            Vec c = ToVec(car->Location);
            float best = kPanelNearCar;
            for (const Entity& en : census) {
                if (en.kind != Kind::Interactive)
                    continue;
                float dx = en.pos.x - c.x, dy = en.pos.y - c.y, dz = en.pos.z - c.z;
                float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (d < best) {
                    best = d;
                    e.panel = en.actor;
                    e.panelIndex = en.index;
                    e.panelPos = en.pos;
                }
            }
        }
        e.detail = op->GetFullName(false); // one call per statement: it returns a shared buffer
        e.detail += std::string(" car ") + car->GetFullName(false);
        out.push_back(std::move(e));
    }
    return out;
}

bool InElevator()
{
    ABioPlayerController* pc = LivePC();
    return pc && pc->bInElevator;
}

bool DirectlyReachable(void* actor, int index, const Vec& point)
{
    ABioPlayerController* pc = LivePC();
    if (!pc || !pc->Pawn)
        return false;
    if (actor) {
        if (!HandleAlive(actor, index))
            return false;
        AController_execActorReachable_Parms p{};
        p.anActor = static_cast<AActor*>(actor);
        return GameUI::Call(pc, "Function Engine.Controller.ActorReachable", &p) && p.ReturnValue;
    }
    AController_execPointReachable_Parms p{};
    p.aPoint = ToF(point);
    return GameUI::Call(pc, "Function Engine.Controller.PointReachable", &p) && p.ReturnValue;
}

// ---- the level's path-node network, searched by us ----
//
// The engine's FindPathToward never routed the player: it needs the pawn's anchor, and the player
// is anchored to the PlayerStart it spawned on (not linked to the network) or to nothing at all
// (its anchor search fails). So the network is read directly: every NavigationPoint in the visible
// levels, linked by its ReachSpecs (the walkable links the level's path build made), searched with
// A*. The ends attach to the nearest nodes a line trace can see.

namespace {

std::string gRouteDiag = "no route searched yet";

constexpr int kReachProscribed = 128; // ReachSpec reachFlags R_PROSCRIBED: never walk this link
constexpr int kReachJump = 8 | 32;     // R_JUMP | R_HIGHJUMP: the player cannot jump in LE1
constexpr float kFallPenalty = 4000.f; // a link that drops off a ledge: only when nothing else goes
constexpr float kAnchorRange = 5000.f;
constexpr int kAnchorTries = 16;
constexpr float kTargetBody = 200.f; // a trace stopped this close to the point hit the target itself
constexpr float kHiddenAttachPenalty = 500.f; // goal attach: a hidden node counts this much further

struct NavGraph {
    std::vector<ANavigationPoint*> nodes;
    std::vector<Vec> pos;
    std::vector<std::vector<std::pair<int, float>>> out; // (to, cost)
    std::vector<bool> hasIn;
    std::vector<bool> hidden; // in a sub-level loaded but not shown now (no collision there yet)
    int edges = 0, jumps = 0, falls = 0, special = 0, hiddenNodes = 0;
};

// Links only a scripted move can take (mantle over cover, climb, ladder, teleport, cover swaps):
// the player's walk cannot follow them.
bool UnwalkableSpec(UReachSpec* spec)
{
    return spec->IsA(GAME_CLASS(UMantleReachSpec)) || spec->IsA(GAME_CLASS(UCeilingReachSpec)) ||
           spec->IsA(GAME_CLASS(UFloorToCeilingReachSpec)) || spec->IsA(GAME_CLASS(UWallTransReachSpec)) ||
           spec->IsA(GAME_CLASS(UTeleportReachSpec)) || spec->IsA(GAME_CLASS(ULadderReachSpec)) ||
           spec->IsA(GAME_CLASS(UCoverSlipReachSpec)) || spec->IsA(GAME_CLASS(USwatTurnReachSpec));
}

void BuildNavGraph(ABioPlayerController* pc, float pawnRadius, NavGraph& g)
{
    // Hidden sub-levels too: a hub keeps its next areas loaded but hidden until the player walks
    // near, and without their nodes the search aims at whatever shown node is nearest the goal in
    // a straight line (on the Citadel, a dead end below the goal: walked to, then walked back from).
    std::vector<ULevelBase*> levels, hiddenLevels;
    CollectLevels(pc, levels, &hiddenLevels);
    const size_t shownCount = levels.size();
    levels.insert(levels.end(), hiddenLevels.begin(), hiddenLevels.end());
    std::unordered_map<ANavigationPoint*, int> slot;
    for (size_t l = 0; l < levels.size(); l++) {
        ULevelBase* level = levels[l];
        for (int i = 0; i < level->Actors.Count; i++) {
            AActor* a = level->Actors.Data[i];
            if (!a || !a->Class || a->bDeleteMe || ::IsDefaultObject(a) || !a->IsA(GAME_CLASS(ANavigationPoint)))
                continue;
            // Hopper waypoints (floor, wall, ceiling) are the leaping enemies' own network, up walls
            // and across the ceiling (Peak 15's reactor level): no way for the player.
            if (a->IsA(GAME_CLASS(ABioWP_Hopper)))
                continue;
            auto* n = static_cast<ANavigationPoint*>(a);
            if (slot.emplace(n, static_cast<int>(g.nodes.size())).second) {
                g.nodes.push_back(n);
                g.pos.push_back(ToVec(n->Location));
                g.hidden.push_back(l >= shownCount);
                g.hiddenNodes += l >= shownCount ? 1 : 0;
            }
        }
    }
    g.out.assign(g.nodes.size(), {});
    g.hasIn.assign(g.nodes.size(), false);
    for (size_t i = 0; i < g.nodes.size(); i++) {
        ANavigationPoint* n = g.nodes[i];
        for (int j = 0; j < n->PathList.Count; j++) {
            UReachSpec* spec = n->PathList.Data[j];
            if (!spec || spec->bDisabled || (spec->reachFlags & kReachProscribed))
                continue;
            if (UnwalkableSpec(spec)) {
                g.special++;
                continue;
            }
            if (spec->reachFlags & kReachJump) {
                g.jumps++;
                continue;
            }
            if (spec->CollisionRadius > 0 && spec->CollisionRadius + 1 < pawnRadius)
                continue; // too narrow for the player
            AActor* endActor = spec->End.Actor;
            if (!endActor || !endActor->IsA(GAME_CLASS(ANavigationPoint)))
                continue;
            auto it = slot.find(static_cast<ANavigationPoint*>(endActor));
            if (it == slot.end() || it->second == static_cast<int>(i))
                continue;
            ANavigationPoint* end = it->first;
            if (end->bBlocked)
                continue;
            float d = spec->Distance > 0 ? static_cast<float>(spec->Distance)
                                         : std::sqrt(std::pow(g.pos[i].x - g.pos[it->second].x, 2.f) +
                                                     std::pow(g.pos[i].y - g.pos[it->second].y, 2.f) +
                                                     std::pow(g.pos[i].z - g.pos[it->second].z, 2.f));
            float extra = end->ExtraCost > 0 ? static_cast<float>(std::min(end->ExtraCost, 100000)) : 0.f;
            if (spec->MaxLandingVelocity > 0) {
                extra += kFallPenalty;
                g.falls++;
            }
            g.out[i].push_back({it->second, d + extra});
            g.hasIn[it->second] = true;
            g.edges++;
        }
    }
}

float Dist(const Vec& a, const Vec& b)
{
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// A pawn-sized box (its bottom lifted one step, so stairs pass) slides between two body-centre
// points (the player's location, a path node's) without hitting the level. A thin line would see
// over a wall's top edge to a node the player cannot walk to.
bool BodyClear(const Vec& a, const Vec& b, const PawnShape& shape)
{
    float lift = shape.maxStep + 2.f;
    float ez = std::max(10.f, shape.halfHeight - lift * 0.5f - 2.f);
    float up = lift + ez - shape.halfHeight; // from the body centre to the lifted box's centre
    Vec ext{shape.radius * 0.85f, shape.radius * 0.85f, ez};
    return !Trace(Vec{a.x, a.y, a.z + up}, Vec{b.x, b.y, b.z + up}, ext, false).blocked;
}

// The nearest linked node a line trace sees from `at` (height counts double: a node a floor up or
// down is not near). `leaving` = the node must have links out (the start), else links in (the goal).
// The start must be walkable to (`shape`): a box sweep, not a line.
int AttachNode(const NavGraph& g, const Vec& at, bool leaving, const PawnShape& shape)
{
    std::vector<std::pair<float, int>> cands;
    for (size_t i = 0; i < g.nodes.size(); i++) {
        if (leaving ? g.out[i].empty() : !g.hasIn[i])
            continue;
        if (leaving && g.hidden[i])
            continue; // traces pass through hidden walls: the start must be on shown ground
        float dx = g.pos[i].x - at.x, dy = g.pos[i].y - at.y, dz = 2.f * (g.pos[i].z - at.z);
        // A hidden node's walls have no collision yet: the line trace sees through them, so a shown
        // node goes first unless the hidden one is clearly nearer.
        float d = std::sqrt(dx * dx + dy * dy + dz * dz) + (g.hidden[i] ? kHiddenAttachPenalty : 0.f);
        if (d < kAnchorRange)
            cands.push_back({d, static_cast<int>(i)});
    }
    std::sort(cands.begin(), cands.end());
    // Traced from the node toward the point: a hit on the target's own body (a door's frame, a
    // crate) still counts as in sight.
    for (size_t k = 0; k < cands.size() && k < static_cast<size_t>(kAnchorTries); k++) {
        const Vec& node = g.pos[cands[k].second];
        if (leaving) {
            if (BodyClear(at, node, shape))
                return cands[k].second;
            continue;
        }
        TraceHit hit = Trace(node, at, Vec{}, false);
        if (!hit.blocked || Dist(hit.loc, at) < kTargetBody)
            return cands[k].second;
    }
    return -1;
}

} // namespace

bool FindRoute(void* actor, int index, const Vec& point, std::vector<Vec>& out, bool& partial)
{
    out.clear();
    partial = false;
    ABioPlayerController* pc = LivePC();
    ABioPawn* pawn = PlayerPawn();
    if (!pc || !pawn)
        return false;
    Vec goal = point;
    if (actor) {
        if (!HandleAlive(actor, index))
            return false;
        goal = ToVec(static_cast<AActor*>(actor)->Location);
    }
    Vec from = ToVec(pawn->Location);
    PawnShape shape;
    Shape(shape);

    NavGraph g;
    BuildNavGraph(pc, shape.radius, g);
    char diag[384];
    int s = AttachNode(g, from, true, shape);
    int t = AttachNode(g, goal, false, shape);
    auto name = [&](int i) { return i < 0 ? "none" : g.nodes[i]->GetName(); };
    if (s < 0) {
        snprintf(diag, sizeof(diag), "nodes=%zu links=%d start=%s goal=%s: no node in sight", g.nodes.size(), g.edges,
                 name(s), name(t));
        gRouteDiag = diag;
        return false;
    }

    // A* from s to t; when t is unreachable, the reached node nearest the goal ends a partial route.
    size_t n = g.nodes.size();
    std::vector<float> cost(n, 1e30f);
    std::vector<int> prev(n, -1);
    std::vector<bool> done(n, false);
    using QItem = std::pair<float, int>;
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> open;
    // No node in sight of the goal: search the whole reachable network for the node nearest it.
    const Vec aimAt = t >= 0 ? g.pos[t] : goal;
    cost[s] = 0;
    open.push({Dist(g.pos[s], aimAt), s});
    int best = s;
    float bestH = Dist(g.pos[s], goal);
    int expanded = 0;
    while (!open.empty()) {
        int u = open.top().second;
        open.pop();
        if (done[u])
            continue;
        done[u] = true;
        expanded++;
        float h = Dist(g.pos[u], goal);
        if (h < bestH) {
            bestH = h;
            best = u;
        }
        if (u == t)
            break;
        for (auto [v, c] : g.out[u]) {
            float nc = cost[u] + c;
            if (nc < cost[v]) {
                cost[v] = nc;
                prev[v] = u;
                open.push({nc + Dist(g.pos[v], aimAt), v});
            }
        }
    }
    int end = t >= 0 && done[t] ? t : best;
    partial = end != t;
    std::vector<int> chain;
    for (int u = end; u >= 0; u = prev[u])
        chain.push_back(u);
    std::reverse(chain.begin(), chain.end());

    // Skip ahead: the player usually stands past the first nodes already. Start at the furthest of
    // the first few nodes in plain sight.
    size_t first = 0;
    for (size_t k = std::min<size_t>(chain.size(), 4); k-- > 1;)
        if (!g.hidden[chain[k]] && BodyClear(from, g.pos[chain[k]], shape)) {
            first = k;
            break;
        }
    for (size_t k = first; k < chain.size(); k++)
        out.push_back(g.pos[chain[k]]);
    if (!partial || bestH < 300.f) {
        partial = false;
        out.push_back(goal);
    }
    int hiddenOnRoute = 0;
    for (size_t k = first; k < chain.size(); k++)
        hiddenOnRoute += g.hidden[chain[k]] ? 1 : 0;
    snprintf(diag, sizeof(diag), "nodes=%zu (%d hidden) links=%d (jump %d, special %d skipped, fall %d) start=%s goal=%s%s expanded=%d route=%zu nodes (%d hidden)%s",
             n, g.hiddenNodes, g.edges, g.jumps, g.special, g.falls, name(s), name(t), t >= 0 && g.hidden[t] ? " (hidden)" : "",
             expanded, chain.size() - first, hiddenOnRoute, partial ? " (partial)" : "");
    std::string hops;
    for (size_t k = first; k < chain.size(); k++) {
        const char* via = "";
        if (k > 0) {
            ANavigationPoint* a = g.nodes[chain[k - 1]];
            for (int j = 0; j < a->PathList.Count; j++) {
                UReachSpec* sp = a->PathList.Data[j];
                if (sp && sp->End.Actor == g.nodes[chain[k]]) {
                    via = sp->Class->Name.GetName();
                    break;
                }
            }
        }
        char h[128];
        snprintf(h, sizeof(h), " %s(%.0f %.0f %.0f)", via, g.pos[chain[k]].x, g.pos[chain[k]].y, g.pos[chain[k]].z);
        hops += h;
    }
    LOG_INFO("World: route nodes%s", hops.c_str());
    gRouteDiag = diag;
    return !out.empty();
}

std::string RouteDiagnostics() { return gRouteDiag; }

// ---- Peak 15's Mira core puzzle (BIOA_ICE50_06_DSG Mira_Core_Puzzle) ----
//
// Its state lives in named Kismet ints of that sequence: nMem<core>_<module> is 1 while that module
// sits on that core (module 1 the smallest; all start on core 1), nMem0 the module in transit (0 none).

namespace {

struct KismetInt {
    USeqVar_Int* var = nullptr;
    int index = -1;
};
KismetInt gHanoiVars[4][5]; // [core 1-3][module 1-4]; [0][0] = nMem0
ULONGLONG gHanoiScanAt = 0;
constexpr ULONGLONG kHanoiRescanMs = 1000;

bool HanoiVarsLive()
{
    if (!HandleAlive(gHanoiVars[0][0].var, gHanoiVars[0][0].index))
        return false;
    for (int c = 1; c <= 3; c++)
        for (int m = 1; m <= 4; m++)
            if (!HandleAlive(gHanoiVars[c][m].var, gHanoiVars[c][m].index))
                return false;
    return true;
}

void ScanHanoiVars()
{
    for (auto& row : gHanoiVars)
        for (KismetInt& k : row)
            k = {};
    TArray<UObject*>* objs = UObject::GObjObjects();
    for (int i = 0; objs && i < objs->Count; i++) {
        UObject* o = objs->Data[i];
        if (!o || !o->Class || !o->Outer || !o->IsA(GAME_CLASS(USeqVar_Int)) || ::IsDefaultObject(o))
            continue;
        if (strcmp(o->Outer->Name.GetName(), "Mira_Core_Puzzle") != 0)
            continue;
        auto* v = static_cast<USeqVar_Int*>(o);
        // An FName keeps a trailing "_<n>" apart as its Number (n + 1): "nMem1_3" is "nMem1", 4.
        std::string name = v->VarName.GetName();
        if (v->VarName.Number > 0)
            name += "_" + std::to_string(v->VarName.Number - 1);
        const char* n = name.c_str();
        int c = 0, m = 0;
        if (strcmp(n, "nMem0") == 0)
            gHanoiVars[0][0] = {v, i};
        else if (sscanf(n, "nMem%d_%d", &c, &m) == 2 && c >= 1 && c <= 3 && m >= 1 && m <= 4)
            gHanoiVars[c][m] = {v, i};
    }
    int found = 0;
    for (auto& row : gHanoiVars)
        for (KismetInt& k : row)
            found += k.var != nullptr;
    LOG_INFO("World: Mira puzzle variables found: %d of 13", found);
}

} // namespace

std::vector<std::string> MinigameButtonKeys(int buttons)
{
    std::vector<std::string> out(buttons);
    ABioPlayerController* pc = LivePC();
    if (!pc)
        return out;
    // The minigame mode's own bindings (BIOInput.ini [SFXGame.SFXGameModeMinigame] plus the
    // keyboard layout's section): "Left" -> "MinigameButton 2", or through an alias
    // ("A" -> "PC_MinigameX" -> "MinigameButton 2").
    USFXGameModeBase* mode = nullptr;
    TArray<UObject*>* objs = UObject::GObjObjects();
    for (int i = 0; objs && i < objs->Count && !mode; i++) {
        UObject* o = objs->Data[i];
        if (o && o->Class && o->Outer == pc && strcmp(o->Class->Name.GetName(), "SFXGameModeMinigame") == 0)
            mode = static_cast<USFXGameModeBase*>(o);
    }
    if (!mode)
        return out;
    std::vector<std::pair<std::string, std::string>> binds; // key or alias name -> command
    for (TArray<FKeyBind>* list : {&mode->Bindings, &mode->LocalizedBindings})
        for (int i = 0; i < list->Count; i++) {
            const FKeyBind& b = list->Data[i];
            if (b.Control || b.Shift || b.Alt)
                continue;
            binds.emplace_back(b.Name.GetName(), b.Command.Data && b.Command.Count > 0
                                                     ? GameUI::Narrow(b.Command.Data, b.Command.Count - 1)
                                                     : std::string());
        }
    auto resolve = [&](std::string cmd) {
        for (int depth = 0; depth < 4 && cmd.rfind("MinigameButton ", 0) != 0; depth++) {
            auto it = std::find_if(binds.begin(), binds.end(), [&](const auto& b) { return b.first == cmd; });
            if (it == binds.end())
                return std::string();
            cmd = it->second;
        }
        return cmd;
    };
    for (const auto& [key, cmd] : binds) {
        if (key.rfind("Xbox", 0) == 0 || key.rfind("PC_", 0) == 0 || key.rfind("Console_", 0) == 0)
            continue; // a pad button, or an alias rather than a key
        const std::string r = resolve(cmd);
        int n = -1;
        if (sscanf(r.c_str(), "MinigameButton %d", &n) == 1 && n >= 0 && n < buttons && out[n].empty())
            out[n] = key;
    }
    return out;
}

bool MiraPuzzle(HanoiPuzzle& out)
{
    if (!HanoiVarsLive()) {
        const ULONGLONG now = GetTickCount64();
        if (now - gHanoiScanAt < kHanoiRescanMs)
            return false;
        gHanoiScanAt = now;
        ScanHanoiVars();
        if (!HanoiVarsLive())
            return false;
    }
    out = {};
    out.held = gHanoiVars[0][0].var->IntValue;
    for (int c = 1; c <= 3; c++)
        for (int m = 1; m <= 4; m++)
            if (gHanoiVars[c][m].var->IntValue && m != out.held)
                out.cores[c - 1].push_back(m);
    return true;
}

// ---- Rift Station's cure mixing (BIOA_ICE60_10_DSG Cure_Puzzle) ----
//
// Its state is in named Kismet ints of the Cure_Puzzle sequence. Each vial's sub-sequence
// (Start_Mixing.Vial_<n>) copies one unnamed float literal, the delay between 1% steps, into
// nFillDelay when that vial starts: scaling those literals changes the bar's speed.

namespace {

constexpr const char* kCureVarNames[] = {"nPuzzleState", "nCompletionCount", "nButtonColor", "nBarFill",
                                         "nLowRange", "nHighRange"};
constexpr int kCureVars = int(std::size(kCureVarNames));
constexpr float kCureVanillaDelay[4] = {0.025f, 0.025f, 0.02f, 0.015f}; // Vial_1..4, seconds per %
KismetInt gCureVars[kCureVars];
struct KismetFloat {
    USeqVar_Float* var = nullptr;
    int index = -1;
};
KismetFloat gCureDelays[4];
ULONGLONG gCureScanAt = 0;

bool CureVarsLive()
{
    for (const KismetInt& k : gCureVars)
        if (!HandleAlive(k.var, k.index))
            return false;
    return true;
}

void ScanCureVars()
{
    for (KismetInt& k : gCureVars)
        k = {};
    for (KismetFloat& k : gCureDelays)
        k = {};
    TArray<UObject*>* objs = UObject::GObjObjects();
    for (int i = 0; objs && i < objs->Count; i++) {
        UObject* o = objs->Data[i];
        if (!o || !o->Class || !o->Outer || ::IsDefaultObject(o))
            continue;
        const char* seq = o->Outer->Name.GetName();
        if (o->IsA(GAME_CLASS(USeqVar_Int)) && strcmp(seq, "Cure_Puzzle") == 0) {
            auto* v = static_cast<USeqVar_Int*>(o);
            if (v->VarName.Number > 0)
                continue; // none of ours carries a "_<n>" suffix
            for (int k = 0; k < kCureVars; k++)
                if (strcmp(v->VarName.GetName(), kCureVarNames[k]) == 0)
                    gCureVars[k] = {v, i};
        } else if (o->IsA(GAME_CLASS(USeqVar_Float)) && strcmp(seq, "Vial") == 0 && o->Outer->Outer &&
                   strcmp(o->Outer->Outer->Name.GetName(), "Start_Mixing") == 0) {
            // "Vial_3" is the FName "Vial" with Number 4.
            const int n = o->Outer->Name.Number - 1;
            if (n >= 1 && n <= 4)
                gCureDelays[n - 1] = {static_cast<USeqVar_Float*>(o), i};
        }
    }
    int found = 0, delays = 0;
    for (const KismetInt& k : gCureVars)
        found += k.var != nullptr;
    for (const KismetFloat& k : gCureDelays)
        delays += k.var != nullptr;
    LOG_INFO("World: cure puzzle variables found: %d of %d, vial delays %d of 4", found, kCureVars, delays);
}

bool CureReady()
{
    if (CureVarsLive())
        return true;
    const ULONGLONG now = GetTickCount64();
    if (now - gCureScanAt < kHanoiRescanMs)
        return false;
    gCureScanAt = now;
    ScanCureVars();
    return CureVarsLive();
}

} // namespace

bool RiftCurePuzzle(CurePuzzle& out)
{
    if (!CureReady())
        return false;
    out.state = gCureVars[0].var->IntValue;
    out.vial = gCureVars[1].var->IntValue;
    out.button = gCureVars[2].var->IntValue;
    out.fill = gCureVars[3].var->IntValue;
    out.low = gCureVars[4].var->IntValue;
    out.high = gCureVars[5].var->IntValue;
    return true;
}

void TuneCurePuzzle(int percent)
{
    if (!CureReady() || percent <= 0)
        return;
    for (int n = 0; n < 4; n++)
        if (HandleAlive(gCureDelays[n].var, gCureDelays[n].index))
            gCureDelays[n].var->FloatValue =
                kCureVanillaDelay[n] * 100.0f / float(percent);
}

} // namespace World
