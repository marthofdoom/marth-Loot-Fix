#pragma once
#include "AddressLibrary.h"

#include <cstddef>
#include <cstdint>

namespace swl
{
	enum class Kind : std::uint8_t
	{
		Entry,       // jump over the first 5 bytes of a function, original bytes run from a gateway
		CallSite,    // rel32 of one E8 call redirected
		CheckCode,   // verified, never patched (a function we call or a seat kept for a later stage)
		CheckData,   // verified id -> address only
	};

	// The first kStubSeatCount entries go through Stubs.asm, which hard-codes these numbers.
	enum SeatIndex : std::uint32_t
	{
		kSeat_LootableCount = 0,
		kSeat_S1_WornSubtract = 1,
		kSeat_S5b_UnequipCore = 2,
		kSeat_MaskFunction = 3,
		kSeat_S6_TakeAllItem = 4,
		kSeat_S7_DropRoll = 5,
		kSeat_S8_DeathDrop = 6,
		kSeat_ContainerFilter = 7,
		kSeat_ContainerTakeAll = 8,
		kSeat_ContainerTakeResources = 9,
		kSeat_ContainerTransfer = 10,
		kSeat_QuickLootCorpse = 11,
		kSeat_QuickLootCorpseTake = 12,
		kSeat_QuickLootContainer = 13,
		kSeat_ActorRemoveItem = 14,
		kSeat_BestLootable = 15,
		kSeat_SetLifeState = 16,
		kStubSeatCount = 17,

		// C++ wrappers: these also see the original's result.
		kSeat_ItemOwner = 17,
		kHookSeatCount = 18,

		// Verified only.
		kCheck_LookupForm = 18,
		kCheck_PlayerPointer,
		kCheck_EquipManager,
		kCheck_ShowWornKeyword,
		kCheck_ArmorRackKeyword,
		kCheck_SpacesuitKeyword,
		kCheck_IsDead,
		kCheck_ApplyWornVisibility,
		kCheck_ItemShownInUI,
		kCheck_AltFilterSeat,
		kCheck_PlayerVtable,
		kCheck_EquipObject,
		kCheck_PapyrusAddItem,
		kCheck_MaskSlot,  // never written: other plugins replace it (Docs/PLAN-HOOKS.md, S5a)
		kSeatCount
	};

	struct Seat
	{
		const char*   name;
		const char*   probe;       // which open question it serves
		Kind          kind;
		std::uint32_t id;          // address library id of the function, vtable or global
		std::uint32_t rva;         // where that id must resolve to
		std::uint32_t offset;      // seat = rva + offset
		std::uint8_t  bytes[8];    // original bytes at the seat (unused for CheckData)
		std::uint8_t  byteCount;
		std::uint32_t targetId;    // CallSite: callee. Else 0
		std::uint32_t targetRva;
	};

	extern const Seat kSeats[kSeatCount];

	// The game image as mapped in memory.
	struct ImageView
	{
		const std::uint8_t* base = nullptr;
		std::uint32_t       size = 0;
	};

	// Checks id -> address, original bytes, and call target.
	// Writes one readable line either way. Changes nothing.
	bool VerifySeat(const Seat& seat, const AddressLibrary& library, const ImageView& image, char* line, std::size_t lineSize);
}
