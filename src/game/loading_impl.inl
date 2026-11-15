// Loading screens (docs/surfaces/loading-screen.md). Included by plugin.cpp ONLY, after
// world_impl.inl (it reuses World's player and area-map helpers).
//
// LE1's loading screen is a Bink movie (the relay, the Mako drop) under the GFx movie
// GUI_SF_LoadScreenToolTips, which shows the word "Loading" (LoadScreenContinueStrref, TLK 170447)
// or a subtitle. It runs on the render thread while the game thread is blocked in LoadMap: no
// tick, no ProcessEvent. So "Loading" is spoken from a hook on the native that starts the movie
// (0x140cb7310, called by SFXLoadMovieManager.PlayLoadingMovie and by UGameEngine::LoadMap before
// it blocks), and when the movie has stopped (the manager's PlaybackState) and a player pawn
// stands in the world, the tick speaks where the player is: the title of the area map
// (BIOG_2DA_AreaMap_X.AreaMap_AreaMap, the same strref the area map and the save slots show).

namespace Loading {
namespace {

// Starts the loading movie: (USFXLoadMovieManager*, FString* levelName) -> TRUE when it started.
// Unique in the LE1 exe (Ghidra search, 2026-11-15).
constexpr const char* kPlayLoadingMoviePattern =
    "40 55 56 57 41 56 41 57 48 8D 6C 24 C9 48 81 EC A0 00 00 00 48 C7 45 D7 FE FF FF FF 48 89 9C 24 D0 00 00 00 "
    "48 8B D9 48 8B 0D ?? ?? ?? ?? 48 8B 01 48 8D 35 ?? ?? ?? ?? 48 8B D6 FF 50 58 85 C0";
constexpr int kSrLoading = 170447;    // LoadScreenContinueStrref (BIOGame.ini [BIOGame.Movies])
constexpr ULONGLONG kGiveUpMs = 20000; // no pawn this long after the movie stopped: a menu, say nothing

using tHook4 = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
tHook4 gPlayOrig = nullptr;

// Written by the hook (game thread, inside LoadMap), read by the tick (game thread).
std::atomic<USFXLoadMovieManager*> gManager{nullptr};
std::atomic<bool> gLoading{false};
ULONGLONG gStoppedAt = 0;

uintptr_t PlayLoadingMovie_hook(uintptr_t manager, uintptr_t levelName, uintptr_t c, uintptr_t d)
{
    CoreCalls::Scope inCore; // le1a_core_stop waits for this (hot reload)
    const uintptr_t started = gPlayOrig(manager, levelName, c, d);
    if ((started & 0xFF) && manager) {
        gManager = reinterpret_cast<USFXLoadMovieManager*>(manager);
        gStoppedAt = 0;
        if (!gLoading.exchange(true)) {
            std::string text = GameUI::StringRef(kSrLoading);
            LOG_INFO("Loading: movie started");
            if (!text.empty())
                Speech::Speak(text);
        }
    }
    return started;
}

// Column index of a 2DA column by its name, -1 when there is none.
int ColumnIndex(UObject* table, const char* name)
{
    for (int c = 0; c < 64; c++) {
        UBio2DA_execGetColumnName_Parms p{};
        p.nColumn = c;
        if (!GameUI::Call(table, "Function Engine.Bio2DA.GetColumnName", &p))
            return -1;
        const char* got = p.ReturnValue.GetName();
        if (!got || !*got || _stricmp(got, "None") == 0)
            return -1;
        if (_stricmp(got, name) == 0)
            return c;
    }
    return -1;
}

// The area-map movie's title strref (the AreaMap 2DA's Title for the row whose Label is the movie's
// name, e.g. MapPRO02 -> "Eden Prime: Spaceport"); 0 when unknown. Cached per movie name.
int AreaTitleRef(const std::string& movie)
{
    static std::unordered_map<std::string, int> sCache;
    if (auto it = sCache.find(movie); it != sCache.end())
        return it->second;
    static UObject* sTable = nullptr;
    if (!sTable)
        sTable = UObject::FindObject<UObject>(const_cast<char*>("Bio2DANumberedRows BIOG_2DA_AreaMap_X.AreaMap_AreaMap"));
    if (!sTable) {
        LOG_WARN("Loading: AreaMap 2DA not loaded");
        return 0;
    }
    static int sLabel = -2, sTitle = -2;
    if (sLabel == -2) {
        sLabel = ColumnIndex(sTable, "Label");
        sTitle = ColumnIndex(sTable, "Title");
        LOG_INFO("Loading: AreaMap 2DA columns Label %d, Title %d", sLabel, sTitle);
    }
    int ref = 0;
    for (int row = 0; sTitle >= 0 && row < 1000 && !ref; row++) {
        FName label{};
        if (sLabel >= 0) {
            UBio2DA_execGetNameEntryII_Parms p{};
            p.nRow = row;
            p.nColumn = sLabel;
            if (!GameUI::Call(sTable, "Function Engine.Bio2DA.GetNameEntryII", &p) || !p.ReturnValue)
                break;
            label = p.nEntry;
        } else {
            UBio2DA_execGetRowName_Parms p{};
            p.nRowIndex = row;
            if (!GameUI::Call(sTable, "Function Engine.Bio2DA.GetRowName", &p))
                break;
            label = p.ReturnValue;
        }
        const char* name = label.GetName();
        if (!name || _stricmp(name, "None") == 0)
            break;
        if (_stricmp(name, movie.c_str()) != 0)
            continue;
        UBio2DA_execGetIntEntryII_Parms t{};
        t.nRow = row;
        t.nColumn = sTitle;
        if (GameUI::Call(sTable, "Function Engine.Bio2DA.GetIntEntryII", &t) && t.ReturnValue)
            ref = t.nEntry;
    }
    sCache[movie] = ref;
    return ref;
}

// The title of the area map where the player stands, "" when unknown.
std::string AreaTitle()
{
    ABioPlayerController* pc = World::LivePC();
    if (!pc)
        return {};
    AActor* at = World::ControlledPawn();
    if (!at)
        at = World::Shepard();
    if (!at)
        return {};
    std::vector<ULevelBase*> levels;
    World::CollectLevels(pc, levels);
    UObject* map = World::CurrentAreaMap(pc, levels, at->Location);
    if (!map)
        return {};
    const std::string movie = map->GetName();
    const int ref = AreaTitleRef(movie);
    LOG_INFO("Loading: area map %s, title strref %d", movie.c_str(), ref);
    return ref ? GameUI::StringRef(ref) : std::string();
}

} // namespace

void Init(bool (*routeHook)(const char*, void*, void*, void**), ISharedProxyInterface* spi)
{
    void* target = nullptr;
    if (spi->FindPattern(&target, const_cast<char*>(kPlayLoadingMoviePattern)) != SPIReturn::Success || !target) {
        LOG_WARN("Loading: load-movie start not found, loading screens stay silent");
        return;
    }
    if (routeHook("LE1Access_PlayLoadingMovie", target, reinterpret_cast<void*>(&PlayLoadingMovie_hook),
                  reinterpret_cast<void**>(&gPlayOrig)))
        LOG_INFO("Loading: load-movie start hooked (target %p)", target);
    else
        LOG_WARN("Loading: could not hook the load-movie start (see LE1Access.stub.log)");
}

// Game tick: once the movie has stopped and a player stands in the world, say where.
void Tick()
{
    if (!gLoading)
        return;
    USFXLoadMovieManager* m = gManager;
    if (m && m->PlaybackState == 1)
        return; // still on the loading screen
    const ULONGLONG now = GetTickCount64();
    if (!gStoppedAt)
        gStoppedAt = now;
    if (!World::ControlledPawn() && !World::Shepard()) {
        if (now - gStoppedAt > kGiveUpMs) {
            LOG_INFO("Loading: movie stopped, no player (a menu)");
            gLoading = false;
        }
        return;
    }
    gLoading = false;
    const std::string title = AreaTitle();
    LOG_INFO("Loading: done after %llu ms, area '%s'", static_cast<unsigned long long>(now - gStoppedAt),
             title.c_str());
    if (!title.empty())
        Speech::Speak(title);
}

} // namespace Loading
