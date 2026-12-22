#include "SuitFamily.h"

namespace swl
{
	const SuitFamilyEntry* FindSuit(const SuitFamilyEntry* table, std::size_t count, std::uint32_t suit)
	{
		std::size_t low = 0;
		std::size_t high = count;
		while (low < high) {
			const std::size_t middle = low + (high - low) / 2;
			if (table[middle].suit < suit) {
				low = middle + 1;
			} else {
				high = middle;
			}
		}
		return low < count && table[low].suit == suit ? &table[low] : nullptr;
	}
}
