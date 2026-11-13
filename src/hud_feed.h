#pragma once

// HUD event feed reader: the stacked popups on the right of the HUD (Journal, Codex, XP, Level Up,
// Paragon/Renegade, medi-gel, omni-gel, credits, grenades, items, Area Map, Ability).
//
// The game adds them natively (BioEventNotifier.AddNotice -> the HUD movie's
// CreateIconDumpListItem), so no script call announces them. Instead the HUD movie's own list,
// lstEventIcons, is polled: each live entry has its context (what the icon shows), the change
// and the new total, or a text title. An entry is spoken when it appears and again when the game
// merges a new notice of the same kind into it. Only while the HUD is visible: what a sighted
// player sees.

namespace HudFeed {

/// Game-tick pump (game thread).
void OnTick();

} // namespace HudFeed
