#pragma once
#include "SeatCheck.h"

#include <cstddef>
#include <cstdint>

// The engine functions, globals and code ranges only the dev-build self-test uses (Docs/PLAN-SELFTEST.md 3.1),
// for Starfield.exe 1.16.244.0. Verified like the plugin's own table: address library id, RVA and first bytes.
// Nothing here is ever written. HostTest compiles this table into every build and checks it against the exe.
namespace swl::selftest
{
	enum StIndex : std::uint32_t
	{
		// Called.
		kSt_ExecuteConsoleLine,  // void (console, const char* format, ...): printf-style, then compiled and run
		kSt_LookupRefHandle,     // void (registry, u32 handle, Functor*): vtable[2](functor, object, handle) under its lock
		kSt_LootableCount,       // u32 (const Entry*, const u32* ownerHandle)
		kSt_IsItemShownInUI,     // bool (const Entry*)
		kSt_IsQuestItem,         // bool (const Entry*)

		// Read. The engine main thread id and the frame counter are the plugin's own (Seats.h kData_EngineMainThread,
		// kData_EngineFrame; Docs/PLAN-THREADING.md 4.1): the self-test reads the release's pointers.
		kSt_ConsoleObject,       // void*: what Debug.ExecuteConsole passes as the first argument
		kSt_RefHandleRegistry,   // void*: the reference handle registry
		kSt_LastCreatedCount,    // u32: references the last PlaceAtMe made
		kSt_LastCreatedHandles,  // u32*: their handles
		kSt_DrainOwner,          // u32: owner thread of the deferred-command drain lock, 0 outside a drain
		kSt_KillDefers,          // u8: 1 (static, never set by the engine): the kill queues unless inside the drain
		kSt_PlayerHandle,        // u32: the player's reference handle
		kSt_ConsoleQueued,       // u64: console line queue, lines published (0x591DC20; low 63 bits)
		kSt_ConsoleDone,         // u64: console line queue, lines run to the end (0x591DC40; low 63 bits)
		kSt_TimeScaleGround,     // float: the value of the game setting fCalendarTimeScaleGround (setting at 0x5EA64D8 + 8)
		kSt_MyGamesFolder,       // char[0x104]: the game's "My Games" folder, the start of its save folder (0x183A77C)
		kSt_LocalSavePath,       // char*: the value of the INI setting sLocalSavePath:General (setting at 0x5904160 + 8)
		// Fix round "run 9: the two loops" (read on STALL lines only).
		kSt_PlanetContentManager,  // BGSPlanetContentManager* (0x61E1D80): +0x348 requests queued, +0x34C waiting on a load
		kSt_PlanetState,           // void* (0x5FD9C30): its lock at +0x24 (owner thread id) / +0x28 (lock word)
		kStCount
	};

	enum StRangeIndex : std::uint32_t
	{
		kStRange_ExecuteConsoleTail,  // Debug.ExecuteConsole: rcx = *console object, rdx = text, tail jump to the executor
		kStRange_PickLastRef,         // PickLastRef: handles[count - 1] of the last-created list, resolved by LookupRefHandle
		kStRange_RefFunctor,          // the engine's own lookup functor: [object + 0x24] == handle
		kStRange_LookupRefHandle,     // slot = handle & [registry + 0x68], entries at [registry + 0x50], vtable[2] call
		kStRange_KillDefers,          // kill: acts at once only when [0x58D585E] == 0 or this thread owns the drain lock
		kStRange_MainThreadGetter,    // the engine's own getter: the main thread id once the Main singleton exists, else 0
		kStRange_DrainLock,           // the deferred-command drain takes the lock whose owner the kill compares
		kStRange_QuickLootRequest,    // quick-loot take: LootableCount, handle +0x18, count +0x1C, reason 0x2A, destination +0x28
		kStRange_QuickLootRemove,     // quick-loot take: vfunc +0x458 of the container with the request
		kStRange_LootVisitorTests,    // NPC loot visitor: IsItemShownInUI, LootableCount, IsQuestItem
		kStRange_Vfunc558,            // Actor vfunc +0x558 is a call of +0x560 with the same arguments
		kStRange_LootRemove,          // NPC loot: vfunc +0x458 call
		kStRange_ConsoleEnqueue,      // the console line executor queues each statement (slot of 0x130 bytes, 0x1EA1870)
		kStRange_ConsoleDrain,        // the pass's 0x1885CB0 runs the console line queue (0x1EA3130 on *0x61E26B0)
		kStRange_DisableTest,         // Disable: a reference with form flag 0x800 (+0x20) is already disabled
		kStRange_GlobalValue,         // GetGlobalValue: a form of type 0x0A (TESGlobal) holds its float at +0x48
		kStRange_CalendarTimeScale,   // the calendar writes TimeScale (GLOB 0x3A) +0x48 from fCalendarTimeScaleGround or Space
		kStRange_SaveFolder,          // the save folder is the My Games folder + sLocalSavePath (0x183A740)
		kStRange_LoadUsesSaveFolder,  // the console `load` builds its file name in that folder (0xC8A664)
		// Fix round "run 9: the two loops": what the STALL engine line reads and why.
		kStRange_PcmWait,             // 0x18B1B52: loop (pause / run a job) while PCM +0x34C or +0x348 is not 0
		kStRange_PcmRequestReadLock,  // 0x18BBF15: a PCM request takes planet state +0x24 to read, runs, then +0x348 - 1
		kStRange_PlanetUpdateLock,    // 0x17DF266: the planet update takes planet state +0x24 to write
		kStRange_PlanetUpdateDrain,   // 0x17DF629: ... and, holding it, calls 0x788E70 (dl = 1)
		kStRange_PlacementWaits,      // 0x76E380: ContentPlacement vfunc +0x20 = the PCM wait 0x18B1C60
		kStRangeCount
	};

	extern const Seat  kStSeats[kStCount];
	extern const Range kStRanges[kStRangeCount];

	// TESObjectREFR: its own reference handle (READ 0x2B7074, 0xC2191A, 0x19364D0).
	inline constexpr std::size_t kRefr_Handle = 0x24;

	// TESForm flags (u32 at +0x20) and the disabled bit the console Disable tests (0xC28CB9 to 0xC28CC4).
	inline constexpr std::size_t   kForm_Flags = 0x20;
	inline constexpr std::uint32_t kFormFlag_Disabled = 0x800;

	// TESGlobal (form type 0x0A): its float value at +0x48 (READ 0xC32582 to 0xC3258B, the console GetGlobalValue).
	// TimeScale is GLOB 0x3A (DATA, Starfield.esm: FLTV 20.0). READ (after run 4, which read 15 and never saw 40): the
	// engine itself writes it. 0x17DF210 (id 97898) stores fCalendarTimeScaleGround (0x5EA64E0; DATA GMST 0x495E 15.0;
	// exe default 30, 0x8C724) or, when [rsi+8] is the space one (0x5E87008), fCalendarTimeScaleSpace (0x5EA6500; DATA
	// GMST 0x859 5.0) into GLOB 0x3A +0x48 (0x17DF2BF to 0x17DF2F3, again 0x17DF72A to 0x17DF741). Callers: 0x17DEC70
	// (from the coc handler's 0xC68FD9, 0xC7BEE1 and others) and 0x1A20380 (0x1A21D33) on the pass's 0x18842A0
	// (0x1888660). So the 15 is the engine's ground value, and a `set timescale to` is overwritten when that runs.
	inline constexpr float         kTimeScaleEsm = 20.0f;
	inline constexpr std::uint8_t  kType_Global = 0x0A;
	inline constexpr std::size_t   kGlobal_Value = 0x48;
	inline constexpr std::uint32_t kGlobal_TimeScale = 0x3A;

	// Fix round "run 9: the two loops" (READ in 1.16.244.0). BGSPlanetContentManager (RTTI, vtable 0x4CB53A0), the object at
	// [0x61E1D80]: +0x348 counts requests queued and not yet run (+1 at 0x18AEFEA when 0x18AEFD0 queues the command
	// 0x18BC060; -1 at 0x18BBF45 after it ran), +0x34C requests waiting on a load (+1 at 0x18AF56B in 0x18AF110, -1 at
	// 0x18AF008 when 0x18AEFD0 queues one of them). 0x18B1B40 loops until both are 0, running jobs meanwhile
	// (0x28D4540) or `pause`. The request (0x18BBF00) first takes the lock at [0x5FD9C30] + 0x24 for reading (0x22CC350:
	// passes only when no writer holds it or this thread is the writer, +0x24 holds the writer's thread id). The planet
	// update 0x17DF210 takes that lock for writing (0x17DF282) and, holding it, calls 0x788E70 (0x17DF632), whose
	// listeners' vfunc +0x20 (BGSPlanet::ContentPlacement, vtable 0x4B3E290: 0x76E380) is that wait.
	inline constexpr std::size_t kPcm_Queued = 0x348;          // u32
	inline constexpr std::size_t kPcm_WaitingLoad = 0x34C;     // u32
	inline constexpr std::size_t kPlanet_LockOwner = 0x24;     // u32 thread id of the writer, 0 when none
	inline constexpr std::size_t kPlanet_LockWord = 0x28;      // u32: 0xFFC00000 bits = write held, low bits readers

	// Quick-loot reason (0x147D38C).
	inline constexpr std::uint32_t kReason_QuickLoot = 0x2A;
}
