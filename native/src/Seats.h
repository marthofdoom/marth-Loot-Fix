#pragma once
#include "SeatCheck.h"

#include <cstdint>

// Every address this plugin patches, calls or reads, for Starfield.exe 1.16.244.0 (Docs/PLAN-V1.md section 4).
namespace swl
{
	enum SeatIndex : std::uint32_t
	{
		// Patched. All verify before any is written; one failure and none is written.
		kSeat_S1 = 0,      // LootableCount: IsArmorRack call
		kSeat_S1b,         // container menu filter, mode 1: IsArmorRack call
		kSeat_S5,          // worn-visibility mask function, entry
		kSeat_S9,          // Actor::RemoveItem, entry
		kSeat_S7,          // DeathDropWornArmor: 10% roll call
		kSeat_S6,          // container menu Take All: per-item call
		kSeat_Frame,       // S10 main-loop pass: command-queue run call, where the jobs run (last: written last, undone first)
		kHookCount,

		// Called. First bytes verified, never written.
		kFn_WornCount = kHookCount,
		kFn_ApplyWornVisibility,
		kFn_Queue3DUpdate,
		kFn_ReleaseRef,
		kFn_ResolveItemHandle,
		kFn_MakeItemHandle,
		kFn_ReleaseItemHandle,
		kFn_Unequip,
		kFn_Equip,
		kFn_WriteLock,
		kFn_WriteUnlock,
		kFn_MakeItem,
		kFn_AddEntry,
		kFn_DestroyStacks,
		kFn_InventoryChanged,
		kFn_LookupFormByID,
		kFn_LookupFileByName,
		kFn_FileLocalToRuntimeId,
		kFn_AddPerk,
		kFn_FindPerk,

		// Read.
		kData_Player,
		kData_Player2,
		kData_EquipManager,
		kData_HandleRegistry,
		kData_DataHandler,
		kData_KeywordSuit,
		kData_KeywordHelmet,
		kData_KeywordPack,
		kData_KeywordBodyApparel,
		kData_KeywordHeadApparel,
		kData_KeywordShowWorn,
		kData_EngineMainThread,  // u32: the engine's main thread id, stored once at startup (0x1898895)
		kData_EngineFrame,       // u32: the main loop's frame counter, +1 per finished main-loop pass (0x1888ACC)
		kData_SaveLoadManager,   // void*: the save/load manager; S10 reads its request word and last start (LoadWatch.h)
		kSeatCount
	};

	enum RangeIndex : std::uint32_t
	{
		kRange_DeadEarlyOut,  // mask function: dead actor with a cached mask returns the cache
		kRange_WornClause,    // LootableCount: the worn-armour subtraction (holds S1's call)
		kRange_ShownInUI,     // IsItemShownInUI: the worn-armour owner clause
		kRange_MainThreadStore,  // startup: GetCurrentThreadId() stored to the engine main thread id
		kRange_FrameCount,       // the main-loop pass increments the frame counter
		// Load detection at S10 (LoadWatch.h): what the watch reads and why its reading means a load.
		kRange_SaveLoadManagerLoad,  // the request handler 0x18501B0 works on [0x5E6D6E8]
		kRange_LoadRequestTest,      // ... and tests the load requests as the group 0x40D4 of +0x50
		kRange_ConsoleLoadRequest,   // the console `load` (by name) requests with bit 0x4000 of +0x50
		kRange_LoadStartStamp,       // every load (0x1841460) stores its start time at +0x950
		kRange_SaveStartStamp,       // every save (0x183C590) stores its start time at +0x950
		kRange_PassRunsRequests,     // the main-loop pass calls 0x18844B0 at 0x18889CB, after the seat S10
		kRange_RequestsRun,          // 0x18844B0 calls the request handler 0x18501B0 at 0x18846B5
		kRangeCount
	};

	extern const Seat  kSeats[kSeatCount];
	extern const Range kRanges[kRangeCount];

	// Absolute address of a verified seat, function or global in the running game.
	inline std::uintptr_t Address(std::uintptr_t imageBase, SeatIndex index) { return imageBase + kSeats[index].At(); }
}
