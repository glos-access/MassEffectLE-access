//Imports the LE1 engine's own reflection (dumped from the live game by the LE1Access dev server, /reflect) into MassEffect1.exe: every native UnrealScript function named Class::execName with its signature, every UClass/UScriptStruct as a data type with its reflected fields, class vftables labelled.
//@category LE1Access

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.data.*;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Parameter;
import ghidra.program.model.listing.ParameterImpl;
import ghidra.program.model.listing.Function.FunctionUpdateType;
import ghidra.program.model.symbol.Namespace;
import ghidra.program.model.symbol.SourceType;
import ghidra.program.model.symbol.Symbol;
import ghidra.program.model.symbol.SymbolTable;

/**
 * Input (tools/ghidra/README.md): the folder holding natives.tsv and types.tsv from
 * `curl "http://127.0.0.1:8775/reflect?out=<dir>"` against an armed game.
 *
 * Args (key=value, all optional):
 *   in=<dir>          default C:/modding/MassEffectLE-access/reference/ghidra
 *   types=true|false  create the /UE3 data types (default true)
 *   natives=true|false name the native exec functions (default true)
 *
 * Safe to re-run: functions are renamed only while they still carry a default name (FUN_...),
 * so hand-made names are never overwritten; data types are replaced in place.
 *
 * What a native looks like: `void exec<Name>(UObject* this, FFrame& Stack, void* Result)`; its
 * parameters come off the script stack through Stack (P_GET_* -> FFrame::Step), the declaration
 * in the plate comment says which.
 */
public class Le1ReflectionApply extends GhidraScript {

    private static final CategoryPath CAT = new CategoryPath("/UE3");
    // Engine entry points the LEASIMods patterns find (RVAs in the Steam LE1 build of 2026-11).
    private static final long RVA_PROCESS_EVENT = 0x12dd20L;
    private static final long RVA_PROCESS_INTERNAL = 0x12e060L;

    private DataTypeManager dtm;
    private SymbolTable symbols;
    private Address base;

    private static class TypeDef {
        String kind, name, superName, outer;
        int size;
        long vtable = -1;
        List<String[]> fields = new ArrayList<>();  // name, offset, size, type
    }

    private final Map<String, TypeDef> types = new LinkedHashMap<>();
    private final Map<String, Structure> structs = new HashMap<>();
    private DataType fname, fstring, frame;

    @Override
    protected void run() throws Exception {
        Map<String, String> args = new HashMap<>();
        for (String a : getScriptArgs()) {
            int eq = a.indexOf('=');
            if (eq > 0)
                args.put(a.substring(0, eq), a.substring(eq + 1));
        }
        File in = new File(args.getOrDefault("in", "C:/modding/MassEffectLE-access/reference/ghidra"));
        dtm = currentProgram.getDataTypeManager();
        symbols = currentProgram.getSymbolTable();
        base = currentProgram.getImageBase();

        makeCoreTypes();
        if (!"false".equals(args.get("types"))) {
            readTypes(new File(in, "types.tsv"));
            buildTypes();
        }
        labelEngine();
        if (!"false".equals(args.get("natives")))
            applyNatives(new File(in, "natives.tsv"));
    }

    // ---- core engine types the reflection does not describe ----

    private void makeCoreTypes() {
        StructureDataType n = new StructureDataType(CAT, "FName", 0, dtm);
        n.add(IntegerDataType.dataType, 4, "Offset", "name table entry");
        n.add(IntegerDataType.dataType, 4, "Number", null);
        fname = dtm.addDataType(n, DataTypeConflictHandler.REPLACE_HANDLER);

        StructureDataType s = new StructureDataType(CAT, "FString", 0, dtm);
        s.add(new PointerDataType(WideCharDataType.dataType, 8, dtm), 8, "Data", null);
        s.add(IntegerDataType.dataType, 4, "Count", "characters including the terminator");
        s.add(IntegerDataType.dataType, 4, "Max", null);
        fstring = dtm.addDataType(s, DataTypeConflictHandler.REPLACE_HANDLER);

        // Script execution frame (Shared-ASI/ME3Tweaks/Utilities.h, #pragma pack(4)).
        StructureDataType f = new StructureDataType(CAT, "FFrame", 0x44, dtm);
        Pointer vp = new PointerDataType(VoidDataType.dataType, 8, dtm);
        f.replaceAtOffset(0x00, vp, 8, "vtable", "FOutputDevice");
        f.replaceAtOffset(0x14, vp, 8, "Node", "UStruct*: the function running");
        f.replaceAtOffset(0x1c, vp, 8, "Object", "UObject*: its context");
        f.replaceAtOffset(0x24, new PointerDataType(ByteDataType.dataType, 8, dtm), 8, "Code", "bytecode cursor");
        f.replaceAtOffset(0x2c, new PointerDataType(ByteDataType.dataType, 8, dtm), 8, "Locals", "parameters, then locals");
        f.replaceAtOffset(0x34, vp, 8, "PreviousFrame", null);
        f.replaceAtOffset(0x3c, vp, 8, "OutParms", null);
        frame = dtm.addDataType(f, DataTypeConflictHandler.REPLACE_HANDLER);
    }

    // ---- types.tsv ----

    private void readTypes(File f) throws Exception {
        TypeDef cur = null;
        Set<String> seen = new HashSet<>();
        for (String line : Files.readAllLines(f.toPath(), StandardCharsets.UTF_8)) {
            String[] c = line.split("\t", -1);
            if (c[0].equals("T") && c.length >= 7) {
                cur = new TypeDef();
                cur.kind = c[1];
                cur.name = c[2];
                cur.superName = c[3];
                cur.size = Integer.parseInt(c[4]);
                cur.vtable = c[5].equals("-") ? -1 : Long.parseLong(c[5], 16);
                cur.outer = c[6];
                if (!seen.add(cur.name))
                    cur.name = cur.name + "_" + cur.outer;  // e.g. two FCheckpointRecord structs
                if (cur.name.contains("<"))
                    cur.name = cur.name.replaceAll("[^A-Za-z0-9_]", "_");
                types.put(cur.name, cur);
            } else if (c[0].equals("F") && cur != null && c.length >= 5) {
                cur.fields.add(new String[] {c[1], c[2], c[3], c[4]});
            }
        }
        println("types.tsv: " + types.size() + " types");
    }

    private Structure placeholder(String name) {
        Structure s = structs.get(name);
        if (s != null)
            return s;
        TypeDef t = types.get(name);
        int size = t != null ? Math.max(t.size, 1) : 1;
        StructureDataType sd = new StructureDataType(CAT, name, size, dtm);
        s = (Structure) dtm.addDataType(sd, DataTypeConflictHandler.REPLACE_HANDLER);
        structs.put(name, s);
        return s;
    }

    private DataType typeOf(String t, int size) {
        if (t.equals("int")) return IntegerDataType.dataType;
        if (t.equals("float")) return FloatDataType.dataType;
        if (t.equals("byte")) return ByteDataType.dataType;
        if (t.equals("name")) return fname;
        if (t.equals("str")) return fstring;
        if (t.startsWith("bool:")) return UnsignedIntegerDataType.dataType;
        if (t.startsWith("obj:") || t.startsWith("class:") || t.startsWith("iface:")) {
            String target = t.substring(t.indexOf(':') + 1);
            DataType pointee = types.containsKey(target) ? placeholder(target) : VoidDataType.dataType;
            return new PointerDataType(pointee, 8, dtm);
        }
        if (t.startsWith("struct:")) {
            String target = t.substring(7);
            if (types.containsKey(target))
                return placeholder(target);
        }
        if (t.startsWith("array:") && size == 16) {
            String inner = t.substring(6);
            String nm = "TArray_" + inner.replaceAll("[^A-Za-z0-9_]", "_");
            DataType existing = dtm.getDataType(CAT, nm);
            if (existing != null)
                return existing;
            StructureDataType a = new StructureDataType(CAT, nm, 0, dtm);
            DataType elem = typeOf(inner, 0);
            a.add(new PointerDataType(elem == null ? VoidDataType.dataType : elem, 8, dtm), 8, "Data", inner);
            a.add(IntegerDataType.dataType, 4, "Count", null);
            a.add(IntegerDataType.dataType, 4, "Max", null);
            return dtm.addDataType(a, DataTypeConflictHandler.REPLACE_HANDLER);
        }
        return null;  // delegate, map, unknown: left undefined
    }

    private void buildTypes() {
        for (String name : types.keySet())
            placeholder(name);
        int placed = 0, skipped = 0;
        for (TypeDef t : types.values()) {
            monitor.setMessage("UE3 type " + t.name);
            Structure s = structs.get(t.name);
            // The super class's fields come first, as an embedded "super" member.
            TypeDef sup = types.get(t.superName);
            if (sup != null && !sup.name.equals(t.name) && sup.size > 0 && sup.size <= t.size) {
                try {
                    s.replaceAtOffset(0, structs.get(sup.name), sup.size, "super", sup.name);
                } catch (Exception e) {
                    skipped++;
                }
            }
            Map<Integer, StringBuilder> bools = new HashMap<>();
            for (String[] f : t.fields) {
                int off = Integer.parseInt(f[1]), size = Integer.parseInt(f[2]);
                String type = f[3];
                if (off < 0 || size <= 0 || off + size > t.size) {
                    skipped++;
                    continue;
                }
                if (type.startsWith("bool:")) {
                    StringBuilder sb = bools.get(off);
                    if (sb != null) {  // another bit of a word already placed
                        sb.append(", ").append(f[0]).append("=0x").append(type.substring(5));
                        DataTypeComponent c = s.getComponentAt(off);
                        if (c != null)
                            c.setComment(sb.toString());
                        continue;
                    }
                    bools.put(off, new StringBuilder(f[0] + "=0x" + type.substring(5)));
                }
                DataType dt = typeOf(type, size);
                if (dt == null || (dt.getLength() > 0 && dt.getLength() != size && !type.startsWith("bool:"))) {
                    // A fixed array (ArrayDim > 1) of a known element: an array type.
                    if (dt != null && dt.getLength() > 0 && size % dt.getLength() == 0)
                        dt = new ArrayDataType(dt, size / dt.getLength(), dt.getLength(), dtm);
                    else
                        dt = new ArrayDataType(ByteDataType.dataType, size, 1, dtm);
                }
                try {
                    String comment = type.startsWith("bool:") ? bools.get(off).toString() : type;
                    s.replaceAtOffset(off, dt, dt.getLength() > 0 ? dt.getLength() : size, f[0], comment);
                    placed++;
                } catch (Exception e) {
                    skipped++;
                }
            }
            if (t.vtable >= 0) {
                try {
                    Namespace ns = classNamespace(t.name);
                    createSymbol(ns, base.add(t.vtable), "vftable");
                } catch (Exception e) {
                    skipped++;
                }
            }
        }
        println("data types: " + structs.size() + " structures, " + placed + " fields placed, " + skipped + " skipped");
    }

    // ---- natives.tsv ----

    private void labelEngine() throws Exception {
        Namespace obj = classNamespace("UObject");
        nameFunction(base.add(RVA_PROCESS_EVENT), obj, "ProcessEvent",
            "UObject::ProcessEvent(UFunction* Function, void* Parms, void* Result): script calls from native code", true);
        nameFunction(base.add(RVA_PROCESS_INTERNAL), obj, "ProcessInternal",
            "UObject::ProcessInternal(FFrame& Stack, void* Result): runs a script function's bytecode.\n"
                + "Every non-native UFunction's Func points here.", true);
    }

    private void applyNatives(File f) throws Exception {
        List<String[]> rows = new ArrayList<>();
        Map<Long, Integer> perRva = new HashMap<>();
        for (String line : Files.readAllLines(f.toPath(), StandardCharsets.UTF_8)) {
            if (line.startsWith("#"))
                continue;
            String[] c = line.split("\t", -1);
            if (c.length < 5)
                continue;
            rows.add(c);
            perRva.merge(Long.parseLong(c[0], 16), 1, Integer::sum);
        }
        Map<Long, StringBuilder> shared = new HashMap<>();
        int named = 0, kept = 0;
        for (String[] c : rows) {
            long rva = Long.parseLong(c[0], 16);
            String full = c[3];
            int dot = full.lastIndexOf('.');
            String cls = full.substring(0, dot), fn = full.substring(dot + 1);
            String note = "UnrealScript native " + full + " (flags " + c[1] + ", iNative " + c[2] + ")\n" + c[4];
            if (rva == RVA_PROCESS_INTERNAL)
                continue;
            if (perRva.get(rva) > 1) {
                // One body serving several natives (an empty stub, or an alias): list them all.
                shared.computeIfAbsent(rva, k -> new StringBuilder("Shared by " + perRva.get(rva) + " natives:"))
                    .append("\n  ").append(full).append(": ").append(c[4]);
                continue;
            }
            String typeName = types.containsKey("A" + cls) ? "A" + cls : "U" + cls;
            if (nameFunction(base.add(rva), classNamespace(typeName), "exec" + fn, note, false)) {
                setExecSignature(getFunctionAt(base.add(rva)), typeName);
                named++;
            } else {
                kept++;
            }
        }
        for (Map.Entry<Long, StringBuilder> e : shared.entrySet()) {
            Address a = base.add(e.getKey());
            if (getFunctionAt(a) == null)
                createFunction(a, null);
            setPlateComment(a, e.getValue().toString());
        }
        println("natives: " + named + " named, " + kept + " kept their existing name, " + shared.size()
            + " shared bodies commented");
    }

    private void setExecSignature(Function fn, String cls) {
        if (fn == null)
            return;
        try {
            Structure s = structs.get(cls);
            DataType self = new PointerDataType(s != null ? s : VoidDataType.dataType, 8, dtm);
            Parameter[] ps = {
                new ParameterImpl("this", self, currentProgram),
                new ParameterImpl("Stack", new PointerDataType(frame, 8, dtm), currentProgram),
                new ParameterImpl("Result", new PointerDataType(VoidDataType.dataType, 8, dtm), currentProgram),
            };
            fn.setCallingConvention("__fastcall");
            fn.replaceParameters(FunctionUpdateType.DYNAMIC_STORAGE_ALL_PARAMS, true, SourceType.USER_DEFINED, ps);
            fn.setReturnType(VoidDataType.dataType, SourceType.USER_DEFINED);
        } catch (Exception e) {
            println("signature failed for " + fn.getName() + ": " + e.getMessage());
        }
    }

    // ---- helpers ----

    private Namespace classNamespace(String name) throws Exception {
        Namespace global = currentProgram.getGlobalNamespace();
        Namespace ns = symbols.getNamespace(name, global);
        if (ns == null)
            ns = symbols.createClass(global, name, SourceType.USER_DEFINED);
        return ns;
    }

    private void createSymbol(Namespace ns, Address a, String name) throws Exception {
        for (Symbol s : symbols.getSymbols(a))
            if (s.getName().equals(name) && s.getParentNamespace().equals(ns))
                return;
        symbols.createLabel(a, name, ns, SourceType.USER_DEFINED);
    }

    /** True when the function now carries this name (renamed, or already had it). */
    private boolean nameFunction(Address a, Namespace ns, String name, String comment, boolean force) throws Exception {
        Function f = getFunctionAt(a);
        if (f == null) {
            disassemble(a);
            f = createFunction(a, null);
        }
        if (f == null) {
            println("no function at " + a + " for " + ns.getName() + "::" + name);
            return false;
        }
        setPlateComment(a, comment);
        if (f.getName().equals(name) && f.getParentNamespace().equals(ns))
            return true;
        if (!force && f.getSymbol().getSource() != SourceType.DEFAULT && !f.getName().startsWith("FUN_"))
            return false;  // someone named it: leave it
        f.setName(name, SourceType.USER_DEFINED);
        f.setParentNamespace(ns);
        return true;
    }
}
