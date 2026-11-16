#pragma once

// Every word the mod says that the game does not supply. English only for now; the game's own
// labels (TLK) carry the localized content, and these are the glue around them.

#include <string>
#include <vector>

namespace Vocab {

inline constexpr const char* Loaded = "Mass Effect accessibility loaded.";

// Role words (also the ControlType registry keys' spoken form).
inline constexpr const char* RoleButton = "button";
inline constexpr const char* RoleDropdown = "combo box";
inline constexpr const char* RoleCheckBox = "check box";
inline constexpr const char* RoleSlider = "slider";
inline constexpr const char* RoleEdit = "edit";

// Screen names.
inline constexpr const char* ScreenMainMenu = "Main menu";
inline constexpr const char* ContextExtras = "Extras";
inline constexpr const char* ScreenOptions = "Options";
inline constexpr const char* ScreenNewCharacter = "New career";
inline constexpr const char* Back = "Back";
inline constexpr const char* PleaseWait = "Please wait";

// Options → key bindings: each action has two key slots (the movie's primary / secondary).
inline constexpr const char* RoleHeading = "heading";
inline constexpr const char* KeyNotBound = "not bound";
inline constexpr const char* KeyWaiting = "press the new key, Escape cancels";
inline std::string KeySlot(int slot, const std::string& key)
{
    return "key " + std::to_string(slot + 1) + ": " + key;
}
// The mod's own keys, a group of their own on the same page (mod_keys.h; same order as Action).
inline constexpr const char* ModKeysGroup = "LE1Access keys";
inline constexpr const char* ModKey[] = {
    "Next object",
    "Previous object",
    "Next category",
    "Previous category",
    "Announce object again",
    "Current objective",
    "Face object, hold to walk to it",
    "Status report",
    "Mako: circle the target",
    "Mako: auto-aim",
};
inline constexpr const char* ModKeysReset = "Reset LE1Access keys";
inline constexpr const char* ModKeyWaiting = "press the new key, Backspace clears, Escape cancels";
inline constexpr const char* ModKeysResetDone = "LE1Access keys reset";
inline std::string ModKeyDisplaced(const char* action) { return std::string(action) + ": " + KeyNotBound; }

// Conversation wheel. Slot order matches the Flash movie's Con0..Con5.
inline constexpr const char* ScreenReplies = "Replies";
inline constexpr const char* WheelPlace[6] = {
    "right", "lower right", "lower left", "left", "upper left", "upper right",
};
inline constexpr const char* ReplyCharm = "charm";
inline constexpr const char* ReplyIntimidate = "intimidate";
inline constexpr const char* ReplyUnavailable = "unavailable";
inline std::string Position(int index, int count)
{
    return std::to_string(index) + " of " + std::to_string(count); // the kernel passes it 1-based
}

// A slider's value; the range is the game's own and the bar itself shows no number.
inline std::string SliderValue(int value, int /*min*/, int /*max*/)
{
    return std::to_string(value);
}

inline std::string UnnamedItem(int index)
{
    return "Item " + std::to_string(index + 1);
}

// ---- pause menu (browser wheel) and save/load ----
inline constexpr const char* ScreenPauseMenu = "Pause menu";
inline constexpr const char* ScreenSave = "Save";
inline constexpr const char* ScreenLoad = "Load";
inline constexpr const char* Unavailable = "unavailable";
inline constexpr const char* NewContent = "new";
// LE1 Community Patch's Mod Settings Menu: fallback title; "submenu" = the row's plus sign.
inline constexpr const char* ScreenModSettings = "Mod settings";
inline constexpr const char* Submenu = "submenu";
// Journal (recipes/ingame_menu.cpp): fallbacks and state words the movie shows as icons.
inline constexpr const char* ScreenJournal = "Journal";
inline constexpr const char* ScreenCodex = "Codex";
inline constexpr const char* Collapsed = "collapsed"; // a row's expand toggle (codex sections)
inline constexpr const char* Expanded = "expanded";
inline constexpr const char* Completed = "completed";
inline constexpr const char* Selected = "selected";
// Squad selection (recipes/party_select.cpp): states the movie shows as portrait art.
inline constexpr const char* ScreenSquadSelection = "Squad selection";
inline constexpr const char* InSquad = "in squad";
inline constexpr const char* NotInSquad = "not in squad";
inline constexpr const char* RequiredMember = "in squad, required";
inline constexpr const char* UnknownMember = "Unknown";
inline std::string Percent(int value)
{
    return std::to_string(value) + "%";
}
inline constexpr const char* PlotItemObtained = "obtained";
inline constexpr const char* PlotItemMissing = "not obtained";
// Fallback labels for wheel buttons whose text is baked into the movie.
inline constexpr const char* ExitGame = "Exit game";
inline constexpr const char* MainMenu = "Main menu";
inline constexpr const char* EmptyList = "No saved games";
inline constexpr const char* NoCareers = "No careers"; // Select Career with none to replay

// ---- object scanner ----

// Category names, in cycle order (scanner.cpp's Category enum).
inline constexpr const char* ScanCategory[] = {
    "All", "Interactive", "People", "Squad", "Enemies", "Doors", "Loot", "Map markers", "Vehicles", "Obstacles",
};
// Fallback names when the game gives an object none, by World::Kind.
inline constexpr const char* ScanKindName[] = {
    "Squad member", "Person", "Enemy", "Body", "Door", "Container", "Object", "Marker", "Vehicle", "Obstacle",
};
inline constexpr const char* ScanDead = "dead";
// Placeable FSM state names (the game's data) and what to say for each; other names are spoken
// split into lowercase words ("LockedOpen" -> "locked open").
inline constexpr const char* ScanStateWords[][2] = {
    {"Open", "open"},         {"Opened", "open"},     {"Closed", "closed"}, {"Locked", "locked"},
    {"Unlocked", "unlocked"}, {"Destroyed", "destroyed"}, {"Damaged", "damaged"}, {"Used", "used"},
    {"Empty", "empty"},       {"On", "on"},           {"Off", "off"},
};
inline constexpr const char* ScanNothing = "Nothing nearby";
inline constexpr const char* ScanNoSelection = "Nothing selected";
inline constexpr const char* ScanGone = "gone";
inline constexpr const char* ScanNoObjective = "The current objective has no map marker";

// ---- area map (docs/surfaces/area-map.md) ----
inline constexpr const char* AreaMapDestinationSet = "destination set";
inline constexpr const char* AreaMapDestinationCleared = "destination cleared";
inline constexpr const char* AreaMapJournalKey = "Backspace"; // spoken after the game's "Open Journal"

// ---- achievements (docs/surfaces/achievements.md) ----
inline constexpr const char* AchievementEarned = "earned";
inline constexpr const char* AchievementNotEarned = "not earned";
inline std::string ObjectiveNote(const std::string& task) { return "objective: " + task; }
// Eight sectors clockwise from straight ahead, relative to the camera.
inline constexpr const char* ScanDirection[8] = {
    "ahead", "ahead right", "right", "behind right", "behind", "behind left", "left", "ahead left",
};
inline std::string Meters(int m)
{
    if (m < 1)
        return "under 1 meter";
    return std::to_string(m) + (m == 1 ? " meter" : " meters");
}
inline std::string Above(int m) { return Meters(m) + " above"; }
inline std::string Below(int m) { return Meters(m) + " below"; }
inline std::string CategoryCount(const char* category, size_t n)
{
    return std::string(category) + ", " + std::to_string(n);
}

// ---- stance ----
inline constexpr const char* Crouched = "Crouched";
inline constexpr const char* Standing = "Standing";

// ---- auto-walk ----
inline constexpr const char* WalkCancelled = "Auto walk cancelled";
inline constexpr const char* WalkStoppedNoControl = "Auto walk stopped";
inline constexpr const char* WalkCannotNow = "Cannot walk now";
inline constexpr const char* DriveCannotNow = "Cannot drive now";
inline constexpr const char* DriveCancelled = "Auto drive cancelled";
inline constexpr const char* DriveStopped = "Auto drive stopped";
inline constexpr const char* DriveFlipped = "The Mako has flipped, auto drive stopped. Space turns it upright";
inline std::string DrivingTo(const std::string& name, int m) { return "Driving to " + name + ", " + Meters(m); }
inline std::string DriveStuck(const std::string& name, int m, const char* dir)
{
    return "Stuck, auto drive stopped. " + name + ", " + Meters(m) + ", " + dir;
}
inline std::string DriveNoRoute(const std::string& name, int m, const char* dir)
{
    return "No route found, auto drive stopped. " + name + ", " + Meters(m) + ", " + dir;
}
// No drivable way on, but the target is near (up a slope too steep even with the jets): walk the rest.
inline std::string DriveAsCloseAsCan(const std::string& name, int m, const char* dir)
{
    return "As close as the Mako can get, continue on foot. " + name + ", " + Meters(m) + ", " + dir;
}
// Auto drive found the goal walled off by a gate its panel would open; the scanner now points at the panel.
// A code minigame's green / red flash after a button press (the code starts over on red).
inline std::string MinigameRight(int step)
{
    return "Correct, " + std::to_string(step);
}
inline constexpr const char* MinigameWrong = "Wrong, start again";
// Peak 15's memory core puzzle (Tower of Hanoi): one core's stack, top first.
inline constexpr const char* HanoiIntro = "Memory modules, 1 is the smallest, listed top first";
inline std::string HanoiCoreFallback(int core) { return "Core " + std::to_string(core); }
inline std::string HanoiStack(const std::string& core, const std::vector<int>& modules)
{
    std::string s = core + ": ";
    if (modules.empty())
        return s + "empty";
    for (size_t i = 0; i < modules.size(); i++)
        s += (i ? ", " : "") + std::to_string(modules[i]);
    return s;
}
inline std::string HanoiHolding(int module) { return "Holding module " + std::to_string(module); }
// The engine's name for a key ("Left", "Escape") as said aloud.
inline std::string GameKeyName(const std::string& key)
{
    for (const char* arrow : {"Left", "Right", "Up", "Down"})
        if (key == arrow)
            return key + " arrow";
    return key;
}
// Rift Station's cure mixing: the rules once, then each vial's key as it starts.
inline constexpr const char* CureIntro =
    "Mixing the cure, 4 vials in turn. For each, press its key while the bar is between the markers. "
    "A ticking tone rises as the bar fills and turns steady between the markers";
inline std::string CureVial(int vial, const std::string& key)
{
    return "Vial " + std::to_string(vial) + (key.empty() ? std::string() : ", " + key);
}
inline constexpr const char* CureCancelled = "Mixing cancelled";
inline std::string CureMarkers(int low, int high, int fill)
{
    return "Markers " + std::to_string(low) + " to " + std::to_string(high) + " percent, bar at " +
           std::to_string(fill);
}
// A minigame button and the key that presses it: "Core 1, Left arrow".
inline std::string MinigameButtonKey(const std::string& label, const std::string& key)
{
    return key.empty() ? label : label + ", " + GameKeyName(key);
}
inline std::string DriveGateClosed(const std::string& panel, int m, const char* dir)
{
    return "A closed gate blocks the way, auto drive stopped. It opens from " + panel + ", " + Meters(m) + ", " +
           dir + ", selected in the scanner";
}
inline std::string DriveHazardStop(const std::string& name, int m, const char* dir)
{
    return "Lava ahead, auto drive stopped. " + name + ", " + Meters(m) + ", " + dir;
}
inline constexpr const char* WalkTargetGone = "Target no longer there, auto walk stopped";
inline constexpr const char* WalkSearchingFurther = "Searching for a longer way";
inline std::string WalkingTo(const std::string& name, int m) { return "Walking to " + name + ", " + Meters(m); }
inline std::string WalkingPartWay(const std::string& name, int m)
{
    return "No full route, walking part way to " + name + ", " + Meters(m);
}
inline std::string WalkNoRoute(const std::string& name, int m, const char* dir)
{
    return "No route to " + name + ", " + Meters(m) + ", " + dir;
}
inline std::string WalkArrived(const std::string& name) { return "Arrived at " + name; }
inline std::string WalkingByElevator(const std::string& name, int m)
{
    return "Walking to " + name + " by elevator, " + Meters(m);
}
inline constexpr const char* WalkElevatorWait = "At the elevator, waiting for the car";
inline constexpr const char* WalkElevatorNoCar = "The elevator did not come, auto walk stopped";
// At the panel in the car; `label` is the game's trip label on it ("To Presidium"), may be empty.
inline std::string WalkElevatorPanel(const std::string& label)
{
    return "Elevator panel" + (label.empty() ? std::string() : ", " + label) +
           ". Use it to ride, auto walk continues after the ride";
}
inline std::string WalkBlockedByDoor(const std::string& door) { return "Stopped at a closed door, " + door; }
inline std::string WalkDoorControl(const std::string& control, int m, const char* dir)
{
    return "Nearest control: " + control + ", " + Meters(m) + ", " + dir;
}
inline std::string WalkStuck(const std::string& name, int m, const char* dir)
{
    return "Stuck, auto walk stopped. " + name + " " + Meters(m) + ", " + dir;
}
inline std::string WalkRouteEnded(const std::string& name, int m, const char* dir)
{
    return "End of route. " + name + " still " + Meters(m) + ", " + dir;
}

// ---- HUD event feed ----
// A count notice: what changed (the game's word), the change, and the total it racks up to.
inline std::string HudCount(const std::string& what, int delta, int total)
{
    std::string s = what.empty() ? std::string() : what + " ";
    s += (delta > 0 ? "+" : "") + std::to_string(delta);
    if (total != 0 && total != delta)
        s += ", " + std::to_string(total);
    return s;
}
// A squad member's HUD portrait going dark (health 0) or lighting up again.
inline std::string HudMemberState(const std::string& name, bool down) { return name + (down ? ", down" : ", back up"); }
// The status report: one squad panel entry (percent; shield < 0 = none shown).
inline std::string HudMemberGauges(const std::string& name, int health, int shield)
{
    std::string s = name + ", health " + std::to_string(health);
    if (shield >= 0)
        s += ", shields " + std::to_string(shield);
    return s;
}
inline std::string HudHeat(int percent) { return "Weapon heat " + std::to_string(percent) + " percent"; }

// Combat: auto-aim.
inline constexpr const char* TargetUnnamed = "Enemy";
inline constexpr const char* NoTargets = "No targets";
inline constexpr const char* AutoAimOn = "Auto aim on";
inline constexpr const char* AutoAimOff = "Auto aim off";
// The Mako's automatic circling round the auto-aim target (C).
inline constexpr const char* CircleOn = "Circling";
inline constexpr const char* CircleOff = "Circling off";
inline constexpr const char* CircleNoTarget = "No target to circle. Auto aim, E, picks one";
inline constexpr const char* CircleTargetGone = "Target gone, circling off";
inline constexpr const char* ZoomOff = "Zoom off";
// Something changed after the player used an object (a gate panel opened a gate).
inline std::string UseChanged(const std::string& label, const std::string& state, int m)
{
    return label + ", " + state + ", " + Meters(m);
}
inline std::string ZoomLevel(int n) { return "Zoom " + std::to_string(n); }
inline constexpr const char* AutoAimDisabled = "Auto aim is turned off in the settings";

// Squad command mode (Shift).
inline constexpr const char* ScreenSquadCommand = "Squad command";
inline constexpr const char* Queued = "queued";
inline constexpr const char* NotQueued = "not queued";
inline constexpr const char* MemberDown = "down";
inline constexpr const char* CommandNoTarget = "No target. Pick an enemy with Page Up and Page Down";
inline std::string CommandTarget(const std::string& name) { return "Target: " + name; }
inline std::string QueuedAt(const std::string& name) { return "queued on " + name; }
inline constexpr const char* CommandPowers = "Powers";
inline constexpr const char* CommandWeapons = "Weapons";
inline constexpr const char* Equipped = "equipped";
inline constexpr const char* Overheated = "overheated";
inline constexpr const char* WeaponsUnusable = "weapons can't be used here";
inline std::string Recharging(int percent) { return "recharging " + std::to_string(percent) + "%"; }
inline std::string Remaining(int count) { return std::to_string(count) + " remaining"; }
inline std::string Heat(int percent) { return "heat " + std::to_string(percent) + "%"; }
inline std::string Replaces(const std::string& name) { return "replaces " + name; }
inline std::string OnHotkey(const std::string& key) { return "hotkey " + key; }
inline std::string AssignedHotkey(const std::string& key) { return "assigned to hotkey " + key; }

// Character record / level up (recipes/character_record.cpp): what the movie shows as rank boxes.
inline constexpr const char* ScreenSquadRecord = "Squad";
inline constexpr const char* ScreenSpecialization = "Specialization";
inline constexpr const char* TalentLocked = "locked";
inline constexpr const char* RankBought = "bought";
inline constexpr const char* RankAvailable = "available";
inline constexpr const char* RankLocked = "locked";
inline constexpr const char* NoTalentPoints = "No talent points";
inline constexpr const char* TalentMaxed = "highest rank";
inline constexpr const char* TalentNotAvailable = "next rank not available yet";
inline std::string TalentRank(int bought, int total) { return std::to_string(bought) + " of " + std::to_string(total); }
inline std::string RankNumber(int rank) { return "rank " + std::to_string(rank); }

// Inventory (recipes/inventory.cpp): what the movie shows as colour, greying and icons.
inline constexpr const char* ScreenEquipment = "Equipment";
inline constexpr const char* NoItems = "No items";
inline constexpr const char* StatHigher = "higher";
inline constexpr const char* StatLower = "lower";
inline constexpr const char* NotEquippable = "cannot equip";
inline constexpr const char* Junk = "junk";
inline constexpr const char* NotJunk = "not junk";
inline constexpr const char* NothingEquipped = "nothing equipped";
inline constexpr const char* UpgradeInstalled = "installed";
inline constexpr const char* UpgradeSlotEmpty = "empty";
inline std::string UpgradeSlot(int n)
{
    return "Upgrade slot " + std::to_string(n);
}
// "Upgrades 1 of 2": the item card's upgrade slot icons (filled / empty). `label` is the game's.
inline std::string UpgradeSlots(const std::string& label, int filled, int slots)
{
    return label + " " + std::to_string(filled) + " of " + std::to_string(slots);
}
inline constexpr const char* SortDescending = "descending";
inline constexpr const char* SortAscending = "ascending";
inline std::string OfMax(int value, int max) { return std::to_string(value) + " of " + std::to_string(max); }

// Galaxy map (src/le1/galaxy/galaxy_map.cpp). Object names, plot tags and the Scan / Unknown words come
// from the game's own TLK; these are the mod's words around them.
inline constexpr const char* GalaxyCategory[] = {"All", "Marked", "Unknown"};
inline constexpr const char* GalaxyShip = "ship here";
inline constexpr const char* GalaxyQuestMarker = "quest marker";
inline constexpr const char* GalaxyNothing = "Nothing on this level";
inline constexpr const char* GalaxyNoQuestMarker = "No quest marker on this level";
inline constexpr const char* GalaxyNothingHovered = "Nothing selected";
inline std::string GalaxyObjects(size_t n) { return std::to_string(n) + (n == 1 ? " object" : " objects"); }
inline std::string RelayJumps(int n) { return std::to_string(n) + (n == 1 ? " relay jump" : " relay jumps"); }
// Where on the level's plane: thirds, top to bottom and left to right.
inline constexpr const char* GalaxyRow[3] = {"top", "middle", "bottom"};
inline constexpr const char* GalaxyColumn[3] = {"left", "center", "right"};
inline std::string GalaxyPlace(int row, int col)
{
    if (row == 1 && col == 1)
        return "center";
    if (row == 1)
        return std::string(GalaxyColumn[col]);
    if (col == 1)
        return std::string(GalaxyRow[row]);
    return std::string(GalaxyRow[row]) + " " + GalaxyColumn[col];
}

// ---- the mod's own settings (src/le1/settings.cpp: one entry per Settings::Id, same order) ----
inline constexpr const char* SettingsTitle = "LE1Access";
inline constexpr const char* SettingsSubtitle = "Accessibility mod settings";
inline constexpr const char* SettingsDescription =
    "Settings of the LE1Access screen reader mod. Changes apply at once and are saved to LE1Access.ini.";
inline constexpr const char* SettingChange = "Change"; // the menu's action button on our rows
inline constexpr const char* SettingOn = "On";
inline constexpr const char* SettingOff = "Off";
struct SettingText {
    const char* group; // the settings section a sighted player sees as a heading
    const char* label;
    const char* description;
};
inline constexpr SettingText Setting[] = {
    {"Combat", "Auto-aim",
        "While aiming (zoomed, or holding the right mouse button), the aim locks onto a hostile, with an aim tone."},
    {"Combat", "Shift toggles squad command",
        "On: tap Shift to open or close the squad command menu. Off: hold Shift, as in the game."},
    {"Sounds", "Sound cue volume", "Volume of the mod's sound cues: aim tone, hits, kills, scanner."},
    {"Audio description", "Audio description", "Narrated descriptions of cutscenes."},
    {"Audio description", "Duck game audio", "Lower the game's volume while a description is spoken."},
    {"Audio description", "Ducked game volume", "How loud the game stays while a description is spoken."},
    {"Audio description", "Description volume", "Volume of the cutscene descriptions."},
    {"Bypass", "Bypass timer", "On: the bypass mini-game keeps the game's time limit. Off: no time limit."},
    {"Bypass", "Bypass block speed", "Speed of the moving blocks, as a share of the game's speed."},
    {"Bypass", "Bypass moving blocks", "How many of the game's moving blocks remain, as a share."},
    {"Cure mixing", "Cure mixing speed",
        "Speed of the filling bar in the Rift Station cure mixing, as a share of the game's speed."},
};

} // namespace Vocab
