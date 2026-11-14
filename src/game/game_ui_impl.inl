// GameUI implementation — see game_ui.h. Included by plugin.cpp ONLY, after the SDK and after
// ProcessEvent_orig is declared (the one-TU rule for the SDK headers).
//
// Calls go straight to the ORIGINAL ProcessEvent with our own parameter blocks, not through the
// SDK's generated wrappers: those OR garbage into UFunction::FunctionFlags around every call
// (`FunctionFlags |= ~0x400`), which permanently rewrites the function's flags.

#include "game_ui.h"

#include <cmath>
#include <string>
#include <unordered_map>

namespace GameUI {

namespace {

UBioSFManager* gManager = nullptr;

std::string Narrow(const wchar_t* text, int length = -1)
{
    if (!text || length == 0)
        return {};
    int bytes = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0)
        return {};
    std::string out(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, length, out.data(), bytes, nullptr, nullptr);
    if (length < 0 && !out.empty() && out.back() == '\0')
        out.pop_back();
    return out;
}

std::wstring Widen(const std::string& text)
{
    if (text.empty())
        return {};
    int chars = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(chars), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), chars);
    return out;
}

// An FString parameter that borrows our buffer. Natives copy what they read (P_GET_STR), and
// ProcessEvent never frees caller-owned parameters, so nothing of ours reaches the game allocator.
struct BorrowedFString {
    std::wstring storage;
    FString value;

    explicit BorrowedFString(const std::string& text) : storage(Widen(text))
    {
        value.Data = storage.data();
        value.Count = static_cast<int>(storage.size()) + 1; // includes the terminator
        value.Max = value.Count;
    }
};

// A returned FString was allocated by the game; take its text and give the memory back.
std::string TakeFString(FString& s)
{
    std::string out = (s.Data && s.Count > 0) ? Narrow(s.Data, s.Count - 1) : std::string();
    if (s.Data)
        GMalloc.Free(s.Data);
    s.Data = nullptr;
    s.Count = s.Max = 0;
    return out;
}

// Function lookup by full name, cached (FindObject walks GObjects).
UFunction* Fn(const char* fullName)
{
    static std::unordered_map<std::string, UFunction*> cache;
    auto it = cache.find(fullName);
    if (it != cache.end())
        return it->second;
    UFunction* fn = UObject::FindObject<UFunction>(const_cast<char*>(fullName));
    if (!fn)
        LOG_ERROR("GameUI: function not found: %s", fullName);
    cache.emplace(fullName, fn);
    return fn;
}

bool Call(void* object, const char* function, void* parms)
{
    UFunction* fn = Fn(function);
    if (!object || !fn || !ProcessEvent_orig)
        return false;
    // A native with a fixed opcode (native(N): Trace, FindPathToward, ...) is a no-op through
    // ProcessEvent unless its iNative is cleared for the call; the SDK's generated wrappers do
    // the same. Natives without an opcode already have iNative 0.
    short native = fn->iNative;
    fn->iNative = 0;
    ProcessEvent_orig(static_cast<UObject*>(object), fn, parms, nullptr);
    fn->iNative = native;
    return true;
}

PanelInfo Describe(UBioSFPanel* panel)
{
    PanelInfo info;
    info.panel = panel;
    if (!panel)
        return info;
    UBioSFHandler* handler = panel->ScriptHandlers.Count > 0 ? panel->ScriptHandlers.Data[0]
                                                               : panel->m_DefaultHandler;
    info.handler = handler;
    if (handler && handler->Class)
        info.handlerClass = handler->Class->GetName();
    info.tag = panel->nmTag.GetName();
    info.visible = panel->IsVisible;
    info.inputDisabled = panel->bInputDisabled;
    if (gManager) {
        for (int i = 0; i < gManager->m_lstModalStack.Count; i++)
            if (gManager->m_lstModalStack.Data[i] == panel)
                info.modal = true;
        info.focus = gManager->m_FocusPanel == panel;
    }
    return info;
}

} // namespace

void ObserveEvent(void* object, void* /*function*/)
{
    if (gManager || !object)
        return;
    auto* obj = static_cast<UObject*>(object);
    if (!obj->Class || !obj->IsA(UBioSFManager::StaticClass()))
        return;
    // The class default object answers IsA too, and never ticks a real panel list.
    if (strncmp(obj->Name.GetName(), "Default__", 9) == 0)
        return;
    gManager = static_cast<UBioSFManager*>(obj);
    std::string path = obj->GetFullPath();
    LOG_INFO("GameUI: GUI manager is %s", path.c_str());
}

bool Ready()
{
    return gManager != nullptr;
}

std::vector<PanelInfo> ListPanels()
{
    std::vector<PanelInfo> out;
    if (!gManager)
        return out;
    for (int i = 0; i < gManager->m_lstPanels.Count; i++)
        if (UBioSFPanel* panel = gManager->m_lstPanels.Data[i])
            out.push_back(Describe(panel));
    return out;
}

PanelInfo FocusPanel()
{
    if (!gManager || !gManager->m_FocusPanel)
        return {};
    return Describe(gManager->m_FocusPanel);
}

// The class or one of its superclasses is `name`: mods replace handlers with thin subclasses
// (LE1 Community Patch: LE1CP_MainWheel, BioSFHandler_PCOptions_Persistent).
static bool IsHandlerClass(UClass* cls, const char* name)
{
    for (UField* c = cls; c; c = static_cast<UStruct*>(c)->SuperField)
        if (strcmp(c->GetName(), name) == 0)
            return true;
    return false;
}

PanelInfo FindPanelByHandler(const char* handlerClass)
{
    if (!gManager)
        return {};
    for (int i = 0; i < gManager->m_lstPanels.Count; i++) {
        UBioSFPanel* panel = gManager->m_lstPanels.Data[i];
        if (!panel || panel->bToBeRemoved)
            continue;
        for (int h = 0; h < panel->ScriptHandlers.Count; h++) {
            UBioSFHandler* handler = panel->ScriptHandlers.Data[h];
            if (handler && IsHandlerClass(handler->Class, handlerClass)) {
                PanelInfo info = Describe(panel);
                info.handler = handler;
                info.handlerClass = handlerClass;
                return info;
            }
        }
    }
    return {};
}

bool IsLivePanel(void* panel)
{
    if (!gManager || !panel)
        return false;
    for (int i = 0; i < gManager->m_lstPanels.Count; i++)
        if (gManager->m_lstPanels.Data[i] == panel)
            return !static_cast<UBioSFPanel*>(panel)->bToBeRemoved;
    return false;
}

// ---- Flash ----

bool FlashAvailable(void* panel, const std::string& path)
{
    BorrowedFString arg(path);
    UBioSFPanel_execIsAvailable_Parms p{};
    p.sPath = arg.value;
    return Call(panel, "Function Engine.BioSFPanel.IsAvailable", &p) && p.ReturnValue;
}

std::string FlashString(void* panel, const std::string& path)
{
    BorrowedFString arg(path);
    UBioSFPanel_execGetVariableString_Parms p{};
    p.sPath = arg.value;
    if (!Call(panel, "Function Engine.BioSFPanel.GetVariableString", &p))
        return {};
    return TakeFString(p.ReturnValue);
}

int FlashInt(void* panel, const std::string& path)
{
    BorrowedFString arg(path);
    UBioSFPanel_execGetVariableInt_Parms p{};
    p.sPath = arg.value;
    return Call(panel, "Function Engine.BioSFPanel.GetVariableInt", &p) ? p.ReturnValue : 0;
}

bool FlashBool(void* panel, const std::string& path)
{
    BorrowedFString arg(path);
    UBioSFPanel_execGetVariableBool_Parms p{};
    p.sPath = arg.value;
    return Call(panel, "Function Engine.BioSFPanel.GetVariableBool", &p) && p.ReturnValue;
}

float FlashFloat(void* panel, const std::string& path)
{
    BorrowedFString arg(path);
    UBioSFPanel_execGetVariableFloat_Parms p{};
    p.sPath = arg.value;
    return Call(panel, "Function Engine.BioSFPanel.GetVariableFloat", &p) ? p.ReturnValue : 0.0f;
}

void FlashSetBool(void* panel, const std::string& path, bool value)
{
    BorrowedFString arg(path);
    UBioSFPanel_execSetVariableBool_Parms p{};
    p.sPath = arg.value;
    p.bVar = value ? 1 : 0;
    Call(panel, "Function Engine.BioSFPanel.SetVariableBool", &p);
}

void FlashSetFloat(void* panel, const std::string& path, float value)
{
    BorrowedFString arg(path);
    UBioSFPanel_execSetVariableFloat_Parms p{};
    p.sPath = arg.value;
    p.fVar = value;
    Call(panel, "Function Engine.BioSFPanel.SetVariableFloat", &p);
}

void FlashSetString(void* panel, const std::string& path, const std::string& value)
{
    BorrowedFString arg(path);
    BorrowedFString val(value);
    UBioSFPanel_execSetVariableString_Parms p{};
    p.sPath = arg.value;
    p.sVar = val.value;
    Call(panel, "Function Engine.BioSFPanel.SetVariableString", &p);
}

void FlashInvoke(void* panel, const std::string& method)
{
    BorrowedFString arg(method);
    UBioSFPanel_execInvokeMethod_Parms p{};
    p.sMethodName = arg.value;
    Call(panel, "Function Engine.BioSFPanel.InvokeMethod", &p);
}

void FlashInvokeInts(void* panel, const std::string& method, std::initializer_list<int> args)
{
    // The native only reads the array (const out): it may live on our stack. sVar stays empty.
    std::vector<FASParams> params(args.size());
    size_t i = 0;
    for (int v : args) {
        params[i].nVar = v;
        params[i].Type = 0;  // ASParam_Integer
        i++;
    }
    BorrowedFString name(method);
    UBioSFPanel_execInvokeMethodArgs_Parms p{};
    p.sMethodName = name.value;
    p.lstArguments.Data = params.data();
    p.lstArguments.Count = static_cast<int>(params.size());
    p.lstArguments.Max = p.lstArguments.Count;
    Call(panel, "Function Engine.BioSFPanel.InvokeMethodArgs", &p);
    p.lstArguments.Data = nullptr;  // ours, not the game's: never freed through GMalloc
    p.lstArguments.Count = p.lstArguments.Max = 0;
}

// ---- subtitles ----

SubtitleInfo CurrentSubtitle()
{
    SubtitleInfo info;
    // The manager is the viewport client's MassEffectGuiManager; it holds the session's world
    // info and drops it in GameSessionEnded, so the pointer is current or null, never stale.
    if (!gManager || !gManager->IsA(UMassEffectGuiManager::StaticClass()))
        return info;
    ABioWorldInfo* world = static_cast<UMassEffectGuiManager*>(gManager)->oBioWorldInfo;
    if (!world)
        return info;
    UBioSubtitles* subtitles = world->m_Subtitles;
    if (!subtitles)
        return info;
    info.available = true;
    const FString& s = subtitles->m_sSubtitle;
    if (s.Data && s.Count > 1) {
        // Wrapped lines carry breaks; collapse every whitespace run to one space for speech.
        for (char c : Narrow(s.Data, s.Count - 1)) {
            const bool ws = c == ' ' || c == '\r' || c == '\n' || c == '\t';
            if (ws && (info.text.empty() || info.text.back() == ' '))
                continue;
            info.text.push_back(ws ? ' ' : c);
        }
        if (!info.text.empty() && info.text.back() == ' ')
            info.text.pop_back();
    }
    info.renderMode = subtitles->m_CurrentRenderMode;
    info.alert = subtitles->m_bAlert;
    return info;
}

// ---- conversation ----

ConversationInfo Conversation()
{
    ConversationInfo info;
    PanelInfo panel = FindPanelByHandler("BioSFHandler_Conversation");
    if (!panel.panel)
        return info;
    info.panel = panel.panel;
    info.handler = panel.handler;
    info.live = panel.visible && !panel.inputDisabled;
    // Runs every frame: walk the modal stack directly (no per-panel Describe, no name strings).
    bool covered = false;
    if (gManager)
        for (int i = 0; i < gManager->m_lstModalStack.Count; i++) {
            UBioSFPanel* other = gManager->m_lstModalStack.Data[i];
            if (other && other != panel.panel && other->IsVisible && !other->bToBeRemoved)
                covered = true;
        }
    info.focused = panel.focus || !covered;
    if (auto* handler = static_cast<UBioSFHandler_Conversation*>(panel.handler))
        info.investigateMenu = handler->m_bDisplayInvestigateSubMenu;
    return info;
}

void ConversationAim(void* handlerPtr, int slot)
{
    auto* handler = static_cast<UBioSFHandler_Conversation*>(handlerPtr);
    if (!handler || slot < 0 || slot >= 6)
        return;
    // Flash's setArrowPosition maps degrees to slots: 0 = 330..30, 5 = 30..90, 4 = 90..150,
    // 3 = 150..210, 2 = 210..270, 1 = 270..330. Aim at each sector's centre.
    static constexpr float kCentreDegrees[6] = {0.f, 300.f, 240.f, 180.f, 120.f, 60.f};
    const float radians = kCentreDegrees[slot] * 3.14159265f / 180.f;
    handler->vMouseInput.X = std::cos(radians);
    handler->vMouseInput.Y = std::sin(radians);
    handler->vMouseInput.Z = 0.f;
}

void ConversationSelect(void* handler)
{
    unsigned char none[8]{};
    Call(handler, "Function SFXGame.BioSFHandler_Conversation.SelectConversationSegment", none);
}

// ---- pause menu ----

void BrowserWheelAim(void* handlerPtr, int degrees)
{
    auto* handler = static_cast<UBioSFHandler_BrowserWheel*>(handlerPtr);
    if (!handler)
        return;
    // Update: angle = Rotator(vInput).Yaw in degrees = atan2(Y, X).
    const float radians = static_cast<float>(degrees) * 3.14159265f / 180.f;
    handler->vInput.X = std::cos(radians);
    handler->vInput.Y = std::sin(radians);
    handler->vInput.Z = 0.f;
}

// ---- inventory ----

bool InventoryMarkJunk(bool upgrades, int index, bool junk)
{
    if (!upgrades) {
        PanelInfo p = FindPanelByHandler("BioSFHandler_PCInventory");
        if (!p.handler)
            return false;
        UBioSFHandler_Inventory_execMarkItemAsJunk_Parms mark{};
        mark.Index = index;
        mark.val = junk ? 1 : 0;
        if (!Call(p.handler, "Function SFXGame.BioSFHandler_Inventory.MarkItemAsJunk", &mark))
            return false;
        UBioSFHandler_Inventory_execPopulateForCharacter_Parms refresh{}; // NeedRefresh false: keep the cursor
        return Call(p.handler, "Function SFXGame.BioSFHandler_Inventory.PopulateForCharacter", &refresh);
    }
    PanelInfo p = FindPanelByHandler("BioSFHandler_XMods");
    if (!p.handler)
        return false;
    UBioSFHandler_XMods_execMarkModAsJunk_Parms mark{};
    mark.Index = index;
    mark.val = junk ? 1 : 0;
    if (!Call(p.handler, "Function SFXGame.BioSFHandler_XMods.MarkModAsJunk", &mark))
        return false;
    UBioSFHandler_XMods_execPopulateItemList_Parms refresh{};
    return Call(p.handler, "Function SFXGame.BioSFHandler_XMods.PopulateItemList", &refresh);
}

// ---- script ----

bool CallHandleEvent(void* handler, const char* function, int command)
{
    // Same layout for every BioSFHandler subclass's HandleEvent: byte, then the (out) argument
    // array at 0x4. The locals after it live in the frame ProcessEvent allocates, not here.
#pragma pack(push, 4)
    struct {
        unsigned char nCommand;
        TArray<FString> lstArguments;
    } p{};
#pragma pack(pop)
    static_assert(offsetof(decltype(p), lstArguments) == 0x4);
    p.nCommand = static_cast<unsigned char>(command);
    bool ok = Call(handler, function, &p);
    for (int i = 0; i < p.lstArguments.Count; i++)
        TakeFString(p.lstArguments.Data[i]);
    if (p.lstArguments.Data)
        GMalloc.Free(p.lstArguments.Data);
    LOG_INFO("GameUI: %s(%d) on %p -> %s", function, command, handler, ok ? "called" : "FAILED");
    return ok;
}

std::string StringRef(int id)
{
    // BioSPGame.GetSimpleString is a static native: the class default object serves as context.
    static ABioSPGame* sCDO = nullptr;
    if (!sCDO)
        sCDO = UObject::FindObject<ABioSPGame>(const_cast<char*>("BioSPGame SFXGame.Default__BioSPGame"));
    if (!sCDO || id <= 0)
        return {};
    ABioSPGame_execGetSimpleString_Parms p{};
    p.StrRef = id;
    if (!Call(sCDO, "Function SFXGame.BioSPGame.GetSimpleString", &p))
        return {};
    return TakeFString(p.ReturnValue);
}

std::string ResolveLabel(const std::string& text)
{
    if (text.size() > 1 && text[0] == '$' && text.find_first_not_of("0123456789", 1) == std::string::npos) {
        std::string resolved = StringRef(std::atoi(text.c_str() + 1));
        if (!resolved.empty())
            return resolved;
    }
    return text;
}

} // namespace GameUI
