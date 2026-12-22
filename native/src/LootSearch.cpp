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

	StripEntry FindStripEntry(const void* list, const void* object, const void* instance, std::uint32_t count, std::uint32_t& index)
	{
		using namespace game;
		const std::uint32_t n = list ? At<std::uint32_t>(list, kList_Count) : 0;
		const auto*         items = list ? static_cast<const std::uint8_t*>(Ptr(list, kList_Items)) : nullptr;
		bool                found = false, chosenWorn = false, pairWorn = false, wornHoldsMore = false;
		std::uint32_t       sameObject = 0;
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
		return found ? StripEntry::Found : StripEntry::NoEntry;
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
