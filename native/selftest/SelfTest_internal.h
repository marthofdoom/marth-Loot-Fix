#pragma once
// Shared by the self-test's own files only (Docs/PLAN-SELFTEST.md). Main thread only, everything: Tick runs from the
// plugin's frame seat S10 on the engine's main thread (Docs/PLAN-THREADING.md 4.5). Only OnTaskCall (Runner.cpp) runs
// on other threads, and it only counts.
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
	void Console(const char* format, ...);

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

	// player.placeatme <base> 1; the last-created list must differ from the one read before the line (else it is
	// stale and nothing enters the registry). Every handle of the new list that names a dynamic actor (id >=
	// 0xFF000000, not the player) enters the registry, so Cleanup removes it; true only when the list holds exactly
	// one handle and it is such an actor. Else false and `why`.
	bool Spawn(std::uint32_t base, std::uint32_t& id, std::string& why);

	// The actor of a registry id, looked up again: in the registry, form type 0x4B, not the player. Else null.
	void* Fixture(std::uint32_t id);

	void Select(std::uint32_t id);  // prid <id>
	void Kill(std::uint32_t id);    // prid <id>, kill

	// Items the run moved into the player's inventory; Finish takes them out again.
	void NoteTaken(std::uint32_t form, std::uint32_t count);

	// The run's world-wide toggles (tgm, tcai, tdetect): once at the start, once more in Finish.
	void ToggleWorld();

	// The one exit path's undo (2.2): taken items out of the player, every fixture disabled and marked for deletion,
	// the toggles back, the selection on the player. No console line at all when the run changed nothing, and none
	// off the main thread. Returns the ids that were not removed.
	std::uint32_t Cleanup();

	std::uint32_t FixtureCount();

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
}
