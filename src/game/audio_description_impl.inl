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

UBioGlobalVariableTable* Plots(AWorldInfo* world)
{
    if (!world || !world->IsA(ABioWorldInfo::StaticClass()))
        return nullptr;
    ABioWorldInfo_execGetGlobalVariables_Parms p{};
    if (!GameUI::Call(world, "Function SFXGame.BioWorldInfo.GetGlobalVariables", &p))
        return nullptr;
    return p.ReturnValue;
}

int PlotInt(AWorldInfo* world, int index)
{
    UBioGlobalVariableTable* table = Plots(world);
    if (!table)
        return 0;
    UBioGlobalVariableTable_execGetInt_Parms g{};
    g.nIndex = index;
    GameUI::Call(table, "Function SFXGame.BioGlobalVariableTable.GetInt", &g);
    return g.ReturnValue;
}

bool PlotBool(AWorldInfo* world, int index)
{
    UBioGlobalVariableTable* table = Plots(world);
    if (!table)
        return false;
    UBioGlobalVariableTable_execGetBool_Parms g{};
    g.nIndex = index;
    GameUI::Call(table, "Function SFXGame.BioGlobalVariableTable.GetBool", &g);
    return g.ReturnValue != 0;
}

// nor10_backgrounds_dlg branches on origin (global int 1) x reputation (int 2) x gender (bool
// 4639): one clip per branch, named as tools/export_opening.py names them.
std::string OpeningBackground(AWorldInfo* world)
{
    static const char* kOrigins[] = {"", "spacer", "colonist", "earthborn"};
    static const char* kReputations[] = {"", "survivor", "warhero", "ruthless"};
    int origin = PlotInt(world, 1), reputation = PlotInt(world, 2);
    bool female = PlotBool(world, 4639);
    if (origin < 1 || origin > 3 || reputation < 1 || reputation > 3)
        return {};
    return std::string("me1le_opening_background_") + (female ? "f_" : "m_") + kOrigins[origin] + "_" +
           kReputations[reputation];
}

struct Anchor {
    const char* clip;      // narration file, LE1Access/AD/<clip>.wav (or nullptr: see variant)
    std::string (*variant)(AWorldInfo*);  // picks the clip from the game state
    const char* function;  // event that starts the clip
    const char* actor;     // the event's object name
    const char* package;   // outermost package of that object (the streamed level)
    double offset;         // the clip's first frame, in game seconds after the event
};

// The opening (BIOA_NOR10_13_LAY Main_Sequence): the Earth-card Matinee (camera CameraActor_0)
// carries the background dialogue; its clips start at the first shot after the loading screen,
// 0.67 s after that Matinee starts (all 9 captures). The intro-text card's Matinee (CameraActor_1)
// is the cut to the shared Normandy part (export_opening.py CUT_EVENT).
const Anchor kAnchors[] = {
    {nullptr, OpeningBackground, "Function Engine.Actor.InterpolationStarted", "CameraActor_0", "BIOA_NOR10_13_LAY", 0.67},
    {"me1le_opening_normandy", nullptr, "Function Engine.Actor.InterpolationStarted", "CameraActor_1", "BIOA_NOR10_13_LAY", 0.0},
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
bool gSkipSeen = false;  // the world's skip flag as last seen (it stays set until cinematic mode toggles)

bool SkipFlag(AWorldInfo* world)
{
    return world && world->IsA(ABioWorldInfo::StaticClass()) && static_cast<ABioWorldInfo*>(world)->m_bCinematicSkip;
}

// The player skipped the cinematic: the scene jumps ahead while the game clock does not, so the
// narration would run on over whatever comes next. It stops, as the cinematic did.
void OnSkipped(const char* how)
{
    LOG_INFO("AD: cinematic skipped (%s)", how);
    CinematicText::OnSkipped();
    if (gWorld) {
        AdPlayer::Stop();
        gWorld = nullptr;
    }
}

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
        std::string clip = kAnchors[i].clip ? kAnchors[i].clip : kAnchors[i].variant(world);
        LOG_INFO("AD: anchor %s at %.2f -> %s", kAnchors[i].actor, world->TimeSeconds, clip.c_str());
        if (!clip.empty() && AdPlayer::Start(clip)) {
            gWorld = world;
            gWorldIndex = world->ObjectInternalInteger;
            gStartTime = world->TimeSeconds + float(kAnchors[i].offset);
            gSkipSeen = SkipFlag(world);
            AdPlayer::Sync(0);
        }
        return;
    }
}

// SFXGameModeCinematic.SkipCinematic (the skip key's exec) sets BioWorldInfo.m_bCinematicSkip
// when a skip is allowed; checked after the call. Covers a flag already set by an earlier skip.
void AfterEvent(UObject* object, UFunction* function)
{
    static UFunction* sSkip = nullptr;
    if (!sSkip)
        sSkip = UObject::FindObject<UFunction>(const_cast<char*>("Function SFXGame.SFXGameModeCinematic.SkipCinematic"));
    if (!function || function != sSkip || !object || !object->Outer || !object->Outer->IsA(AActor::StaticClass()))
        return;
    if (SkipFlag(static_cast<AActor*>(object->Outer)->WorldInfo))
        OnSkipped("skip key");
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
    // The flag rising also catches a skip that did not come through the exec above.
    bool skip = SkipFlag(gWorld);
    if (skip && !gSkipSeen) {
        gSkipSeen = true;
        OnSkipped("flag");
        return;
    }
    gSkipSeen = skip;
    // A paused game's clock does not move; the player holds on a clock that stops changing.
    AdPlayer::Sync(double(gWorld->TimeSeconds - gStartTime));
}

} // namespace AudioDescription
