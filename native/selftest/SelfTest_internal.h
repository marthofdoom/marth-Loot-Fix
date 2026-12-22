#pragma once
// Shared by the self-test's own files only (Docs/PLAN-SELFTEST.md). Main thread only, everything: Tick runs from the
// plugin's frame seat S10 on the engine's main thread (Docs/PLAN-THREADING.md 4.5). Only OnTaskCall (Runner.cpp) runs
// on other threads, and there it only counts (on the main thread, with no Tick for 30 s, it writes the STALL line).
#ifndef LOOTFIX_DEV_SELFTEST
#error "SelfTest_internal.h belongs to the dev build only"
#endif

#include "Game.h"
#include "MaskRule.h"
#include "StTable.h"

#include <cstdint>
#include <string>
#include <vector>

namespace swl::selftest
{
	// ---------------------------------------------------------------- engine access (EngineCalls.cpp)

	// Resolves the table's addresses. Only after VerifySeats found every row and range as read.
	void ResolveEngine(std::uintptr_t imageBase);

	// One console line, as Debug.ExecuteConsole runs it (0x20034FE): (console object, "%s", line). Logged first.
	// Off the main thread the executor is never called (the line is logged as refused).
	// QUEUED, not run (self-test run 2): the executor 0x1EA1E10 only puts each statement in the console line queue
	// (0x1EA22D0 -> 0x1EA1870). The queue runs at 0x1886327 (0x1EA3130 on *0x61E26B0) inside 0x1885CB0, the pass's
	// call at 0x1889115: after this seat (0x1888504) and the counter (0x1888ACC), in the same pass. So a line issued
	// in frame N has its effect by the seat of frame N+1; a kill it makes is queued once more and runs at 0x1886508,
	// later in that same pass. Every step reads a line's effect at a later Tick, after ConsolePending() is 0.
	void Console(const char* format, ...);
	// Console lines published and not yet run to the end (0x591DC20 minus 0x591DC40, modulo 2^63), any producer.
	std::uint64_t ConsolePending();

	// The reference a handle names, through LookupRefHandle with our own functor: the same two tests the engine's
	// functor makes (0x2B7070: [object + 0x24] == handle, reference count not 0). Copies id and form type, keeps nothing.
	bool ResolveRef(std::uint32_t handle, std::uint32_t& id, std::uint8_t& type);

	// The last-created list of PlaceAtMe, copied (0xC2B3B0 clears it at its entry, 0xC2B431 to 0xC2B456, then fills
	// it; PickLastRef reads it). A console line that fails before PlaceAtMe runs leaves the old list in place.
	std::vector<std::uint32_t> LastCreated();

	// The engine's main thread: the id the startup code stores once (0x1898895) in 0x1898870, whose caller 0x18814C0
	// then calls the main loop 0x189D520 on the same thread; 0x5E71700. Not 0x5F43DC8 (the drain lock's owner, 0
	// outside a drain). Plan 3.4. The pointers are the plugin's own (Seats.h kData_EngineMainThread, kData_EngineFrame).
	bool          OnMainThread();         // that id is set and GetCurrentThreadId() equals it
	std::uint32_t EngineMainThread();
	std::uint32_t EngineFrame();          // the main loop's frame counter (0x58D5870)
	// The kill function would queue a kill made now (0x18BEC3F): [0x58D585E] != 0 and this thread does not own the
	// deferred-command drain lock. Queued, it runs at the next drain of *0x5E71728 (0x18BD1D0 or 0x18BD310).
	bool          KillQueues();
	std::uint32_t DrainOwner();
	bool          KillDefersFlag();
	std::uint32_t PlayerHandleGlobal();
	void*         Player();               // the PlayerCharacter, or null
	bool          PlayerInWorld();        // a process and a parent cell, as SellPerk.cpp tests it
	std::uint32_t CellIdOf(const void* actor);  // form id of the parent cell, 0 without one
	bool          Disabled(const void* ref);    // form flag 0x800 (+0x20), the bit the console Disable tests
	// The TimeScale global (GLOB 0x3A) as the console GetGlobalValue reads it: form type 0x0A, float at +0x48. False
	// when the form is missing or not a global.
	bool          ReadTimescale(float& value);
	// The game setting the engine writes into TimeScale on the ground (StTable.h kTimeScaleEsm): fCalendarTimeScaleGround.
	float         TimescaleGround();
	// The folder the game saves to, as 0x183A740 builds it: the My Games folder + sLocalSavePath (UTF-8; MO2's
	// profile-local saves make that "__MO_Saves\"). Empty when either is not there.
	std::string SaveFolder();
	// Fix round "run 9: the two loops" (StTable.h kPcm_Queued): the planet content manager's two counts and the planet
	// state lock, plain loads (other threads change them: a snapshot). have* false when the object is not made.
	struct PlanetLocks
	{
		bool          havePcm = false, havePlanet = false;
		std::uint32_t queued = 0, waitingLoad = 0, lockOwner = 0, lockWord = 0;
	};
	PlanetLocks ReadPlanetLocks();

	std::uint32_t LifeOf(const void* actor);
	std::uint32_t CacheOf(void* actor);   // the cached mask, 0 without a process
	bool          HasProcess(const void* actor);

	// One inventory entry, copied under the actor's inventory lock. Pointers are kept only to compare.
	struct Item
	{
		std::uint32_t form = 0;
		std::uint8_t  type = 0;
		const void*   object = nullptr;
		const void*   instance = nullptr;
		std::uint32_t total = 0;      // stack total
		std::uint32_t stacks = 0;     // the entry's stack count (kEntry_StackCount)
		std::uint32_t worn = 0;       // flags & 7
		std::uint32_t bits = 0;       // ARMO: worn-visibility keyword bits (1 suit, 2 helmet, 4 pack, 8 body, 0x10 head)
		bool          listed = false; // IsItemShownInUI && LootableCount > 0 && !IsQuestItem (with listing)
		std::uint32_t lootable = 0;   // LootableCount (with listing)
	};

	struct Snapshot
	{
		bool               ok = false;  // the actor had an inventory list
		std::uint32_t      life = 0;
		bool               process = false;
		std::uint32_t      cache = 0;
		std::vector<Item>  items;
	};

	// listing: also the three tests the NPC loot visitor makes (0xB614A1 to 0xB614CB), with the actor's own handle.
	Snapshot      Snap(void* actor, bool listing);
	std::uint32_t CarriedOf(const Snapshot& s, std::uint32_t form);  // total of a form over all its entries
	const Item*   WornWith(const Snapshot& s, std::uint32_t bit);    // the first worn ARMO with that keyword bit
	std::uint32_t PlayerCount(std::uint32_t form);

	enum class Take : std::uint8_t
	{
		Taken,
		NoEntry,
		NotListed,
		NoHandle,
	};
	const char* TakeName(Take t);

	// As quick loot takes (0x147D346 to 0x147D592): under the body's inventory lock, the first worn entry of the form
	// (else the first of it), listed, its stack handle, request {object, instance, handle, LootableCount, reason 0x2A,
	// destination}, Actor::RemoveItem at its entry (S9 runs), lock still held. `count` is what was asked for.
	Take TakeItem(void* actor, std::uint32_t form, void* destination, std::uint32_t& count);

	// ---------------------------------------------------------------- fixtures (Fixtures.cpp)

	// Spawns are asynchronous (Console). SpawnIssue logs and queues `player.placeatme <base> 1` and returns a ticket.
	// Sweep, called every frame of the run, of the cleanup and of the soak before anything else, resolves the oldest
	// open ticket when the last-created list changes (PlaceAtMe clears it, 0xC2B431, then fills it) and registers every
	// dynamic actor in the new list (id >= 0xFF000000, not the player), so Cleanup removes it even when the test that
	// asked has moved on (run 2: two pirates arrived after their tests and stayed). With no console line pending and
	// the list unchanged, every open ticket resolves as "placeatme made nothing". One spawn in flight at a time.
	void          SpawnWatchStart();  // RUN start: the list as it is now is not ours
	constexpr std::uint32_t kNoTicket = 0xFFFFFFFFu;  // SpawnIssue refused: an earlier spawn is still open
	// distance, direction: placeatme's own third and fourth arguments (0: none given). The soak's fight uses them.
	std::uint32_t SpawnIssue(std::uint32_t base, std::uint32_t distance = 0, std::uint32_t direction = 0);
	void          Sweep();
	std::uint32_t OpenSpawns();       // tickets not resolved yet
	// 1: the ticket's list holds exactly one handle, a dynamic actor (`id`). 0: not resolved yet. -1: `why`.
	int SpawnResult(std::uint32_t ticket, std::uint32_t& id, std::string& why);

	// The actor of a registry id, looked up again: in the registry, form type 0x4B, not the player. Else null.
	void* Fixture(std::uint32_t id);

	void Select(std::uint32_t id);  // prid <id> (the cleanup's last line, when a prid ran)
	// One console line on a fixture, with the reference as the line's prefix: `<id>.<command>` (review F5, after run 4),
	// one statement, so no other line can change the selection between a prid and its command. READ: the console's
	// compiler has no "not a reference function" error (its reference errors are "Invalid reference syntax" and
	// "Invalid reference '%s' (only object references ...)"); a prefix sets the calling reference, which every handler
	// the run uses takes in r8 (0xC56F00 SetAV, 0xC1DD60 AddItem, 0xC3B320 EquipItem, 0xC3C070 UnequipItem, 0xC3BFF0
	// UnequipAll, 0xC22190 resurrect, 0xC217B0 kill, 0xC3CAC0 SetUnconscious, 0xC7F770 ForceBleedout, 0xC28C50 Disable,
	// 0xC43900 MarkForDelete), as with a prid. OBSERVED: `player.placeatme`, `player.removeitem`, `player.moveto`; the
	// command table's byte at +0x20 of the entry (1 for SetAV, kill, resurrect, EquipItem, UnequipItem, Disable,
	// MarkForDelete, RemoveItem; 0 for AddItem, UnequipAll, SetUnconscious, PlaceAtMe) does not stop a prefix, as
	// `player.placeatme` (0) shows. INFERRED: a dynamic id (FFxxxxxx) resolves as a prefix like a persistent one.
	void On(std::uint32_t id, const char* format, ...);
	void Kill(std::uint32_t id);    // <id>.kill

	// Items the run moved into the player's inventory; Finish takes them out again.
	void NoteTaken(std::uint32_t form, std::uint32_t count);

	// The run's world-wide toggles (tgm, tcai, tdetect): once at the start, once more in Finish.
	void ToggleWorld();

	// The one exit path's undo (2.2), over several frames: CleanupStep once per frame from Finish on, until it returns
	// true. Taken items out of the player; every registered fixture (late spawns included: Sweep runs first) gets
	// `prid`, `disable`, `markfordelete`, and counts as removed once it no longer resolves or shows the disabled flag.
	// The toggles (tgm first of all) are turned back only when no spawn is open and every fixture is removed: else they
	// stay on, so a late pirate cannot kill the player (run 2). Then the selection goes back to the player. No console
	// line at all when the run changed nothing, and none off the main thread. `left`: actors not removed.
	void CleanupBegin();
	bool CleanupStep(std::uint32_t& left);
	bool TogglesOn();  // the run's tgm, tcai, tdetect are on

	// The soak's own toggles (13): `tgm` (the player cannot die) and `tdetect` (nobody detects anyone: no fight
	// starts). AI stays on, so the scene keeps its load. On after the cleanup turned the run's toggles back.
	void SoakTogglesOn();
	void SoakTogglesOff();
	// The soak's fight (13): detection on for the fight (`on` true turns tdetect back, so actors detect again), off after.
	void SoakDetect(bool on);

	std::uint32_t FixtureCount();
	std::vector<std::uint32_t> FixtureIds();  // the registry, in spawn order (T15, T16: "every body")

	// ---------------------------------------------------------------- record (Record.cpp)

	enum class Result : std::uint8_t
	{
		Pass,
		Fail,
		Invalid,
		Skip,
	};
	const char* ResultName(Result r);

	void Out(const char* format, ...);  // "[selftest] " + line

	std::string Hex2(std::uint32_t v);  // two hex digits (masks)
	std::string Hex8(std::uint32_t v);
	std::string Num(std::uint64_t v);

	// The mod's own lines (OnLogLine), last 1024, numbered. Lines are as written, without the time stamp.
	std::uint64_t LineMark();
	// A line since `mark` that starts with `start` and, when given, contains `contains`. Copies it to `got`.
	bool SawLine(std::uint64_t mark, const std::string& start, const char* contains = nullptr, std::string* got = nullptr);

	// Every such line since `mark`, in order (the same ring and the same lost-line accounting as SawLine).
	std::vector<std::string> LinesSince(std::uint64_t mark, const std::string& start);

	// The strip tap (NoteStripRemoval): one note per removal call the strip made, in order. StripTapOf finds the
	// first note since `mark` for {actor, form} and gives its out handle; false: the strip made no removal call for it.
	void          StripTapReset();  // RUN start: empty, and room for every note of the run (NoteStripRemoval never allocates)
	std::uint64_t StripTapMark();
	bool          StripTapOf(std::uint64_t mark, std::uint32_t actor, std::uint32_t form, std::uint32_t& outHandle);

	// SFSEPlugin_Load (VerifySeats), before any seat is installed: the game image's base, for NoteRemoveCall's caller
	// RVA. Written once, read by the S9 tap on any thread after the install.
	void SetImageBase(std::uintptr_t base);

	// The S9 tap (NoteRemoveCall): one note per ARMO removal from an eligible body, numbered from load (never reset;
	// past kRemoveNotes a note is not kept and RemoveTapComplete is false from then on).
	struct RemoveNote
	{
		std::uint32_t actor = 0;
		std::uint32_t form = 0;
		std::uint32_t count = 0;
		std::uint32_t reason = 0;
		std::uint32_t destination = 0;  // form id, 0 = none
		std::uint32_t caller = 0;       // return address as an image RVA (0: outside the image)
	};
	// The clothes tap: the clothes form the clothes job last named for a body (its added=, kept= or watch line).
	bool                    ClothesGivenOf(std::uint32_t actor, std::uint32_t& form);
	std::uint64_t           RemoveTapMark();
	bool                    RemoveTapComplete();  // no note was dropped since load
	std::vector<RemoveNote> RemoveTapSince(std::uint64_t mark, std::uint32_t actor);

	// Lines the run may have missed: the mod's log dropped a line past its size cap (OnLogDropped), or SawLine was
	// asked about lines already gone from the ring. Only grows. A test that would FAIL while it grew is INVALID.
	std::uint64_t LostLines();

	struct DyingStats
	{
		std::uint32_t n = 0;
		std::uint32_t min = 0;
		std::uint32_t max = 0;
		std::uint32_t open = 0;  // "life1>=" lines (the job ended while dying)
	};
	const DyingStats& Dying();

	struct Row
	{
		const char* id;
		const char* name;
		Result      result;
		std::string reason;
	};
	void AddRow(const char* id, const char* name, Result result, const std::string& reason);  // logs the ROW line
	void Summary(std::uint64_t frames, std::uint64_t seconds);                               // the table and TOTAL

	// One running test.
	struct Ctx
	{
		const char*   id = "";
		const char*   name = "";
		std::uint32_t phase = 0;
		std::uint64_t phaseFrame = 0;
		std::uint64_t frame = 0;
		bool          done = false;
		bool          abortRun = false;  // the rest of the run is INVALID (preflight)
		Result        result = Result::Invalid;
		std::string   reason;
		std::uint32_t bad = 0;  // checks that failed

		// Scratch, reset per test.
		std::uint32_t body = 0;
		std::uint32_t inRow = 0;
		std::uint64_t mark = 0;
		std::uint32_t mask = 0;
		std::uint32_t form = 0;
		std::uint32_t step = 0;
		std::uint32_t ticket = 0;
		std::uint32_t life1 = 0;
		std::uint64_t wornFrame = 0;
		std::uint32_t wornLife = 0;
		std::uint64_t killFrame = 0;
		std::uint64_t deathFrame = 0;      // first frame after the kill with a dead life state (1, 2, 5); 0 not yet
		bool          killQueued = false;  // the kill function would queue the kill when it was made (plan 3.4)
		bool          wornBefore = false;  // body apparel worn just before the kill
		bool          wornPrev = false;    // body apparel worn at the last sample
		std::uint64_t lost = 0;            // LostLines() when the test began
		std::uint32_t count = 0;
		std::uint64_t removeMark = 0;      // RemoveTapMark() at the kill (T09)
		std::uint32_t playerBefore = 0;
		bool          flag = false;
		std::string   text;
		Snapshot      before;
		std::vector<std::uint32_t> order;

		void          To(std::uint32_t p) { phase = p; phaseFrame = frame; }
		std::uint64_t In() const { return frame - phaseFrame; }
		void          End(Result r, const std::string& why);
		// The row from the checks made: PASS when none failed.
		void EndByChecks(const std::string& why = {});
		bool Check(const char* what, bool ok, const std::string& got, const std::string& want);
		void Step(const char* format, ...);
	};

	// ---------------------------------------------------------------- tests (Tests.cpp)

	struct TestDef
	{
		const char* id;
		const char* name;
		void (*step)(Ctx&);
		const char* needs;  // a test that must be in the run before this one, or null
	};
	extern const TestDef  kTests[];
	extern const std::size_t kTestCount;

	struct RunFlags
	{
		bool verified = false;   // VerifySeats passed
		bool installed = false;  // the mod's seats are in
		bool rechecked = false;  // VerifyAgain found the table unchanged after data load
	};
	extern RunFlags g_flags;

	// ---------------------------------------------------------------- ST-C support (Runner.cpp)

	const std::string& HomeCell();  // sHomeCell: T16 returns there with coc
	const std::string& AwayCell();  // sAwayCell: T16 leaves there with coc
	std::uint64_t      TickGapMs();  // wall time from the previous Tick to this one (a save load shows as a gap: no passes run)

	// SFSE messages seen (OnGameMessage): PostSaveGame, PreLoadGame, PostLoadGame. Counted from the plugin's load.
	struct GameMessages
	{
		std::uint64_t saves = 0;
		std::uint64_t preLoads = 0;
		std::uint64_t loads = 0;
	};
	GameMessages Messages();

	// T15's save, `save lootfix_selftest` (never kept, review "never keep that save"): its files (exactly
	// lootfix_selftest.sfs, .sfs.bak and .sfse) are deleted after the load and again at Finish (a guard), in the folder
	// the game saves to (SaveFolder) and in Documents\My Games\Starfield\Saves. Logs what it did; a WARN when none.
	inline constexpr char kRunSave[] = "lootfix_selftest";
	void DeleteRunSave(const char* when);
	bool RunSaveMade();  // T15 issued the save line
	void NoteRunSave();
}
