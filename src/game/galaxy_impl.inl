// Galaxy map implementation — see galaxy.h. Included by plugin.cpp ONLY, after game_ui_impl.inl
// and world_impl.inl (it reuses their call helpers and the player controller).
//
// Native research: reference/research/galaxy-map-native.md. GAME THREAD ONLY.

#include "galaxy.h"

#include <cstdio>

namespace Galaxy {

namespace {

constexpr float kLevelSpan = 630.f; // objects sit at sphere + (X*630-315, Y*630-315) from the 2DA
constexpr int kUnknownStrRef = 137070;

UBioCameraBehaviorGalaxy* gCam = nullptr;
int gCamIndex = -1;
ULONGLONG gCamLookupAt = 0;

bool Alive(UObject* o, int index)
{
    TArray<UObject*>* objs = UObject::GObjObjects();
    return o && objs && index >= 0 && index < objs->Count && objs->Data[index] == o;
}

int IndexOf(UObject* o)
{
    TArray<UObject*>* objs = UObject::GObjObjects();
    if (!o || !objs)
        return -1;
    for (int i = objs->Count - 1; i >= 0; i--)
        if (objs->Data[i] == o)
            return i;
    return -1;
}

// The galaxy game mode's camera behaviour: through the player controller's game-mode manager,
// else (no live controller) the newest live instance in GObjects. Cached by GObjects slot.
UBioCameraBehaviorGalaxy* Camera()
{
    if (gCam && Alive(gCam, gCamIndex))
        return gCam;
    gCam = nullptr;
    ULONGLONG now = GetTickCount64();
    if (now - gCamLookupAt < 500)
        return nullptr;
    gCamLookupAt = now;
    UBioCameraBehaviorGalaxy* cam = nullptr;
    if (ABioPlayerController* pc = World::LivePC(); pc && pc->GameModeManager) {
        TArray<USFXGameModeBase*>& modes = pc->GameModeManager->GameModes;
        for (int i = 0; i < modes.Count; i++)
            if (modes.Data[i] && modes.Data[i]->IsA(USFXGameModeGalaxy::StaticClass()))
                cam = static_cast<USFXGameModeGalaxy*>(modes.Data[i])->GalaxyCam;
    }
    if (!cam) {
        TArray<UObject*>* objs = UObject::GObjObjects();
        for (int i = objs ? objs->Count - 1 : -1; i >= 0 && !cam; i--) {
            UObject* o = objs->Data[i];
            if (o && o->Class && o->IsA(UBioCameraBehaviorGalaxy::StaticClass()) &&
                strncmp(o->Name.GetName(), "Default__", 9) != 0)
                cam = static_cast<UBioCameraBehaviorGalaxy*>(o);
        }
    }
    if (cam) {
        gCam = cam;
        gCamIndex = IndexOf(cam);
        LOG_INFO("Galaxy: camera behaviour %s at %p", cam->GetName(), cam);
    }
    return gCam;
}

std::string Str(const FString& s)
{
    return (s.Data && s.Count > 1) ? GameUI::Narrow(s.Data, s.Count - 1) : std::string();
}

UBioSFHandler_GalaxyMap* Handler(void*& panel)
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler("BioSFHandler_GalaxyMap");
    panel = info.panel;
    return static_cast<UBioSFHandler_GalaxyMap*>(info.handler);
}

uint32_t ActorFlags(AActor* a)
{
    return *reinterpret_cast<uint32_t*>(reinterpret_cast<char*>(a) + 0x270);
}

bool Hidden(AActor* a) { return (ActorFlags(a) & 0x2) != 0; }
bool Unusable(AActor* a) { return (ActorFlags(a) & 0x41) != 0; } // native SetUsable flag pair

// A selectable object of this level: Tag = the level's selectable prefix + two digits.
bool IsLevelObject(AActor* a, const std::string& prefix)
{
    if (!a || prefix.empty())
        return false;
    const char* tag = a->Tag.GetName();
    size_t n = prefix.size();
    return tag && strlen(tag) == n + 2 && strncmp(tag, prefix.c_str(), n) == 0 && isdigit(static_cast<unsigned char>(tag[n])) &&
           isdigit(static_cast<unsigned char>(tag[n + 1]));
}

std::string NameOf(AActor* a)
{
    if (Hidden(a))
        return GameUI::StringRef(kUnknownStrRef);
    const char* n = a->Name.GetName();
    int id = n ? std::atoi(n) : 0;
    std::string s = id > 0 ? GameUI::StringRef(id) : std::string();
    return s.empty() ? std::string(n ? n : "") : s;
}

AActor* ScaleformObject(UBioCameraBehaviorGalaxy* cam, int i)
{
    return i < cam->m_pScaleformObjects.Count ? cam->m_pScaleformObjects.Data[i] : nullptr;
}

} // namespace

bool Read(State& out)
{
    out = State{};
    void* panel = nullptr;
    UBioSFHandler_GalaxyMap* h = Handler(panel);
    UBioCameraBehaviorGalaxy* cam = h ? Camera() : nullptr;
    if (!h || !cam)
        return false;
    out.open = true;
    out.panel = panel;
    out.level = cam->m_nCurrentState;
    out.zooming = cam->m_fZoomTime != 0.f;
    out.paused = cam->m_bPaused;
    out.waitingMsgBox = h->m_bWaitingForMsgBox;
    out.inPlanetPanel = h->m_bInPlanetPanel;
    out.hovered = cam->m_pSelectedObject;
    out.activeWorld = cam->m_nActiveWorld;
    out.highlightWorld = cam->m_nHighlightWorld;
    out.title = GameUI::FlashString(panel, "titleMC.titleText.text");
    return true;
}

std::vector<Object> Objects()
{
    std::vector<Object> list;
    void* panel = nullptr;
    UBioSFHandler_GalaxyMap* h = Handler(panel);
    UBioCameraBehaviorGalaxy* cam = h ? Camera() : nullptr;
    if (!cam || !cam->m_pCenterObject)
        return list;
    const std::string prefix = Str(cam->m_sSelectableObject);
    const FVector c = cam->m_pCenterObject->Location;

    // Markers the movie draws: [1] ship, [2] quest highlight, [3+] plot tags, each only while its
    // tag is visible.
    AActor* ship = ScaleformObject(cam, 1);
    AActor* highlight = ScaleformObject(cam, 2);
    const bool shipShown = ship && GameUI::FlashBool(panel, "LocationShip._visible");
    const bool highlightShown = highlight && GameUI::FlashBool(panel, "Highlight._visible");

    TArray<AActor*>& objs = cam->m_pDynamicObjects;
    for (int i = 0; i < objs.Count; i++) {
        AActor* a = objs.Data[i];
        if (!IsLevelObject(a, prefix) || (Hidden(a) && Unusable(a)))
            continue;
        Object o;
        o.actor = a;
        o.tag = a->Tag.GetName();
        o.undiscovered = Hidden(a);
        o.name = NameOf(a);
        o.x = (a->Location.X - c.X) / kLevelSpan + 0.5f;
        o.y = (a->Location.Y - c.Y) / kLevelSpan + 0.5f;
        o.ship = shipShown && a == ship;
        o.highlight = highlightShown && a == highlight;
        for (int t = 3; t < cam->m_pScaleformObjects.Count; t++) {
            if (ScaleformObject(cam, t) != a)
                continue;
            const std::string mc = "PlanetName" + std::to_string(t);
            if (!GameUI::FlashBool(panel, mc + "._visible"))
                continue;
            std::string text = GameUI::FlashString(panel, mc + ".PlanetTextSub.text");
            if (!text.empty() && text != o.name)
                o.plot += (o.plot.empty() ? "" : ", ") + text;
        }
        list.push_back(std::move(o));
    }
    return list;
}

bool MoveCrosshair(void* actor)
{
    UBioCameraBehaviorGalaxy* cam = Camera();
    if (!cam || !cam->m_pCrossHairObject || !actor)
        return false;
    AActor_execSetLocation_Parms p{};
    p.NewLocation = static_cast<AActor*>(actor)->Location;
    return GameUI::Call(cam->m_pCrossHairObject, "Function Engine.Actor.SetLocation", &p);
}

int RouteHops()
{
    UBioCameraBehaviorGalaxy* cam = Camera();
    if (!cam || cam->m_nCurrentState != GalaxyLevel)
        return 0;
    int n = 0;
    for (int i = 0; i < cam->m_pDynamicClusterPath.Count; i++)
        if (AActor* a = cam->m_pDynamicClusterPath.Data[i]; a && !Hidden(a))
            n++;
    return n;
}

void Click(void* panel)
{
    if (panel)
        GameUI::FlashInvoke(panel, "selectHighlightedGalaxy");
}

std::string Dump()
{
    State s;
    if (!Read(s))
        return "galaxy map not open\n";
    UBioCameraBehaviorGalaxy* cam = Camera();
    char buf[512];
    std::string out;
    snprintf(buf, sizeof buf,
             "level %d zooming %d (t=%.3f) paused %d msgbox %d planetPanel %d active %d highlight %d scanRange %d\n"
             "title \"%s\" selectable '%s' hovered %s\n",
             s.level, s.zooming, cam->m_fZoomTime, s.paused, s.waitingMsgBox, s.inPlanetPanel, s.activeWorld,
             s.highlightWorld, cam->m_nScanRange, s.title.c_str(), Str(cam->m_sSelectableObject).c_str(),
             s.hovered ? static_cast<AActor*>(s.hovered)->Tag.GetName() : "-");
    out += buf;
    auto loc = [&](const char* what, AActor* a) {
        if (!a)
            return;
        snprintf(buf, sizeof buf, "%s %s tag %s at %.1f %.1f %.1f\n", what, a->GetName(), a->Tag.GetName(), a->Location.X,
                 a->Location.Y, a->Location.Z);
        out += buf;
    };
    loc("center", cam->m_pCenterObject);
    loc("crosshair", cam->m_pCrossHairObject);
    loc("camera", cam->m_pCameraObject);
    for (int i = 0; i < cam->m_pScaleformObjects.Count; i++)
        if (AActor* a = cam->m_pScaleformObjects.Data[i]) {
            snprintf(buf, sizeof buf, "scaleform[%d] %s\n", i, a->Tag.GetName());
            out += buf;
        }
    for (const Object& o : Objects()) {
        AActor* a = static_cast<AActor*>(o.actor);
        snprintf(buf, sizeof buf, "%s \"%s\" xy %.3f %.3f (world %.1f %.1f %.1f)%s%s%s%s%s\n", o.tag.c_str(), o.name.c_str(),
                 o.x, o.y, a->Location.X, a->Location.Y, a->Location.Z, o.undiscovered ? " undiscovered" : "",
                 o.ship ? " ship" : "", o.highlight ? " highlight" : "", o.plot.empty() ? "" : " plot=",
                 o.plot.c_str());
        out += buf;
    }
    snprintf(buf, sizeof buf, "route hops %d (path actors %d)\n", RouteHops(), cam->m_pDynamicClusterPath.Count);
    out += buf;
    return out;
}

} // namespace Galaxy
