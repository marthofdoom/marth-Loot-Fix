#pragma once
#include <cstddef>
#include <cstdint>

namespace swl
{
	// Clothes family of a vanilla spacesuit, by its editor id (Docs/PLAN-V1.md 3.7). The value is the PoolIndex
	// of the family's pool; a suit that is not in the table (a modded suit) uses kPool_Default.
	enum class SuitFamily : std::uint8_t
	{
		CrimsonFleet = 0,
		Mercenary = 1,
		Varuun = 2,
		Work = 3,
	};

	struct SuitFamilyEntry
	{
		std::uint32_t suit;  // ARMO form id in Starfield.esm
		SuitFamily    family;
	};

#include "SuitFamilies.inc"

	// Binary search over a table sorted by suit id. Null when the suit is not in it.
	const SuitFamilyEntry* FindSuit(const SuitFamilyEntry* table, std::size_t count, std::uint32_t suit);
	inline const SuitFamilyEntry* FindSuit(std::uint32_t suit)
	{
		return FindSuit(kSuitFamilies, sizeof(kSuitFamilies) / sizeof(kSuitFamilies[0]), suit);
	}
}
