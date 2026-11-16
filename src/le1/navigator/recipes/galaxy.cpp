// Galaxy map planet panel (GUI_SF_GalaxyMap, BioSFHandler_GalaxyMap with the movie's guiLevel =
// "planet") — docs/surfaces/galaxy-map.md. The map levels above it are not a graph screen: they
// are src/le1/galaxy/galaxy_map.cpp.
//
// The panel shows the planet's name (the title), its description, and on PC two buttons: the
// action (Land / Survey / Board, absent when the planet offers none) and Back. Both are pressed
// through the movie's own handlers (landOnPress / backOnPress): click sound, then the fscommand.

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "log.h"
#include "vocab.h"

#include <memory>
#include <string>

namespace Navigator {
namespace Recipes {
namespace {

constexpr const char* kGalaxyHandler = "BioSFHandler_GalaxyMap";
constexpr int kZoomOutStrRef = 136914; // the B button, "Zoom Out"

void* ProbePlanetPanel()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler(kGalaxyHandler);
    if (!info.panel || !info.focus || !info.visible)
        return nullptr;
    if (GameUI::FlashString(info.panel, "guiLevel") != "planet")
        return nullptr;
    // Ready once displayPlanetPanel has put the description in.
    if (GameUI::FlashString(info.panel, "planetPanelMC.textMC.textBox.descText.text").empty())
        return nullptr;
    return info.panel;
}

void AddButton(GraphBuilder& b, const std::string& key, const std::string& label, void* panel, const char* press,
               bool start)
{
    ControlId id = ControlId::Structural(key);
    NodeVtable vt;
    vt.Type = &ButtonType();
    vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
    vt.Announcements.back().Kind = AnnouncementKinds::Label;
    vt.OnActivate = [panel, press]() { GameUI::FlashInvoke(panel, press); };
    if (start)
        b.SetStart(id);
    b.AddItem(std::move(id), std::move(vt));
}

std::unique_ptr<GraphRender> BuildPlanetPanel()
{
    void* panel = gScreen;
    const std::string desc = FlashText(panel, "planetPanelMC.textMC.textBox.descText.text");

    GraphBuilder b(&gState.Expanded);
    AddParagraphs(b, "planet/desc/", "description", desc);

    b.BeginStop("buttons");
    // The action button exists while the movie keeps it (surveyButtonVisible: an A label is set).
    bool action = GameUI::FlashBool(panel, "surveyButtonVisible");
    std::string actionLabel = FlashText(panel, "planetPanelMC.surveyAnim.button.buttontext.text.text");
    // No start node: the screen lands on the first paragraph and reads in screen order.
    if (action && !actionLabel.empty())
        AddButton(b, "planet/action/" + actionLabel, actionLabel, panel, "landOnPress", false);
    std::string back = GameUI::StringRef(kZoomOutStrRef);
    AddButton(b, "planet/back", back.empty() ? Vocab::Back : back, panel, "backOnPress", false);

    static std::string sLogged;
    if (desc + actionLabel != sLogged) {
        sLogged = desc + actionLabel;
        LOG_INFO("PlanetPanel: \"%s\" action %d \"%s\"", FlashText(panel, "titleMC.titleText.text").c_str(), action,
                 actionLabel.c_str());
    }
    return b.Build();
}

// The planet's name, from the title the movie shows.
std::string PlanetPanelName()
{
    return FlashText(gScreen, "titleMC.titleText.text");
}

} // namespace

const Recipe kPlanetPanelRecipe{"planet panel", ProbePlanetPanel, BuildPlanetPanel, PlanetPanelName, nullptr,
                                /*readAll*/ true};

} // namespace Recipes
} // namespace Navigator
