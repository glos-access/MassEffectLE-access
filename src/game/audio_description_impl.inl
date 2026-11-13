// Audio description: starts a clip's narration (src/ad_player.h) at the engine moment the clip was
// cut at, and feeds it the scene's clock. Part of plugin.cpp's translation unit (needs the SDK).
//
// The clips and their cut points come from the capture tools (tools/export_opening.py,
// docs/cutscene-capture.md): starting at the same event makes the narration line up by
// construction. The game's own clock (WorldInfo.TimeSeconds) drives it, so a pause or a loading
// hitch holds the narration and a skip-free scene stays in sync.
//
// GAME THREAD ONLY.

#include "../ad_player.h"

namespace AudioDescription {

namespace {

struct Anchor {
    const char* clip;      // narration file, LE1Access/AD/<clip>.wav
    const char* function;  // event that starts the clip
    const char* actor;     // the event's object name
    const char* package;   // outermost package of that object (the streamed level)
};

// me1le_opening_normandy: cut at the intro-text card's camera (export_opening.py CUT_EVENT).
const Anchor kAnchors[] = {
    {"me1le_opening_normandy", "Function Engine.Actor.InterpolationStarted", "CameraActor_1", "BIOA_NOR10_13_LAY"},
};

struct Resolved {
    UFunction* function = nullptr;
};
Resolved gResolved[sizeof(kAnchors) / sizeof(kAnchors[0])];

// The playing clip's clock source, re-validated every tick through its GObjects slot (a level
// unload frees it).
AWorldInfo* gWorld = nullptr;
int gWorldIndex = -1;
float gStartTime = 0;

bool Alive(UObject* o, int index)
{
    TArray<UObject*>* objs = UObject::GObjObjects();
    return o && objs && index >= 0 && index < objs->Count && objs->Data[index] == o;
}

const char* Outermost(UObject* o)
{
    while (o->Outer)
        o = o->Outer;
    return o->Name.GetName();
}

bool Suppressed()
{
#ifdef LE1ACCESS_DEVSERVER
    return Recorder::Active();  // a capture must hold the game's sound only
#else
    return false;
#endif
}

} // namespace

void ObserveEvent(UObject* object, UFunction* function)
{
    if (!function || !object)
        return;
    for (size_t i = 0; i < sizeof(kAnchors) / sizeof(kAnchors[0]); i++) {
        if (!gResolved[i].function)
            gResolved[i].function = UObject::FindObject<UFunction>(const_cast<char*>(kAnchors[i].function));
        if (function != gResolved[i].function)
            continue;
        if (strcmp(object->Name.GetName(), kAnchors[i].actor) != 0 ||
            _stricmp(Outermost(object), kAnchors[i].package) != 0)
            continue;
        if (Suppressed() || !object->IsA(AActor::StaticClass()))
            return;
        AWorldInfo* world = static_cast<AActor*>(object)->WorldInfo;
        if (!world)
            return;
        LOG_INFO("AD: anchor %s for %s at %.2f", kAnchors[i].actor, kAnchors[i].clip, world->TimeSeconds);
        if (AdPlayer::Start(kAnchors[i].clip)) {
            gWorld = world;
            gWorldIndex = world->ObjectInternalInteger;
            gStartTime = world->TimeSeconds;
            AdPlayer::Sync(0);
        }
        return;
    }
}

void OnTick()
{
    if (!gWorld)
        return;
    if (!AdPlayer::Playing() || !Alive(gWorld, gWorldIndex) || Suppressed()) {
        AdPlayer::Stop();
        gWorld = nullptr;
        return;
    }
    // A paused game's clock does not move; the player holds on a clock that stops changing.
    AdPlayer::Sync(double(gWorld->TimeSeconds - gStartTime));
}

} // namespace AudioDescription
