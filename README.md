# marth Loot Fix

An SFSE plugin for Starfield. Dead humans can be looted the way they could in earlier Bethesda games.

## What it does
- Everything a dead human wears can be taken: spacesuit, helmet, pack, clothes, hats.
  This covers enemies, civilians, guards and named characters.
  It works in the container menu, in Take All, in quick loot, and when an NPC loots the body.
- The body is drawn with what it still wears.
  Take the suit and the clothes underneath show. Take the clothes and the body shows skin.
  A helmet or pack you leave on stays visible. A body you have not touched keeps its look.
  This also holds after a save and load and after leaving and re-entering the area.
- No more 10% copies: the game no longer adds a spare copy of worn armour at death.
  The worn piece itself is the loot.
- Gear is lootable only if you could see it. A human who dies with a suit, helmet or pack hidden
  (in a breathable interior the game hides suits; a helmet can be hidden under a hat) loses that hidden piece at death.
  It is deleted, not dropped. The body keeps the look it died with, and everything it showed can be taken.
  If the body carried a spare copy of that piece in the same stack, only one copy is deleted and the spare is
  taken off the body and stays as ordinary loot.
- A human who dies in a visible suit with no clothes gets one set of ordinary clothes, worn under the suit.
  The clothes depend on the suit: Crimson Fleet, mercenary or work clothes.
- Non-playable items and quest items stay as in the base game. Theft and ownership work as in the base game.
- Living, unconscious and bleeding-out characters are not touched.

## Requirements
- Starfield 1.16.244 (this exact version; any other version is refused and nothing is changed).
- SFSE 0.2.21 or later for that game version.
- Address Library for SFSE Plugins (the file `versionlib-1-16-244-0.bin`).

## Install
Copy these files into the game's `Data` folder, or install them as a mod with a mod manager:
- `SFSE/Plugins/marthLootFix.dll`
- `SFSE/Plugins/marthLootFix.ini`

No plugin file (ESM) is needed. The mod keeps no save data of its own.

The log is `Documents/My Games/Starfield/SFSE/Logs/marthLootFix.log`.
The log from the session before is kept as `marthLootFix.previous.log`.
When the mod is working, the log has a line that starts with `marth Loot Fix READY`.
If the log says `marth Loot Fix is OFF`, the line names the reason, and the game runs as if the mod were not installed.

## Settings (`marthLootFix.ini`)
| Key | Default | Meaning |
|---|---|---|
| `bEnabled` | 1 | 0 turns the mod off. Nothing is changed in the game. |
| `bTakeAllTakesWornGear` | 1 | 0: the container menu's Take All leaves worn pieces on the body. |
| `bGiveClothes` | 1 | 0: no clothes are added at death. A suit then comes off to the body's own clothes, or to skin. |
| `sClothes_CrimsonFleet` | `0x0016D50B,0x0022766D` | Clothes for Crimson Fleet suits (form ids from Starfield.esm). |
| `sClothes_Mercenary` | `0x00228826` | Clothes for mercenary, Ecliptic and bounty hunter suits. |
| `sClothes_Varuun` | work clothes | Clothes for Va'ruun suits. |
| `sClothes_Work` | `0x0001D1D7,0x0001D1D9,0x0009B72F,0x00077810` | Clothes for every other base-game suit. |
| `sClothes_Default` | `0x0001D1D7` | Clothes for suits from other mods, and the fallback. |
| `sRivalDlls` | `StrippingArmor.dll,LootWornArmor.dll` | Mods that do the same job. If one is loaded, this mod turns itself off. |
| `sRivalPlugins` | `StrippingArmor.esm` | The same, for plugin files. |
| `bLogChecks` | 0 | 1 writes check lines to the log (what the mod did to each body). For testing. |

A missing key keeps its default. No setting hides or refuses worn gear that the body shows.

## Prices
v1 sells at vanilla prices. An optional sell-price change was explored and shelved.

## Known limits
- Bodies from before the mod are not specially handled. Everything above is for deaths that happen with the mod installed.
- A human who dies before its body is drawn (no 3D yet) keeps any hidden gear. Its clothes are re-checked only if it is
  first drawn within 3600 frames of dying (about a minute at 60 fps), and not at all if a save is loaded first. In that rare case taking its suit
  can show skin.
- StarUI HUD's quick-loot TAKE ALL always takes worn gear. `bTakeAllTakesWornGear=0` only affects the container menu.
- If you take a body's clothes, bring it back to life without a full reset (console `resurrect`) and kill it again,
  it can get a second set of clothes. The game hands out the outfit again in the same way.

## Compatibility
- Starfield Engine Fixes: works together. This mod never writes the code Engine Fixes changes.
- Stripping Armor and Loot Worn Armor do the same job. If either is installed, this mod turns itself off and says so in its log.
  `StrippingArmor.dll` and `StrippingArmor.esm` are the file names in Stripping Armor's published archive.
  `LootWornArmor.dll` is a guess: Loot Worn Armor publishes no file list. Whatever its files are called, its code patch
  is caught anyway, because this mod checks the game code it relies on before changing anything (next point).
- Any mod that changed the same game code first: this mod checks every byte it relies on before it changes anything.
  If one differs, it changes nothing and names the place in its log.
- No Papyrus scripts and no save data of its own. It can be added mid-playthrough.
  If you remove it, bodies and clothes already in your save stay as they are.

## Building
See `native/build.sh`. It builds with MSVC (msvc-wine works) and runs the offline checks against the game files.

## License
MIT. See `LICENSE`.
Third-party code and its license: see `THIRD-PARTY.txt`.
