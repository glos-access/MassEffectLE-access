@LE1ACCESS_PACKAGE@
Screen reader accessibility for Mass Effect 1, Legendary Edition, and the Legendary Edition launcher.
Controls and troubleshooting: https://github.com/glos-access/MassEffectLE-access#first-steps


Requirements

1. Mass Effect Legendary Edition (Steam).
2. A running screen reader (NVDA, JAWS, Narrator, ...). The mod speaks through it.
3. The ASI loader, LEBinkProxy. Without it the game loads no mods and stays silent.
   LE1Access-install-loader.cmd installs it (see below).


Install or update

1. Extract this archive into the game folder, the one that contains the Game folder
   (for Steam usually C:\Program Files (x86)\Steam\steamapps\common\Mass Effect Legendary Edition).
   Overwrite existing files when asked. Your settings in LE1Access.ini are kept.
2. With the game closed, run LE1Access-install-loader.cmd from the game folder. It needs internet.
   It downloads the ASI loader from ME3Tweaks, the same files ME3Tweaks Mod Manager installs,
   checks them, and puts them in Game\ME1\Binaries\Win64 and Game\Launcher.
   It says "already installed" when there is nothing to do, so running it again is safe.
   Run it again after Steam repairs or updates the game: that removes the loader.
   ME3Tweaks Mod Manager may later replace the loader with its own version; that is fine.

It adds:
    Game\ME1\Binaries\Win64\ASI\LE1Access.asi and LE1Access.core.dll   the mod
    Game\ME1\Binaries\Win64\ASI\LE1Access\                             sounds and audio description
    Game\Launcher\ASI\LELAccess.asi                                    the launcher
    .pdb files next to them                                            debug symbols for crash reports

Start the game from Steam as usual.
Optional: to skip the launcher and go straight into Mass Effect 1, set the game's Steam launch
options (Properties, General) to:  -game 1 -autoterminate


Reporting a problem

https://github.com/glos-access/MassEffectLE-access/issues
Check your logs for personal information before posting them publicly.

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
To remove the ASI loader too, use Steam's "Verify integrity of game files" (game Properties,
Installed Files), unless other mods need it.
