#include "LootSearch.h"

#include "Game.h"

#include <cstdint>

namespace swl
{
	const void* FindLeavingWorn(const void* list, const void* request, const void* resolved)
	{
		using namespace game;
		if (!list || !request) {
			return nullptr;
		}
		const std::uint32_t count = At<std::uint32_t>(list, kList_Count);
		const auto*         items = static_cast<const std::uint8_t*>(Ptr(list, kList_Items));
		const void*         object = Ptr(request, kRemove_Object);
		const void*         instance = Ptr(request, kRemove_Instance);
		const std::uint32_t wanted = At<std::uint32_t>(request, kRemove_Count);
		if (!items || !object) {
			return nullptr;
		}

		if (resolved) {
			const auto* p = static_cast<const std::uint8_t*>(resolved);
			const bool  inside = p >= items && p < items + std::size_t{ count } * kEntry_Size && (p - items) % kEntry_Size == 0;
			if (inside && Ptr(p, kEntry_Object) == object) {
				return IsWorn(p) && wanted >= StackTotal(p) ? p : nullptr;
			}
		}

		const void*   worn = nullptr;
		std::uint64_t unworn = 0;
		for (std::uint32_t i = 0; i < count; ++i) {
			const std::uint8_t* entry = items + std::size_t{ i } * kEntry_Size;
			if (Ptr(entry, kEntry_Object) != object || (instance && Ptr(entry, kEntry_Instance) != instance)) {
				continue;
			}
			if (IsWorn(entry)) {
				worn = worn ? worn : entry;
			} else {
				unworn += StackTotal(entry);
			}
		}
		return worn && wanted > unworn ? worn : nullptr;
	}

	bool MarkWorn(const void* list, const void* object, const void* instance, WornMark& mark)
	{
		using namespace game;
		mark = {};
		const std::uint32_t n = list ? At<std::uint32_t>(list, kList_Count) : 0;
		const auto*         items = list ? static_cast<const std::uint8_t*>(Ptr(list, kList_Items)) : nullptr;
		for (std::uint32_t i = 0; items && i < n; ++i) {
			const std::uint8_t* entry = items + std::size_t{ i } * kEntry_Size;
			if (Ptr(entry, kEntry_Object) == object && Ptr(entry, kEntry_Instance) == instance && IsWorn(entry)) {
				mark = { items, Ptr(entry, kEntry_Stacks), i, n, true };
				return true;
			}
		}
		return false;
	}

	namespace
	{
		// The marked entry's index now, or -1 when it cannot be told apart from the others.
		std::int64_t MarkedIndex(const std::uint8_t* items, std::uint32_t n, const void* object, const void* instance, const WornMark& mark)
		{
			using namespace game;
			const auto ofPair = [&](std::uint32_t i) {
				const std::uint8_t* entry = items + std::size_t{ i } * kEntry_Size;
				return Ptr(entry, kEntry_Object) == object && Ptr(entry, kEntry_Instance) == instance;
			};
			if (!mark.set || !items) {
				return -1;
			}
			if (items == mark.items && n == mark.listCount && mark.index < n && ofPair(mark.index)) {
				return mark.index;  // the list was not moved or resized: the entry stayed where it was
			}
			for (std::uint32_t i = 0; mark.stacks && i < n; ++i) {
				if (ofPair(i) && Ptr(items + std::size_t{ i } * kEntry_Size, kEntry_Stacks) == mark.stacks) {
					return i;
				}
			}
			return -1;
		}
	}

	StripEntry FindStripEntry(const void* list, const void* object, const void* instance, std::uint32_t count, std::uint32_t& index,
		const WornMark* mark)
	{
		using namespace game;
		const std::uint32_t n = list ? At<std::uint32_t>(list, kList_Count) : 0;
		const auto*         items = list ? static_cast<const std::uint8_t*>(Ptr(list, kList_Items)) : nullptr;
		bool                found = false, chosenWorn = false, pairWorn = false, wornHoldsMore = false;
		std::uint32_t       sameObject = 0, ofPair = 0;
		if (count == 0) {
			return StripEntry::NoEntry;
		}
		for (std::uint32_t i = 0; items && i < n; ++i) {
			const std::uint8_t* entry = items + std::size_t{ i } * kEntry_Size;
			if (Ptr(entry, kEntry_Object) != object) {
				continue;
			}
			++sameObject;
			if (Ptr(entry, kEntry_Instance) != instance) {
				continue;
			}
			const bool          worn = IsWorn(entry);
			const std::uint32_t total = StackTotal(entry);
			++ofPair;
			pairWorn |= worn;
			wornHoldsMore |= worn && total > count;
			if (total >= count && (!found || (chosenWorn && !worn))) {
				found = true;
				chosenWorn = worn;
				index = i;
			}
		}
		if (pairWorn && (sameObject > 1 || wornHoldsMore)) {
			return StripEntry::StillWorn;
		}
		if (mark) {
			const std::int64_t m = MarkedIndex(items, n, object, instance, *mark);
			if (m >= 0) {
				const std::uint8_t* entry = items + static_cast<std::size_t>(m) * kEntry_Size;
				if (!IsWorn(entry)) {
					if (StackTotal(entry) < count) {
						return StripEntry::NoEntry;  // the piece's own entry no longer holds it: never a spare instead
					}
					index = static_cast<std::uint32_t>(m);
					return StripEntry::Found;
				}
			}
		}
		// Fallback (no mark, or the marked entry not found again): only an entry that cannot be a spare in the piece's
		// place, i.e. the pair's only entry (fix round 6, review finding 1). With two or more entries of the pair the one
		// holding the piece cannot be told apart: [spare with other extras, spare equal to the piece, piece] can merge the
		// piece into the second, and naming the first would delete a never-worn spare. Delete nothing then.
		return found && ofPair == 1 ? StripEntry::Found : StripEntry::NoEntry;
	}

	std::uint32_t CarriedOf(const void* list, const void* object, const void* instance, bool& pairWorn)
	{
		using namespace game;
		const std::uint32_t n = list ? At<std::uint32_t>(list, kList_Count) : 0;
		const auto*         items = list ? static_cast<const std::uint8_t*>(Ptr(list, kList_Items)) : nullptr;
		std::uint32_t       total = 0;
		pairWorn = false;
		for (std::uint32_t i = 0; items && i < n; ++i) {
			const std::uint8_t* entry = items + std::size_t{ i } * kEntry_Size;
			if (Ptr(entry, kEntry_Object) != object) {
				continue;
			}
			total += StackTotal(entry);
			pairWorn |= Ptr(entry, kEntry_Instance) == instance && IsWorn(entry);
		}
		return total;
	}
}
