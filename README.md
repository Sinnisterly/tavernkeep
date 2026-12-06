# Tavernkeep

Drop-in Dungeon Defenders mod menu for the Steam redux beta. You put one file (`dinput8.dll`) next to `DunDefGame.exe` and you're done. No loader needed. Works solo, as the host, and as a guest.

- **Version:** 0.1.2
- **Game:** Dungeon Defenders, Steam redux beta, Windows, 32-bit, DirectX 9
- **Open menu:** F8 (rebindable on the Hotkeys page). On a controller, hold Back and press RB.

## Unofficial Disclaimer
This is an unofficial modification for Dungeon Defenders. It is not approved, authorized,
supported, or affiliated with the game's developers or publishers in any way.

Use it at your own risk. The authors cannot guarantee it keeps working after game updates.
Game classes and fields are looked up by name at startup, so a row whose target is missing
shows why on the row instead of breaking the rest.

This mod is and will always remain free to use and download.

## Support me on Ko-Fi if you want!
- https://ko-fi.com/loathed
- Any donation is appreciated, but none are needed; I was asked to add this by users, that is all.

---

## What you get

An overlay menu styled like the game's own UI, with eight tabs:

- **Hero:** demi-god mode, infinite mana, no cooldowns, run speed, jump height, hover, fly, no clip, set level, add skill points, banked mana, Wheel o' Fortuna result, rename hero.
- **Defense:** free building and upgrades, upgrade from anywhere, upgrade all, move towers anywhere, ignore unit cap, place anywhere, a tower spawner, towers and crystals that never break, repair all, range rings, unit count per player.
- **Combat:** damage multiplier, one hit kills, aim lock, kill all enemies, freeze or slow enemies, enemy enrage, enemy labels, turn enemies into allies, an enemy spawner.
- **Wave:** skip the build phase, start the wave from anywhere, pause the build timer, set wave, a wave editor (size and enemy swap), next wave preview, enemies left.
- **Loot:** pull in mana, drop mana, free shopping, free crafting (redux Void and Divine forges too), trade gifts, item editor, max armor resistances, an item spawner with the game's own icons, rename items, item stat viewer.
- **ESP:** enemies, loot, players and towers, with boxes, health bars, names, distance, lines and off-screen arrows.
- **World:** game speed, teleport, use from a distance, map events, free camera, hide the HUD, no screen shake or fades, on-screen text, unlock costumes, heroes, maps and difficulties.
- **Saves:** back up and restore your heroes.

Rows are marked by how they work: on your own PC, through a game call any player can make, host only, or **Host helps** (works for a guest when the host runs Tavernkeep too).

Settings and a log land next to the game: `Tavernkeep.ini`, `Tavernkeep.log` and a `Tavernkeep\` folder for hero backups.

---

## Install

1. Build `dinput8.dll` (below) or grab one from Releases.
2. In Steam, right-click Dungeon Defenders, then Manage, then Browse local files.
3. Open `Binaries\Win32` (you should see `DunDefGame.exe`) and copy `dinput8.dll` in there.
4. Launch the game and hit **F8**.

Back up your heroes first: open the menu, Saves tab, Back up now.

To uninstall, delete `dinput8.dll`. Optional leftovers: `Tavernkeep.ini`, `Tavernkeep.log` and the `Tavernkeep\` folder.

---

## Branches

| Branch | What's on it |
|--------|--------------|
| `main` | Default. Normal credits with the logo. |
| `forum` | Same code; in-menu credit text is `by loathecsgo`, no logo. |

New work goes on `main`. `forum` is `main` plus one commit that changes `src/Brand.h`.

---

## Build

You'll need Windows, Visual Studio 2022 or newer with the C++ desktop workload, and CMake 3.25+ (the one bundled with Visual Studio works). The game is 32-bit, so build for Win32.

```powershell
git clone https://github.com/Sinnisterly/tavernkeep.git
cd tavernkeep
cmake -S . -B build -A Win32
cmake --build build --config RelWithDebInfo
```

Outputs `build\RelWithDebInfo\dinput8.dll` and `dinput8.pdb`.

Dependencies are included in `third_party/`: Dear ImGui 1.93.1, MinHook 1.3.4, NanoSVG, and the Almendra and Fredoka fonts (SIL Open Font License).

```
src/loader/    dinput8.dll exports forwarded to System32, startup
src/core/      settings, log, paths
src/ue3/       Unreal Engine 3 objects, names, calls, script hooks, game thread
src/render/    DirectX 9 hooks, overlay, menu, skin and art
src/features/  every tab and feature
src/render/art/ menu art and icons, built into the DLL
```

---

## License

GPL-3.0. See [LICENSE](LICENSE).
