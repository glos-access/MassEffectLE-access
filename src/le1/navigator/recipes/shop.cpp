// Store (merchants): GUI_SF_Shop.PCShop, driven by BioSFHandler_Shop. docs/surfaces/store.md has
// the map.
//
// Layout: stop 1 = the item list of the current trade tab (Buy / Sell / Buyback): name, type,
// price ("Cost N" / "Sell Value N"), "Insufficient Credits" where the movie paints the price red,
// rarity (buy tab), manufacturer, the three stats, the junk mark (sell tab). Up/Down are replayed
// to the movie (GameList), Left/Right go to the movie too and switch the tab exactly as vanilla
// (ClickBuy/Sell/BuybackButton: sound, new list). Enter = the movie's accept (pressAccept: the
// buy / sell sound, the "Insufficient Credits" or "sell with upgrades?" box), run once the game's
// cursor is on the row that was spoken. Shift+Enter = mark / unmark junk (sell tab). Space = the
// special-properties pane (or a unique item's description). Stop 2 = the compare panel while it
// is open (the selected item, then each squad member's equipped one). Stop 3 = the trade tabs.
// Stop 4 = the buttons (Buy / Sell, Compare / Details, Sort, Sell all Junk, Back) and credits.
// Esc is the game's own (CloseShopGui).

#include "navigator/recipes.h"
#include "navigator/recipes/flash_util.h"

#include "game/game_ui.h"
#include "log.h"
#include "speech.h"
#include "vocab.h"

#include <memory>
#include <string>
#include <utility>

namespace Navigator {
namespace Recipes {
namespace {

constexpr const char* kHandler = "BioSFHandler_Shop";
constexpr int kStateBuy = 0, kStateSell = 1, kStateBuyback = 2; // g_currentStoreState
constexpr int kDisabledFrame = 31;

constexpr int kSrCost = 168089, kSrSellValue = 168090;
constexpr int kSrBuy = 168091, kSrSell = 168092, kSrBuyback = 168099;
constexpr int kSrInsufficientCredits = 168093;
constexpr int kSrCategory[] = {168094, 168095, 168096}; // Common, Limited, Rare
constexpr int kSrStore = 169885;
constexpr int kSrCompare = 174895;
constexpr int kSrSort = 184385;
constexpr int kSrSellAllJunk = 184384;
constexpr int kSrBack = 103236;

constexpr const char* kCompare = "storeMC.teamMC.subTeamMC.compareItemMC"; // + 1..4

// An accept or junk toggle waiting for the game's list cursor to reach the row it was asked on
// (the movie and the handler act on THEIR current row).
struct PendingPress {
    enum Kind { kNone, kAccept, kJunk } kind = kNone;
    int index = -1;
    bool junk = false;
    uint64_t until = 0;
};
PendingPress gPending;

// The line spoken after a junk toggle (NodeVtable::StateText), set by the action itself.
std::string gResult;

NodeVtable Button(const std::string& label)
{
    NodeVtable vt;
    vt.Type = &ButtonType();
    vt.Announcements.emplace_back(NodeAnnouncement::Static(label));
    vt.Announcements.back().Kind = AnnouncementKinds::Label;
    return vt;
}

void AddState(NodeVtable& vt, const std::string& text)
{
    if (!text.empty())
        vt.Announcements.emplace_back(NodeAnnouncement::Static(text));
}

// The current trade tab: the Selected part makes Tab land on it (the navigator never speaks that
// kind), the Value part says it.
void MarkSelected(NodeVtable& vt)
{
    vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Selected));
    vt.Announcements.back().Kind = AnnouncementKinds::Selected;
    vt.Announcements.emplace_back(NodeAnnouncement::Static(Vocab::Selected));
    vt.Announcements.back().Kind = AnnouncementKinds::Value;
}

std::function<void()> Speak(std::string text)
{
    return [text = std::move(text)]() {
        if (!text.empty())
            Speech::Speak(text, /*interrupt*/ true);
    };
}

std::string Join(const std::string& a, const std::string& b, const char* sep = ". ")
{
    if (a.empty())
        return b;
    if (b.empty())
        return a;
    return a + sep + b;
}

std::string TextOr(const std::string& text, int stringRef)
{
    return text.empty() ? GameUI::StringRef(stringRef) : text;
}

bool Enabled(void* panel, const std::string& clip)
{
    return GameUI::FlashInt(panel, clip + "._currentframe") != kDisabledFrame;
}

int StoreState(void* panel)
{
    const int state = GameUI::FlashInt(panel, "g_currentStoreState");
    return state >= kStateBuy && state <= kStateBuyback ? state : kStateBuy;
}

std::string StateName(void* panel, int state)
{
    static const char* const kClips[] = {"storeMC.buy", "storeMC.sell", "storeMC.buyback"};
    static const int kRefs[] = {kSrBuy, kSrSell, kSrBuyback};
    return TextOr(FlashText(panel, std::string(kClips[state]) + ".textMC.textBox.text"), kRefs[state]);
}

std::string Credits(void* panel)
{
    return GameUI::CreditsLabel() + " " + std::to_string(GameUI::FlashInt(panel, "g_currentPlayerCredits"));
}

// The three stat lines of a row or compare entry: "<label> <value>" as the movie prints them.
std::string Stats(void* panel, const std::string& prefix)
{
    std::string out;
    for (int k = 1; k <= 3; k++) {
        const std::string n = "0" + std::to_string(k);
        const std::string label = FlashText(panel, prefix + "statName" + n + ".text");
        if (label.empty())
            continue;
        out = Join(out, label + " " + FlashText(panel, prefix + "statValue" + n + ".text"), ", ");
    }
    return out;
}

// "Sort: Level ▼" — the arrows are the sort direction (SetupSortTextfield).
std::string SortLabel(void* panel)
{
    std::string text = FlashText(panel, "storeMC.btnFilter.filtertxt.text.text");
    if (!text.empty() && text[0] == '$') { // constSortString concatenated untranslated
        size_t n = 1;
        while (n < text.size() && text[n] >= '0' && text[n] <= '9')
            n++;
        text = GameUI::StringRef(kSrSort) + text.substr(n);
    }
    auto replace = [&text](const char* glyph, const char* word) {
        const size_t at = text.find(glyph);
        if (at != std::string::npos)
            text = text.substr(0, at) + ", " + word;
    };
    replace(" \xE2\x96\xBC", Vocab::SortDescending); // ▼
    replace(" \xE2\x96\xB2", Vocab::SortAscending);  // ▲
    return text.empty() ? GameUI::StringRef(kSrSort) : text;
}

// ---- stops ----

void AddList(GraphBuilder& b, void* panel, int state, const std::string& prefix)
{
    const int total = GameUI::FlashInt(panel, "itemSlider.totalBlocks");
    const int active = GameUI::FlashInt(panel, "itemSlider.activeIndex");
    const int credits = GameUI::FlashInt(panel, "g_currentPlayerCredits");

    b.PushContext(StateName(panel, state));
    b.BeginStop("list");
    for (int i = 0; i < total && i < 1000; i++) {
        const std::string block = FlashElement(panel, "itemSlider.blocks", i);
        const std::string key = prefix + "i" + std::to_string(i);
        std::string label = FlashText(panel, block + ".ItemName.ItemText.text");
        if (label.empty())
            label = Vocab::UnnamedItem(i);
        NodeVtable vt = Button(label);
        AddState(vt, FlashText(panel, block + ".ItemType.TypeText.text"));

        // selectItem: "Cost N" / "Sell Value N", red when the party can't pay it.
        const int price = GameUI::FlashInt(panel, block + ".price");
        AddState(vt, GameUI::StringRef(state == kStateSell ? kSrSellValue : kSrCost) + " " + std::to_string(price));
        if (state != kStateSell && price > credits)
            AddState(vt, GameUI::StringRef(kSrInsufficientCredits));

        std::string details;
        if (GameUI::FlashBool(panel, block + ".extraValuesSet")) {
            // The category (Common / Limited / Rare) means something only for the store's own stock.
            const int category = GameUI::FlashInt(panel, block + ".premiumCategory");
            if (state == kStateBuy && category >= 0 && category < 3)
                AddState(vt, GameUI::StringRef(kSrCategory[category]));
            const std::string maker = FlashText(panel, block + ".manufacturerName");
            if (maker != label)
                AddState(vt, maker);
            const std::string special = FlashText(panel, block + ".specialPropertyName");
            details = Join(special == label ? std::string() : special, FlashText(panel, block + ".specialPropertyDesc"));
        } else if (GameUI::FlashBool(panel, block + ".plotDescSet")) {
            details = FlashText(panel, block + ".plotDesc");
        }
        if (FlashVisible(panel, block + ".statText"))
            AddState(vt, Stats(panel, block + ".statText."));
        if (!details.empty())
            vt.OnTooltip = Speak(details);

        vt.OnActivate = [i]() {
            gResult.clear();
            gPending = {PendingPress::kAccept, i, false, GetTickCount64() + 2000};
        };
        // JunkIcon: frame 1 = marked (itemSetBasicValues); shown on the sell tab only.
        if (state == kStateSell && FlashVisible(panel, block + ".JunkIcon")) {
            const bool junk = GameUI::FlashInt(panel, block + ".JunkIcon._currentframe") == 1;
            if (junk)
                AddState(vt, Vocab::Junk);
            vt.OnActivateShift = [i, junk]() { gPending = {PendingPress::kJunk, i, !junk, GetTickCount64() + 2000}; };
            vt.StateText = []() { return gResult; };
        }
        GameList::AddRow(b, key, std::move(vt), i == active, 0);
    }
    if (total <= 0) {
        // Nothing to list: a row to stand on, so Left/Right still reach the other tabs.
        b.AddItem(ControlId::Structural(prefix + "empty"), Button(Vocab::NoItems));
    }
    b.PopContext();
}

// The compare panel (Compare / Details): the selected item, then each squad member's equipped
// item of the same kind, or the movie's warning ("No comparable item equipped").
void AddCompare(GraphBuilder& b, void* panel)
{
    if (!GameUI::FlashBool(panel, "g_isComparePanelOpen"))
        return;
    b.BeginStop("compare");
    for (int n = 1; n <= 4; n++) {
        const std::string clip = kCompare + std::to_string(n);
        if (!FlashVisible(panel, clip))
            continue;
        const std::string who = FlashText(panel, clip + ".SquadMemberName.text");
        const std::string item = FlashText(panel, clip + ".ItemName.text");
        if (who.empty() && item.empty())
            continue;
        NodeVtable vt = Button(Join(who, item, ": "));
        AddState(vt, FlashText(panel, clip + ".warning.text"));
        AddState(vt, Stats(panel, clip + "."));
        b.AddItem(ControlId::Structural("shop/compare/" + std::to_string(n)), std::move(vt));
    }
}

void AddTabs(GraphBuilder& b, void* panel, int state)
{
    static const char* const kClick[] = {"ClickBuyButton", "ClickSellButton", "ClickBuybackButton"};
    b.BeginStop("tabs");
    b.StartRow();
    for (int s = kStateBuy; s <= kStateBuyback; s++) {
        NodeVtable vt = Button(StateName(panel, s));
        if (s == state)
            MarkSelected(vt);
        const char* fn = kClick[s];
        vt.OnActivate = [panel, fn]() { GameUI::FlashInvoke(panel, fn); };
        b.AddItem(ControlId::Structural("shop/tab/" + std::to_string(s)), std::move(vt));
    }
    b.EndRow();
}

void AddButtons(GraphBuilder& b, void* panel, int state)
{
    b.BeginStop("buttons");
    auto action = [&](const char* key, const std::string& clip, const std::string& label, const char* fn) {
        NodeVtable vt = Button(label);
        if (Enabled(panel, clip))
            vt.OnActivate = [panel, fn]() { GameUI::FlashInvoke(panel, fn); };
        else
            AddState(vt, Vocab::Unavailable);
        b.AddItem(ControlId::Structural(std::string("shop/btn/") + key), std::move(vt));
    };
    action("accept", "storeMC.storeAccept", GameUI::StringRef(state == kStateSell ? kSrSell : kSrBuy), "pressAccept");
    action("details", "storeMC.details", TextOr(FlashText(panel, "storeMC.details.detailstxt.text.text"), kSrCompare),
        "pressDetails");
    {
        NodeVtable vt = Button(SortLabel(panel));
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "sortOnPress"); };
        b.AddItem(ControlId::Structural("shop/btn/sort"), std::move(vt));
    }
    action("junk", "storeMC.storeAcceptJunk", GameUI::StringRef(kSrSellAllJunk), "sellAllJunk");
    {
        NodeVtable vt = Button(GameUI::StringRef(kSrBack));
        vt.OnActivate = [panel]() { GameUI::FlashInvoke(panel, "exitBtn.onPress"); };
        b.AddItem(ControlId::Structural("shop/btn/back"), std::move(vt));
    }
    const std::string credits = Credits(panel);
    b.AddLabel(ControlId::Structural("shop/credits"), [credits]() { return credits; });
}

// ---- build ----

std::unique_ptr<GraphRender> BuildShop()
{
    void* panel = gScreen;
    const int state = StoreState(panel);
    const std::string prefix = "shop/list/" + std::to_string(state) + "/";
    const int total = GameUI::FlashInt(panel, "itemSlider.totalBlocks");
    const int active = GameUI::FlashInt(panel, "itemSlider.activeIndex");
    const int credits = GameUI::FlashInt(panel, "g_currentPlayerCredits");

    // A new tab: forget a pending press; an empty list has no game cursor to follow, so land on
    // its placeholder. Credits changing within a tab = a purchase or sale went through.
    static std::string sView;
    static int sCredits = -1;
    if (prefix != sView) {
        sView = prefix;
        sCredits = credits;
        gPending = {};
        LOG_INFO("Shop: state %d, %d items, active %d, credits %d", state, total, active, credits);
        if (total <= 0)
            gState.NextSuggestedMove = ControlId::Structural(prefix + "empty");
    } else if (credits != sCredits) {
        sCredits = credits;
        Speech::Speak(Credits(panel), /*interrupt*/ true);
    }

    // A deferred accept / junk toggle: run it once the game's cursor is on the row that was spoken.
    if (gPending.kind != PendingPress::kNone) {
        if (GetTickCount64() > gPending.until) {
            LOG_WARN("Shop: cursor never reached item %d (at %d) - press dropped", gPending.index, active);
            gPending = {};
        } else if (active == gPending.index && GameList::St().expectKey.empty()) {
            const PendingPress press = gPending;
            gPending = {};
            if (press.kind == PendingPress::kAccept) {
                GameUI::FlashInvoke(panel, "pressAccept");
            } else if (GameUI::ShopMarkJunk(press.index, press.junk)) {
                gResult = press.junk ? Vocab::Junk : Vocab::NotJunk;
            } else {
                LOG_WARN("Shop: junk mark failed (index %d)", press.index);
            }
        }
    }

    GraphBuilder b(&gState.Expanded);
    GameList::Begin();
    AddList(b, panel, state, prefix);
    AddCompare(b, panel);
    AddTabs(b, panel, state);
    AddButtons(b, panel, state);
    return b.Build();
}

void* ProbeShop()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler(kHandler);
    if (!info.panel || !info.focus || !info.visible || info.inputDisabled)
        return nullptr;
    return info.panel;
}

// "Store, Buy" — the title and the trade tab.
std::string ShopName()
{
    return Join(TextOr(FlashText(gScreen, "guiTitleText.text"), kSrStore), StateName(gScreen, StoreState(gScreen)), ", ");
}

// Up/Down past the list's ends go to the movie (as vanilla); Left/Right on the list are the
// movie's tab switch (its key listener: ClickBuy/Sell/BuybackButton, wrapping round).
void ShopEdge(GraphDir dir)
{
    const std::string& key = gState.CurKey.StructuralKey;
    if (key.rfind("shop/list/", 0) != 0)
        return;
    if (dir == GraphDir::Left || dir == GraphDir::Right)
        InputArbiter::InjectKey(dir == GraphDir::Left ? VK_LEFT : VK_RIGHT);
    else if (key.size() < 5 || key.compare(key.size() - 5, 5, "empty") != 0)
        GameList::OnEdge(dir);
}

} // namespace

const Recipe kShopRecipe{"store", ProbeShop, BuildShop, ShopName, ShopEdge};

} // namespace Recipes
} // namespace Navigator
