// Loading screens (docs/surfaces/loading-screen.md). Included by plugin.cpp ONLY, after
// world_impl.inl (it reuses World's player and area-map helpers).
//
// LE1's loading screen is a Bink movie (the relay, the Mako drop) under the GFx movie
// GUI_SF_LoadScreenToolTips, which shows the word "Loading" (LoadScreenContinueStrref, TLK 170447)
// or a subtitle. It runs on the render thread while the game thread is blocked in LoadMap: no
// tick, no ProcessEvent. So a watcher thread polls the SFXLoadMovieManager instances'
// PlaybackState (1 = the movie plays; set by the native 0x140cb7310 that starts it) and speaks
// "Loading" when one starts. When the movie has stopped and a player pawn stands in the world, the
// tick speaks where the player is: the title of the area map (BIOG_2DA_AreaMap_X.AreaMap_AreaMap,
// the same strref the area map and the save slots show).
//
// NOT a hook on 0x140cb7310: with even a pass-through detour on it the loading movie played
// without its sound (2026-11-16, A/B tested live; cause unknown). Don't hook it again.

namespace Loading {
namespace {

constexpr int kSrLoading = 170447;    // LoadScreenContinueStrref (BIOGame.ini [BIOGame.Movies])
constexpr ULONGLONG kGiveUpMs = 20000; // no pawn this long after the movie stopped: a menu, say nothing
constexpr ULONGLONG kRefreshMs = 2000; // the tick re-finds the managers this often
constexpr DWORD kPollMs = 50;          // the watcher's period
constexpr int kMaxManagers = 4;

// The live managers, found by the tick (game thread), polled by the watcher. Each entry is
// re-checked through its GObjects slot before the watcher reads it.
struct Watched {
    std::atomic<USFXLoadMovieManager*> obj{nullptr};
    std::atomic<int> slot{-1};
};
Watched gWatched[kMaxManagers];
std::mutex gTextLock;
std::string gLoadingText; // TLK 170447, read by the tick (StringRef needs the game thread)

std::atomic<USFXLoadMovieManager*> gManager{nullptr}; // the one that played, for the tick
std::atomic<bool> gLoading{false};
ULONGLONG gStoppedAt = 0; // game thread only
ULONGLONG gNextRefresh = 0;

HANDLE gThread = nullptr;
HANDLE gStopEvent = nullptr;

// True when `obj` still sits in GObjects at `slot` (not collected).
bool StillLive(UObject* obj, int slot)
{
    TArray<UObject*>* objs = UObject::GObjObjects();
    return objs && slot >= 0 && slot < objs->Count && objs->Data[slot] == obj;
}

DWORD WINAPI Watcher(void*)
{
    while (WaitForSingleObject(gStopEvent, kPollMs) == WAIT_TIMEOUT) {
        if (gLoading)
            continue;
        for (Watched& w : gWatched) {
            USFXLoadMovieManager* m = w.obj;
            if (!m || !StillLive(m, w.slot))
                continue;
            if (reinterpret_cast<volatile uint8_t&>(m->PlaybackState) != 1)
                continue;
            gManager = m;
            gLoading = true;
            std::string text;
            {
                std::lock_guard lock(gTextLock);
                text = gLoadingText;
            }
            LOG_INFO("Loading: movie started");
            if (!text.empty())
                Speech::Speak(text);
            break;
        }
    }
    return 0;
}

// Game thread: the live (non-default) managers, newest first, and the "Loading" text.
void RefreshManagers()
{
    {
        std::lock_guard lock(gTextLock);
        if (gLoadingText.empty())
            gLoadingText = GameUI::StringRef(kSrLoading);
    }
    USFXLoadMovieManager* found[kMaxManagers] = {};
    int slots[kMaxManagers] = {};
    int n = 0;
    if (TArray<UObject*>* objs = UObject::GObjObjects()) {
        UClass* cls = GAME_CLASS(USFXLoadMovieManager);
        for (int i = objs->Count - 1; i >= 0 && n < kMaxManagers && cls; i--) {
            UObject* o = objs->Data[i];
            if (o && o->Class && o->IsA(cls) && strncmp(o->Name.GetName(), "Default__", 9) != 0) {
                found[n] = static_cast<USFXLoadMovieManager*>(o);
                slots[n++] = i;
            }
        }
    }
    for (int i = 0; i < kMaxManagers; i++) {
        gWatched[i].obj = nullptr; // never a stale (obj, slot) pair
        gWatched[i].slot = slots[i];
        gWatched[i].obj = found[i];
    }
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

void Init()
{
    gStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    gThread = gStopEvent ? CreateThread(nullptr, 0, &Watcher, nullptr, 0, nullptr) : nullptr;
    if (!gThread)
        LOG_WARN("Loading: no watcher thread, loading screens stay silent");
}

// exiting = under the loader lock (process exit): the thread cannot finish, don't wait for it.
void Shutdown(bool exiting)
{
    if (gThread) {
        SetEvent(gStopEvent);
        if (!exiting)
            WaitForSingleObject(gThread, 2000);
        CloseHandle(gThread);
        gThread = nullptr;
    }
    if (gStopEvent) {
        CloseHandle(gStopEvent);
        gStopEvent = nullptr;
    }
}

// Game tick: keep the watched managers current; once the movie has stopped and a player stands in
// the world, say where.
void Tick()
{
    if (!gLoading) {
        const ULONGLONG now = GetTickCount64();
        if (now >= gNextRefresh) {
            gNextRefresh = now + kRefreshMs;
            RefreshManagers();
        }
        gStoppedAt = 0;
        return;
    }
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
