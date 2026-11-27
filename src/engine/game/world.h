#pragma once

// The game world as the scanner and auto-walk see it, from outside the SDK.
//
// Implemented in world_impl.inl, which plugin.cpp includes after the SDK (the one-TU rule for the
// SDK headers). Everything here takes and returns opaque pointers and STL types.
//
// GAME THREAD ONLY. Actor handles are valid for the tick that produced them; revalidate with
// Locate() before using one on a later tick (it re-checks the actor is still in a live level).

#include <functional>
#include <string>
#include <vector>

namespace World {

struct Vec {
    float x = 0, y = 0, z = 0;
};

enum class Kind {
    Squad,       // a member of Shepard's squad
    Person,      // a living, non-hostile character
    Enemy,       // a living character hostile to the player
    Body,        // a dead character
    Door,        // BioDoor
    Container,   // a placeable that holds treasure (lockers, crates)
    Interactive, // any other placeable the game currently allows the player to use
    MapNote,     // a named area-map marker (BioMapNote)
    Vehicle,     // the Mako and other vehicles
    Obstacle,    // a placeable the game lets weapons destroy (cargo crates), not destroyed yet
};

struct Entity {
    void* actor = nullptr;
    int index = -1;     // GObjects slot: the handle's liveness check (Locate, FindRoute)
    Kind kind = Kind::Person;
    std::string name;   // the game's own display name (TLK resolved); may be empty
    std::string state;  // placeable FSM state name ("Locked", "Open", ...), empty if none
    std::string tip;    // placeables: the HUD line under the reticle when aimed at it ("Open", "To Presidium")
    bool usable = false; // a person the player can select (the use reticle): talks or acts when used
    std::string objective; // MapNote only: the active journal task this marker points to, else empty
    bool otherAreaMap = false; // navigation marker shown beyond the active area map
    bool transition = false; // authored area-map transition
    Vec pos;
};

// The Feros journal keeps pointing at the crane after it uncovers the passage.
inline constexpr int kFerosCraneName = 170562;
bool FerosPassage(Vec& position);

/// Player pawn location and the view yaw (controller rotation, Unreal units: 65536 = full turn).
/// False when there is no player pawn (menus, loading).
struct PlayerView {
    Vec pos;
    int yaw = 0;        // controller (view) yaw
    int cameraYaw = 0;  // the rendered camera's yaw: what "ahead" means; the move axes are relative to it
    void* pawn = nullptr;   // what the player controls: Shepard, or the vehicle
    bool vehicle = false;   // driving (the Mako): pos is the vehicle's
    // Driving only:
    int bodyYaw = 0;        // the hull's heading
    bool tilted = false;    // upside down, as the game judges it (SVehicle.bIsInverted)
    bool onGround = false;  // wheels on the ground
    int pitch = 0, roll = 0; // hull, degrees (for the log)
    float speed = 0;        // 2D, units per second
    float verticalSpeed = 0; // signed, units per second
    bool cameraSteering = false; // the "camera-relative" Mako steering option: input is turned by the view
    float throttleIn = 0, steeringIn = 0; // what the vehicle received last (Vehicle.Throttle/Steering)
    float forwardVel = 0;   // along the hull, units per second (negative backing up)
};
bool Player(PlayerView& out);

/// True when the player controls Shepard or the vehicle, outside cinematics.
bool PlayerHasControl();

/// The player is driving a vehicle (the Mako). Auto-walk cannot steer it.
bool InVehicle();

/// Walking along a waist-high wall snaps Shepard into cover, where the move axes slide along the
/// wall instead of leaving it. True when the player was in cover: then it leaves it the way the
/// game's own exit-cover action does (push off, leave), unless mid cover transition (try later),
/// and sets `away` to the wall's outward normal (2D, unit): the way out of it.
bool LeaveCoverIfIn(Vec& away);

/// What the selection reticle is on: the actor the use key acts on, its name, and the target tip
/// the HUD shows under it ("Open", "Talk", "Decryption: Skill Too Low"...), in the game's language.
/// `combat` = the reticle is a combat target lock, not a use selection.
struct Selection {
    void* actor = nullptr;
    std::string name;
    std::string tip;
    bool combat = false;
    bool inUseRange = false; // close enough that the use key acts on it
};
/// False when nothing is selected.
bool CurrentSelection(Selection& out);
/// Check the game's interaction range for a live actor returned by Locate this tick.
bool WithinUseRange(void* actor);

/// Every scannable actor in the visible levels (persistent + streamed-in and visible).
std::vector<Entity> Census();

/// Where every live, visible character other than the player stands within `radius` (2D, and a
/// floor's height) of `at`: background crowd included, which Census leaves out.
std::vector<Vec> PawnsNear(const Vec& at, float radius);

/// Re-read a previously listed actor's position. False when it is gone, hidden or deleted.
bool Locate(void* actor, int index, Vec& out);

/// Turn the view to this yaw at once: the camera and the controller together.
void SetViewYaw(int yaw);

/// The game's own eased camera turn toward a point (SFXPlayerCamera.RotateToFace).
bool FaceCamera(const Vec& point, float seconds);

/// One log line on the pawn's path-finding state (anchor, physics, search type, route cache).
std::string RouteDiagnostics();

// ---- path finding over the level's path-node network ----

/// A route from the player to `actor` (or to `point` when actor is null): the path-node
/// locations to pass, in order, ending with the goal itself. Returns false when no route exists;
/// `partial` is set when the engine only found a route that gets closer.
bool FindRoute(void* actor, int index, const Vec& point, std::vector<Vec>& out, bool& partial);

/// The engine's own straight-line reachability test from the player's pawn.
bool DirectlyReachable(void* actor, int index, const Vec& point);

// ---- raycasts (the walk planner's own map: LE1 levels have no navigation mesh) ----

struct TraceHit {
    bool blocked = false;
    bool soft = false;   // the first blocker moves out of the way: a door (auto-opens) or a character
    bool mover = false;  // the actor reported is a moving part (an elevator car, a door): floor that rides
    Vec loc;
    Vec normal;
    void* by = nullptr;  // the actor the trace reported (not always the blocker: merged geometry has none)
};

/// Diagnostics: the package (streaming level) an actor belongs to.
std::string ActorPackage(void* actor);
/// Diagnostics: an actor's object name and class ("BioDoor_3 (BioDoor)").
std::string ActorLabel(void* actor);

/// Sweep a box (half-size `extent`; all zero = a line) from start to end, ignoring the player's
/// pawn. `actors` = also hit non-geometry actors (characters, doors, placeables).
TraceHit Trace(const Vec& start, const Vec& end, const Vec& extent, bool actors);

/// Diagnostics: log the next n traces in full (raw return, location, normal).
void LogNextTraces(int n);

/// The player pawn's collision cylinder and walking limits. False without a pawn.
struct PawnShape {
    float radius = 34;
    float halfHeight = 90;
    float maxStep = 35;     // tallest ledge the pawn walks up
    float walkableZ = 0.7f; // steepest walkable floor, as the normal's Z
};
bool Shape(PawnShape& out);

// ---- level streaming (a place whose chunk is not visible has no collision: invisible to traces) ----

/// A BioTriggerStream volume: walking into it makes its chunks visible (and their floors solid).
struct StreamGate {
    void* actor = nullptr;
    int index = -1;
    // Its bounding box. From GatesToward / DetourGates: the box round the part of it where the game
    // would apply it (see GatesToward), which is where to stand.
    Vec centre;
    Vec extent;  // half size
    int priority = 0; // m_nPriorityLevel: of the volumes holding the player, the highest applies
    std::vector<std::string> shows;   // chunks its live state makes visible (lowercase)
    std::vector<std::string> missing; // ...of those, the ones streamed but not visible now
    std::string detail; // diagnostics: states, their chunks, which are visible
};

/// Every streaming volume in the world.
std::vector<StreamGate> StreamGates();

/// The volumes to walk into first when `p` is streamed out: those that stream in missing chunks and
/// span the heights of both `from` and `p`, least straight-line detour first (one the player stands
/// in before all). The nearest by straight line can sit behind a wall, so the walker tries them in
/// order. The game applies only one volume at a time (the one applied now while the player stays in
/// it, else the highest-priority one holding the player): each comes narrowed to a spot where it
/// would take over, and a volume with no such spot is left out. Volumes that show what the volume
/// at `p` shows come first; the rest (a step on the way: a hall that shows the corridor) follow.
/// Empty when `p` is not streamed out or no such volume exists.
std::vector<StreamGate> GatesToward(const Vec& from, const Vec& p);
/// For a target in view whose way there is not: volumes near the player (spanning its height, at
/// most `maxCost` of straight-line detour toward `p`) that stream in chunks hidden now. The ramp up
/// to a visible balcony can sit in such a chunk, without collision until it is shown.
std::vector<StreamGate> DetourGates(const Vec& from, const Vec& p, float maxCost);
/// The first of GatesToward. False when there is none.
bool GateToward(const Vec& from, const Vec& p, StreamGate& out);

/// Are all these chunks (StreamGate::missing) visible now? Cheap: reads only the streaming levels.
bool ChunksVisible(const std::vector<std::string>& chunks);

/// Diagnostics: the world's streaming levels, loaded / visible.
std::string StreamingLevelsText();

/// Is the point inside the gate's box (with `margin` slack)?
bool InGate(const StreamGate& g, const Vec& p, float margin = 0.f);
bool GateAppliesAt(const StreamGate& gate, const std::vector<StreamGate>& all, const Vec& from, const Vec& p);

// ---- deadly places (auto-drive keeps out of them) ----

/// A volume that kills or badly hurts whoever enters: lava, kill triggers, pain-causing volumes.
/// LE1 marks lava with Kismet touch volumes (Therum's "LavaTriggers", the vehicle kill triggers on
/// Feros and Ilos, end the game or deal hazard damage), so it is found from the level script.
struct Hazard {
    Vec centre;  // bounding box
    Vec extent;  // half size
    std::string why; // diagnostics: the sequence or volume class
    void* actor = nullptr;
    int index = -1;
    bool shaped = false; // a tall volume (a whole map's kill brush): its box says little, test the brush
};
std::vector<Hazard> Hazards();
/// Is p inside a shaped hazard's brush (Volume.EncompassesPoint)? False when the volume is gone.
bool InHazardShape(const Hazard& h, const Vec& p);

/// A gate a panel would open: the panel's "used" Kismet script sets the door to a state it is not in
/// (Therum's gatehouse gates, closed again after loading an earlier save). The drive planner sees
/// the closed gate as rock.
struct ClosedGate {
    void* doorActor = nullptr;
    bool opensDoor = false;
    Vec door, doorExtent; // the door's collision bounds (centre, half size)
    void* panel = nullptr;
    int panelIndex = -1;  // GObjects slot (Scanner::Select)
    Vec panelPos;
    std::string why;      // for the log
};
std::vector<ClosedGate> ClosedGates();

/// A door the game opens by itself as the player comes near (use case APL_USE_PROXIMITY*): the
/// Mako airlock at Noveria's Port Hanshan garage. The drive planner drives through it closed.
bool AutoDoor(void* actor);

// ---- elevators ----

/// An elevator, read from its Kismet prefab instance (the HUB elevator sequences link the car, the
/// exterior doors at both stops, the in-car panel and the trip labels). Two stops: [0] top/origin,
/// [1] bottom/destination.
struct Elevator {
    void* panel = nullptr; // the console in the car (using it starts the ride); may be null
    int panelIndex = -1;
    Vec panelPos;
    Vec stop[2];           // exterior door at each stop
    std::string label[2];  // what the panel says at each stop: where the trip from there goes
    std::string detail;    // diagnostics
};
std::vector<Elevator> Elevators();

/// The player is riding an elevator (the game's elevator mode: from the panel to the exit).
bool InElevator();

// ---- movement injection ----

/// What the player's keys put on the movement axes this frame (aBaseY forward, aStrafe right).
struct MoveAxes {
    float forward = 0;
    float strafe = 0;
    bool jets = false;  // in the Mako: hold the jump jets (as held Space does)
    bool boost = false; // in the Mako: hold the boosters (PC_VehicleBoost, LeftShift: bBoostersOn)
};

/// Called right before PlayerController.PlayerTick, which reads the movement axes. The hook gets
/// the real axes and may overwrite them (return true) to move the pawn exactly as held keys do.
using MoveHook = std::function<bool(const MoveAxes& real, MoveAxes& injected)>;
void SetMoveHook(MoveHook hook);

/// Called from the ProcessEvent hook BEFORE the original runs.
void ObserveEventPre(void* object, void* function);

/// Mako auto-aim's locked target (E on, a target held): where it is, and whether it sat inside the
/// turret's cone last tick (outside it the gun cannot come onto it). False when there is none.
bool VehicleTarget(Vec& out, bool& inCone);
/// The Mako's main turret: how far (degrees) either side of the hull's heading it can turn.
float TurretYawHalfAngle();
/// A Thresher Maw started an acid spit since the last call (BioToxicSpitScript.StartPhase).
bool TakeSpitWarning();

/// The crouch toggle (PC_Crouch) changed whether Shepard crouches since the last call; `crouched` = now.
bool TakeCrouchChange(bool& crouched);
/// The player used the game's action (PC_Action tap: use, enter the Mako...) since the last call.
/// Bound to whatever key the player chose: never watch a key for this.
bool TakeUseAction();
/// A Kismet code minigame's verdict on the last button press since the previous call: +1 right (the
/// panel flashes green), -1 wrong (red: the code starts over), 0 none. `step`: right presses in a
/// row so far (the mining laser lights one ring per right press).
int TakeMinigameFeedback(int& step);

/// Peak 15's Mira core repair (a Tower of Hanoi): four memory modules, 1 the smallest, on three
/// cores. Read from the level script's own variables. False when the puzzle's level is not loaded.
struct HanoiPuzzle {
    int held = 0;                // the module in transit, 0 none
    std::vector<int> cores[3];   // modules on each core, top first
};
bool MiraPuzzle(HanoiPuzzle& out);
/// The keyboard key the game binds to each Kismet minigame button ("MinigameButton n", the pad's
/// A B X Y = 0..3) in its minigame mode, as the engine names it ("Left"); empty when unbound.
std::vector<std::string> MinigameButtonKeys(int buttons);

/// Rift Station's cure mixing (Noveria, BIOA_ICE60_10_DSG Cure_Puzzle): four vials in turn; for
/// each a bar fills 0..100 and the vial's button must be pressed while the bar is between the two
/// markers. A wrong button, a press outside the markers or a full bar fails the cure. Read from the
/// level script's own variables. False when the puzzle's level is not loaded.
struct CurePuzzle {
    int state = 0;         // nPuzzleState: 0 not started ("Start mixing"), 1 mixing
    int vial = 1;          // nCompletionCount: the vial being mixed, 1..4
    int button = 0;        // nButtonColor: the vial's button, 1 X, 2 Y, 3 A (MinigameButton 2, 3, 0)
    int fill = 0;          // nBarFill, percent
    int low = 0, high = 0; // nLowRange / nHighRange: the markers, percent
};
bool RiftCurePuzzle(CurePuzzle& out);
/// Set the bars' fill speed to `percent` of the game's (the vials' delay per percent, written
/// absolutely from the script's vanilla values, so repeating it is harmless).
void TuneCurePuzzle(int percent);

} // namespace World
