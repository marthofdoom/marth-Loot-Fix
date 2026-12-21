# Starfield Worn Loot: hook plan (tier A)

Planner pass, 2026-12-20. Plan only, no plugin code. Game: Starfield.exe 1.16.244.0, read on disk. Address ids are from `versionlib-1-16-244-0.bin` (format 5: 96-byte header, then `u32 rva[id]`).

Every address below is an RVA (image base 0x140000000). "READ" means I read it in the disassembly of this exe. "DATA" means read from Starfield.esm. "INFERRED" means a conclusion I did not see proven. Names of engine functions are mine unless a string in the exe gives them.

Tools used: a small Python script on top of capstone and the address library.

> **Superseded by `PLAN-V1.md` (2026-12-20).** Section 1 (why vanilla hides worn gear) and 4.3 (version checks) still hold. The following statements here are wrong or dropped; V1 has the right ones:
> - 1.6 and "No seat needed": `Actor::RemoveItem` does **not** unequip armour on a corpse. A seat on it (S9) is required. See V1 2.2 and 3.4.
> - S1 note: container menu mode 1 is not known to be pickpocket (a separate `PickpocketMenu` exists). See V1 2.1.
> - S5a/S5b: the mask is corrected in the value the mask function returns, by a detour on the function, never through the vtable slot and never by zeroing the cache. The frozen mask is also stored in the save. See V1 2.4, 2.5, 3.3.
> - S7: the roll is also called for worn weapons; the rule must test for ARMO first. See V1 3.5.
> - S8 is dropped; clothes are queued from S7 and added on the main thread. See V1 3.5.
> - "local equals 3" in the transfer function is a status value, not a mode. Quick loot has no Take All of its own; the button is StarUI HUD's. See V1 2.8, 3.6.
> - Section 3b (sale value lowered by damage) is dropped: prices stay vanilla, and v1 has no plugin file.

Sources not used: CommonLibSF, and the mods 16455, 5924, 4600 (not opened). SFSE 0.2.21: only `sfse/PluginAPI.h` is MIT (its LICENSE says the rest is "not under a permissive license"). I read `GameForms.h`, `GameExtraData.h`, `GameReferences.h` and `GameEvents.h` only to name form-type and extra-type numbers and a few field offsets, and each one used below was then confirmed in the exe. Nothing from them may be copied; the plugin writes its own declarations (section 6).

---

## 1. Why vanilla hides worn gear

Short answer: it is a deliberate engine rule, not a side effect. Worn armour stays in the corpse's inventory, flagged as equipped. Two things keep it out of reach, and a third makes the body break if you force it.

### 1.1 The rule: one worn piece is subtracted from the lootable count (READ)

`LootableCount(item, containerHandle*)` = **0x1732350, id 96190**. It sums the stack counts, then:

- if the item's object is ARMO (form type byte `[form+0x2E] == 0x22`), and
- the item is equipped (`[item+0x20] & 7`), and
- the container resolves to an Actor (type 0x4B) that is not the player (`PlayerCharacter*` at 0x5F43230, id 922868), and
- the actor does **not** have the keyword in default object `ShowWornItemsKeyword_DO` (form slot 0x5EFCB78, id 910131), and
- `IsArmorRack(actor)` is false (**0xF38600, id 73733**: actor flag `[actor+0x4B0] & 0x200` and keyword `WorkshopArmorRackKeyword_DO`, slot 0x5F0C620, id 913511),

it returns `count - 1`. A single worn suit therefore has a lootable count of 0.

There is no "is dead" test anywhere in it. The rule is "an NPC's worn armour cannot be taken", alive or dead. (READ)

Who uses it (READ, all call sites found by scanning .text for rel32 references):

| caller | id | what |
|---|---|---|
| 0x1EADF60 | 113674 | container menu item filter (mode 0 path: show only if count != 0) |
| 0x1EB01A0 | 113697 | container menu transfer (clamps the amount, twice) |
| 0x147D0B0 | 86514 | quick-loot transfer from a corpse |
| 0x14684C0 | 86167 | HUD rollover item data |
| 0x149DB40 | 87007 | item card data |
| 0xB613D0 | 63549 | "best lootable item" visitor, used by Actor code 0x194C0E0 (id 101169) |

DATA: in Starfield.esm, keyword `ShowWornItemsKeyword` (0x0012DFF1) is carried by exactly one record, `Mannequin_FemaleTemplate` (NPC_ 0x001EE4D6). So Bethesda built the switch and uses it only for mannequins. INFERRED: the intent was "never let the player undress NPCs", and the 10% copy was added as the consolation.

### 1.2 The 10% copy (READ)

`DeathDropWornArmor(actor)` = **0x18DA660, id 100459**. Under the inventory read lock it walks the list and calls the per-item function **0x18DA910, id 100460** for every equipped item (call at 0x18DA76D). That function: ARMO only; form vfunc +0x130 with the instance data must return true (INFERRED: "is playable"); chance = `fEquippedArmorChanceToDrop` (0x5EF1E18, id 907407) × (1 + actor value from `EquippedArmorChanceToDropMultAV_DO`), clamped 0..1; on success it pushes a **copy** of the item into a local vector. Then, under the write lock, each copy is added to the same inventory as a new, not-equipped entry (0x643360, id 48566). So the loot you see today is a duplicate; the worn piece is untouched.

Called from three Actor virtuals (READ): 0x18D8EA0 (id 100451, at 0x18D8F27, after an `IsDead(false)` check), 0x1906250 (id 100770, at 0x190850C), 0x190B500 (id 100777, at 0x190B5C1). Whether one death can reach it more than once, or a load can, is NOT known (probe P4).

### 1.3 Hypothesis "the body breaks" (cause 1 of the findings doc): CONFIRMED, and here is the mechanism

What an actor shows is a 5-bit mask: spacesuit, helmet, pack, apparel body, apparel head. The table at 0x4A50F60 pairs five condition forms with five keywords (READ): `ActorShouldShowSpacesuit/Helmet/Pack_DO`, `ActorShouldShowApparelBody/Head_DO`.

- The mask is computed by Actor virtual slot 0x134 (vtable offset 0x9A0): **0x18E5650, id 100538** ("ComputeWornVisibilityMask").
- The mask is cached at `[[actor+0x228]+8]+0x570` (AI process, then its second pointer). (READ)
- The first thing that function does (0x18E5687 to 0x18E56AE, READ): `if (actor->IsDead(true) && process && process->p8 && cache != 0) return cache;`. `IsDead` is vfunc +0x868 = 0x18E4540, id 100522, which tests the life-state bits at `[actor+0xF8] & 0x1E0000`. **For a dead actor the mask is frozen.**
- The unequip core **0x19A20C0, id 101949** ends with (0x19A2374 to 0x19A23DC, READ): `mask = actor->vf9A0(); if (mask != cache) { cache = actor->vf9A0(); ApplyWornVisibility(actor) /*0x18E6770, id 100540*/; queue 3D update }`. On a corpse the mask equals the cache by construction, so nothing is refreshed.

DATA: `ActorShouldShowApparelBody` is "not wearing a SpacesuitBody keyword item", and the "apparel body" keyword is `ArmorTypeApparelOrNakedBody`, so the bare body is itself an "apparel body" part. While the frozen mask says "suit shown", the body under it stays hidden. Take the suit and you are left with the head. INFERRED only in the last step (I did not watch it render), but every link before it is READ or DATA.

So the other mod's claim is right, and the precise cause is the dead-actor early-out in id 100538.

### 1.4 Hypothesis "nothing underneath" (cause 2): CONFIRMED in data, and the engine depends on it

DATA: `ActorShouldShowSpacesuit` (CNDF 0x00194ABF) is: human-like race AND force-hide AV != 1 AND wears SpacesuitBody AND ( **wears no InventoryCategoryApparel item** OR gameplay says so (not breathable, zero-g, hazard) OR cosmetic setting OR location keyword `LocTypeShowSpacesuit` ).

An NPC with no clothes always shows the suit, anywhere. That is how suit-only pirates are kept from ever showing a bare body. It also means: **giving a living pirate clothes changes how he looks** (he would drop the suit visually in sealed, breathable interiors, like UC troops do). See section 3.

### 1.5 Hypotheses 3, 4, 5

- Economy (3): nothing in the code speaks to motive. INFERRED, unchanged.
- Non-playable items (4): the UI visibility predicate `IsItemShownInUI(item)` = **0x17321A0, id 96189** rejects items whose form vfunc +0x130 returns false (READ; "playable" is INFERRED). So skins and other non-playable ARMO stay hidden without any work from us. The same function also hides equipped ARMO whose stack has an ownership extra (type 0x1F) that resolves to a non-player Actor, unless that actor has flag `[actor+0x208]` bit 26 or is an armour rack (READ). For ordinary corpses this clause should not trigger (INFERRED: ownership extras normally point at NPC_ or FACT forms; probe P5).
- Phantom loot lists (5): data only, no engine seat. Out of scope of this plan; handle in the ESP.

### 1.6 Take paths already know how to undress an actor (READ)

- Container menu transfer 0x1EB01A0: if the item is equipped and the lootable count equals the full count, it sets a local flag (0x1EB05C1) and later calls the unequip wrapper **0x19A3330, id 101954** (equip manager pointer at 0x61E2540, id 938503) before `RemoveItem` (REFR vfunc +0x458). Not limited to mannequins.
- Quick-loot corpse transfer 0x147D0B0: amount = `LootableCount`, then `RemoveItem` (vfunc +0x458). For actors that is 0x19480B0 (id 101136). It does contain a call to the unequip core (0x19481DC), but **that call is skipped for a dead actor** (READ, corrected after the probe build): at 0x19480FC it calls `IsDead(false)` and, when true, jumps to 0x194822F, past the call. Even for the living it is reached only for weapons (type 0x30, test at 0x1948133).

So once the count stops being reduced, the container menu has an unequip step (its exact condition is not pinned, see PROBE-GUIDE.md), but **quick loot probably needs our own unequip** before the vanilla removal (INFERRED: the base `RemoveItem`, id 63579, was not followed through its virtual calls; probe P3). The visual refresh is missing in both, because of 1.3.

---

## 2. Proposed seats

Six patches in three groups. All are verified by id → expected RVA → expected original bytes before anything is written (section 4.3).

Group L (listing + visuals) is all-or-nothing: S1 must never be active without S5a and S5b.
Group D (death) needs group L. Group T (take all) needs group L.

### S1. Listing, counts, single take (group L)

- Where: inside `LootableCount` 0x1732350 (id 96190), **offset +0x10E, RVA 0x173245E**.
- Original bytes: `E8 9D 61 80 FF` (call 0xF38600, id 73733, `IsArmorRack`). At the call `rcx = Actor*` (the container). Returns bool in `al`; true means "do not subtract".
- Hook: replace the rel32 with a call to our thunk: `return IsArmorRack(actor) || (!tlsInTakeAll && Eligible(actor));`.
- Why here: this call is reached only when the item is equipped ARMO, the container is a non-player Actor, and the actor lacks `ShowWornItemsKeyword`. It is the last test before the subtraction, it is a plain 5-byte call (no prologue to relocate), and it serves every consumer in the table in 1.1 at once: quick loot, container menu filter, the transfer clamps, item cards. No menu file and no UI data structure is touched, so StarUI Inventory sees normal container data.
- `Eligible(actor)`: not the player; `IsDead(true)` (vfunc slot 0x10D); human (keyword test through the actor's keyword interface at `actor+0x68`, vfunc +8, as the engine does at 0x173242B; which keyword or race form is a data decision, e.g. `ActorTypeHuman`); not an armour rack. Pure reads, no allocation, no locks: the callers hold the inventory read lock and may be on a UI thread.
- Not touched on purpose: `IsItemShownInUI` (id 96189) and the container menu filter's own equipped branch at 0x1EAE010 to 0x1EAE165, which runs only when the menu mode byte `[menu+0xD80] == 1`. INFERRED: mode 1 is pickpocket (it evaluates perk entry point 0x3D on equipped items), mode 0 is normal looting. If probe P1 shows corpses open in mode 1, a second seat is needed at 0x1EAE022 (`E8 D9 A5 08 FF`, same callee, same thunk). Do not add it blind.

### S5a + S5b. The corpse updates visibly when a piece is taken (group L)

- S5b where: unequip core **0x19A20C0 (id 101949), offset 0**. Original bytes `48 89 5C 24 18` (`mov [rsp+18h], rbx`, exactly 5 bytes, position independent). Entry detour with a gateway that runs those 5 bytes and jumps to +5. Arguments seen at the call site 0x19481B6: `rcx = manager, rdx = Actor*, r8 = &{object, instanceData}, r9 = slot`, then five byte-sized stack arguments.
  Hook: `if (actor is dead and not the player) tlsUnfreeze = actor; r = original(...); tlsUnfreeze = null; return r;` (restore on every path).
- S5a where: **Actor vtable (RVA 0x4CB9248, id 451614), slot 0x134, slot address 0x4CB9BE8**, currently pointing at 0x18E5650 (id 100538). On disk the 8 bytes are `50 56 8E 41 01 00 00 00` (vanilla only; do not require it, see below). Leave the PlayerCharacter vtable (0x4CBC448, id 452447) alone.
  **This slot is shared with other plugins (READ, corrected after the probe build).** `StarfieldEngineFixes.dll` with `bFixCompanionFacialExpression=1` (on in the test list) replaces the same slot during its own load. It does so only if the slot still holds the vanilla pointer, and treats anything else as an error; its replacement calls the pointer it found first and returns that result. So stage 2 must:
  - **chain whatever is in the slot**: save the pointer found there and call that as `original`, never 0x18E5650 directly;
  - **install after the other plugins**: not in `SFSEPlugin_Load`, but once every plugin has loaded (SFSE's data-loaded messages or the first frame after them);
  - **never require the vanilla pointer**: a different value is not a reason to stand down. The byte check in 4.3 does not apply to this seat. Log the owner instead.
  The probe build does not touch the slot. It logs once what the slot holds and which module owns it (`stage 2: mask slot ...`).
  Direct callers bypass the vtable, but that does not matter here (READ): all seven (0x15CB7A9, 0x15D1FF4, 0x1634697, 0x18C5D63, 0x195C6E2, 0x1A851EF, 0x1EAC6E1) pass the player. The 3D load asks for the loading actor's own mask through the vtable, at **0x195C706**; 0x195C6E2 in the same function is one of the player calls.
  Hook: `if (tlsUnfreeze == this) { p = this->process ? this->process->p8 : null; if (p) { old = p->mask570; p->mask570 = 0; fresh = original(this); p->mask570 = old; return fresh; } } return original(this);`
- Effect: during an unequip on a corpse the mask is computed for real. The engine's own code at 0x19A2374 then sees `fresh != cache`, stores it, calls `ApplyWornVisibility` and queues the 3D update, exactly as for a living actor. We call no rendering code ourselves. After that the corpse is frozen again at the new, correct mask.
- Why here: the freeze is the cause (1.3). Lifting it only for the duration of an unequip on a dead actor is the smallest change that fixes it. It covers every way a corpse can lose a worn piece: our loot paths, scripts (`RemoveItem`, `UnequipItem`), followers, other mods. Corpses that nobody touches keep the look they died with, which is presumably why Bethesda froze them.
- Fallback if the reviewer rejects an entry detour on a 50-caller function: S5a alone, deciding by return address (0x19A238C and 0x19A23AB inside id 101949). Fewer patches, but brittle; not recommended.
- Known cosmetic result (DATA): helmet and pack are shown only while a SpacesuitBody item is worn. If the player takes the suit and leaves the helmet, the helmet stops being drawn but stays lootable.

### S6. Take all (group T)

- Where: container menu take-all loop in 0x1EAF110 (id 113690), **offset +0x2C2, RVA 0x1EAF3D2**. Original bytes `E8 89 7B 00 00` (call 0x1EB6F60, id 113792, the per-item worker, which calls the transfer with amount -1).
- Hook: `tlsInTakeAll = true; r = original(...); tlsInTakeAll = false; return r;`. With the flag set, S1 answers as vanilla, so Take All leaves worn gear on the body.
- Recommendation: Take All does not strip. Undressing is a deliberate act, one piece at a time. An INI key can turn this off.
- NOT PINNED: that 0x1EAF110 is the Take All handler is INFERRED from its shape (walks the whole list, filter 0x1EAF090, amount -1). The sibling 0x1EAF5D0 (id 113692) is resources-only (its worker 0x1EB7420 requires form type 0x28). The quick-loot HUD take-all route was not found: 0x14820C0 (id 86565) has one direct caller, 0x1481348 in the container button handler (id 86559). An earlier version of this plan named 0x148A7F0 (id 86685) as a second caller; that was a false match, the bytes at 0x148A82C are the displacement of a `vmovaps`. For corpses I found only the single-item path. Probe P2 before coding S6. Until then S6 stays out and Take All will strip in the container menu.

### S7. The 10% duplicate (group D)

- Where: `DeathDropWornArmor` 0x18DA660 (id 100459), **offset +0x10D, RVA 0x18DA76D**. Original bytes `E8 9E 01 00 00` (call 0x18DA910, id 100460). At the call `rcx = ctx*` with `ctx[0] = Actor*`, `rdx = item*`; returns `eax == 1` to continue.
- Hook: `if (Eligible-at-death(actor)) return 1; return original(ctx, item);`
- Why here: it is the roll itself. Skipping it for actors whose worn gear is now lootable removes the duplicate and leaves robots, creatures and mannequins on vanilla behaviour.

### S8. Clothes at death (group D)

- Where: same function, **offset +0x74, RVA 0x18DA6D4**. Original bytes `E8 E7 FA FF FF` (call 0x18DA1C0, id 100456, `rcx = [[actor+0x98]+0x138]`, `rdx = Actor*`, bool result is kept in r12b). No inventory lock is held at this point (the read lock is taken at 0x18DA72F).
- Hook: `r = original(a, actor); if (NeedsClothes(actor)) QueueGiveClothes(handle of actor); return r;`. The queued job runs on the main thread through SFSE's task interface (MIT header) and does the add + equip. Do not add or equip inside the thunk.
- See section 3 for which clothes and why this moment.

### No seat needed

- Single take from the container menu: vanilla code has an unequip step (1.6). **Not so for quick loot**: `Actor::RemoveItem` skips its unequip call for a dead actor (1.6), so stage 2 probably needs one more seat there, in front of the removal in 0x147D0B0. Not designed yet; decide after probe P3.
- Save and load of a stripped corpse: the inventory and equipped flags are ordinary save data. No co-save, and SFSE 0.2.21 has no serialization interface anyway. Whether the cached mask is saved is unknown; either it is rebuilt (cache 0 is not frozen) or it holds the post-strip value. Probe P6.
- Followers and scripts reading a corpse's inventory: script inventory functions do not go through `LootableCount` (its only callers are the six in 1.1). They already see worn items today. The one engine consumer that changes is the "best lootable item" visitor (id 63549 → Actor code id 101169): NPCs that loot bodies could now pick worn gear. If they do, S5 keeps the corpse correct. Probe P7.

---

## 3. What is underneath: giving clothes (decided: they get clothes, and the clothes are worn gear)

Constraint from 1.4: clothes on a **living** suit-only enemy change his look, because the suit is then shown only when gameplay, cosmetic or location conditions ask for it. Clothes on a **dead** one change nothing until we strip him, because the mask is frozen.

Options for the moment:

| option | effect | verdict |
|---|---|---|
| A. At spawn, while alive | changes how living pirates look in breathable interiors; touches every spawn | no |
| B. At death (seat S8) | invisible until stripped; one event per actor; the clothes are in the list as worn gear from the first look | **recommended** |
| C. When the loot list is first built | the predicates run under the inventory read lock; adding items there needs the write lock | no (deadlock risk) |
| D. When the suit is taken | body is bare for at least a frame; clothes would not be listed beforehand | no |

Recommendation: B.

- Who: `NeedsClothes(actor)` = eligible human, wears an item with the SpacesuitBody keyword, wears nothing with `InventoryCategoryApparel`. Evaluate again inside the queued job (state may have changed).
- Which outfit: a faction → clothes table in an INI (form ids, with a default). Vanilla has usable sets (DATA): `Outfit_Clothes_CrimsonFleet_Any` (0x002EB236, a levelled list of Crimson Fleet clothes), `Outfit_Clothes_First_Mercenary_01_with_Hat` (0x00133D53), `Outfit_Clothes_Miner_UtilitySuit_NoHardhat` (0x0005FB92). Spacer and Ecliptic have no clothes outfit of their own; the mapping is a content decision for marth. The plugin resolves one playable ARMO from the chosen list itself. Do not call the engine's `SetOutfit`: the Papyrus native (0x1FC9F60, id 116765) writes the outfit into the **base NPC** (`[base+0x398]`), which is shared.
- How: add one item to the corpse, then equip it through the equip manager. NOT PINNED: the equip entry point. Candidates are 0x19A66B0 (id 101963) and 0x19A7120 (id 101964), both next to the unequip core; neither signature was confirmed. The coder's first task is to pin it and the add-item call from the binary (start from the Papyrus natives: `AddItem` 0x2067EA0 id 118224, `UnequipItem` 0x1FCB970 id 116793 which calls actor vfunc +0x490). If equipping on a dead actor turns out not to work (probe P8), stop and report; do not improvise.
- Once only: there is no co-save, so no stored marker. Guard with a run-time set of form ids plus the state test above. A corpse whose suit was already taken fails the test, so a repeated death call cannot re-dress it. Remaining hole: suit left on, clothes taken, death function fires again (only if P4 says it can).
- Saved corpses: clothes given are vanilla forms in the normal inventory, so they save, load and survive uninstalling the plugin. Corpses that died before the plugin was active get no clothes and show the vanilla bare body when stripped. Accept this; corpses are cleaned up by `iHoursToClearCorpses`. A catch-up pass would need its own seat (3D load, Actor vfunc 0x195C3F0, id 101294) and is not worth it now.

---

## 3b. Sale value lowered by damage (decided: value only, never whether it can be taken)

Where value lives (READ): `GetValue(form, &instanceData)` = 0x5FBC20, id 47836. It first asks the instance data (vfunc +0x40) and uses that unless it returns -1; otherwise the base record. So a per-instance value is an instance-data property, and instance data is produced by object mods.

Options:

| option | how | verdict |
|---|---|---|
| A. Attach a "Damaged" object mod (OMOD with a Value multiplier) to the worn stack at death | engine function behind Papyrus `AttachModToInventoryItem` (native 0x206A790, id 118251; inner callee not yet pinned) | **recommended**: saved natively, visible in the UI, survives uninstall as plain data, stacks correctly |
| B. Hook `GetValue` | global, hot, affects vendors and every item | no |
| C. Write instance data fields directly | layout unknown, save behaviour unknown | no |

Needs an ESP with a few OMODs (for example -25 / -50 / -75% value) and their names. Attach in the same queued job as S8, before the clothes.

What damage information exists at death:

- The killing blow: event sources `TESDeathEvent`, `TESHitEvent`, `ActorKill::Event` exist (names are RTTI strings in the exe; the last-hit data sits in the AI process, strings `HitData`, `LastHitCritical`, `DamageCauseType`). Layouts NOT pinned.
- Totals: the engine keeps no "damage this actor took by type" record. If the rule should be "how shot-up was he", the plugin has to add up hits itself from `TESHitEvent` in a small run-time table keyed by actor, dropped at death or unload. If the rule is "what killed him" (explosive, energy, ballistic, melee), the last hit is enough.
- Recommendation: start with total damage taken relative to max health, plus the kill's damage type, both from `TESHitEvent`. Pinning that event's layout is a separate small RE task; it adds an event sink, not a code patch.

---

## 4. Traps, conflicts, threading, version mismatch

### 4.1 Traps

- **Essential and unconscious actors**: `IsDead(true)` accepts life states 1, 2 and 5 of the field at `[actor+0xF8]` bits 17..20; `IsDead(false)` also accepts 7 (READ). Which number is "bleeding out / unconscious" is INFERRED. Use `IsDead(true)` and confirm with probe P9 that a downed essential NPC and a stunned (EM) NPC are not eligible.
- **Quest items**: the vanilla quest-item checks sit in front of or beside ours and are untouched (0x63FAF0, id 48520, INFERRED meaning; used by the take-all worker and the visitor). Do not loosen them.
- **Non-playable items and skins**: hidden by `IsItemShownInUI` and skipped by the take-all filter 0x1EAF090 (both test vfunc +0x130). S1 may report a full count for them but nothing lists or takes them. The findings doc's "map to a playable twin" is a data feature, not in this plan.
- **Robots, creatures, mannequins**: not eligible, vanilla in every seat.
- **Pickpocketing**: `Eligible` requires dead, so living NPCs keep the vanilla count. The mode-1 filter branch is not patched.
- **Followers' trade menu**: living, so unchanged.
- **The 10% roll**: removed only for eligible actors (S7). If group D is off while group L is on, duplicates appear; that is why D depends on L but should normally ship together with it.
- **Player's own death, player corpse**: excluded everywhere (`!= PlayerCharacter`).
- **Other loot mods**: if another mod gives actors `ShowWornItemsKeyword`, the engine never reaches our S1 thunk for them; the two coexist. If another native mod has already patched one of our seats, the byte check fails and we stand down (4.3). I could not learn the DLL names of mods 16455 and 5924 without opening them; detect by seat bytes, not by name.
- **Equip conflicts when adding clothes**: clothes and spacesuits must not share a slot. UC NPCs wear both (DATA), so INFERRED fine; probe P8.
- **S5a re-entry**: the engine calls the mask virtual twice in a row at 0x19A2386 and 0x19A23A5; the hook must be idempotent (it is: it restores the cache each time).
- **3D not loaded**: with no biped the original returns early; the hook then returns 0 and the engine stores 0, which simply means "recompute at next 3D load". Harmless (INFERRED).

### 4.2 Threading

- S1 thunk: called under the inventory read lock from UI data code; thread not established. Reads only, thread-local flag only, no logging in the hot path.
- S5a/S5b: same thread as the engine's unequip; the flag is thread-local so a parallel unequip on another thread is unaffected.
- S7/S8 thunks: inside the death function; no engine calls from S8 beyond the original, work is queued to the main thread.
- Queued job: main thread, takes locks the normal way through engine calls.

### 4.3 Game version mismatch

- `SFSEPlugin_Version`: `compatibleVersions` lists 1.16.244 only; set the address-library-V2 flag only if we actually resolve through the library. SFSE then refuses to load the plugin on any other runtime and says so.
- At load, before any write, for every seat and every called function: resolve id → RVA from the address library with our own small reader (format 5), compare with the RVA in this document, then compare the original bytes at the seat. Follow `own-addrlib-design.md`: an id miss is fatal for that seat, never "next id".
- Any mismatch (except the S5a slot, see section 2): write nothing in that seat's group, log one loud line naming the seat, the expected and the found bytes, and show one message at the main menu ("Starfield Worn Loot is disabled: game version or another mod changed <seat>"). Never patch on a partial match, never search for a pattern.
- Writes go through `VirtualProtect` on exactly the bytes named here. Near stubs come from SFSE's trampoline interface (declared in the MIT header); the stub and write helpers are our own code, not `sfse_common`.

---

## 5. Acceptance checks and open probes

### 5.1 In-game checks (a person, vanilla + StarUI Inventory, then without StarUI)

1. Kill a Crimson Fleet pirate in a sealed base. Quick loot lists suit, helmet, pack and the given clothes, each once. No second copy of any worn piece over 20 kills.
2. Take the helmet in quick loot: the head appears, body unchanged. Take the pack, then the suit: the body shows the clothes at once, no floating head, no missing limbs.
3. Take the clothes too: the vanilla underwear body shows.
4. Same sequence through the full container menu, with StarUI Inventory installed and without.
5. Take All in the container menu: ammo, credits and aid leave; worn gear stays on (once S6 is in).
6. Strip a corpse, save, quit to desktop, load: the corpse looks the same and the list matches.
7. Leave the cell and come back: same.
8. Kill a robot, a creature, a turret: lists as vanilla.
9. Down an essential NPC and stun an enemy with EM: their worn gear is not listed.
10. Pickpocket a living NPC: worn armour not listed, as vanilla.
11. Open a follower's trade menu: as vanilla.
12. Outpost mannequin: put on, take off, as vanilla.
13. UC soldier (has his own clothes): no extra clothes given; stripping the suit shows his uniform.
14. Sell a looted piece from a body that took heavy fire and one from a single-shot kill: the first is worth less, both could be taken.
15. Wrong game version (rename the address library file or use a 1.16.242 exe): the game starts, the message appears, the log names the reason, nothing is patched.

### 5.2 Unresolved, each needs an in-game probe (a log-only build is enough)

- P1. Menu mode byte `[menu+0xD80]` when opening a corpse, a container, a pickpocket target, a follower. Decides whether the extra seat at 0x1EAE022 is needed.
- P2. Which function is Take All in the container menu (log entry to 0x1EAF110 and 0x1EAF5D0), and how quick loot takes all from a corpse.
- P3. Quick-loot take of a worn piece: `Actor::RemoveItem` itself does not reach the unequip core for a dead actor (READ, 1.6); does anything else on that path (log S5b entry)?
- P4. How many times `DeathDropWornArmor` runs per death, and whether it runs for a dead actor on load.
- P5. Do worn items on ordinary corpses carry an ownership extra that points at an Actor (the hide clause in id 96189).
- P6. Is the mask cache `+0x570` nonzero right after loading a save with a stripped corpse.
- P7. Does any NPC loot behaviour pick worn gear through id 63549 after S1.
- P8. Does add + equip of clothes on a dead actor work, keep the suit equipped, and leave the look unchanged until the suit is taken.
- P9. Life-state values for dying, dead, essential-down and stunned.
- P10. Thread ids of the S1 callers.

### 5.3 Not pinned in this pass (say so to the coder)

- Equip entry point and add-item call for S8.
- Inner callee of `AttachModToInventoryItem`.
- `TESHitEvent` layout and its event source.
- Meaning of form vfunc +0x130 ("playable"), of 0x63FAF0 ("quest item"), of actor flag `+0x208` bit 26, of `[menu+0xD7C]`.
- Take All (S6), see P2.

---

## 6. Minimal self-made declarations (no CommonLib yet)

Only what the hooks read. Each offset below was READ in this exe.

- `TESForm`: `formID` u32 at +0x28, `formType` u8 at +0x2E (ARMO 0x22, WEAP 0x30, KYWD 0x04, Actor 0x4B).
- `TESObjectREFR`: keyword interface subobject at +0x68 (vfunc +8 = HasKeyword(keyword, out)); base object pointer at +0x98; inventory list pointer at +0xA0 with its read/write lock at +0xA8; extra data list at +0xC8.
- `Actor`: life-state bits in the u32 at +0xF8 (mask 0x1E0000); AI process pointer at +0x228; flags at +0x208 and +0x4B0 (read-only use). Virtual slots used: 0x10D `IsDead(bool)`, 0x134 mask function, 0x8B `RemoveItem`.
- AI process: second pointer at +8; in that object the cached mask u32 at +0x570.
- Inventory list: item count u32 at +0x28, item array at +0x30, item size 0x28.
- Inventory item: object at +0x00, instance data (ref-counted) at +0x08, stack count u32 at +0x10, stack array at +0x18 (16-byte entries: extra list pointer, count u32 at +8), flags u32 at +0x20 (low 3 bits = equipped).
- Globals: `PlayerCharacter*` 0x5F43230 (id 922868); equip manager 0x61E2540 (id 938503); default-object form slots `ShowWornItemsKeyword` 0x5EFCB78 (id 910131), `WorkshopArmorRackKeyword` 0x5F0C620 (id 913511), `KeywordSpaceSuit` 0x5F00800 (id 910853).
- Functions called: `IsArmorRack` id 73733; `LookupFormByID(u32)` 0x5DE3B0 id 47401; originals of the hooked ids 100538, 101949, 100460, 100456, 113792.
- From SFSE: `PluginAPI.h` only (MIT): plugin version struct, messaging, task and trampoline interfaces.
