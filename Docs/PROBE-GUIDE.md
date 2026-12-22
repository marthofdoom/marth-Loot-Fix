# Probe build: what to do in game

The probe only watches and writes a log. It changes nothing in the game, so the 10% copies, frozen bodies and missing worn gear are all still vanilla.

- DLL: `native/build/msvc/marthLootFixProbe.dll` (build with `LOOTFIX_PROBE=1 native/build.sh`; the release build leaves it out). To test, put it in its own MO2 mod as `SFSE/Plugins/marthLootFixProbe.dll`, without the release DLL. Needs game 1.16.244 and Address Library.
- Log: `Documents/My Games/Starfield/SFSE/Logs/marthLootFixProbe.log`. On Linux that is inside the game's Proton prefix, under `pfx/drive_c/users/steamuser/`. The one from the session before is kept as `.previous.log`, so copy logs you want to keep.
- Use a throwaway save. The console steps change that save.

**First, at the main menu:** the log must say `PROBE READY: all 18 seats installed`. If it says `PROBE IS OFF`, stop; the `REFUSED` line names the reason and nothing was patched.

Once the game data has loaded there is also one line `stage 2: mask slot 0x4CB9BE8 holds ...`. With Starfield Engine Fixes installed it should name `StarfieldEngineFixes.dll`. That is expected and not an error: this build only reads that slot.

Write down the clock time of each step. Log lines carry the time and the actor's form id.

| # | Do this | Look for | Answers |
|---|---|---|---|
| 1 | Kill one armoured human enemy. | `DeathDropWornArmor ... RUN #1`, `REQUESTED=` lines | P4 (once per death?), P9 (dying and dead values) |
| 2 | Look at the body until the quick-loot list shows. | `S1 worn-piece ...`, `P5 owner lookup`, `P10 thread` | P5 (owner none, or an Actor), P10 (which threads) |
| 3 | Take one item with quick loot. | `quick loot button, corpse`, `quick loot take`, `Actor::RemoveItem` | P2 (one line per press = single item only) |
| 4 | Open the same body as a full container (the quick-loot box shows the button for it, usually Transfer), take one item, close it. | `container menu item filter ... mode[D80]=` | P1 for a corpse |
| 5 | Open it again and press Take All. | `container menu TakeAll`, then one `S6` line per item | P2 (confirms S6) |
| 6 | Open a normal chest, pickpocket a living NPC, open your companion's trade menu. In that order. | the same `mode[D80]=` lines, one group each | P1 for the other three |
| 7 | On a fresh body, open the console, click the body, enter `unequipall`. On another body, `removeallitems`. Clicking a body shows its id in the console: write it down, the log lines for that body carry the same id. | `S5b unequip core`, and `cachedMask=` on that body's lines | P3 (what reaches the unequip code on a dead actor; if `cachedMask` stays the same while pieces come off, that is the vanilla bug) |
| 8 | With at least three bodies around, save, then load that save. Wait 20 seconds and look at each body. Quit to desktop, load again, look again. `RUN #` starts again at 1 after quitting: a new `RUN #1` for a body that was already dead is the answer we want to see or not see. | `corpse re-read after load` (same session only), `worn-visibility mask function`, new `RUN #` lines | P6 (cachedMask 0 or not), P4 (does a load run it again?) |
| 9 | Bring an essential NPC to their knees: shoot your companion until they kneel (they may get angry, so throwaway save only). Stun an enemy with an EM weapon. Look at both, then wait until they recover. | `REQUESTED=` and `life=`. Both are logged before the change, so the downed value is the `life=` on that actor's next line | P9 (downed and stunned values) |
| 10 | Let companions or other NPCs stand near bodies for a few minutes after a fight. | `best lootable item (NPC looting)` | P7, part 1. No line means NPC looting did not happen, not that it cannot |

Send the log even if a step showed nothing.

The console command names in step 7 are assumed from earlier Bethesda games and were not confirmed in this exe. If the console rejects one, note that and go on.

**Warnings to report at once:** any line starting with `!!!!`. `OBSERVER FAULT` means one of our offsets is wrong; that seat's lines are then worthless. Only `OBSERVER FAULT corpse re-read after load` can also mean that a body was deleted at that moment.

## What this build cannot answer

- **P8** (add and equip clothes on a body) would change the game, so it is not in.
- **P7, part 2:** whether NPCs *pick* worn gear can only be seen once S1 is active.
- **P3 with the loot menus:** vanilla never lists the worn piece, so step 7 uses the console instead.

# Found in the disassembly while building this

READ = seen in the exe. INFERRED = concluded, not seen running.

1. **`Actor::RemoveItem` does not undress a dead actor (READ). PLAN-HOOKS 1.6 and "No seat needed" had this wrong and are corrected.** At 0x19480FC it calls `IsDead(false)`; when true it jumps to 0x194822F, past the unequip call at 0x19481DC. Even for the living, that call is only for weapons (type 0x30). The base `RemoveItem` (id 63579) shows no direct route to the unequip core within four levels of calls; its virtual calls were not followed. So quick loot will probably remove the suit without refreshing the body. Stage 2 needs its own unequip call before the quick-loot removal.
2. **The container menu does call the unequip wrapper** (0x1EB136B), but only if a local value equals 3 (0x1EB132D). What that value means is not pinned.
3. **The mask vtable slot (S5a) is not patched in this build.** Starfield Engine Fixes replaces the same slot and needs the vanilla pointer there. The probe on the mask function itself sees those calls anyway, because the Engine Fixes replacement calls the vanilla function first (READ); such lines have no `from=`, because the caller is then outside the game. Seven callers skip the vtable, and all seven pass the player (READ). The 3D load asks for the loading actor's mask through the vtable, at 0x195C706.
4. **P2, container menu: answered (READ).** Class names in the exe give the events: `ContainerMenu_TakeAll` → id 113681 → 113682 (may ask for confirmation) → 113690. `ContainerMenu_TransferAllResources` → 113691 → 113692. The S6 seat is right.
5. **P2, quick loot:** no take-all found. The HUD has only `HUDRolloverActivationButtonEvent` and `HUDRolloverActivationQCItemPressEvent`. The corpse handler (id 86513) and the container handler (id 86559) each walk the list for one matching item. The "second caller" of 0x14820C0 in an earlier version of the plan, id 86685, is a false match: those bytes are part of a `vmovaps`.
6. **P5:** the owner lookup (id 44764) turns an owner that is an Actor into that actor's NPC_ record before returning it (READ). The hide rule tests for an Actor, so it should almost never apply (INFERRED).
7. **P9:** `Actor::SetLifeState(actor, state)` is id 100787, 0x190BFF0. If bit 18 of `[actor+0x378]` is set (and a global switch is on), a request for 1 or 2 becomes **7** (READ). So 7 is the essential-down state (INFERRED), and `IsDead(true)` does not accept it.

## P8 entry points

- **Equip: `0x19A2780`, id 101951**, a wrapper that takes the inventory write lock itself and calls 0x19A66B0. Arguments read at one call site, 0x1FCB71C in id 116792. That this is what runs behind Papyrus EquipItem is INFERRED: the EquipItem native itself (id 116679) hands over to id 100103, and the link between the two was not traced.
  Shape: `bool (manager, Actor*, {object, instanceData}*, equipSlot or null, bool = 1, bool preventRemoval, bool = 1, bool = 0, void* = null)`.
  `manager` is the pointer at 0x61E2540. Neither it nor 0x19A66B0 tests for a dead actor directly; deeper calls were not checked.
- **Add item: `0x205F5B0`, id 118157**, the worker behind Papyrus AddItem (the native only queues it):
  `void (reference, form to add, u32 count, bool, u32 script stack id, script VM*)`. The last two are used for error messages.
  It accepts levelled lists. For a non-player actor it may then call id 101258, whose purpose is not known; check that it does not re-dress the body.
- Both signatures come from reading call sites. Neither has been called by us.
