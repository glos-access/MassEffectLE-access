// Squad command mode ("Active Pose", GameMode_Command): Shift as a toggle, and the power target
// from the object scanner. Included by plugin.cpp ONLY, after combat_impl.inl (it reuses
// Combat's camera helpers). The menu itself is a navigator recipe
// (src/navigator/recipes/squad_command.cpp); docs/surfaces/squad-command.md has the map.
//
// Vanilla: Shift down = SFXGameModeDefault.EnterCommandMenu (pauses, the ActivateSquadCommand
// sound; out of combat it only draws the weapon), Shift UP = SFXGameModeCommand.ExitCommandMenu
// (unpauses and runs the queued orders, ApplyTacticalOrders). Holding a key while working a menu
// by keyboard is no way to play, so by default (LE1Access.ini [Combat] CommandToggle=1) the mod
// takes the left Shift: a TAP enters, the next tap leaves. A Shift used as a modifier (Shift+Tab)
// is no tap. The mode is entered and left through the same two exec functions, so every vanilla
// precondition, sound and the order application stay the game's. CommandToggle=0 leaves Shift
// to the game.
//
// The target: the game decides it when a power is QUEUED, not when the orders apply.
// BioPlayerController.SquadOrderUsePower (native; implementation 0x140c78290, read in the
// reflection-annotated Ghidra database, tools/ghidra/README.md) asks the GetPlayerViewPoint event
// for the view, traces along it to the power's range, and records an attack order on the actor it
// hits (or a location order on the spot). The player picks an enemy in the scanner (PageUp /
// PageDown, live in this mode); while the recipe queues a power, the mod answers that
// GetPlayerViewPoint with a rotation from the camera onto the enemy (WithScannerTarget). The real
// camera never moves, and the game's own trace and line-of-sight rules still decide.
//
// GAME THREAD ONLY (the claim's predicate reads an atomic the tick writes).

#include "command.h"
#include "input_arbiter.h"
#include "scanner/scanner.h"

namespace SquadCommand {

namespace {

constexpr uint8_t kModeCommand = 4;  // EGameModes.GameMode_Command

bool gToggle = true;
std::atomic<bool> gClaimShift{false};  // the claim's predicate (window procedure)
std::atomic<bool> gShiftDown{false};
std::atomic<bool> gChorded{false};     // another key went down while Shift was held
std::atomic<bool> gTapped{false};      // a Shift tap is waiting for the tick

void ReadSettings()
{
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&ReadSettings), &self);
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(self, path, MAX_PATH);
    std::wstring ini(path);
    ini = ini.substr(0, ini.find_last_of(L"\\/")) + L"\\LE1Access.ini";
    wchar_t probe[8] = {};
    if (!GetPrivateProfileStringW(L"Combat", L"CommandToggle", L"", probe, 8, ini.c_str()))
        WritePrivateProfileStringW(L"Combat", L"CommandToggle", L"1", ini.c_str());
    gToggle = GetPrivateProfileIntW(L"Combat", L"CommandToggle", 1, ini.c_str()) != 0;
    LOG_INFO("SquadCommand: Shift %s", gToggle ? "toggles the command mode" : "is the game's (hold)");
}

USFXGameModeManager* Manager(ABioPlayerController* pc)
{
    return pc ? pc->GameModeManager : nullptr;
}

template <class T>
T* FindMode(USFXGameModeManager* m)
{
    for (int i = 0; m && i < m->GameModes.Count; i++)
        if (USFXGameModeBase* g = m->GameModes.Data[i]; g && g->IsA(T::StaticClass()))
            return static_cast<T*>(g);
    return nullptr;
}

bool CommandActive(ABioPlayerController* pc)
{
    USFXGameModeManager* m = Manager(pc);
    if (!m)
        return false;
    USFXGameModeManager_execIsActive_Parms p{};
    p.Mode = kModeCommand;
    return GameUI::Call(m, "Function SFXGame.SFXGameModeManager.IsActive", &p) && p.ReturnValue;
}

// The recipe's pending target (set just before it runs the movie's activatePower), taken up by
// the HUD handler's SelectPower event (HandleEvent 3), whichever frame the movie's fscommand
// arrives on; gAimTarget is live only inside that HandleEvent.
AActor* gPendingTarget = nullptr;
ULONGLONG gPendingAt = 0;
AActor* gAimTarget = nullptr;
UObject* gAimHandler = nullptr;

struct NameRef {
    const char* path;
    FName name{};
    bool resolved = false;
    // Any override shares the name (BioPlayerController's GetPlayerViewPoint, PCHUD's HandleEvent).
    bool Is(UFunction* f)
    {
        if (!resolved) {
            if (UFunction* fn = UObject::FindObject<UFunction>(const_cast<char*>(path))) {
                name = fn->Name;
                resolved = true;
            }
        }
        return resolved && f->Name.Offset == name.Offset && f->Name.Number == name.Number;
    }
};
NameRef gViewPoint{"Function Engine.PlayerController.GetPlayerViewPoint"};
NameRef gHandleEvent{"Function SFXGame.BioSFHandler_HUD.HandleEvent"};
constexpr uint8_t kSelectPower = 3;  // UnrealMessages SelectPowerHUD

void OnShiftTap()
{
    ABioPlayerController* pc = World::LivePC();
    USFXGameModeManager* m = Manager(pc);
    if (!m)
        return;
    if (CommandActive(pc)) {
        if (auto* mode = FindMode<USFXGameModeCommand>(m)) {
            USFXGameModeCommand_execExitCommandMenu_Parms p{};
            GameUI::Call(mode, "Function SFXGame.SFXGameModeCommand.ExitCommandMenu", &p);
        }
    } else if (auto* mode = FindMode<USFXGameModeDefault>(m)) {
        USFXGameModeDefault_execEnterCommandMenu_Parms p{};
        GameUI::Call(mode, "Function SFXGame.SFXGameModeDefault.EnterCommandMenu", &p);
    }
}

} // namespace

std::string WithScannerTarget(const std::function<void()>& action)
{
    void* actor = nullptr;
    int index = -1;
    std::string label;
    bool enemy = false;
    gPendingTarget = nullptr;
    if (Scanner::Selected(actor, index, label, enemy) && enemy && World::HandleAlive(actor, index)) {
        gPendingTarget = static_cast<AActor*>(actor);
        gPendingAt = GetTickCount64();
    } else {
        label.clear();
    }
    action();
    return label;
}

// From the ProcessEvent hook, BEFORE the original: the HUD's SelectPower takes up the pending target.
void BeforeEvent(UObject* context, UFunction* function, void* parms)
{
    if (!gPendingTarget || !function || !parms || !gHandleEvent.Is(function))
        return;
    if (GetTickCount64() - gPendingAt > 1000) {
        gPendingTarget = nullptr;  // the movie never sent it (not activatable): drop it
        return;
    }
    if (!context || !context->IsA(UBioSFHandler_HUD::StaticClass()) ||
        static_cast<UBioSFHandler_HUD_execHandleEvent_Parms*>(parms)->nCommand != kSelectPower)
        return;
    gAimTarget = gPendingTarget;
    gAimHandler = context;
    gPendingTarget = nullptr;
}

// From the ProcessEvent hook, AFTER the original: bend the view the game just read onto the
// target, for the order being queued; close the bracket when SelectPower returns.
void AfterEvent(UObject* context, UFunction* function, void* parms)
{
    if (!gAimTarget || !function)
        return;
    if (context == gAimHandler && gHandleEvent.Is(function)) {
        gAimTarget = nullptr;
        gAimHandler = nullptr;
        return;
    }
    if (!parms || context != World::LivePC() || !gViewPoint.Is(function))
        return;
    auto* p = static_cast<APlayerController_eventGetPlayerViewPoint_Parms*>(parms);
    const World::Vec cam = World::ToVec(p->out_Location);
    World::Vec point = World::ToVec(gAimTarget->Location);
    if (gAimTarget->IsA(ABioPawn::StaticClass())) {
        Combat::AimNode node;
        if (ABioPawn* player = World::PlayerPawn())
            Combat::PickNode(player, cam, static_cast<ABioPawn*>(gAimTarget), node, point);
    }
    const float dx = point.x - cam.x, dy = point.y - cam.y, dz = point.z - cam.z;
    p->out_Rotation.Yaw = Combat::ToUnr(std::atan2(dy, dx));
    p->out_Rotation.Pitch = Combat::ToUnr(std::atan2(dz, std::sqrt(dx * dx + dy * dy)));
    p->out_Rotation.Roll = 0;
    LOG_INFO("SquadCommand: power aimed at %s", gAimTarget->GetName());
}

void Init()
{
    ReadSettings();
    using namespace InputArbiter;
    // The left Shift itself, press and release, so the game neither enters on the press nor
    // leaves on the release. A tap (no other key while it was down) toggles, from the tick.
    RegisterClaim({VK_LSHIFT, ModNone, []() { return gClaimShift.load(); },
                   [](const KeyEvent& e) {
                       if (e.repeat)
                           return;
                       // gChorded is cleared on the release, never on the press: the observer
                       // may already have marked a chord before this press reaches the tick.
                       if (e.down) {
                           gShiftDown = true;
                       } else {
                           if (gShiftDown && !gChorded)
                               gTapped = true;
                           gShiftDown = false;
                           gChorded = false;
                       }
                   },
                   "squad command: Shift toggles"});
    // Observers run in the window procedure, before the claim's handler reaches the tick: ask the
    // keyboard state, not gShiftDown.
    RegisterObserver({[](const KeyEvent&) {
                          if (GetKeyState(VK_LSHIFT) & 0x8000)
                              gChorded = true;
                      },
                      nullptr, "squad command: Shift used as a modifier"});
}

void Tick()
{
    ABioPlayerController* pc = World::LivePC();
    const bool world = pc && World::PlayerPawn() && !pc->bCinematicMode;
    gClaimShift = gToggle && world && (!Navigator::IsAttached() || Navigator::AttachedAllowsScanner());
    if (gTapped.exchange(false) && world)
        OnShiftTap();
}

} // namespace SquadCommand
