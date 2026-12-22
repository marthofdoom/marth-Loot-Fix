# Why Starfield hides worn gear, and what has to be fixed

Sources: Starfield.esm 1.16.244 read directly, two existing mods' public descriptions. Nothing here has been seen in game yet.
No statement from Bethesda was found, so "why" is inferred. Each cause is marked with how sure we are.

## What vanilla does
- On death, each worn armour piece has a flat chance to leave a *copy* in the loot: `fEquippedArmorChanceToDrop` = 0.1.
- The worn piece itself is never listed, and the body stays dressed.

## Likely causes
1. **The body breaks when undressed (strong).** The mod "Loot Worn Armor" reports that taking a dead actor's suit leaves only a head, because the check for "is this actor shown wearing a spacesuit" is not run on the dead. Fix: make that check run for corpses.
2. **Most enemies have nothing on underneath (confirmed in data).** Counting the default template chain, NPC records with a spacesuit outfit and also a clothes outfit: Crimson Fleet 4 of 128, Ecliptic 1 of 53, Spacer 1 of 52, Va'ruun 9 of 42; UC 367 of 436. A stripped pirate is a bare body. Fix: give them under-suit clothing, decided at the moment of stripping.
3. **The economy (numbers confirmed, motive inferred).** List value and mass of one enemy's full set:
   - Crimson Fleet Assault: 9,445 credits, 15.9 mass. Ecliptic: 15,435 credits, 26.3 mass.
   - The base sell rate is 12.5% (`fVendorSellPriceMult`), so about 1,200 and 1,900 credits per body, against 10% of that today.
   Fix: the open decision below.
4. **Not every worn item is meant for the player (confirmed).** 569 of 1,017 armour records are flagged non-playable: 297 skins, 155 clothes, 29 suits, 19 helmets, 24 packs, 45 other. Two Crimson Fleet outfits' suits, helmets and packs can resolve to these. Fix: never list skins; map a non-playable item to its playable twin where one exists; otherwise leave it on the body.
5. **Phantom loot (confirmed).** The faction death lists (`LLD_*`) also roll clothes and legendary gear the enemy was not wearing. Once worn gear is lootable these are duplicates. Fix: remove only the not-worn gear rolls; leave ammo, credits and aid alone. Legendary drops need care, since that list is how players get legendaries.

## Decided (2026-12-20)
- **Economy:** item values stay vanilla and weight is the limit. The arithmetic shows a problem once loot is ferried to a ship, so an optional sell-price change was explored; it is shelved and not part of v1.0.0 (`PLAN-SELL-PRICE.md`). Damage does not matter.
- **Undressed bodies:** enemies without a clothes outfit get clothes under the suit. Those clothes are worn gear like any other.

## Compatibility seen so far
- StarUI Inventory replaces `containermenu.swf`, so our items must arrive through the normal container data, not a changed menu file.
- "Loot Worn Armor" (16455) and "Stripping Armor" (5924) do the same job: detect them and stand down. Their code is not to be used; we work from the game itself.
