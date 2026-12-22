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

1. Everything a dead human wears and shows is listed and can be taken by every route: suit, helmet, pack, clothes, hats. A suit, helmet or pack that the body wore but did not show when it died (owner ruling, 2026-12-21: "it's only lootable if visible") is removed from the inventory at death: deleted, not dropped (section 3.5). Enemies, civilians, guards, named characters. Only non-playable items and the engine's own quest-item rule stay out. Theft and ownership stay vanilla.
2. The body is always drawn whole, and what is still worn is drawn. Suit off shows the clothes; clothes off shows skin; a helmet or pack left on stays visible. Skin shows only where nothing is worn. An untouched body never changes its look. This also holds after save and load and after leaving the cell and coming back. Gear is never hidden or refused as a fallback.
3. A body that dies wearing a suit and carrying no clothes gets one set of ordinary clothes, worn under the suit. They are normal loot.
4. Item values are vanilla and there is no damage or value feature. If the economy needs it, an optional ESM lowers the sell price of all gear across the board (`PLAN-SELL-PRICE.md`); the DLL's only part in that is section 3.9.
5. Take All takes worn gear by default. One INI key turns that off for the button it can cover (section 6).
6. NPC looters may take worn gear; the body updates the same way.
7. **Bodies from before the mod are not specially handled** (owner ruling, 2026-12-21, fix round 3: "We don't care one bit about pre-mod happenings"). Rules 1 to 3 are for deaths the mod saw. A body that died before the mod was installed gets whatever the mechanisms above give it on their own (S1 lists its worn gear; S5 corrects its mask when the engine asks for it); nothing is stripped from it, nothing is repaired at a load, no clothes are added, and nothing is promised about how it looks.

---

## 2. How vanilla works, end to end

### 2.1 Listing

- **READ** `LootableCount` 0x1732350 (id 96190): the count the UI may offer is the stack total, minus one when the item is ARMO, has an equipped bit (`item+0x20 & 7`), sits on an actor that is not the player, and that actor has neither the `ShowWornItemsKeyword` (slot 0x5EFCB78) nor passes `IsArmorRack` (0xF38600, id 73733; call at 0x173245E). So a worn single piece counts as 0 and is not offered. Worn weapons are not affected.
- **READ** callers of `LootableCount`: HUD rollover item data (0x1468631, in id 86167), item card data (0x149DC6E, in id 87007), quick-loot take (0x147D358, in id 86514), container menu filter (0x1EAE18A, in id 113674), container transfer (0x1EB056A and 0x1EB0624, in id 113697), NPC loot visitor (0xB614B5, in id 63549). **OBSERVED**: the HUD callers run on several threads with the corpse's read lock held; **READ**: the quick-loot handler holds the write lock.
- **READ** `IsItemShownInUI` 0x17321A0 (id 96189) has its own clause for worn ARMO (0x1732205 to 0x1732260): it asks for the *owner* stored on the item's stacks (0x640030, id 48527, which walks the stacks' extra data). Only when that owner is an actor reference other than the player does the clause hide the item (unless the owner has flag bit 26 at `+0x208`, or is an armour rack). **OBSERVED**: on corpses the owner was "none" in every logged call (the seat ran 283 times in run 2). It is an ownership rule and v1 leaves it alone. **DATA** (fix round 2): Starfield.esm has no `COED` (ownership) subrecord in any NPC_, LVLI or CONT record, and OTFT records hold only `EDID` and `INAM`, so no data gives a corpse's worn clothes or hat an owner. **READ**: the owner comes from extra data type 0x1F on a stack (0x50AAD0); when the reference it names is an actor, the owner returned is that actor's base form (`+0x98`), which is not of type 0x4B. Only a runtime owner set on the stack (for example by a script) could make the clause hide a worn piece.
- **READ** the same function keeps non-playable forms out (vfunc +0x130) and applies the quest-item test (0x63FAF0, id 48520). Untouched.
- **READ** container menu filter 0x1EADF60 (id 113674): mode 2 shows everything; mode 1 hides worn pieces unless `IsArmorRack` (call at 0x1EAE022); other modes use `LootableCount`. **OBSERVED**: a corpse opens in mode 0.

### 2.2 Taking

- **OBSERVED** every player loot route ends in `Actor::RemoveItem` 0x19480B0 (id 101136): quick-loot TAKE, the container menu, Take All.
- **READ** (corrected in fix round 1) the base removal `TESObjectREFR::RemoveItem` 0xB66680 (id 63579, called at 0x19480DB) unequips a worn entry whose whole stack leaves, before it removes it: its per-entry step 0xB67100 calls Unequip 0x19A2780 at 0xB67191 with `(manager, owner, entry, nullptr, 0, 0, 1, 0, nullptr)` when `count >=` the entry's total. `Actor::RemoveItem` adds one thing after that: a living non-player actor that lost a weapon equips its next one through Equip 0x19A20C0 (0x19481DC).
- **READ** the container transfer 0x1EB01A0 unequips first (toggle wrapper 0x19A3330 at 0x1EB136B) when the piece is worn and the whole stack is leaving. The quick-loot take 0x147D0B0 does not.
- **READ** the removal request carries a stack handle at `data+0x18` (0xFFFFFFFF = none). `ResolveItemHandle` 0xB84890 (id 63893) turns it into the address of the entry inside the owning reference's inventory list (it takes that reference's read lock itself; the engine calls it at 0xB8972B while holding the write lock, so that nesting is allowed).

### 2.3 The 10% copy

- **READ** `DeathDropWornArmor` 0x18DA660 (id 100459) rolls once per worn item (call at 0x18DA76D to 0x18DA910, id 100460) and adds an unworn copy on success. **OBSERVED**: once per death, at life state 1; also called for worn weapons; a resurrected actor that dies again gets a new roll.

### 2.4 Drawing the body

- **READ** each actor has a 5-bit mask cached at `[[actor+0x228]+8]+0x570`: 1 suit, 2 helmet, 4 pack, 8 body apparel or naked skin, 0x10 head apparel. The keyword for each bit comes from a table at 0x4A50F60 (id 360264); the keyword slots are 0x5F00800, 0x5F00858, 0x5F008B0, 0x5F00908, 0x5F00960 (ids 910853, 910855, 910857, 910859, 910861).
- **READ** `ApplyWornVisibility` 0x18E6770 (id 100540) walks every armour-backed part of the body and, through 0x18E6A80 (id 100541), shows a part when it has a keyword whose bit is set in the cache and hides it otherwise. It sets the flag both ways, so one later call with a right mask repairs everything.
- **READ** the mask function 0x18E5650 (id 100538, Actor vtable slot 0x134): for a dead actor with a non-zero cache it returns the cache unchanged. Otherwise it computes: suit, helmet and pack from condition forms and worn keywords; bit 8 exactly when bit 1 is clear (0x18E61B4); bit 0x10 exactly when bit 2 is clear (0x18E61A1); helmet and pack only when the suit bit is set (0x18E61ED, 0x18E61C7).
- **READ** every writer of the cache stores what that function returns: the equip core 0x19A20C0 (0x19A2386 to 0x19A23DC; fix round 1: this is Equip, not the unequip core), the 3D update helper 0xB718D0 (id 63676), 0x195C3F0, 0x1A83C40, 0x1A845F0, 0x1A850A0. A second group (0xC3B320, 0xDB7DD0, 0xE109D0, 0x15CB6E0, 0x15D1DB0, 0x1600450, 0x16342C0, 0x18C5BA0, 0x1EAC0E0) copies the *player's* mask onto a preview actor; it does not concern corpses.
- **READ** (fix round 2) `ApplyWornVisibility` with the cache at 0 uses the mask function's result when the process level byte (`process+0xE7`) is above 1 and the reference flag bit 9 is set (0x18E6862 to 0x18E688B, a local value, not stored); otherwise, or when that result is 0, it picks 7 or 0x18 from the base NPC's keywords (0x18E6660, at 0x18E689B). Its 16 direct callers are the six writers above, each of which stores the mask function's result into the cache just before the call (HostTest checks the store in the 0x40 bytes before each of 0xB71A69, 0x195C73B, 0x19A23BD, 0x1A84243, 0x1A849BD, 0x1A85226), and the preview group. So for a dead human with a second process object it always draws from a stored S5 result; the 7-or-0x18 pick is not reached.
- **READ** some code reads the cache directly, not through the function: `ApplyWornVisibility` itself, 0x18E6660 (id 100539), and two selectors used while a model is being built, 0xBA7600 (id 64353) and 0xB9F690 (id 64269). Both selectors pick, from a list of variants that each carry a mask, the first variant whose mask is 0 or overlaps the cache. 0xBA7600 is called from reference and actor 3D build code (0xB55290, 0xB59690, 0x18F2F40, 0x190CA40, 0x190D5C0, 0x193DC40); 0xB9F690 from 0x12E6190. **INFERRED**: they run on loader or job threads, like the rest of model building.
- **READ** the mask is part of the save. Process save 0x19EBC80 (id 102298) writes the 4 bytes at 0x19ED082; process load 0x19EE230 (id 102299) reads them back at 0x19EF2B5 to 0x19EF2CD. That load is called from the actor's load function 0x1917E40 (id 100858) at 0x19180CE, after the base reference load (0xB29990, id 63187).

So the cause of the "floating head" is one thing: **the mask is frozen at death**. Strip a corpse and the cache still says 7 (suit, helmet, pack); nothing with those keywords is left, and the clothes and skin (bit 8) stay hidden. **OBSERVED**: stripped corpse shows a head only; clothes equipped on it are not drawn; the cache stays 7; the living draw both.

### 2.5 What happens at a load (question 1)

- **OBSERVED** for each dead body, on a loader thread (not the main thread): the cache is 0; the actor's reset function 0x18F8170 (id 100708, call at 0x18F8369) equips its pack, suit and helmet through the equip core 0x19A20C0 (the outfit again; first read as an unequip, corrected in fix round 1), which stores a freshly computed 0x18; about a second later the cache is 7 again.
- **READ** nobody computes that 7. It is the value frozen at death, written into the save and read back by 0x19EE230. This holds for bodies stripped before the mod existed: their save says 7.
- **READ** Engine Fixes does not change this (section 8).

### 2.6 Unequip and equip on a dead actor (question 2)

- **Correction, fix round 1 (READ).** The two cores were swapped in this plan's first version. 0x19A20C0 (id 101949) is **Equip**: its worker 0x19A47D0 is what the console's `EquipItem` (0xC3B320, command table at 0xC9203/0xC925F) calls at 0xC3BB58, with the same argument block. 0x19A2780 (id 101951) is **Unequip**: its worker 0x19A66B0 is what the console's `UnequipItem` (0xC3C070, at 0xC92A2/0xC92FE) calls at 0xC3C3DA; the equip toggle (0x19A38BD) and `TESObjectREFR::RemoveItem` (0xB67191) take worn pieces off through it. v1 called 0x19A2780 to put the clothes on (bug A in run 1: the clothes were added, never worn) and 0x19A20C0 with a 1 in the sixth argument to take a piece off in S9. The rest of this section is written with the corrected names.
- **READ** the equip core 0x19A20C0 has no dead test. **OBSERVED**: it runs on dead actors on the main thread and on loader threads (the reset of 2.5).
- **READ** its worker 0x19A47D0 (id 101961) asks for a body rebuild (0x1948AD0, id 101143, called at 0x19A5390 and 0x19A53F0) for every armour piece it takes off, whatever the mask is. The only gates are a flag in its arguments and "has 3D". 0x1948AD0 itself has no dead test. So taking clothes off a body whose mask is already 0x18 still triggers a rebuild; the mask comparison that follows in the core only decides whether `ApplyWornVisibility` and the update queue 0x35ABA0 are called as well.
- **READ** the skin is not an inventory item. It is the race's skin armour (**DATA**: `Skin_Naked` 0xD64 on `HumanRace` 0x347D carries `ArmorTypeApparelOrNakedBody` 0xE048C), so it is a body part governed by bit 8 like clothes.
- **READ** the unequip worker 0x19A66B0 (id 101963) calls the same rebuild requests (0x19489E0, 0x1948AD0) and has no dead test. **OBSERVED**: clothes can be equipped on a corpse with the console (life state 2), they are only not drawn while the cache is 7. **OBSERVED** (run 1): taking a suit in the container menu went through the unequip and the body's mask followed (`07->0E by=engine`).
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

Six seats, one predicate, two small main-thread jobs. All seats verify before any is written; if one fails, **none** is installed and the log says so in one loud line. A half-installed mod would list gear and then draw floating heads.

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

### 3.3 The body: seat S5 and the repair job (questions 1 and 3)

**Decision: correct the value the mask function returns; never zero the cache.** Zeroing was rejected: the direct readers in 2.4 would see 0 in between, `ApplyWornVisibility` treats 0 as "not computed", and a fresh computation could change the look of an untouched body.

**The rule for the dead.** S5 is an entry detour on the mask function. It calls the original, then for an `Eligible` actor replaces a non-zero result `m` by `c`:

```
S, H, P, A, T = WornCount(actor, kw) != 0 for suit, helmet, pack, body apparel, head apparel
fallback = S && !(m & 1) && !A      // suit was hidden at death and the clothes shown in its place are gone
suit   = S && ((m & 1) || fallback)
open   = fallback || !S              // fix round 1: no suit worn, so nothing can hide a worn helmet or pack
helmet = H && ((m & 2) || (open && !T))
pack   = P && ((m & 4) || open)
c = suit | helmet<<1 | pack<<2 | (suit ? 0 : 8) | (helmet ? 0 : 0x10)
```

In words:

- A piece that was shown at death stays shown for as long as it is worn, whether or not the suit is still there. Suit taken, helmet and pack left: `0x0E` (helmet, pack, clothes or skin).
- With no suit worn, a worn helmet and pack are drawn whatever their bits say (a helmet still not under a hat). This matters after a fresh computation (cache 0: the process was rebuilt on a cell return, or the save was made without it), which sets the helmet and pack bits only together with the suit bit: without this a body whose suit was taken would lose its worn helmet and pack from view. With a suit worn the rule is the same as before (HostTest compares all 31 x 32 cases). Fix round 1, review finding 1.
- A piece that was hidden at death stays hidden while the body is as it was. So an untouched body never changes: a worn piece keeps its bit, and no bit is added.
- When the suit was hidden at death and the clothes shown in its place are taken, the suit the body still wears is shown (since fix round 1 this "fallback" arises only if the hidden-gear strip of 3.5 failed: a hidden suit is removed at death), with its pack, and with its helmet unless a hat is worn. Skin appears only when neither suit nor clothes are worn.
- A helmet hidden at death under a hat stays hidden if only the hat is taken: the head is then bare, which is what the engine draws for a hidden helmet. This is the one place a worn piece is not drawn, and it is the look the body died with.
- The rule gives the same answer when applied again to its own result, so it does not matter how often the engine stores it.

Why the pieces draw without the suit bit: **READ** `ApplyWornVisibility` shows a part when the part's own keyword bit is set; it does not look at bit 1 (0x18E6A80). The "helmet and pack need the suit" link exists only inside the live computation, which the dead do not use. **OBSERVED**: a pack equipped on a stripped corpse was drawn with no suit worn. The two model-build selectors match any overlapping bit. A helmet without a suit is **INFERRED** from the same code; check R3.

**Cache 0 (fix round 2).** When the cache is 0 on a body that is already dead (life state 2 or 5), S5 starts from 7 instead of the engine's fresh value: `c = Rule(MaskBase(m, cache, life), worn)` with `MaskBase` = `(m & ~0x1F) | 7` for that case and `m` otherwise. The fresh value follows the living rules of the place where the body lies now (a suit is hidden in a breathable interior) and would hide a suit the body wore in view at death. Since the hidden-gear strip (3.5) deletes at death every suit, helmet and pack that was not shown (a stacked one loses one copy and the rest is unequipped, 3.5), every one still worn by a dead body was shown, and the rule from 7 draws exactly what is worn (HostTest, all masks and worn states). A dying body (life state 1) keeps the engine's value.

**Raw note at death (fix round 2, extended in fix round 3).** When S5 runs for a dying body (life state 1) and either its result differs from the engine's raw value `m`, or the cache is still 0, it first pushes `{id, m}` to a lock-free queue for the clothes job (3.5). Only S5 makes the values the writers store, so this note comes before any such store, and the death strip uses the first note instead of what S7 later reads from the cache. With a non-zero cache and `c == m` no note is needed: the dead early-out returned the cache, so `m` is what S7 reads. **READ** (fix round 3, HostTest): the mask function returns 0 only when it has no 3D (past the dead early-out, vfunc +0x560 is null at 0x18E56CD and it returns r15d, 0 on that path, at 0x18E6642; a computed result always has bit 1 or bit 8). S5 returns such a 0 unchanged and notes nothing.

`WornCount` is 0xB6B750 (id 63619), called exactly as the mask function calls it at 0x18E5C06, 0x18E5C3D and 0x18E5C74: `u32 (ref, keyword, false, true, nullptr)`. The mask function's own live path makes these calls from the same callers and threads, so the detour adds no new context. It is skipped when `m` is 0.

Because every writer stores the function's result (2.4), the engine itself now keeps the cache right: the equip core sees "result differs from cache" (0x19A2386), the unequip's rebuild requests lead to the 3D update helper, which stores the result too (run 1: `mask ... 07->0E by=engine` after a suit was taken), stores it, calls `ApplyWornVisibility` and queues the update, in its normal order, on its own thread. Stripping a piece needs nothing more from us.

**After a load (fix round 3: no load seat).** SFSE 0.2.21 does not send load or save messages, and v1 has no seat on the load path. **READ**: the saved mask is restored by the process load (0x19EE230, called from the actor's load at 0x19180CE, after the inventory is in place, 2.5). For a body that died with this mod the saved mask is always one S5 produced and the rule is stable on it: every writer stores the mask function's result (2.4), S5 corrects that result for every eligible body including the dying one, and S5's result fed back in gives itself as long as the worn set is unchanged (HostTest). A body whose death strip failed or was skipped keeps whatever S5 stored, which is just as stable. So the restored value is already right and nothing has to run at a load. Fix rounds 1 and 2 had a call-site seat **SL** there (the repair job's load requests and the pre-mod "load strip"); it served only bodies from before the mod and is gone with rule 7.

- **Repair job** (main thread, every frame). S5 pushes an id when the cache differs from what it returned (`now != c`). For each queued id: look the actor up (0x5DE3B0, id 47401). If it is `Eligible`, not dying (life state 1 waits) and has no hidden-gear strip still pending for this death (fix round 3: the death path strips first, with the mask of the death; the clothes job says so through `StripPending`), and has process and cache: compute `c`; if it differs from the cache, do what the engine does at 0x19A239F to 0x19A23EC: store `c`, call `ApplyWornVisibility(actor)` (it returns at once when there is no 3D), then queue the 3D update (0x35ABA0, id 38129) with the reference-count steps the engine wraps around that call (add at 0x19A23C2, release through 0x384600, id 38742). Then drop the entry. The store is a compare-exchange from the value read: if a writer stored in between, nothing is stored and the job looks again next frame. A cache of 0 on a dead body is filled the same way, with S5's value for it (the mask function's result through the rule from 7); when the mask function returns 0 (no 3D) nothing is stored (fix round 3, review finding 6: S5 returns 0 then too).
- **Not ready yet.** An entry that is not `Eligible` (not loaded, or not dead yet) is kept and tried again each frame, for at most 600 frames; then it is dropped. The queue holds 2048 ids; when full the oldest goes. Nothing is lost by a drop: S5 pushes the id again whenever the engine asks for that body's mask and the answer differs from the cache.
- **What the job may touch.** It reads the life state, the cache and, through `WornCount`, the inventory under the engine's lock; it writes the 4-byte cache of a body the engine asked S5 about a frame earlier, on the main thread, re-reading process and second object right before the compare-exchange (fix round 4, review finding 2: `MaskCache(actor)` is read again after the mask function and `ReadWorn`, and must be the pointer the job read, else nothing is stored and it looks again next frame), as the equip core does for dead bodies on the main thread (**OBSERVED**, 2.6; its store at 0x19A23B4 takes no lock either). It calls two functions the engine calls on arbitrary actors from job threads.
- **Watch list: removed in fix round 3** (review finding 7d). It polled up to 1024 known bodies anywhere in the world and wrote their caches, including bodies the engine was not touching, whose process another thread might be downgrading; which thread frees a process was not settled by reading. The case it covered (cell return, below) is covered by the writers and by S5's own requests.

Leaving the cell and returning: if the engine keeps the process, the cache is already right. If it drops or resets the process (0x19F1E10 sets the cache to 0, called from Actor vfunc +0xF0 at 0x191B2F7; a new second object is made by 0x19DAAF0), the cache is 0. Then (fix round 2): every writer that runs stores S5's value from 7, which draws exactly what is worn; `ApplyWornVisibility` is only ever called right after such a store (2.4), so its 7-or-0x18 pick from base-NPC keywords is not reached; any other caller of the mask function on that body makes S5 queue it, and the repair job fills the cache. A living actor's cache is reset the same way on a cell return, so the engine must run a writer (or the mask function) on that path before living actors draw right; a dead body goes through the same code. **Not proven by reading**: what a fresh 3D build draws before any of these (the model-build selectors read 0, and no `ApplyWornVisibility` has hidden a part yet); R6.

### 3.4 Taking: seat S9 (question 5)

Entry detour on `Actor::RemoveItem`. `u32* (Actor* self, u32* outHandle, RemoveItemData* data)`; data: `+0` object, `+8` instance, `+0x18` stack handle, `+0x1C` count.

```
if (Eligible(self) && data && data->object is ARMO) UnequipIfLeaving(self, data);
return original(self, outHandle, data);
```

`UnequipIfLeaving`: steps 1 and 2 under the actor's write lock (`actor+0xA8`; recursive for the owning thread, and the quick-loot route already holds it); the pair is copied with its instance referenced, the lock is released, then step 3 runs (fix round 1, review finding 2: the unequip takes that lock itself at 0x19A2853 and goes on to rebuild requests and event dispatch, which must not run under a lock we hold):

1. **With a handle** (`data+0x18 != 0xFFFFFFFF`): resolve it with 0xB84890. Accept the result only if it points inside this actor's list (`[actor+0xA0]`: count `+0x28`, entries `+0x30`, 0x28 bytes each). That entry is the one leaving. If it is worn (`flags & 7`) and `count >=` its stack total, unequip it.
2. **Without a handle**: collect the entries with the same object (and the same instance pointer when the request names one). If one of them is worn and the requested count is larger than everything unworn among them, unequip the worn one. This is deliberately on the safe side: where an old 10% spare shares the form, the body may lose the piece from view one take early, never one take late.
3. Unequip = 0x19A2780 (id 101951): `(manager = *(0x61E2540), actor, &{object, instance}, nullptr, 0 /*now, not via the AI process*/, 0, 1, 0, nullptr)`, as the equip toggle calls it at 0x19A38BD and `TESObjectREFR::RemoveItem` at 0xB67191. (v1 called 0x19A20C0 here, which is Equip, with a 1 in the "cannot be unequipped" argument; corrected in fix round 1.) The base removal would take a worn entry off by itself when its whole stack leaves (2.2); S9 matters where the entry it removes is not the worn one (a spare of the same form without a handle).

The unequip's rebuild requests then refresh the mask through S5 as described. Old 10% spares are matched exactly when the UI passes a handle, and conservatively when it does not.

The detour is on the function, not on a vtable slot, so the four direct callers and the PlayerCharacter and MenuActor tables are covered too. `Eligible` excludes the player and the living at the first test.

### 3.5 Death: seat S7 and the clothes job (question 7)

S7 replaces the 10% roll (unchanged in fix round 2; the death mask the strip uses is now S5's first raw note when there is one, see 3.3, else what S7 read):

```
if (item && item->object is ARMO && Eligible(ctx->actor)) { QueueDeath(ctx->actor->formID, cached mask); return 1; }
return original(ctx, item);
```

Returning 1 skips the copy: the worn piece itself is loot now, a copy would be a duplicate. Weapons keep the vanilla roll. The thunk runs under the read lock and does nothing but the test, a read of the cached mask (the mask the body died with: life state 1, inside the death drop) and a queue push.

**Hidden-gear strip** (fix round 1, owner ruling "only lootable if visible"). Before the clothes decision: every worn ARMO entry that carries the suit, helmet or pack keyword (bits 1, 2, 4) and none of whose keyword bits, the apparel ones (8, 0x10) included, is set in the death mask is removed from the inventory entirely (the engine's removal takes it off first, below). A piece with any set bit was drawn (`ApplyWornVisibility` shows a part when any of its keywords has its bit set) and is never touched. (Fix round 2, review note 4: v1 skipped every piece that also carried an apparel keyword; **DATA**: no ARMO in Starfield.esm carries a suit, helmet or pack keyword together with an apparel keyword, so this changes nothing for the base game and is right for mods. 16 ARMO carry two or three of suit, helmet and pack, all Starborn suits and one costume; such a piece is kept if any of its bits was set.)

The removal is `Actor::RemoveItem`'s original, called through the S9 gateway so S9's code does not see it, with the request the console's `RemoveItem` builds (0xB665D0 at 0xC1EB18: reason 0, no destination, no drop position, no rotation) plus a stack handle: `{object, instance, extra null, handle, count = 1, reason 0, destination null, null, null}` (0x40 bytes). **READ**: `TESObjectREFR::RemoveItem` 0xB66680 drops into the world only for reasons 3 and 0x2D (0xB674B5 to 0xB674C0); with no destination nothing receives the item, so there is no transfer and no theft; for reason 0 it only posts the removal (0xB678B8 to 0xB6794A, then 0xB66F0A).

Which entry, and why a handle (simplification after fix round 6, **READ**; replaces the unequip-first strip of fix rounds 2 to 6). Without a handle the removal matches entries by `{object, instance}` when the request names an instance (0xB7C5E4 to 0xB89FD0) and by object alone when it does not (0xB7C642 to 0xB8A8C0, whose loop compares only the object at 0xB8A933), taking from the first matching entries in list order; a piece without instance data could cost another carried copy. So the strip names the piece's entry in a stack handle, and it does **not** unequip first: the piece's own entry is the one entry of `{object, instance}` that is still worn (`flags & 7`), with nothing left to re-find after an unequip that clears the flag and may merge entries. Per piece, on the main thread:

1. Under the inventory lock, `FindStripEntry` takes the first worn entry of the pair. Its handle is made with 0x63CF10 (id 48483) `(&handle, list+0x38 owner handle, index)`, as the per-entry removal step does under the same lock (0xB8F598), only when no entry of the same object (any instance) comes before it. Worn entry holding more than one copy (owner ruling 2026-12-21, "delete one copy from the stack"; until then refused with `FAILED: worn entry holds <n> copies, not removed`): the same handle, one copy is deleted (step 2), then the rest is unequipped and stays as ordinary unworn loot (step 3; fix round "stacked spare unequipped", review finding 2). A worn entry whose stacks sum to 0 counts as no worn entry (review finding 1: the removal would unequip it, take nothing and walk on to a later equal entry, possibly a never-worn spare). An earlier entry of the object: `FAILED: an entry of the same object is before the worn one, not removed`. No worn entry of the pair any more: `FAILED: no worn entry of it left, not removed`. The object's total is read under the same lock.
2. Unlock; remove one copy with that handle as above; release the handle with 0x63D720 (id 48490) `(registry, &handle)` (0xB8F690). The engine does the rest. With a handle (0xB67AEE to 0xB89690) it resolves the entry once (0xB84890) and walks the list **from index 0** (0xB896C5), visiting every entry its own test 0x63F060 counts equal to the resolved one (call at 0xB8974F; the test compares the object first, 0x63F096, then of the entry flags only 0x20, 0x63F0AB, then the quest-item test, playability, instance data and extras; the worn bits are not compared), for as long as the visitor wants more (0xB89F95). So an earlier spare the engine counts equal would be taken first and the worn piece would stay worn: that is why an earlier entry of the object is refused (instance data are compared by content, so any instance counts). With none, the first equal entry is the worn one itself. Its per-entry step (0xB67100) tests it worn (0xB6710D), compares the count with its stack total (0xB6714F) and, the count covering it, calls Unequip 0x19A2780 at 0xB67191 with `(manager, actor, the entry, nullptr, 0, 0, 1, 0, nullptr)`, the call and arguments S9 and the old strip use, then goes on removing that same entry pointer (0xB6720C, 0xB6721E). The body's mask and 3D follow the engine's own unequip path. A stacked worn entry: the count of 1 is below its total, so the step skips the unequip (`jb` at 0xB67152) and takes one copy from that entry; the take lowers the request's count (0xB673A5) and the step then returns 0, which ends the walk (0xB67352 to 0xB67360). The handle path passes 0 as the walk's fourth argument (0xB67AE3), so the walk does not split the stack into an unworn temporary copy (0xB89768) and visits the named entry itself (0xB89FB2 to 0xB8F540). Nothing is unequipped by the removal, so the remaining copy is still worn after it; step 3 takes it off.
3. Success (`CarriedOf`, under the lock) = no entry of the pair is worn any more **and** the object's carried total fell by exactly one; otherwise `FAILED: total did not fall by exactly one, or still worn`. Stacked: when the removal took exactly one copy and the pair is still worn, the strip (no lock held) unequips the rest with Unequip 0x19A2780 `(manager, actor, &{object, instance}, nullptr, 0, 0, 1, 0, nullptr)`, the call and arguments of 0xB67191 and S9, then applies the same success test: total fell by exactly one **and** nothing of the pair worn, logged `strip <id> item=<form> bit=<n> one of <n> copies deleted, the spare unequipped`; failures `... one of <n> copies deleted, FAILED: still worn after the unequip, or the total changed` and `... one of <n> copies FAILED: total did not fall by exactly one, not unequipped` (no unequip then). A stacked piece's bit is in the strip's result when it succeeded. Why (review finding 2): a remaining copy left worn was hidden at death, which broke the rule of 3.3 that every piece a dead body still wears was shown; after a cache rebuild (cell return, process rebuilt) S5 would start from 7 and draw it. **READ** for the unequip: it is the same call the Found path goes through inside the removal (0xB67191), so the mask and 3D follow the same engine path (its rebuild requests reach S5, which for a dead body with the suit gone gives what Found gives). Its worker 0x19A66B0 (0x19A289F) re-equips other items only for the player (dil cleared at 0x19A66F1, set at 0x19A67E7 only after `cmp r14, [0x5E61438]` at 0x19A67D7; `je` at 0x19A68ED skips the re-equip loop, Equip at 0x19A6AF1, otherwise; HostTest); its later Equip (0x19A706B) is the skin path every unequip takes, Found's included. It does not call `Actor::RemoveItem`, so S9 (0x19480B0) does not see it. The worn flag is per entry (`flags & 7`), so the whole rest leaves worn; a merge with a later equal unworn entry (none can be before it: EarlierCopy is refused) leaves the object's total unchanged, and the success test reads totals and worn flags, not entry positions (**INFERRED**: whether the engine merges here).

Anything but success removes nothing the strip chose and leaves the bit out of its result; a refused piece stays worn and hidden (owner rule: when unsure, delete nothing and log). HostTest: worn entry of 1 alone (that entry), worn entry of 2 or of two stacks (stacked: that entry), a stacked worn entry behind a spare (refused), an unworn spare of the pair or another instance of the object before the worn entry (refused), spares after it (the worn entry), no worn entry (nothing), a worn entry of 0 copies (nothing), the success test (stacked: the spare unworn is a success, still worn is not); the unequip worker's player-only re-equip; plus the exe bytes of the walk start, the equality's first tests, the per-entry step, its skip of the unequip for a count below the stack total and the unsplit walk of the handle path.

**The mask at death (fix round 3, review finding 5).** The job uses S5's first raw note, else S7's read. It never reads the cache after the death: once the body is past dying the cache holds S5's later result (from 7 when it was 0), not the death mask. If neither is known, the job waits while the body is dying (life state 1), polling the notes, for up to 600 frames (fix round 4, review finding 3: was 120, which could give up on a long dying tail and orphan a later note; at 600 the line is `strip <id> none: still dying after 600 frames`), and decides on the second step in a row that finds the body past dying: nothing is stripped (`strip <id> none: no mask at death`). Why that is right (**READ**): S5 notes every non-zero result at life state 1 while the cache is 0; every writer stores an S5 result; so with no note and S7 reading 0, the cache stayed 0 for the whole dying state, and the mask function was either not asked or returned 0, which happens only without 3D (3.3). `ApplyWornVisibility` runs only right after a writer's store (2.4) and returns at once without 3D (vfunc +0x558 null, 0x18E67C8), so no part was hidden by a mask while the body died; the body is later drawn from 7, which shows everything it wears, and all of that is listed. Notes are dropped once older than 2 seconds of real time **and** 120 clothes-job frames (fix round 4, review finding 4: real time alone could drop a note during a hitch before its job had a frame to take it). Since fix round "pending state cleared on load" no note crosses a save load (see "Across a save load" below); a table eviction is logged. With `bLogChecks=1` every job logs, once, the frames from its death being queued to the first step that finds the body past dying: `dying <id> life1=<n> frames` (for the self-test; fix round 5: a job that ends while the body is still dying logs `dying <id> life1>=<tries> (job ended while dying)` instead; fix round 6: only a job that read life state 1 at least once).

So a body that died in a breathable interior (mask 0x18, suit worn) loses suit, helmet and pack and keeps the look it died with (its clothes, or skin if it had none); a helmet hidden under a hat with the suit shown is removed. The strip runs only at a death this mod saw (S7 and the clothes job). Bodies from before the mod are not stripped (rule 7; fix rounds 1 and 2 had a "load strip" for them, removed in fix round 3). The strip runs once per death (the clothes job's `stripped`); a second call would find nothing hidden and worn (a stacked piece's remaining copies are unworn loot after it, owner ruling 2026-12-21).

**Clothes job** (main thread, frame seat S10, run before the repair job), one job per queued body, kept for up to 300 frames after the strip decision (up to 600 more frames before it while a body with no known mask is still dying):

1. Skip unless `Eligible`. Run the strip once. Then stop unless `bGiveClothes`.
2. Walk the list. `suit` = a worn ARMO with the suit keyword. `apparel` = any ARMO entry, worn or carried, whose form has the body-apparel keyword (slot 0x5F00908). Form keyword test: `form+0x230`, vfunc +8, as at 0x18E5826.
3. No worn suit (also: the suit was hidden and has just been removed): done. The body shows what it wears.
4. `apparel` exists and one is worn: done. Exists but none worn: equip the first (this also puts a piece rolled by the death list to use, section 3.10). **Never add a second set.**
5. None: pick a form (3.7), build the item (0x63E4E0, id 48502: `(out, actor, form, nullptr, 1)`), add it (0x643360, id 48566: `(list, &item, 0, true)`), clean the temporary up the way the death drop does (0x18DA877 to 0x18DA8C1), unlock, send the inventory-changed notice (0xB5C350, id 63520: `(actor)`, after the unlock as at 0x18DA85F), then equip.
6. Equip = 0x19A20C0 (id 101949): `(manager, actor, &{object, instance}, nullptr, 0, 0, 1, 0, 0)`, the argument block the console's `EquipItem` builds (0xC3B9D9 to 0xC3B9F2) without its "lock" option; queue 0 does it now instead of handing it to the AI process. The sixth argument stays 0: non-zero marks the piece "cannot be unequipped" (0x19A2457, 0x19A7E00) and skips the "may equip" test (0x19A21DD). (v1 called 0x19A2780 here, which is Unequip: bug A of run 1, `equipped=0`.)
7. The job then checks every frame whether the clothes are worn; while they are not, it equips the carried clothes again every 15 frames (never a second set), for up to 300 frames counted from the strip decision (fix round 4: a long wait for the death mask no longer eats the equip retry; fix round 5: the first retry is 15 frames after the decision, not on the decision's own frame, where step 6 has just equipped). It logs `clothes <id> added|kept=<form> equipped=1 tries=<n>` once they are worn, `equipped=0` when it gives up. (Whether the equip takes at life state 1 or only later is not known; the retry covers both.)
8. **Watch of a body with no 3D (fix round "clothes after the outfit reset").** When the strip decision found no mask cached (cache 0 or no process: the body has had no 3D, 3.3), and the job has clothes for it (added, kept or worn), the job does not end after step 7: it watches the body (`ClothesWatch.h`). **OBSERVED** (self-test run 5, T09): a body killed before its 3D gets the engine's outfit reset 0xB5F8F0 when its 3D comes, ~30 ms after the clothes were worn; afterwards only the outfit's pieces were worn, the mod's clothes and the body's weapon carried, not worn (every other body kept its weapon worn), so once the suit is taken the body would be naked. **READ**: the reset deletes one copy of each outfit entry (0xB660B0), adds the outfit again and ends in 0x12D4B20 (0xB5FC2D), which walks the worn ARMO entries (0x12DBD10), unequips (0x12D4EDA) and equips (0x12D5AC9); which of these takes the clothes off is not settled by reading. No biped-slot conflict: suit, helmet, pack and clothes use separate biped slots (Starfield.esm ARMO biped flags, 64-bit: suit 00066828 bit 35, helmet 00066829 bit 36, packs 00066824/25 bit 37, clothes 0016D50B bit 3). The watch waits for the first mask (only filled with 3D) for up to 3600 frames, then 60 frames for the reset to pass, then, if body apparel is carried and none is worn, equips what is carried (never a second set) up to 4 times, 15 frames apart. Logged once: `clothes <id> after 3D: worn|taken|FAILED not worn|no 3D form=<form> re-equips=<n> frames=<n>`. Not seen at a save load or a cell return for bodies that died with 3D (run 5 T15/T16: no `by=other` removal, clothes and weapons still worn). Limit: a body that died with no 3D and first gets it more than 3600 frames later (or after a load) is not watched.

Under the suit the clothes are hidden by the mask (bit 8 clear), so the body looks vanilla until the suit comes off.

**One set per body, with nothing stored.** The only trigger is the death event, and the only test is what is in the inventory at that moment:

- Normal death: one set.
- Save and load: the clothes are inventory; the engine saves them.
- Clothes taken, suit left on, body looted again later: nothing happens; no death event.
- Resurrected and killed again with the clothes still carried: step 4, no second set.
- Console `resurrect`: **OBSERVED** it runs the actor's reset (0x18F8170), which the engine follows by handing out the outfit again, a second suit included (**INFERRED** for the hand-out; check R7). The second death then gives one set for that new outfit, in step with what the engine itself duplicates.
- Known limit, stated plainly: a player who takes the clothes, revives the same body *without* a reset and kills it again while it still wears the suit gets a second set. Closing that needs a stored record, which v1 does not keep.
- **Bodies that died before the mod was installed get no added clothes** and nothing else of their own (rule 7).
- **Across a save load (fix round "pending state cleared on load", `LoadEpoch.h`).** Job lifetime: a clothes job lives from its death (S7) through the strip, the clothes (up to 300 frames of equip retries) and, for a body with no 3D at the decision, the watch (up to 3600 + 60 + 4 x 15 frames); a raw note up to 2 s and 120 frames; a repair request up to 600 frames. Clothes jobs and raw notes do not cross a save load: after a load the same dynamic FF id may name another body. Repair requests do cross it: a request only names an id, and every try re-reads the live body and applies the rule to what it wears now, so after a load it is at worst a look at another dead human that the rule treats as its own (open item 20's race, over a longer gap); they are not stamped with the epoch. A load request only arms the watch and logs `load: a load was requested (requests XXXX): nothing cleared until it has run`. After the load has run, the epoch `g_loadEpoch` moves on and every clothes job and raw note is dropped, one line: `load: cleared <n> clothes jobs, <n> notes; kept <n> repair requests (after the load)`. SFSE's PreLoadGame, if an SFSE ever sends it, moves the epoch and clears the same way. The earlier design (clearing at the request and dropping repair requests) was found in field runs 7-14 to trigger an engine planet-content lock inversion on the next cell load (5 hangs in 6 trips vs 0 in 16 after the change). The hooks (S5, S7) stamp what they push into the rings for the clothes job with the epoch (an atomic load: no lock, no allocation, no log); the job drops a popped item whose stamp is old (with `bLogChecks=1`: `clothes: <n> deaths and raw mask notes from before the load dropped`). Threads: the lists are main-thread only (the jobs in S10). The handler empties them itself only when it runs on the engine's main thread with no job on the stack; otherwise (another thread, main id unknown, or the message from inside a job's engine call) it sets a flag and the next frame seat empties them before any job step, and the line ends `(at the frame seat: PreLoadGame came on thread <t>, main thread <m>, another thread|inside a job)`. **Not READ**: which thread SFSE 0.2.21 sends PreLoadGame on (only SFSE's PluginAPI.h is used; INFERRED the main thread, the load being started from the main loop); the line shows it in the first game run. No frame seat runs during the load itself (`PLAN-THREADING.md` 6), so no job steps between the message and the loaded world. SFSE sends no new-game message (PluginAPI.h has PreLoadGame and PostLoadGame only): a new game started after quitting to the main menu is not covered (the jobs then find no actor for their ids, or the not-a-dead-human skip). Limit: a death S7 pushes after the message but from the world being left (the kill and the load in the same frame, R12) carries the new epoch and is kept; its job then ends at `skipped: not a dead human any more` unless the id names a dead human in the loaded world.
- **Load detection at the frame seat (fix round "run 6: load detection", `LoadWatch.h`).** Run 6 OBSERVED no `load: cleared` line on T15's load. **READ** in `sfse_1_16_244.dll` (0.2.21): its message dispatcher 0x18000B410 (also the interface's Dispatch, 0x180019110) is called only with types 0 to 3 (PostLoad, PostPostLoad at 0x18000D274/0x18000D28F; PostDataLoad, PostPostDataLoad at 0x1800085B3/0x1800085D1); it never sends PreSaveGame, PostSaveGame, PreLoadGame or PostLoadGame, and installs no save/load hook. The listener registration (sender "SFSE", in SFSEPlugin_Load) is right: PostDataLoad arrives. So S10, first thing of every run, reads the save/load manager [0x5E6D6E8] (id 883588): its request word +0x50 and the start time of its last save or load +0x950. **READ**: the request handler 0x18501B0 (only caller 0x18844B0 at 0x18846B5, only caller the pass at 0x18889CB, after the seat 0x1888504) tests the load requests as the group 0x40D4 (0x1850222) and starts every load through 0x1841460 (bits 0x4, 0x40, 0x80, 0x4000 directly, 0x10 via 0x1842110; no other caller, no pointer), which first stores QueryPerformanceCounter-ns at +0x950 (0x184150D); a save stores the same field (0x183C5FD). The console `load` sets 0x4000 (0x1851F47) from the console drain after the frame increment, so the next seat sees it before the load runs. A load request only arms the watch (fix round "runs 12-14": `load: a load was requested (requests <hex>): nothing cleared until it has run`; the world is still the old one until the load runs, so the jobs go on as before the watch); +0x950 moving while armed moves the epoch and clears the clothes jobs and notes (`(after the load)`), which also drops the deaths and notes the hooks pushed during the load. Repair requests are kept. Why (OBSERVED, self-test runs 7-14): with the old clears (at the request and after the load, repair requests dropped) T16's second `coc` after T15's console load hung in the engine's planet-content lock inversion in 5 of 6 trips; with the watch off in 0 of 17; the clears were the only engine-visible difference. +0x950 moving with no load request seen: a save unless no other request was seen and the seat stopped 2000 ms or more (`(... taken as a load)`; **INFERRED** possible for a menu's request made and run inside one pass after the seat; where menus run is NOT READ). Seven engine ranges and the manager pointer are verified at load (12 ranges in all). SFSE's PreLoadGame path stays for an SFSE that sends it.
- Known limit, accepted (fix round 4, review finding 5): the strip and the clothes run in the main-thread job after the death (from the frame after S7 queues it; the equip retries for up to 300 frames). A save made inside that window keeps the body as it was then: after that save is loaded, hidden gear the strip had not yet removed stays worn (and is not stripped later: no load strip, rule 7), or clothes added but not yet worn stay carried. The window is a frame or a few for the strip; a save in it needs a save during the killing blow's next frames.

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
- Safe moment: the frame seat S10 (main thread, once per engine frame), once the player pointer is set and the player is not being loaded (same readiness idea as the repair job: try each frame until it succeeds once per session). Add only when 0x1955080 returns null. Perks are saved with the player, so later sessions find it already there.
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
| S10 | call site | id 99406 + 0xF4 = 0x1888504 | `E8 C7 FA 04 01` | id 139493 `bool (queue*)`: the command-queue run of the main-loop pass; the jobs run here (`PLAN-THREADING.md`) |

**OBSERVED**: S1, S5, S6, S7 and S9 were installed as pass-through probes next to Engine Fixes without trouble; the S1b site was verified but not written. Fix round 3 removed seat SL (the process-load call at 0x19180CE): it served only bodies from before the mod (3.3). The threading fix (`PLAN-THREADING.md`) added S10, the engine main thread id 0x5E71700 (id 883601), the engine frame counter 0x58D5870 (id 810311) and two ranges (the startup store 0x1898895, the frame `inc` 0x1888ACC). 40 entries are verified at load (7 seats, 20 called functions, 13 globals) and 5 engine ranges; the 7 seats and the ranges again after data load. S10 is the last seat: written last, undone first. Not yet OBSERVED in a game.

**Frames.** Every "frame" in this plan is an engine frame: one main-loop pass that reaches its frame-counter `inc` (0x1888ACC). The jobs run once per engine frame, in S10, on the engine's main thread. No pass runs during a loading screen or while the window is not active; passes run in menus, also pausing ones (`PLAN-THREADING.md` 5). Before S10 the jobs ran in an SFSE permanent task, which SFSE 0.2.21 runs after every command-queue run on any thread, about 3 to 5 times a frame (game run 1: 600 "frames" lasted 2.6 s).

Engine functions called (first bytes checked before first use):

| Name | id | RVA | First bytes |
|---|---|---|---|
| WornCount | 63619 | 0xB6B750 | `48 89 5C 24 10 44 88 4C` |
| ApplyWornVisibility | 100540 | 0x18E6770 | `40 55 53 56 57 41 54 41` |
| Queue3DUpdate | 38129 | 0x35ABA0 | `48 89 5C 24 08 57 48 83` |
| ReleaseRef | 38742 | 0x384600 | `48 89 5C 24 08 48 89 74` |
| ResolveItemHandle | 63893 | 0xB84890 | `48 89 5C 24 08 55 56 57` |
| MakeItemHandle (fix round 2) | 48483 | 0x63CF10 | `48 89 5C 24 10 48 89 6C` |
| ReleaseItemHandle (fix round 2) | 48490 | 0x63D720 | `48 89 5C 24 08 48 89 74` |
| Unequip | 101951 | 0x19A2780 | `48 89 5C 24 18 48 89 4C` |
| Equip | 101949 | 0x19A20C0 | `48 89 5C 24 18 48 89 4C` |
| WriteLock | 123863 | 0x22CC3D0 | `48 89 6C 24 18 56 57 41` |
| WriteUnlock | 35983 | 0x2C45A0 | `8B 41 04 48 8B D1 48 83` |
| MakeItem | 48502 | 0x63E4E0 | `48 89 5C 24 10 48 89 4C` |
| AddEntry | 48566 | 0x643360 | `48 89 5C 24 08 44 88 4C` |
| DestroyStacks | 48556 | 0x6424E0 | `40 56 57 41 56 48 83 EC` |
| InventoryChanged | 63520 | 0xB5C350 | `48 89 5C 24 20 55 56 57` |
| LookupFormByID | 47401 | 0x5DE3B0 | `89 4C 24 08 53 48 83 EC` |

Data: player 0x5F43230 (id 922868); second player pointer 0x5E61438 (id 883420); equip manager 0x61E2540 (id 938503); item-handle registry 0x5E608C0 (id 883301); keyword slots suit 0x5F00800 (910853), helmet 0x5F00858 (910855), pack 0x5F008B0 (910857), body apparel 0x5F00908 (910859), head apparel 0x5F00960 (910861). Each slot must hold a form of type 4 (keyword) after data load, or the mod stands down.

Offsets: actor form id `+0x28`, form type `+0x2E` (ARMO 0x22, actor reference 0x4B, keyword 4), keyword interface `+0x68`, inventory list `+0xA0` (its owner handle at list `+0x38`), its lock `+0xA8`, life state in `+0xF8`, process `+0x228`, cached mask `[process+8]+0x570`. Inventory entry: object `+0`, instance `+8`, stack count `+0x10`, stacks `+0x18` (16 bytes each, count at `+8`), flags `+0x20`.

---

## 5. Behaviour, case by case

"Listed" means in quick loot and in the container menu. "After reload" also covers leaving the cell and returning.

| Who / state | What is listed and takeable | What is seen | After reload |
|---|---|---|---|
| Dead enemy in suit, untouched | suit, helmet, pack, the added clothes, weapons, everything else | suit, as vanilla | same |
| Suit taken, helmet and pack left on | the rest | clothes, with the helmet and the pack still on (mask 0x0E) | same, also when the engine computes a fresh mask (cache 0 on a cell return) |
| Helmet taken, suit on | the rest | suit, bare head or hat | same |
| Pack taken, suit on | the rest | suit without pack | same |
| Clothes taken, suit on | the rest | suit | same |
| Suit and clothes taken | the rest | skin | same |
| Dead civilian, guard or named character in clothes | clothes, hat, everything else | as vanilla; skin once the clothes are taken | same |
| Dead human in suit who already had clothes | all of it | suit, then own clothes; nothing added | same |
| Died with the suit hidden (clothes shown, suit worn, mask 0x18) | suit, helmet and pack removed at death (deleted). Listed: clothes, hat, the rest | as it died: clothes (skin if it wore none) | same |
| Same body, clothes taken | the rest | skin | same |
| Died with the helmet hidden under a hat, suit shown | helmet removed at death. Listed: suit, pack, hat, clothes, the rest | as it died: suit and hat | same |
| Died with no 3D (out of view) | everything it wears; nothing removed (no mask at death) | everything it wears, from the first time it is drawn | same |
| Body from before the mod (rule 7) | not specially handled: whatever S1 lists (its worn gear, hidden pieces too); nothing removed, no clothes added | not specially handled: corrected only if and when the engine asks S5 for its mask | not specially handled |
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

`marthLootFix.ini` (in `Data/SFSE/Plugins/`), read once at load. A missing file or key means the default.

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
4. `MaskFix.h/.cpp`: S5 with the rule for the dead, the repair queue and job (retry and expiry as in 3.3). No SFSE load or save messages are used, and no load seat.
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
12. `Main.cpp`: wiring, the frame seat S10 (`FrameGate.h`; formerly an SFSE per-frame task), the rival check of 3.11, one summary line at start.
13. The probe code stays in the tree behind a build flag and is off in the release build.

---

## 8. Traps and conflicts

**Engine Fixes** (its DLL was disassembled for compatibility only).
- **READ** it replaces Actor vtable slot 0x134 (0x4CB9BE8), but only if the slot still holds the vanilla pointer; otherwise it reports an error and its fix is lost. **v1 must never write that slot.** S5 is a detour on the function itself; Engine Fixes calls the original through the pointer it saved, so every call still passes S5 (**OBSERVED** with the probe).
- **READ** its replacement returns the original's value unchanged on every exit; it skips the player and form id 0, and its extra work (side effects only) runs for a narrow set of actors tied to the player (**INFERRED** from its tests: companions). The value a dead stranger gets is the original's.
- **READ** it also polls the player's cached mask. Not our concern.

**Other traps.**
- No SFSE save or load message exists in 0.2.21. Anything that needs "after the load" must be a per-actor test in the jobs of the frame seat S10 (3.3).
- S5's rule must stay idempotent and must never use state of its own: the engine stores its result and feeds it back as the next input.
- The repair job must not drop an actor just because it is not yet dead-and-ready. Retry, then expire.
- Do not add to an inventory inside a loot call. The quick-loot and transfer code holds pointers to entries across `RemoveItem`. All adding is done by the clothes job on the main thread.
- The mask function is hot (about 24 calls a second, **OBSERVED**) and runs on many threads. S5 does no logging, no allocation and takes no lock of ours; the queue push is a fixed ring with an atomic index.
- `Eligible` must stay lock-free: S1 runs under the read lock on HUD threads and under the write lock in quick loot.
- S9 calls Unequip (0x19A2780) on whatever thread called `RemoveItem`, after releasing the inventory lock it took to find the entry. The engine does the same (container transfer, load reset on loader threads, **OBSERVED**).
- The container transfer already tries to unequip through the toggle wrapper, which can refuse (locked piece, keyword cases) or hand the job to the AI process. S9 then finds the piece still worn and forces it. **INFERRED**: a queued unequip that later finds the piece gone does nothing; check R4.
- The Equip call's (0x19A20C0) sixth argument must be 0, or the clothes are marked "cannot be unequipped". Equip is 0x19A20C0 and Unequip 0x19A2780, not the other way round (fix round 1; HostTest checks both against the console commands' workers).
- The hidden-gear strip removes through the S9 gateway (the original), never through the detoured entry, and with no destination: S9 must not see it as a loot, and nothing may receive or drop the item.
- Smart-pointer results from keyword tests must be released (pattern at 0x18E5833 to 0x18E5859).
- A second plugin detouring 0x18E5650 or 0x19480B0 shows as changed first bytes. The mod then stands down as a whole and says which seat.
- Game update: ids resolve to other RVAs or bytes differ; same stand-down.
- Public repository: no personal paths, names or long listings in docs or logs.

**Threading summary.** S1, S1b: any thread, any lock, reads only. S5: any thread; calls `WornCount` as the engine does; for a dying body pushes a raw-mask note, and for a body whose cache differs a repair request (lock-free rings; the jobs are the only readers). S7: death thread, read lock held, queue push only. S9: caller's thread, takes the write lock (recursive). S6: main thread, sets a thread-local. S10: the engine's main thread at the top of the main-loop pass, after the original command-queue run (so after SFSE's tasks and outside SFSE's task mutex), before the pass's job phases; gate: main thread id and a new engine frame. Jobs: there, once per engine frame. Only S10 logs, allocates or takes engine locks after load; the other seats push to rings only.

---

## 9. Offline checks (no game)

1. Seat verifier against the exe on disk: every id, RVA, byte string and call target in section 4.
2. Host tests of stage 1 and stage 2 (section 7).
3. `SuitFamilies.inc` regenerated from Starfield.esm is identical to the committed file; every pool id is an ARMO with the body-apparel keyword and is playable.
4. Static check that the DLL imports nothing beyond the C runtime and kernel functions, and that no non-MIT header is included.
5. The Engine Fixes guard: a test that fails the build if any code writes to the mask vtable slot.

---

## 10. The single in-game run

One session with the full build, `bLogChecks=1`. It is driven with console commands; each step has one log line that decides it. Bodies from before the mod are not part of it (rule 7).

| Step | Do | Pass when the log says | Settles |
|---|---|---|---|
| R0 | (removed in fix round 3: pre-mod bodies, rule 7) | | |
| R1 | kill a suited pirate; console `unequipall` on the body; then `equipitem` clothes on it | `mask <id> 7->18 by=engine`; screenshots: skin, then clothes | **stage 1 gate**: corpse draws skin and clothes |
| R2 | kill a second pirate; open quick loot; console `showinventory` on the body | `clothes <id> added=<form> equipped=1 tries=<n>`; list shows suit, helmet, pack, clothes; showinventory marks the clothes worn | human keyword test, death job, equip on a corpse (bug A of run 1) |
| R3 | on that body TAKE the suit first, then the helmet, then the pack, then the clothes | `S9 unequip` four times; masks 7->0E, 0E->1C, 1C->18, then unchanged; screenshots: clothes with helmet and pack, clothes with pack, clothes, skin | S9, handle matching, helmet and pack drawn without the suit, redraw with unchanged mask |
| R4 | third pirate: TRANSFER, take the suit alone, then Take All | `S9` lines; nothing left; skin | wrapper hand-over, Take All |
| R4b | in a breathable interior where suits are hidden, kill a human who wears a suit over own clothes; look; open the body; take the clothes | `strip <id> item=<form> bit=1` (and `bit=2`, `bit=4` for a worn helmet and pack), no `clothes ... added` line; the list has no suit, helmet or pack; the body looks as it died (clothes); after the clothes, skin | hidden gear removed at death, the strip path (no drop in the world, no crime) |
| R4c | (fix round 3; simplification) a suited human carrying a spare of its own suit (console `additem` the suit's form) killed in a breathable interior | one `strip <id> item=<suit> bit=1` line without FAILED and `showinventory` keeps the spare, unworn; or, when the spare's entry is before the worn one, `FAILED: an entry of the same object is before the worn one, not removed` with suit and spare still there | handle removal beside a spare (the worn entry named, an earlier one refused) |
| R4d | (fix round 3) kill a suited human out of view (another room, or `kill` on a far actor), then go to the body | either a `strip` line for pieces hidden at death, or `strip <id> none: no mask at death`; the body shows and lists everything it still wears | death with cache 0 (finding 5) |
| R5 | save, load | no `repair` line for the bodies of R1 to R4d (their saved masks are already right); screenshots unchanged | the engine saves what S5 produced, and no load seat is needed (3.3) |
| R6 | `coc` to another cell and back | bodies whole, also right after the cell loads; a reset cache shows as `repair <id> 00-><c>` or as no line at all (a writer stored first) | cell unload and return; what a fresh build draws before the first store (the watch list is gone) |
| R12 | (fix round 3) kill a human, load another save within a second or two | no `strip` or `clothes` line for that id after the load except `skipped: not a dead human any more` | stale state across a load (finding 7a) |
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
2. Every 3D build after a cell return goes through a writer of the cache or the mask function (R6). `ApplyWornVisibility` never draws a dead human from the cache-0 fallback (READ, 2.4), every writer stores S5's value from 7, and S5 queues a body it was asked about. Fix round 3 removed the watch list that filled a 0 cache on its own. Still open: what a fresh build draws before the first store.
3. The actor keyword test sees the race's `ActorTypeHuman` (R2).
4. A hand-over by the toggle wrapper is harmless after S9 forced the unequip (R4).
5. Console `resurrect` hands out the outfit again (R7).
6. The life state of bleedout (R9). The design does not depend on it.
7. NPC looters remove through `Actor::RemoveItem` (R11).
8. Vanilla quick loot without StarUI HUD has no Take All (DATA only; a second launch would show it).
9. The worn flags are part of the loaded inventory, so the rule sees the true worn state as soon as the saved mask is back (R5: an untouched suited body must log no repair and keep its suit).
10. A helmet is drawn without the suit bit, as a pack was seen to be (R3).
11. The engine sets a helmet or pack bit only when that piece is worn, so clearing the bit of an unworn piece never changes an untouched body (R2: screenshot before touching).
12. How to find the perk form of the optional sell-price ESM (3.9). Needs one more read, not a run.
13. The file names of the two rival mods (3.11). Needs a look at their download pages.
14. (Fix round 1) Equip (0x19A20C0) puts clothes on a body at life state 1, or only a few frames later (R2). The job retries for 300 frames either way.
15. (Fix round 1) The hidden-gear strip deletes the piece, drops nothing into the world and raises no crime (R4b): READ from 0xB66680, not yet seen.
16. (Fix round 1) The player has no parent cell (+0xB0) at the main menu and for a while during a load, so the sell-price perk waits until the player has been in the world for 600 frames (run 1 added it at the main menu and again after the load).
17. (Fix round 2) The handle removal takes the piece itself or an entry equal to it by 0x63F060, and the handle stays valid between the unlock and the removal (INFERRED: the entry-removal function 0x644440 makes and releases handles, so the engine keeps the registry when entries move): R4b/R4c show it.
18. (Fix round 3) The mask function's vfunc +0x560 and `ApplyWornVisibility`'s vfunc +0x558 name the same body 3D, so "the function returned 0" means "nothing drawn" (INFERRED from both being the 3D getters the two functions test before any work): R4d.
19. (Fix round 3; fix round 4; fix round "pending state cleared on load") Closed by design (fix round "run 6: load detection": SFSE 0.2.21 sends no PreLoadGame, READ; the frame seat watches the save/load manager instead, 3.5): at a load every clothes job and raw note is dropped, and ring items stamped before it are dropped at the pop (3.5, "Across a save load"); since fix round "runs 12-14" only once the load has run, and repair requests are kept. Open: the thread of the message (the `load: cleared` line says), and a death pushed after the message from the world being left (R12).
20. (Fix round 3) Which thread frees or downgrades an actor's process. The repair job writes only bodies the engine asked S5 about a frame earlier, on the main thread, like the equip core; a race with a process freed on another thread in between is not excluded by reading.
