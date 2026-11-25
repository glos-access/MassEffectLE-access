// Combat feedback: hit, headshot, shield-hit and kill sounds for Shepard's own shots and powers.
// Included by plugin.cpp ONLY, after world_impl.inl (it uses World's player controller).
//
// Source: every damage application in LE1 goes through BioPawnBehavior.ProxyTakeDamage
// (reference/extracted/script/SFXGame/BioPawnBehavior.uc:935): shields (the Super call), then
// health, then ReactToDeath on a kill. It is a script-to-script call, so ProcessEvent never sees
// it; the ProcessInternal hook (plugin.cpp) brackets it and we compare the target's shields,
// health and death flag before and after. That is the real outcome of the hit, after difficulty,
// resistances, immunity and the conversation guard, rather than a polled health bar.
//
// GAME THREAD ONLY.

#include "mod_keys.h"
#include "settings.h"
#include "sfx.h"

#include <atomic>

namespace Combat {

namespace {

UFunction* gProxyTakeDamage = nullptr;
unsigned gResolveTries = 0;

constexpr ULONGLONG kHitFloorMs = 50;  // a shotgun's pellets are one cue, not a buzz
ULONGLONG gLastHitAt = 0;

struct Before {
    bool tracked = false;
    float shield = 0;
    float health = 0;
    bool dead = false;
};

float ShieldOf(UBioPawnBehavior* b)
{
    return b->m_oShield && b->m_oShield->m_pAttributes ? b->m_oShield->m_pAttributes->m_DamageCapacity : 0.0f;
}

float HealthOf(UBioPawnBehavior* b)
{
    return b->m_PawnAttributes ? b->m_PawnAttributes->m_HealthCurrent : 0.0f;
}

// The hit waits one tick for the game's own hit marker, which says whether it was a headshot
// (BioSFHandler_Reticule.ProcessImpacts(bIsHeadShot), the reticule's displayHitMarker): the damage
// call itself carries no bone (HitInfo.BoneName is None for every weapon hit, 2026-11-13).
enum class Pending { None, Hit, Shield };
Pending gPending = Pending::None;
bool gHeadshotSeen = false;
UFunction* gProcessImpacts = nullptr;

} // namespace

void ResolveFunctions()
{
    if ((gProxyTakeDamage && gProcessImpacts) || (++gResolveTries % 2000) != 1)
        return;
    gProxyTakeDamage =
        UObject::FindObject<UFunction>(const_cast<char*>("Function SFXGame.BioPawnBehavior.ProxyTakeDamage"));
    gProcessImpacts =
        UObject::FindObject<UFunction>(const_cast<char*>("Function SFXGame.BioSFHandler_Reticule.ProcessImpacts"));
    if (gProxyTakeDamage && gProcessImpacts)
        LOG_INFO("Combat: ProxyTakeDamage at %p, ProcessImpacts at %p", gProxyTakeDamage, gProcessImpacts);
}

bool Watches(UStruct* node) { return node && node == gProxyTakeDamage; }

// Before the function body runs: is this Shepard hurting someone? Remember the target's state.
Before Pre(UObject* context, FFrame* stack)
{
    Before b;
    if (!context || !context->IsA(GAME_CLASS(UBioPawnBehavior)))
        return b;
    auto* parms = reinterpret_cast<UBioPawnBehavior_execProxyTakeDamage_Parms*>(stack->Locals);
    ABioPlayerController* pc = World::LivePC();
    if (!pc || parms->InstigatedBy != pc)
        return b;
    auto* behavior = static_cast<UBioPawnBehavior*>(context);
    if (behavior->Owner == pc->Pawn)
        return b;  // our own grenade's blast
    b.tracked = true;
    b.shield = ShieldOf(behavior);
    b.health = HealthOf(behavior);
    b.dead = behavior->m_bIsDead;
    return b;
}

void Post(UObject* context, FFrame* stack, const Before& before)
{
    if (!before.tracked)
        return;
    auto* behavior = static_cast<UBioPawnBehavior*>(context);
    const float shieldLost = before.shield - ShieldOf(behavior);
    const float healthLost = before.health - HealthOf(behavior);
    const bool killed = !before.dead && behavior->m_bIsDead;

    LOG_DEBUG("Combat: hit %s shield -%.1f health -%.1f%s", context->GetName(), shieldLost, healthLost,
              killed ? " KILLED" : "");

    if (killed) {
        gPending = Pending::None;  // the kill sound says it all
        Sfx::Play(Sfx::Id::Kill);  // never rate-limited
        return;
    }
    if (shieldLost <= 0 && healthLost <= 0)
        return;  // immune, invulnerable, or in conversation: no damage, no cue
    const ULONGLONG now = GetTickCount64();
    if (now - gLastHitAt < kHitFloorMs)
        return;
    gLastHitAt = now;
    gPending = healthLost > 0 ? Pending::Hit : Pending::Shield;
}

// From the ProcessEvent hook: the reticule's hit marker (headshot flag).
void ObserveEvent(UFunction* function, void* parms)
{
    if (!function || !parms)
        return;
    if (function != gProcessImpacts)
        return;
    const bool head = static_cast<UBioSFHandler_Reticule_execProcessImpacts_Parms*>(parms)->bIsHeadShot;
    LOG_DEBUG("Combat: hit marker%s", head ? " HEADSHOT" : "");
    if (head)
        gHeadshotSeen = true;
}

// Once per tick: voice the hit held back for the marker.
void FlushHit()
{
    if (gPending != Pending::None)
        Sfx::Play(gHeadshotSeen ? Sfx::Id::HitHead : gPending == Pending::Hit ? Sfx::Id::Hit : Sfx::Id::HitShield);
    gPending = Pending::None;
    gHeadshotSeen = false;
}

// ==== auto-aim and the aim tone ===================================================================
//
// Design (the user's, carried over from the Cyberpunk and Fallout 4 mods):
// - armed by the game's own aim (right mouse: TightAim -> BioPlayerController.IsZoomed); no key;
// - locks the NEAREST hostile, wherever it is (behind you too); a visible one beats a hidden one;
//   its name is spoken on each new lock;
// - the camera is turned onto it every frame, so the mouse cannot pull the aim off; letting go of
//   aim hands the camera back;
// - aim point: the chest aim node; when that is covered, the first uncovered one (head, groin,
//   shoulders, knees);
// - the tone is binary: the lock loop plays while the crosshair is on the aim point AND the line
//   to it is clear ("fire now"); silence otherwise. No pan, pitch or rate coding.
// LE1 aims along the camera (Pawn.GetBaseAimRotation = the view): turning the camera is aiming.
// But the shot does NOT start at the camera: BioWeaponRanged fires from
// Pawn.GetWeaponStartTraceLocation (native, near Shepard; the Mako has its own) along that rotation.
// So on foot and in the Mako the aim,
// the line-of-sight trace and the on-target check all work from that shot origin, not the camera
// (2026-11-14: measured from the camera, cover right in front of the lens muted the tone while shots
// landed, and the over-the-shoulder offset sent shots past small targets while the tone played).
// Weapon spread (skill-based accuracy) still applies: the tone says the aim is right, not that
// every shot lands.
//
// Off with LE1Access.ini [Combat] AutoAim=0.

namespace {

constexpr float kMaxRange = 6000;         // 60 m, when the weapon's own range is unknown
constexpr float kVehicleRange = 10000;    // 100 m from the Mako: armatures and turrets fire from afar
constexpr int kVehicleSettleTicks = 8;    // the turrets swing after the camera: on target this long first
constexpr float kOnTargetMinMiss = 8.0f;  // on foot: the aim line passes this close to the point (or
constexpr float kOnTargetFrac = 0.4f;     // this share of the target's collision radius, if larger)
constexpr int kLosGraceTicks = 30;        // ~0.5 s hidden before the lock looks again
constexpr float kPi = 3.14159265358979f;
constexpr float kUnrPerRad = 32768.0f / kPi;

enum AimNode : uint8_t { NodeCover, NodeHead, NodeLShoulder, NodeRShoulder, NodeChest, NodeGroin, NodeLKnee, NodeRKnee };
constexpr AimNode kNodeOrder[] = {NodeChest, NodeHead, NodeGroin, NodeLShoulder, NodeRShoulder, NodeLKnee, NodeRKnee};

bool gArmed = false;
bool gToneOn = false;
bool gSaidNoTargets = false;
AActor* gTarget = nullptr;
int gTargetIndex = -1;
AimNode gNode = NodeChest;
int gHiddenTicks = 0;
int gSettledLogged = 0;
int gSearchCooldown = 0;  // ticks until the next search while nothing is locked
int gNodeBlockedTicks = 0;  // the current aim point has been blocked this many ticks in a row
constexpr int kNodeStickTicks = 6;  // ~0.1 s: then the next clear point is taken
constexpr int kSearchTicks = 30;
constexpr ULONGLONG kThreatCheckMs = 200;
ULONGLONG gNextThreatCheck = 0;

// In the Mako both mouse buttons fire (machine gun, cannon), so zoom cannot arm the lock: E (unbound
// while driving) toggles it, and leaving the vehicle turns it off. The game's own zoom is untouched.
std::atomic<bool> gVehicleAim{false};
bool gVehicleInCone = true; // the locked target was inside the Mako's turret cone last tick
int gOnTargetTicks = 0;

// The Mako's turret can turn onto `point` (its yaw/pitch cone): where the camera points is where the
// turret tries to aim, but outside the cone it stops at the edge and shots go wide.
bool InTurretCone(ABioVehicleBase* vehicle, const World::Vec& point)
{
    // After ASVehicle::VState: the SDK's compiled offset is 12 bytes early, read the game's.
    UBioVehicleBehaviorBase* behavior = FIELD_GET(vehicle, ABioVehicleBase, m_oBehavior);
    if (!behavior)
        return true;
    UBioVehicleBehaviorBase_execIsWorldLocationWithinTurretCone_Parms p{};
    p.nTurretIndex = 0;
    p.vLocation = World::ToF(point);
    if (!GameUI::Call(behavior,"Function SFXGame.BioVehicleBehaviorBase.IsWorldLocationWithinTurretCone", &p))
        return true;
    return p.ReturnValue != 0;
}

bool Zoomed(ABioPlayerController* pc)
{
    ABioPlayerController_execIsZoomed_Parms p{};
    return GameUI::Call(pc, "Function SFXGame.BioPlayerController.IsZoomed", &p) && p.ReturnValue;
}

// The game's own "is this a live enemy of ours" (BioBaseSquad.IsBioPawnHostile, what the squad AI
// targets with): alive, ticking, in a squad, not in stasis, combat-targetable, faction hostile.
bool Hostile(ABioBaseSquad* ours, ABioPawn* a)
{
    ABioBaseSquad_execIsBioPawnHostile_Parms p{};
    p.oTestActor = a;
    p.bRequiresTargetFlag = 1;
    if (!GameUI::Call(ours, "Function SFXGame.BioBaseSquad.IsBioPawnHostile", &p) || !p.ReturnValue)
        return false;

    // WAR20 and WAR40 assign the colonists to squad_Colonist* squads (including the
    // Threat variants). Creepers have separate squads even in the same encounter.
    auto* squad = a->m_oBehavior ? a->m_oBehavior->Squad : nullptr;
    constexpr char prefix[] = "squad_colonist";
    if (!squad || _strnicmp(squad->Tag.GetName(), prefix, sizeof(prefix) - 1) != 0)
        return true;

    ABioWorldInfo_execGetGlobalVariables_Parms globals{};
    if (!GameUI::Call(a->WorldInfo, "Function SFXGame.BioWorldInfo.GetGlobalVariables", &globals) ||
        !globals.ReturnValue)
        return true;
    auto plotSet = [&](int id) {
        UBioGlobalVariableTable_execGetBool_Parms flag{};
        flag.nIndex = id;
        return GameUI::Call(globals.ReturnValue, "Function SFXGame.BioGlobalVariableTable.GetBool", &flag) &&
               flag.ReturnValue;
    };
    // Save_Colonists in both encounter maps checks 7035 for Shepard's squad order.
    constexpr int spareColonists = 7035;
    constexpr int receivedGasGrenades = 3773;
    return !(plotSet(spareColonists) && plotSet(receivedGasGrenades));
}

bool NodeLocation(ABioPawn* pawn, AimNode node, World::Vec& out)
{
    ABioPawn_execGetAimNodeLocation_Parms p{};
    p.AimNode = node;
    if (!GameUI::Call(pawn, "Function SFXGame.BioPawn.GetAimNodeLocation", &p) || !p.ReturnValue)
        return false;
    out = World::ToVec(p.AimLocation);
    return true;
}

// How far Shepard's drawn weapon reaches (BioWeaponRanged.WeaponRanges, its max); kMaxRange when
// there is none.
float WeaponRange(ABioPawn* player)
{
    if (!player->Weapon || !player->Weapon->IsA(GAME_CLASS(ABioWeaponRanged)))
        return kMaxRange;
    ABioWeaponRanged_execWeaponRanges_Parms p{};
    if (!GameUI::Call(player->Weapon, "Function SFXGame.BioWeaponRanged.WeaponRanges", &p) || p.MaxRange <= 0)
        return kMaxRange;
    static float logged = -1;
    if (p.MaxRange != logged) {
        logged = p.MaxRange;
        LOG_DEBUG("Combat: weapon range min %.0f best %.0f max %.0f", p.MinRange, p.BestRange, p.MaxRange);
    }
    return p.MaxRange;
}

// Where Shepard's shots start (BioWeaponRanged fires from here along the camera's rotation).
bool ShotOrigin(ABioPawn* player, World::Vec& out)
{
    ABioPawn_execGetWeaponStartTraceLocation_Parms p{};
    p.CurrentWeapon = player->Weapon;
    if (!GameUI::Call(player, "Function SFXGame.BioPawn.GetWeaponStartTraceLocation", &p))
        return false;
    const FVector& v = p.ReturnValue;
    if (v.X == 0 && v.Y == 0 && v.Z == 0)
        return false;
    out = World::ToVec(v);
    return true;
}

// Where the Mako's shots start: its own native GetWeaponStartTraceLocation (BioVehicleWheeled). Weapon
// fire traces from here along the camera's rotation (Pawn.GetBaseAimRotation = the view); the cannon's
// shell then flies from the muzzle to whatever that trace hit (Weapon.ProjectileFire).
bool VehicleShotOrigin(ABioVehicleBase* vehicle, World::Vec& out)
{
    if (!vehicle->IsA(GAME_CLASS(ABioVehicleWheeled)))
        return false;
    ABioVehicleWheeled_execGetWeaponStartTraceLocation_Parms p{};
    p.CurrentWeapon = vehicle->Weapon;
    if (!GameUI::Call(vehicle, "Function SFXGame.BioVehicleWheeled.GetWeaponStartTraceLocation", &p))
        return false;
    const FVector& v = p.ReturnValue;
    if (v.X == 0 && v.Y == 0 && v.Z == 0)
        return false;
    out = World::ToVec(v);
    return true;
}

bool CameraView(ABioPlayerController* pc, World::Vec& loc, FRotator& rot)
{
    if (!pc->PlayerCamera)
        return false;
    const FTPOV& pov = pc->PlayerCamera->CameraCache.POV;
    loc = World::ToVec(pov.Location);
    rot = pov.Rotation;
    return true;
}

float Dist(const World::Vec& a, const World::Vec& b)
{
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return std::sqrt(x * x + y * y + z * z);
}

constexpr int kTraceFlagBullet = 1;  // Actor.TRACEFLAG_Bullet: collide as a bullet does

// The actor a trace hit counts as `target` when it is the target or something it carries.
bool IsTargetActor(AActor* hit, AActor* target)
{
    return hit && (hit == target || hit->Owner == target || hit->Base == target);
}

struct TraceResult {
    bool hit = false;
    AActor* actor = nullptr;
    float at = 0;  // distance from the start to the hit
};

// A bullet-style trace on `self` (Shepard, or the Mako): a trace never hits the actor it runs on.
TraceResult BulletTrace(AActor* self, const World::Vec& from, const World::Vec& to)
{
    TraceResult r;
    AActor_execTrace_Parms p{};
    p.TraceStart = World::ToF(from);
    p.TraceEnd = World::ToF(to);
    p.bTraceActors = 1;
    p.ExtraTraceFlags = kTraceFlagBullet;
    if (!GameUI::Call(self, "Function Engine.Actor.Trace", &p))
        return r;
    const FVector& n = p.HitNormal;
    if (n.X * n.X + n.Y * n.Y + n.Z * n.Z < 0.01f)
        return r;  // nothing hit
    r.hit = true;
    r.actor = p.ReturnValue;
    r.at = Dist(from, World::ToVec(p.HitLocation));
    return r;
}

// Nothing solid between the shot origin and `point` except `target` itself. Traced a little past
// the point: a point inside the target is reached through its own body.
bool ClearShot(AActor* self, const World::Vec& from, const World::Vec& point, AActor* target)
{
    World::Vec d{point.x - from.x, point.y - from.y, point.z - from.z};
    const float len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (len < 1)
        return true;
    const float k = (len + 50.0f) / len;
    const TraceResult t = BulletTrace(self, from, {from.x + d.x * k, from.y + d.y * k, from.z + d.z * k});
    if (!t.hit || IsTargetActor(t.actor, target) || t.at >= len - 10.0f)
        return true;
    static int logged = 0;
    if (logged < 30) {
        logged++;
        std::string by = t.actor ? t.actor->GetFullName(false) : "geometry";
        LOG_DEBUG("Combat: shot blocked at %.0f of %.0f by %s", t.at, len, by.c_str());
    }
    return false;
}

// Where a shot fired now would go: along the camera's rotation from the shot origin (spread aside).
enum class Ray { Target, Blocked, Past };
Ray AimRay(AActor* self, const World::Vec& from, const FRotator& rot, float pointDist, AActor* target, float range)
{
    const float yaw = rot.Yaw / kUnrPerRad, pitch = int16_t(rot.Pitch & 0xFFFF) / kUnrPerRad;
    const World::Vec f{std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
    const TraceResult t = BulletTrace(self, from, {from.x + f.x * range, from.y + f.y * range, from.z + f.z * range});
    if (t.hit && IsTargetActor(t.actor, target))
        return Ray::Target;
    if (t.hit && t.at < pointDist - 30.0f)
        return Ray::Blocked;
    return Ray::Past;
}

// Aim points of `pawn`, best first: the game's own target zones (the bones enemy AI aims at,
// BioActorBehavior.GetTargetZoneLocationN), then the aim nodes (chest, head, ...), then the
// collision cylinder. The geth drones have no aim nodes, and their cylinder centre is not on the
// drone: shots there flew past (2026-11-14).
constexpr uint8_t kZoneNode = 16;  // gNode for target zone i is kZoneNode + i (logging only)
int AimPoints(AActor* actor, AimNode* nodes, World::Vec* points, int cap)
{
    if (!actor->IsA(GAME_CLASS(ABioPawn))) {
        nodes[0] = NodeChest;
        points[0] = actor->CollisionComponent ? World::ToVec(actor->CollisionComponent->Bounds.Origin)
                                              : World::ToVec(actor->Location);
        return 1;
    }
    auto* pawn = static_cast<ABioPawn*>(actor);
    int n = 0;
    if (pawn->m_oBehavior) {
        for (int i = 0; i < 8 && n < cap; i++) {
            UBioActorBehavior_execGetTargetZoneLocationN_Parms p{};
            p.nIndex = i;
            if (!GameUI::Call(pawn->m_oBehavior, "Function SFXGame.BioActorBehavior.GetTargetZoneLocationN", &p) ||
                !p.ReturnValue)
                break;
            nodes[n] = AimNode(kZoneNode + i);
            points[n++] = World::ToVec(p.vLocation);
        }
    }
    for (AimNode an : kNodeOrder) {
        World::Vec p;
        if (n < cap && NodeLocation(pawn, an, p))
            nodes[n] = an, points[n++] = p;
    }
    if (n == 0) {
        const World::Vec c = World::ToVec(pawn->Location);
        const float h = pawn->CylinderComponent ? pawn->CylinderComponent->CollisionHeight : 40.0f;
        nodes[n] = NodeChest, points[n++] = c;
        nodes[n] = NodeHead, points[n++] = {c.x, c.y, c.z + h * 0.6f};
        nodes[n] = NodeGroin, points[n++] = {c.x, c.y, c.z - h * 0.5f};
    }
    return n;
}

// The first aim point of `pawn` the shot origin can reach; false (and the best point) when none.
bool PickNode(AActor* self, const World::Vec& from, AActor* pawn, AimNode& node, World::Vec& point)
{
    AimNode nodes[16];
    World::Vec points[16];
    const int n = AimPoints(pawn, nodes, points, 16);
    for (int i = 0; i < n; i++) {
        if (ClearShot(self, from, points[i], pawn)) {
            node = nodes[i];
            point = points[i];
            return true;
        }
    }
    node = nodes[0];
    point = points[0];
    return false;
}

// Something a sighted player could see and shoot: not hidden by the level, and solid to shots.
// Levels keep hidden, collisionless enemies around (an assault drone on Eden Prime, "hostile" but
// invisible: bullets passed through it and the scanner, which skips hidden actors, never listed it;
// 2026-11-14).
bool Shootable(AActor* a)
{
    return !a->bHidden && a->bCollideActors;
}

bool EligibleTarget(ABioBaseSquad* ours, AActor* actor)
{
    if (actor->IsA(GAME_CLASS(ABioPawn)))
        return Shootable(actor) && Hostile(ours, static_cast<ABioPawn*>(actor));
    return World::ActiveThorianNode(actor, World::ThorianNode(actor));
}

bool TargetValid(ABioBaseSquad* ours)
{
    return gTarget && World::HandleAlive(gTarget, gTargetIndex) && !gTarget->bDeleteMe && EligibleTarget(ours, gTarget);
}

// A clear shot at a hostile pawn takes precedence over shooting a mission object.
AActor* Acquire(ABioPlayerController* pc, AActor* self, ABioBaseSquad* ours, const World::Vec& cam,
                float range, bool clearPawnsOnly = false)
{
    std::vector<ULevelBase*> levels;
    World::CollectLevels(pc, levels);
    const World::Vec me = World::ToVec(self->Location);
    AActor* bestSeen = nullptr;
    AActor* bestHidden = nullptr;
    AActor* clearNode = nullptr; // only one neural node is active at a time
    float seenDist = range, hiddenDist = range;
    int candidates = 0;
    for (ULevelBase* level : levels) {
        for (int i = 0; i < level->Actors.Count; i++) {
            AActor* a = level->Actors.Data[i];
            if (!a || a == self || a->bDeleteMe)
                continue;
            const float d = Dist(me, World::ToVec(a->Location));
            if (d >= range || (bestSeen && d >= seenDist))
                continue;  // out of range, or cannot beat the nearest visible one
            const bool pawn = a->IsA(GAME_CLASS(ABioPawn));
            if (!pawn && (clearPawnsOnly || bestSeen))
                continue;
            if (!EligibleTarget(ours, a))
                continue;
            candidates++;
            AimNode node;
            World::Vec point;
            if (PickNode(self, cam, a, node, point)) {
                if (!pawn)
                    clearNode = a;
                else if (d < seenDist)
                    seenDist = d, bestSeen = a;
            } else if (!clearPawnsOnly && pawn && d < hiddenDist) {
                hiddenDist = d, bestHidden = a;
            }
        }
    }
    static int lastCandidates = -1;
    if (candidates != lastCandidates)
        LOG_DEBUG("Combat: %d hostile(s) in range", candidates);
    lastCandidates = candidates;
    if (bestSeen)
        return bestSeen;
    return clearNode ? clearNode : bestHidden;
}

void SetTone(bool on)
{
    if (on == gToneOn)
        return;
    gToneOn = on;
    Sfx::Loop(Sfx::Id::AimLock, on);
}

void Release()
{
    SetTone(false);
    gTarget = nullptr;
    gTargetIndex = -1;
    gArmed = false;
    gSaidNoTargets = false;
    gSearchCooldown = 0;
}

void Lock(AActor* pawn)
{
    gTarget = pawn;
    gTargetIndex = pawn->ObjectInternalInteger;
    gHiddenTicks = 0;
    gSettledLogged = 0;
    gNodeBlockedTicks = 0;
    gSearchCooldown = 0;  // when this one dies, the next is looked for at once
    static AActor* lastSpoken = nullptr;
    static ULONGLONG lastSpokenAt = 0;
    const std::string name = pawn->IsA(GAME_CLASS(ABioPawn))
                                 ? World::GameName(static_cast<ABioPawn*>(pawn)->m_oBehavior)
                                 : World::GameName(static_cast<ABioArtPlaceable*>(pawn)->m_oBehavior);
    const ULONGLONG now = GetTickCount64();
    gNextThreatCheck = now + kThreatCheckMs;
    if (pawn != lastSpoken || now - lastSpokenAt > 5000)  // re-aiming at the same enemy stays quiet
        Speech::Speak(name.empty() ? Vocab::TargetUnnamed : name, true);
    lastSpoken = pawn;
    lastSpokenAt = now;
    LOG_INFO("Combat: locked %s (%s) hidden=%d collide=%d block=%d projtarget=%d", pawn->GetFullName(false),
             name.c_str(), int(pawn->bHidden), int(pawn->bCollideActors), int(pawn->bBlockActors),
             int(pawn->bProjTarget));
}

int ToUnr(float radians)
{
    return int(std::lround(radians * kUnrPerRad)) & 0xFFFF;
}

// Signed angle between the camera's forward and the direction to `point`, in degrees.
float ErrorDegrees(const World::Vec& cam, const FRotator& rot, const World::Vec& point)
{
    const float yaw = rot.Yaw / kUnrPerRad, pitch = int16_t(rot.Pitch & 0xFFFF) / kUnrPerRad;
    const float fx = std::cos(pitch) * std::cos(yaw), fy = std::cos(pitch) * std::sin(yaw), fz = std::sin(pitch);
    World::Vec d{point.x - cam.x, point.y - cam.y, point.z - cam.z};
    const float len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (len < 1)
        return 0;
    const float c = std::clamp((fx * d.x + fy * d.y + fz * d.z) / len, -1.0f, 1.0f);
    return std::acos(c) * 180.0f / kPi;
}

void AimAt(ABioPlayerController* pc, const World::Vec& cam, const World::Vec& point)
{
    const float dx = point.x - cam.x, dy = point.y - cam.y, dz = point.z - cam.z;
    FRotator r = pc->Rotation;
    r.Yaw = ToUnr(std::atan2(dy, dx));
    r.Pitch = ToUnr(std::atan2(dz, std::sqrt(dx * dx + dy * dy)));
    r.Roll = 0;
    if (pc->PlayerCamera && pc->PlayerCamera->IsA(GAME_CLASS(ASFXPlayerCamera))) {
        ASFXPlayerCamera_execSetBaseRotation_Parms p{};
        p.NewRotation = r;
        GameUI::Call(pc->PlayerCamera, "Function SFXGame.SFXPlayerCamera.SetBaseRotation", &p);
    } else {
        AActor_execSetRotation_Parms p{};
        p.NewRotation = r;
        GameUI::Call(pc, "Function Engine.Actor.SetRotation", &p);
    }
}

// Weapon switch: the drawn weapon's name and type ("Avenger IV, Assault Rifle", as the inventory
// names them) вЂ” a sighted player sees which weapon is out at a glance. Holstering for a cutscene
// and drawing the same weapon again stays quiet; a new pawn (a level load) is learned silently.
ABioPawn* gWeaponPawn = nullptr;
UBioItemWeapon* gWeaponItem = nullptr;
std::string gWeaponCategory; // the last spoken line

std::string WeaponCategory(UBioItemWeapon* item)
{
    std::string name;
    UBioItem_execGenerateName_Parms n{};
    if (GameUI::Call(item, "Function SFXGame.BioItem.GenerateName", &n))
        name = GameUI::TakeFString(n.sName);
    std::string category;
    UBioItem_execComputeCategoryDisplayInfo_Parms p{};
    if (GameUI::Call(item, "Function SFXGame.BioItem.ComputeCategoryDisplayInfo", &p) && p.categoryNameRef)
        category = GameUI::StringRef(p.categoryNameRef);
    if (name.empty() || name == category)
        return category;
    return category.empty() ? name : name + ", " + category;
}

void WatchWeapon(ABioPawn* player)
{
    if (player != gWeaponPawn) {
        gWeaponPawn = player;
        gWeaponItem = nullptr;
        gWeaponCategory.clear();
    }
    if (!player || !player->Weapon || !player->Weapon->IsA(GAME_CLASS(ABioWeapon)))
        return; // holstered (or no pawn): keep what was drawn last
    UBioItemWeapon* item = static_cast<ABioWeapon*>(player->Weapon)->m_oItem;
    if (!item || item == gWeaponItem)
        return;
    const bool first = gWeaponItem == nullptr;
    gWeaponItem = item;
    std::string category = WeaponCategory(item);
    if (category.empty() || category == gWeaponCategory)
        return;
    gWeaponCategory = category;
    LOG_INFO("Combat: weapon %s%s", category.c_str(), first ? " (initial, silent)" : "");
    if (!first)
        Speech::Speak(category, true);
}

} // namespace

void Init()
{
    InputArbiter::RegisterClaim({'E', InputArbiter::ModNone,
                                 []() { return World::InVehicle() && World::PlayerHasControl(); },
                                 [](const InputArbiter::KeyEvent& e) {
                                     if (!e.down || e.repeat)
                                         return;
                                     if (!Settings::On(Settings::Id::AutoAim)) {
                                         Speech::Speak(Vocab::AutoAimDisabled, true);
                                         return;
                                     }
                                     const bool on = !gVehicleAim.load();
                                     gVehicleAim = on;
                                     LOG_INFO("Combat: vehicle auto-aim %s", on ? "on" : "off");
                                     Speech::Speak(on ? Vocab::AutoAimOn : Vocab::AutoAimOff, true);
                                 },
                                 "combat: Mako auto-aim toggle", false, ModKeys::Chord(ModKeys::Action::MakoAutoAim)});
}

// The Mako's magnification (Ctrl, SFXGameModeVehicle.ToggleVehicleAim cycles off, 1, 2): the screen
// shows it, so say each change. 0 = off; -1 = not in the Mako (entering says nothing).
void WatchVehicleZoom(ABioPlayerController* pc, ABioVehicleBase* vehicle)
{
    static int sLevel = -1;
    if (!pc || !vehicle) {
        sLevel = -1;
        return;
    }
    int level = 0;
    if (Zoomed(pc)) {
        level = 1;
        if (vehicle->Weapon && vehicle->Weapon->IsA(GAME_CLASS(ABioWeaponRanged)))
            level += static_cast<ABioWeaponRanged*>(vehicle->Weapon)->CurrentAimMode > 0 ? 1 : 0;
    }
    if (sLevel != -1 && level != sLevel)
        Speech::Speak(level ? Vocab::ZoomLevel(level) : std::string(Vocab::ZoomOff), true);
    sLevel = level;
}

void Tick()
{
    FlushHit();
    WatchWeapon(World::PlayerPawn());
    ABioPlayerController* pc = World::LivePC();
    ABioPawn* player = World::PlayerPawn();
    ABioVehicleBase* vehicle = World::PlayerVehicle();
    if (!vehicle)
        gVehicleAim = false;
    WatchVehicleZoom(pc, vehicle);
    // The game's aim state drops for a moment about every 1.5 s while right mouse stays held
    // (2026-11-13: the lock restarted on the same enemy each time). Zoom starts the lock; the held
    // button keeps it. Read from the window only while this process has the foreground.
    DWORD fgPid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &fgPid);
    const bool rmbHeld = fgPid == GetCurrentProcessId() && (GetAsyncKeyState(VK_RBUTTON) & 0x8000);
    // Leaving the Mako with its magnification on keeps the player zoomed on foot (UNC90
    // 2026-11-15: "Zoom 1", exit, then IsZoomed true for 14 minutes with nobody aiming): auto-aim
    // armed and said "No targets", and the reticle only took combat targets. After the exit
    // (however long the exit animation runs), a zoom still on is the Mako's: it
    // never arms the on-foot aim, and is dropped while the player is not holding right mouse. A
    // zoom the player starts on foot (it went off first) counts again.
    static bool sVehicleZoom = false;
    bool zoomed = pc && Zoomed(pc);
    if (vehicle) {
        sVehicleZoom = true;
    } else if (sVehicleZoom) {
        if (!zoomed) {
            sVehicleZoom = false;
        } else if (pc && player && !rmbHeld) {
            struct {
                ABioPlayerController_eventSetZoomed_Parms p;
                unsigned char locals[32];
            } z{};
            z.p.bZoomState = 0;
            GameUI::Call(pc, "Function SFXGame.BioPlayerController.SetZoomed", &z);
            static ULONGLONG sLoggedAt = 0;
            if (GetTickCount64() - sLoggedAt > 5000) {
                sLoggedAt = GetTickCount64();
                LOG_INFO("Combat: cleared the zoom left over from the Mako (%s)", Zoomed(pc) ? "still zoomed" : "ok");
            }
        }
        zoomed = false;
    }
    const bool armedNow = vehicle ? gVehicleAim.load() : player && (zoomed || (gArmed && rmbHeld));
    const bool aiming = Settings::On(Settings::Id::AutoAim) && pc && !pc->bCinematicMode && armedNow;
    if (!aiming) {
        if (gArmed) {
            LOG_DEBUG("Combat: released (%s)", !pc ? "no controller" : pc->bCinematicMode ? "cinematic" : "not aiming");
            Release();
        }
        return;
    }
    // Shepard's squad judges hostility, also from the driver's seat; `self` is what fires.
    ABioPawn* shepard = World::Shepard();
    AActor* self = vehicle ? static_cast<AActor*>(vehicle) : static_cast<AActor*>(player);
    const float range = vehicle ? kVehicleRange : WeaponRange(player);
    ABioBaseSquad* ours = shepard && shepard->m_oBehavior ? shepard->m_oBehavior->Squad : nullptr;
    World::Vec cam;
    FRotator rot;
    if (!ours || !CameraView(pc, cam, rot))
        return;
    if (!gArmed) {
        ABioWeaponRanged* w = player && player->Weapon && player->Weapon->IsA(GAME_CLASS(ABioWeaponRanged))
                                  ? static_cast<ABioWeaponRanged*>(player->Weapon) : nullptr;
        LOG_INFO("Combat: armed (vehicle %d, zoomed %d, rmb %d, weapon zoomed %d, controller %s)", vehicle != nullptr,
                 Zoomed(pc), rmbHeld, w ? static_cast<int>(w->bIsZoomed) : -1,
                 pc->Pawn ? pc->Pawn->Class->GetName() : "none");
    }
    gArmed = true;
    // Everything is measured from the shot's real origin (both fire along the camera's rotation from
    // there), not the camera: the Mako's chase camera sits low behind it and terrain right in front of
    // the lens made every enemy look hidden (2026-11-14: "shot blocked at 104 of 3799 by Terrain").
    World::Vec eye = cam;
    if (vehicle)
        VehicleShotOrigin(vehicle, eye);
    else
        ShotOrigin(player, eye);

    if (!TargetValid(ours)) {
        if (gTarget)
            LOG_INFO("Combat: target gone");
        gTarget = nullptr;
        SetTone(false);
        // Nothing locked: look again every ~0.5 s, not every frame.
        if (gSearchCooldown > 0) {
            gSearchCooldown--;
            return;
        }
        gSearchCooldown = kSearchTicks;
        if (AActor* next = Acquire(pc, self, ours, eye, range)) {
            Lock(next);
            gSaidNoTargets = false;
        } else {
            if (!gSaidNoTargets)
                Speech::Speak(Vocab::NoTargets, true);
            gSaidNoTargets = true;
            return;
        }
    } else if (!gTarget->IsA(GAME_CLASS(ABioPawn))) {
        const ULONGLONG now = GetTickCount64();
        if (now >= gNextThreatCheck) {
            gNextThreatCheck = now + kThreatCheckMs;
            if (AActor* threat = Acquire(pc, self, ours, eye, range, true))
                Lock(threat);
        }
    }

    // Stay on the current aim point while it is clear, and through a few blocked frames: each aim
    // move shifts the shot origin, and two points that each looked blocked from the other one flipped
    // the aim every frame and held the tone back (Mako, 2026-11-14).
    World::Vec point;
    bool clear = false, sticky = false;
    {
        AimNode nodes[16];
        World::Vec points[16];
        const int n = AimPoints(gTarget, nodes, points, 16);
        for (int i = 0; i < n; i++) {
            if (nodes[i] != gNode)
                continue;
            point = points[i];
            if (ClearShot(self, eye, point, gTarget)) {
                clear = true;
                gNodeBlockedTicks = 0;
            } else {
                sticky = ++gNodeBlockedTicks <= kNodeStickTicks;
            }
            break;
        }
    }
    if (!clear && !sticky) {
        clear = PickNode(self, eye, gTarget, gNode, point);
        gNodeBlockedTicks = 0;
    }
    if (!clear && ++gHiddenTicks > kLosGraceTicks) {
        // Hidden for a while: is another enemy in the open now? Keep this one if not.
        gHiddenTicks = 0;
        AActor* next = Acquire(pc, self, ours, eye, range);
        if (next && next != gTarget) {
            Lock(next);
            PickNode(self, eye, gTarget, gNode, point);
        }
    } else if (clear) {
        gHiddenTicks = 0;
    }

    AimAt(pc, eye, point);
    const float err = ErrorDegrees(eye, rot, point);
    // Fire now = a bullet along the current aim hits the target (a fixed angle let shots slip past a
    // small drone at range while the tone played). When the trace finds nothing it can tell (the
    // target has no bullet collision), how close the aim line passes decides.
    const float pointDist = Dist(eye, point);
    const Ray ray =
        (clear || sticky) && err < 90 ? AimRay(self, eye, rot, pointDist, gTarget, range + 500) : Ray::Blocked;
    bool onTarget;
    if (ray == Ray::Past && gTarget->IsA(GAME_CLASS(ABioPawn))) {
        auto* pawn = static_cast<ABioPawn*>(gTarget);
        const float radius = pawn->CylinderComponent ? pawn->CylinderComponent->CollisionRadius : 30.0f;
        const float miss = pointDist * std::sin(err * kPi / 180.0f);
        onTarget = miss <= std::max(kOnTargetMinMiss, radius * kOnTargetFrac);
    } else {
        onTarget = ray == Ray::Target;
    }
    static Ray lastRay = Ray::Blocked;
    static int rayLogs = 0;
    if (ray != lastRay && rayLogs < 200) {
        rayLogs++;
        LOG_DEBUG("Combat: aim ray %s (err %.2f deg, node %d)",
                  ray == Ray::Target ? "hits target" : ray == Ray::Blocked ? "blocked" : "passes target", err,
                  int(gNode));
    }
    lastRay = ray;
    bool inCone = true;
    if (vehicle) {
        // The turrets swing after the camera and stop at the edge of their cone: on target only once
        // the point is inside the cone and the aim has held for a moment.
        inCone = InTurretCone(vehicle, point);
        gVehicleInCone = inCone;
        onTarget = onTarget && inCone;
        gOnTargetTicks = onTarget ? gOnTargetTicks + 1 : 0;
        onTarget = gOnTargetTicks >= kVehicleSettleTicks;
    }
    // Diagnostics: does the camera actually come onto the target? (The player cannot see it.)
    static int aimLogTick = 0;
    if (++aimLogTick >= 120) {
        aimLogTick = 0;
        std::string mode = "?";
        if (pc->PlayerCamera && pc->PlayerCamera->IsA(GAME_CLASS(ASFXPlayerCamera))) {
            if (USFXCameraMode* m = static_cast<ASFXPlayerCamera*>(pc->PlayerCamera)->CurrentCameraMode)
                mode = m->Class->GetName();
        }
        LOG_DEBUG("Combat: aim error %.1f deg, %s, node %d, %.0f m, camera %s, shot origin %.0f from camera", err,
                  clear ? "clear" : "blocked", int(gNode), Dist(eye, point) / 100.0f, mode.c_str(), Dist(cam, eye));
        if (vehicle) {
            // The game's own Mako lock (BioPlayerController.GetAdjustedAimFor: with a current target in
            // the cone, shots go straight at its target zone). Who sets it is not known yet.
            UBioVehicleBehaviorBase* behavior = FIELD_GET(vehicle, ABioVehicleBase, m_oBehavior);
            AActor* gameTarget = behavior ? FIELD_GET(behavior, UBioActorBehavior, m_oCurrentTarget) : nullptr;
            const World::Vec vloc = World::ToVec(vehicle->Location);
            LOG_DEBUG("Combat: Mako origin %.0f from vehicle, %.0f above it; cone %d; game target %s%s",
                      Dist(vloc, eye), eye.z - vloc.z, int(inCone),
                      gameTarget ? gameTarget->GetFullName(false) : "none",
                      gameTarget == gTarget ? " (ours)" : "");
        }
    }
    if (onTarget && gSettledLogged++ == 0)
        LOG_DEBUG("Combat: on target (%.1f deg, node %d)", err, int(gNode));
    SetTone(onTarget);
}

} // namespace Combat

namespace World {

bool VehicleTarget(Vec& out, bool& inCone)
{
    if (!Combat::gVehicleAim.load() || !PlayerVehicle() || !Combat::gTarget ||
        !HandleAlive(Combat::gTarget, Combat::gTargetIndex) || Combat::gTarget->bDeleteMe)
        return false;
    out = ToVec(Combat::gTarget->Location);
    inCone = Combat::gVehicleInCone;
    return true;
}

float TurretYawHalfAngle()
{
    ABioVehicleBase* v = PlayerVehicle();
    UBioVehicleBehaviorBase* b = v ? FIELD_GET(v, ABioVehicleBase, m_oBehavior) : nullptr;
    if (!b)
        return 180.f;
    const TArray<FBioVehicleWeaponInfo>* info = FIELD_PTR(b, UBioVehicleBehaviorBase, m_aVehicleWeaponInfo);
    if (!info || info->Count <= 0 || !info->Data)
        return 180.f;
    return info->Data[0].fTurretYawHalfAngleInDeg;
}

} // namespace World
