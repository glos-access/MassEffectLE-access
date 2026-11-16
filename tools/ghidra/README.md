# Ghidra: the engine's own reflection, imported

`MassEffect1.exe` ships no symbols, but Unreal Engine 3 describes its own code at runtime: every
`UFunction` (`Func` = the native's machine code), every `UClass` and `UScriptStruct` with its fields'
offsets and types. The dev server dumps that from the live game, and `Le1ReflectionApply.java`
writes it into the Ghidra database (`/MassEffect1.exe` in the project, the decrypted memory dump
`reference/extracted/game/dump/MassEffect1_mem.exe`, image base 0x140000000).

## Refresh

1. `just arm`, start the game, and get into a level, so that the classes' vftables come from live instances.
2. Dump:
   ```
   curl "http://127.0.0.1:8775/reflect?out=C:/modding/MassEffectLE-access/reference/ghidra"
   ```
   This writes `natives.tsv` and `types.tsv` (formats in `src/engine/game/reflection_dump_impl.inl`).
3. Copy `Le1ReflectionApply.java` to `%USERPROFILE%\ghidra_scripts\` and run it on `/MassEffect1.exe`.
   You can use the Script Manager or the Ghidra MCP `run_script`. Arguments, all optional:
   `in=<dir>`, `types=false`, `natives=false`.

The script is safe to re-run. Functions are renamed only while they still carry a default `FUN_`
name, and data types are replaced in place.

## What you get

- **`/UE3` data types.** Every class (A/U prefix, as in the SDK) and struct (F), sized from the
  engine, with the super class embedded as `super` and each reflected field at its real offset.
  - Gaps are native-only C++ members.
  - Bitfield bools share one `uint` whose comment lists `name=mask`.
  - Plus `FName`, `FString`, `FFrame` and `TArray_<element>`.
- **Native functions.** Every one is named `<Class>::exec<Name>`, with the signature
  `(<Class>* this, FFrame* Stack, void* Result)` and a plate comment giving the UnrealScript
  declaration.
  - An exec thunk pops its parameters off `Stack` through `GNatives` (`DAT_1416dd3c0`), then calls
    the real implementation: the last call in the body, e.g. `execSquadOrderUsePower` →
    `FUN_140c78290`.
  - Bodies shared by several natives (empty stubs) get a plate comment listing them all.
- **Engine entry points.** `UObject::ProcessEvent` (0x14012dd20) and `UObject::ProcessInternal`
  (0x14012e060), plus `<Class>::vftable` labels.
- **C++ calls to script events.** An `event*` thunk looks like
  `vtbl[+0x250](this, FindFunctionChecked(FName(DAT_...)), &parms, 0)`. That is ProcessEvent on a
  named script function, so the mod's ProcessEvent hook sees it (e.g. `GetPlayerViewPoint` in
  `FUN_1403070f0`).

## Findings made with it

- **A queued power's target** is fixed when the power is queued, not when the command mode
  closes. `SquadOrderUsePower`'s implementation (0x140c78290) reads `GetPlayerViewPoint`, traces
  along the view to the power's range, and records an attack order on the actor hit, or a
  location order on the spot. See `src/le1/game/command_impl.inl`.
