# marthLootFix-SellPrice.esm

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
