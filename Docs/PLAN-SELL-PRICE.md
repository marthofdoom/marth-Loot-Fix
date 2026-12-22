# Sell price of gear: companion plan

Shelved (not part of v1.0.0): the owner dropped the sell-price change from v1 on 2026-12-21; this is kept for later work and is unsupported.

Decision (2026-12-20): prices stay vanilla and weight is the limit. Only if the arithmetic shows an economy problem is the sell price of all gear lowered, across the board. No link to damage.

## What the arithmetic says
Mid-level site, 20 enemies (site size, faction mix and carry limits are ASSUMED; values, masses and vendor credits are DATA from Starfield.esm). Loot value with every worn piece lootable, against vanilla:
- 150 kg (player alone): 1.3x. 300 kg (with companion): 1.9x. 700 kg (ferrying to the ship): 2.6x. Low levels are higher: 1.6x, 2.6x, 3.6x.
- Suits and helmets are worth about as much per kg as guns (about 1,000 to 1,300 against 1,300 to 1,850). Packs about 400.
- Vendor credits (3,000 to 40,000, refill 2 days) limit cash as well.
- A sell multiplier of 0.25 leaves the 300 kg haul 6 to 13% off vanilla and the 700 kg haul 26 to 42% above it.

## How vanilla prices a trade (READ 2026-12-21)
- One function prices every trade: 0xD834A0 (id 69504), `(seller, buyer, value)`.
- price = value x the seller's perks on entry point 0x3C x the buyer's perks on entry point 0x08.
- When the seller is the player, the price is also multiplied by `fVendorSellPriceMult`: 0.5 in the exe, 0.125 in Starfield.esm. The result is at least 1 credit.
- So vanilla pays the player 12.5% of value. Buying costs the full value, less the player's buy perks.
- Trade perks (DATA), all multiplied together:
  - Commerce ranks 1 to 4: sell x1.10, 1.15, 1.20, 1.25; buy x0.95, 0.90, 0.85, 0.80.
  - Kryx's Journal magazines, five issues: sell x1.02 and buy x0.98 each.
  - Discounts at some vendors from factions and quests (buy only): UC citizen 0.95 and 0.90, Freestar 0.90, trade ships 0.90, Cydonia 0.90, Neon 0.75, Barakova 0.75, Shattered Space 0.70.
- Skyrim for comparison: sell at value / 3.3 (Speech 0) up to value / 2.0 (Speech 100), so 30 to 50%; buy at 3.3x down to 2x.
- Vanilla Starfield already pays the player less than Skyrim: 12.5% rising to about 17% with Commerce and the magazines. Using Skyrim's rates for gear would raise its price.
- With this perk, gear sells at 0.125 x 0.25 = 3.1% of value, about 4.3% with Commerce 4 and all magazines. Guns stay at 12.5 to 17%.

## Decision (marth, 2026-12-21)
- Ship the file as an optional extra, not installed by default. The long test playthrough uses vanilla prices; switch the file on only if money piles up. Weight and vendor credits may already be enough.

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
2. One check in the shared in-game run: the price offered for a suit falls from value x 0.125 to value x 0.031 (times Commerce), a gun's does not change, and buying a suit costs the same as before. That run also confirms that the 0.125 applies when the player sells; this was read from the code and not yet seen.
