# marth Loot Fix: where the per-frame jobs run (tier A plan)

Plan only, 2026-12-21. No code yet. Game: Starfield.exe 1.16.244.0.
Ids are from `versionlib-1-16-244-0.bin`. Every address is an RVA.
Mod code read at commit d8bd2f0. SFSE read from `sfse_1_16_244.dll`
(binary only).

Marks, as in `PLAN-V1.md`:

- **READ**: read in the disassembly of this exe (or of the SFSE DLL)
  for this plan.
- **OBSERVED**: seen in a game run's log.
- **INFERRED**: a conclusion not proven by the above.

---

## 0. Summary

Note: the sell-price perk (`SellPerk.cpp`/`.h`, `sellperk::OnFrame`) was removed in v1.0.0. Mentions of it below describe the code as it was when this plan was written.

The release jobs (log drain, strip and clothes, mask repair, sell perk)
were written for "main thread, once per frame". Under SFSE's task hook
they run several times a frame (about 231 times a second in game run
1), on the main thread and on other threads, also during loading screens, and always while holding SFSE's
task mutex.

The plan: stop using SFSE's task for the release jobs. Add one verified
call-site seat of our own, **S10**, on the first call of the main-loop
pass (0x1888504). There the jobs run on the engine's main thread, once
per pass, before any of the pass's job phases, outside SFSE's mutex. A
small gate (main thread id, frame counter) guards the seat and stops
work in passes that never finish a frame.

A gate alone on the SFSE task is **not** enough: reading shows it would
fire inside the renderer's frame submit (0x2912BF0), not at the top of
the pass (section 2.3).

Numeric waits keep their values. They then mean what `PLAN-V1.md`
already says (600 frames is 10 s at 60 fps); in game run 1 the same 600
lasted 2.6 s.

---

## 1. Facts checked for this plan

### 1.1 SFSE's task hook

- **READ** the DLL's version resource says 0.2.21, and the game logs
  print `SFSE 00020150` (0.2.21). The handoff and `PLAN-SELFTEST.md`
  call it 0.2.17: a label error, to be corrected in those texts.
- **READ** SFSE detours the entry of 0x28D7FD0 (id 139493). Its first
  10 bytes are `48 89 5C 24 10 57 48 83 EC 20`; SFSE's return stub
  resumes at +0xA (DLL 0x5C27).
- **READ** the hook (DLL 0x5680) calls the original, then locks one
  mutex (0x56A7), runs every permanent task (0x56F2 loop), then the
  one-shot tasks, then unlocks (0x5781). No test of thread or queue.
  The mutex is held while the tasks run.
- **READ** 0x28D7FD0 takes the queue's lock, runs its commands
  (0x28D7BD0, 0x28D7F40) and unlocks. `.text` has 16 references to it:
  14 calls and 2 tail jumps, in 14 functions, on at least 10 different
  queue objects:

  | Site | Function | Queue |
  |---|---|---|
  | 0x1888504 | 0x1888410, the main-loop pass | Main + 0x200 |
  | 0x18892DD, 0x18892F0 | 0x18891E0, pump (inline when `dl` is 1) | Main + 0x200, `[0x5FD9C20]` + 0x4C0 |
  | 0x188941C, 0x188942F | 0x18893F0, the same pump as a job | the same two |
  | 0x2912BF0 | 0x2912A90, renderer frame submit | `[0x61EEDE8]` + 0x600 |
  | 0x178A5D4 | 0x178A330 (called by 0x1888140) | object + 0xC0, behind a flag |
  | 0x1896D14 | 0x1896280 | `[0x61EFC10]` + 0x40 |
  | 0x17C7A7D, 0x17CBF0E (jmp), 0x18292C7 | 0x17C7A50, 0x17CBF00, 0x18290D0 | `[0x5FD9B88]` + 0x200, `[0x5FD9C20]` + 0x4C0 |
  | 0x1109BD0 (jmp), 0x21BAA55, 0x284EC93, 0x2910D25, 0x2B52CC2 | other systems | their own queues |

### 1.2 Main thread id and frame counter

- **READ** 0x5E71700 (id 883601) has 7 references and one store:
  0x1898895 `call [GetCurrentThreadId]; mov [0x5E71700], eax` in
  0x1898870 (id 99482). WinMain's path 0x18814C0 calls 0x1898870 at
  0x188155B and then, on the same thread, the main loop 0x189D520 at
  0x1881564. So the id is set before the first main-loop pass.
- **READ** 0x58D5870 (id 810311) has 7 references and one write:
  `inc` at 0x1888ACC in 0x1888410 (id 99406). 0x1888410 has one caller,
  the main loop at 0x189D7F6.
- **READ** a second counter, 0x58D5A34 (id 810378), is incremented at
  0x1888AE2 only when `byte [Main + 0x448]` is 0. **INFERRED**: frames
  in which no menu pauses the game. Not used by this plan (section 5).

### 1.3 The main loop and the pass

**READ**, main loop 0x189D520, one iteration:

1. Window not active: `Sleep(16)`, no pass (0x189D5F4 to 0x189D727).
2. `byte [Main + 0x44C]` set (or `Main + 0x458`): no pass. Instead
   0x18891E0 with `dl` = 0 (0x189D7FF): it posts 0x18893F0 as a job
   (0x18A1B90), and waits for the job's event
   (`WaitForSingleObjectEx`, 0x18892B5; the job ends with `SetEvent`).
   **INFERRED**: this is the loading-screen state.
3. Else the pass 0x1888410 (0x189D7F6).

**READ**, the pass 0x1888410, in order:

| At | What |
|---|---|
| 0x18884F8 | 0x1887C90: frame time |
| **0x1888504** | 0x28D7FD0 on Main + 0x200. The only reference to it in this function |
| 0x1888665 | posts job 0x18842A0 (0x18A2D60), then waits for it (loop from 0x18886B1) |
| 0x1888ACC | `inc [0x58D5870]` |
| 0x1888B07 on | main-thread work |
| 0x1888CA1 | posts job 0x1884350, then waits for it (loop from 0x1888CF0) |
| 0x1889115 | 0x1885CB0: at 0x1885D72 0x188B800, whose 0x188BADE calls 0x2912A90 (0x2912BF0); at 0x18864C0 0x1888140; at 0x1886508 the engine's deferred-command drain 0x18BD1D0 |

- **READ** both wait loops leave early when `Main + 0x44C` is set; the
  pass then returns without the `inc` (0x18889C2, 0x1888EF0 to
  0x18891AE). The only other path around the `inc` is the key test at
  the top (0x18884EF).
- **READ** while a menu flag is set (`Main + 0x448`), both wait loops
  call 0x188B800 and 0x1888140 once the job has run past a short time
  budget (0x188883A, 0x1888846; 0x1888E21, 0x1888E2D). So 0x2912BF0 can
  also run **inside** a wait, while the pass's job is running.
- **READ** 0x2912BF0 lies between two virtual calls on the same
  renderer object (`[0x5FC2DA0]` +8 at 0x2912AD9, +0x20 at 0x2912C13).
  **INFERRED**: a begin/end bracket of the frame submit.

### 1.4 What the engine functions the jobs call do about threads

- **READ** Equip 0x19A20C0 and Unequip 0x19A2780 both call 0xB647D0;
  AddEntry 0x643360 calls 0x645860 and 0x645CA0; AddPerk 0x1954810
  calls 0x18C4F00. Each of these has the test the kill has
  (`cmp byte [0x58D585E], 0`, then `GetCurrentThreadId()` against the
  drain lock owner 0x5F43DC8; 0xB64908, 0x645B05, 0x18C4FA7).
  **INFERRED**: the part of their work that must run in the drain is
  queued when the caller is not in the drain, on any thread.
- **READ** no function within three direct calls of
  `ApplyWornVisibility` 0x18E6770, `WornCount` 0xB6B750, the mask
  function or `InventoryChanged` 0xB5C350 tests 0x5F43DC8 or the main
  thread id. `ApplyWornVisibility` has 16 callers.
- **READ** `Queue3DUpdate` 0x35ABA0 takes a write lock on its own table
  (0x5E7EDE8, 0x35ABB7) before it adds the reference.
- `PLAN-V1.md` 2.5, 2.6 and 8 (**OBSERVED** there): the engine runs the
  equip core and `RemoveItem` on loader threads as well.

---

## 2. Mechanism

### 2.1 Decision

New call-site seat **S10** at 0x1888504. Its hook calls the original
0x28D7FD0 (so SFSE's detour and every other plugin's task still run,
inside that call), then runs our jobs, then returns the original's
value. The release no longer registers an SFSE task and no longer needs
the task interface.

Per call of the hook, after the original returned:

1. `tid = GetCurrentThreadId()`, `main = *0x5E71700`,
   `frame = *0x58D5870`.
2. `main == 0` or `tid != main`: no work. Count it; log one line the
   first time. (Cannot happen by 1.2 and 1.3; fail closed.)
3. `frame` equals the frame of the last run: no work, count it. (A pass
   that was abandoned before its `inc`.)
4. Else remember `frame` and run, in today's order: `events::Drain`,
   `clothes::RunClothesJob`, `mask::RunRepairJob`, `sellperk::OnFrame` (removed in v1.0.0),
   and in the dev build `selftest::Tick`.

Step 3 claims the frame before the jobs run.

### 2.2 Why this point is safe

- **Thread.** READ: only the main loop calls the pass, on the thread
  whose id is in 0x5E71700. The gate checks it anyway.
- **Once per frame.** READ: one execution of 0x1888504 per pass.
- **No job phase of the pass is running.** READ: the pass posts its two
  jobs later (0x1888665, 0x1888CA1) and waits for each. The previous
  pass waited for its own. **INFERRED**: the render thread and loader
  threads can run at this point, as they can during any main-thread
  work of the engine.
- **Nothing is held.** READ: between the function's entry and 0x1888504
  the pass takes no lock that it keeps (0x1887C90 takes and releases
  the spin lock at Main + 0x450). Our hook runs after 0x28D7FD0 has
  released the queue's lock and SFSE its mutex.
- **Not in the drain.** The drain lock owner is 0 here, so the deferred
  parts of equip, unequip, add and perk (1.4) are queued and run at
  this pass's drain (0x1886508), as for any caller outside the drain.

Per job:

| Job | Engine work | At S10 |
|---|---|---|
| `events::Drain` | none (log only) | one writer thread for the log |
| Strip (`StripHidden`) | inventory write lock for the scans; `MakeItemHandle` under it; `RemoveItem` original with no lock of ours held (it takes the lock itself and unequips through 0x19A2780) | main thread, no lock held on entry, no pass job running |
| Clothes (`Decide`, `EquipCarried`) | `MakeItem`, `AddEntry` under the inventory lock; `InventoryChanged` and Equip 0x19A20C0 (manager `[0x61E2540]`, queue 0) after the unlock | same |
| Repair (`StoreAndApply`) | compare-exchange on the mask cache; `ApplyWornVisibility`; `Queue3DUpdate` (own lock, 1.4) | same; the body's 3D is changed while no pass job runs |
| Sell perk | reads the player; `FindPerk`, `AddPerk` (perk lock inside) | same |

Not settled by this plan, unchanged from `PLAN-V1.md` 11 item 20: which
thread frees an actor or its process. The jobs still hold no reference
on the actor they look up.

Not read: which commands the engine itself puts on Main + 0x200.

### 2.3 Why not a gate on the SFSE task

Gate = "main thread and frame counter changed", as the dev self-test
does today.

- **READ** the first main-thread call of 0x28D7FD0 after the `inc` is
  0x2912BF0 (through 0x1889115, 0x1885D72, 0x188BADE), in every pass.
  The gate would fire there: inside the renderer's submit bracket
  (1.3), not at 0x1888504. 0x1888504 of the next pass sees the same
  counter and is skipped.
- **READ** with a menu open the same site can be reached earlier,
  inside the wait for job 0x1884350 (0x1888E21). Then the jobs run
  while the pass's job runs. A container menu is the common case for
  this mod.
- **READ** the task runs under SFSE's mutex. **INFERRED** risk: our job
  holds that mutex and asks for an actor's inventory lock; another
  thread that holds that lock and runs any command queue waits for the
  mutex.
- The exact site cannot be chosen from inside a task: SFSE passes
  neither the queue nor the caller.

This is also where the self-test built at d8bd2f0 steps today.

---

## 3. What shipped, and game run 1

### 3.1 Was a job unsafe off the main thread

All of this is about the code through fix round 6 and the strip
rewrite. SFSE's mutex made every run of the jobs exclusive with every
other run (READ, 1.1), so the plugin's own state (the queues' single
reader, `g_jobs`, the retry list, the note table, the log file) was
never used by two threads at once.

No job is shown by reading to be unsafe off the main thread. Three
things are not shown safe (all **INFERRED**):

1. **Loading screens.** In that state every call came from the job
   0x18893F0 (1.3). The jobs looked actors up and could strip, add,
   equip and store masks while loader threads were building them. The
   main thread was parked in the wait; the loader threads were not.
2. **3D work on a body in view from a job or render-side thread**
   (`ApplyWornVisibility`, the rebuild an equip asks for), next to the
   main thread's update. The engine calls these from other threads too
   (1.4), so this is not known to be wrong.
3. **Lock order** with SFSE's mutex (2.3).

Shown wrong by reading (functional, not memory safety):

- Every wait counted calls. With about 231 calls a second
  (**OBSERVED**, 3.2) the documented "600 frames, about ten seconds"
  was about 2.6 s, 300 was 1.3 s, 15 was 65 ms, 120 was 0.5 s.
- "Decide on the second step in a row past dying" (fix round 4) was
  meant as one more frame for a late note. Two calls can be
  microseconds apart in one frame.
- The sell perk's "600 frames in the world" also counted calls made
  during a load.

`Loot.cpp`'s `g_skipWornThread` holds the id of the thread inside Take
All and S1 compares its own id. It is right on any thread; no change.

### 3.2 Could game run 1's results come from off-main calls

`game-run-1.log` has no thread ids, so each answer is **INFERRED** from
the times.

- `queued FF01BF5C src=load` at 15:27:39.016 and its
  `repair: 1 requests expired after 600 frames` at 15:27:41.611: 600
  tries in 2.595 s, 231 a second. Yes: this is the many-calls-a-frame
  effect.
- `repair FF01BF5C 07->18 tries=1 src=load` in the same millisecond as
  the load seat's request, then `repair FF01BF5C 07->18 tries=222
  src=hook` 54 s later for the same body. Likely yes: the first repair
  ran during the load, and the loader's restore of the saved mask
  (`PLAN-V1.md` 2.5) undid it. With S10 nothing runs during a load.
- `clothes ... equipped=0`: no. Bug A (Equip and Unequip swapped), read
  and fixed in fix round 1.
- `sell price: perk ... added` four times: no. No parent-cell test yet
  (fix round 1). The calls made at the main menu only made it early.
- No crash and no hang in run 1 or in self-test run 1.

---

## 4. Code changes

Tier A. Files and lines are those of d8bd2f0.

### 4.1 Table (`Seats.h`, `Seats.cpp`)

| Entry | Kind | Id | RVA | Offset | Bytes | Target |
|---|---|---|---|---|---|---|
| `kSeat_Frame`: "S10 main-loop pass: command-queue run call" | `CallSite` | 99406 | 0x1888410 | 0xF4 (at 0x1888504) | `E8 C7 FA 04 01` | id 139493, 0x28D7FD0 |
| `kData_EngineMainThread`: "engine main thread id" | `CheckData` | 883601 | 0x5E71700 | | | |
| `kData_EngineFrame`: "engine frame counter" | `CheckData` | 810311 | 0x58D5870 | | | |
| `kRange_MainThreadStore`: "startup stores the engine main thread id" | range | 99482 | 0x1898870 | 0x25, 12 bytes | `FF 15 7D 6B 1A 02 89 05 5F 8E 5D 04` | |
| `kRange_FrameCount`: "main loop counts frames" | range | 99406 | 0x1888410 | 0x6BC, 6 bytes | `FF 05 9E CD 04 04` | |

- `kSeat_Frame` is the **last** hook index (after `kSeat_S6`, before
  `kHookCount`): `Install` writes it last and undoes it first, so the
  jobs go live only when every other seat is in.
- Result: 7 hooks, 40 seats, 5 ranges. The check after data load covers
  7 seats and 5 ranges.
- Verify all, install none on any failure: unchanged code path
  (`VerifyAll`, `Plan`, `Install`). A plugin that rewrote the call at
  0x1888504 shows as changed bytes or a changed target and the whole
  mod stands down with the usual REFUSED line.
- The two data entries and two ranges exist in the dev table
  (`selftest/StTable.h`, `selftest/Seats.cpp`). Move them: the
  self-test reads the release's pointers; the dev table drops them (12
  seats, 12 ranges).
- Do **not** add a `CheckCode` entry for 0x28D7FD0. SFSE has replaced
  its first bytes before our load; the check would refuse.
- Do **not** add run-time ranges for the main loop's call of the pass
  (0x189D7F6) or the bytes before the seat. Another plugin may hook
  those harmlessly. HostTest checks them on the file (4.4).

### 4.2 Gate (`FrameGate.h`, new, header only)

Like `RetryList.h`: no OS calls, tested by HostTest.

- State: `have`, `last` (u32), counters `calls`, `frames`, `sameFrame`,
  `notMain`.
- `Step(mainId, threadId, frame)` returns `Run`, `SameFrame` or
  `NotMain`, as in 2.1. `NotMain` does not claim the frame. Frames are
  compared for inequality only (the counter may wrap).
- Add `FrameGate` to the include list in `build.sh`.

### 4.3 Wiring (`Main.cpp`, `Engine.h`, `Engine.cpp`)

- `Engine.h` / `Engine.cpp`: `const std::uint32_t* mainThreadId` and
  `frameCounter` in `Functions`, resolved from the two data entries.
- `Main.cpp` 363 to 378: `FrameTask` goes. New hook
  `bool FrameSeat(void* queue)`: `r = g_runQueue(queue)`, the gate, the
  jobs, `return r`. `g_runQueue` is the call site's callee, filled by
  `Plan` like the other call sites.
- `TargetOf` (221): `kSeat_Frame` gives `{ &FrameSeat, &g_runQueue }`.
- 433 to 437: remove `AddTaskPermanent` and the "no SFSE task
  interface" line. 64 and 522: the task interface is asked for in the
  dev build only (4.5).
- Log, release:
  - with `bLogChecks=1`, once, at the first `Run`:
    `frame seat: first run on thread <id> (engine main thread), engine frame <n>`;
  - always, once, at the first `NotMain`:
    `!!!! frame seat: called on thread <id>, the engine main thread is <id>: the jobs do not run`.
  Both are written from the seat, the one thread that logs after load.
- Comments that say "main thread, once per frame" stay true; the ones
  that name SFSE's task as the reason change (`Main.cpp` head and 185,
  `Events.h`, `Clothes.h`, `MaskFix.h`, `SellPerk.h`, `Log.h`,
  `Queue.h`, `Strip.h`, `RetryList.h`, `IdTable.h`).
- No change to any job's logic, to the queues or to `Loot.cpp`.

### 4.4 HostTest and LoadTest

HostTest (on the exe file):

1. The new seat, data and ranges pass the table checks that exist
   (order and kinds, no overlap, one 8-byte window per patch).
2. `.text` has exactly one call of 0x1888410 (0x189D7F6) and 0x1888410
   exactly one reference to 0x28D7FD0 (0x1888504).
3. In 0x1888410 the order is seat 0x1888504, first job post 0x1888665
   (call of 0x18A2D60), `inc` 0x1888ACC, 0x1885CB0 at 0x1889115.
4. The bytes before the seat, 0x18884F5 to 0x1888504:
   `49 8B CD E8 93 F7 FF FF 49 8D 8D 00 02 00 00`.
5. The `inc`'s and the store's rip targets are the two data entries;
   0x5E71700 has one store in `.text`; 0x188155B calls 0x1898870 and
   0x1881564 the main loop. (Today these are dev-table checks; they
   become release checks.)
6. 0x188BADE calls 0x2912A90 and 0x1885D72 calls 0x188B800: the reason
   a gate on the task is not used (2.3).
7. `FrameGate`: main id 0; another thread (frame not claimed); first
   call runs; same frame; next frame; wrap from 0xFFFFFFFF to 0.

LoadTest (the DLL against the mapped file):

1. 7 places changed, 30 bytes; write watch as before; the mask slot
   untouched.
2. The release DLL registers no SFSE task; READY line says 7 seats and
   5 ranges.
3. Drive the seat through the patched call: plant a stub at 0x28D7FD0
   that records its argument and returns a known value. Then:
   main id 0: the `!!!!` line, no "first run" line; main id = this
   thread, frame 5: the "first run ... frame 5" line; the stub ran once
   per call with the argument given; the hook returned the stub's
   value.
4. The old three `g_frame->Run()` calls become three seat calls with
   three frame values.

### 4.5 Dev self-test (`selftest/`, dev DLL only)

- `selftest::Tick` is called from the seat, after the release jobs,
  inside the usual `#ifdef LOOTFIX_DEV_SELFTEST` block. Its own gate
  may stay.
- The dev build alone still registers an SFSE permanent task. It only
  counts (atomics): no log line, no engine call, no step.
- `FACT frametask` becomes `FACT frameseat` (section 7.2).
- `FACT dying ... unit=frametask.calls` becomes `unit=engine.frames`.
- The "RUN not started" watchdog moves to the seat or goes: nothing may
  log from the task any more.
- `PLAN-SELFTEST.md` 3.1, 3.4, 9 and 10 follow.

---

## 5. Frame counts

Unit after the change: one **engine frame** = one main-loop pass that
reaches the `inc`. Passes run in menus and at the main menu; none run
during a loading screen or while the window is not active (1.3).

"Today" uses the one measured rate, 231 calls a second (3.2).

| Constant | Value | Meant | Today | After, at 30 / 60 / 144 fps | Decision |
|---|---|---|---|---|---|
| `kDyingWait` (`Clothes.cpp` 135) | 600 | how long a body still dying, with no mask known, is waited for | 2.6 s | 20 / 10 / 4.2 s | keep |
| `kEquipEvery` (136) | 15 | frames between equip attempts | 65 ms | 0.5 / 0.25 / 0.10 s | keep |
| `kEquipTries` (137) | 300 | frames after the strip decision until a body that will not wear its clothes is left | 1.3 s | 10 / 5 / 2.1 s | keep; check against run data |
| `deadSteps` rule (318 to 321) | 2 | two frames in a row past dying before "no mask at death" | could be one frame | two frames | keep |
| `RetryList::kMaxTries` | 600 | tries for a repair request that is not ready | 2.6 s | 20 / 10 / 4.2 s | keep |
| `sellperk::kSettleFrames` (removed in v1.0.0) | 600 | frames in a row in the world before the perk is looked at, and between looks | 2.6 s, loads included | 20 / 10 / 4.2 s, loads excluded | keep |
| `IdTable::kMaxAgeFrames` (with `kMaxAgeMs` 2000) | 120 | a note lives at least this many job frames and 2 s | 2 s (the frames were 0.5 s) | 4 / 2 / 2 s | keep |
| `job.tries`, `entry.tries`, `dying ... life1=<n> frames` (log) | | frames | calls | engine frames | text unchanged |

- Keeping the numbers never makes a wait shorter than what ran in the
  field, up to about 230 fps.
- `kEquipTries` must outlast the dying state if Equip does not take at
  life state 1 (`PLAN-V1.md` 11 item 14). The self-test's
  `FACT death life1.frames` gives that length in the same unit. Rule
  for after the run: `kEquipTries` and `kDyingWait` at least three
  times the longest `life1.frames` seen; raise them if not. Raising
  costs a job slot and, for `kEquipTries`, more equip attempts on a
  body that refuses.
- Frames in a pausing menu count. A wait can run out while the game is
  paused (10 s at 60 fps for the two 600s). Cost: one body keeps hidden
  gear or carried clothes, logged. The unpaused counter of 1.2 would
  avoid it; not used now, because its meaning is INFERRED.
- A note could outlive a save load by up to 120 frames (`PLAN-V1.md` 11
  item 19). Fix round "pending state cleared on load": no longer; at
  PreLoadGame the lists are emptied and ring items stamped with an
  older load epoch are dropped at the pop (`PLAN-V1.md` 3.5, "Across a
  save load"). The handler empties the lists itself only on the main
  thread outside the jobs, else the next frame seat does.

---

## 6. No main thread id, no frames

- **Main id 0 or another thread at the seat**: no work, no wait
  advances, one loud line. By 1.2 and 1.3 it cannot happen.
- **Counter not moving** (loading screen, window not active, abandoned
  pass): the seat is not called, or returns `SameFrame`. No work, no
  wait advances, no note expires. After a load the first pass that
  follows a finished one runs the jobs.
- **Nothing is lost that was not already droppable.** The hooks keep
  pushing while no frame runs. `MpscQueue::Push` never waits: when the
  ring is full the new item is dropped and counted (READ, `Queue.h`).

  | Queue | Slots | Pushed by | If it fills |
  |---|---|---|---|
  | deaths | 1024 | S7, once per worn armour piece of a dying eligible body | that body gets no strip and no clothes; `clothes: <n> deaths dropped` |
  | raw notes | 1024 | S5 for a dying body | the job uses S7's read; `clothes: <n> raw mask notes dropped` |
  | repair requests | 4096 | S5 when the cache differs from its answer | S5 asks again at the engine's next question for that body; `repair: <n> requests dropped` |
  | events | 4096 | S1, S9, only with `bLogChecks=1` | `(<n> check lines dropped: queue full)` |

  Deaths and notes need the world to run, so they cannot pile up
  without frames (**INFERRED**). Repair requests can during a long
  load, on loader threads; the ids already queued are kept and the
  first frame after the load takes them (4096 pops into a list of
  2048, once).
- Change from today: during a load the queues are no longer emptied by
  the job thread. That is the point (3.1 item 1).

---

## 7. Self-test facts and acceptance

### 7.1 A run of the dev DLL built at d8bd2f0 (optional)

`FACT frametask`, at the run's start and end, should show:

- `main.thread` not 0, the same on both lines;
- `main.frames` growing at the frame rate between the two lines;
- `calls` about 3 to 5 times `main.frames`;
- `main.repeat` at least about equal to `main.frames`: 0x1888504 of the
  next pass is a repeat of the frame claimed at 0x2912BF0. A
  `main.repeat` of 0 would contradict 2.3;
- `other` above 0, `other.threads` different from `main.thread`.

That run steps inside the renderer's submit (2.3). It cannot show where
the step ran.

### 7.2 The dev DLL with S10

New line, at the run's start and end:

`FACT frameseat calls= frames= same= notmain= task.calls= task.main= task.other= task.threads= gate.atseat= gate.away= main.thread=`

- `calls`, `frames`, `same`, `notmain`: the gate's counters.
- `task.*`: the dev-only SFSE task's counts.
- `gate.atseat` / `gate.away`: per frame value, whether the first
  main-thread task call came from inside S10's own call of the original
  (the hook sets a flag around it) or from elsewhere.

Expected: `notmain=0`; `frames` equal to `calls` minus a few `same`
around loads; `task.calls` about 3 to 5 times `frames`; `task.other`
above 0; `gate.atseat` about equal to `frames` and `gate.away` near 0.

Corrected after self-test run 2 (`gate.atseat=600 gate.away=2` at
`frames=602`): the code counts as defined above, the earlier
expectation (away about frames) was inverted. SFSE's task hook is a
detour on the **entry** of 0x28D7FD0 (1.1), and S10 calls 0x28D7FD0 as
its original, so the task's first main-thread call of a pass runs
inside S10's own call: 0x1888504 is the first main-thread call of
0x28D7FD0 in the pass (the only reference in 0x1888410). `away` counts
frames whose first main-thread task call came from elsewhere
(**INFERRED**: the other main-thread sites 0x18892DD/0x18892F0 of
0x18891E0, around loads). Run 2 also
showed `task.main` growing by 1 a frame and `task.other` by about 8.

### 7.3 Acceptance checks

Build, no game:

1. `native/build.sh` exits 0: HostTest and LoadTest with the checks of
   4.4, guards, imports still KERNEL32, SHELL32, ole32.
2. The release sources name neither `AddTaskPermanent` nor
   `kInterface_Task` outside `#ifdef LOOTFIX_DEV_SELFTEST`.
3. The mask slot guard passes; `Plan` refuses a seat that touches it.
4. Release translation units identical with and without the self-test
   blocks. They differ from d8bd2f0 on purpose; set the new base after
   review.
5. Review reads: the hook returns the original's value; the frame is
   claimed before the jobs; `kSeat_Frame` is the last hook; nothing
   logs off the seat after load.

Game (one self-test run, Engine Fixes installed):

1. `seat verified S10 ...: id 99406, 0x1888504`, `installed S10 ... at
   0x1888504`, READY with 7 seats and 5 ranges, no REFUSED line.
2. `frame seat: first run on thread <id>` with the id of `main.thread`;
   no `!!!!` line.
3. `FACT frameseat` as in 7.2. T00 `main.thread` ok.
4. `dying ... life1=<n> frames` agrees with the self-test's
   `life1.frames` for the same body (same unit now).
5. A `repair: ... expired after 600 frames` line comes about
   600 / fps seconds after its request, not 2.6 s.
6. Across a loading screen: no `repair`, `strip`, `clothes` or
   `sell price` line while `frames` does not grow.
7. The tests' results are no worse than before the change.

---

## 8. Traps and conflicts

- **Other plugins' SFSE tasks.** They run inside the original call at
  S10 (and at the 15 other sites), before our jobs, on the same thread.
  They may have changed an inventory a moment earlier; the jobs read
  everything afresh each frame. We no longer hold SFSE's mutex, so we
  can neither block their tasks nor be blocked by them.
- **Another plugin on the same call.** Changed bytes or target at
  0x1888504 at load or after data load: REFUSED, the whole mod is off
  (existing rule). An entry detour of 0x28D7FD0, as SFSE's, does not
  conflict.
- **Engine Fixes.** Its binary was not opened for this plan.
  `PLAN-V1.md` 8 (READ there): it replaces the mask vtable slot and
  polls the player's mask. S10 is a call site in the main-loop pass and
  touches neither; the slot guard covers the new seat. Whether it
  patches 0x1888504 is answered by the first run's `seat verified S10`
  line (7.3).
- **Patching a call the main thread runs every frame.** Data load may
  come on another thread. The 5 bytes are replaced in one locked 8-byte
  store inside one cache line (`AtomicWindow`; HostTest checks the
  seat). A thread sees the old call or the new one.
- **The hook's contract.** One argument in `rcx`, a `bool` back. The
  caller does not read it (READ: 0x1888509 `cmp byte [r15], r12b`), but
  it is passed through. No exception may leave the hook.
- **Nested command queues.** If an engine call made by a job runs a
  command queue, SFSE's hook runs inside it. Under the old task that
  was a second lock of SFSE's mutex on the same thread (**INFERRED**:
  not allowed for that mutex). At S10 the mutex is free.
- **Re-entry.** READ: the pass has one caller and does not call itself.
- **The log.** `log::Line` is single-threaded. After load every line
  comes from the seat, or from the PreLoadGame handler when it runs on
  the engine's main thread outside the jobs (the `load: cleared` line;
  on any other thread it only sets a flag for the seat). The dev-only
  task must not log.
- **SFSE updates.** The release no longer depends on which function
  SFSE hooks for tasks, or on its thread.
- **Game update.** Ids resolve elsewhere or bytes differ: stand-down,
  as for every seat.
- **High frame rates.** The jobs run once per pass; with empty queues
  that is a few loads and compares.
- **Frame generation.** The counter counts main-loop passes, not
  presented frames.
- **Still open** (unchanged): actor lifetime across a job step
  (`PLAN-V1.md` 11 item 20). A job or note that crosses a save load
  (item 19): closed by design, see 5.

---

## 9. For the owner to decide

1. **Seat.** S10 at 0x1888504 (recommended), or keep SFSE's task with a
   gate: no new patch, but the jobs then run inside the renderer's
   submit, sometimes during a job phase, under SFSE's mutex (2.3).
2. **If S10 cannot be verified.** Whole mod off (recommended, the
   existing all-or-none rule), or fall back to the gated task.
3. **Wait values.** Keep (recommended) and check `kEquipTries` and
   `kDyingWait` against `life1.frames` from the next run, or raise them
   now for high frame rates.
4. **Run order.** Build S10 first and make one self-test run that also
   reports `gate.away` (recommended), or first run the d8bd2f0 dev DLL
   for `FACT frametask` (7.1); that run steps inside the renderer's
   submit.
5. **Paused frames.** Count them (recommended for now), or read the
   unpaused counter 0x58D5A34 after one more read of what
   `Main + 0x448` means.
