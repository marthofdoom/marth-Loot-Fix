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
	// hold more than one, fix round 4). The piece's own entry when it can still be found (WornMark below). The removal by handle takes from the first entry the engine treats as equal to
	// the named one (0xB89690 -> 0x63F060: object, instance data, flag 0x20 and extras; worn bits not compared), so it
	// is only made when that cannot take a never-worn spare in place of the worn piece (fix rounds 3 and 4):
	//   StillWorn: an entry of {object, instance} is still worn (the unequip did not take) and either the list holds
	//              another entry of the same object or that worn entry holds more than `count`: refused.
	//   Found:     the piece's own entry, told apart by the mark (below), unworn and holding at least `count` (after
	//              the unequip the piece may sit in an unworn entry with equal copies, and one copy of it is taken). Without
	//              the mark: only the pair's single entry, holding at least `count`; if it is still worn it is the only
	//              entry of the object and holds exactly `count`, and the removal's own step takes it off (0xB67191).
	//   NoEntry:   none such, two or more entries of the pair with no mark to tell the piece's own (fix round 6), or
	//              count 0. The strip logs it FAILED and deletes nothing.
	// Reads only; the caller holds the inventory lock.
	enum class StripEntry : std::uint8_t
	{
		Found,
		NoEntry,
		StillWorn,
	};

	// Fix round 5 (review finding 1): which entry held the worn piece, recorded under the lock just before the unequip.
	// The removal takes the first entry the engine counts equal to the named one, so naming an earlier never-worn spare
	// that differs from the piece (extras, flag 0x20) would delete the spare and leave the piece as loot. The unequip
	// does not move or merge entries (READ: TESObjectREFR::RemoveItem's per-entry step passes the entry itself to the
	// same unequip at 0xB67191, with the same arguments, and goes on using that entry pointer at 0xB6720C/0xB6721E), but
	// an earlier piece's removal or another writer could, so the mark keeps enough to tell whether it still holds.
	struct WornMark
	{
		const void*   items = nullptr;   // the list's entry array then
		const void*   stacks = nullptr;  // the entry's stacks array then
		std::uint32_t index = 0;
		std::uint32_t listCount = 0;
		bool          set = false;
	};
	// Marks the first worn entry of {object, instance}. False (mark not set) when none is worn.
	bool MarkWorn(const void* list, const void* object, const void* instance, WornMark& mark);

	// With a set mark, Found names the marked entry when it can still be told apart and is an unworn entry of the pair
	// holding at least `count`: at the marked index with the list's array and count unchanged, else the entry of the
	// pair holding the same stacks array. Found again but unworn and holding less than `count`: NoEntry (never a spare
	// in its place). Otherwise (no mark; it merged away; moved with a new stacks array; or still worn) Found only when
	// the pair has a single entry holding at least `count`, else NoEntry (fix round 6: a merge does not leave only
	// entries the engine counts equal; an earlier spare with other extras stays beside them). StillWorn is decided
	// first either way.
	StripEntry FindStripEntry(const void* list, const void* object, const void* instance, std::uint32_t count, std::uint32_t& index,
		const WornMark* mark = nullptr);

	// How many of `object` the list holds (any instance, worn or not), and whether an entry of {object, instance} is
	// still worn. The strip counts it a success only when the total fell by exactly the one copy and nothing of the
	// pair is worn any more. Reads only; the caller holds the inventory lock.
	std::uint32_t CarriedOf(const void* list, const void* object, const void* instance, bool& pairWorn);
}
