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

	// The hidden-gear strip (Docs/PLAN-V1.md 3.5): the entry to name in the removal's stack handle for a worn piece
	// {object, instance}. Nothing is unequipped first, so the piece's own entry is still told apart by its worn flag
	// (flags & 7): the first entry of the pair that is worn. The removal by handle (0xB67AEE -> 0xB89690) walks the list
	// from index 0 and takes from the first entry the engine counts equal to the named one (0x63F060, whose first test
	// is the object, 0x63F096; the worn bits are not compared), and its per-entry step takes a worn entry off when the
	// count covers its whole stack (0xB67191), with the same entry pointer it then removes (0xB6720C, 0xB6721E); a count
	// below the stack total skips the unequip (jb at 0xB67152) and takes that many copies from the entry, which stays.
	//   Found:       the worn entry holds exactly one copy and no entry before it is of the same object (any instance):
	//                the walk's first equal entry is the worn one itself, unequipped and deleted by the engine.
	//   Stacked:     the same, but the worn entry holds more than one copy (`total`; owner ruling 2026-12-21: "delete
	//                one copy from the stack"): one copy is deleted, the entry stays worn with the rest, and the strip
	//                then unequips the rest (Unequip 0x19A2780, as at 0xB67191), which stays as unworn loot.
	//   NotWorn:     no entry of the pair is worn any more, or the first worn one holds 0 copies (review finding 1:
	//                the removal would unequip it, take nothing and walk on to a later equal entry).
	//   EarlierCopy: an entry of the same object is before the worn one: if the engine counts it equal it would be
	//                deleted in the piece's place, a never-worn copy, while the piece stays worn. Refused (also when the
	//                worn entry is a stack).
	// NotWorn and EarlierCopy: the strip deletes nothing and logs it. Reads only; the caller holds the inventory lock.
	enum class StripEntry : std::uint8_t
	{
		Found,
		NotWorn,
		Stacked,
		EarlierCopy,
	};
	StripEntry FindStripEntry(const void* list, const void* object, const void* instance, std::uint32_t& index, std::uint32_t& total);

	// How many of `object` the list holds (any instance, worn or not), and whether an entry of {object, instance} is
	// still worn. The strip counts it a success only when the total fell by exactly one and nothing of the pair is
	// worn any more (Found; Stacked after its unequip of the rest). Reads only; the caller holds the inventory lock.
	std::uint32_t CarriedOf(const void* list, const void* object, const void* instance, bool& pairWorn);
}
