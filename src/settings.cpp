#include "settings.h"

#include "log.h"
#include "vocab.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <vector>

namespace Settings {
namespace {

// Same order as Id and as Vocab::Setting. Section/key names are the file's: never rename one, a
// player's edited value would silently reset.
constexpr Def kDefs[] = {
    {Id::AutoAim, L"Combat", L"AutoAim", Kind::Bool, 1, 0, 1, 1},
    {Id::CommandToggle, L"Combat", L"CommandToggle", Kind::Bool, 1, 0, 1, 1},
    {Id::SoundsVolume, L"Sounds", L"Volume", Kind::Percent, 100, 0, 200, 10},
    {Id::AdEnabled, L"AudioDescription", L"Enabled", Kind::Bool, 1, 0, 1, 1},
    {Id::AdDucking, L"AudioDescription", L"Ducking", Kind::Bool, 1, 0, 1, 1},
    {Id::AdDuckLevel, L"AudioDescription", L"DuckLevel", Kind::Percent, 50, 0, 100, 10},
    {Id::AdVolume, L"AudioDescription", L"Volume", Kind::Percent, 100, 0, 200, 10},
    {Id::SkillTimer, L"SkillGame", L"Timer", Kind::Bool, 0, 0, 1, 1},
    {Id::SkillBlockSpeed, L"SkillGame", L"BlockSpeed", Kind::Percent, 50, 10, 100, 10},
    {Id::SkillMovingBlocks, L"SkillGame", L"MovingBlocks", Kind::Percent, 100, 0, 100, 10},
    {Id::CureFillSpeed, L"CurePuzzle", L"FillSpeed", Kind::Percent, 50, 10, 100, 10},
};
static_assert(std::size(kDefs) == kCount, "one kDefs row per Settings::Id");
static_assert(std::size(Vocab::Setting) == kCount, "one Vocab::Setting entry per Settings::Id");

constexpr bool InOrder()
{
    for (int i = 0; i < kCount; i++)
        if (int(kDefs[i].id) != i)
            return false;
    return true;
}
static_assert(InOrder(), "kDefs rows must follow the Id order");

std::array<std::atomic<int>, kCount> gValues{};
std::once_flag gLoaded;
std::vector<std::function<void(Id)>> gListeners;

void Write(const Def& d, int value)
{
    WritePrivateProfileStringW(d.section, d.key, std::to_wstring(value).c_str(), IniPath().c_str());
}

void LoadNow()
{
    const std::wstring ini = IniPath();
    for (const Def& d : kDefs) {
        wchar_t probe[16] = {};
        if (!GetPrivateProfileStringW(d.section, d.key, L"", probe, 16, ini.c_str()))
            Write(d, d.def);
        const int v = std::clamp(int(GetPrivateProfileIntW(d.section, d.key, d.def, ini.c_str())), d.lo, d.hi);
        gValues[int(d.id)].store(v);
    }
    std::string summary;
    for (const Def& d : kDefs)
        summary += (summary.empty() ? "" : ", ") + std::string(Vocab::Setting[int(d.id)].label) + " " +
                   std::to_string(gValues[int(d.id)].load());
    LOG_INFO("Settings: %s", summary.c_str());
}

} // namespace

const Def& Describe(Id id)
{
    return kDefs[int(id)];
}

void Load()
{
    std::call_once(gLoaded, LoadNow);
}

int Get(Id id)
{
    Load();
    return gValues[int(id)].load(std::memory_order_relaxed);
}

void Set(Id id, int value)
{
    Load();
    const Def& d = Describe(id);
    value = std::clamp(value, d.lo, d.hi);
    if (gValues[int(id)].exchange(value) == value)
        return;
    Write(d, value);
    LOG_INFO("Settings: %s = %d", Vocab::Setting[int(id)].label, value);
    for (const auto& listener : gListeners)
        listener(id);
}

void Step(Id id, int dir, bool wrap)
{
    const Def& d = Describe(id);
    int v = Get(id) + (dir < 0 ? -d.step : d.step);
    if (wrap && v > d.hi)
        v = d.lo;
    else if (wrap && v < d.lo)
        v = d.hi;
    Set(id, v);
}

std::string ValueText(Id id)
{
    if (Describe(id).kind == Kind::Bool)
        return On(id) ? Vocab::SettingOn : Vocab::SettingOff;
    return Vocab::Percent(Get(id));
}

void OnChange(std::function<void(Id)> listener)
{
    gListeners.push_back(std::move(listener));
}

} // namespace Settings
