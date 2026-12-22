# marth Loot Fix: dev-build self-test plan (tier A)

Plan only, 2026-12-21. No code yet. Game: Starfield.exe 1.16.244.0.
Ids are from `versionlib-1-16-244-0.bin`. Every address is an RVA.
Mod code read at commit 541f012 (fix round 5).
Model: the dev self-test of the owner's follower mod (shape only, no code copied).

Why: engine behaviour is settled by reading the exe and by runtime
observation through logs or a self-test. Never by looking at the screen.
The self-test stages its own situations, drives real engine calls,
reads engine state, and writes one PASS/FAIL table to the log, unattended.

Marks, as in `PLAN-V1.md`:

- **READ**: read in the disassembly of this exe for this plan.
- **DATA**: read from Starfield.esm.
- **OBSERVED**: seen in an earlier game run (probe runs, game run 1).
- **INFERRED**: a conclusion not proven by the above.

---

## 0. Findings made while planning (read these first)

1. **READ** Item 11.18 of PLAN-V1 is settled without a run.
   Actor vtable slot +0x558 is 0xB21650 (id 63114). Its whole body is
   `call [vtable+0x560]` with the same arguments (0xB21656 to 0xB2165C).
   Slot +0x560 is 0xB3C1C0 (id 63279). Both name the same 3D.
2. **READ** NPC looters do remove through the reference's RemoveItem.
   The loot visitor 0xB613D0 (id 63549) is called from 0xB60E50 (id 63548)
   at 0xB60FF7. The same function calls vfunc +0x458 at 0xB612F8.
   Actor vtable +0x458 is 0x19480B0 (seat S9). 0xB60E50 is called six
   times from 0x194C0E0 (id 101169). **INFERRED**: the receiver at
   0xB612F8 is the looted reference (not traced to its register load).
3. **DATA + READ** A suit can be hidden on a living actor anywhere.
   No breathable interior is needed. See 4.4.
4. **READ** The sell-price function 0xD834A0 has **no item argument**.
   The optional sell-price ESM (shelved, not part of v1.0.0) probably cannot tell a suit from a gun.
   See section 8. This needs a planning decision before the ESM ships.
5. **DATA** `QASmoke` (CELL 0x002BE3A9) has the interior flag set
   (DATA flags 0x0001). It is an interior cell.
6. **READ** A save and a load can be driven from inside the DLL
   (console line executor, 3.2). The run stays in one process and one
   phase. No marker file is needed.

---

## 1. Shape

- CMake option `LOOTFIX_DEV_SELFTEST`, OFF by default.
  ON adds `native/selftest/*.cpp` and defines `LOOTFIX_DEV_SELFTEST=1`.
- All self-test code lives in `native/selftest/`, namespace
  `swl::selftest`. One header, `selftest/SelfTest.h`, is the only one
  the plugin sources may include, and only inside `#ifdef`.
- Wiring in the plugin sources, each inside
  `#ifdef LOOTFIX_DEV_SELFTEST` (nothing outside the guards changes):

| Where | Call | Purpose |
|---|---|---|
| `Main.cpp`, `SFSEPlugin_Load`, after `VerifyAll(false)` | `selftest::VerifySeats(library, image)` | checks the table of 3.1 while the address library is still in memory |
| `Main.cpp`, `ReadSettings` | `selftest::ReadIni(folder)`; if a run is asked for, `g_settings.logChecks = true` | trigger (2.1); the run needs the check lines |
| `Main.cpp`, end of `OnDataLoaded` (after READY or after `Loud`) | `selftest::OnDataLoaded(installed)` | resolve addresses; arm the run |
| `Main.cpp`, `FrameSeat` (seat S10), after the mod's own jobs | `selftest::Tick(gate)` | one step per engine frame (`PLAN-THREADING.md` 4.5) |
| `Main.cpp`, `FrameSeat`, around its call of 0x28D7FD0 | `selftest::InSeatOriginal(true/false)` | FACT frameseat `gate.atseat` / `gate.away` |
| `Main.cpp`, dev-only SFSE permanent task | `selftest::OnTaskCall()` | counts only (atomics): no log, no engine call, no step |
| `Log.cpp`, `Line`, after the line is formatted | `selftest::OnLogLine(text)` | the runner sees the mod's own lines without reading the file |
| `Strip.cpp`, after `loot::g_removeItem(...)` | `selftest::NoteStripRemoval(actorId, formId, outHandle)` | the strip's out handle (section 5, "no world reference") |
| `Loot.cpp`, S9 `RemoveItem`, for an ARMO removal from an eligible body, before its unequip | `selftest::NoteRemoveCall(actor, request, _ReturnAddress())` | any thread, atomics and a fixed array of 4096 only: the body, form, count, reason, destination and caller RVA of every removal S9 sees (T09 tells the engine's outfit reset, return 0xB661D0, apart; self-test run 5) |
| `Version.h` | version text gets `-dev-selftest` | the first log line shows the build kind |

- Optional stage ST-D (4.12) adds one pass-through entry probe. It is
  the only patch the self-test ever writes, and it is off by default.
- Files: `SelfTest.h` (entry points, empty inlines when OFF),
  `SelfTest_internal.h`, `Seats.cpp` (table of 3.1), `EngineCalls.cpp`
  (wrappers of section 3), `Fixtures.cpp` (spawn, registry, cleanup),
  `Record.cpp` (rows, facts, summary), `Runner.cpp` (state machine,
  watchdog), `Tests.cpp` (the tests of section 6).
- **Release build is free of it.** Checks, all in `build.sh`:
  1. The release configure never sets the option. The source list of
     the release target is unchanged.
  2. Every plugin source, preprocessed without the define, with line
     markers and blank lines removed, equals the same output from the
     commit before the self-test. This proves the release translation
     units are unchanged token for token.
  3. `strings` of the release DLL holds no `selftest` (any case).
  4. Imports of the release DLL stay KERNEL32, SHELL32, ole32.
- Dev build: `LOOTFIX_DEV_SELFTEST=1 native/build.sh` builds into a
  second folder (`build/msvc-dev`). HostTest always compiles
  `selftest/Seats.cpp` and verifies its table against the exe, so a
  wrong id, RVA or byte fails the build. LoadTest runs on the release
  DLL only. The include guard in `build.sh` learns the new header names.
- A dev DLL with no trigger file behaves exactly like the release DLL
  (plus one log line that names the build).

---

## 2. Trigger and safety

### 2.1 Trigger

- File `Data/SFSE/Plugins/marthLootFix.selftest.ini`, read only by the
  dev build. The shipped INI is not touched and gets no new key.

| Key | Default | Meaning |
|---|---|---|
| `bRun` | 0 | 1: run once per game process |
| `iStartFrames` | 600 | frames the player must be in the world first |
| `sHomeCell` | `QASmoke` | cell the run happens in and returns to |
| `sAwayCell` | `CityNewAtlantisLodgeInt` | cell used for the cell-leave test |
| `sTests` | (all) | comma list of test ids, for a partial run |
| `bProbeProcessFree` | 0 | 1: install the ST-D probe (4.12) |
| `bWatchLoad` | 1 | 0: the dev DLL's frame seat does not watch for save loads (A/B) |
| `iRepeatLoad` | 0 | rounds of T15 then T16 again after the tests (2.3); 0 = off, at most 50 |
| `sSoakCell` | `NewAtlantisSpaceport` | soak after the run (13): cell for `coc`; empty = no soak |
| `sSoakMarker` | `00004D83` | soak: reference the player is then moved to (`player.moveto`); empty = none |
| `iSoakSeconds` | 1500 | soak: seconds in the scene, counted from arrival; 0 = no soak |
| `iSoakTimescaleAt` | 240 | soak: seconds into the soak at which the timescale is changed; 0 = never |
| `iSoakTimescaleFor` | 240 | soak: seconds the changed timescale is kept, counted from its effect |
| `fSoakTimescale` | 40 | soak: the timescale used for that span (the base game's is 20) |

- Start condition, checked each frame in `Tick`: the mod is installed;
  the player has a process and a parent cell (`+0x228`, `+0xB0`, the
  test `SellPerk.cpp` used; that file was removed in v1.0.0) for `iStartFrames` frames in a row.
- **OBSERVED**: the test profile starts a new game with `coc QASmoke`.
  So one launch with the dev DLL and the file is the whole procedure.
- A console command or key as trigger was rejected: input automation
  is unreliable (**OBSERVED**) and the run must be unattended.
- The run does not start again after its own load (state is in memory).

### 2.2 Safety

- The registry: form ids of references the run created. A reference
  enters it only from the engine's "last created" list right after the
  run's own `placeatme` (4.1). Ids must be 0xFF000000 or above.
- Before every command or engine call on an actor, the id is looked up
  again (`LookupFormByID`), must be in the registry, must be form type
  0x4B and must not be the player. Otherwise the step is INVALID.
- No pointer to a game object is kept across frames. Ids only, as the
  mod's own jobs do.
- World-wide effects, all undone by one exit path (`Finish`), which
  also runs on abort and on the watchdog:

| Effect | Why | Undo |
|---|---|---|
| `tgm`, `tcai`, `tdetect` toggled once | spawned pirates are hostile; nobody plays | toggled once more |
| console selection (`prid`) | targets commands | `prid 00000014` |
| player moved (`coc`) | cell-leave test | `coc <sHomeCell>` |
| items taken into the player's inventory | loot route under test | `player.removeitem <form> <n>` per taken item |
| one save named `lootfix_selftest` | save and load test | overwritten by the next run |
| two fields of one condition form (last resort only, 4.4) | hide a suit | the two old values written back |
| spawned actors | fixtures | `prid`, `disable`, `markfordelete` each |
| soak: `tgm`, `tdetect` (13) | the player cannot die, no fight starts | toggled once more at `RUN soak end` |

- **The cleanup runs over frames (after run 2).** `Finish` writes the
  rows and starts it; each frame `Sweep` runs first, every registered
  fixture not yet sent gets `prid`, `disable`, `markfordelete`, and it
  counts as removed when it no longer resolves or shows form flag 0x800.
  `tgm`, `tcai`, `tdetect` are turned back only when no spawn ticket is
  open and every fixture is removed; after 20 s otherwise they **stay
  on** (`RUN end cleanup=left <n> actors (tgm, tcai and tdetect stay
  on)`), so a late pirate cannot kill the player. Run 2: two late
  pirates stayed, the player died to them after the run had turned tgm
  off, and the game exited about 2 minutes later.

- **INFERRED**: the three toggles are session state, not saved, and
  off at a new game. If the game dies mid-run they are gone with it.
- Dev build only. The save it writes is never meant to be kept.

### 2.3 Repeat rounds (`iRepeatLoad`)

For the intermittent hang on T16's second `coc` after T15's console
load. With `iRepeatLoad=N` (N > 0), after the test list and before the
cleanup the run plays T15 then T16 again N times, rounds 1 to N,
whatever `sTests` names. Each round saves `lootfix_selftest` again
(overwriting), spawns, kills and loads with a new marker, then makes
T16's round trip. Same test functions, graded as usual; rows are
`T15#01`, `T16#01`, ... `T16#NN`, all counted in `TOTAL`, between the
lines `REPEAT round <k>/<N> begin wall=HH:MM:SS.mmm` and `... end`.

- Each round starts with a fresh `Ctx`; T15 and T16 reset their own
  state in phase 0. The save-made flag stays set: the save is deleted
  once, at `Finish`.
- The markers are registered fixtures and stay (alive after the load)
  until the normal cleanup removes them all.
- T16 needs a dead body: a partial `sTests` without one of the death
  tests makes its rows INVALID.
- The watchdog is 600 s plus 60 s per round. A run it ends mid-round
  logs no `end` line for that round; the rows left are INVALID.

---

## 3. Engine access added for the self-test

All through addresses verified like the mod's seat table: id, RVA,
first bytes. Nothing here is written to, except the ST-D probe.

### 3.1 Table

| Name | id | RVA | First bytes | Signature |
|---|---|---|---|---|
| ExecuteConsoleLine | 113576 | 0x1EA1E10 | `48 89 54 24 10 4C 89 44` | `void (void* console, const char* format, ...)` |
| LookupRefHandle | 139363 | 0x28CCC40 | `48 89 5C 24 08 48 89 6C` | `void (void* registry, u32 handle, Functor* f)` |
| LootableCount | 96190 | 0x1732350 | `48 89 5C 24 10 55 56 57` | `u32 (const Entry* item, const u32* ownerHandle)` |
| IsItemShownInUI | 96189 | 0x17321A0 | `48 89 5C 24 10 48 89 6C` | `bool (const Entry* item)` |
| IsQuestItem | 48520 | 0x63FAF0 | `48 83 EC 28 8B 41 10 85` | `bool (const Entry* item)` |
| TradePrice | 69504 | 0xD834A0 | `48 89 5C 24 18 55 56 57` | `float (u32 sellerHandle, u32 buyerHandle, i32 value)` |
| ProcessFree (ST-D probe only) | 101038 | 0x1936490 | `48 89 5C 24 20 55 56 57` | `void (Actor*)` |

| Data | id | RVA | Holds |
|---|---|---|---|
| console object pointer | 938528 | 0x61E26B0 | `void*` |
| reference handle registry pointer | 883285 | 0x5E60380 | `void*` |
| last-created list: count | 896581 | 0x5EB0D10 | `u32` |
| last-created list: handles | 896583 | 0x5EB0D18 | `u32*` |
| deferred-command drain lock owner | 923104 | 0x5F43DC8 | `u32` (3.4; was misread as the main thread id) |
| kill defers off the drain | 810305 | 0x58D585E | `u8` (3.4) |
| player handle | 883592 | 0x5E7171C | `u32` |
| console line queue: published | 830413 | 0x591DC20 | `u64`, low 63 bits (3.2) |
| console line queue: run | 830416 | 0x591DC40 | `u64`, low 63 bits (3.2) |
| sell multiplier value | 908999 | 0x5EF7070 | `float` |

Already in the mod's table and reused: the engine main thread id
(883601, 0x5E71700) and the engine frame counter (810311, 0x58D5870),
with their ranges (startup store 0x1898895, frame `inc` 0x1888ACC;
moved there by `PLAN-THREADING.md` 4.1), `Actor::RemoveItem` entry
0x19480B0 (seat S9; called at its entry, so S9 runs), MakeItemHandle,
ReleaseItemHandle, the inventory lock, LookupFormByID, FindPerk,
the player pointer, the keyword slots, the item-handle registry.

Offset added: reference handle `u32` at `+0x24` (**READ** 0x2B7074,
0xC2191A, 0x19364D0). Form flags `u32` at `+0x20`, bit 0x800 disabled
(**READ** the console Disable 0xC28C50 skips a reference with it,
0xC28CB9 to 0xC28CC4; range "Disable skips a reference with form flag
0x800").

Ranges added after self-test run 2 (3.2): "console line executor queues
each statement" (0x1EA1E10 + 0x4C0, 28 bytes), "the pass runs the
console line queue" (0x1885CB0 + 0x667, 21 bytes), and the Disable test
above. Dev table: 14 rows, 15 ranges. ST-B adds the range "GetGlobalValue: a TESGlobal (type 0x0A) holds its
float at +0x48" (id 66066, 0xC32510 + 0x70, 13 bytes; **READ** 0xC32582 `cmp byte [rax+0x2E], 0x0A`, 0xC32588 `mov eax,
[rax+0x48]`), for the soak's timescale probe (13): 14 rows, 16 ranges. TimeScale is GLOB 0x3A (**DATA**, FLTV 20.0).

ST-C (review F7) adds the data row "fCalendarTimeScaleGround value" (id 893878, 0x5EA64E0, `float`; the setting object is
0x5EA64D8, id 893877, registered at 0x8C720 with the name at 0x8C72C) and the range "the calendar writes the ground or
space timescale into TimeScale" (id 97898, 0x17DF210 + 0xAF, 53 bytes at 0x17DF2BF: `mov ecx, 0x3A` / call / `vmovss
xmm0, [0x5EA64E0]` or `[0x5EA6500]` (fCalendarTimeScaleSpace, id 893881) / `vmovss [rax+0x48], xmm0`). HostTest also
checks that the rip targets at 0x17DF2CE and 0x17DF739 and the registration at 0x8C733 (+8) name the table's row, and the
setting's name string. **Dev table: 15 rows, 17 ranges.** **READ** why run 4 read 15, not 20: 0x17DF210 stores
`fCalendarTimeScaleGround` (exe default 30, Starfield.esm GMST 0x495E: 15.0) or `fCalendarTimeScaleSpace` (exe 10, GMST
0x859: 5.0) into GLOB 0x3A; its callers are the coc and cell-change paths (0x17DEC70, from 0xC68FD9, 0xC7BEE1, ...) and
0x1A20380 at 0x1A21D33, which the pass reaches (0x18842A0, 0x1888660). So the global's ESM value 20 is overwritten on
arrival, and **INFERRED** a `set timescale to 40` is overwritten the same way on the next of those calls, which is why
run 4 never read 40. Not settled which call ran. The probe now sends `setgs fCalendarTimeScaleGround <v>` and
`set timescale to <v>` together, and puts both back.

### 3.2 The console line executor (the main driver)

- **READ (corrected after self-test run 2)** 0x1EA1E10 formats its
  arguments into a string, splits it into statements (0x1EA8EF0) and,
  under the lock 0x5F567A8, puts each statement in a slot of the console
  line queue (32 slots of 0x130 bytes per block; reserve 0x591DC18,
  publish 0x591DC20; 0x1EA22D0 to 0x1EA22EC calls 0x1EA1870 on the
  slot). It does **not** run the line. Run 2 read the last-created list
  right after `placeatme` and found it unchanged; T04 later found T01's
  pirate in it.
- **READ** the queue is run by 0x1EA3130 (on `*0x61E26B0`): it takes
  every queued statement in turn, compiles and runs it with the
  selected reference (0x5E88CA4, refreshed from the console object's
  +0x58 at entry), and adds 1 to 0x591DC40 after each (0x1EA347F). Its
  callers: 0x1886327 in 0x1885CB0, and 0x71AE74. 0x1885CB0 is the
  pass's call at 0x1889115, so in one pass of 0x1888410: the frame seat
  S10 (0x1888504) → `inc` of the frame counter (0x1888ACC) → 0x1885CB0:
  the console queue (0x1886327) → the deferred-command drain 0x18BD1D0
  (0x1886508). **So a line issued from S10 in frame N runs later in the
  same pass, and its effect is there at the seat of frame N+1.** A
  `kill` among those lines queues the kill once more (it runs outside
  the deferred-command drain, 3.4) and the kill runs at 0x1886508, still
  in that pass (the drain has a time budget, so possibly a pass later).
- **The run is asynchronous.** Every console step queues its line and
  reads the effect at a later frame, bounded and logged: `placeatme`
  through a spawn ticket (4.1, 300 frames), the kill through the life
  state (120 frames), `unequipall`, `equipitem` through the mask and
  the worn flag (300 frames), the cleanup through the disabled flag and
  an empty queue (20 s). `ConsolePending()` = published minus run
  (0x591DC20 - 0x591DC40, modulo 2^63, the test 0x185F780 makes) says
  when every line issued so far has run.
- **READ** the vanilla Papyrus native `Debug.ExecuteConsole`
  (0x20034E0, id 117306, registered by name in 0x2004940) is nothing
  but a tail jump into it with `rcx = *0x61E26B0`, `rdx = the text`
  (0x20034FE to 0x200350C). So it is callable with no console menu.
- Call it as `(console, "%s", line)`. It is printf-style: a `%` in the
  line itself would be read as a format.
- Every command the run uses is in the game's command tables
  (**READ**, tables built by 0xBFD90 and 0xB2160):

| Command | Handler | **OBSERVED** typed by hand before |
|---|---|---|
| `PlaceAtMe` | 0xC299D0 | yes (`player.placeatme 5432b 1`) |
| `PickRefByID` / `prid` | 0xC673B0 | yes |
| `kill` | 0xC217B0 | yes (`killall`) |
| `resurrect` | 0xC22190 | no |
| `EquipItem`, `UnequipItem` | 0xC3B320, 0xC3C070 | yes |
| `AddItem`, `RemoveItem` | 0xC1DD60, 0xC1E640 | no |
| `SetAV` | 0xC56F00 | no |
| `SetUnconscious` | 0xC3CAC0 | no |
| `ForceBleedout` / `fbo` | 0xC7F770 | no |
| `UnequipAll` | 0xC3BFF0 | yes |
| `CenterOnCell` / `coc` | 0xC68810 | yes |
| `SaveGame` / `save`, `LoadGame` / `load` | 0xC69D40, 0xC6A450 | yes |
| `Disable`, `MarkForDelete` | 0xC28C50, 0xC43900 | no |
| `tgm`, `tcai`, `tdetect` | 0xC6B780, 0xC65C40, 0xC65530 | no |

- Commands on an actor are one line, `<id>.<command>` (review F5; `On()` in Fixtures.cpp). **READ** each command's
  table entry is built in code (long name, short name, opcode, help, then a byte at +0x20 of the long-name slot): that
  byte is 1 for SetAV, RemoveItem, EquipItem, UnequipItem, Disable, MarkForDelete, MoveTo, Kill, Resurrect and 0 for
  AddItem, UnequipAll, SetUnconscious, PlaceAtMe, GetGameSetting; every handler read takes the reference in r8 whether
  the byte is 0 or 1, and no "non-reference function" error string is reachable from the compiler for a prefixed line.
  **OBSERVED** `player.placeatme` (byte 0) works since run 1. **INFERRED** every prefixed command above runs on the
  prefix. `prid` stays only where a selection is the point: the cleanup's `prid 14` at its end.
  **READ**: `prid` stores the selection at once (0x1EA666A).
- **INFERRED**: `save`, `load` and `coc` work from the frame seat as
  they do when typed. The run detects the outcome by state (4.10,
  4.11) and marks the test INVALID on a timeout.

### 3.3 Handle to reference

- **READ** 0x28CCC40: slot = `handle & [registry+0x68]`; entries of 16
  bytes at `[registry+0x50]`; under the registry's lock it calls
  `f->vtable[2](f, object, handle)` when the slot matches (0x28CCCB2).
- The engine's own functor (0x2B7070) accepts the object when
  `[object+0x24] == handle` and its reference count is not zero.
- The self-test passes its own functor (a static three-slot table,
  only slot 2 is called). Inside the callback it makes the same two
  tests and copies the form id (`+0x28`) and form type (`+0x2E`).
  No reference is taken, no pointer leaves the callback.

### 3.4 Thread

Corrected after self-test run 1 (field), and again for the frame seat
S10 (`PLAN-THREADING.md`). T00 compared the frame task's
thread with `*0x5F43DC8` and got `got=1160 want=0`. That global is not
the main thread id.

- **READ** 0x5F43DC8 is the owner-thread word of a write lock (owner
  `u32` at +0, state `u32` at +4 = 0x5F43DCC, lock 0x22C8D10 stores the
  owner at 0x22C8DC7). The lock guards the drain of the deferred-command
  queue `*0x5E71728`: 0x18BD310 (drain all) and 0x18BD1D0 (drain with a
  time budget) take it (0x18BD322, 0x18BD1ED) and clear the owner when
  they let go (0x18BD3B7, 0x18BD2B4); those two clears are its only
  stores. So it is 0 outside a drain and the draining thread's id
  inside one. Its ~300 readers are all `cmp [0x5F43DC8], GetCurrentThreadId()`:
  "am I inside the drain? then act now, else queue".
- **READ** the kill 0x18BEAE0 acts at once (0x18BED27, 0x18BED60) when
  `byte [0x58D585E] == 0` (0x18BEC3F) or when this thread owns that lock
  (0x18BEC4C to 0x18BEC58). Else (0x18BEC5E) it allocates a command in
  the queue it was given (the console kill passes `*0x5E71728`, 4.3):
  vtable 0x4CB5EE8, run by 0x18CD2B0. 0x58D585E is 1 in the file; its
  only store (0x594719) puts back the value 0x5937C1 saved. So the
  console kill made from the frame seat (as from the old frame task) is
  **always queued**; it runs at
  the next drain: on the main loop's pass 0x1888410 → 0x1885CB0 →
  0x18BD1D0 (0x1886508), or 0x18BD310 (0x1897178, 0x189B49A, ...).
- **READ** the engine's main thread id is 0x5E71700 (id 883601): the
  startup code 0x1898870, called once from 0x188155B (the CRT's
  WinMain path 0x18814C0), stores `GetCurrentThreadId()` there
  (0x1898895, its only store). The caller 0x18814C0 calls 0x1898870
  (0x188155B) and then, on the same thread, the main loop 0x189D520
  (0x1881564; it loops back at 0x189DEF0). The engine's
  own getter 0x1877790 returns it once the Main singleton 0x5E71710
  exists, else 0; the engine compares it at 0x186DFFC, 0x1EDCF16,
  0x569A56, 0x5B8DE9.
- **READ** the frame counter 0x58D5870 (id 810311) is incremented once
  per main-loop pass at 0x1888ACC in 0x1888410, whose only caller is the
  main loop (0x189D7F6).
- **READ (sfse_1_16_244.dll, SFSE 0.2.21, binary only; earlier text
  said 0.2.17, a label error: the DLL's version resource says 0.2.21 and
  the logs print `SFSE 00020150`)**
  SFSE detours the entry of 0x28D7FD0, a deferred-command queue's
  execute (write lock on the queue, run its commands 0x28D7BD0, then
  0x28D7F40). Its hook calls the original, then, under its own
  `std::mutex` (`_Mtx_lock`), runs every permanent task and then the
  one-shot tasks. It does not look at the queue or the thread. The
  engine calls 0x28D7FD0 from 16 sites with different queues: from the
  main loop on the main thread (0x1888504 in the pass 0x1888410;
  0x18892DD and 0x18892F0 in 0x18891E0, which the main loop calls at
  0x189D7FF, 0x189DA57 and 0x189DD3D) and from functions reached through job
  dispatch (0x18A2BB0, 0x18A1820 → 0x187F9D0 → 0x1896280 at 0x1896D14,
  ...). So `AddTaskPermanent`'s "every frame on the main thread" is not
  what 0.2.21 does: the task runs several times a frame, on the main
  thread and on other threads, never two at once. Field: probe run 1
  saw the first call on "Main", probe run 2 on 1236 ("Main" was 1000),
  self-test run 1 ran T00 on 1160 (the BSJobs range in both probe runs).
- **Self-test (since the frame seat S10, `PLAN-THREADING.md` 4.5).**
  The mod's jobs and `Tick` run in the frame seat S10 (0x1888504, the
  first call of the pass), behind its gate: `GetCurrentThreadId()`
  equals `*0x5E71700` (non-zero) and `*0x58D5870` differs from the last
  run. `Tick` keeps the same test as a second, fail-closed check. The
  dev DLL alone still registers an SFSE permanent task; it only counts,
  with atomics (`FACT frameseat`, section 9). The old "RUN not started"
  watchdog for an armed run with no main-thread call is gone: nothing
  may log from the task. Self-test frames are engine frames.
  (Before S10, `Tick` ran in the task and counted `FACT frametask
  calls= main.frames= main.repeat= other= other.threads=`; `main.repeat`
  counted main-thread calls that saw the same counter value as the last
  step, not necessarily the same pass.)
- **Preflight.** T00 `main.thread`: `GetCurrentThreadId()` equals
  `*0x5E71700` and it is not 0 (fail closed; the gate makes it hold, the
  check guards the gate). `FACT kill.route queued= defers= drain.owner=
  thread=` records the kill's route.
- **Kill.** Queued, the kill is not done when `Console("kill")`
  returns: the STEP line shows the living state and `queued=1`. Every
  kill test already polls each frame. `SampleDeath` notes the first
  frame with a dead life state; a body still alive 120 frames after the
  kill line settles at once and ends INVALID ("kill did not take (life
  0, queued 1)"). `FACT death` gains `queued=` and `queue.frames=`
  (kill line to death start); `worn.frame` still counts from the kill
  line, `life1.frames` counts engine frames in life state 1.
- **The mod's own frame counts are engine frames** (since S10). The
  clothes job's `dying ... life1=<n> frames` and its waits (600, 15,
  300), the repair job's tries and the sell perk's 600 count runs of the
  frame seat, one per engine frame. `FACT dying` is marked
  `unit=engine.frames`, the unit of `life1.frames`. (Under the SFSE task
  they counted task calls, 3 to 5 a frame.)

---

## 4. Driving each situation

### 4.1 Spawn

1. `player.placeatme <base> 1`, queued (3.2): the test takes a spawn
   ticket and waits for it, at most 300 frames (INVALID after that).
   `Sweep`, every frame of the run, the cleanup and the soak, before any
   step: when the last-created list changed, the oldest open ticket is
   resolved with it and every dynamic actor in it enters the registry;
   when no console line is pending and the list did not change, every
   open ticket resolves as "made nothing". A late actor (a timed-out
   ticket) is still registered and removed by the cleanup. One spawn in
   flight at a time. A list change with no open ticket is not ours and
   is left alone.
2. **READ** the engine keeps the handles of the references the last
   `placeatme` made: 0xC2B3B0 (id 65987) clears the list at entry
   (0xC2B431 to 0xC2B456) and appends each new one (0xC2C833);
   `PickLastRef` (0xC67530) reads the last one
   as `handles[count-1]` (0xC6753F to 0xC67591).
3. Require count == 1. Resolve the handle (3.3). Require an actor with
   an id of 0xFF000000 or above. Enter it in the registry.
4. Anything else: INVALID, and nothing is touched.

Base forms (**DATA**): suited pirate `LvlCrimsonFleet_Officer` 0x5432B
(**OBSERVED** in the earlier runs); civilian `LvlCitizen_UC` 0x1591EA;
guard `LvlCitizen_UC_BECrew_Security` 0xBDA71.
Items: clothes `Clothes_Miner_Jumpsuit` 0x1D1D7; hat
`Clothes_Matteo_Hat` 0x30B4B (carries `ArmorTypeApparelHead`).

A direct call of 0xC2B3B0 was rejected: ten arguments, four of unknown
meaning. The console line is the route already seen working.

### 4.2 Ready (3D and mask)

- Ready = the actor has a process and a cached mask that is not 0,
  for 30 frames in a row. **READ**: a writer stores the mask
  function's result, and that result is 0 without 3D (PLAN-V1 3.3).
- Timeout 600 frames: INVALID.

### 4.3 Kill

- `prid <id>`, `kill`. No killer argument, so no crime (**READ**
  0xC218D8: the killer handle stored at `actor+0x29C` is the null one).
- **READ** the handler ends in 0x18BEAE0 `(*0x5E71728, actor, 0.0, ..)`,
  which from the frame task queues the kill (3.4, corrected after run 1):
  it runs at the next drain of `*0x5E71728`, in the same or the next
  main-loop pass, not inside `Tick`. The death drop and seat S7 run in
  that drain, on the thread that drains. The clothes job sees the death
  on a later call.
- This is the route `kill` and `killall` typed by hand take.
- Not covered: death by weapon damage (ragdoll, longer dying tail).

### 4.4 A suit hidden at death

**DATA** the mask function's five condition forms are default objects.
`ActorShouldShowSpacesuit` (CNDF 0x194ABF) is:

```
race allows suits
AND GetActorValue(ActorShouldForceHideSpacesuit_AV 0xB120E) != 1
AND wears a spacesuit body
AND ( wears no apparel
      OR ActorShouldShowSpacesuitGameplay   (not breathable, zero g, hazard)
      OR ActorShouldShowSpacesuitCosmetic
      OR the location has LocTypeShowSpacesuit )
```

`ActorShouldShowSpacesuitHelmet` (CNDF 0xBEA53) needs
`GetActorValue(ActorShouldForceHideSpacesuitHelmet_AV 0xB120D) == 0`.

So:

- A suited pirate with no clothes always shows the suit ("wears no
  apparel"). That is why R4b asked for a suit over own clothes.
- Route "place": give the living actor clothes (`additem`, then
  `equipitem`). In a breathable place the suit bit clears by itself.
- Route "av": `setav ActorShouldForceHideSpacesuit_AV 1` on that actor.
  Works anywhere, on one actor only.
- `fcff` (`ForceConditionFormFalse`) is **not** a route. **READ**: its
  handler 0x2B75D0 is `mov al, 1; ret`. The command is a stub here.
- Route "force" (last resort): what that command was for. **READ**:
  the mask function reads a forced value from the condition form
  itself: `u32[form+0x58]` = 2 means "use `u8[form+0x5C]`", 1 means
  the same once and then resets to 0 (0x18E6318 to 0x18E633A). The
  self-test would write 2 and 0 into CNDF 0x194ABF, for everyone,
  and write the old values back in `Finish`. It writes engine data;
  the reviewer may strike it. Without it step 3 below is INVALID.

The wording of the conditions above ("wears", "race allows", "the
location has") is **INFERRED** from the forms they name (keywords
`ArmorTypeSpacesuitBody` 0x23C7C0, `InventoryCategoryApparel`
0x1F0A14, `LocTypeShowSpacesuit` 0x1B6A8) and the usual OR grouping
of condition lists. The two actor-value tests are function 14,
`GetActorValue`. T05 measures the result, so a wrong reading shows as
INVALID staging, not as a wrong verdict.

Staging, in this order, each step followed by a poll of the cache:

1. Equip clothes. Poll 120 frames for `cache & 7 == 0`. Yes: route is
   "place" (this also says the home cell hides suits).
2. Else `setav`. Poll 60 frames (does the value alone refresh the
   mask?). Else `unequipitem` and `equipitem` the clothes: the equip
   core is a writer (**READ** 0x19A2386 to 0x19A23DC). Poll 120.
3. Else route "force", with the same nudge. Else INVALID.

The row names the route. **INFERRED**: the strip does not care why the
bits are clear; it reads the mask only. The "place" route is the real
case, the other two reach the same mask through the same function.

Helmet hidden with the suit shown: `setav
ActorShouldForceHideSpacesuitHelmet_AV 1`, same nudge, require
mask 0x15 (suit, pack, head).

### 4.5 Taking, as quick loot does

**READ** quick-loot take, 0x147D346 to 0x147D592:

- count = `LootableCount(item, &ownerHandle)` (0x147D357);
- request (0x40 bytes): stack handle at `+0x18`, count at `+0x1C`,
  reason 0x2A at `+0x20`, destination = the player at `+0x28`, zero
  after that (0x147D388 to 0x147D39B);
- then vfunc +0x458 of the container (0x147D592), with the container's
  write lock held.

The self-test does the same on the main thread:

1. Lock the body's inventory. Find the entry by form and worn flag.
2. `listed = IsItemShownInUI(e) && LootableCount(e, &handle) > 0
   && !IsQuestItem(e)`: the three tests the NPC loot visitor makes
   (**READ** 0xB614A1 to 0xB614CB). Not listed: the take is not made.
3. Make the stack handle (MakeItemHandle, as `Strip.cpp` does).
4. Request: object and instance from the entry (borrowed, add a
   reference around the call), handle, count, reason 0x2A,
   destination. **READ**: the object must not be null (0xB666C1).
5. Call 0x19480B0 at its entry, lock still held. S9 runs first.
6. Release the handle. Unlock.

An NPC taker is the same call with a spawned living actor as the
destination.

Not callable: the quick-loot handler itself (0x147CC10), the container
menu transfer (0x1EB01A0) and its Take All worker. They need the HUD
or menu objects and input.

### 4.6 Resurrect

`prid`, `resurrect`. **READ**: the handler calls Actor vfunc +0x9C8
(0x190AF10) `(actor, true, has3D)` (0xC22266 to 0xC22272).

### 4.7 Unconscious

`prid`, `setunconscious 1`. **OBSERVED** earlier: life state 3.

### 4.8 Bleedout

`prid`, `fbo`. Whether it takes on a non-essential actor is not known.
The test reads the life state for 300 frames and reports what it saw.
No change: INVALID.

### 4.9 Death with no 3D

Kill in the same `Tick` as the spawn, before 4.2 is true (cache 0 or
no process). If the cache is already non-zero: INVALID (not staged).

### 4.10 Save and load

1. `save lootfix_selftest`. Wait 600 frames, then in-world 120 frames.
2. Kill one living fixture (the marker). In the same `Tick`:
   `load lootfix_selftest`. Return from `Tick` at once.
3. Load done = the marker is alive again (life state 0) and the player
   has been in the world for 120 frames in a row.
   Timeout 60 seconds of real time: INVALID.

**OBSERVED** (game run 1): dynamic references keep their form ids
across a load.

### 4.11 Cell leave and return

`coc <sAwayCell>`; in-world 300 frames; `coc <sHomeCell>`; then sample
every frame for 600 frames. In-world is the test of 2.1.
**INFERRED**: the away cell loads cleanly from a console `coc` in a
new game; the key lets the owner name another.

### 4.12 ST-D, optional: who frees a process

- **READ** 0x1936490 takes the actor out of the process lists
  (0x1936519) and deletes its process objects. Twelve direct callers:
  0x60DDF0, 0x6198D0, 0xB4A9C0, 0xB4B340, 0x18D8A60, 0x19198A0,
  0x1935480, 0x1A1EAC0, 0x1A3CB00, 0x1A89EB0, 0x1A8BA60 (twice).
- With `bProbeProcessFree=1` the dev build puts a pass-through entry
  detour on it (same five-byte patch and gateway code as S5 and S9;
  the first instruction `mov [rsp+0x20], rbx` is five bytes and can
  move). It pushes `{actor id, on main thread?}` into a lock-free ring
  and calls the original. Installed after the mod's six seats, on its
  own; a failure leaves the mod as it is and the probe off.
- It needs one more branch-pool slot, asked for at load in dev builds.
- It shows the thread only for callers that fire in the run (cell
  leave, load, delete). Code last; skip if time is short.

---

## 5. Reading state

All on the main thread, each read under the actor's inventory lock
where it walks entries (the lock is recursive, as the mod uses it).

| Fact | How |
|---|---|
| life state | `(u32[actor+0xF8] >> 17) & 0xF` |
| cached mask | `game::MaskCache`, `game::ReadMask` |
| process identity | pointers at `actor+0x228` and `[process+8]`, compared, never followed later |
| worn set | `mask::ReadWorn` (engine `WornCount`) and the entry flags |
| inventory snapshot | per entry: form id, instance pointer, stack total, worn bits |
| listed | the three calls of 4.5 step 2 |
| expected mask | `RuleForTheDead`, `MaskBase` from `MaskRule.h` on the values read |
| eligible | `Eligible(actor)` |
| the mod's lines | `OnLogLine` keeps the last 1024 lines; a test asks "line starting with X naming id Y since frame F" |
| strip made no world reference | `NoteStripRemoval`: out handle is 0. **READ**: 0xB66680 zeroes it at entry (0xB666B9) and `Actor::RemoveItem` copies it out (0x19480E0). **INFERRED**: it is non-zero only when a reference was dropped |
| nothing reached the player | the player's count of that form is unchanged |
| timing | frame counter of `Tick`; real time from `steady_clock` |

Crime: not read. See 7.3.

---

## 6. The tests

One row each. Timeouts are frames at any frame rate; a watchdog ends
the whole run after 10 minutes of real time (rest: INVALID, then
`Finish`). Expected time: 3 to 5 minutes.

Result words: PASS, FAIL, INVALID (the situation could not be staged;
says nothing about the mod), SKIP (input missing, for example no ESM).

| Id | Name | Steps | Checks (all must hold) |
|---|---|---|---|
| T00 | preflight | none | main thread (3.4); mod installed; self-test table verified; player handle global equals `[player+0x24]` |
| T01 | alive | spawn pirate A, ready | mask has bit 1; bit 2 only if a helmet is worn, bit 4 only if a pack is worn; not `Eligible`; worn suit: `LootableCount` = total - 1 |
| T02 | death.suit | kill A; sample every frame until the clothes line or 400 frames | line `clothes A added=` or `kept=` with `equipped=1`; no `strip A item=` line; cache still equals the mask before death; every worn ARMO listed; exactly one body-apparel entry, worn; no worn form's total rose (no 10% copy) |
| T03 | loot.order | on A take suit, helmet, pack, clothes (4.5); after each wait up to 300 frames for the cache | cache 07, 0E, 1C, 18, 18 in turn (or what `RuleForTheDead` gives for the set actually worn); the taken piece is gone from A and +1 on the player; a `S9 unequip A ... by=player` line per worn piece; worn flags of the rest unchanged |
| T04 | corpse.console | spawn B, kill, settle; `unequipall`; then `equipitem` its clothes form | cache becomes 18 after the first; clothes entry worn and cache still 18 after the second; `mask B 07->18 by=engine` line when B is past dying at that check; while B is still dying (life 1; run 3: both console kills stayed at 1 for the whole test, `tcai` on) the repair job holds S5's request and writes nothing, so then no `mask B` or `repair B` line (the 18 is the engine's own store of S5's value) |
| T05 | hidden.suit | spawn C; stage 4.4 with clothes; snapshot; kill; settle; then take the clothes | mask before death has bits 1, 2, 4 clear; one `strip C item=` line per worn suit, helmet, pack, none with FAILED; each such form's total fell by exactly 1; none worn; out handle 0 for each; player counts unchanged; no `clothes C added`; cache unchanged by the death; clothes listed; after the take: cache 18, nothing worn |
| T06 | hidden.noclothes | spawn C2; hide by "av" without clothes (nudge: `unequipitem` and `equipitem` its pack); kill | as T05 for the strip; line `clothes C2 none: no suit worn`; cache 18 |
| T07 | hidden.spare (**as built after run 4**: body "stack.": spawn, `additem` one more of the worn suit's form (run 4: it merges into the worn entry, entries=1, total 2), stage, kill; expect the strip to delete exactly one copy (owner ruling, PLAN-V1 3.5 "Stacked": total fell by exactly 1, the rest unequipped and still carried, the line `one of 2 copies deleted, the spare unequipped`; fix round "stacked spare unequipped": was "the rest still worn", `(stacked spare kept)`; the layout STEP names the worn entry's stack count, `worn.stacks=<n>`). Body "restack.": the same, then `unequipitem`/`equipitem` of the suit, graded on the layout it gets (Stacked, or EarlierCopy refusal). A separate-entry spare cannot be staged from the console: the engine's entry equality merges a copy of the same form and instance into the worn entry; Found and EarlierCopy with separate entries are covered by HostTest only) | planned: two bodies in turn, each staged by "av" (no clothes) and killed. "found": spawn D, `additem` one more of its worn suit's form (appended after the worn entry). "earlier": spawn D2, `additem`, then `unequipitem` and `equipitem` the suit, to put the worn entry behind the spare. Before each kill the layout of the suit's entries is read from the snapshot (strip by the worn entry, PLAN-V1 3.5): worn entry of 1 with nothing of the object before it = found; an entry of the object before it = earlier copy; worn entry of more than 1 = worn stack | per body, the expectation its layout gives. Found: one strip line for the suit without FAILED, the suit form's total fell by exactly 1, what is left of it is 1 entry, unworn, with the spare's instance; out handle 0. Earlier copy / worn stack: the matching `FAILED` line; the same total and every entry of the object still there (instances compared), still worn, no removal call (tap). Both: helmet and pack as in T05; nothing reached the player. Row: FAIL on any BAD check; else INVALID when a body's layout is not the one asked for (found for D, earlier copy for D2) or its staging failed; else PASS |
| T08 | hidden.helmet | spawn E; stage "helmet hidden" (mask 15); kill | exactly one strip line, for the helmet; suit and pack still worn and listed; clothes added and worn; cache 15 |
| T09 | death.no3d | 4.9 with pirate F: kill in the Tick the spawn resolves (one frame after `placeatme` ran); settle up to 900 frames (with no mask known the clothes job waits up to 600 frames while dying, and under `tcai` the body stays dying) | either `strip F none: ...` (no mask at death, or still dying after 600 frames), then nothing removed (except a piece the engine's outfit reset took: removals noted by the dev S9 tap with return address 0xB661D0, reason 0, no destination, covering the loss, with a form of the same worn-visibility kind not carried at the kill now worn: self-test run 5), every worn piece listed, the clothes the job gave worn after the outfit reset (`clothes.worn.after.reset`; the job's watch line `clothes F after 3D: worn ...` is waited for up to 900 frames and must say worn when it comes), and, once past dying, cache = rule from 7 on the worn set; or strip lines, each removed piece gone and not worn with out handle 0, nothing else removed; never both |
| T10 | resurrect | spawn G, kill, settle, snapshot; `resurrect`; wait alive; snapshot; kill; settle | second death: `kept=` line, or `added=` only if no body-apparel entry was carried at that death; never two sets added for one death |
| T11 | unconscious | spawn H; 4.7 | life state as reported; not `Eligible`; `LootableCount` of the worn suit = total - 1; mask unchanged |
| T12 | bleedout | spawn I; 4.8 | same as T11 for the state reported |
| T13 | npc.take | spawn J (kill, settle) and K (alive); take J's suit with K as destination | `S9 unequip J ... by=npc`; cache 07 to 0E; K holds the suit |
| T14 | civilians | spawn L (citizen) and M (guard); give L the hat if it wears none; kill both; take clothes and hat | clothes and hat listed; `clothes L none: no suit worn` (when no suit); after the takes cache 18 and nothing worn |
| T15 | save.load | snapshot all bodies; spawn N, ready; 4.10 with N as marker; then watch 600 frames | load seen; N alive with the inventory it had at the save; no `strip N` and no `clothes N added` line after the load; every body: cache, worn flags and totals equal to the snapshot; no `repair <body>` line; every body the clothes job gave or kept clothes for (its last `clothes <id> added=|kept=|after 3D: .. form=` line) wears them unless they are no longer carried (`clothes.worn`) |
| T16 | cell.return | snapshot; 4.11 | at the end every body: cache equals the snapshot, worn flags and listing unchanged, given clothes worn unless taken (as T15). Reported: process rebuilt or not, first non-zero cache frame, `repair` lines |
| T17 | price | section 8 | section 8 (**not built**: the sell price was dropped from v1) |
| T18 | processfree | only with ST-D; counts calls during T15 and T16 | reported, no verdict (**not built**) |

**ST-C as built** (T11 to T16, Tests.cpp):

- **T11 unconscious / T12 bleedout**: spawn, ready, `<id>.setunconscious 1` / `<id>.forcebleedout`; wait up to 300 frames
  for the life state to change (else INVALID), then 300 frames more. Checks `life.held` (the state is still that one),
  `not.eligible`, `suit.lootable` (= total - 1), `mask.unchanged`, `no.mod.lines` (no strip or clothes line for the id).
  The row reason names the life state (and "a dead state" if the mod's dead test would take it).
- **T13 npc.take**: spawn J, ready, kill, settle; spawn K (alive, the taker); take J's worn suit with K as the destination.
  Checks `s9.line` (`S9 unequip J ... by=npc`), `cache` (rule on what is left; `cache.0E` when the set was 07),
  `gone.from.body`, `taker.holds`, `player.unchanged`. NoHandle and an untaken suit are INVALID / BAD as in T03.
- **T14 civilians**: spawn L (`LvlCitizen_UC` 0x1591EA) and M (`LvlCitizen_UC_BECrew_Security` 0xBDA71); give L the hat
  `Clothes_Matteo_Hat` 0x30B4B (`additem`, `equipitem`) if it wears no head piece; kill both, settle. Per body:
  `worn.listed`, `clothes.listed`, `hat.listed` (L), `clothes.none` when no suit is worn; then every worn ARMO is taken to
  the player in turn (`cache`, `player.got`, `s9.line` per take); at the end `nothing.worn`, `cache.18`.
- **T15 save.load**: snapshot every dead fixture body still in the cell; spawn N (alive, the marker), ready; `save
  lootfix_selftest`; wait for PostSaveGame (60 s); `load lootfix_selftest`; the load is seen by the PostLoadGame message,
  a Tick gap of 1 s or more, or the marker alive again after the kill sent in the same Tick as the `load` line (plan 4.10) (run 6: SFSE 0.2.21 sends neither PostSaveGame nor PostLoadGame, READ, so the gap and the revive are what see it; since fix round "run 6: load detection" T15 also checks `load.cleared`: a `load: cleared` line after the load command; the save's files are deleted (at Finish) in the folder the game saves to, My Games + sLocalSavePath, which MO2 makes `__MO_Saves\`, and in Documents\My Games\Starfield\Saves, with a WARN for the rig when none is found) (**INFERRED**, the run's toggles and
  state survive the load: the DLL is not reloaded, plan 2.2); then 120 frames in the world and 600 frames of watching.
  Checks `marker.alive`, `marker.inventory`, `marker.no.strip`, `marker.no.clothes.added`, and per body `resolves`,
  `inventory`, `cache`, `no.repair`. Fixtures are re-found by id after the load. The save (`.sfs`, `.sfs.bak`, `.sfse`) is
  deleted at the run's end only (Finish), not after the load: run 7 deleted it right after the load and T16's second
  coc never left its loading screen (fix round "run 7: hang after coc"; cause not READ).
- **T16 cell.return**: snapshot the dead bodies; `coc <sAwayCell>` (default `CityNewAtlantisLodgeInt`), 300 frames in
  the world; `coc <sHomeCell>` (default `QASmoke`), 300 frames, then 600 frames of watching. Per body: `resolves`,
  `inventory` (forms, totals and worn flags), `cache` when the body has a process. Reported, not graded: `repair` lines,
  process present or not, the first non-zero cache frame.

Each test waits for its bodies to settle: the clothes job's line for
that id, or 400 frames.

Facts the runner collects while the tests run (section 9, `FACT`):

- per death: frames at life state 1, and the frame and life state at
  which the clothes were first worn (equip at life 1 or later);
- the `dying <id> life1=` numbers, minimum and maximum;
- the life state of unconscious and of bleedout;
- suits carried before and after `resurrect`;
- in T15: frames the player had no parent cell during the load;
- in T16: per body, frames with a process present and the cache at 0.

---

## 7. What this settles, and what it cannot

### 7.1 Steps of PLAN-V1 section 10

| Step | Test | Settled? |
|---|---|---|
| R1 | T04, T03 | the mask follows on a corpse: yes. "Is drawn": by **READ** only (7.3 item 1) |
| R2 | T01, T02 | yes: human test, death job, equip on a corpse |
| R3 | T03 | yes for S9, handles, masks. Drawing: 7.3 item 1 |
| R4 | none | **no**: container menu and Take All (7.3 item 2) |
| R4b | T05, T06 | yes, except crime (7.3 item 3) |
| R4c | T07 | yes |
| R4d | T09 | yes if the same-frame kill stages it; else INVALID |
| R5 | T15 | yes |
| R6 | T16 | state after return: yes. What is drawn before the first store: no |
| R7 | T10 | yes |
| R8 | T14 | listing and masks: yes. Theft of owned gear: no |
| R9 | T12 | yes if `fbo` takes; else INVALID |
| R10 | T11 | yes |
| R11 | T13 | S9 and the body for an actor taker: yes. A real AI looter: not staged; its route is **READ** (finding 2) |
| R12 | T15 | yes (kill and load in the same frame) |

### 7.2 Unknowns of PLAN-V1 section 11 and of the handoffs

| Item | Settled by |
|---|---|
| 1 corpse draws skin and clothes | mask: T04. Drawing: 7.3 item 1 |
| 2 cell return | T16, partly |
| 3 actor keyword test sees the race | T02 (S7 queued the body; worn suit listed) |
| 4 toggle-wrapper hand-over | **not** (container menu) |
| 5 resurrect hands out the outfit | T10, fact "suits before and after" |
| 6 bleedout life state | T12 |
| 7 NPC looters use RemoveItem | **READ** now (finding 2); T13 for the body |
| 8 vanilla quick loot has no Take All | not a runtime question |
| 9 worn flags are in the loaded inventory | T15 |
| 10 helmet shown without the suit bit | T03 (mask 0E with the helmet worn); drawing by **READ** |
| 11 helmet or pack bit only when worn | T01 on every spawned pirate |
| 12, 13 | not runtime questions |
| 14 equip at life state 1 or later | T02 and every death: fact per death |
| 15 strip deletes, no drop, no crime | T05: deletes yes, no drop yes, crime 7.3 item 3 |
| 16 player has no parent cell during a load | T15 fact |
| 17 handle removal takes the piece itself | T05, T07 |
| 18 vfunc +0x560 and +0x558 | **READ** now (finding 1) |
| 19 raw note across a load | T15 |
| 20 thread that frees a process | T18 with ST-D, for the callers that fire |
| life-1 duration (fix round 4) | fact from every death; console kills only |
| two copies of the worn piece (fix rounds 4, 5) | T07 |

### 7.3 Cannot be settled by this run, and why

1. **What is actually drawn.** The state behind it is a per-part
   flag: 0x18E6A80 sets bit 0x10 of the part's byte `+0x93` when no
   keyword bit matches the cache, and syncs the node's cull bit
   (**READ** 0x18E6BAB to 0x18E6BF4). Reading it needs the walk
   `ApplyWornVisibility` makes over the parts (0x18E68C1 to
   0x18E6A42), which was not read for this plan. Follow-up ST-E: one
   more read, then "part hidden" becomes a check in T03 to T06 and
   T16. Until then: the cache is right, the writer ran, and the code
   that turns the cache into part flags is **READ**.
2. **Container menu transfer, Take All, seat S6, seat S1b, the toggle
   wrapper.** They hang off the menu object and a button press.
   Driving a menu from the DLL is a separate, larger read.
3. **Crime.** The test bodies are hostile and unowned, so no route
   could raise one; a check would pass without saying anything. What
   is checked instead: no destination, no world reference, nothing in
   the player's inventory. Owned gear on a corpse does not exist in
   the base data (**DATA**, PLAN-V1 2.1).
4. **The real quick-loot handler and StarUI's Take All.** The run
   sends the request that handler builds, not the handler.
5. **A looting AI.** Not staged. Read instead (finding 2).
6. **Deaths by damage.** Only the console kill is used.
7. **Sell price per item.** Section 8.
8. **Engine Fixes.** The run says nothing unless it is in the profile.

---

## 8. Sell price

Shelved: the sell-price change and its ESM are not part of v1.0.0, and `SellPerk.cpp` was removed. See `PLAN-SELL-PRICE.md`. The text below is kept for later work.

**READ** 0xD834A0 (id 69504), all of it:

- arguments: seller handle, buyer handle, an integer value. No item.
- it resolves both handles (0xD834FD, 0xD8353D);
- runs perk entry point 0x3C on the seller, with the buyer and one
  piece of the buyer's own extra data as arguments (0xD835D7 to
  0xD835E7; extra type 0xB6 from the buyer, 0x533EC0);
- runs entry point 0x08 on the buyer the same way (0xD8365B);
- multiplies by the float at 0x5EF7070 when the seller handle equals
  the global at 0x5E7171C (0xD836CA to 0xD836DF);
- returns at least 1 for a positive price.
- All 15 callers pass `(handle, handle, value)`; the barter callers do
  so once per item (0x15D816E, 0x4943E0).

**INFERRED, important**: the perk in `marthLootFix-SellPrice.esm`
tests "is in the gear list" on the entry point's second condition tab.
That tab's subject is the buyer, not the item sold. Then the test is
never true and the perk does nothing. The template it copies,
`VendorModsNeon`, tests lists of resource items the same way
(**DATA**), which fits a vanilla feature that never worked.
A direct call cannot prove the item case either way, because the
function has no item to give.

T17, when the ESM is loaded and the player has the perk (else SKIP):

- `p = TradePrice(playerHandle, handleOfALivingFixture, 1000)`;
- `base = 1000 * [0x5EF7070]` (125 with the base game's 0.125);
- report `p`, `base`, `p / base`.

| Outcome | Meaning | Row |
|---|---|---|
| ratio 1.0 | the perk does not act in the price function | FAIL (design) |
| ratio 0.25 | the perk acts on every sale, guns too | FAIL (design) |
| other | another perk is in play; reported | INVALID |

Under this reading no outcome is a PASS: "suit at value x 0.125 x 0.25
and gun at value x 0.125" cannot come out of a function without an
item. The row exists to put a number on it. The fix is a planning
question (where the game knows the item when it prices it), not part
of this plan.

Commerce: a new game has no Commerce rank; the ratio would show it.

---

## 9. Output

Everything goes to the mod's log with the prefix `[selftest]`.
The coordinator reads `grep '\[selftest\]'` and, for detail, the mod's
own check lines between a test's `BEGIN` and `ROW`.

```
[selftest] RUN start build=<version>-dev-selftest tests=<n> home=<cell> away=<cell> esm=<0|1> probe=<0|1> (DEV BUILD — never ship)
[selftest] BEGIN T05 hidden.suit frame=<n>
[selftest] STEP T05 spawn id=FF00xxxx base=0005432B
[selftest] STEP T05 staged route=<place|av|force> mask=18 frames=<n>
[selftest] STEP T05 kill frame=<n> queued=<0|1> life=<n>
[selftest] CHECK T05 <name> ok|BAD got=<value> want=<value>
[selftest] ROW T05 hidden.suit PASS|FAIL|INVALID|SKIP reason="<short text>"
[selftest] FACT <key> <name>=<value> ...
[selftest] ==== SUMMARY ====
[selftest] | id  | name            | result  | reason                 |
[selftest] | T00 | preflight       | PASS    |                        |
...
[selftest] TOTAL pass=<n> fail=<n> invalid=<n> skip=<n> frames=<n> seconds=<n>
[selftest] RUN end cleanup=<ok|left <n> actors (tgm, tcai and tdetect stay on)>
[selftest] RUN soak start cell=<cell> marker=<id|none> seconds=<n> from.cell=<id> wall=<yyyy-mm-dd hh:mm:ss> (...)
[selftest] SOAK begin seconds=<n> cell=<id> wall=<...>
[selftest] SOAK minute=<n> seconds=<n> frames=<n> fps=<f> total.frames=<n> cell=<id> in.world=<0|1>
[selftest] SOAK timescale <old>-><new> wall=<hh:mm:ss.mmm>
[selftest] RUN soak end reason=<done|travel.timeout> seconds=<n> frames=<n> fps=<f> cell=<id> wall=<...>
```

`frames` and `seconds` of TOTAL are the run's own (RUN start to the
last row; before run 3 `frames` counted from the arming). `FACT run
wall.ms= frames= fps=` gives the same span in milliseconds.

`FACT` keys, one line each:

```
FACT death id=<id> queued=<0|1> queue.frames=<n|none> life1.frames=<n> worn.before=<0|1> worn.frame=<n|none> worn.life=<1|2|none>
FACT kill.route queued=<0|1> defers=<0|1> drain.owner=<thread id> thread=<thread id>
FACT frameseat calls=<n> frames=<n> same=<n> notmain=<n> task.calls=<n> task.main=<n> task.other=<n> task.threads=<ids|none> gate.atseat=<n> gate.away=<n> main.thread=<id>
FACT loot.order cache=<hex> ... literal=07 0E 1C 18 18 held=<0|1>
FACT dying n=<count> min=<n> max=<n> open=<n> unit=engine.frames
FACT run wall.ms=<n> frames=<n> fps=<f>
FACT unconscious life=<n>
FACT bleedout life=<n>
FACT resurrect suits.before=<n> suits.after=<n> clothes.before=<n> clothes.after=<n>
FACT hide route=<place|av|none> av.alone=<0|1> id=<id> mask=<hex>
FACT load nocell.frames=<n> seconds=<n>
FACT cellreturn id=<id> process.rebuilt=<0|1> cache0.frames=<n> first.mask=<hex> repair.lines=<n>
FACT price value=1000 base=<f> got=<f> ratio=<f>
FACT processfree calls=<n> main=<n> other=<n>
```

A `CHECK ... BAD` line is the first thing to read on a FAIL: it names
the one comparison that failed, with both values. Masks are two hex
digits, as in the mod's own lines.

---

## 10. Traps

- **Main thread only.** Every self-test call runs in `Tick`, which the
  frame seat S10 calls after the mod's jobs, on the engine's main thread
  once per engine frame (3.4). The log tap and the strip tap run there
  too. Outside the seat: the dev-only SFSE task (`OnTaskCall`, any
  thread, atomics only) and the ST-D probe (ring push only). Neither
  logs or allocates.
- **Do not disturb the mod's jobs.** `Tick` runs after them. It never
  calls `StripHidden`, the clothes job or the repair job. It never
  writes a mask cache. It reads with the same helpers the mod uses.
- **Never keep a pointer across frames**, and touch nothing after a
  `load`, `coc` or `save` line in the same `Tick`.
- **Engine work takes frames.** 3D, equip on the living (it may go
  through the AI process), mask stores after an unequip, and the
  clothes job's own retry (up to 300 frames). Every step polls with a
  timeout; a timeout during staging is INVALID, after staging FAIL.
- **The kill is queued** (3.4): S7 and S5 run in the queue's drain,
  not inside `Tick`. Both only push to rings. Never assume the body is
  dead when `Console("kill")` returns.
- **Printf.** Pass the console line as an argument of `"%s"`.
- **Hostile fixtures.** Combat and detection are off for the run; god
  mode on. Without that the player dies unattended.
- **The take holds the inventory lock around RemoveItem**, like quick
  loot. S9 releases only its own lock level before its unequip; this
  is the real condition and must be the tested one.
- **Borrowed references** in the removal request: add one to the
  instance before the call and release it after, as `Strip.cpp` does.
  Always release the stack handle.
- **Listing calls take the registry lock inside** (`LootableCount`
  resolves the owner handle). Do not call them from the handle
  callback of 3.3.
- **Save safety.** Dev build only. The run saves once, under its own
  name, and loads only that save. It never writes the mod's state.
  Do not ship or keep the save.
- **A run in a played save** would spawn and kill next to the player.
  The trigger file belongs in the test profile only; the log line at
  start says so.
- **Engine Fixes.** Nothing here touches the Actor mask vtable slot,
  and the self-test sources must not name it. The probe seat is an
  entry detour on another function.
- **Seat table.** The self-test's table is verified at load, before
  the address library is freed. A failure turns the self-test off and
  leaves the mod alone.
- **`sTests` and order.** T15 must come before T16 (bodies restored
  by the load are what the cell test looks at); T03 uses T02's body.
  The runner refuses a partial list that breaks a dependency.
- **Cleanup is by registry**, also after the load: ids are stable
  (**OBSERVED**). An id that no longer resolves is counted, not
  chased.
- **Public repository.** No personal path or name in the sources, the
  log lines or this file.

---

## 11. Acceptance checks for the coder and the reviewer

1. Release DLL: the four checks of section 1.
2. HostTest verifies every row of 3.1 against the exe, and these
   extra bytes: the tail jump of `Debug.ExecuteConsole` into
   0x1EA1E10 (0x2003505 to 0x200350C); the last-created read in
   `PickLastRef` (0xC6753F, 0xC67550); the reason byte 0x2A in quick
   loot (0x147D38C); `call [rax+0x560]` in 0xB21650; the vfunc +0x458
   call at 0xB612F8.
3. Dev DLL with no trigger file: LoadTest passes unchanged.
4. Dev DLL with the file: the log has `RUN start`, one `ROW` per test,
   `SUMMARY`, `TOTAL`, `RUN end`, also when the watchdog fires.
5. Review reads every call of section 3 against the signature column
   and its evidence, the lock order in 4.5, and the `Finish` path.
6. No self-test symbol is referenced outside `#ifdef`.

---

## 12. Build order and size

| Stage | Content | Lines (estimate) |
|---|---|---|
| ST-A | option, wiring, table, wrappers, registry, `Finish`, rows, T00 to T04 | 900 |
| ST-B | hide staging, T05 to T10 | 450 |
| ST-C | T11 to T17, save and load, cell leave | 450 |
| ST-D | optional probe and T18 | 150 |
| build | CMake, `build.sh`, HostTest additions | 150 |

About 2,000 lines, of which about 70 are `#ifdef` lines in the plugin
sources. ST-A alone already answers R1, R2, R3 and the equip timing.
ST-E (part flags, 7.3 item 1) is a later plan of its own.

---

## 13. How to run (stages ST-A, ST-B and ST-C are built: T00 to T16; T17, T18 not built)

1. **Build.** `native/build.sh` (the usual `MSVC_BIN`, `SF_EXE`, `SF_LIB`) builds the release DLL in
   `native/build/msvc/` and the dev DLL in `native/build/msvc-dev/` (`LOOTFIX_DEV_SELFTEST=0` skips the dev one).
   Add `LOOTFIX_RELEASE_BASE=<commit>` to also prove the release translation units token-identical to that commit.
   **Never ship the dev DLL.** Its first log line says `1.0.0-dev-selftest`.
2. **Install in the test profile only.** Put the dev `marthLootFix.dll` in `Data/SFSE/Plugins/` in place of the
   release one, and next to it the trigger file `marthLootFix.selftest.ini`:

   ```ini
   bRun=1
   ; frames the player must be in the world before the run starts (default 600)
   iStartFrames=600
   ; empty = all built tests; a partial list must keep T01 before T02 before T03 (T00 always runs); T04 to T16 stand alone
   sTests=
   ; T16: the cell the run starts in, and the one it visits (coc by editor id)
   sHomeCell=QASmoke
   sAwayCell=CityNewAtlantisLodgeInt
   ; soak scenes for performance runs, after the tests and the cleanup: name|cell editor id|marker form id or empty|seconds[|fight];...
   ; set (this is the default), it replaces the three keys below; set it empty to use them (empty cell or 0 seconds: no soak)
   sSoakScenes=spaceport|NewAtlantisSpaceport|00004D83|240;shop|CityNewAtlantisStoreOutland||240;surface|LC017NASAExt01||240;fight|LC017NASAExt01||240|fight
   sSoakCell=NewAtlantisSpaceport
   sSoakMarker=00004D83
   iSoakSeconds=1500
   ; soak timescale probe: change it at this many seconds into the soak (0 = never, the default), for this long, to this value
   iSoakTimescaleAt=0
   iSoakTimescaleFor=240
   fSoakTimescale=40
   ; T15 then T16 again this many times after the tests (0 = off, at most 50; 2.3)
   iRepeatLoad=0
   ```

   `bProbeProcessFree` is read and logged but not used (ST-D, not built).
   The shipped `marthLootFix.ini` is not touched; a run forces `bLogChecks` on for that session.
3. **Start.** New game, `coc QASmoke`, then leave the game alone (no menus). The run starts by itself once the player
   has been in the world for `iStartFrames` frames, spawns and kills its own pirates next to the player, and cleans
   up. T00 to T10 take two to four minutes; the watchdog ends the tests after 10 minutes, plus one per `iRepeatLoad` round (the soak, 5, comes on top).
4. **Read the result** in `Documents/My Games/Starfield/SFSE/Logs/marthLootFix.log`:
   `grep '\[selftest\]' marthLootFix.log`. The PASS/FAIL table follows `[selftest] ==== SUMMARY ====`, then
   `TOTAL pass=.. fail=.. invalid=.. skip=..` and `RUN end cleanup=ok`. On a FAIL read that test's
   `CHECK ... BAD got=.. want=..` lines first (between its `BEGIN` and `ROW`); the mod's own check lines in the same
   stretch show what the mod did. A dev DLL with no trigger file logs `ini: ... not found: no run` and does nothing else.
   **ST-B (T05 to T10).** Each test spawns its own pirates (T07 two, one after the other), stages them on the living
   (plan 4.4: `additem`/`equipitem` of `Clothes_Miner_Jumpsuit` 0x1D1D7 for T05, `setav ActorShouldForceHideSpacesuit_AV 1`
   and `setav ActorShouldForceHideSpacesuitHelmet_AV 1`, then the nudge `unequipitem`/`equipitem` of the clothes, else the
   pack, else the helmet), checks the mask, and only then kills. The route that took is in `STEP .. staged route=` and
   `FACT hide route= av.alone= id= mask=`; staging that does not reach the mask is INVALID (`staging did not hide: mask ..`),
   never FAIL. Route "force" (writing a condition form) is not built. What to read on a FAIL: the test's `CHECK .. BAD`
   lines; the strip's verdict per piece is `<piece>.line`, `.removed.one`, `.not.worn`, `.no.world.ref` (the out handle of
   the strip's own removal call, from the strip tap), `.player.unchanged`, or for a refusal `.refused.line`,
   `.nothing.deleted`, `.still.worn`, `.no.removal.call`; `strip.lines` counts them. T07's checks are prefixed `found.` and
   `earlier.`, and its row reason names the layout each body got (`STEP T07 spare layout ..`). T09 waits up to 900
   frames (about 4 s in QASmoke) for the clothes job, which waits 600 frames while a body with no known mask is dying.
   T10's `FACT resurrect` counts suits and clothes carried after the first death and after `resurrect`.
   **ST-B after run 4 (review F1 to F9).** T05, T06 and T08 are INVALID unless a hidden piece (T05/T06 a suit, T08 the
   helmet) is still worn at the kill, and T06 unless the mask is exactly 18 (`staging did not hide: ..`). Each hidden
   piece's layout is computed from the snapshot at the kill (`STEP .. layout <piece> ..`), and a piece checks
   `.nothing.else.removed` (every other form's total did not fall). T07 now expects the stacked strip (one copy deleted,
   the spare kept: `stack.<piece>.removed.one`, `.rest.unworn` since the fix round "stacked spare unequipped", was
   `.rest.still.worn`); see its row in 6. T09 is INVALID unless
   a `clothes <id> ` or `strip <id> none:` line appeared. A strip-tap list that overflows (4096) counts as lost lines,
   which makes the test INVALID. Commands on an actor are `<id>.<command>` lines (3.2).
   **ST-C (T11 to T16)**, as described under the table in 6. T15 writes the save `lootfix_selftest` into
   `Documents/My Games/Starfield/Saves/`, loads it and deletes it (`selftest: deleted ..` lines); if the game is stopped
   between, delete `lootfix_selftest.sfs` and `.sfse` by hand. T15 and T16 each take one loading screen (two for T16);
   the run then takes four to seven minutes. T16 needs `sHomeCell` to be the cell the run started in (QASmoke).
5. **Soak (optional, on by default): a list of scenes.** After `RUN end cleanup=ok` the run turns on `tgm` (the player
   cannot die) and `tdetect` (nobody detects anyone, so no fight starts; AI stays on, so the crowd keeps its load), then
   plays the scenes of `sSoakScenes` in turn (empty: one scene `soak` from `sSoakCell`, `sSoakMarker`, `iSoakSeconds`).
   Per scene: `SCENE travel <name> ..`; `coc <cell>` until the player is in the world in another cell for 300 frames and
   5 s, then `player.moveto <marker>` if one is given, waited for the same way (a scene in the same cell as the one
   before, with no marker, needs no travel); a travel that does not arrive in 180 s skips the scene (`SCENE skip <name>
   reason=travel.timeout`) and the next one starts. Then 5 s of settling, then `SCENE begin <name> cell=.. wall=HH:MM:SS.mmm`,
   the scene's seconds, and `SCENE end <name> seconds=.. frames=.. fps=.. wall=HH:MM:SS.mmm`. `SOAK begin` comes at the
   first scene's begin; `SOAK minute=` lines (frames and fps of that minute, `scene=<name>`, marked `(between scenes)`
   during a travel or settle) run across the whole soak; `RUN soak end reason=done scenes=<done>/<asked>` closes it and
   turns `tgm` and `tdetect` back. It sends no other line, no input, no camera turn and opens no menu: do not touch the
   game during it. At each scene's begin a timescale that is not 20 logs `SOAK warning: the timescale at <name>'s start
   is not the Starfield.esm default 20 ..` with `global=.. ground=..` (expected on the ground: 15, see 3.1). No soak when
   the cleanup left actors or the run's toggles are on.
   - **A fight scene** (`|fight` as fifth field): after settling it spawns 3 `LvlCrimsonFleet_Officer` (0x5432B, as T01)
     with `player.placeatme 5432B 1 1000 0` (PlaceAtMe's distance argument; **INFERRED** about 14 m in front of the
     player), one spawn in flight at a time, each registered as a fixture (`SCENE <name>: pirate <n> spawned <id>`); then
     `tdetect` is toggled back so they detect the player (AI on, the player in `tgm` and standing still, so they attack and
     the player does not answer); at `SCENE end` `tdetect` goes off again and the pirates are removed like the run's
     fixtures (`disable`, `markfordelete`, 20 s; `SCENE <name> cleanup=ok`). If any is left the soak ends there
     (`reason=fight.cleanup.left`) and `tgm` and `tdetect` stay on.
   - **Default scenes, DATA (Starfield.esm)**, 240 s each:
     1. `spaceport`: `NewAtlantisSpaceport`, exterior CELL 0x125B6 of WRLD `NewAtlantis` 0x1251B; marker `00004D83`
        `NA_NAT_SpaceportMarkerRef`, an `XMarkerHeading` (base 0x34) in the persistent cell 0x1251C, where the transit puts
        the player; crowd regions `CrowdRegion_NASpaceportRef01` to `08`. Others of the kind: MAST
        `FastTravelMarker_MAST` 0024C546 or `NA_NAT_MASTMarkerRef` 00055BBC; Akila `CityAkilaSpaceport01` to `08`.
     2. `shop`: `CityNewAtlantisStoreOutland`, interior CELL 0x25C679, 96 REFR and 1 ACHR placed (a small shop). Others:
        `CityNewAtlantisApartmentApollo01` 0xCBCD (0 ACHR), `CityNewAtlantisKulkarniApartment` 0x261AF4 (1 ACHR).
     3. `surface`: `LC017NASAExt01`, exterior CELL 0x25E10E of WRLD `lc017world` 0x25E111 (the NASA site on Earth, location
        0x25B0B5); no ACHR in any cell of that world, no settlement.
     4. `fight`: the same cell, with `|fight`.
     - **No space scene.** The profile starts with `coc QASmoke`, has no save and no ship placed in orbit, and no console
       route that puts the player's ship in orbit was found that is reliable from there; it is left out.
   - **Timescale probe** (off by default, `iSoakTimescaleAt=0`; does a periodic hitch, ~61 s apart, follow game time?):
     at `iSoakTimescaleAt` seconds after `SOAK begin`, during a scene, the run reads the TimeScale global (GLOB 0x3A, the
     float at +0x48) and `fCalendarTimeScaleGround`, sends `setgs fCalendarTimeScaleGround <v>` and `set timescale to <v>`
     (3.1: the engine rewrites the global from the GMST on cell changes, which is why run 4 never read 40), waits for the
     global to read `<v>` (at most 300 frames), and logs `SOAK timescale <old>-><new> wall=..`. After
     `iSoakTimescaleFor` seconds it puts both back and logs the same line; a scene's end puts them back first. Compare
     the hitch spacing in the SOAK minute lines (or a frame-time capture) before, during and after.
   - **INFERRED**, to confirm in the soak: `coc` reaches an exterior cell by its editor id (the handler 0x1A2AED0
     resolves the cell's worldspace and planet; its errors are "space cell", "could not move player", "template
     overlay", "missing associated planet"); without a marker the player stands where `coc` put them. Watchdogs per
     phase: 10 minutes for the tests, 20 s for each cleanup, 180 s per travel, each scene's seconds.
6. **Afterwards** remove the trigger file and put the release DLL back. Do not keep a save made during a run.
