#pragma once
#include <cstdint>

// The hidden-gear strip (Docs/PLAN-V1.md 3.5): a dead human loses the suit, helmet and pack it wears but did not
// show when it died (the mask frozen at death has that piece's bit clear: a breathable interior, a helmet under a
// hat). Such a piece is taken off and deleted: not dropped, not moved anywhere, no theft. Gear only lootable if seen.
namespace swl::strip
{
	// Main thread only (the clothes job in the frame seat S10), with no inventory lock held. Runs only at a death this mod saw (the clothes job, after S7);
	// bodies that died before the mod was installed are not stripped. deathMask 0 does nothing. Returns the bits of
	// what was removed (1 suit, 2 helmet, 4 pack). A hidden piece whose worn entry is a stack loses one copy (owner
	// ruling 2026-12-21, "delete one copy from the stack") and the rest is then unequipped, so it stays as unworn loot
	// and every piece the body still wears was shown (PLAN-V1 3.3, 3.5); its bit is in the result when both held.
	// Called once per death (the clothes job).
	std::uint32_t StripHidden(void* actor, std::uint32_t deathMask);
}
