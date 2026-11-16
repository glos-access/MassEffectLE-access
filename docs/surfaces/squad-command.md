# Squad command mode (Shift, "Active Pose")

`GameMode_Command` (`SFXGameModeCommand`): the paused tactical pad of the PC HUD, used to queue
powers and weapon switches for Shepard and the squad. In the movie it is `GUI_SF_HUD.PC_ME_HUD`
with `HUDMode` 4; the handler is `BioSFHandler_PCHUD`. Code: `src/le1/game/command_impl.inl` (toggle
and targeting) and `src/le1/navigator/recipes/squad_command.cpp` (the menu).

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
  `LE1Access.ini [Combat] CommandToggle=0` gives Shift back to the game (vanilla hold). While the
  mode is up in that setting, the arbiter ignores Shift as a modifier
  (`InputArbiter::SetIgnoreShift`), so the held Shift doesn't turn Tab into Shift+Tab.
- **The scanner opens on Enemies** (nearest first; the cursor stays put if it already was there).
- **The menu** follows the console's two wheels.
  - Two Tab stops, Powers and Weapons. Each is one list of every member's slots, Shepard first,
    and each member is a region (Ctrl+Up/Down). The heading is the name, plus "down" and the
    label the movie lays over a blocked member's icons ("Blocked" 172566, "Switching" 172565).
  - A power reads: queued, the count on its icon ("3 remaining"), "recharging N%" from its bar,
    otherwise "Unavailable" (171729), and "hotkey K" when it sits on the hotkey bar.
  - A weapon reads: its name, its type (the icon shows it: slots 1..4 = Sniper Rifle, Pistol,
    Assault Rifle, Shotgun, filled natively from `m_QuickSlotArray[3, 0, 2, 1]`; TLK 125345..8),
    "equipped" (Shepard's also gets heat or "overheated", and "weapons can't be
    used here"), "(Untrained)" (171886).
  - Enter = the movie's own click path, so the sounds are vanilla. A member has one order, so
    queuing says what it replaced. Space = the power's description.
  - Ctrl+1..8 puts the focused Shepard power on that hotkey slot: the drag's globals
    (`dragFromWheel`, `dragIndex`, `dragMember`, `currTarget`, `isDragging`) set, then the icon's
    `onReleaseOutside`, which calls `stopPowerDrag(true)` (`PCDropPower`, `AssignPowerToHotKeyHUD`).
  - The target is spoken with the screen name.
- **The target comes from the scanner.** PageUp/PageDown and Alt+PageUp/PageDown stay live
  (`Recipe::allowScanner`).

## Controller (console HUD, `GUI_SF_HUD.ME_HUD`)

There are two separate held wheels: the power wheel (`_TacticalPowerMode`) and the weapon wheel
(`_TacticalWeaponMode`). Each is ONE ring that holds every member's slots: Shepard's 10 powers fill
the bottom arc, squad member 1 one side, member 2 the other (`powerWheelAngleBoundaries` /
`...BoundaryToSlotMap` / `...BoundaryToMemberMap`; the weapon wheel holds 4 per member). The stick
angle highlights a slot, and every change plays `HUDPowerWheelChangeHighlightedPower`. The buttons
(`selectWeaponOrPowerInTacticalMode`):

- A queues the power (one per member; it replaces that member's earlier pick and plays
  `HUDPowerWheelQueueingHighlightedPowerForActivation`). An unavailable power gives `GuiError`.
- X maps the power to the quick-use button (`SelectPowerHUD` with arg `,1`;
  `HUDPowerWheelMapOnePower`).
- Y shows the power's info (TLK 173404).

Releasing the wheel applies the orders. The target is wherever the camera looks.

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
