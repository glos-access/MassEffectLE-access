// ModSettings — see mod_settings.h. Included by plugin.cpp ONLY, after game_ui_impl.inl.
//
// The menu's script (reference/extracted/le1cp/script/ModSettingsMenu/ModHandler_ModSettingsMenu.uc)
// renders a submenu as RefreshMenu → PopulateFromSubmenu → PopulateFromSubmenuClass (the class's
// menuItems, each through AddItemForDisplay) + PopulateFrom2DA → RenderMenu. We watch, through
// the ProcessInternal route (they are script-to-script calls):
//   - PopulateFromSubmenuClass, after: on the root submenu, add our "LE1Access" entry; on OUR
//     submenu, add one row per setting. Both by calling the menu's own AddItemForDisplay, so its
//     display rules, sorting and rendering stay the menu's. Its parameter is copied into the game's
//     memory (TArray.AddItem), so our row strings are only borrowed for the call.
//   - RenderMenu, after: retitle our submenu (a plain ModSettingsSubmenu, whose title is the
//     framework default "Mod Settings").
//   - ApplyItem, before: a row of ours (comment "LE1A:<id>") steps that setting; the menu's
//     RefreshMenu right after shows the new value.
// Our submenu is a plain ModSettingsMenu.ModSettingsSubmenu the menu creates itself from the
// entry's SubmenuClass (GetSubmenuFromItem); we know it by the instance pointer.
//
// The package (ModSettingsMenu.pcc) loads when the menu first opens and may be collected after
// it closes, so nothing is cached across menu instances: Tick() resolves every function and
// offset from the open handler's class (the Children chains, no GObjects walk), drops them all
// when the panel goes, and re-renders once so the entry appears on the first frame too.

#include "mod_settings.h"
#include "settings.h"

#include <string>
#include <vector>

namespace ModSettings {

namespace {

constexpr const char* kTag = "LE1A";
constexpr const char* kHandlerClass = "ModHandler_ModSettingsMenu";

struct Offsets {
    // Functions on the handler's class.
    UFunction* populateClass = nullptr; // PopulateFromSubmenuClass(currentSubmenu)
    UFunction* addItem = nullptr;       // AddItemForDisplay(item, currentSubmenu)
    UFunction* applyItem = nullptr;     // ApplyItem(item)
    UFunction* renderMenu = nullptr;    // RenderMenu()
    UFunction* refreshMenu = nullptr;   // RefreshMenu()
    int populateSub = -1, addItemItem = -1, addItemSub = -1, applyItemItem = -1;
    // The handler's fields.
    int displayItems = -1; // TArray<ModSettingItemData> currentDisplayItems
    int submenuStack = -1; // TArray<ModSettingsSubmenu> submenuStack
    // ModSettingItemData.
    int itemSize = 0;
    int sLeft = -1, sCenter = -1, sRight = -1, sAction = -1, sDescTitle = -1, sDesc = -1;
    int submenuClass = -1, submenuInstance = -1, comment = -1, sortPriority = -1;
    UClass* baseSubmenu = nullptr; // ModSettingsMenu.ModSettingsSubmenu
};

UObject* gHandler = nullptr;
Offsets gOff;
bool gReady = false;
UObject* gOurs = nullptr; // our submenu instance, from the latest root render

bool NameIs(UObject* o, const char* name)
{
    return o && _stricmp(o->GetName(), name) == 0; // FNames are case-insensitive; the first spelling wins
}

// Whether o is an instance of the Core class named kind (or a subclass). By name, not IsA: the
// SDK's StaticClass() for the property classes reads hardcoded object indices that don't match
// the running game, so IsA(UStructProperty::StaticClass()) is always false.
bool IsKind(UObject* o, const char* kind)
{
    if (!o)
        return false;
    for (UField* c = o->Class; c; c = static_cast<UStruct*>(c)->SuperField)
        if (NameIs(c, kind))
            return true;
    return false;
}

// A field of a struct or class by name, own declarations first, then the superclasses'.
UField* FindField(UStruct* s, const char* name)
{
    for (; s; s = static_cast<UStruct*>(s->SuperField))
        for (UField* f = s->Children; f; f = f->Next)
            if (NameIs(f, name))
                return f;
    return nullptr;
}

int PropOffset(UStruct* s, const char* name)
{
    UField* f = FindField(s, name);
    return f && IsKind(f, "Property") ? static_cast<UProperty*>(f)->Offset : -1;
}

UFunction* FindFunction(UStruct* s, const char* name)
{
    UField* f = FindField(s, name);
    return f && IsKind(f, "Function") ? static_cast<UFunction*>(f) : nullptr;
}

bool Resolve(UObject* handler)
{
    Offsets o;
    UStruct* cls = handler->Class;
    o.populateClass = FindFunction(cls, "PopulateFromSubmenuClass");
    o.addItem = FindFunction(cls, "AddItemForDisplay");
    o.applyItem = FindFunction(cls, "ApplyItem");
    o.renderMenu = FindFunction(cls, "RenderMenu");
    o.refreshMenu = FindFunction(cls, "RefreshMenu");
    if (!o.populateClass || !o.addItem || !o.applyItem || !o.renderMenu || !o.refreshMenu) {
        LOG_ERROR("ModSettings: menu functions not found (populate %p add %p apply %p render %p refresh %p)",
            o.populateClass, o.addItem, o.applyItem, o.renderMenu, o.refreshMenu);
        return false;
    }
    o.populateSub = PropOffset(o.populateClass, "currentSubmenu");
    o.addItemItem = PropOffset(o.addItem, "item");
    o.addItemSub = PropOffset(o.addItem, "currentSubmenu");
    o.applyItemItem = PropOffset(o.applyItem, "item");
    o.displayItems = PropOffset(cls, "currentDisplayItems");
    o.submenuStack = PropOffset(cls, "submenuStack");

    UField* itemProp = FindField(o.addItem, "item");
    UStruct* item = itemProp && IsKind(itemProp, "StructProperty")
        ? static_cast<UStructProperty*>(itemProp)->Struct : nullptr;
    if (item) {
        o.itemSize = item->PropertySize;
        o.sLeft = PropOffset(item, "sLeftText");
        o.sCenter = PropOffset(item, "sCenterText");
        o.sRight = PropOffset(item, "sRightText");
        o.sAction = PropOffset(item, "sActionText");
        o.sDescTitle = PropOffset(item, "sDescriptionTitleText");
        o.sDesc = PropOffset(item, "sDescriptionText");
        o.submenuClass = PropOffset(item, "SubmenuClass");
        o.submenuInstance = PropOffset(item, "submenuInstance");
        o.comment = PropOffset(item, "comment");
        o.sortPriority = PropOffset(item, "sortPriority");
        UField* inst = FindField(item, "submenuInstance");
        if (inst && IsKind(inst, "ObjectProperty"))
            o.baseSubmenu = static_cast<UObjectProperty*>(inst)->PropertyClass;
    }
    const struct {
        const char* name;
        int offset;
    } need[] = {{"currentSubmenu (populate)", o.populateSub}, {"item (add)", o.addItemItem},
        {"currentSubmenu (add)", o.addItemSub}, {"item (apply)", o.applyItemItem},
        {"currentDisplayItems", o.displayItems}, {"submenuStack", o.submenuStack}, {"sLeftText", o.sLeft},
        {"sCenterText", o.sCenter}, {"sRightText", o.sRight}, {"sActionText", o.sAction},
        {"sDescriptionTitleText", o.sDescTitle}, {"sDescriptionText", o.sDesc}, {"SubmenuClass", o.submenuClass},
        {"submenuInstance", o.submenuInstance}, {"comment", o.comment}, {"sortPriority", o.sortPriority}};
    for (const auto& n : need)
        if (n.offset < 0) {
            LOG_ERROR("ModSettings: menu field %s not found — no LE1Access entry", n.name);
            return false;
        }
    if (!o.baseSubmenu || o.itemSize <= 0) {
        LOG_ERROR("ModSettings: menu item struct not as expected (struct %p, size %d, submenu class %p) — no "
                  "LE1Access entry",
            item, o.itemSize, o.baseSubmenu);
        return false;
    }
    gOff = o;
    return true;
}

template <class T>
T& At(void* base, int offset)
{
    return *reinterpret_cast<T*>(static_cast<BYTE*>(base) + offset);
}

UObject* TopSubmenu(int* depth = nullptr)
{
    auto& stack = At<TArray<UObject*>>(gHandler, gOff.submenuStack);
    if (depth)
        *depth = stack.Count;
    return stack.Count > 0 ? stack.Data[stack.Count - 1] : nullptr;
}

std::wstring Wide(const std::string& s)
{
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string Comment(const BYTE* item)
{
    const FString& s = *reinterpret_cast<const FString*>(item + gOff.comment);
    std::string out;
    for (int i = 0; s.Data && i < s.Count && s.Data[i]; i++)
        out += char(s.Data[i] < 128 ? s.Data[i] : '?');
    return out;
}

// Our tag "LE1A:<id>" → the id, or -1.
int TaggedSetting(const BYTE* item)
{
    const std::string c = Comment(item);
    const std::string prefix = std::string(kTag) + ":";
    if (c.rfind(prefix, 0) != 0)
        return -1;
    const int id = atoi(c.c_str() + prefix.size());
    return id >= 0 && id < Settings::kCount ? id : -1;
}

// One row to add: its strings stay alive here for the AddItemForDisplay call.
struct Row {
    std::wstring left, center, right, action, descTitle, desc, comment;
    UClass* submenuClass = nullptr;
    float sort = 0;
};

void Borrow(BYTE* item, int offset, std::wstring& text)
{
    if (text.empty())
        return; // an empty FString: no data
    FString& s = *reinterpret_cast<FString*>(item + offset);
    s.Data = text.data();
    s.Count = int(text.size()) + 1;
    s.Max = s.Count;
}

// The menu's own AddItemForDisplay(item, submenu). Returns the stored row's submenuInstance.
UObject* AddRow(UObject* submenu, Row& row)
{
    std::vector<BYTE> parms(gOff.addItem->ParmsSize, 0);
    BYTE* item = parms.data() + gOff.addItemItem;
    Borrow(item, gOff.sLeft, row.left);
    Borrow(item, gOff.sCenter, row.center);
    Borrow(item, gOff.sRight, row.right);
    Borrow(item, gOff.sAction, row.action);
    Borrow(item, gOff.sDescTitle, row.descTitle);
    Borrow(item, gOff.sDesc, row.desc);
    Borrow(item, gOff.comment, row.comment);
    At<UClass*>(item, gOff.submenuClass) = row.submenuClass;
    At<float>(item, gOff.sortPriority) = row.sort;
    At<UObject*>(parms.data(), gOff.addItemSub) = submenu;

    auto& items = At<TArray<BYTE>>(gHandler, gOff.displayItems); // element stride = itemSize
    const int before = items.Count;
    ProcessEvent_orig(gHandler, gOff.addItem, parms.data(), nullptr);
    if (items.Count != before + 1)
        return nullptr; // not displayed (the menu's own rules)
    return At<UObject*>(items.Data + size_t(before) * gOff.itemSize, gOff.submenuInstance);
}

void AddRootEntry(UObject* root)
{
    Row row;
    row.center = Wide(Vocab::SettingsTitle);
    row.descTitle = Wide(Vocab::SettingsTitle);
    row.desc = Wide(Vocab::SettingsDescription);
    row.comment = Wide(kTag);
    row.submenuClass = gOff.baseSubmenu;
    row.sort = 1000.0f; // after the other mods' entries
    gOurs = AddRow(root, row);
    if (!gOurs)
        LOG_WARN("ModSettings: the menu did not take the LE1Access entry");
}

void AddSettingRows(UObject* ours)
{
    for (int i = 0; i < Settings::kCount; i++) {
        const auto id = Settings::Id(i);
        const Vocab::SettingText& text = Vocab::Setting[i];
        Row row;
        row.left = Wide(text.label);
        row.right = Wide(Settings::ValueText(id));
        row.action = Wide(Vocab::SettingChange);
        row.descTitle = Wide(text.label);
        row.desc = Wide(std::string(text.group) + ". " + text.description);
        row.comment = Wide(std::string(kTag) + ":" + std::to_string(i));
        row.sort = float(i);
        AddRow(ours, row);
    }
}

void Clear()
{
    gHandler = nullptr;
    gReady = false;
    gOurs = nullptr;
    gOff = {};
}

} // namespace

// ---- ProcessInternal route (plugin.cpp) ----

bool Watches(UStruct* node)
{
    return gReady && node && (node == gOff.populateClass || node == gOff.applyItem || node == gOff.renderMenu);
}

void Pre(UObject* context, FFrame* stack)
{
    if (context != gHandler || stack->Node != gOff.applyItem)
        return;
    const int id = TaggedSetting(stack->Locals + gOff.applyItemItem);
    if (id >= 0)
        Settings::Step(Settings::Id(id), +1, /*wrap*/ true);
}

void Post(UObject* context, FFrame* stack)
{
    if (context != gHandler)
        return;
    int depth = 0;
    UObject* top = TopSubmenu(&depth);
    if (stack->Node == gOff.populateClass) {
        UObject* sub = At<UObject*>(stack->Locals, gOff.populateSub);
        if (!sub || sub != top)
            return; // an inline submenu being merged in, not the one on screen
        if (sub == gOurs)
            AddSettingRows(sub);
        else if (depth == 1)
            AddRootEntry(sub);
    } else if (stack->Node == gOff.renderMenu && top && top == gOurs) {
        auto* handler = static_cast<UBioSFHandler*>(gHandler);
        if (handler->oPanel) {
            GameUI::FlashSetString(handler->oPanel, "TitleTxt.text", Vocab::SettingsTitle);
            GameUI::FlashSetString(handler->oPanel, "SubtitleTxt.text", Vocab::SettingsSubtitle);
        }
    }
}

// ---- mod_settings.h ----

void Tick()
{
    GameUI::PanelInfo info = GameUI::FindPanelByHandler(kHandlerClass);
    auto* handler = static_cast<UObject*>(info.handler);
    if (handler == gHandler)
        return;
    Clear();
    if (!handler)
        return;
    gHandler = handler;
    gReady = Resolve(handler);
    if (!gReady)
        return;
    LOG_INFO("ModSettings: menu open, adding the LE1Access entry");
    Refresh(); // the first render may have run before we saw the panel
}

int SettingAtRow(int row)
{
    if (!gReady || row < 0)
        return -1;
    auto& items = At<TArray<BYTE>>(gHandler, gOff.displayItems);
    if (row >= items.Count)
        return -1;
    return TaggedSetting(items.Data + size_t(row) * gOff.itemSize);
}

void Refresh()
{
    int depth = 0;
    if (!gReady || !TopSubmenu(&depth) || depth == 0)
        return;
    std::vector<BYTE> parms(gOff.refreshMenu->ParmsSize + 16, 0);
    ProcessEvent_orig(gHandler, gOff.refreshMenu, parms.data(), nullptr);
}

} // namespace ModSettings
