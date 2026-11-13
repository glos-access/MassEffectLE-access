// Reflection dump for static analysis (dev builds): everything the engine knows about its own
// code and data, written as plain TSV for the Ghidra import scripts (tools/ghidra/). Included by
// plugin.cpp ONLY, inside the LE1ACCESS_DEVSERVER section, after dev_host_impl.inl.
//
// natives.tsv  one line per native UFunction:
//              rva  flags(hex)  iNative  Class.Function  UnrealScript declaration
//              (rva = UFunction::Func - the exe's base: the exec thunk `void exec(UObject* this,
//              FFrame& Stack, void* Result)`.)
// types.tsv    every UClass and UScriptStruct with its reflected fields:
//              T  class|struct  Name  SuperName  size  vtableRva(-)  outer
//              F  name  offset  size  type          (type: int, float, byte, bool:<mask hex>,
//              name, str, obj:<Class>, class:<Class>, struct:<Struct>, array:<inner type>,
//              delegate, iface:<Class>, map, unknown:<PropertyClass>)
// Gaps between reflected fields are native-only members (C++ side): the importer leaves them
// undefined.
//
// GAME THREAD (reads GObjects while nothing else mutates it).

#ifdef LE1ACCESS_DEVSERVER

#include <cstdio>
#include <unordered_map>

namespace DevHost {

namespace {

// UObject::GetName returns ONE shared static buffer: copy it at once, and never use it as an
// operand beside another call that may name something (operand evaluation order is free).
std::string NameOf(UObject* o)
{
    return o ? std::string(o->GetName()) : std::string("?");
}

std::string ClassName(UObject* o)
{
    return o && o->Class ? NameOf(o->Class) : std::string("?");
}

bool DerivesFrom(UStruct* s, const char* name)
{
    for (UStruct* c = s; c; c = static_cast<UStruct*>(c->SuperField))
        if (NameOf(c) == name)
            return true;
    return false;
}

// The SDK's spelling: classes A (actors) or U, structs F.
std::string TypeName(UStruct* s)
{
    if (!s)
        return "void";
    const std::string name = NameOf(s);
    if (s->IsA(UClass::StaticClass())) {
        const bool actor = DerivesFrom(s, "Actor");
        return (actor ? "A" : "U") + name;
    }
    return "F" + name;
}

std::string PropType(UProperty* p)
{
    const std::string k = ClassName(p);
    char buf[64];
    if (k == "IntProperty") return "int";
    if (k == "FloatProperty") return "float";
    if (k == "ByteProperty") return "byte";
    if (k == "NameProperty") return "name";
    if (k == "StrProperty") return "str";
    if (k == "DelegateProperty") return "delegate";
    if (k == "MapProperty") return "map";
    if (k == "BoolProperty") {
        snprintf(buf, sizeof(buf), "bool:%x", static_cast<UBoolProperty*>(p)->BitMask);
        return buf;
    }
    if (k == "ClassProperty") return "class:" + TypeName(static_cast<UObjectProperty*>(p)->PropertyClass);
    if (k == "ObjectProperty" || k == "ComponentProperty")
        return "obj:" + TypeName(static_cast<UObjectProperty*>(p)->PropertyClass);
    if (k == "InterfaceProperty") return "iface:" + TypeName(static_cast<UObjectProperty*>(p)->PropertyClass);
    if (k == "StructProperty") return "struct:" + TypeName(static_cast<UStructProperty*>(p)->Struct);
    if (k == "ArrayProperty") {
        UProperty* inner = static_cast<UArrayProperty*>(p)->Inner;
        return "array:" + (inner ? PropType(inner) : std::string("?"));
    }
    return "unknown:" + k;
}

// "native final function bool IsHostile(Pawn Other)" style, from the parameter properties.
std::string Declaration(UFunction* f)
{
    constexpr unsigned long long kParm = 0x80, kOut = 0x100, kReturn = 0x400, kOptional = 0x10;
    std::string ret = "void", args;
    for (UField* c = f->Children; c; c = c->Next) {
        if (!c->IsA(UProperty::StaticClass()))
            continue;
        auto* p = static_cast<UProperty*>(c);
        if (!(p->PropertyFlags & kParm))
            continue;
        if (p->PropertyFlags & kReturn) {
            ret = PropType(p);
            continue;
        }
        if (!args.empty())
            args += ", ";
        if (p->PropertyFlags & kOptional)
            args += "optional ";
        if (p->PropertyFlags & kOut)
            args += "out ";
        const std::string type = PropType(p), pname = NameOf(p);
        args += type + " " + pname;
    }
    const std::string fname = NameOf(f);
    return ret + " " + fname + "(" + args + ")";
}

} // namespace

std::string DumpReflection(const std::string& dir)
{
    TArray<UObject*>* objs = UObject::GObjObjects();
    if (!objs)
        return "no GObjects\n";
    const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const uintptr_t end = base + nt->OptionalHeader.SizeOfImage;
    auto rva = [&](void* p) -> long long {
        const auto a = reinterpret_cast<uintptr_t>(p);
        return a >= base && a < end ? static_cast<long long>(a - base) : -1;
    };

    // A vtable per class, from its first live instance (its default object counts).
    std::unordered_map<UClass*, void*> vtables;
    for (int i = 0; i < objs->Count; i++)
        if (UObject* o = objs->Data[i]; o && o->Class && !vtables.count(o->Class))
            vtables[o->Class] = *reinterpret_cast<void**>(o);

    FILE* nat = fopen((dir + "/natives.tsv").c_str(), "wb");
    FILE* typ = fopen((dir + "/types.tsv").c_str(), "wb");
    if (!nat || !typ) {
        if (nat) fclose(nat);
        if (typ) fclose(typ);
        return "cannot write to " + dir + "\n";
    }
    fprintf(nat, "# rva\tflags\tiNative\tname\tdeclaration\n");
    int natives = 0, classes = 0, structs = 0, fields = 0;
    constexpr DWORD kFuncNative = 0x400;
    for (int i = 0; i < objs->Count; i++) {
        UObject* o = objs->Data[i];
        if (!o || !o->Class)
            continue;
        if (o->IsA(UFunction::StaticClass())) {
            auto* f = static_cast<UFunction*>(o);
            if (!(f->FunctionFlags & kFuncNative) || !f->Func || rva(f->Func) < 0)
                continue;
            const std::string owner = NameOf(f->Outer), fname = NameOf(f), decl = Declaration(f);
            fprintf(nat, "%llx\t%08lx\t%d\t%s.%s\t%s\n", rva(f->Func), static_cast<unsigned long>(f->FunctionFlags),
                    f->iNative, owner.c_str(), fname.c_str(), decl.c_str());
            natives++;
            continue;
        }
        const bool isClass = o->IsA(UClass::StaticClass());
        const bool isStruct = !isClass && o->IsA(UScriptStruct::StaticClass());
        if (!isClass && !isStruct)
            continue;
        auto* s = static_cast<UStruct*>(o);
        auto* super = static_cast<UStruct*>(s->SuperField);
        long long vt = -1;
        if (isClass)
            if (auto it = vtables.find(static_cast<UClass*>(o)); it != vtables.end())
                vt = rva(it->second);
        const std::string name = TypeName(s);
        const std::string superName = super ? TypeName(super) : "-";
        const std::string outer = s->Outer ? NameOf(s->Outer) : "-";
        if (vt >= 0)
            fprintf(typ, "T\t%s\t%s\t%s\t%d\t%llx\t%s\n", isClass ? "class" : "struct", name.c_str(),
                    superName.c_str(), s->PropertySize, vt, outer.c_str());
        else
            fprintf(typ, "T\t%s\t%s\t%s\t%d\t-\t%s\n", isClass ? "class" : "struct", name.c_str(), superName.c_str(),
                    s->PropertySize, outer.c_str());
        (isClass ? classes : structs)++;
        // Only this struct's own fields (its super's come with the super's line).
        for (UField* c = s->Children; c; c = c->Next) {
            if (!c->IsA(UProperty::StaticClass()))
                continue;
            auto* p = static_cast<UProperty*>(c);
            const std::string pname = NameOf(p), type = PropType(p);
            fprintf(typ, "F\t%s\t%d\t%d\t%s\n", pname.c_str(), p->Offset, p->ElementSize * p->ArrayDim, type.c_str());
            fields++;
        }
    }
    fclose(nat);
    fclose(typ);
    char out[256];
    snprintf(out, sizeof(out), "wrote %d natives, %d classes, %d structs, %d fields to %s (exe base %p)\n", natives,
             classes, structs, fields, dir.c_str(), reinterpret_cast<void*>(base));
    return out;
}

} // namespace DevHost

#endif // LE1ACCESS_DEVSERVER
