#pragma once

// Minimal access to the Scaleform GFx 3.3 runtime statically linked into MassEffectLauncher.exe.
//
// No SDK headers exist for the launcher, so everything here was recovered from the binary
// (docs/surfaces/launcher.md, "Native interface"): the GFxValue layout, the GFxMovie vtable slots,
// and the managed-value release routine. All of it is only valid for the one launcher build the
// plugin verifies at attach (Launcher::IsSupportedBuild).
//
// Every call must run on the launcher's GFx thread, which is also its window thread.

#include <cstdint>
#include <string>

namespace Gfx {

// GFxValue (GFx 3.x, x64): 0x18 bytes.
struct Value {
    enum Type : uint32_t {
        Undefined = 0,
        Null = 1,
        Boolean = 2,
        Number = 3,
        String = 4,
        StringW = 5,
        Object = 6,
        Array = 7,
        DisplayObject = 8,
        TypeMask = 0x8f,
        ManagedBit = 0x40,
    };

    void* objectInterface = nullptr;
    uint32_t type = Undefined;
    union {
        double number;
        bool boolean;
        const char* string;
        const char** stringManaged; // points at the GASStringNode, whose first field is the chars
        const wchar_t* stringW;
        void* data;
    } value{};

    Value() = default;
    explicit Value(double n) : type(Number) { value.number = n; }
    explicit Value(const char* s) : type(String) { value.string = s; }
    ~Value();
    Value(const Value&) = delete;
    Value& operator=(const Value&) = delete;

    uint32_t Kind() const { return type & TypeMask & ~ManagedBit; }
    bool IsUndefined() const { return Kind() == Undefined || Kind() == Null; }

    // UTF-8 text of a string value; numbers and booleans are formatted; anything else is "".
    std::string ToString() const;
    bool ToBool() const;
    double ToNumber(double fallback = 0) const;
};
static_assert(sizeof(Value) == 0x18);

// A GFxMovieView*. Paths are ActionScript paths, e.g. "_root.theScreen.selectedIndex".
class Movie {
public:
    explicit Movie(void* view = nullptr) : view_(view) {}
    void* Raw() const { return view_; }
    explicit operator bool() const { return view_ != nullptr; }

    bool Get(Value& out, const char* path) const;
    std::string GetString(const char* path) const;
    bool GetBool(const char* path) const;
    double GetNumber(const char* path, double fallback = 0) const;
    bool IsDefined(const char* path) const;

    // Calls an AS function by path; `this` is the object the path resolves through.
    bool Invoke(const char* path, Value* result = nullptr, const Value* args = nullptr, unsigned argc = 0) const;

private:
    void* view_;
};

// Resolves the runtime addresses. False if the build does not match (nothing may be called then).
bool Init(uintptr_t imageBase);

// Strips Flash htmlText markup (<img ...>, <font>, <br>) and collapses whitespace.
std::string PlainText(const std::string& html);

} // namespace Gfx
