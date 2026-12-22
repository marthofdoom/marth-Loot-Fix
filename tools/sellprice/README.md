# marthLootFix-SellPrice.esm

Shelved (not part of v1.0.0): the owner dropped the sell-price change from v1 on 2026-12-21; this is kept for later work and is unsupported.

Optional plugin for marth Loot Fix. It holds one perk that multiplies the sell price of armour and clothing
by 0.25, and the form list of the armour it applies to. Buy prices, item values and weapons are unchanged.
The plugin alone does nothing until the perk is on the player. See `Docs/PLAN-SELL-PRICE.md`.

| Record | Local id | Editor id |
|---|---|---|
| PERK | 0x000800 | marthLootFix_SellPricePerk |
| FLST | 0x000801 | marthLootFix_SellPriceGear |

The list is every playable ARMO in Starfield.esm with an armour-type keyword (spacesuit body, helmet or
backpack, apparel body or head), skins excluded. Armour from DLC or other mods is not in it.

## Build and check

Python 3, no packages. Give the path to Starfield.esm as an argument or in `STARFIELD_ESM`.

    python3 -I generate.py /path/to/Data/Starfield.esm
    python3 -I verify.py /path/to/Data/Starfield.esm

Output: `build/marthLootFix-SellPrice.esm`. Set `LIGHT = True` in `generate.py` for a light plugin.

## The DLL half (`shelved/`)

`shelved/SellPerk.cpp` and `.h` gave the perk to the player. They are not built. To bring them back, restore what
they used and the release no longer has (as of commit e1f03a7): the called functions `FileLocalToRuntimeId`,
`AddPerk` and `FindPerk` in `native/src/Seats.h` / `Seats.cpp`, their types and pointers in `Engine.h` / `Engine.cpp`,
`kType_Perk` in `Game.h`, the `Resolve` and `OnFrame` calls in `Main.cpp`, the sources in `CMakeLists.txt` and
`build.sh`, the load test's perk check, and the `generate.py` / `verify.py` step of `build.sh`.
