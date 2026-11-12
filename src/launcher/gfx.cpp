#include "launcher/gfx.h"

#include <windows.h>

#include <cstdio>
#include <cstring>

namespace Gfx {

namespace {

// GFxMovie vtable slots (GFx 3.3). Verified against the launcher binary: slot 12 is CreateStringW
// (the Localize handler fills its return value with it), 16 SetVariable, 17 GetVariable, 23 Invoke
// (the launcher's own movie wrapper forwards to it).
constexpr int kSlotGetVariable = 17;
constexpr int kSlotInvoke = 23;

// GFxValue::ObjectInterface::ObjectRelease(GFxValue*, void* pdata), non-virtual.
constexpr uintptr_t kRvaObjectRelease = 0x41b9e0;

using tObjectRelease = void (*)(void* iface, Value* value, void* data);
using tGetVariable = bool (*)(void* view, Value* out, const char* path);
using tInvoke = bool (*)(void* view, const char* path, Value* result, const Value* args, unsigned argc);

tObjectRelease sObjectRelease = nullptr;

template <typename Fn>
Fn Slot(void* view, int slot) {
    return reinterpret_cast<Fn>((*reinterpret_cast<void***>(view))[slot]);
}

std::string Narrow(const wchar_t* w) {
    if (!w || !*w) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

} // namespace

bool Init(uintptr_t imageBase) {
    sObjectRelease = reinterpret_cast<tObjectRelease>(imageBase + kRvaObjectRelease);
    return true;
}

Value::~Value() {
    if ((type & ManagedBit) && objectInterface && sObjectRelease)
        sObjectRelease(objectInterface, this, value.data);
}

std::string Value::ToString() const {
    switch (Kind()) {
    case String: {
        const char* s = (type & ManagedBit) ? (value.stringManaged ? *value.stringManaged : nullptr) : value.string;
        return s ? s : "";
    }
    case StringW:
        return Narrow(value.stringW);
    case Number: {
        char buf[32];
        snprintf(buf, sizeof buf, "%g", value.number);
        return buf;
    }
    case Boolean:
        return value.boolean ? "true" : "false";
    default:
        return {};
    }
}

bool Value::ToBool() const {
    switch (Kind()) {
    case Boolean: return value.boolean;
    case Number: return value.number != 0;
    case String:
    case StringW: return !ToString().empty();
    case Object:
    case Array:
    case DisplayObject: return true;
    default: return false;
    }
}

double Value::ToNumber(double fallback) const {
    switch (Kind()) {
    case Number: return value.number;
    case Boolean: return value.boolean ? 1 : 0;
    default: return fallback;
    }
}

bool Movie::Get(Value& out, const char* path) const {
    if (!view_) return false;
    return Slot<tGetVariable>(view_, kSlotGetVariable)(view_, &out, path);
}

std::string Movie::GetString(const char* path) const {
    Value v;
    return Get(v, path) ? v.ToString() : std::string{};
}

bool Movie::GetBool(const char* path) const {
    Value v;
    return Get(v, path) && v.ToBool();
}

double Movie::GetNumber(const char* path, double fallback) const {
    Value v;
    return Get(v, path) ? v.ToNumber(fallback) : fallback;
}

bool Movie::IsDefined(const char* path) const {
    Value v;
    return Get(v, path) && !v.IsUndefined();
}

bool Movie::Invoke(const char* path, Value* result, const Value* args, unsigned argc) const {
    if (!view_) return false;
    return Slot<tInvoke>(view_, kSlotInvoke)(view_, path, result, args, argc);
}

std::string PlainText(const std::string& html) {
    std::string out;
    out.reserve(html.size());
    bool inTag = false;
    for (size_t i = 0; i < html.size(); ++i) {
        char c = html[i];
        if (inTag) {
            if (c == '>') inTag = false;
            continue;
        }
        if (c == '<') {
            // <br> and </p> end a line; everything else just disappears.
            if (html.compare(i, 3, "<br") == 0 || html.compare(i, 4, "</p>") == 0 ||
                html.compare(i, 3, "<BR") == 0 || html.compare(i, 4, "</P>") == 0)
                out += '\n';
            inTag = true;
            continue;
        }
        if (c == '&') {
            static const struct { const char* ent; char ch; } kEnt[] = {
                {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}, {"&nbsp;", ' '}};
            bool matched = false;
            for (auto& e : kEnt) {
                size_t n = strlen(e.ent);
                if (html.compare(i, n, e.ent) == 0) {
                    out += e.ch;
                    i += n - 1;
                    matched = true;
                    break;
                }
            }
            if (matched) continue;
        }
        if (c == '\r') c = '\n';
        out += c;
    }
    // Collapse runs of spaces/tabs, keep single newlines, trim.
    std::string clean;
    clean.reserve(out.size());
    for (char c : out) {
        bool space = c == ' ' || c == '\t';
        if (space && (clean.empty() || clean.back() == ' ' || clean.back() == '\n')) continue;
        if (c == '\n') {
            while (!clean.empty() && clean.back() == ' ') clean.pop_back();
            if (clean.empty() || (clean.size() >= 2 && clean[clean.size() - 1] == '\n' && clean[clean.size() - 2] == '\n'))
                continue;
        }
        clean += space ? ' ' : c;
    }
    while (!clean.empty() && (clean.back() == ' ' || clean.back() == '\n')) clean.pop_back();
    return clean;
}

} // namespace Gfx
