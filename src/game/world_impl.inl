// World implementation — see world.h. Included by plugin.cpp ONLY, after game_ui_impl.inl: it
// reuses GameUI's call and string helpers, and like them calls the ORIGINAL ProcessEvent with the
// SDK's own parameter structs (never the generated wrappers, which rewrite FunctionFlags).
//
// GAME THREAD ONLY.

#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <queue>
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

ABioPawn* PlayerPawn()
{
    ABioPlayerController* pc = LivePC();
    if (!pc || !pc->Pawn || !pc->Pawn->IsA(ABioPawn::StaticClass()))
        return nullptr;
    return static_cast<ABioPawn*>(pc->Pawn);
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
    ABioPawn* player = PlayerPawn();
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
bool PlaceableTargetable(UBioArtPlaceableBehavior* behavior)
{
    UBioActorBehavior_execGetTargetable_Parms p{};
    return GameUI::Call(behavior, "Function SFXGame.BioActorBehavior.GetTargetable", &p) && p.ReturnValue;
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

void CollectLevels(ABioPlayerController* pc, std::vector<ULevelBase*>& out)
{
    AWorldInfo* wi = pc->WorldInfo;
    if (!wi)
        return;
    if (wi->Outer && wi->Outer->IsA(ULevelBase::StaticClass()))
        out.push_back(static_cast<ULevelBase*>(wi->Outer));
    for (int i = 0; i < wi->StreamingLevels.Count; i++) {
        ULevelStreaming* s = wi->StreamingLevels.Data[i];
        if (s && s->LoadedLevel && s->bIsVisible)
            out.push_back(s->LoadedLevel);
    }
}

// What the use key does to a character (SFXGameModeDefault.Used -> BioAiController.PlayerActivate):
// fire its Kismet "On Player Activate" events, which start its conversation or bark. Activatable =
// one such event is enabled, wired to something, and not used up. GetPlayerSelectable is NOT this:
// it is false for Joker, who talks.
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

void Classify(AActor* a, ABioPlayerController* pc, ABioPawn* player, std::vector<Entity>& out)
{
    Entity e;
    e.actor = a;
    e.index = a->ObjectInternalInteger;
    e.pos = ToVec(a->Location);

    if (a->IsA(ABioPawn::StaticClass())) {
        if (a == player)
            return;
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
        if (e.kind == Kind::Person)
            e.usable = HasLiveEvent(a, UBioSeqEvt_OnPlayerActivate::StaticClass());
        out.push_back(std::move(e));
        return;
    }
    if (a->IsA(ABioVehicleBase::StaticClass())) {
        ABioVehicleBase* v = static_cast<ABioVehicleBase*>(a);
        e.kind = Kind::Vehicle;
        e.name = v->m_sVehicleName ? GameUI::StringRef(v->m_sVehicleName) : std::string();
        out.push_back(std::move(e));
        return;
    }
    if (a->IsA(ABioArtPlaceable::StaticClass())) {
        ABioArtPlaceable* p = static_cast<ABioArtPlaceable*>(a);
        UBioArtPlaceableBehavior* b = p->m_oBehavior;
        if (!b)
            return;
        e.state = PlaceableState(p, b);
        LogStateOnce(e.state, a);
        if (a->IsA(ABioDoor::StaticClass())) {
            e.kind = Kind::Door;
        } else if (!PlaceableTargetable(b)) {
            return; // the reticle never lands on it: nothing the player can use (yet)
        } else if (a->IsA(ABioContainer::StaticClass()) || PlaceableHasTreasure(b)) {
            e.kind = Kind::Container;
        } else if (PlaceableInteractive(b)) {
            e.kind = Kind::Interactive;
        } else {
            return;
        }
        e.name = GameName(b);
        out.push_back(std::move(e));
        return;
    }
    if (a->IsA(ABioMapNote::StaticClass())) {
        ABioMapNote* n = static_cast<ABioMapNote*>(a);
        if (!n->m_bShowOnAreamap && !n->m_bShowOnRadar)
            return;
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
        out.push_back(std::move(e));
    }
}

} // namespace

void ObserveEventPre(void* object, void* function)
{
    ResolveNames();
    if (!gNameResolved || !object || !function)
        return;
    UFunction* fn = static_cast<UFunction*>(function);
    if (!SameName(fn->Name, gPlayerTickName))
        return;
    UObject* obj = static_cast<UObject*>(object);
    if (!obj->IsA(ABioPlayerController::StaticClass()))
        return;
    gPC = static_cast<ABioPlayerController*>(obj);
    gPCIndex = obj->ObjectInternalInteger;
    gPCSeenAt = GetTickCount64();

    UPlayerInput* in = gPC->PlayerInput;
    if (!gMoveHook || !in)
        return;
    MoveAxes real{in->aBaseY, in->aStrafe};
    MoveAxes injected;
    if (gMoveHook(real, injected)) {
        in->aBaseY = injected.forward;
        in->aStrafe = injected.strafe;
    }
}

void SetMoveHook(MoveHook hook) { gMoveHook = std::move(hook); }

bool Player(PlayerView& out)
{
    ABioPlayerController* pc = LivePC();
    ABioPawn* pawn = PlayerPawn();
    if (!pc || !pawn)
        return false;
    out.pos = ToVec(pawn->Location);
    out.yaw = pc->Rotation.Yaw;
    if (pc->PlayerCamera)
        out.cameraYaw = pc->PlayerCamera->CameraCache.POV.Rotation.Yaw;
    else
        out.cameraYaw = out.yaw;
    out.pawn = pawn;
    return true;
}

bool PlayerHasControl()
{
    ABioPlayerController* pc = LivePC();
    return pc && PlayerPawn() && !pc->bCinematicMode;
}

bool CurrentSelection(Selection& out)
{
    out = Selection{};
    ABioPlayerController* pc = LivePC();
    ABioPawn* player = PlayerPawn();
    if (!pc || !player || !pc->m_oPlayerSelection)
        return false;
    UBioPlayerSelection* sel = pc->m_oPlayerSelection;
    AActor* a = sel->m_oCurrentSelectionTarget;
    if (!a || a->bDeleteMe || !a->oBioComponent || !a->oBioComponent->IsA(UBioActorBehavior::StaticClass()))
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
    UBioActorBehavior_execIsWithinUseRange_Parms r{};
    r.vRefLocation = player->Location;
    out.inUseRange = GameUI::Call(b, "Function SFXGame.BioActorBehavior.IsWithinUseRange", &r) && r.ReturnValue;
    return true;
}

std::vector<Entity> Census()
{
    std::vector<Entity> out;
    ABioPlayerController* pc = LivePC();
    if (!pc)
        return out;
    ABioPawn* player = PlayerPawn();
    std::vector<ULevelBase*> levels;
    CollectLevels(pc, levels);
    std::vector<AActor*> proxies;
    for (ULevelBase* level : levels) {
        for (int i = 0; i < level->Actors.Count; i++) {
            AActor* a = level->Actors.Data[i];
            if (!a || !a->Class || a->bDeleteMe || ::IsDefaultObject(a))
                continue;
            if (a->bHidden) {
                if (a->IsA(ABioArtPlaceable::StaticClass()) &&
                    HasLiveEvent(a, UBioSeqEvt_ArtPlaceableUsed::StaticClass()))
                    proxies.push_back(a);
                continue;
            }
            Classify(a, pc, player, out);
        }
    }
    // A seated character the player talks to may have no use event of its own: the conversation
    // hangs off an invisible usable placeable over its seat (Joker: BioInert "placu_joker"). Such a
    // proxy makes the nearest person on it usable; the proxy itself is not listed.
    constexpr float kProxyReach = 250.f;
    for (AActor* proxy : proxies) {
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
        if (best && !best->usable) {
            best->usable = true;
            static std::unordered_set<int> sLogged;
            if (sLogged.insert(best->index).second)
                LOG_INFO("World: %s is usable through hidden %s (%.0f units away)", best->name.c_str(),
                         proxy->GetFullName(false), std::sqrt(bestD));
        }
    }
    // Background crew and guards nobody can talk to are clutter to a listener: only people the use
    // key does something to are listed.
    out.erase(std::remove_if(out.begin(), out.end(),
                             [](const Entity& e) { return e.kind == Kind::Person && !e.usable; }),
              out.end());
    return out;
}

bool Locate(void* actor, int index, Vec& out)
{
    if (!HandleAlive(actor, index))
        return false;
    AActor* a = static_cast<AActor*>(actor);
    if (a->bDeleteMe || a->bHidden)
        return false;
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
    if (pc->PlayerCamera && pc->PlayerCamera->IsA(ASFXPlayerCamera::StaticClass())) {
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
    if (!pc || !pc->PlayerCamera || !pc->PlayerCamera->IsA(ASFXPlayerCamera::StaticClass()))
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
    ABioPawn* pawn = PlayerPawn();
    if (!pawn)
        return hit;
    // Called on the pawn: Actor.Trace never hits the actor it runs on.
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
    if (AActor* by = p.ReturnValue)
        hit.soft = by->IsA(ABioDoor::StaticClass()) || by->IsA(APawn::StaticClass());
    return hit;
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

struct NavGraph {
    std::vector<ANavigationPoint*> nodes;
    std::vector<Vec> pos;
    std::vector<std::vector<std::pair<int, float>>> out; // (to, cost)
    std::vector<bool> hasIn;
    int edges = 0, jumps = 0, falls = 0, special = 0;
};

// Links only a scripted move can take (mantle over cover, climb, ladder, teleport, cover swaps):
// the player's walk cannot follow them.
bool UnwalkableSpec(UReachSpec* spec)
{
    return spec->IsA(UMantleReachSpec::StaticClass()) || spec->IsA(UCeilingReachSpec::StaticClass()) ||
           spec->IsA(UFloorToCeilingReachSpec::StaticClass()) || spec->IsA(UWallTransReachSpec::StaticClass()) ||
           spec->IsA(UTeleportReachSpec::StaticClass()) || spec->IsA(ULadderReachSpec::StaticClass()) ||
           spec->IsA(UCoverSlipReachSpec::StaticClass()) || spec->IsA(USwatTurnReachSpec::StaticClass());
}

void BuildNavGraph(ABioPlayerController* pc, float pawnRadius, NavGraph& g)
{
    std::vector<ULevelBase*> levels;
    CollectLevels(pc, levels);
    std::unordered_map<ANavigationPoint*, int> slot;
    for (ULevelBase* level : levels)
        for (int i = 0; i < level->Actors.Count; i++) {
            AActor* a = level->Actors.Data[i];
            if (!a || !a->Class || a->bDeleteMe || ::IsDefaultObject(a) || !a->IsA(ANavigationPoint::StaticClass()))
                continue;
            auto* n = static_cast<ANavigationPoint*>(a);
            if (slot.emplace(n, static_cast<int>(g.nodes.size())).second) {
                g.nodes.push_back(n);
                g.pos.push_back(ToVec(n->Location));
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
            if (!endActor || !endActor->IsA(ANavigationPoint::StaticClass()))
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
        float dx = g.pos[i].x - at.x, dy = g.pos[i].y - at.y, dz = 2.f * (g.pos[i].z - at.z);
        float d = std::sqrt(dx * dx + dy * dy + dz * dz);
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
    char diag[256];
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
        if (BodyClear(from, g.pos[chain[k]], shape)) {
            first = k;
            break;
        }
    for (size_t k = first; k < chain.size(); k++)
        out.push_back(g.pos[chain[k]]);
    if (!partial || bestH < 300.f) {
        partial = false;
        out.push_back(goal);
    }
    snprintf(diag, sizeof(diag), "nodes=%zu links=%d (jump %d, special %d skipped, fall %d) start=%s goal=%s expanded=%d route=%zu nodes%s",
             n, g.edges, g.jumps, g.special, g.falls, name(s), name(t), expanded, chain.size() - first, partial ? " (partial)" : "");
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

} // namespace World
