#pragma once

// LE1Access's own settings inside LE1 Community Patch's Mod Settings Menu
// (docs/surfaces/mod-settings-menu.md, "Using MSM for LE1Access settings"). SDK-free interface;
// the implementation is src/le1/game/mod_settings_impl.inl in the SDK translation unit.
//
// While the menu is open the injector adds an "LE1Access" entry to its root list and, inside it,
// one row per Settings::Id (label, value, description), through the menu's own AddItemForDisplay —
// so sorting, rendering, the right pane and the mouse all stay the menu's. Applying one of our rows
// (mouse, or the menu's own Enter) steps that setting. GAME THREAD ONLY.

namespace ModSettings {

/// Every tick: follows the menu panel; resolves the hooks per menu instance.
void Tick();

/// The Settings::Id a displayed row of the open menu edits, or -1 (not ours / no menu).
int SettingAtRow(int row);

/// Re-render the open menu (after a setting changed outside it).
void Refresh();

} // namespace ModSettings
