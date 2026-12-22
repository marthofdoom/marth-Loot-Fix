# marth Loot Fix 1.0.0

An SFSE plugin for Starfield. Dead humans can be looted the way they could in earlier Bethesda games.

## What it does
- Everything a dead human wears can be taken (spacesuit, helmet, pack, clothes, hats), from enemies, civilians,
  guards and named characters: in the container menu, Take All, quick loot, and by an NPC looting the body.
- The body is drawn with what it still wears, also after a save and load and after leaving and re-entering the area.
- The game no longer adds a spare 10% copy of worn armour at death. The worn piece itself is the loot.
- A suit, helmet or pack that was hidden when the human died is deleted, not dropped.
- A human who dies in a visible suit with no clothes gets one set of ordinary clothes under the suit.
- Non-playable and quest items, theft and ownership, and living, unconscious or bleeding-out characters are as in the base game.
- Prices are vanilla.

## Requirements
- Starfield 1.16.244 only. Any other version is refused and nothing is changed.
- SFSE 0.2.21 or later for that game version.
- Address Library for SFSE Plugins (`versionlib-1-16-244-0.bin`).

## Files
- `SFSE/Plugins/marthLootFix.dll`
- `SFSE/Plugins/marthLootFix.ini`

No plugin file (ESM) is needed. See `README.md` for settings and known limits.

## Build
The build is reproducible (`native/build.sh`). SHA-256 of the release `marthLootFix.dll`:
`264e198d9fbb93325a40ca5305e61848dfd3ecf4ce40fd7b08ff2c7aa8781eb7`
