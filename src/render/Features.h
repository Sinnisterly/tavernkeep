#pragma once
#include <vector>

#include "render/Skin.h"

// Every row the menu will have, taken from docs/PLAN.md. In R3 they are drawn but not built yet;
// R5 hooks each one up. Text here is shown to players, so keep it short and plain.
namespace Features {

enum class Kind { Toggle, Slider, Button, Info };

struct Row {
  const char* name;
  Kind kind;
  const char* tile;  // tile colour: red, ora, blu, grn, pur, gry, gld, cyn
  const char* icon;
  Skin::Badge badge;
  const char* what;   // what it does
  const char* guest;  // how it works as a guest
  const char* value = nullptr;  // sample value for sliders
};

struct Section {
  const char* label;
  std::vector<Row> rows;
};

struct Tab {
  const char* name;
  const char* tile;
  const char* icon;
  std::vector<Section> sections;
};

using B = Skin::Badge;
using K = Kind;

inline const std::vector<Tab>& All() {
  static const std::vector<Tab> tabs = {
      {"Home", "gld", "i-home", {}},  // filled in live by the menu
      {"Hero", "red", "i-heart", {
          {"Survive", {
              {"Demi-god mode", K::Toggle, "red", "i-heart", B::ServerCall, "Your hero is very hard to kill. With the host running Tavernkeep too, nothing hurts you at all.", "Without the host's help, your health goes as high as the game allows and refills when it drops low. A refill pauses you for a moment, like a level-up."},
              {"Infinite mana", K::Toggle, "blu", "i-mana", B::ServerCall, "Your mana stays full.", "Uses the game's own mana call, so it works without the host's help."},
              {"No cooldowns", K::Toggle, "pur", "i-cool", B::HostHelps, "Abilities are ready again straight away.", "Ready on your PC right away. The host also checks, so it needs Tavernkeep there too."}}},
          {"Move", {
              {"Run speed", K::Slider, "grn", "i-run", B::HostHelps, "How fast your hero runs. 1.0 is normal.", "The host has to help, because the server stops guests who run too fast.", "x 1.0"},
              {"Jump height", K::Slider, "grn", "i-jump", B::HostHelps, "How high your hero jumps. 1.0 is normal.", "The host has to help.", "x 1.0"},
              {"Hover", K::Toggle, "cyn", "i-jump", B::ServerCall, "Any hero floats for a few seconds after a jump, like the Summoner.", "As a guest, heroes that can't normally hover may get pulled back down by the host."},
              {"Fly", K::Toggle, "cyn", "i-jump", B::HostHelps, "Fly anywhere. Space goes up, Ctrl goes down, and you stay at that height when you let go.", "The host runs your hero's movement, so it needs Tavernkeep there too or you get pulled back."},
              {"No clip", K::Toggle, "cyn", "i-run", B::HostHelps, "Fly through walls, floors and enemies. Space goes up, Ctrl goes down.", "The host runs your hero's movement, so it needs Tavernkeep there too or you get pulled back."}}},
          {"Level", {
              {"Set level", K::Slider, "gld", "i-star", B::ServerCall, "Click to set your hero to this level. You get the skill points to spend, like a normal level-up.", "Going up, open the hero panel to spend the new points. Going down resets your spent points so you can spend them again.", "74"},
              {"Add skill points", K::Slider, "gld", "i-xp", B::ServerCall, "Raise your stats without spending points.", "Each stat stops just under 11500 with your gear, because the game counts anything higher as 0. Only your hero stats, not resistances: those come from armor.", "+0"},
              {"Banked mana", K::Slider, "blu", "i-mana", B::Local, "Click to set the mana in your bank to this amount.", "Your bank is in your own save, so this works the same as host or guest.", "0"},
              {"Wheel o' Fortuna result", K::Slider, "pur", "i-star", B::ServerCall, "Pick what the wheel lands on.", "Only for heroes with that ability.", "Auto"},
              {"Rename hero", K::Button, "gry", "i-text", B::ServerCall, "Any name you like, colours included.", "Other players see the new name."}}}}},
      {"Defense", "blu", "i-tower", {
          {"Build", {
              {"Free building and upgrades", K::Toggle, "blu", "i-tower", B::ServerCall, "Towers and upgrades cost nothing.", "As a guest the cost is put back right after, using the game's own mana call."},
              {"Upgrade from anywhere", K::Toggle, "blu", "i-jump", B::ServerCall, "Upgrade your towers from any distance.", "Uses the game's own upgrade call. Only your own towers."},
              {"Upgrade all towers", K::Button, "gld", "i-tower", B::ServerCall, "Takes every tower you own to its top level.", "As host it's instant and free. As a guest it runs the game's own upgrade one level at a time, so it costs the usual mana and time. With the host running Tavernkeep it's instant."},
              {"Move your towers anywhere", K::Toggle, "gld", "i-place", B::ServerCall, "Move your towers to spots the game normally refuses.", "Uses the game's own move call. Only your own towers."},
              {"Ignore unit cap", K::Toggle, "gld", "i-cap", B::HostHelps, "Build past the defense unit limit.", "Needs the host to run Tavernkeep too."},
              {"Place anywhere", K::Toggle, "gld", "i-place", B::HostHelps, "Build towers where the game normally says no.", "Needs the host to run Tavernkeep too. Everyone sees these towers."},
              {"Tower spawner", K::Button, "gld", "i-tower", B::HostHelps, "Build any loaded tower where you look, free.", "Needs the host to run Tavernkeep too. Your own build call only makes your hero's towers."}}},
          {"Keep", {
              {"Towers never break", K::Toggle, "red", "i-tower", B::HostHelps, "Tower health stays full.", "Needs the host to run Tavernkeep too."},
              {"Repair all", K::Button, "red", "i-tower", B::HostHelps, "Repairs every tower at once.", "Needs the host to run Tavernkeep too."},
              {"Crystals never break", K::Toggle, "red", "i-heart", B::HostHelps, "Enemies can't hurt the crystals you defend.", "Needs the host to run Tavernkeep too. The crystal's health is kept by the host and no guest call can change it."},
              {"Crystal health", K::Slider, "red", "i-heart", B::HostHelps, "Gives the crystals more max health.", "Needs the host to run Tavernkeep too. Keeps the same share of health filled. Off puts the normal max back.", "x 5"}}},
          {"Show", {
              {"Range rings", K::Toggle, "grn", "i-ring", B::Local, "Shows how far each tower reaches.", "Only on your screen."},
              {"Unit count per player", K::Toggle, "gry", "i-count", B::Local, "Shows defense units used by each player.", "Only on your screen."}}}}},
      {"Combat", "ora", "i-sword", {
          {"Damage", {
              {"Damage multiplier", K::Slider, "ora", "i-sword", B::HostHelps, "More damage from your hits.", "Needs the host to run Tavernkeep too.", "x 1.0"},
              {"One hit kills", K::Toggle, "red", "i-skull", B::HostHelps, "Enemies die in one hit.", "Needs the host to run Tavernkeep too."},
              {"Aim lock", K::Toggle, "ora", "i-eye", B::ServerCall, "Points your aim at the enemy you pick.", "Uses the game's own aim call."}}},
          {"Enemies", {
              {"Kill all enemies", K::Button, "red", "i-skull", B::HostHelps, "Kills every enemy on the map.", "Needs the host to run Tavernkeep too."},
              {"Freeze or slow enemies", K::Slider, "cyn", "i-cool", B::HostHelps, "Stops or slows enemy movement.", "Needs the host to run Tavernkeep too.", "Off"},
              {"Enemy enrage", K::Slider, "pur", "i-skull", B::HostHelps, "Turn enemy enrage on or off.", "Needs the host to run Tavernkeep too.", "Game"},
              {"Enemy labels", K::Toggle, "gry", "i-bar", B::Local, "Names and health bars over enemies.", "Only on your screen."}}},
          {"Allies", {
              {"Make the enemy you aim at an ally", K::Button, "grn", "i-skull", B::HostHelps, "The enemy in the middle of your screen fights for you.", "Needs the host to run Tavernkeep too. It still counts for the wave, so Kill all enemies takes it out too."},
              {"Make every enemy an ally", K::Button, "grn", "i-skull", B::HostHelps, "Every enemy on the map fights for you.", "Needs the host to run Tavernkeep too. The wave won't end while they live, so use Kill all enemies when you're done."},
              {"Enemy spawner", K::Button, "red", "i-skull", B::HostHelps, "Spawn any loaded enemy where you look, as a foe or an ally.", "Needs the host to run Tavernkeep too. Everyone sees them."}}}}},
      {"Wave", "pur", "i-wave", {
          {"Phase", {
              {"Skip the build phase", K::Button, "pur", "i-wave", B::ServerCall, "Starts the next wave now.", "Uses the game's own ready call."},
              {"Start the wave from anywhere", K::Button, "pur", "i-wave", B::ServerCall, "Same as touching the crystal.", "Uses the game's own crystal call."},
              {"Pause the build timer", K::Toggle, "gld", "i-cool", B::HostHelps, "The build timer stops counting down.", "Needs the host to run Tavernkeep too."},
              {"Set wave", K::Slider, "gld", "i-wave", B::HostHelps, "Pick a wave and click during the build phase to skip to it.", "Uses the map's own wave skip. Needs the host to run Tavernkeep too.", "1"},
              {"Wave editor", K::Button, "gld", "i-wave", B::HostHelps, "Make the coming waves bigger or smaller, or all one kind of enemy.", "Needs the host to run Tavernkeep too. Set it in the build phase."}}},
          {"Show", {
              {"Next wave preview", K::Toggle, "gry", "i-eye", B::Local, "Which wave is next, and how many the map has.", "Only on your screen."},
              {"Enemies left", K::Toggle, "gry", "i-count", B::Local, "How many enemies are left this wave.", "Only on your screen."}}}}},
      {"Loot", "grn", "i-loot", {
          {"Mana", {
              {"Pull in mana", K::Toggle, "blu", "i-mana", B::ServerCall, "Collect mana from any distance.", "Uses the game's own pickup call."},
              {"Drop mana", K::Slider, "blu", "i-mana", B::ServerCall, "Click to drop this much mana at your feet, without taking it from you.", "Uses the game's own drop call. Anyone nearby can grab it.", "1,000"}}},
          {"Free", {
              {"Free shopping", K::Toggle, "gld", "i-loot", B::Local, "Tavern shop, player shop, respec and rename cost nothing.", "You pay on your own PC, so we skip the charge. Player shop sellers still get the full price."},
              {"Free crafting", K::Toggle, "gld", "i-star", B::Local, "Forging costs nothing: mana into items, and the crystals the Void and Divine forges use.", "Charged on your own PC, so we skip it."},
              {"Trade gifts", K::Toggle, "grn", "i-loot", B::Local, "Mana you trade away isn't taken from your bank.", "The other player still gets it, and still has to accept the trade."}}},
          {"Items", {
              {"Item editor", K::Button, "grn", "i-star", B::ServerCall, "Change the stats of your own gear.", "Sent to the host with the game's own gear call."},
              {"Max armor resistances", K::Button, "grn", "i-heart", B::ServerCall, "Takes your resistances to the game's 90% cap for every damage type.", "Changes the armor you're wearing and sends it to the host with the game's own gear call. Backs up your heroes first."},
              {"Item spawner", K::Button, "grn", "i-loot", B::Local, "Make any item straight into your item box, as many as you like.", "Goes into your own save, so it works the same as host or guest. Stops when the box is full, unless you tick the box to keep going."},
              {"Rename items", K::Button, "gry", "i-text", B::ServerCall, "Any name you like for your gear.", "Other players see the names."},
              {"Item stat viewer", K::Toggle, "gry", "i-eye", B::Local, "Shows full stats on items on the ground.", "Only on your screen."}}}}},
      {"ESP", "cyn", "i-eye", {
          {"Draw", {
              {"Show enemies", K::Toggle, "cyn", "i-eye", B::Local, "Turns enemy ESP on or off.", "Only on your screen."},
              {"Boxes", K::Slider, "red", "i-box", B::Local, "A box around each enemy. Corners is the lightest look.", "Only on your screen.", "Corners"},
              {"Health bars", K::Toggle, "red", "i-bar", B::Local, "A bar above each enemy with its health.", "Only on your screen."},
              {"Name and level", K::Toggle, "gld", "i-text", B::Local, "The enemy type and its level.", "Only on your screen."},
              {"Distance", K::Toggle, "gld", "i-dist", B::Local, "How far away each enemy is.", "Only on your screen."},
              {"Lines", K::Slider, "ora", "i-line", B::Local, "A line from your screen to each enemy.", "Only on your screen.", "Bottom"},
              {"Off-screen arrows", K::Toggle, "ora", "i-arrowoff", B::Local, "Arrows on the screen edge for enemies you can't see.", "Only on your screen."}}},
          {"Filter", {
              {"Max distance", K::Slider, "gry", "i-dist", B::Local, "Hides anything further away than this. 0 means no limit.", "Only on your screen.", "60 m"},
              {"Only when in sight", K::Toggle, "gry", "i-wall", B::Local, "Hides enemies behind walls.", "Only on your screen."},
              {"Always show bosses", K::Toggle, "pur", "i-skull", B::Local, "Bosses show at any distance.", "Only on your screen."}}},
          {"Other", {
              {"Loot", K::Toggle, "grn", "i-loot", B::Local, "Items on the ground, with their names.", "Only on your screen."},
              {"Players", K::Toggle, "blu", "i-heart", B::Local, "Other heroes, with name and health.", "Only on your screen."},
              {"Towers", K::Toggle, "blu", "i-tower", B::Local, "Tower health and range.", "Only on your screen."}}}}},
      {"World", "gry", "i-world", {
          {"Game", {
              {"Game speed", K::Slider, "gry", "i-cool", B::HostHelps, "Speeds the whole game up or down.", "Needs the host to run Tavernkeep too. Everyone feels it.", "x 1.0"},
              {"Teleport", K::Button, "grn", "i-place", B::HostHelps, "Opens a list of places to jump to: where you were aiming, spots you saved, the crystals and other heroes.", "As a guest, only the jump to where you were aiming works, and the host has to run Tavernkeep too."},
              {"Use from a distance", K::Button, "gld", "i-place", B::ServerCall, "Opens a list of forges and tavern shops to use from anywhere.", "Opens the menu on your own PC, then tells the host you are using it. Chests and pickups are range checked by the host, so they are not in the list."},
              {"Map events", K::Button, "pur", "i-wave", B::ServerCall, "Fire the map's own scripted events.", "Uses the game's own call. Each map has its own list."}}},
          {"View", {
              {"Free camera", K::Toggle, "cyn", "i-eye", B::Local, "Fly the camera on its own. I J K L to move, U and O for up and down, Shift for faster.", "Only on your screen."},
              {"Hide the HUD", K::Toggle, "gry", "i-eye", B::Local, "Hides the game's HUD.", "Only on your screen."},
              {"No screen shake or fades", K::Toggle, "gry", "i-cool", B::Local, "Turns off camera shake and screen fades.", "Only on your screen."},
              {"On-screen text", K::Button, "gld", "i-text", B::Local, "Type text and place it in the game world where you look.", "Only on your screen."}}},
          {"Unlocks", {
              {"Unlock costumes and heroes", K::Button, "gld", "i-star", B::Local, "Unlocks every hero and costume in your own profile. Ranked-only costumes also show as unlocked until you close the game.", "Saved to your own profile."},
              {"Unlock maps and difficulties", K::Button, "gld", "i-world", B::Local, "Unlocks every campaign map and marks it beaten on every difficulty. Your heroes are backed up first.", "Saved to your own progress. The host gets it the next time you join."}}}}},
      {"Saves", "gry", "i-save", {
          {"Backups", {
              {"Back up now", K::Button, "gry", "i-save", B::Local, "Copies your heroes and profile to a backup folder.", "Your own save, same as host or guest."},
              {"Restore a backup", K::Button, "gry", "i-save", B::Local, "Puts a backup back. The game has to be at the main menu.", "Your own save, same as host or guest."}}}}},
  };
  return tabs;
}

}  // namespace Features
