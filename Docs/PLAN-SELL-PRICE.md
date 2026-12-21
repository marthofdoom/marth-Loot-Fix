# Sell price of gear: companion plan

Decision (2026-12-20): prices stay vanilla and weight is the limit. Only if the arithmetic shows an economy problem is the sell price of all gear lowered, across the board. No link to damage.

## What the arithmetic says
Mid-level site, 20 enemies (site size, faction mix and carry limits are ASSUMED; values, masses and vendor credits are DATA from Starfield.esm). Loot value with every worn piece lootable, against vanilla:
- 150 kg (player alone): 1.3x. 300 kg (with companion): 1.9x. 700 kg (ferrying to the ship): 2.6x. Low levels are higher: 1.6x, 2.6x, 3.6x.
- Suits and helmets are worth about as much per kg as guns (about 1,000 to 1,300 against 1,300 to 1,850). Packs about 400.
- Vendor credits (3,000 to 40,000, refill 2 days) limit cash as well.
- A sell multiplier of 0.25 leaves the 300 kg haul 6 to 13% off vanilla and the 700 kg haul 26 to 42% above it.

## Design: lower the sell price only
- One perk with one entry on entry point 0x3C (sell), function 3 (multiply), value 0.25, target condition function 372 on a form list of armour and clothing.
- Precedent (DATA): `VendorModsNeon` 0x2117CB, `VendorModsNewAtlantis` 0x20FE49, `VendorModsCydonia` 0x2117E4 and `VendorModsAkila` 0x2117F1 use 0x3C and 0x08 with function 372 on form lists.
- 0x3C is sell and 0x08 is buy (DATA): Commerce rank 1 pairs 0.95 and 1.10 with "Buy for 5% less and sell for 10% more".
- Stacks with Commerce by multiplying: rank 4 gives 1.25 x 0.25 = 0.31.
- Buy prices, item values and guns do not change.

## Rules
- Separate, optional ESM. The loot DLL works without it, and it is made by a generator script with a verifier.
- The list is explicit, so armour from other mods sells at full price unless its forms are added.

## Open
1. The perk must reach the player without a script or an override of the Player record. A start-game quest alias with an ability is unproven; the loot DLL adding it on load is the likely route, only when the ESM is present.
2. One check in the shared in-game run: the price offered for a suit falls to a quarter, a gun's does not, and buying a suit costs the same as before.
