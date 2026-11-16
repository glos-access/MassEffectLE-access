# LE Launcher (`Game/Launcher/MassEffectLauncher.exe`)

Read by `LELAccess.asi` (`src/launcher/`), deployed to `Game/Launcher/ASI/`. Keys added by the plugin on the
main screen: O options, C credits, Escape exit (each pressed through the button's own `onPress`/`onRelease`),
R repeats the last announcement anywhere but the press-any-key screen.

Sources:
- Exe: standalone C++ app on **Scaleform GFx 3.3.90** (AS2) + D3D11, x64. Not Unreal, so none of the
  LE1 SDK applies. No native widgets, so a screen reader sees only the window title "Mass Effect Launcher".
  It has no PDB. `.text` is not encrypted; there is a small `.ooa` (EA activation) section.
- Movies: `Game/Launcher/Content/{LauncherUI,OptionsUI,EulaUI,ErrorDialog,Credits,PhotoSensitive}.swf`,
  copied to `reference/extracted/launcher/swf/` and decompiled to `reference/extracted/launcher/as/<movie>/`.
- Strings: `Content/Game.<lang>` (UTF-16 INI: `[Options]`, `[Controls]`, `[CardState]`, `[LegalIntro]`, ...).
  The movies look them up through `ExternalInterface.call("Localize", section, key)`.
- Config: `%USERPROFILE%/Documents/BioWare/Mass Effect Legendary Edition/LauncherConfig.cfg`
  (`Language=ru_RU`, `EnglishVOEnabled`, `SubtitleSize`, `LegalCompleted`, ...).

## Loading code into it

LEBinkProxy already proxies `Game/Launcher/bink2w64.dll`. It loads ASIs from `Game/Launcher/ASI/` when the
ASI declares `SPI_GAME_LEL` (see `third_party/LEBinkProxy/src/modules/asi_loader.h`). Log:
`Game/Launcher/Logs/bink2w64_proxy.log`. So a separate `LELAccess.asi` (Prism + our logging; no LEASIMods)
can run in the launcher process.

Autoboot (`-game N -autoterminate` in the Steam launch options) skips the launcher UI entirely. LEBinkProxy
then reads `LauncherConfig.cfg` itself, or `-OVERRIDELANGUAGE=` / `-Subtitles NN` from the command line.

## Movie ↔ host interface

The host calls into AS by path (strings in `.rdata`): `theScreen.ShowGameButtons`, `theScreen.SetLastSaveGame`,
`theScreen.UpdateInstallAll`, `theScreen.GameStarting`, ... The AS calls the host through `ExternalInterface.call`:
`Launch(n)`, `ResumeLastSave`, `ExitLauncher`, `ShowCredits`, `ShowEula`, `EulaAccept`/`EulaDecline`,
`InputOnIntialEngagement`, `PlaySound(name)`, `Localize(sec,key)`, `GetConfig`, `GetAvailableLanguages`,
`GetCurrentLanguage`, `UpdateLanguage`, `SetSubtitleFontSize`, `SetEnglishVOOption`, `SaveOptions`, ...

## LauncherUI (`_root.theScreen`, class `LauncherUI`)

- "Press any key" (`textAnim._visible`, text `m_strPCPressToPlay`): any key → `InputOnIntialEngagement`.
- Three game cards `gameButton1..3`; focus `selectedIndex` (0..2) / `m_focusedGame`. Left/Right (also A/D)
  → `SetCurrentGame`, which wraps around and plays `GameCardFocus`. The game names are logo images, not text.
- Card menu `Button1..3` (visible ones only), active `m_activeCardMenuItem`, label `.Text.text`
  (`CardState` Start / Resume; Install/Uninstall only on Durango). Up/Down cycles; Enter → `m_action()`
  (`LaunchGame` → `Launch(idx+1)`, `ResumeGame` → `ResumeLastSave`). The last save shown on the card comes from
  `SetLastSaveGame(gameIdx, characterName, classText, levelText)`.
- PC buttons `OptionsBtn_PC` / `CreditsBtn_PC` / `ExitBtn_PC` are **mouse only** on keyboard+mouse: their key
  cases are gamepad codes (`XInput.ButtonX`=60 options, `ButtonBack`=14 credits, `ButtonB`=59 exit). Hence the
  plugin's O / C / Escape. `ExitLauncher` asks for confirmation through the error popup.

## OptionsUI (`inSceneOptionsPanel`, class `OptionsPanel`)

- Fully keyboard-driven once open: Up/Down = row (`incrementSelectedOption`/`decrementSelectedOption`),
  Left/Right = value (`TextSlider` / `RadioGroup`), Enter or Esc = close (applies the changes + `SaveOptions`).
- Rows: Language (`OptionsElement0`, choices from `GetAvailableLanguages`/`GetPackagedLocalizationRegion`),
  Subtitle Font Size, Controller Vibration, Gameplay Feedback (telemetry), Crash Reporting, English VO.
  Each row has a description (`LanguageSelectionDesc` etc.) shown by `setDetailsText`.

## Other screens

`EulaUI` (first run, `LegalCompleted=false`: scrollable legal text, accept/decline), `PhotoSensitive`
(warning), `ErrorDialog`, `Credits`. Every one of them has to be read aloud.

## Native interface (implemented in `src/launcher/`, plugin `LELAccess.asi`)

Only one launcher build exists: PE timestamp `0x60aee701`, SizeOfImage `0xe2b000`; the plugin refuses
anything else. The on-disk `.text` is encrypted (EA OOA), so static analysis needs the in-memory image:
`reference/extracted/launcher/dump/MassEffectLauncher_mem.exe` (dumped from a running launcher, sections
rewritten raw = virtual; imported in Ghidra at base `0x140000000`). Function starts come from `.pdata`.
Most calls go through 5-byte incremental-link `jmp` thunks in `0x140253000..0x140268000`.

| What | RVA / offset | Notes |
|---|---|---|
| `ExternalInterfaceHandler::Callback` | `0x2cbb80` | `(self, GFxMovieView*, const char* method, const GFxValue* args, UInt argc)`; vtable `0x878630` slot 1 (RTTI) |
| method → handler table | built in `0x2abac0` | `std::map` at `app+0x1f8`; handlers take `(app, view, args, argc, GFxValue* ret)` |
| movie wrapper `Invoke` (host → AS) | `0x2c7ba0` | `(wrapper, path, GFxValue* result, args, argc)`; view `GPtr` at `wrapper+0x38` |
| `LauncherApp_PC*` global | `0xd530d8` | vtable `0x8789d0` (RTTI) |
| app screen state | `app+0xe4` | 2 main, 6 legal (`ShowEula`), 11 credits; also 1, 3, 4, 7, 8, 9 (not yet decoded) |
| app movies | `app+0x1b8` | `std::vector<wrapper*>`: Launcher, Eula, Error, Credits (classified by probing AS paths) |
| `GFxValue::ObjectInterface::ObjectRelease` | `0x41b9e0` | `(iface, GFxValue*, pdata)`; frees managed strings |
| `GFxMovieView` vtable | `0x782348` | slot 12 `CreateStringW`, 16 `SetVariable`, 17 `GetVariable(GFxValue*, path)`, 23 `Invoke(path, result, args, n)` |

`GFxValue` (0x18 bytes): `pObjectInterface`, `UInt Type` (0 undef, 2 bool, 3 number, 4 string, 5 wstring, 6 object,
...; `0x40` = managed), value union. A managed string's value points at the string node, whose first field is
the `char*`.

The host's calls into the movies (logged at DEBUG): `theScreen.ShowPressStartText`, `ShowGameButtons`,
`SetLastSaveGame`, `GameStarting`, `ReturnToLauncher`, `StartupLegal`, `credits.StartCredits`,
`ErrorPopup.ShowErrorPopup(title, body, b1, b1_PC, b2, b2_PC)`, and `theScreen.UpdateInstallAll` every frame.

## Behaviour notes

- Mouse rollover wins over the keyboard: the movies re-select whatever card or option row is under the pointer
  every frame, and the launcher reads the pointer with `GetCursorPos`, so a resting pointer undoes every arrow
  press (a fake `WM_MOUSEMOVE` is not enough). The plugin therefore disables the mouse: `GetCursorPos` is hooked
  to report the window's top-left corner and every mouse message to the window is dropped. The system cursor
  is untouched.
- `Game.rus` spells "Pусский" with a Latin P.
- Running `MassEffectLauncher.exe` directly works (EA app picks it up); with `-game N -autoterminate` on its
  command line (what `just run` does) or in the Steam launch options, LEBinkProxy autoboots and the
  launcher window never shows.
