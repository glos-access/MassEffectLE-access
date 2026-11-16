// Fields — engine object fields read at the RUNNING GAME's offsets. Included by plugin.cpp ONLY,
// after game_ui_impl.inl.
//
// The SDK's compiled layout is not trustworthy: its generator packs everything with pack(4) and
// loses the 16-byte alignment of FQuat-holding structs, so ASVehicle::VState compiles 12 bytes
// short and every later vehicle field moved (2026-11-14 crash: vehicle->m_oBehavior read halves of
// two pointers). A full audit (`just sdk-audit`) finds ~600 such fields across the SDK, mostly
// in *_Parms structs. Mods can in principle change script classes too.
//
// So for a field of an engine object, prefer
//     FIELD_GET(obj, ASVehicle, ForwardVel)      // value, or T{} if the game has no such field
//     FIELD_PTR(obj, ASVehicle, ForwardVel)      // pointer for writes, or nullptr
//     FIELD_BOOL(obj, ASVehicle, bIsInverted)    // bitfield bools, by the property's own BitMask
// over obj->ForwardVel. Each call site resolves its field once, by name, from the object's live
// class (UProperty::Offset); the SDK type supplies only the C++ type and a compile-time check
// that the member exists. A resolved offset that differs from the compiled one is logged once:
// that is an SDK layout bug the direct read would have hit.
//
// Classes (A*/U*) only: the lookup walks the object's UClass chain. GAME THREAD ONLY.

#include <type_traits>
#include <utility>

namespace Fields {

// The reflection classes the lookup itself reads are hand-written in the SDK; pin their layout
// (these offsets are the ones the reflection dump verified against the game).
static_assert(offsetof(UField, SuperField) == 0x60 && offsetof(UField, Next) == 0x68, "UField layout");
static_assert(offsetof(UStruct, Children) == 0x70, "UStruct layout");
static_assert(offsetof(UProperty, Offset) == 0x94, "UProperty layout");
static_assert(offsetof(UBoolProperty, BitMask) == 0xD0, "UBoolProperty layout");

struct Slot {
    const char* sdkClass; // the SDK type, e.g. "ASVehicle" (engine name: without the A/U prefix)
    const char* member;
    int compiled;         // offsetof in this build; -1 for bitfields
    int offset = -2;      // -2 unresolved, -1 not in the game
    uint32_t mask = 0;    // UBoolProperty::BitMask, 0 for other properties
};

namespace {

bool NameIs(UObject* o, const char* name)
{
    return o && _stricmp(o->GetName(), name) == 0; // FNames are case-insensitive
}

// The class or one of its supers is a Core property class `kind` (by name: the SDK's StaticClass()
// indices don't match the running game).
bool IsPropertyKind(UObject* o, const char* kind)
{
    for (UField* c = o ? o->Class : nullptr; c; c = static_cast<UStruct*>(c)->SuperField)
        if (NameIs(c, kind))
            return true;
    return false;
}

void Resolve(UObject* obj, Slot& s)
{
    s.offset = -1;
    const char* engineName = s.sdkClass + 1; // ASVehicle -> SVehicle, UBioSFPanel -> BioSFPanel
    UStruct* cls = obj ? obj->Class : nullptr;
    while (cls && !NameIs(cls, engineName))
        cls = static_cast<UStruct*>(cls->SuperField);
    for (UStruct* c = cls; c && s.offset < 0; c = static_cast<UStruct*>(c->SuperField)) {
        for (UField* f = c->Children; f; f = f->Next) {
            if (!NameIs(f, s.member) || !IsPropertyKind(f, "Property"))
                continue;
            s.offset = static_cast<UProperty*>(f)->Offset;
            if (IsPropertyKind(f, "BoolProperty"))
                s.mask = static_cast<UBoolProperty*>(f)->BitMask;
            break;
        }
    }
    if (s.offset < 0) {
        LOG_ERROR("Fields: %s.%s not found in the game's class%s — reads return the default", engineName,
            s.member, cls ? "" : " (object is not one)");
    } else if (s.compiled >= 0 && s.compiled != s.offset) {
        LOG_WARN("Fields: %s.%s is at 0x%x in the game but 0x%x in the SDK build — SDK layout bug, "
                 "reading the game's", engineName, s.member, s.offset, s.compiled);
    }
}

} // namespace

inline char* Address(UObject* obj, Slot& s)
{
    if (!obj)
        return nullptr;
    if (s.offset == -2)
        Resolve(obj, s);
    return s.offset < 0 ? nullptr : reinterpret_cast<char*>(obj) + s.offset;
}

template <class T>
T* Ptr(UObject* obj, Slot& s)
{
    return reinterpret_cast<T*>(Address(obj, s));
}

template <class T>
T Get(UObject* obj, Slot& s)
{
    T* p = Ptr<T>(obj, s);
    return p ? *p : T{};
}

inline bool GetBool(UObject* obj, Slot& s)
{
    char* p = Address(obj, s);
    return p && s.mask && (*reinterpret_cast<const uint32_t*>(p) & s.mask) != 0;
}

} // namespace Fields

// One Slot per call site (a function-local static inside the lambda).
#define FIELDS_SLOT_(Class, Member, compiled)                                         \
    ([]() -> ::Fields::Slot& {                                                        \
        static ::Fields::Slot slot{#Class, #Member, (compiled)};                      \
        return slot;                                                                  \
    }())
#define FIELDS_TYPE_(Class, Member) std::remove_reference_t<decltype(std::declval<Class&>().Member)>

#define FIELD_GET(obj, Class, Member)                                                 \
    ::Fields::Get<FIELDS_TYPE_(Class, Member)>(static_cast<Class*>(obj),              \
        FIELDS_SLOT_(Class, Member, static_cast<int>(offsetof(Class, Member))))
#define FIELD_PTR(obj, Class, Member)                                                 \
    ::Fields::Ptr<FIELDS_TYPE_(Class, Member)>(static_cast<Class*>(obj),              \
        FIELDS_SLOT_(Class, Member, static_cast<int>(offsetof(Class, Member))))
// Bitfield bools (offsetof cannot name them); the decltype still checks the member exists.
#define FIELD_BOOL(obj, Class, Member)                                                \
    ((void)sizeof(FIELDS_TYPE_(Class, Member)),                                       \
        ::Fields::GetBool(static_cast<Class*>(obj), FIELDS_SLOT_(Class, Member, -1)))
