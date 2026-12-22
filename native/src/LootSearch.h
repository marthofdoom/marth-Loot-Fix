#pragma once
#include <cstdint>

namespace swl
{
	// S9 (Docs/PLAN-V1.md 3.4): which worn entry of a dead body leaves with this removal and must be taken off first.
	//   list:     the body's inventory list ([actor+0xA0])
	//   request:  Actor::RemoveItem's data (object, instance, stack handle, count)
	//   resolved: the entry the request's stack handle resolved to, or null when there is no handle or it did not resolve
	// With a handle that resolves inside this list to an entry of the requested object, that entry decides: it leaves
	// worn when the count covers its whole stack. Otherwise the entries of the same object (and the same instance when
	// the request names one) decide: the worn one is taken off when the count is more than all the unworn ones hold.
	// Returns the entry to unequip, or null. Reads only; the caller holds the inventory lock.
	const void* FindLeavingWorn(const void* list, const void* request, const void* resolved);

	// The hidden-gear strip (Docs/PLAN-V1.md 3.5), after the unequip of a worn piece {object, instance}: the index of
	// the entry to name in the removal's stack handle, to remove `count` (1: the copy that was worn; a worn entry may
	// hold more than one, fix round 4). The removal by handle takes from the first entry the engine treats as equal to
	// the named one (0xB89690 -> 0x63F060: object, instance data, flag 0x20 and extras; worn bits not compared), so it
	// is only made when that cannot take a never-worn spare in place of the worn piece (fix rounds 3 and 4):
	//   StillWorn: an entry of {object, instance} is still worn (the unequip did not take) and either the list holds
	//              another entry of the same object or that worn entry holds more than `count`: refused.
	//   Found:     an entry of {object, instance} holding at least `count` (an unworn one preferred; after the unequip
	//              the piece may sit in an unworn entry with equal copies, and one copy of it is taken). If one is still
	//              worn it is the only entry of the object and holds exactly `count`; the removal's own step takes it
	//              off (0xB67191).
	//   NoEntry:   none such (or count 0).
	// Reads only; the caller holds the inventory lock.
	enum class StripEntry : std::uint8_t
	{
		Found,
		NoEntry,
		StillWorn,
	};
	StripEntry FindStripEntry(const void* list, const void* object, const void* instance, std::uint32_t count, std::uint32_t& index);

	// How many of `object` the list holds (any instance, worn or not), and whether an entry of {object, instance} is
	// still worn. The strip counts it a success only when the total fell by exactly the one copy and nothing of the
	// pair is worn any more. Reads only; the caller holds the inventory lock.
	std::uint32_t CarriedOf(const void* list, const void* object, const void* instance, bool& pairWorn);
}
