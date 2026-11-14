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
// Weapon spread (skill-based accuracy) still applies: the tone says the aim is right, not that
// every shot lands.
//
// Off with LE1Access.ini [Combat] AutoAim=0.

namespace {

constexpr float kMaxRange = 6000;         // 60 m
constexpr float kVehicleRange = 10000;    // 100 m from the Mako: armatures and turrets fire from afar
constexpr int kVehicleSettleTicks = 8;    // the turrets swing after the camera: on target this long first
constexpr float kOnTargetDegrees = 2.5f;  // crosshair this close to the aim point = on target
constexpr int kLosGraceTicks = 30;        // ~0.5 s hidden before the lock looks again
constexpr float kPi = 3.14159265358979f;
constexpr float kUnrPerRad = 32768.0f / kPi;

enum AimNode : uint8_t { NodeCover, NodeHead, NodeLShoulder, NodeRShoulder, NodeChest, NodeGroin, NodeLKnee, NodeRKnee };
constexpr AimNode kNodeOrder[] = {NodeChest, NodeHead, NodeGroin, NodeLShoulder, NodeRShoulder, NodeLKnee, NodeRKnee};

bool gArmed = false;
bool gToneOn = false;
bool gSaidNoTargets = false;
ABioPawn* gTarget = nullptr;
int gTargetIndex = -1;
AimNode gNode = NodeChest;
int gHiddenTicks = 0;
int gSettledLogged = 0;
int gSearchCooldown = 0;  // ticks until the next search while nothing is locked
constexpr int kSearchTicks = 30;

// In the Mako both mouse buttons fire (machine gun, cannon), so zoom cannot arm the lock: E (unbound
// while driving) toggles it, and leaving the vehicle turns it off. The game's own zoom is untouched.
std::atomic<bool> gVehicleAim{false};
int gOnTargetTicks = 0;

// The Mako's turret can turn onto `point` (its yaw/pitch cone): where the camera points is where the
// turret tries to aim, but outside the cone it stops at the edge and shots go wide.
bool InTurretCone(ABioVehicleBase* vehicle, const World::Vec& point)
{
    if (!vehicle->m_oBehavior)
        return true;
    UBioVehicleBehaviorBase_execIsWorldLocationWithinTurretCone_Parms p{};
    p.nTurretIndex = 0;
    p.vLocation = World::ToF(point);
    if (!GameUI::Call(vehicle->m_oBehavior, "Function SFXGame.BioVehicleBehaviorBase.IsWorldLocationWithinTurretCone", &p))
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
bool Hostile(ABioBaseSquad* ours, AActor* a)
{
    ABioBaseSquad_execIsBioPawnHostile_Parms p{};
    p.oTestActor = a;
    p.bRequiresTargetFlag = 1;
    return GameUI::Call(ours, "Function SFXGame.BioBaseSquad.IsBioPawnHostile", &p) && p.ReturnValue != 0;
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

// Nothing solid between the camera and `point` except `target` itself. Traced on `self` (Shepard,
// or the Mako): a trace never hits the actor it runs on.
bool ClearShot(AActor* self, const World::Vec& from, const World::Vec& point, AActor* target)
{
    World::Vec d{point.x - from.x, point.y - from.y, point.z - from.z};
    const float len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (len < 1)
        return true;
    const float stop = std::max(0.0f, len - 10.0f) / len;  // stop short: the point is inside the target
    AActor_execTrace_Parms p{};
    p.TraceStart = World::ToF(from);
    p.TraceEnd = World::ToF({from.x + d.x * stop, from.y + d.y * stop, from.z + d.z * stop});
    p.bTraceActors = 1;
    if (!GameUI::Call(self, "Function Engine.Actor.Trace", &p))
        return false;
    const FVector& n = p.HitNormal;
    if (n.X * n.X + n.Y * n.Y + n.Z * n.Z < 0.01f)
        return true;  // nothing hit
    if (p.ReturnValue == target)
        return true;
    static int logged = 0;
    if (logged < 30) {
        logged++;
        const float at = Dist(from, World::ToVec(p.HitLocation));
        std::string by = p.ReturnValue ? p.ReturnValue->GetFullName(false) : "geometry";
        LOG_DEBUG("Combat: shot blocked at %.0f of %.0f by %s", at, len, by.c_str());
    }
    return false;
}

// The first aim node of `pawn` the camera can see; false (and the chest) when none.
bool PickNode(AActor* self, const World::Vec& cam, ABioPawn* pawn, AimNode& node, World::Vec& point)
{
    // The pawn's aim nodes first (chest, head, ...). Many pawns have none (the geth drones on Eden
    // Prime return false for every node, 2026-11-13): then points on the collision cylinder, its
    // centre, upper body and lower body.
    struct Candidate {
        AimNode node;
        World::Vec at;
    };
    Candidate list[std::size(kNodeOrder) + 3];
    int n = 0;
    for (AimNode an : kNodeOrder) {
        World::Vec p;
        if (NodeLocation(pawn, an, p))
            list[n++] = {an, p};
    }
    if (n == 0) {
        const World::Vec c = World::ToVec(pawn->Location);
        const float h = pawn->CylinderComponent ? pawn->CylinderComponent->CollisionHeight : 40.0f;
        list[n++] = {NodeChest, c};
        list[n++] = {NodeHead, {c.x, c.y, c.z + h * 0.6f}};
        list[n++] = {NodeGroin, {c.x, c.y, c.z - h * 0.5f}};
    }
    for (int i = 0; i < n; i++) {
        if (ClearShot(self, cam, list[i].at, pawn)) {
            node = list[i].node;
            point = list[i].at;
            return true;
        }
    }
    node = list[0].node;
    point = list[0].at;
    return false;
}

bool TargetValid(ABioBaseSquad* ours)
{
    return gTarget && World::HandleAlive(gTarget, gTargetIndex) && !gTarget->bDeleteMe && Hostile(ours, gTarget);
}

// Nearest hostile within `range` of `self` (Shepard or the Mako); a visible one wins over any
// hidden one.
ABioPawn* Acquire(ABioPlayerController* pc, AActor* self, ABioBaseSquad* ours, const World::Vec& cam, float range)
{
    std::vector<ULevelBase*> levels;
    World::CollectLevels(pc, levels);
    const World::Vec me = World::ToVec(self->Location);
    ABioPawn* bestSeen = nullptr;
    ABioPawn* bestHidden = nullptr;
    float seenDist = range, hiddenDist = range;
    int candidates = 0;
    for (ULevelBase* level : levels) {
        for (int i = 0; i < level->Actors.Count; i++) {
            AActor* a = level->Actors.Data[i];
            if (!a || a == self || a->bDeleteMe || !a->IsA(GAME_CLASS(ABioPawn)))
                continue;
            const float d = Dist(me, World::ToVec(a->Location));
            if (d >= range || (bestSeen && d >= seenDist))
                continue;  // out of range, or cannot beat the nearest visible one
            if (!Hostile(ours, a))
                continue;
            candidates++;
            auto* pawn = static_cast<ABioPawn*>(a);
            AimNode node;
            World::Vec point;
            if (PickNode(self, cam, pawn, node, point)) {
                if (d < seenDist)
                    seenDist = d, bestSeen = pawn;
            } else if (d < hiddenDist) {
                hiddenDist = d, bestHidden = pawn;
            }
        }
    }
    static int lastCandidates = -1;
    if (candidates != lastCandidates)
        LOG_DEBUG("Combat: %d hostile(s) in range", candidates);
    lastCandidates = candidates;
    return bestSeen ? bestSeen : bestHidden;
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

void Lock(ABioPawn* pawn)
{
    gTarget = pawn;
    gTargetIndex = pawn->ObjectInternalInteger;
    gHiddenTicks = 0;
    gSettledLogged = 0;
    gSearchCooldown = 0;  // when this one dies, the next is looked for at once
    static ABioPawn* lastSpoken = nullptr;
    static ULONGLONG lastSpokenAt = 0;
    std::string name = World::GameName(pawn->m_oBehavior);
    const ULONGLONG now = GetTickCount64();
    if (pawn != lastSpoken || now - lastSpokenAt > 5000)  // re-aiming at the same enemy stays quiet
        Speech::Speak(name.empty() ? Vocab::TargetUnnamed : name, true);
    lastSpoken = pawn;
    lastSpokenAt = now;
    LOG_INFO("Combat: locked %s (%s)", pawn->GetName(), name.c_str());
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
// names them) — a sighted player sees which weapon is out at a glance. Holstering for a cutscene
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
                                 "combat: Mako auto-aim toggle"});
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
    const bool armedNow = vehicle ? gVehicleAim.load() : player && (Zoomed(pc) || (gArmed && rmbHeld));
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
    const float range = vehicle ? kVehicleRange : kMaxRange;
    ABioBaseSquad* ours = shepard && shepard->m_oBehavior ? shepard->m_oBehavior->Squad : nullptr;
    World::Vec cam;
    FRotator rot;
    if (!ours || !CameraView(pc, cam, rot))
        return;
    gArmed = true;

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
        if (ABioPawn* next = Acquire(pc, self, ours, cam, range)) {
            Lock(next);
            gSaidNoTargets = false;
        } else {
            if (!gSaidNoTargets)
                Speech::Speak(Vocab::NoTargets, true);
            gSaidNoTargets = true;
            return;
        }
    }

    World::Vec point;
    const bool clear = PickNode(self, cam, gTarget, gNode, point);
    if (!clear && ++gHiddenTicks > kLosGraceTicks) {
        // Hidden for a while: is another enemy in the open now? Keep this one if not.
        gHiddenTicks = 0;
        ABioPawn* next = Acquire(pc, self, ours, cam, range);
        if (next && next != gTarget) {
            Lock(next);
            PickNode(self, cam, gTarget, gNode, point);
        }
    } else if (clear) {
        gHiddenTicks = 0;
    }

    AimAt(pc, cam, point);
    const float err = ErrorDegrees(cam, rot, point);
    bool onTarget = clear && err <= kOnTargetDegrees;
    if (vehicle) {
        onTarget = onTarget && InTurretCone(vehicle, point);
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
        LOG_DEBUG("Combat: aim error %.1f deg, %s, node %d, %.0f m, camera %s", err, clear ? "clear" : "blocked",
                  int(gNode), Dist(cam, point) / 100.0f, mode.c_str());
    }
    if (onTarget && gSettledLogged++ == 0)
        LOG_DEBUG("Combat: on target (%.1f deg, node %d)", err, int(gNode));
    SetTone(onTarget);
}

} // namespace Combat
