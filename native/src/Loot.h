#pragma once
#include <cstdint>

// Listing and taking (Docs/PLAN-V1.md 3.2, 3.4, 3.6).
namespace swl::loot
{
	using IsArmorRackFn = bool (*)(void* actor);
	using TakeAllItemFn = std::uint32_t (*)(void* list, void* cursor, void* context);
	using RemoveItemFn = std::uint32_t* (*)(void* actor, std::uint32_t* outHandle, void* request);

	extern IsArmorRackFn g_isArmorRack;  // S1 and S1b callee
	extern TakeAllItemFn g_takeAllItem;  // S6 callee
	extern RemoveItemFn  g_removeItem;   // S9 gateway

	bool           CountsWorn(void* actor);                                       // S1, S1b
	std::uint32_t  TakeAllItem(void* list, void* cursor, void* context);         // S6
	std::uint32_t* RemoveItem(void* actor, std::uint32_t* outHandle, void* request);  // S9
}
