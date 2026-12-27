# Mass Effect Legendary Edition Access

**LE1Access** adds screen reader support and keyboard navigation to **Mass Effect 1**
in Mass Effect Legendary Edition on Windows. **LELAccess** reads the trilogy launcher.
Gameplay support currently covers the first game only.

The mod is in development. It reads menus, dialogue choices, subtitles, the journal,
inventory, maps and HUD messages. During exploration, a scanner lets you find people,
doors, loot and objectives, then turn toward them or travel to them. Combat includes
optional auto-aim and sounds for target lock, hits and kills. English audio description
is available for two opening sequences.

## Install

You need the Steam version of Mass Effect Legendary Edition and a running screen
reader such as NVDA, JAWS or Narrator. Download the `LE1Access-*.zip` package
under **Assets** on the [latest release page](https://github.com/glos-access/MassEffectLE-access/releases/latest).
GitHub's **Download ZIP** contains source code. To make
an installable package yourself, see [Build from source](#build-from-source).

1. Close the game and its launcher.
2. Extract the entire package into your **Mass Effect Legendary Edition** folder.
   The installer should be next to the `Game` folder. When updating, overwrite the
   old files. Your settings are kept.
3. Run `LE1Access-install-loader.cmd` from that folder. It downloads the ME3Tweaks
   ASI loader, verifies the files and installs them for both the launcher and ME1.
   You need an internet connection for the download.
4. Start your screen reader, then launch the game from Steam. Listen for
   “Mass Effect launcher accessibility loaded.” Use **Left** and **Right** to choose
   Mass Effect, **Up** and **Down** to choose an action, and **Enter** to start.
   Press **R** to repeat the launcher selection.

To skip the launcher, set the Steam launch options to `-game 1 -autoterminate`.

## First steps

### Menus and conversations

- Use the **arrow keys** to move or change a value. **Home** and **End** jump to
  the first and last items. **Ctrl+Up** and **Ctrl+Down** move between groups.
- **Tab** and **Shift+Tab** move between focus stops. **Enter** activates the
  selected item. **Space** reads its description when available.
- In a conversation, use **Up** and **Down** to hear the replies. **Enter** chooses
  a reply and lets the speaker finish. **Space** or **Backspace** can choose the
  reply and skip the current line.

### Exploration

To find someone to talk to, use **Alt+Page Down** until you hear “People”.
Browse with **Page Down** or **Page Up**. Hold **Home** until auto-walk starts,
then release it. When you hear the interaction prompt, press the game's **Use**
key. Hold **Home** again at any time during travel to stop.

| Default key | Action |
| --- | --- |
| Page Down / Page Up | Select the next or previous object |
| Alt+Page Down / Alt+Page Up | Switch to the next or previous category |
| End | Repeat the selected object's details |
| Alt+End | Select the current objective if it has a map marker |
| Tap Home | Face the selected object |
| Hold Home | Start or stop auto-walk, or auto-drive in the Mako |
| / (slash) | Hear your status, or repeat the layout in the memory core and cure puzzles |

If there is no objective marker, try the **Interactive**, **Doors** or **Map markers**
categories. A marker can point beyond a door or lift. If travel stops short, try
selecting the door or lift controls first.

### Combat and the Mako

On foot, hold the right mouse button to aim. With auto-aim enabled, listen for a
tone when you lock onto an enemy. Tap **Shift** to open or close squad commands
with the default settings. In the Mako, **E** toggles auto-aim and **C** starts
or stops circling your target.

## Settings and key bindings

Open **Options → Controls** and find **LE1Access keys**. Press **Enter** on an
action, then press the new key combination. **Backspace** clears a binding and
**Escape** cancels the change.

On first use the mod creates `Game\ME1\Binaries\Win64\ASI\LE1Access.ini`.
Close the game before editing it. You can adjust auto-aim, squad commands,
sound volume, audio description and puzzle timing. If you have the LE1 Community
Patch installed, you can also change these settings from the pause menu under
**Mod Settings → LE1Access**.

## Troubleshooting

If the game is silent, check that your screen reader is running and that
`LE1Access.asi` and `LE1Access.core.dll` are both in `Game\ME1\Binaries\Win64\ASI`.
Steam updates and file verification can remove the loader. Close the game and
run `LE1Access-install-loader.cmd` again.

When [reporting a problem](https://github.com/glos-access/MassEffectLE-access/issues),
include the build name, where you were, what you pressed, what you heard and what
you expected. Review logs for personal information before posting them publicly.

- For ME1, check `Game\ME1\Binaries\Win64\ASI` for `LE1Access.log`,
  `LE1Access.ini` and, after a crash, `LE1Access.crash.log`.
- For the launcher, check `Game\Launcher\ASI\LELAccess.log`.

For removal steps, see “Uninstall” in the [package instructions](packaging/README.txt).

## Build from source

Use 64-bit Windows, PowerShell 7, Git, [just](https://github.com/casey/just),
CMake 3.25 or newer, Ninja, and Visual Studio Build Tools with the C++ desktop
workload, Windows SDK and English language pack. Packaging also needs Python 3
and FFmpeg on your PATH.

```powershell
git clone --recurse-submodules https://github.com/glos-access/MassEffectLE-access.git
Set-Location MassEffectLE-access
Copy-Item env.example .env
```

Set `MELE_GAME_DIR` in `.env` to the folder containing `Game`. If your Visual
Studio installation differs from the [justfile](justfile) default, also set
`VS_INSTALL_DIR` to the installation folder containing `Common7`.

```powershell
just build
just test
just package
```

`just build` builds the plugins in `build/ninja/bin`. `just test` runs the graph
navigation tests and checks the graph kernel's include boundary without launching
the game. `just package` builds a separate ZIP in `dist` with audio description
included and developer tracing and the dev server disabled.

For development, see the [dev harness](docs/dev-harness.md),
[hot reload guide](docs/hot-reload.md), [screen notes](docs/surfaces)
and [audio description workflow](docs/cutscene-capture.md).

## Dependencies

The plugins use [Prism](https://github.com/ethindp/prism) for screen reader output,
[miniaudio](https://github.com/mackron/miniaudio) for sound, and ME3Tweaks'
[LEASIMods](https://github.com/ME3Tweaks/LEASIMods) and
[LEBinkProxy](https://github.com/ME3Tweaks/LEBinkProxy) for game integration.
