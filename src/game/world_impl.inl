// World implementation — see world.h. Included by plugin.cpp ONLY, after game_ui_impl.inl: it
// reuses GameUI's call and string helpers, and like them calls the ORIGINAL ProcessEvent with the
// SDK's own parameter structs (never the generated wrappers, which rewrite FunctionFlags).
//
// GAME THREAD ONLY.

#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstring>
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

bool IsHostile(UBioEpicPawnBehavior* behavior, ABioPlayerController* pc)
{
    UBioEpicPawnBehavior_execIsHostile_Parms p{};
    p.InstigatedBy = pc;
    return GameUI::Call(behavior, "Function SFXGame.BioEpicPawnBehavior.IsHostile", &p) && p.ReturnValue;
}

bool PlaceableInteractive(UBioArtPlaceableBehavior* behavior)
{
    UBioArtPlaceableBehavior_eventIsInteractive_Parms p{};
    return GameUI::Call(behavior, "Function SFXGame.BioArtPlaceableBehavior.IsInteractive", &p) && p.ReturnValue;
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
        if (a->IsA(ABioDoor::StaticClass())) {
            e.kind = Kind::Door;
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
        // A journal-linked note keeps itself linked to its quest while the quest's newest task
        // names it (BioQuestMap task WaypointRef = this note's Tag): m_nLinkedQuest is the quest id
        // then, -1 otherwise (0 = not journal-linked); m_sJournalTask goes stale, so test the quest.
        // Verified live on Eden Prime 2026-11-13, area map never opened: linked under "Head to the
        // Dig Site", -1 once "Continue to Dig Site" (no marker) was added.
        if (n->m_nLinkedQuest > 0 && n->m_sJournalTask)
            e.objective = GameUI::StringRef(n->m_sJournalTask);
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

std::string RouteDiagnostics()
{
    ABioPlayerController* pc = LivePC();
    if (!pc || !pc->Pawn)
        return "no pawn";
    APawn* pawn = pc->Pawn;
    char buf[512];
    snprintf(buf, sizeof(buf),
             "anchor=%s lastAnchor=%s physics=%d pathSearchType=%d canWalk=%d findAnchorFailed=%.2f now=%.2f "
             "routeCache=%d moveTarget=%s",
             pawn->Anchor ? pawn->Anchor->GetName() : "none", pawn->LastAnchor ? pawn->LastAnchor->GetName() : "none",
             pawn->Physics, pawn->PathSearchType, pawn->bCanWalk ? 1 : 0, pawn->FindAnchorFailedTime,
             pc->WorldInfo ? pc->WorldInfo->TimeSeconds : -1.f, pc->RouteCache.Count,
             pc->MoveTarget ? pc->MoveTarget->GetName() : "none");
    return buf;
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

bool FindRoute(void* actor, int index, const Vec& point, std::vector<Vec>& out, bool& partial)
{
    out.clear();
    partial = false;
    ABioPlayerController* pc = LivePC();
    if (!pc || !pc->Pawn)
        return false;
    // The pawn keeps whatever anchor it last had — for the player usually the PlayerStart it spawned
    // on, which the path network does not connect. findPathToward reuses a kept anchor, so drop it
    // (and any "anchor search failed this frame" mark) and let the engine pick the best node.
    pc->Pawn->Anchor = nullptr;
    pc->Pawn->FindAnchorFailedTime = -1.f;
    AActor* next = nullptr;
    Vec goal = point;
    if (actor) {
        if (!HandleAlive(actor, index))
            return false;
        goal = ToVec(static_cast<AActor*>(actor)->Location);
        AController_execFindPathToward_Parms p{};
        p.anActor = static_cast<AActor*>(actor);
        p.bWeightDetours = 1;
        p.MaxPathLength = 0;
        p.bReturnPartial = 1;
        if (!GameUI::Call(pc, "Function Engine.Controller.FindPathToward", &p))
            return false;
        next = p.ReturnValue;
    } else {
        AController_execFindPathTo_Parms p{};
        p.aPoint = ToF(point);
        p.MaxPathLength = 0;
        p.bReturnPartial = 1;
        if (!GameUI::Call(pc, "Function Engine.Controller.FindPathTo", &p))
            return false;
        next = p.ReturnValue;
    }
    if (!next)
        return false;
    for (int i = 0; i < pc->RouteCache.Count; i++)
        if (ANavigationPoint* nav = pc->RouteCache.Data[i])
            out.push_back(ToVec(nav->Location));
    if (out.empty())
        out.push_back(ToVec(next->Location));
    // A partial route ends at the node nearest the goal; the goal itself is appended either way
    // and the walker decides whether the last leg is walkable.
    const Vec& last = out.back();
    float dx = last.x - goal.x, dy = last.y - goal.y;
    partial = std::sqrt(dx * dx + dy * dy) > 300.f && next != actor;
    out.push_back(goal);
    return true;
}

} // namespace World
