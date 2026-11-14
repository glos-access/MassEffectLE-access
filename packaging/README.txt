@LE1ACCESS_PACKAGE@
Screen reader accessibility for Mass Effect 1, Legendary Edition, and the Legendary Edition launcher.
Private test build: please do not share it.


Requirements

1. Mass Effect Legendary Edition (Steam).
2. A running screen reader (NVDA, JAWS, Narrator, ...). The mod speaks through it.
3. The ASI loader, LEBinkProxy. Without it the game loads no mods and stays silent.
   ME3Tweaks Mod Manager installs it with any mod, or from its Tools menu ("Bink bypass").
   Installed once, it stays until the game is repaired or updated.

   To install it by hand instead, in both of these folders inside the game folder:
       Game\ME1\Binaries\Win64
       Game\Launcher
   rename bink2w64.dll to bink2w64_original.dll, then copy LEBinkProxy's bink2w64.dll there.
   Never overwrite bink2w64.dll without renaming it first: the game would not start
   (Steam's "Verify integrity of game files" restores it).


Install or update

Extract this archive into the game folder, the one that contains the Game folder
(for Steam usually C:\Program Files (x86)\Steam\steamapps\common\Mass Effect Legendary Edition).
Overwrite existing files when asked. Your settings in LE1Access.ini are kept.

It adds:
    Game\ME1\Binaries\Win64\ASI\LE1Access.asi and LE1Access.core.dll   the mod
    Game\ME1\Binaries\Win64\ASI\LE1Access\                             sounds and audio description
    Game\Launcher\ASI\LELAccess.asi                                    the launcher
    .pdb files next to them                                            debug symbols for crash reports

Start the game from Steam as usual.
Optional: to skip the launcher and go straight into Mass Effect 1, set the game's Steam launch
options (Properties, General) to:  -game 1 -autoterminate


Reporting a problem

Say what you did, what you heard and what you expected, and attach these files from
Game\ME1\Binaries\Win64\ASI:
    LE1Access.log
    LE1Access.crash.log   (only present after a crash)
    LE1Access.ini
For launcher problems: Game\Launcher\ASI\LELAccess.log
Please mention the build name from the first line of this file.


Uninstall

Delete LE1Access.asi, LE1Access.core.dll, LE1Access.ini, the LE1Access .pdb files, the LE1Access
folder and the LE1Access log files from Game\ME1\Binaries\Win64\ASI, and LELAccess.asi and
LELAccess.pdb from Game\Launcher\ASI.
