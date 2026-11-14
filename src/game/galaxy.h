#pragma once

// The galaxy map (docs/surfaces/galaxy-map.md) from outside the SDK.
//
// The map is a 3D scene driven by BioCameraBehaviorGalaxy: a free crosshair actor, and every
// frame the first selectable object within range of it becomes the hovered one (vanilla hover
// sound, name tag, buttons). The mod moves the crosshair onto an object to hover it, exactly as
// the mouse would, and selects through the movie's own click handler.
//
// Implemented in galaxy_impl.inl, which plugin.cpp includes after the SDK. GAME THREAD ONLY;
// actor handles are valid for the tick that produced them (re-read Objects() each time).

#include <string>
#include <vector>

namespace Galaxy {

enum Level { None = 0, GalaxyLevel = 1, ClusterLevel = 2, SystemLevel = 3, PlanetPanel = 4 };

struct State {
    bool open = false;        // the galaxy map panel and its camera exist
    void* panel = nullptr;    // the BioSFPanel (GUI_SF_GalaxyMap)
    int level = None;         // m_nCurrentState
    bool zooming = false;     // a zoom animation is running (m_fZoomTime != 0)
    bool paused = false;      // Kismet pause or a message box: the map ignores input
    bool waitingMsgBox = false;
    bool inPlanetPanel = false;
    void* hovered = nullptr;  // m_pSelectedObject
    int activeWorld = 0;      // ship location, CCSSPP
    int highlightWorld = 0;   // quest highlight, CCSSPP (0 = none)
    std::string title;        // the level title the movie shows
};

bool Read(State& out);

/// One selectable object on the current level.
struct Object {
    void* actor = nullptr;
    std::string tag;           // ClusterNN / SystemNN / PlanetNN
    std::string name;          // TLK name, or "Unknown" (the game's own word) while undiscovered
    bool undiscovered = false; // hidden but usable: the game offers Scan
    float x = 0, y = 0;        // position on the level's plane, 0..1, x to the right, y downward on screen
    bool ship = false;         // the ship-location marker is on it
    bool highlight = false;    // the quest highlight marker is on it
    std::string plot;          // plot tag text drawn over it (e.g. "Feros"), empty if none
};

/// The selectable objects of the current level, in GObjects (spawn) order.
std::vector<Object> Objects();

/// Move the crosshair onto the object; the camera picks it on its next frame.
bool MoveCrosshair(void* actor);

/// Relay route lines drawn on screen right now (galaxy level, from the ship's cluster to the
/// hovered one): the number of relay jumps. 0 when none.
int RouteHops();

/// The movie's own click on the hovered object (Select, or Scan when undiscovered), with its click
/// sound. Map levels only (not the planet panel).
void Click(void* panel);

/// Diagnostics for the dev server: camera fields and every object.
std::string Dump();

} // namespace Galaxy
