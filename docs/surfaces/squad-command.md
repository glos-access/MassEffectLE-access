# Squad command mode (Shift, "Active Pose")

`GameMode_Command` (`SFXGameModeCommand`): the paused tactical pad of the PC HUD, used to queue
powers and weapon switches for Shepard and the squad. In the movie it is `GUI_SF_HUD.PC_ME_HUD`
with `HUDMode` 4; the handler is `BioSFHandler_PCHUD`. Code: `src/game/command_impl.inl` (toggle
and targeting) and `src/navigator/recipes/squad_command.cpp` (the menu).

## Vanilla

| Step | What the game does |
|---|---|
| Shift down | `SFXGameModeDefault.EnterCommandMenu`. Only in a combat action state; otherwise it just draws the weapon. Then `EnableMode(4)`: pause, the `ActivateSquadCommand` sound. |
| Shift up | `SFXGameModeCommand.ExitCommandMenu`. Unpause, `ApplyTacticalOrders` (the queued orders run), the `DeactivateSquadCommand` sound. |
| Mouse | Hover = `highlightPower(i)`, click = `activatePower(i)` (queue; again = un-queue in the HUD only). Weapons: `highlightWeapon` / `activateWeapon`. RMB held looks around. |

Event ids and the movie's data are listed in the recipe's header comment.

## The mod

- **Shift is a toggle.** Left Shift is claimed: a tap enters through `EnterCommandMenu`, the next
  tap leaves through `ExitCommandMenu`. Shift held with another key (Shift+Tab) is not a tap.
  `LE1Access.ini [Combat] CommandToggle=0` gives Shift back to the game (vanilla hold).
- **The menu.**
  - Tab stops: the target line, then Shepard and each squad member.
  - Each member lists their powers, then their weapons: "queued", "unavailable" (TLK 171729),
    "selected", "(Untrained)" (TLK 171886).
  - Enter = the movie's own click path, so the sounds are vanilla. Space = the power's description.
- **The target comes from the scanner.** PageUp/PageDown and Alt+PageUp/PageDown stay live
  (`Recipe::allowScanner`).

## How the target is chosen (read in Ghidra, tools/ghidra/README.md)

`SquadOrderUsePower` (HUD event 3) fixes the target when the power is queued. Its implementation
(0x140c78290) does the following:

1. Calls `GetPlayerViewPoint` (a ProcessEvent).
2. Traces along that view to the power's range (at least 10000 units).
3. Records an attack order on the actor it hits (0x140c717c0) when that actor is a valid target,
   otherwise a location order on the hit point (0x140c716f0).
4. Writes action 3 (power), the power name and the target into the member's tactical data.

`ApplyTacticalOrders` later only carries those orders out.

So the mod arms the scanner's enemy before the movie's `activatePower`. While that `HandleEvent(3)`
runs, it answers `GetPlayerViewPoint` with a rotation from the camera onto the enemy's exposed aim
point. The real camera never moves, and the game's own trace and line-of-sight rules still decide.
If the line is blocked, the game may queue on the blocker or cancel ("no LOS for weapon power"),
as vanilla does.
