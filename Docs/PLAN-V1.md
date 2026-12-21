# Starfield Worn Loot v1: implementation plan (tier A)

Final plan, 2026-12-20. Plan only, no plugin code. Game: Starfield.exe 1.16.244.0. Address ids are from `versionlib-1-16-244-0.bin`. Every address is an RVA (image base 0x140000000).

v1 is one SFSE DLL plus one INI file, and is complete with those two. No co-save, no Papyrus. One optional plugin file may sit beside it: the sell-price ESM of `PLAN-SELL-PRICE.md` (section 3.9); the DLL never depends on it.

Marks used on every claim:

- **READ**: read in the disassembly of this exe (or, where said, of another DLL).
- **DATA**: read from Starfield.esm.
- **OBSERVED**: seen in a probe run (log-only build, runs 1 and 2).
- **INFERRED**: a conclusion not proven by any of the above. Every INFERRED item that matters is in section 11 with its check.

Sources not used: CommonLibSF, Nexus mods 16455, 5924, 4600. From SFSE only `PluginAPI.h` (MIT).

This document replaces the seat list and the design in `PLAN-HOOKS.md`. Where the two differ, this one is right.

---

## 1. The rules v1 must meet

1. Everything a dead human wears is listed and can be taken by every route: suit, helmet, pack, clothes, hats. Enemies, civilians, guards, named characters. Only non-playable items and the engine's own quest-item rule stay out. Theft and ownership stay vanilla.
2. The body is always drawn whole, and what is still worn is drawn. Suit off shows the clothes; clothes off shows skin; a helmet or pack left on stays visible. Skin shows only where nothing is worn. An untouched body never changes its look. This also holds after save and load, after leaving the cell and coming back, and for bodies stripped or killed before the mod was installed. Gear is never hidden or refused as a fallback.
3. A body that dies wearing a suit and carrying no clothes gets one set of ordinary clothes, worn under the suit. They are normal loot.
4. Item values are vanilla and there is no damage or value feature. If the economy needs it, an optional ESM lowers the sell price of all gear across the board (`PLAN-SELL-PRICE.md`); the DLL's only part in that is section 3.9.
5. Take All takes worn gear by default. One INI key turns that off for the button it can cover (section 6).
6. NPC looters may take worn gear; the body updates the same way.

---

## 2. How vanilla works, end to end

### 2.1 Listing

- **READ** `LootableCount` 0x1732350 (id 96190): the count the UI may offer is the stack total, minus one when the item is ARMO, has an equipped bit (`item+0x20 & 7`), sits on an actor that is not the player, and that actor has neither the `ShowWornItemsKeyword` (slot 0x5EFCB78) nor passes `IsArmorRack` (0xF38600, id 73733; call at 0x173245E). So a worn single piece counts as 0 and is not offered. Worn weapons are not affected.
- **READ** callers of `LootableCount`: HUD rollover item data (0x1468631, in id 86167), item card data (0x149DC6E, in id 87007), quick-loot take (0x147D358, in id 86514), container menu filter (0x1EAE18A, in id 113674), container transfer (0x1EB056A and 0x1EB0624, in id 113697), NPC loot visitor (0xB614B5, in id 63549). **OBSERVED**: the HUD callers run on several threads with the corpse's read lock held; **READ**: the quick-loot handler holds the write lock.
- **READ** `IsItemShownInUI` 0x17321A0 (id 96189) has its own clause for worn ARMO (0x1732205 to 0x1732260): it asks for the *owner* stored on the item's stacks (0x640030, id 48527, which walks the stacks' extra data). Only when that owner is an actor reference other than the player does the clause hide the item (unless the owner has flag bit 26 at `+0x208`, or is an armour rack). **OBSERVED**: on corpses the owner was "none" in every logged call (the seat ran 283 times in run 2). It is an ownership rule and v1 leaves it alone.
- **READ** the same function keeps non-playable forms out (vfunc +0x130) and applies the quest-item test (0x63FAF0, id 48520). Untouched.
- **READ** container menu filter 0x1EADF60 (id 113674): mode 2 shows everything; mode 1 hides worn pieces unless `IsArmorRack` (call at 0x1EAE022); other modes use `LootableCount`. **OBSERVED**: a corpse opens in mode 0.

### 2.2 Taking

- **OBSERVED** every player loot route ends in `Actor::RemoveItem` 0x19480B0 (id 101136): quick-loot TAKE, the container menu, Take All.
- **READ** `Actor::RemoveItem` unequips only a living non-player actor's weapon, and only after the base removal. It never unequips armour on a corpse.
- **READ** the container transfer 0x1EB01A0 unequips first (toggle wrapper 0x19A3330 at 0x1EB136B) when the piece is worn and the whole stack is leaving. The quick-loot take 0x147D0B0 does not.
- **READ** the removal request carries a stack handle at `data+0x18` (0xFFFFFFFF = none). `ResolveItemHandle` 0xB84890 (id 63893) turns it into the address of the entry inside the owning reference's inventory list (it takes that reference's read lock itself; the engine calls it at 0xB8972B while holding the write lock, so that nesting is allowed).

### 2.3 The 10% copy

- **READ** `DeathDropWornArmor` 0x18DA660 (id 100459) rolls once per worn item (call at 0x18DA76D to 0x18DA910, id 100460) and adds an unworn copy on success. **OBSERVED**: once per death, at life state 1; also called for worn weapons; a resurrected actor that dies again gets a new roll.

### 2.4 Drawing the body

- **READ** each actor has a 5-bit mask cached at `[[actor+0x228]+8]+0x570`: 1 suit, 2 helmet, 4 pack, 8 body apparel or naked skin, 0x10 head apparel. The keyword for each bit comes from a table at 0x4A50F60 (id 360264); the keyword slots are 0x5F00800, 0x5F00858, 0x5F008B0, 0x5F00908, 0x5F00960 (ids 910853, 910855, 910857, 910859, 910861).
- **READ** `ApplyWornVisibility` 0x18E6770 (id 100540) walks every armour-backed part of the body and, through 0x18E6A80 (id 100541), shows a part when it has a keyword whose bit is set in the cache and hides it otherwise. It sets the flag both ways, so one later call with a right mask repairs everything.
- **READ** the mask function 0x18E5650 (id 100538, Actor vtable slot 0x134): for a dead actor with a non-zero cache it returns the cache unchanged. Otherwise it computes: suit, helmet and pack from condition forms and worn keywords; bit 8 exactly when bit 1 is clear (0x18E61B4); bit 0x10 exactly when bit 2 is clear (0x18E61A1); helmet and pack only when the suit bit is set (0x18E61ED, 0x18E61C7).
- **READ** every writer of the cache stores what that function returns: the unequip core (0x19A2386 to 0x19A23DC), the 3D update helper 0xB718D0 (id 63676), 0x195C3F0, 0x1A83C40, 0x1A845F0, 0x1A850A0. A second group (0xC3B320, 0xDB7DD0, 0xE109D0, 0x15CB6E0, 0x15D1DB0, 0x1600450, 0x16342C0, 0x18C5BA0, 0x1EAC0E0) copies the *player's* mask onto a preview actor; it does not concern corpses.
- **READ** some code reads the cache directly, not through the function: `ApplyWornVisibility` itself, 0x18E6660 (id 100539), and two selectors used while a model is being built, 0xBA7600 (id 64353) and 0xB9F690 (id 64269). Both selectors pick, from a list of variants that each carry a mask, the first variant whose mask is 0 or overlaps the cache. 0xBA7600 is called from reference and actor 3D build code (0xB55290, 0xB59690, 0x18F2F40, 0x190CA40, 0x190D5C0, 0x193DC40); 0xB9F690 from 0x12E6190. **INFERRED**: they run on loader or job threads, like the rest of model building.
- **READ** the mask is part of the save. Process save 0x19EBC80 (id 102298) writes the 4 bytes at 0x19ED082; process load 0x19EE230 (id 102299) reads them back at 0x19EF2B5 to 0x19EF2CD. That load is called from the actor's load function 0x1917E40 (id 100858) at 0x19180CE, after the base reference load (0xB29990, id 63187).

So the cause of the "floating head" is one thing: **the mask is frozen at death**. Strip a corpse and the cache still says 7 (suit, helmet, pack); nothing with those keywords is left, and the clothes and skin (bit 8) stay hidden. **OBSERVED**: stripped corpse shows a head only; clothes equipped on it are not drawn; the cache stays 7; the living draw both.

### 2.5 What happens at a load (question 1)

- **OBSERVED** for each dead body, on a loader thread (not the main thread): the cache is 0; the actor's reset function 0x18F8170 (id 100708, call at 0x18F8369) unequips its pack, suit and helmet through the unequip core, which stores a freshly computed 0x18; about a second later the cache is 7 again.
- **READ** nobody computes that 7. It is the value frozen at death, written into the save and read back by 0x19EE230. This holds for bodies stripped before the mod existed: their save says 7.
- **READ** Engine Fixes does not change this (section 8).

### 2.6 Unequip and equip on a dead actor (question 2)

- **READ** the unequip core 0x19A20C0 (id 101949) has no dead test. **OBSERVED**: it runs on dead actors on the main thread and on loader threads.
- **READ** its worker 0x19A47D0 (id 101961) asks for a body rebuild (0x1948AD0, id 101143, called at 0x19A5390 and 0x19A53F0) for every armour piece it takes off, whatever the mask is. The only gates are a flag in its arguments and "has 3D". 0x1948AD0 itself has no dead test. So taking clothes off a body whose mask is already 0x18 still triggers a rebuild; the mask comparison that follows in the core only decides whether `ApplyWornVisibility` and the update queue 0x35ABA0 are called as well.
- **READ** the skin is not an inventory item. It is the race's skin armour (**DATA**: `Skin_Naked` 0xD64 on `HumanRace` 0x347D carries `ArmorTypeApparelOrNakedBody` 0xE048C), so it is a body part governed by bit 8 like clothes.
- **READ** the equip worker 0x19A66B0 (id 101963) calls the same rebuild requests (0x19489E0, 0x1948AD0) and has no dead test. **OBSERVED**: clothes can be equipped on a corpse (flag set), they are only not drawn while the cache is 7.
- **INFERRED**: with the cache at 0x18 a corpse draws skin, and draws clothes that are equipped. The parts are governed by the same code as for the living, but no run has shown it on a corpse. This is the riskiest point and is build stage 1 (section 7) and check R1 (section 10).

### 2.7 Life states (question 8)

- **READ** `IsDead` 0x18E4540 (id 100522) reads `(u32[actor+0xF8] >> 17) & 0xF`. With its flag set (the form the mask function uses) it accepts 1, 2 and 5. With the flag clear it also accepts 7. **OBSERVED**: 1 at the death drop, then 2; an unconscious actor is 3.
- v1 treats only 1, 2 and 5 as dead. Whatever state an essential actor in bleedout has, it is not one of those unless the engine itself freezes that actor's mask as dead. **INFERRED**: bleedout is 7 (the one state the flag excludes). Check R9 logs it; the design does not depend on the answer.

### 2.8 Quick loot buttons (question 9)

- **OBSERVED** with StarUI HUD: TAKE (E), TAKE ALL (Shift+E), TRANSFER (R, which opens the container menu, where R is Take All).
- **DATA** (the game's own HUD file, read by the coder): vanilla quick loot has no Take All button. The button is StarUI HUD's.
- **READ** StarUI's button sends the ordinary "item pressed" event once per row; each arrives at the quick-loot handler 0x147CC10 and goes through 0x147D0B0 exactly like a single TAKE. Nothing tells the two apart.
- Without StarUI HUD there is TAKE and TRANSFER only; Take All exists in the container menu.

---

## 3. Design

Seven seats, one predicate, two small main-thread jobs. All seats verify before any is written; if one fails, **none** is installed and the log says so in one loud line. A half-installed mod would list gear and then draw floating heads.

### 3.1 `Eligible(actor)`

Pure reads, no lock, no allocation, no logging. Safe on any thread under any lock.

1. `actor` not null, form type 0x4B, not the player (0x5F43230, id 922868) and not the second player pointer (0x5E61438, id 883420).
2. Life state `(u32[actor+0xF8] >> 17) & 0xF` is 1, 2 or 5.
3. Human: the actor's keyword test (`actor+0x68`, vfunc +8, the call the engine makes at 0x173242B to 0x1732454) with `ActorTypeHuman` (KYWD 0x0025E194, resolved once after data load). **DATA**: `HumanRace` carries that keyword. **INFERRED**: the actor's test sees race keywords (check R2: a dead pirate lists its suit).
4. `bEnabled`.

Faction, name, essential flag and hostility are not looked at: civilians, guards and named characters are all eligible once dead.

### 3.2 Listing: seats S1 and S1b

Both replace a call to `IsArmorRack(actor)` with:

```
return original(actor) || (!t_skipWorn && Eligible(actor));
```

An eligible corpse is treated like an armour rack, which is the engine's own way of saying "worn pieces count". `t_skipWorn` is a thread-local set only by S6 (section 3.6).

The replacement reads only actor fields, so the lock state of the caller does not matter (question 4). S1 serves the HUD list, the item card, the quick-loot take, the container list and transfer, and the NPC loot visitor. S1b serves the container menu's mode 1. A corpse opens in mode 0 (**OBSERVED**), where S1 is enough; S1b is there so that no other way of opening the menu on a body can hide worn gear.

### 3.3 The body: seat S5, the repair job, seat SL (questions 1 and 3)

**Decision: correct the value the mask function returns; never zero the cache.** Zeroing was rejected: the direct readers in 2.4 would see 0 in between, `ApplyWornVisibility` treats 0 as "not computed", and a fresh computation could change the look of an untouched body.

**The rule for the dead.** S5 is an entry detour on the mask function. It calls the original, then for an `Eligible` actor replaces a non-zero result `m` by `c`:

```
S, H, P, A, T = WornCount(actor, kw) != 0 for suit, helmet, pack, body apparel, head apparel
fallback = S && !(m & 1) && !A      // suit was hidden at death and the clothes shown in its place are gone
suit   = S && ((m & 1) || fallback)
helmet = H && ((m & 2) || (fallback && !T))
pack   = P && ((m & 4) || fallback)
c = suit | helmet<<1 | pack<<2 | (suit ? 0 : 8) | (helmet ? 0 : 0x10)
```

In words:

- A piece that was shown at death stays shown for as long as it is worn, whether or not the suit is still there. Suit taken, helmet and pack left: `0x0E` (helmet, pack, clothes or skin).
- A piece that was hidden at death stays hidden while the body is as it was. So an untouched body never changes: a worn piece keeps its bit, and no bit is added.
- When the suit was hidden at death and the clothes shown in its place are taken, the suit the body still wears is shown, with its pack, and with its helmet unless a hat is worn. Skin appears only when neither suit nor clothes are worn.
- A helmet hidden at death under a hat stays hidden if only the hat is taken: the head is then bare, which is what the engine draws for a hidden helmet. This is the one place a worn piece is not drawn, and it is the look the body died with.
- The rule gives the same answer when applied again to its own result, so it does not matter how often the engine stores it.

Why the pieces draw without the suit bit: **READ** `ApplyWornVisibility` shows a part when the part's own keyword bit is set; it does not look at bit 1 (0x18E6A80). The "helmet and pack need the suit" link exists only inside the live computation, which the dead do not use. **OBSERVED**: a pack equipped on a stripped corpse was drawn with no suit worn. The two model-build selectors match any overlapping bit. A helmet without a suit is **INFERRED** from the same code; check R3.

`WornCount` is 0xB6B750 (id 63619), called exactly as the mask function calls it at 0x18E5C06, 0x18E5C3D and 0x18E5C74: `u32 (ref, keyword, false, true, nullptr)`. The mask function's own live path makes these calls from the same callers and threads, so the detour adds no new context. It is skipped when `m` is 0.

Because every writer stores the function's result (2.4), the engine itself now keeps the cache right: the unequip core sees "result differs from cache", stores it, calls `ApplyWornVisibility` and queues the update, in its normal order, on its own thread. Stripping a piece needs nothing more from us.

**After a load.** SFSE 0.2.21 does not send load or save messages, so nothing here uses them. Only the per-frame main-thread task is used.

What makes the rule safe during a load is the order inside the actor's own load function, **READ**: the inventory is replaced first (0x19180B7, base load; the swap at 0xB29EE4 to 0xB29F16 runs under the inventory write lock, which `WornCount` goes through), the saved mask is restored second (0x19180CE). No equip call follows anywhere in the load path (actor load, base load, process load and the inventory helpers were checked), so the worn flags come with the inventory (**INFERRED** from that absence; R0 and R5 show it). Therefore: **whenever the cache holds a saved mask, the saved inventory is already in place.** Before that point the cache is 0 or a value from the actor's reset; anything computed from it is overwritten by the restore.

- **SL** is a call-site seat on the process load (0x19180CE), on the loader thread. After the original returns it reads the restored cache and, if it is non-zero, pushes the actor's form id into the repair queue. It decides nothing.
- **Repair job** (main thread, every frame). For each queued id: look the actor up (0x5DE3B0, id 47401). If it is `Eligible` and has process and cache: compute `c`; if it differs from the cache, do what the engine does at 0x19A239F to 0x19A23EC: store `c`, call `ApplyWornVisibility(actor)` (it returns at once when there is no 3D), then queue the 3D update (0x35ABA0, id 38129) with the reference-count steps the engine wraps around that call (add at 0x19A23C2, release through 0x384600, id 38742). Then drop the entry.
- **Not ready yet.** The life state is put back a few instructions after SL (0x191814B to 0x191815B), and the engine may finish the actor later. So an entry that is not yet `Eligible` is kept and tried again each frame, for at most 600 frames; then it is dropped. The queue holds 2048 ids; when full the oldest goes. Nothing is lost by a drop: S5 pushes the id again whenever the engine asks for that body's mask and the answer differs from the cache.
- **What the job may touch.** It reads the life state, the cache and, through `WornCount`, the inventory under the engine's lock; it writes the 4-byte cache; it calls two functions the engine calls on arbitrary actors from job threads. The engine itself polls the mask of bodies from job threads while a load is running (**OBSERVED**), so the job brings no access the engine does not already make. If the job stores before the restore, the restore overwrites it and SL queues the actor again.
- **By the time the body is seen.** The body's 3D is built after its data is loaded, and that build goes through 0xB718D0, which stores the function's corrected result and applies it (**INFERRED** that every build does; R6). The job is the net behind that and normally runs first, on the first frame after the actor is ready. Bodies from before the mod are repaired the same way; nothing needs to have been recorded about them.

Leaving the cell and returning: if the engine keeps the process, the cache is already right. If it drops the process, the cache starts at 0 and the engine computes a fresh mask, as vanilla does. Either way the next build stores the corrected result.

### 3.4 Taking: seat S9 (question 5)

Entry detour on `Actor::RemoveItem`. `u32* (Actor* self, u32* outHandle, RemoveItemData* data)`; data: `+0` object, `+8` instance, `+0x18` stack handle, `+0x1C` count.

```
if (Eligible(self) && data && data->object is ARMO) UnequipIfLeaving(self, data);
return original(self, outHandle, data);
```

`UnequipIfLeaving`, under the actor's write lock (`actor+0xA8`; recursive for the owning thread, and the quick-loot route already holds it):

1. **With a handle** (`data+0x18 != 0xFFFFFFFF`): resolve it with 0xB84890. Accept the result only if it points inside this actor's list (`[actor+0xA0]`: count `+0x28`, entries `+0x30`, 0x28 bytes each). That entry is the one leaving. If it is worn (`flags & 7`) and `count >=` its stack total, unequip it.
2. **Without a handle**: collect the entries with the same object (and the same instance pointer when the request names one). If one of them is worn and the requested count is larger than everything unworn among them, unequip the worn one. This is deliberately on the safe side: where an old 10% spare shares the form, the body may lose the piece from view one take early, never one take late.
3. Unequip = the core, 0x19A20C0: `(manager = *(0x61E2540), actor, &{object, instance}, nullptr, 0, 1 /*force*/, 1, 0, 0)`, the argument set three engine callers use (0x15F8E6F, 0x1A66FC7, 0x1AEB788). Force skips the "may this be unequipped" test and the hand-over to the AI process, so the piece is off before the removal runs. The `{object, instance}` pair is copied from the entry with the instance reference taken and released the way the worker does at 0x19A522F to 0x19A5351.

The core then refreshes the mask through S5 as described. Old 10% spares are matched exactly when the UI passes a handle, and conservatively when it does not.

The detour is on the function, not on a vtable slot, so the four direct callers and the PlayerCharacter and MenuActor tables are covered too. `Eligible` excludes the player and the living at the first test.

### 3.5 Death: seat S7 and the clothes job (question 7)

S7 replaces the 10% roll:

```
if (item && item->object is ARMO && Eligible(ctx->actor)) { QueueClothes(ctx->actor->formID); return 1; }
return original(ctx, item);
```

Returning 1 skips the copy: the worn piece itself is loot now, a copy would be a duplicate. Weapons keep the vanilla roll. The thunk runs under the read lock and does nothing but the test and a queue push.

**Clothes job** (main thread, per-frame task), for each queued id, under the actor's write lock:

1. Skip unless `Eligible` and `bGiveClothes`.
2. Walk the list. `suit` = a worn ARMO with the suit keyword. `apparel` = any ARMO entry, worn or carried, whose form has the body-apparel keyword (slot 0x5F00908). Form keyword test: `form+0x230`, vfunc +8, as at 0x18E5826.
3. No worn suit: done. The body shows what it wears.
4. `apparel` exists and one is worn: done. Exists but none worn: equip the first (this also puts a piece rolled by the death list to use, section 3.10). **Never add a second set.**
5. None: pick a form (3.7), build the item (0x63E4E0, id 48502: `(out, actor, form, nullptr, 1)`), add it (0x643360, id 48566: `(list, &item, 0, true)`), clean the temporary up the way the death drop does (0x18DA877 to 0x18DA8C1), unlock, send the inventory-changed notice (0xB5C350, id 63520: `(actor)`, after the unlock as at 0x18DA85F), then equip.
6. Equip = 0x19A2780 (id 101951): `(manager, actor, &{object, instance}, nullptr, 0, 0, 1, 0, nullptr)`, the engine's pattern at 0x19A38BD. The sixth argument stays 0: non-zero would mark the piece "cannot be unequipped".

Under the suit the clothes are hidden by the mask (bit 8 clear), so the body looks vanilla until the suit comes off.

**One set per body, with nothing stored.** The only trigger is the death event, and the only test is what is in the inventory at that moment:

- Normal death: one set.
- Save and load: the clothes are inventory; the engine saves them.
- Clothes taken, suit left on, body looted again later: nothing happens; no death event.
- Resurrected and killed again with the clothes still carried: step 4, no second set.
- Console `resurrect`: **OBSERVED** it runs the actor's reset (0x18F8170), which the engine follows by handing out the outfit again, a second suit included (**INFERRED** for the hand-out; check R7). The second death then gives one set for that new outfit, in step with what the engine itself duplicates.
- Known limit, stated plainly: a player who takes the clothes, revives the same body *without* a reset and kills it again while it still wears the suit gets a second set. Closing that needs a stored record, which v1 does not keep.
- **Bodies that died before the mod was installed get no added clothes.** There is no death event for them and no way to tell "never had clothes" from "clothes already taken". Their suit comes off to their own clothes if they have any, otherwise to skin. Their mask is repaired like any other (3.3).

### 3.6 Take All: seat S6

Call-site seat on the container menu's per-item Take All worker (0x1EAF3D2). With `bTakeAllTakesWornGear=1` (default) it only calls the original. With 0 it sets `t_skipWorn` around the call, so S1 gives the vanilla answer for that pass and worn pieces stay on the body.

What the key covers: **the container menu's Take All** (reached with TRANSFER, then R). What it cannot cover: **StarUI HUD's quick-loot TAKE ALL (Shift+E)**, which always takes worn gear, because the game receives it as single takes (2.8).

### 3.7 Which clothes

Chosen from the worn suit's form, which is in hand and independent of any mod. A build-time script reads Starfield.esm and writes `SuitFamilies.inc`: sorted `{suit form id, family}` pairs by editor-id family. Run time: binary search.

| Suit family (**DATA**) | Clothes pool (playable ARMO, **DATA**) |
|---|---|
| CrimsonFleet | 0x0016D50B `Clothes_CrimsonFleet_SpacePirate_02`, 0x0022766D `Clothes_CrimsonFleet_Space_Crew_01` |
| Ecliptic, Mercenary, BountyHunter | 0x00228826 `Clothes_First_Mercenary_01` |
| Varuun (Zealots) | work clothes (the default pool). **DATA**: the base game has only the ambassador's outfit as Va'ruun clothes (0x00227CA2, and a named character's variant 0x000055EB); neither fits a zealot. |
| Miner, SpaceTrucker, Explorer, Recon, Navigator, Mark1, Assault and the rest | 0x0001D1D7 `Clothes_Miner_Jumpsuit`, 0x0001D1D9 `Clothes_Miner_Jumpsuit_OpenJacket`, 0x0009B72F `Clothes_Miner_Jumpsuit_Shirt`, 0x00077810 `Clothes_UtilityOveralls_Mechanic_01` |
| default (unknown or modded suit) | 0x0001D1D7 |

Pick = `pool[actor form id % pool size]`. At use each id must resolve to an ARMO that is playable (vfunc +0x130) and carries the body-apparel keyword; a bad id is dropped with a log line; an empty pool falls back to the default; an empty default turns clothes off and says so.

Other mods' factions (PoI Faction Diversity was checked: it adds no ARMO) wear vanilla suits and get the pool of that suit's family. No form id of any mod is referenced.

### 3.8 NPC looters

**READ** the NPC loot visitor (id 63549) asks `LootableCount`, so S1 shows it worn gear on eligible corpses. **INFERRED**: its removal goes through `Actor::RemoveItem` like every player route; then S9 and S5 update the body. Check R11.

### 3.9 The optional sell-price ESM

`PLAN-SELL-PRICE.md` describes an optional ESM with one perk that lowers the sell price of gear. The perk has to reach the player without a script and without overriding the Player record. The DLL can do that, and only when that ESM is loaded:

- **READ** the Papyrus `Actor.AddPerk` native is 0x1FC48E0 (id 116659). Its work is one call: 0x1954810 (id 101220, first bytes `48 89 5C 24 08 44 88 4C`), `(Actor*, BGSPerk*, u8 0, u8 5, bool 1)`. That function takes the actor's perk lock itself (`actor+0x36C`) and finds an existing entry with 0x1955080 (id 101224), `entry* (Actor*, BGSPerk*)`. The meaning of the constants 0 and 5 is **INFERRED** (rank and a source code); they are passed as the native passes them.
- Safe moment: the per-frame main-thread task, once the player pointer is set and the player is not being loaded (same readiness idea as the repair job: try each frame until it succeeds once per session). Add only when 0x1955080 returns null. Perks are saved with the player, so later sessions find it already there.
- **Not pinned**: how to find the perk form of an optional file. Its form id depends on the load order, and no lookup by file name or editor id has been read yet. That one read (or a fixed, reserved form id agreed with the ESM's generator) is owed before this part is coded. Until then the DLL does nothing here and logs nothing.
- If the ESM is absent the DLL behaves exactly as described everywhere else in this plan.

### 3.10 Death-list loot that was never worn

**DATA** (Starfield.esm, the faction death lists):

| Death list | Clothes or armour it rolls besides the legendary list |
|---|---|
| `LLD_CrimsonFleet`, `LLD_Ecliptic`, `LLD_Spacer` (and the Ecliptic boss list) | one piece from 59 generic civilian clothes, 10% of deaths (`LL_Loot_Clothes_FactionsWithSpacesuits_Generic_ChanceNone`, chance none 90). Spacers also a book, 25%. |
| `LLD_Varuun`, `LLD_UCMarine`, `LLD_Freestar`, `LLD_TheFirst`, `LLD_BountyHunter`, `LLD_Syndicate`, `LLD_Scum`, `LLD_UCMarineSysDef` | none (`LLD_Varuun` holds the legendary list and nothing else; the others were checked only for the clothes list and the legendary list) |

- No death list rolls a suit, helmet or pack of its own. The only not-worn gear outside the legendary path is that 10% clothes piece.
- Legendary gear for human enemies comes from one list, `LL_Loot_Legendary_Human_Actors_AnyFaction` (0x00034C7D), which every death list above includes: a 2% roll for anyone, plus a branch without that chance (**INFERRED**: for special enemies, by a condition not parsed), both leading to legendary item records by rank. **DATA**: nothing but these death lists refers to it, so for enemy drops it is the only source.

Decision: **the death lists are left alone.** The legendary roll is the player's source of legendaries and makes a separate legendary item, not a copy of a worn piece. The clothes roll is ordinary loot of the kind earlier titles put on bodies, and where it lands the clothes job wears it under the suit instead of adding a set (3.5 step 4), so those bodies carry one set, not two. Removing it would mean overriding four list records in a plugin, for a 10% case that already resolves itself. The real duplicate was the 10% copy of worn armour, and S7 removes that natively.

### 3.11 Other mods that do the same job

Recorded decision: if "Loot Worn Armor" (Nexus 16455) or "Stripping Armor" (Nexus 5924) is present, this mod stands down (installs nothing, one loud log line). Those mods were not opened, so their file names are not known to this plan. Detection has three layers:

1. **By name.** Two INI keys, `sRivalDlls` and `sRivalPlugins`, hold file names. At `PostDataLoad` (all SFSE plugins are loaded by then) each DLL name is tested with `GetModuleHandleW`; each plugin name is looked for as an active line in the game's `Plugins.txt`. The shipped defaults must be filled in from the two mods' public file lists before release; that is a look at a download page, not at their code.
2. **By effect on data.** After data load, if `HumanRace` already carries the `ShowWornItemsKeyword` (slot 0x5EFCB78), some plugin has made worn gear lootable by data: stand down.
3. **By effect on code.** The seat check already refuses to install over changed bytes at any of the seven seats, which catches a DLL that patched the same places.

---

## 4. Seats

All code seats are verified id, then RVA, then bytes, then (for call sites) the call target, before anything is written.

| Seat | Kind | Where | Original bytes | Callee / signature |
|---|---|---|---|---|
| S1 | call site | id 96190 + 0x10E = 0x173245E | `E8 9D 61 80 FF` | id 73733 `bool (Actor*)` |
| S1b | call site | id 113674 + 0xC2 = 0x1EAE022 | `E8 D9 A5 08 FF` | id 73733 `bool (Actor*)` |
| S5 | entry detour | id 100538 = 0x18E5650 | `48 89 4C 24 08` | `u32 (Actor*)` |
| S9 | entry detour | id 101136 = 0x19480B0 | `48 89 5C 24 10` | `u32* (Actor*, u32*, RemoveItemData*)` |
| S7 | call site | id 100459 + 0x10D = 0x18DA76D | `E8 9E 01 00 00` | id 100460 `u32 (Ctx*, InventoryItem*)`; `Ctx+0` = Actor* |
| S6 | call site | id 113690 + 0x2C2 = 0x1EAF3D2 | `E8 89 7B 00 00` | id 113792 `u32 (list*, cursor*, ctx*)` |
| SL | call site | id 100858 + 0x28E = 0x19180CE | `E8 5D 61 0D 00` | id 102299 `(process*, Actor*, buffer*)`; return value passed through untouched |

**OBSERVED**: S1, S5, S6, S7 and S9 were installed as pass-through probes next to Engine Fixes without trouble; the S1b site was verified but not written. SL is new.

Engine functions called (first bytes checked before first use):

| Name | id | RVA | First bytes |
|---|---|---|---|
| WornCount | 63619 | 0xB6B750 | `48 89 5C 24 10 44 88 4C` |
| ApplyWornVisibility | 100540 | 0x18E6770 | `40 55 53 56 57 41 54 41` |
| Queue3DUpdate | 38129 | 0x35ABA0 | `48 89 5C 24 08 57 48 83` |
| ReleaseRef | 38742 | 0x384600 | `48 89 5C 24 08 48 89 74` |
| ResolveItemHandle | 63893 | 0xB84890 | `48 89 5C 24 08 55 56 57` |
| UnequipCore | 101949 | 0x19A20C0 | `48 89 5C 24 18` |
| Equip | 101951 | 0x19A2780 | `48 89 5C 24 18 48 89 4C` |
| WriteLock | 123863 | 0x22CC3D0 | `48 89 6C 24 18 56 57 41` |
| WriteUnlock | 35983 | 0x2C45A0 | `8B 41 04 48 8B D1 48 83` |
| MakeItem | 48502 | 0x63E4E0 | `48 89 5C 24 10 48 89 4C` |
| AddEntry | 48566 | 0x643360 | `48 89 5C 24 08 44 88 4C` |
| DestroyStacks | 48556 | 0x6424E0 | `40 56 57 41 56 48 83 EC` |
| InventoryChanged | 63520 | 0xB5C350 | `48 89 5C 24 20 55 56 57` |
| LookupFormByID | 47401 | 0x5DE3B0 | `89 4C 24 08 53 48 83 EC` |

Data: player 0x5F43230 (id 922868); second player pointer 0x5E61438 (id 883420); equip manager 0x61E2540 (id 938503); item-handle registry 0x5E608C0 (id 883301); keyword slots suit 0x5F00800 (910853), helmet 0x5F00858 (910855), pack 0x5F008B0 (910857), body apparel 0x5F00908 (910859), head apparel 0x5F00960 (910861). Each slot must hold a form of type 4 (keyword) after data load, or the mod stands down.

Offsets: actor form id `+0x28`, form type `+0x2E` (ARMO 0x22, actor reference 0x4B, keyword 4), keyword interface `+0x68`, inventory list `+0xA0`, its lock `+0xA8`, life state in `+0xF8`, process `+0x228`, cached mask `[process+8]+0x570`. Inventory entry: object `+0`, instance `+8`, stack count `+0x10`, stacks `+0x18` (16 bytes each, count at `+8`), flags `+0x20`.

---

## 5. Behaviour, case by case

"Listed" means in quick loot and in the container menu. "After reload" also covers leaving the cell and returning.

| Who / state | What is listed and takeable | What is seen | After reload |
|---|---|---|---|
| Dead enemy in suit, untouched | suit, helmet, pack, the added clothes, weapons, everything else | suit, as vanilla | same |
| Suit taken, helmet and pack left on | the rest | clothes, with the helmet and the pack still on (mask 0x0E) | same |
| Helmet taken, suit on | the rest | suit, bare head or hat | same |
| Pack taken, suit on | the rest | suit without pack | same |
| Clothes taken, suit on | the rest | suit | same |
| Suit and clothes taken | the rest | skin | same |
| Dead civilian, guard or named character in clothes | clothes, hat, everything else | as vanilla; skin once the clothes are taken | same |
| Dead human in suit who already had clothes | all of it | suit, then own clothes; nothing added | same |
| Died with the suit hidden (clothes shown, suit worn, mask 0x18), untouched | suit, helmet, pack, clothes | exactly as it died: clothes | same |
| Same body, clothes taken | the rest | the suit it wears, with pack, and helmet unless a hat is worn; never skin | same |
| Same body, hat taken only | the rest | bare head (the helmet stays hidden as at death) | same |
| Same body, suit taken, clothes left | the rest | clothes | same |
| Body killed before the mod, suit on | suit, helmet, pack, own clothes if any | suit; then own clothes or skin | same |
| Body stripped before the mod (floating head) | what is left | whole: clothes or skin, plus anything still worn, as soon as the body is drawn after the load | same |
| Body with an old 10% spare of its worn piece | both; taking the spare leaves the body dressed when the UI passes a stack handle, otherwise the body may undress one take early | always whole | same |
| Resurrected, killed again, clothes still carried | all; no second set | as above | same |
| Console `resurrect`, killed again | the new outfit plus one set for it | as above | same |
| Unconscious (3), bleedout, any living actor | vanilla | vanilla | vanilla |
| Robots, creatures, turrets | vanilla | vanilla | vanilla |
| Mannequins and armour racks | vanilla (already show worn gear) | vanilla | vanilla |
| Quest items, non-playable pieces, skin | never listed (engine rules) | n/a | n/a |
| Owned gear | listed; taking it is theft exactly as vanilla decides | n/a | n/a |
| Container menu Take All, key = 1 | takes everything, worn gear included | skin | same |
| Container menu Take All, key = 0 | leaves worn pieces; single takes still work | still dressed | same |
| StarUI quick-loot TAKE ALL | takes everything, whatever the key says | skin | same |
| NPC looter takes a worn piece | n/a | body updates as for the player | same |

---

## 6. INI

`StarfieldWornLoot.ini`, read once at load. A missing file or key means the default.

| Key | Default | Meaning |
|---|---|---|
| `bEnabled` | 1 | 0 installs nothing. |
| `bTakeAllTakesWornGear` | 1 | 0: the container menu's Take All leaves worn pieces on the body. Does not affect StarUI HUD's quick-loot TAKE ALL. |
| `bGiveClothes` | 1 | 0: no clothes are added at death. A suit then comes off to the body's own clothes or to skin. |
| `sClothes_CrimsonFleet`, `sClothes_Mercenary`, `sClothes_Varuun`, `sClothes_Work`, `sClothes_Default` | section 3.7 | Comma-separated form ids replacing a pool. |
| `sRivalDlls`, `sRivalPlugins` | filled before release (3.11) | File names of mods that do the same job. If one is present the mod stands down. |
| `bLogChecks` | 0 | 1: one log line per event named in section 10. |

There is no key that hides or refuses worn gear while the mod is enabled.

---

## 7. Build order, by file

Stage 1 is the riskiest claim (a corpse draws skin and clothes once its mask is right) and ships nothing else, so a failure costs one small build.

**Stage 1: the body.**
1. `Seats.h`, `Seats.cpp`: the tables of section 4; "all verify or none install".
2. `Game.h`: the offsets of section 4.
3. `Eligible.h/.cpp`: section 3.1.
4. `MaskFix.h/.cpp`: S5 with the rule for the dead, the repair queue and job (retry and expiry as in 3.3), SL. No SFSE load or save messages are used.
5. `tests/HostTest`: the rule over all 32 masks times the 32 worn combinations, asserting: (a) applying it twice equals applying it once; (b) a worn piece whose bit was set keeps it; (c) with nothing taken since death (every set bit's piece worn, and body apparel worn whenever bit 1 is clear) the result equals the input; (d) bit 8 is the inverse of bit 1 and bit 0x10 of bit 2; (e) skin (bit 8 with no body apparel) only when no suit is worn; (f) the named cases 7 to 0x0E, 0x0E to 0x1C, 0x18 to 7. Also `Eligible` over fake memory and the queue's retry and expiry.
6. Stage gate: R0 and R1 of section 10 need only this stage (console `unequipall` and `equipitem` on a corpse, one load). The default is still one run of the full build with R0 and R1 first; stopping here for an early look is optional.

**Stage 2: loot.**
7. `Loot.h/.cpp`: S1, S1b, S9 with `UnequipIfLeaving`.
8. Host tests for the entry search: handle inside and outside the list, count below and at the total, spare with the same form, instance mismatch.

**Stage 3: death.**
9. `tools/gen_suit_families.py` and `SuitFamilies.inc`.
10. `Clothes.h/.cpp`: S7, the clothes queue and job, pools.

**Stage 4: options.**
11. `Settings.h/.cpp`: the INI. S6 in `Loot.cpp`.
12. `Main.cpp`: wiring, the per-frame task, the rival check of 3.11, one summary line at start.
13. The probe code stays in the tree behind a build flag and is off in the release build.

---

## 8. Traps and conflicts

**Engine Fixes** (its DLL was disassembled for compatibility only).
- **READ** it replaces Actor vtable slot 0x134 (0x4CB9BE8), but only if the slot still holds the vanilla pointer; otherwise it reports an error and its fix is lost. **v1 must never write that slot.** S5 is a detour on the function itself; Engine Fixes calls the original through the pointer it saved, so every call still passes S5 (**OBSERVED** with the probe).
- **READ** its replacement returns the original's value unchanged on every exit; it skips the player and form id 0, and its extra work (side effects only) runs for a narrow set of actors tied to the player (**INFERRED** from its tests: companions). The value a dead stranger gets is the original's.
- **READ** it also polls the player's cached mask. Not our concern.

**Other traps.**
- No SFSE save or load message exists in 0.2.21. Anything that needs "after the load" must be a per-actor test in the per-frame task (3.3).
- S5's rule must stay idempotent and must never use state of its own: the engine stores its result and feeds it back as the next input.
- The repair job must not drop an actor just because it is not yet dead-and-ready; the life state is restored after SL. Retry, then expire.
- Do not add to an inventory inside a loot call. The quick-loot and transfer code holds pointers to entries across `RemoveItem`. All adding is done by the clothes job on the main thread.
- The mask function is hot (about 24 calls a second, **OBSERVED**) and runs on many threads. S5 does no logging, no allocation and takes no lock of ours; the queue push is a fixed ring with an atomic index.
- `Eligible` must stay lock-free: S1 runs under the read lock on HUD threads and under the write lock in quick loot.
- S9 calls the unequip core on whatever thread called `RemoveItem`. The engine does the same (container transfer, load reset on loader threads, **OBSERVED**).
- The container transfer already tries to unequip through the toggle wrapper, which can refuse (locked piece, keyword cases) or hand the job to the AI process. S9 then finds the piece still worn and forces it. **INFERRED**: a queued unequip that later finds the piece gone does nothing; check R4.
- The equip call's sixth argument must be 0, or the clothes can never be taken through the container menu.
- Smart-pointer results from keyword tests must be released (pattern at 0x18E5833 to 0x18E5859).
- A second plugin detouring 0x18E5650 or 0x19480B0 shows as changed first bytes. The mod then stands down as a whole and says which seat.
- Game update: ids resolve to other RVAs or bytes differ; same stand-down.
- Public repository: no personal paths, names or long listings in docs or logs.

**Threading summary.** S1, S1b: any thread, any lock, reads only. S5: any thread; calls `WornCount` as the engine does. S7: death thread, read lock held, queue push only. S9: caller's thread, takes the write lock (recursive). SL: loader thread, queue push only (the queue is a fixed ring shared with S5's pushes; pushes are lock-free, the job is the only reader). S6: main thread, sets a thread-local. Jobs: main thread.

---

## 9. Offline checks (no game)

1. Seat verifier against the exe on disk: every id, RVA, byte string and call target in section 4.
2. Host tests of stage 1 and stage 2 (section 7).
3. `SuitFamilies.inc` regenerated from Starfield.esm is identical to the committed file; every pool id is an ARMO with the body-apparel keyword and is playable.
4. Static check that the DLL imports nothing beyond the C runtime and kernel functions, and that no non-MIT header is included.
5. The Engine Fixes guard: a test that fails the build if any code writes to the mask vtable slot.

---

## 10. The single in-game run

One session with the full build, `bLogChecks=1`. It is driven with console commands; each step has one log line that decides it. Start from the probe-run-2 save, which already holds a corpse stripped with `unequipall` (a floating head, cache 7).

| Step | Do | Pass when the log says | Settles |
|---|---|---|---|
| R0 | load that save | `queued <id> src=load` from SL, then `repair <id> 7->18 tries=<n>`; no `repair` line for any untouched body; first screenshot after the loading screen shows a whole body | load timing without SFSE messages, pre-mod bodies, worn flags present at load |
| R1 | kill a suited pirate; console `unequipall` on the body; then `equipitem` clothes on it | `mask <id> 7->18 by=engine`; screenshots: skin, then clothes | **stage 1 gate**: corpse draws skin and clothes |
| R2 | kill a second pirate; open quick loot | `clothes <id> added=<form> equipped=1`; list shows suit, helmet, pack, clothes | human keyword test, death job, equip on a corpse |
| R3 | on that body TAKE the suit first, then the helmet, then the pack, then the clothes | `S9 unequip` four times; masks 7->0E, 0E->1C, 1C->18, then unchanged; screenshots: clothes with helmet and pack, clothes with pack, clothes, skin | S9, handle matching, helmet and pack drawn without the suit, redraw with unchanged mask |
| R4 | third pirate: TRANSFER, take the suit alone, then Take All | `S9` lines; nothing left; skin | wrapper hand-over, Take All |
| R4b | in a breathable interior where suits are hidden, kill a human who wears a suit over own clothes; look; take the clothes; then take the suit | `mask <id> 18` untouched (no change line); after the clothes `18->7` (fewer bits if no pack or helmet is worn, or a hat is) and the suit is seen; after the suit `->18`, skin | suit hidden at death, never skin over a worn suit |
| R5 | save, load | no `repair` line for the bodies of R1 to R4b (their saved masks are already right); screenshots unchanged | the engine saves what we stored |
| R6 | `coc` to another cell and back | bodies whole; any `repair` line is logged with `src=hook` | cell unload and return |
| R7 | `resurrect` the R2 body, kill it again | exactly one `clothes` line for the second death, or `clothes <id> kept` | reset on resurrect, one set |
| R8 | kill a civilian with a hat and a guard | hat and clothes listed; take them; skin | civilians, guards, hats |
| R9 | bring an essential character to bleedout | `life <id> state=<n>` and no worn gear offered | bleedout state |
| R10 | knock a human unconscious | state 3, vanilla list | living are untouched |
| R11 | leave a suited corpse near looting NPCs for two minutes | either no event, or `S9 unequip ... by=npc` and a whole body | NPC looters |

Masks in the log are hexadecimal. R0 and R1 come first because everything else rests on them: if R1 fails, stop the run there.

StarUI absent is not part of this run: it needs a second launch with another mod list, and the code path is the same single-take handler either way.

---

## 11. What stays unknown until the run

Nothing below can be settled by more reading at reasonable cost. Each has its step.

1. A corpse really draws skin and equipped clothes once the cache is 0x18 (R1). If it does not, stage 1 stops and the finding goes back to planning; nothing else has been built on it yet.
2. Every 3D build after a cell return goes through a writer of the cache (R6). The repair job is the net if it does not.
3. The actor keyword test sees the race's `ActorTypeHuman` (R2).
4. A hand-over by the toggle wrapper is harmless after S9 forced the unequip (R4).
5. Console `resurrect` hands out the outfit again (R7).
6. The life state of bleedout (R9). The design does not depend on it.
7. NPC looters remove through `Actor::RemoveItem` (R11).
8. Vanilla quick loot without StarUI HUD has no Take All (DATA only; a second launch would show it).
9. The worn flags are part of the loaded inventory, so the rule sees the true worn state as soon as the saved mask is back (R0, R5: an untouched suited body must log no repair and keep its suit).
10. A helmet is drawn without the suit bit, as a pack was seen to be (R3).
11. The engine sets a helmet or pack bit only when that piece is worn, so clearing the bit of an unworn piece never changes an untouched body (R2: screenshot before touching).
12. How to find the perk form of the optional sell-price ESM (3.9). Needs one more read, not a run.
13. The file names of the two rival mods (3.11). Needs a look at their download pages.
