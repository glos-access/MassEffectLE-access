#pragma once

// Every screen recipe, one line each — and NOT the order they are probed in. The order is the
// kRecipes literal in navigator.cpp (topmost screen first); keeping it one explicit list beside
// the loop that scans it is the point. Adding a recipe: define it in its family TU under
// src/le1/navigator/recipes/, declare it here, bump kRecipeCount, and place it in kRecipes.

#include "navigator/recipe.h"

#include <cstddef>

namespace Navigator {
namespace Recipes {

// ---- shell (recipes/shell.cpp) — docs/surfaces/main-menu.md ----
extern const Recipe kMainMenuRecipe;
extern const Recipe kSplashRecipe;     // "PRESS ANY KEY" + legal blurb (BioSFHandler_PCSplash)
extern const Recipe kMessageBoxRecipe; // gui_sf_utility.WindowPop (BioSFHandler_MessageBox)
extern const Recipe kGameOverRecipe;   // death screen, GUI_SF_GameOver.GameOver — docs/surfaces/game-over.md

// ---- credits (recipes/credits.cpp) — docs/surfaces/credits.md ----
void CreditsTick(); // every frame, from Navigator::OnTick: reads the credits along as they play

// ---- achievements (recipes/achievements.cpp) — docs/surfaces/achievements.md ----
extern const Recipe kAchievementsRecipe; // the main menu's medal carousel (BioSFHandler_Achievement)

// ---- settings (recipes/options.cpp) — docs/surfaces/options.md ----
extern const Recipe kOptionsRecipe; // BioSFHandler_PCOptions, also the gameplay page in a new career

// ---- character creation (recipes/new_character.cpp) — docs/surfaces/new-character.md ----
extern const Recipe kNewCharacterRecipe;

// ---- conversation (recipes/conversation.cpp) — docs/surfaces/conversation.md ----
extern const Recipe kConversationRecipe; // the reply wheel (BioSFHandler_Conversation)
void ConversationInit();                 // Enter / Backspace claims while a line plays (no wheel)
void ConversationTick();                 // every frame, from Navigator::OnTick: deferred picks

// ---- in-game menus (recipes/ingame_menu.cpp) — docs/surfaces/pause-menu.md ----
extern const Recipe kPauseMenuRecipe; // the Esc browser wheel (BioSFHandler_BrowserWheel)
extern const Recipe kSaveLoadRecipe;  // GUI_SF_SaveLoad.PCLoadSave (BioSFHandler_SaveGame / _LoadGame)
extern const Recipe kSelectCareerRecipe; // GUI_SF_ReplayCharacterSelect (new game, existing character) — docs/surfaces/select-career.md
extern const Recipe kJournalRecipe;   // GUI_SF_Journal.PC_Journal (BioSFHandler_Journal) — docs/surfaces/journal.md
extern const Recipe kCodexRecipe;     // GUI_SF_Journal.PC_Codex (BioSFHandler_DataCodex) — docs/surfaces/codex.md
extern const Recipe kModSettingsRecipe; // LE1 Community Patch Mod Settings Menu — docs/surfaces/mod-settings-menu.md

extern const Recipe kLootRecipe;      // GUI_SF_Loot.PC_Loot (BioSFHandler_Loot) — docs/surfaces/loot.md

// ---- skill game (recipes/skill_game.cpp) — docs/surfaces/skill-game.md ----
extern const Recipe kSkillGameRecipe;       // GUI_SF_SkillGame.PCMiniGame pre-game box (BioSkillGame_PCHandler)
extern const Recipe kSkillGameResultRecipe; // its "Bypass Succeeded / Failed" banner
void SkillGameTick();                       // every frame, from Navigator::OnTick: tuning + the audio radar

// ---- squad command (recipes/squad_command.cpp) — docs/surfaces/squad-command.md ----
extern const Recipe kSquadCommandRecipe; // the PC HUD in GameMode_Command (Shift: powers, weapons, target)
void SquadCommandInit();                  // Ctrl+1..8: the focused power onto a hotkey slot

// ---- squad selection (recipes/party_select.cpp) — docs/surfaces/party-select.md ----
extern const Recipe kPartySelectRecipe; // GUI_SF_PartySelect.PartySelect (BioSFHandler_PCPartySelection)

// ---- character record / level up (recipes/character_record.cpp) — docs/surfaces/character-record.md ----
extern const Recipe kCharacterRecordRecipe; // GUI_SF_CharacterRecord.PC_CharacterRecord (BioSFHandler_PCCharacterRecord)
extern const Recipe kSpecializationRecipe;  // GUI_SF_CharacterRecord.Specialization (BioSFHandler_Specialization)

// ---- inventory (recipes/inventory.cpp) — docs/surfaces/inventory.md ----
extern const Recipe kInventoryRecipe; // GUI_SF_Inventory.PCInventory (BioSFHandler_PCInventory + _XMods)

// ---- store (recipes/shop.cpp) — docs/surfaces/store.md ----
extern const Recipe kShopRecipe; // GUI_SF_Shop.PCShop (BioSFHandler_Shop)

// ---- galaxy map (recipes/galaxy.cpp) — docs/surfaces/galaxy-map.md ----
extern const Recipe kPlanetPanelRecipe; // GUI_SF_GalaxyMap planet panel (the map levels: src/le1/galaxy/)

// ---- area map (recipes/area_map.cpp) — docs/surfaces/area-map.md ----
extern const Recipe kAreaMapRecipe; // GUI_SF_AreaMap.PCMap (BioSFHandler_PCAreaMap)

constexpr std::size_t kRecipeCount = 25;

} // namespace Recipes
} // namespace Navigator
