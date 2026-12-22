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

		// Read.
		kSt_ConsoleObject,       // void*: what Debug.ExecuteConsole passes as the first argument
		kSt_RefHandleRegistry,   // void*: the reference handle registry
		kSt_LastCreatedCount,    // u32: references the last PlaceAtMe made
		kSt_LastCreatedHandles,  // u32*: their handles
		kSt_MainThreadId,        // u32: the thread the kill function acts on at once
		kSt_PlayerHandle,        // u32: the player's reference handle
		kStCount
	};

	enum StRangeIndex : std::uint32_t
	{
		kStRange_ExecuteConsoleTail,  // Debug.ExecuteConsole: rcx = *console object, rdx = text, tail jump to the executor
		kStRange_PickLastRef,         // PickLastRef: handles[count - 1] of the last-created list, resolved by LookupRefHandle
		kStRange_RefFunctor,          // the engine's own lookup functor: [object + 0x24] == handle
		kStRange_LookupRefHandle,     // slot = handle & [registry + 0x68], entries at [registry + 0x50], vtable[2] call
		kStRange_KillMainThread,      // kill: acts at once only when GetCurrentThreadId() == the main thread global
		kStRange_QuickLootRequest,    // quick-loot take: LootableCount, handle +0x18, count +0x1C, reason 0x2A, destination +0x28
		kStRange_QuickLootRemove,     // quick-loot take: vfunc +0x458 of the container with the request
		kStRange_LootVisitorTests,    // NPC loot visitor: IsItemShownInUI, LootableCount, IsQuestItem
		kStRange_Vfunc558,            // Actor vfunc +0x558 is a call of +0x560 with the same arguments
		kStRange_LootRemove,          // NPC loot: vfunc +0x458 call
		kStRangeCount
	};

	extern const Seat  kStSeats[kStCount];
	extern const Range kStRanges[kStRangeCount];

	// TESObjectREFR: its own reference handle (READ 0x2B7074, 0xC2191A, 0x19364D0).
	inline constexpr std::size_t kRefr_Handle = 0x24;

	// Quick-loot reason (0x147D38C).
	inline constexpr std::uint32_t kReason_QuickLoot = 0x2A;
}
